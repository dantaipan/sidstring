// AudioStreamReceiver: plays the C64U's network audio stream out of the plugin.
//
// The C64U sends its audio (what the real SIDs play) as UDP packets once started with
// PUT /v1/streams/audio:start?ip=<us>:<port>: u16 LE sequence number + 192 stereo frames of
// s16 LE at ~47983 Hz (PAL; format from PS64's audiostream.h, rate measured in NOTES.md).
//
//   network thread -> lock-free ring buffer -> audio thread (render): resampled to the host
//   rate with a slowly adapting ratio that holds the buffer at its target level, so the two
//   clocks never drift into dropouts. Underrun -> silence until the buffer refills.
//
//   SIDstring: the ratio moves at most ±0.05 % (under a cent), because the stream is heard next
//   to a guitar and a few cents of detuning beat against it (SIDwire's ±0.5 % is up to 9 cents).
//   A burst after a network hole is dropped at once instead of being played fast: it lands
//   right after the underrun's own gap, so it costs no second glitch. The buffer's target
//   adapts: each underrun raises it (packets now and then come 20-30 ms late in clusters,
//   NOTES.md), and quiet time brings it slowly back down.
//
// The C64U has a single audio-stream destination: starting here takes the stream away from
// anything else (e.g. PS64) until stopped.
#pragma once

#include "KWeight.h"

#include <juce_audio_basics/juce_audio_basics.h>

#include <atomic>
#include <mutex>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

class AudioStreamReceiver
{
public:
    static constexpr int kPreferredPort = 11004;   // PS64 uses 11001, listen.py 11002, SIDwire 11003
    static constexpr double kNominalRate = 47983.0;

    AudioStreamReceiver();
    ~AudioStreamReceiver();

    /// Binds the UDP port, starts the receive thread and asks the C64U to stream to us.
    /// Blocking (HTTP). Returns false with a message on failure.
    bool start (const std::string& host, int httpPort, const std::string& password, juce::String& error);
    /// Stops receiving; tellC64 also sends audio:stop.
    void stop (bool tellC64 = true);
    bool isActive() const noexcept { return active.load(); }

    /// Before playback (not concurrently with render).
    void prepare (double hostRate, int maxBlockSize);
    /// Audio thread: adds the stream into the buffer (mono buses get L+R / 2). RT-safe.
    void render (juce::AudioBuffer<float>& buffer, int startSample, int numSamples) noexcept;

    struct Stats
    {
        bool receiving = false;   // a packet in the last half second
        double bufferMs = 0;      // smoothed buffer level
        uint64_t packets = 0, lost = 0, underruns = 0, snaps = 0;   // snaps: excess dropped
        double ratio = 0;         // current resampling ratio / nominal
        double targetMs = 0;      // the buffer level it holds now (adapts to underruns)
        int port = 0;
    };
    Stats stats() const;

    /// Sums of the samples received since start(), per channel (L, R), as they arrive and before
    /// the ring buffer, so also while nothing plays the stream. Two of them taken some time apart
    /// give the level in between (sidmatch::levelDb). Any thread.
    struct Energy
    {
        uint64_t frames = 0;
        double sum[2] {}, sumSq[2] {};
        double kSq[2] {};   // the samples' squares through the K-weighting (KWeight.h): loudness
    };
    Energy energy() const;

    double targetMs = 15.0;       // the least buffer the rate control holds (plus one host block)

    static std::string localIpFor (const std::string& host);

private:
    void receiveLoop();
    bool http (const std::string& method, const std::string& path, juce::String& error);
    uint64_t available() const noexcept { return writePos.load (std::memory_order_acquire) - readPos.load (std::memory_order_relaxed); }

    // ring of interleaved stereo float frames; positions count frames and only grow
    static constexpr size_t kRingFrames = 1 << 15;   // ~680 ms
    std::vector<float> ring = std::vector<float> (kRingFrames * 2);
    std::atomic<uint64_t> writePos { 0 }, readPos { 0 };

    std::intptr_t fd = -1;   // a msid::net::Socket
    int boundPort = 0;
    std::thread thread;
    std::atomic<bool> running { false }, active { false };
    std::string host, password;
    int httpPort = 80;

    std::atomic<uint64_t> packets { 0 }, lost { 0 }, underruns { 0 }, snaps { 0 };
    std::atomic<double> lastPacketMs { 0 }, levelMs { 0 }, ratioNow { 1 }, targetNow { 15 };
    mutable std::mutex energyMutex;   // receive thread, energy() readers
    Energy received;
    KWeight kWeight[2];               // receive thread only

    // audio thread state
    double hostRate = 48000.0;
    int maxBlock = 512;
    bool primed = false;
    double smoothedFill = 0, integral = 0, sincePrime = 0, adaptMs = 15.0, quietS = 0;

public:
    // rate control limits (see the top of this file)
    static constexpr double kMaxAdjust = 0.0005;     // ±0.05 % of the nominal rate: < 1 cent
    static constexpr double kSnapAfterPrimeS = 0.25; // this long after (re)priming, excess is dropped at once ...
    static constexpr double kSnapOverMs = 4.0;       // ... when the buffer is this far over its target
    static constexpr double kExcessMs = 20.0;        // later, a smoothed level this far over: dropped too
    static constexpr double kTargetStepMs = 8.0;     // an underrun raises the target this much ...
    static constexpr double kMaxTargetMs = 48.0;     // ... up to this
    static constexpr double kTargetDecayS = 10.0;    // and each this long without one lowers it 1 ms

private:
    juce::LagrangeInterpolator interp[2];
    std::vector<float> scratch[2], out[2];
};
