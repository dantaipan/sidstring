// C64Link: everything between SIDstring and the C64U. Adapted from SIDwire's BridgeController
// (connection, lock, DMA with HTTP fallback, SID detection, Voices 24/30, the audio stream),
// without its MIDI side (ports, learn, controller profiles, parameter write-back).
//
// Threads
//   audio thread   -> pushEvent(): lock-free FIFO of engine events (the guitar's notes, RT-safe)
//   message thread -> setSettings(), commands (silence, test note), status() for the editor
//   link thread    -> owns msid::Engine / Flusher / transport: connects, drains the FIFO into the engine
//   flusher thread -> msid::Flusher's own sender (see SIDwire's core)
#pragma once

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <juce_data_structures/juce_data_structures.h>

#include "msid/Engine.h"
#include "msid/Finder.h"
#include "msid/HttpTransport.h"
#include "msid/SidDetect.h"

#include "AudioStreamReceiver.h"
#include "InstanceLock.h"
#include "SidMatch.h"
#include "SoftDecay.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

struct LinkSettings
{
    juce::String host, password;
    juce::String voices = "mapped";      // mapped | 24 | 30 (24/30 change the C64U's SID addressing while connected)
    juce::String video = "PAL";          // PAL | NTSC
    juce::String transport = "dma";      // dma (falls back to HTTP) | http
    bool enabled = true;
    bool hearC64 = false;                // play the C64U's audio stream out of the plugin
    bool setupDone = false;              // connected once (the window then opens on Play); not compared
    juce::ValueTree toValueTree() const;
    static LinkSettings fromValueTree (const juce::ValueTree&);
    bool operator== (const LinkSettings&) const;
};

struct LinkStatus
{
    enum class State { idle, lockedOut, connected, retrying } state = State::idle;
    juce::String message;
    juce::String via;                    // "DMA" or "HTTP ..."
    juce::String audio;                  // C64 audio stream state ("" = off)
    juce::String sids;                   // e.g. "Found: $D400 socket 1 (6581), $D420 socket 2 (6581)"
    bool sidsProblem = false;
    bool realChips = false;              // SID 1 or SID 2 (the first two parts) is a socket's real chip:
                                         // Play on chooses between chips that sound different
    bool lanBlocked = false;
    int numSids = 0;
    double writesPerSec = 0;
    int errors = 0;
};

class C64Link : private juce::Thread
{
    JUCE_DECLARE_WEAK_REFERENCEABLE (C64Link)
public:
    explicit C64Link (std::vector<msid::Preset> presets = {});
    ~C64Link() override;

    void setSettings (const LinkSettings&);
    LinkSettings getSettings() const;

    /// Audio thread: an engine event (the guitar's notes). False if the FIFO is full. RT-safe.
    bool pushEvent (const msid::MidiEvent&) noexcept;
    /// Fade with the string: this controller on a note's channel caps that note's sustain at
    /// value / 127 of its peak (SoftDecay::follow). The link takes it; the engine never sees it.
    static constexpr int kStringLevelCc = 11;   // MIDI's "expression"
    /// Message thread: run f on the link thread with the engine (only while connected).
    void command (std::function<void (msid::Engine&)> f);
    void silence();
    /// The guitar synth's sound (sounds::presets() index), voice mode (sounds::voiceModes()
    /// index) and dynamics (0-100: how much the pick's strength sets the note's level). Any
    /// thread, RT-safe; the link thread applies changes, and again after every reconnect.
    void setSynth (int sound, int voiceMode, int dynamics) noexcept;
    /// C64 audio Mono: the C64U's SID pans to Center while connected (MixerPan.h). Any thread,
    /// RT-safe; the link thread applies changes, and again after every reconnect.
    void setMonoOut (bool mono) noexcept { wantMono.store (mono, std::memory_order_relaxed); }
    /// How many MIDI channels play (one per SID, the engine's split layout); 1 when not connected.
    int channels() const noexcept { return numChannels.load (std::memory_order_relaxed); }
    /// A short A4 on the first SID voice: checks the whole path without a guitar.
    void testNote();

    /// Match the SIDs (SidMatch.h): plays each sound on both of the C64U's sockets, measures them
    /// from its audio stream (started for the match if it is off) and keeps each socket's volume
    /// per sound, for this C64U. About 40 s, out loud; the guitar plays nothing meanwhile.
    void startMatch() noexcept { matchCancel = false; matchRequested = true; }
    void stopMatch() noexcept { matchCancel = true; }
    struct MatchState
    {
        bool possible = false;   // connected, with chips in both sockets
        bool running = false, problem = false;
        juce::String text, tip;  // the match as it is now, or how far it has got
    };
    MatchState matchState() const;
    /// Tests: every wait of the match times this (the real C64U needs 1).
    double matchTimeScale = 1.0;

    LinkStatus status() const;

    struct FindState
    {
        bool running = false, finished = false, lanBlocked = false;
        int progress = 0;
        std::vector<msid::FoundDevice> found;
    };
    void startFind();
    FindState findState() const;

    AudioStreamReceiver& audioStream() noexcept { return audio; }

    static juce::File lockFileFor (const juce::String& host);

private:
    void run() override;
    bool connect();
    void disconnect();
    std::vector<uint16_t> sidBases (const LinkSettings&, const juce::String& hostOnly, int port);
    bool applyVoices (const LinkSettings&, const juce::String& hostOnly, int port, juce::String& problem);
    void restoreVoices();
    void startAudio (const LinkSettings&);
    void drainEvents();
    /// An engine event, with the sound's software decay (SoftDecay) around note-ons and -offs.
    void play (const msid::MidiEvent&);
    void stepDecay (double now);
    void resetDecay();
    void applySynth();
    void matchSockets();   // each socket's volume for the sound and voice mode (sidmatch::volumeFor)
    void runMatch();
    bool matchPause (double seconds);   // false: stopped (cancel, reconnect, quit)
    void setMatch (bool running, bool problem, const juce::String& text);
    void applyMono();
    void restorePans();
    void publishStatus();
    void setStatus (LinkStatus::State, const juce::String&);

    std::vector<msid::Preset> presetList;

    mutable std::mutex settingsMutex;
    LinkSettings settings;
    std::atomic<bool> reconnectRequested { true };

    // audio thread -> link thread
    static constexpr int kFifoSize = 4096;
    juce::AbstractFifo fifo { kFifoSize };
    std::array<msid::MidiEvent, kFifoSize> fifoData {};

    std::atomic<int> wantSound { 0 }, wantMode { 0 }, wantDynamics { 60 };
    std::atomic<int> numChannels { 1 };
    std::atomic<bool> wantMono { true };
    int appliedMono = -1;   // link thread
    int appliedSound = -1, appliedMode = -1, appliedDynamics = -1;   // link thread
    int matchedSound = -1, matchedMode = -1;   // the sockets' volumes are set for (matchSockets)

    std::mutex cmdMutex;
    std::vector<std::function<void (msid::Engine&)>> commands;

    mutable std::mutex findMutex;
    FindState finding;
    std::thread findThread;
    std::atomic<bool> findCancel { false };

    // live objects (link thread only)
    std::unique_ptr<msid::Transport> transport;
    juce::String via;
    std::unique_ptr<msid::Flusher> flusher;
    std::unique_ptr<msid::Engine> engine;
    AudioStreamReceiver audio;
    juce::String audioError, sidsInfo;
    std::vector<int> sidSockets;   // per SID (flusher state): its C64U socket, 1 or 2, or 0
    juce::String sidChips;         // the sockets' chips (sidmatch::chipsOf)
    sidmatch::Result matchResult;  // for this C64U (link thread)
    std::atomic<bool> matchRequested { false }, matchCancel { false };
    mutable std::mutex matchMutex;
    MatchState matching;
    bool sidsProblem = false, lanDenied = false;
    double lastLanCheck = -100, lastAudioTry = 0, audioRetryS = 1.0, lastRetry = 0;
    double rateT0 = 0, rate = 0;
    int rateW0 = 0;
    double testNoteOff = -1;   // link-thread time to end the test note
    SoftDecay softDecay;       // the sounds' decay (link thread)
    struct ChangedSids { juce::String key, host, password; int port = 80; msid::ConfigItems from; };
    std::optional<ChangedSids> changedSids;
    std::optional<ChangedSids> changedPans;   // the mixer pans Mono changed (key: mixerpan::restoreKey)
    juce::String panInfo;
    InstanceLock lock;

    mutable std::mutex statusMutex;
    LinkStatus st;
};
