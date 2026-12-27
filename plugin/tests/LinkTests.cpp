// SIDstring, headless: the real processor and C64Link against SIDwire's fake C64U on localhost
// (external/sidwire/cpp/core/tests/FakeC64U.h, used read-only).
#include "FakeC64U.h"
#include "Migration.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "SidMatch.h"
#include "SidRestore.h"
#include "MixerPan.h"
#include "SoftDecay.h"
#include "Sounds.h"
#include "AudioStreamReceiver.h"
#include "sstr/Mpm.h"
#include "Synth.h"   // dsp/tests: Karplus-Strong plucks

#include <algorithm>
#include <chrono>
#include <set>
#include <thread>

#include <catch2/catch_session.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#if ! JUCE_WINDOWS
 #include <time.h>
#endif

namespace {
/// Seconds on the clock the probes' capture logs use (CLOCK_MONOTONIC_RAW on macOS, so the logs
/// line up with probes/*.py there; the steady clock elsewhere).
double monoSeconds()
{
   #if JUCE_WINDOWS
    return std::chrono::duration<double> (std::chrono::steady_clock::now().time_since_epoch()).count();
   #else
    timespec ts {};
    clock_gettime (CLOCK_MONOTONIC_RAW, &ts);
    return (double) ts.tv_sec + (double) ts.tv_nsec * 1e-9;
   #endif
}
}

using msid::test::FakeC64U;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

template <typename F>
bool waitFor (F cond, int timeoutMs = 3000)
{
    for (int t = 0; t < timeoutMs; t += 10)
    {
        if (cond())
            return true;
        pump (10);
    }
    return cond();
}

bool anyGate (FakeC64U& f) { return (f.at (0xD404) & 1) || (f.at (0xD40B) & 1) || (f.at (0xD412) & 1)
                                    || (f.at (0xD424) & 1) || (f.at (0xD42B) & 1) || (f.at (0xD432) & 1); }

struct Rig
{
    FakeC64U fake;
    SidStringProcessor proc;

    Rig()
    {
        LinkSettings s;
        s.host = "127.0.0.1:" + juce::String (fake.port);
        s.transport = "http";   // the fake only speaks HTTP
        proc.link().setSettings (s);
        REQUIRE (waitFor ([&] { return proc.link().status().state == LinkStatus::State::connected; }));
        const int vol = sounds::presets()[0].volume.value_or (15);   // the first sound's volume: the init patch is out
        REQUIRE (waitFor ([&] { return (fake.at (0xD418) & 0x0F) == vol && (fake.at (0xD438) & 0x0F) == vol; }));
    }
};

/// One block of a 440 Hz sine at amplitude a through the processor (mono in, stereo out).
juce::AudioBuffer<float> runSine (SidStringProcessor& p, float a, int n = 480)
{
    p.prepareToPlay (48000.0, n);
    juce::AudioBuffer<float> buf (2, n);
    buf.clear();
    for (int i = 0; i < n; ++i)
        buf.setSample (0, i, a * std::sin (juce::MathConstants<float>::twoPi * 440.0f * (float) i / 48000.0f));
    juce::MidiBuffer mb;
    p.processBlock (buf, mb);
    return buf;
}

} // namespace

TEST_CASE ("connects, finds both SIDs and writes the init patch", "[link]")
{
    Rig r;
    auto st = r.proc.link().status();
    CHECK (st.numSids == 2);
    CHECK_THAT (st.sids.toStdString(), ContainsSubstring ("$D400"));
    CHECK_THAT (st.message.toStdString(), ContainsSubstring ("via HTTP"));
    CHECK (! anyGate (r.fake));
}

TEST_CASE ("test note gates a voice, then releases it", "[link]")
{
    Rig r;
    r.proc.link().testNote();
    CHECK (waitFor ([&] { return anyGate (r.fake); }));
    CHECK (waitFor ([&] { return ! anyGate (r.fake); }, 2000));
}

TEST_CASE ("events from the audio thread play the SID", "[link]")
{
    Rig r;
    CHECK (r.proc.link().pushEvent (msid::MidiEvent::noteOn (0, 64, 100)));
    CHECK (waitFor ([&] { return anyGate (r.fake); }));
    CHECK (r.proc.link().pushEvent (msid::MidiEvent::noteOff (0, 64)));
    CHECK (waitFor ([&] { return ! anyGate (r.fake); }));
}

TEST_CASE ("silence stops a held note", "[link]")
{
    Rig r;
    r.proc.link().pushEvent (msid::MidiEvent::noteOn (0, 52, 100));
    REQUIRE (waitFor ([&] { return anyGate (r.fake); }));
    r.proc.link().silence();
    CHECK (waitFor ([&] { return ! anyGate (r.fake); }));
}

TEST_CASE ("a second app on the same C64U is locked out (SIDwire's lock file)", "[link]")
{
    Rig r;
    CHECK (C64Link::lockFileFor ("192.168.2.64").getFileName() == "midi-sid-bridge-192.168.2.64.lock");
    SidStringProcessor second;
    LinkSettings s;
    s.host = "127.0.0.1:" + juce::String (r.fake.port);
    s.transport = "http";
    second.link().setSettings (s);
    CHECK (waitFor ([&] { return second.link().status().state == LinkStatus::State::lockedOut; }));
    CHECK_THAT (second.link().status().message.toStdString(), ContainsSubstring ("in use by another app"));
}

TEST_CASE ("DMA is the default and falls back to HTTP", "[link]")
{
    FakeC64U fake;
    SidStringProcessor proc;
    LinkSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    CHECK (s.transport == "dma");
    proc.link().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.link().status().state == LinkStatus::State::connected; }, 5000));
    CHECK_THAT (proc.link().status().message.toStdString(), ContainsSubstring ("via HTTP (DMA service not reachable)"));
}

TEST_CASE ("unreachable C64U shows retrying and the audio thread never blocks", "[link]")
{
    SidStringProcessor p;
    LinkSettings s;
    s.host = "127.0.0.1:1";
    s.transport = "http";
    p.link().setSettings (s);
    CHECK (waitFor ([&] { return p.link().status().state == LinkStatus::State::retrying; }, 5000));
    auto t0 = juce::Time::getMillisecondCounterHiRes();
    for (int i = 0; i < 100; ++i)
        runSine (p, 0.5f, 64);
    CHECK (juce::Time::getMillisecondCounterHiRes() - t0 < 500.0);
}

TEST_CASE ("the guitar passes through at the dry level and is metered", "[audio]")
{
    SidStringProcessor p;
    auto out = runSine (p, 0.5f);
    CHECK_THAT (out.getMagnitude (0, 0, out.getNumSamples()), WithinAbs (0.5, 0.01));
    CHECK_THAT (out.getMagnitude (1, 0, out.getNumSamples()), WithinAbs (0.5, 0.01));   // on both channels
    auto m = p.takeMeter();
    CHECK_THAT (m.peakDb, WithinAbs (-6.02, 0.1));
    CHECK_THAT (m.rmsDb, WithinAbs (-9.03, 0.2));
    CHECK (! m.clipped);

    auto* dry = p.apvts.getParameter ("dry");
    dry->setValueNotifyingHost (dry->convertTo0to1 (25.0f));
    out = runSine (p, 0.5f);
    CHECK_THAT (out.getMagnitude (0, 0, out.getNumSamples()), WithinAbs (0.125, 0.005));
    dry->setValueNotifyingHost (0.0f);
    out = runSine (p, 1.0f);
    CHECK (out.getMagnitude (0, 0, out.getNumSamples()) == 0.0f);
    CHECK (p.takeMeter().clipped);   // the input clipped, whatever the dry level
}

namespace {
/// The sounding voice (gate on) among both SIDs' six as a MIDI pitch (PAL), 0 when none. Each
/// pick takes a voice that has been resting (Sounds.cpp: the ADSR delay), so the voice moves.
double playingPitch (FakeC64U& f)
{
    for (int sid : { 0xD400, 0xD420 })
        for (int v = 0; v < 3; ++v)
        {
            const int base = sid + 7 * v;
            if ((f.at (base + 4) & 1) == 0)
                continue;
            const int reg = f.at (base) | (f.at (base + 1) << 8);
            if (reg == 0)
                continue;
            return 69.0 + 12.0 * std::log2 (reg * 985248.0 / 16777216.0 / 440.0);
        }
    return 0.0;
}
int gatedVoices (FakeC64U& f)
{
    int n = 0;
    for (int sid : { 0xD400, 0xD420 })
        for (int v = 0; v < 3; ++v)
            n += f.at (sid + 7 * v + 4) & 1;
    return n;
}
bool playing (FakeC64U& f, double midi) { return gatedVoices (f) == 1 && std::abs (playingPitch (f) - midi) < 0.1; }
/// The note sounds on `voices` gated voices, one of them at its pitch (Fifths: the root and a fifth).
bool sounding (FakeC64U& f, double midi, int voices)
{
    if (gatedVoices (f) != voices)
        return false;
    for (int sid : { 0xD400, 0xD420 })
        for (int v = 0; v < 3; ++v)
        {
            const int base = sid + 7 * v;
            const int reg = f.at (base) | (f.at (base + 1) << 8);
            if ((f.at (base + 4) & 1) && reg > 0 && std::abs (69.0 + 12.0 * std::log2 (reg * 985248.0 / 16777216.0 / 440.0) - midi) < 0.1)
                return true;
        }
    return false;
}

/// Run part of a signal through the processor in 256-sample blocks (faster than real time: the
/// link thread catches up while the test waits for the SID).
void feed (SidStringProcessor& p, const std::vector<float>& x, size_t from, size_t to)
{
    const int n = 256;
    juce::AudioBuffer<float> buf (2, n);
    juce::MidiBuffer mb;
    for (size_t i = from; i + n <= to; i += n)
    {
        buf.clear();
        buf.copyFrom (0, 0, x.data() + i, n);
        p.processBlock (buf, mb);
    }
}
} // namespace

TEST_CASE ("guitar synth: each pick plays its note on the SID, and the octave shifts it", "[synth]")
{
    Rig r;
    const double sr = 48000;
    r.proc.prepareToPlay (sr, 256);
    const std::vector<int> notes { 40, 57, 64, 52 };   // E2, A3, E4, then E3 played an octave down
    auto take = sstr::test::synthTake (notes, sr, 0.8, 7);
    size_t at = 0;
    for (size_t k = 0; k < notes.size(); ++k)
    {
        if (k == 3)
            r.proc.apvts.getParameter ("octave")->setValueNotifyingHost (r.proc.apvts.getParameterRange ("octave").convertTo0to1 (-1.0f));
        const size_t check = (size_t) take.truth[k].first + (size_t) (0.25 * sr);   // a quarter second into the note
        feed (r.proc, take.signal, at, check);
        at = check - (check - at) % 256;
        const double want = notes[k] - (k == 3 ? 12 : 0);
        INFO ("note " << k << ": want MIDI " << want << ", SID plays " << playingPitch (r.fake) << " on " << gatedVoices (r.fake) << " voice(s)");
        CHECK (waitFor ([&] { return playing (r.fake, want); }));
        CHECK (r.proc.heard().sidNote == (int) want);
    }
    // the guitar goes quiet: the note ends
    std::vector<float> silence ((size_t) sr, 0.0f);
    feed (r.proc, silence, 0, silence.size());
    CHECK (waitFor ([&] { return gatedVoices (r.fake) == 0; }));
    CHECK (r.proc.heard().sidNote == -1);
}

TEST_CASE ("guitar synth: each pick takes a different, rested voice (no ADSR delay)", "[synth]")
{
    Rig r;
    const double sr = 48000;
    r.proc.prepareToPlay (sr, 256);
    const std::vector<int> notes { 45, 45, 45, 52 };   // the same string picked again, then another
    auto take = sstr::test::synthTake (notes, sr, 0.5, 11);
    std::set<int> used;
    size_t at = 0;
    for (size_t k = 0; k < notes.size(); ++k)
    {
        const size_t check = (size_t) take.truth[k].first + (size_t) (0.2 * sr);
        feed (r.proc, take.signal, at, check);
        at = check - (check - at) % 256;
        REQUIRE (waitFor ([&] { return playing (r.fake, notes[k]); }));
        for (int sid : { 0xD400, 0xD420 })
            for (int v = 0; v < 3; ++v)
                if (r.fake.at (sid + 7 * v + 4) & 1)
                    used.insert (sid + 7 * v);
        pump (150);   // real time between picks (the feed runs faster): the engine mutes released voices
        // every voice of every SID: attack = decay = release (the 6581's 33 ms ADSR delay)
        for (int sid : { 0xD400, 0xD420 })
            for (int v = 0; v < 3; ++v)
            {
                const int base = sid + 7 * v;
                INFO ("voice at $" << juce::String::toHexString (base) << ": AD " << r.fake.at (base + 5) << " SR " << r.fake.at (base + 6));
                CHECK ((r.fake.at (base + 5) & 0x0F) == (r.fake.at (base + 5) >> 4));
                CHECK ((r.fake.at (base + 6) & 0x0F) == (r.fake.at (base + 5) >> 4));
            }
    }
    CHECK (used.size() == 3);   // Mono: the first SID's three voices (four picks), never the one just playing
}

TEST_CASE ("sounds: a fully open filter is skipped, at a lower volume; Mono plays on one SID", "[synth]")
{
    // Square Lead, Thin Pulse, Flute: their low-pass was fully open, and one 6581's filter made them
    // 5.8 dB quieter than the other's (NOTES.md "Alternating loud/quiet notes in Mono")
    for (int s : { 0, 2, 3, 6 })
        CHECK_FALSE (sounds::usesFilter (s));
    for (int s : { 1, 4, 5 })   // Fuzz Saw, Synth Bass, Pluck shape their tone with it
        CHECK (sounds::usesFilter (s));
    // about 8 dB louder without the filter path: volume 5 (-9.5 dB); Square Lead and Organ were
    // still 4 dB above the rest, so 2 dB lower again
    const std::vector<int> want { 4, 15, 5, 5, 15, 15, 12 };
    for (size_t s = 0; s < want.size(); ++s)
        CHECK (sounds::presets()[s].volume == want[s]);
    CHECK (sounds::monoOnOneSid (0));            // Mono: every sound on one SID, also with Play on Both
    for (int m : { 1, 2, 3 })                    // Octaves, Fifths, Unison: both SIDs with Play on Both
        CHECK_FALSE (sounds::monoOnOneSid (m));
}

TEST_CASE ("guitar synth: Mono plays every pick on the first SID, a rested voice each", "[synth]")
{
    const int sound = GENERATE (0, 1);   // Square Lead (no filter), Fuzz Saw (filtered)
    INFO ("sound " << sound);
    Rig r;
    const double sr = 48000;
    r.proc.apvts.getParameter ("sound")->setValueNotifyingHost (r.proc.apvts.getParameterRange ("sound").convertTo0to1 ((float) sound));
    r.proc.prepareToPlay (sr, 256);
    const std::vector<int> notes { 45, 45, 45, 52 };
    auto take = sstr::test::synthTake (notes, sr, 0.5, 11);
    std::vector<int> voices;
    size_t at = 0;
    for (size_t k = 0; k < notes.size(); ++k)
    {
        const size_t check = (size_t) take.truth[k].first + (size_t) (0.2 * sr);
        feed (r.proc, take.signal, at, check);
        at = check - (check - at) % 256;
        REQUIRE (waitFor ([&] { return playing (r.fake, notes[k]); }));
        for (int sid : { 0xD400, 0xD420 })
            for (int v = 0; v < 3; ++v)
                if (r.fake.at (sid + 7 * v + 4) & 1)
                    voices.push_back (sid + 7 * v);
        pump (150);
    }
    REQUIRE (voices.size() == notes.size());
    for (int v : voices)
        CHECK (v < 0xD420);                      // SID 1 only
    for (size_t k = 1; k < voices.size(); ++k)
        CHECK (voices[k] != voices[k - 1]);      // never the voice that was just playing
    if (sound == 1)
        CHECK ((r.fake.at (0xD417) & 0x07) != 0);   // Fuzz Saw goes through the filter
    else
    {
        CHECK ((r.fake.at (0xD417) & 0x07) == 0);   // Square Lead doesn't
        CHECK ((r.fake.at (0xD418) & 0x0F) == 4);   // and runs at volume 4
    }
}

TEST_CASE ("guitar synth: Play on: one SID, either one, or each pick on the next; a switch ends the note where it began", "[synth]")
{
    const int playOn = GENERATE (0, 1, 2);   // SID 1, SID 2, Both
    const int mode = GENERATE (0, 2);        // Mono, Fifths
    INFO ("play on " << playOn << ", voices " << mode);
    Rig r;
    const double sr = 48000;
    auto set = [&] (const char* id, int v) {
        r.proc.apvts.getParameter (id)->setValueNotifyingHost (r.proc.apvts.getParameterRange (id).convertTo0to1 ((float) v));
    };
    set ("voices", mode);
    set ("playon", playOn);
    r.proc.prepareToPlay (sr, 256);
    const std::vector<int> notes { 45, 47, 45, 52 };
    auto take = sstr::test::synthTake (notes, sr, 0.5, 11);
    std::set<int> sids;
    size_t at = 0;
    for (size_t k = 0; k < notes.size(); ++k)
    {
        const size_t check = (size_t) take.truth[k].first + (size_t) (0.2 * sr);
        feed (r.proc, take.signal, at, check);
        at = check - (check - at) % 256;
        const int voices = mode == 2 ? 2 : 1;
        REQUIRE (waitFor ([&] { return sounding (r.fake, notes[k], voices); }));
        int gated = 0;
        for (int sid : { 0xD400, 0xD420 })
            for (int v = 0; v < 3; ++v)
                if (r.fake.at (sid + 7 * v + 4) & 1)
                {
                    sids.insert (sid);
                    ++gated;
                }
        CHECK (gated == voices);   // Fifths: two voices of one SID
        pump (150);
    }
    const bool both = playOn == 2 && mode != 0;   // Mono stays on one SID with Both
    if (both)
        CHECK (sids == std::set<int> { 0xD400, 0xD420 });
    else
        CHECK (sids == std::set<int> { playOn == 1 ? 0xD420 : 0xD400 });

    // switched while a note sounds: it ends on its SID, the next pick plays on the new one
    if (playOn == 0)
    {
        auto gatedOn = [&] (int sid) {
            for (int v = 0; v < 3; ++v)
                if (r.fake.at (sid + 7 * v + 4) & 1)
                    return true;
            return false;
        };
        REQUIRE (gatedOn (0xD400));
        set ("playon", 1);
        feed (r.proc, take.signal, at, at + 2560);
        CHECK (waitFor ([&] { return ! gatedOn (0xD400); }));
        auto again = sstr::test::synthTake ({ 50 }, sr, 0.5, 12);
        size_t a2 = 0;
        const size_t check = (size_t) again.truth[0].first + (size_t) (0.2 * sr);
        feed (r.proc, again.signal, a2, check);
        REQUIRE (waitFor ([&] { return sounding (r.fake, 50, mode == 2 ? 2 : 1); }));
        CHECK (gatedOn (0xD420));
        CHECK_FALSE (gatedOn (0xD400));
    }
}

TEST_CASE ("Play on matters only for real chips: the status says when SID 1 or 2 is one", "[link]")
{
    {
        Rig r;   // the fake's sockets at $D400 and $D420
        CHECK (waitFor ([&] { return r.proc.link().status().realChips; }));
    }
    FakeC64U fake;
    fake.configs["SID%20Addressing"] = "{ \"SID Addressing\" : { \"SID Socket 1 Address\" : \"Unmapped\", "
                                       "\"SID Socket 2 Address\" : \"Unmapped\", \"UltiSID 1 Address\" : \"$D400\", "
                                       "\"UltiSID 2 Address\" : \"$D420\", \"UltiSID Range Split\" : \"Off\" }, \"errors\" : [  ] }";
    SidStringProcessor proc;
    LinkSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    proc.link().setSettings (s);
    REQUIRE (waitFor ([&] { return proc.link().status().state == LinkStatus::State::connected; }));
    pump (200);
    INFO (proc.link().status().sids);
    CHECK (proc.link().status().sids.contains ("UltiSID"));
    CHECK_FALSE (proc.link().status().realChips);
}

TEST_CASE ("guitar synth: a bend on the string bends the SID; turning it off ends the note", "[synth]")
{
    Rig r;
    const double sr = 48000;
    r.proc.prepareToPlay (sr, 256);
    // a pluck on A2, bent up a whole tone over 200 ms after 300 ms: a sawtooth that keeps its phase
    std::vector<float> x ((size_t) (0.2 * sr), 0.0f);
    double phase = 0;
    for (int i = 0; i < (int) (1.2 * sr); ++i)
    {
        const double t = i / sr;
        const double semis = t < 0.3 ? 0.0 : std::min (2.0, (t - 0.3) / 0.2 * 2.0);
        phase += 110.0 * std::pow (2.0, semis / 12.0) / sr;
        const double saw = 2.0 * (phase - std::floor (phase)) - 1.0;
        x.push_back ((float) (0.4 * saw * std::exp (-t * 1.5)));
    }
    const size_t pick = (size_t) (0.2 * sr);
    feed (r.proc, x, 0, pick + (size_t) (0.25 * sr));
    CHECK (waitFor ([&] { return playing (r.fake, 45.0); }));
    feed (r.proc, x, pick + (size_t) (0.25 * sr), pick + (size_t) (0.9 * sr));
    INFO ("SID plays " << playingPitch (r.fake));
    CHECK (waitFor ([&] { return playing (r.fake, 47.0); }));
    CHECK (r.proc.heard().sidNote == 45);   // the same note, bent: no re-gate

    r.proc.apvts.getParameter ("synth")->setValueNotifyingHost (0.0f);
    feed (r.proc, x, pick + (size_t) (0.9 * sr), pick + (size_t) (0.95 * sr));
    CHECK (waitFor ([&] { return gatedVoices (r.fake) == 0; }));
}

// The C64U's stream, faked over local UDP in lockstep with render(): a steady 1 kHz tone with
// network holes whose packets then arrive in one burst (as the real stream does now and then).
// What comes out must stay in tune (it is heard next to the guitar), and the buffer adapts.
namespace {
struct StreamRun
{
    std::vector<float> out;
    AudioStreamReceiver::Stats stats;
    std::vector<double> underrunAt;   // seconds
};

StreamRun runStream (const std::vector<std::pair<double, double>>& holes, double total)
{
    FakeC64U fake;
    AudioStreamReceiver rx;
    const double hostRate = 48000.0;
    const int block = 128;
    rx.prepare (hostRate, block);
    juce::String err;
    REQUIRE (rx.start ("127.0.0.1", fake.port, "", err));
    const int port = rx.stats().port;
    REQUIRE (port > 0);

    juce::DatagramSocket udp;
    uint16_t seq = 0;
    uint64_t srcFrames = 0, sentPackets = 0;
    const double src = AudioStreamReceiver::kNominalRate;
    auto sendPacket = [&] {
        uint8_t pkt[2 + 192 * 4];
        pkt[0] = (uint8_t) (seq & 0xFF);
        pkt[1] = (uint8_t) (seq >> 8);
        ++seq;
        for (int i = 0; i < 192; ++i)
        {
            auto v = (int16_t) std::lround (8000.0 * std::sin (2.0 * M_PI * 1000.0 * (double) (srcFrames + (uint64_t) i) / src));
            for (int c = 0; c < 2; ++c)
            {
                pkt[2 + i * 4 + c * 2] = (uint8_t) (v & 0xFF);
                pkt[3 + i * 4 + c * 2] = (uint8_t) ((uint16_t) v >> 8);
            }
        }
        srcFrames += 192;
        ++sentPackets;
        udp.write ("127.0.0.1", port, pkt, (int) sizeof pkt);
    };

    StreamRun run;
    juce::AudioBuffer<float> buf (2, block);
    double t = 0;
    uint64_t underruns = 0;
    while (t < total)
    {
        bool inHole = false;
        for (auto& [at, len] : holes)
            inHole = inHole || (t >= at && t < at + len);
        while (! inHole && (double) srcFrames < (t + 0.004) * src)   // the stream runs a few ms ahead
            sendPacket();
        REQUIRE (waitFor ([&] { return rx.stats().packets >= sentPackets; }, 1000));
        buf.clear();
        rx.render (buf, 0, block);
        run.out.insert (run.out.end(), buf.getReadPointer (0), buf.getReadPointer (0) + block);
        if (auto u = rx.stats().underruns; u > underruns)
        {
            underruns = u;
            run.underrunAt.push_back (t);
        }
        t += block / hostRate;
    }
    run.stats = rx.stats();
    rx.stop (false);
    return run;
}

/// The worst detuning of the 1 kHz tone (cents), in 2048-sample windows away from the holes.
double worstDetune (const std::vector<float>& out, const std::vector<std::pair<double, double>>& holes)
{
    sstr::Mpm mpm (48000.0, 2048);
    double worst = 0;
    for (size_t at = (size_t) (0.5 * 48000); at + 2048 < out.size(); at += 1024)
    {
        const double ts = (double) at / 48000.0;
        bool nearHole = false;   // not "near": a macro in Windows' headers
        for (auto& [h, len] : holes)
            nearHole = nearHole || (ts > h - 0.05 && ts < h + len + 0.3);
        if (nearHole)
            continue;
        auto p = mpm.estimate (out.data() + at, 2048);
        if (p.hz > 0)
            worst = std::max (worst, std::abs (1200.0 * std::log2 (p.hz / 1000.0)));
    }
    return worst;
}
} // namespace

TEST_CASE ("soft decay: the SID's decay times (datasheet: 6 ms at 0, 750 ms at 9, 3 s at 12)", "[decay]")
{
    auto secondsToZero = [] (int rate) {
        double lo = 0, hi = 100 * SoftDecay::kPalClock;   // cycles: bisect for the first 0
        while (hi - lo > 1)
        {
            const double mid = (lo + hi) / 2;
            (SoftDecay::decayLevel (rate, 0, mid) == 0 ? hi : lo) = mid;
        }
        return hi / SoftDecay::kPalClock;
    };
    CHECK_THAT (secondsToZero (0), WithinAbs (0.0069, 0.0005));
    CHECK_THAT (secondsToZero (9), WithinAbs (0.75, 0.01));
    CHECK_THAT (secondsToZero (12), WithinAbs (3.0, 0.03));
    CHECK (SoftDecay::decayLevel (9, 11, 1e9) == 11 * 17);   // stops at the sustain level
    CHECK (SoftDecay::decayLevel (9, 0, 0) == 255);
    CHECK_THAT (SoftDecay::attackSeconds (0, SoftDecay::kPalClock), WithinAbs (0.0023, 0.0001));
}

TEST_CASE ("soft decay: steps the sustain down to the sound's level, then stops", "[decay]")
{
    SoftDecay d;
    const SoftDecay::Envelope pluck { 0, 7, 0 };   // A0 D7 S0: about 240 ms to silence
    CHECK_FALSE (d.noteOn (1, pluck, 10.0));       // nothing to raise on a fresh part
    std::vector<std::pair<double, int>> writes;
    for (double t = 10.0; t < 11.0; t += 0.001)
        d.tick (t, [&] (int part, int level) { CHECK (part == 1); writes.push_back ({ t - 10.0, level }); });
    REQUIRE (writes.size() == 15);                 // 14, 13, ... 0: every step
    for (size_t i = 0; i < writes.size(); ++i)
        CHECK (writes[i].second == 14 - (int) i);
    CHECK (writes.front().first < 0.02);           // starts right after the attack
    // level 0 once the curve is within half a step of it: before the datasheet's 240 ms, which
    // counts the slow last counts (env 8 -> 0) the chip now falls through at its fast rate
    CHECK (writes.back().first > 0.15);
    CHECK (writes.back().first < 0.24);
    CHECK (d.written (1) == 0);

    // the next note on the part has to raise the sustain back first
    CHECK (d.noteOn (1, pluck, 20.0));
    CHECK (d.written (1) == 15);

    // a note ended early stops its decay; a sound without decay never writes
    d.noteOff (1);
    int n = 0;
    for (double t = 20.0; t < 21.0; t += 0.01) d.tick (t, [&] (int, int) { ++n; });
    CHECK (n == 0);
    d.noteOn (2, { 0, 0, 15 }, 30.0);
    for (double t = 30.0; t < 31.0; t += 0.01) d.tick (t, [&] (int, int) { ++n; });
    CHECK (n == 0);
}

TEST_CASE ("soft decay: fade with the string caps the sustain at the string's level", "[decay]")
{
    SoftDecay d;
    std::vector<int> writes;
    auto tick = [&] (double t) { d.tick (t, [&] (int, int level) { writes.push_back (level); }); };
    d.noteOn (0, { 0, 0, 15 }, 0.0);   // a sound with no decay of its own
    tick (0.1);
    CHECK (writes.empty());
    d.follow (0, 0.5);
    tick (0.2);
    REQUIRE (writes.size() == 1);
    CHECK (writes.back() == 8);        // 7.5 -> 8
    d.follow (0, 0.1);
    tick (0.3);
    CHECK (writes.back() == 2);
    // a new note starts back at the peak, uncapped
    CHECK (d.noteOn (0, { 0, 0, 15 }, 1.0));
    writes.clear();
    tick (1.1);
    CHECK (writes.empty());

    // with a decaying sound: the lower of the two
    d.noteOn (1, { 0, 9, 11 }, 2.0);   // Square Lead: to 11 in well under a second
    for (double t = 2.0; t < 3.0; t += 0.005) tick (t);
    CHECK (writes.back() == 11);
    d.follow (1, 0.9);                 // 13.5: above the sound's 11, no change
    const auto n = writes.size();
    tick (3.1);
    CHECK (writes.size() == n);
    d.follow (1, 0.4);                 // 6
    tick (3.2);
    CHECK (writes.back() == 6);
    d.noteOff (1);                     // after the note, nothing more
    d.follow (1, 0.0);
    tick (3.3);
    CHECK (writes.back() == 6);
}

TEST_CASE ("soft decay: the sounds' chip patches are A = D = R, sustain 15", "[decay]")
{
    const auto& p = sounds::presets();
    for (int i = 0; i < (int) p.size(); ++i)
    {
        INFO (*p[(size_t) i].name);
        CHECK (*p[(size_t) i].decay == *p[(size_t) i].attack);
        CHECK (*p[(size_t) i].release == *p[(size_t) i].attack);
        CHECK (*p[(size_t) i].sustain == 15);
        CHECK (sounds::envelope (i).attack == *p[(size_t) i].attack);
    }
    CHECK (sounds::envelope (0).decay == 9);       // Square Lead keeps its D9 S11 shape
    CHECK (sounds::envelope (0).sustain == 11);
}

namespace {
/// The sustain levels the fake C64U shows for the gated voice of the SID at `sid`, polled every
/// 0.5 ms for `ms` (each note takes the SID's voice released longest ago).
std::vector<int> sustainTrace (FakeC64U& f, int sid, int ms)
{
    std::vector<int> seen;
    const double end = juce::Time::getMillisecondCounterHiRes() + ms;
    while (juce::Time::getMillisecondCounterHiRes() < end)
    {
        for (int v = 0; v < 3; ++v)
        {
            const int base = sid + 7 * v;
            if ((f.at (base + 4) & 1) == 0)
                continue;
            const int s = f.at (base + 6) >> 4;
            if (seen.empty() || seen.back() != s)
                seen.push_back (s);
            break;
        }
        std::this_thread::sleep_for (std::chrono::microseconds (500));
    }
    return seen;
}
} // namespace

TEST_CASE ("soft decay: a held note steps down to the sound's sustain; the next note starts at the peak", "[decay]")
{
    Rig r;
    r.proc.link().setSynth (0, 0, 0);   // Square Lead (D9 S11), no dynamics: sustain exactly 11
    pump (100);
    for (int k = 0; k < 3; ++k)          // SID 1, SID 2, then SID 1 again
    {
        const int ch = k % 2;
        REQUIRE (r.proc.link().pushEvent (msid::MidiEvent::noteOn (ch, 57, 100)));
        auto trace = sustainTrace (r.fake, ch == 0 ? 0xD400 : 0xD420, 600);
        std::string seen;
        for (int v : trace) seen += std::to_string (v) + " ";
        INFO ("note " << k << ": sustain levels seen " << seen);
        REQUIRE (! trace.empty());
        CHECK (trace.front() >= 14);     // starts at (or a step below) the peak
        CHECK (trace.back() == 11);
        CHECK (trace.size() >= 3);       // a staircase, not one jump
        CHECK (std::is_sorted (trace.rbegin(), trace.rend()));
        r.proc.link().pushEvent (msid::MidiEvent::noteOff (ch, 57));
        pump (150);
    }
}

TEST_CASE ("fade with the string: the string-level controller lowers the held note's sustain on the C64U", "[decay]")
{
    Rig r;
    r.proc.link().setSynth (6, 0, 0);   // Organ (its accent settles at 11), no dynamics
    pump (100);
    REQUIRE (r.proc.link().pushEvent (msid::MidiEvent::noteOn (0, 57, 100)));
    auto before = sustainTrace (r.fake, 0xD400, 600);
    REQUIRE (! before.empty());
    CHECK (before.front() == 15);
    CHECK (before.back() == 11);
    REQUIRE (r.proc.link().pushEvent (msid::MidiEvent::cc (0, C64Link::kStringLevelCc, 64)));   // half: 8
    auto after = sustainTrace (r.fake, 0xD400, 150);
    REQUIRE (! after.empty());
    CHECK (after.back() == 8);
    r.proc.link().pushEvent (msid::MidiEvent::noteOff (0, 57));
    pump (100);
}

TEST_CASE ("the C64U stream stays in tune through a network hole", "[audio]")
{
    const std::vector<std::pair<double, double>> holes { { 2.0, 0.1 } };
    auto r = runStream (holes, 5.0);
    INFO ("underruns " << r.stats.underruns << ", snaps " << r.stats.snaps << ", buffer " << r.stats.bufferMs
          << " ms of " << r.stats.targetMs << ", ratio " << r.stats.ratio);
    CHECK (r.stats.underruns >= 1);                              // the hole was felt
    CHECK (r.stats.bufferMs < r.stats.targetMs + 8.0);           // the burst didn't leave the latency high
    const double worst = worstDetune (r.out, holes);
    INFO ("worst detuning " << worst << " cents");
    CHECK (worst < 1.5);
    WARN ("one hole: " << r.stats.underruns << " underrun(s), buffer " << r.stats.bufferMs << " ms of " << r.stats.targetMs
          << ", worst detuning " << worst << " cents");
}

namespace {
const char* kUsersMixer = "{ \"Audio Mixer\" : { \"Vol Socket 1\" : \" 0 dB\", \"Vol Socket 2\" : \"+3 dB\", "
                          "\"Pan UltiSID 1\" : \"Center\", \"Pan UltiSID 2\" : \"Center\", "
                          "\"Pan Socket 1\" : \"Left 3\", \"Pan Socket 2\" : \"Right 3\" }, \"errors\" : [  ] }";

struct MixerRig
{
    FakeC64U fake;
    std::unique_ptr<SidStringProcessor> proc;
    juce::String host;

    explicit MixerRig (bool mono)
    {
        fake.configs["Audio%20Mixer"] = kUsersMixer;
        host = "127.0.0.1:" + juce::String (fake.port);
        open (mono);
    }
    void open (bool mono)
    {
        proc = std::make_unique<SidStringProcessor>();
        setMono (mono);
        LinkSettings s;
        s.host = host;
        s.transport = "http";
        proc->link().setSettings (s);
        REQUIRE (waitFor ([&] { return proc->link().status().state == LinkStatus::State::connected; }));
    }
    void setMono (bool mono)
    {
        auto* c = proc->apvts.getParameter ("c64audio");
        c->setValueNotifyingHost (c->convertTo0to1 (mono ? 0.0f : 1.0f));
        proc->link().setMonoOut (mono);   // (the processor passes it on in processBlock)
    }
    std::string pan (int socket) { return fake.config ("Audio%20Mixer", "Pan Socket " + std::to_string (socket)); }
    msid::ConfigItems saved() { return sidrestore::load (juce::String (mixerpan::restoreKey (host.toStdString()))); }
};
} // namespace

TEST_CASE ("C64 audio Mono centres the C64U's SID pans while connected and puts them back", "[link]")
{
    sidrestore::fileOverride().deleteFile();
    MixerRig r (true);
    REQUIRE (waitFor ([&] { return r.pan (1) == "Center" && r.pan (2) == "Center"; }));
    CHECK (r.saved() == msid::ConfigItems { { "Pan Socket 1", "Left 3" }, { "Pan Socket 2", "Right 3" },
                                            { "Pan UltiSID 1", "Center" }, { "Pan UltiSID 2", "Center" } });
    CHECK_THAT (r.proc->link().status().sids.toStdString(), ContainsSubstring ("SIDs centred"));
    // only the pans that weren't centred were sent
    int sent = 0;
    for (auto& [item, value] : r.fake.configPuts)
        sent += item.rfind ("Pan ", 0) == 0 ? 1 : 0;
    CHECK (sent == 2);

    // Stereo: put back, restore file cleared
    r.setMono (false);
    REQUIRE (waitFor ([&] { return r.pan (1) == "Left 3" && r.pan (2) == "Right 3"; }));
    CHECK (r.saved().empty());

    // Mono again, then the app closes: put back
    r.setMono (true);
    REQUIRE (waitFor ([&] { return r.pan (1) == "Center"; }));
    r.proc.reset();
    CHECK (r.pan (1) == "Left 3");
    CHECK (r.pan (2) == "Right 3");
    CHECK (r.saved().empty());
}

TEST_CASE ("C64 audio: pans left centred by a run that was killed are put back on the next connect", "[link]")
{
    sidrestore::fileOverride().deleteFile();
    FakeC64U fake;
    fake.configs["Audio%20Mixer"] = "{ \"Audio Mixer\" : { \"Pan Socket 1\" : \"Center\", \"Pan Socket 2\" : \"Center\", "
                                    "\"Pan UltiSID 1\" : \"Center\", \"Pan UltiSID 2\" : \"Center\" }, \"errors\" : [  ] }";
    const juce::String host = "127.0.0.1:" + juce::String (fake.port);
    sidrestore::save (juce::String (mixerpan::restoreKey (host.toStdString())), { { "Pan Socket 1", "Left 3" }, { "Pan Socket 2", "Right 3" } });
    SidStringProcessor p;
    auto* c = p.apvts.getParameter ("c64audio");
    c->setValueNotifyingHost (c->convertTo0to1 (1.0f));   // Stereo now
    p.link().setMonoOut (false);
    LinkSettings s;
    s.host = host;
    s.transport = "http";
    p.link().setSettings (s);
    REQUIRE (waitFor ([&] { return fake.config ("Audio%20Mixer", "Pan Socket 1") == "Left 3"; }));
    CHECK (fake.config ("Audio%20Mixer", "Pan Socket 2") == "Right 3");
    CHECK (sidrestore::load (juce::String (mixerpan::restoreKey (host.toStdString()))).empty());
}

TEST_CASE ("C64 audio Mono puts the stream in the middle; Stereo keeps its sides", "[audio]")
{
    // the C64U pans SID 1 left: a note on it, alone in the left channel of the stream
    for (int stereo : { 0, 1 })
    {
        DYNAMIC_SECTION ((stereo ? "Stereo" : "Mono"))
        {
            FakeC64U fake;
            SidStringProcessor p;
            auto* c64 = p.apvts.getParameter ("c64audio");
            CHECK (c64->getCurrentValueAsText() == "Mono");   // the default
            c64->setValueNotifyingHost (c64->convertTo0to1 ((float) stereo));
            p.apvts.getParameter ("dry")->setValueNotifyingHost (0.0f);
            const int block = 128;
            p.prepareToPlay (48000.0, block);
            auto& rx = p.link().audioStream();
            juce::String err;
            REQUIRE (rx.start ("127.0.0.1", fake.port, "", err));
            juce::DatagramSocket udp;
            uint16_t seq = 0;
            uint64_t frames = 0, sent = 0;
            const double src = AudioStreamReceiver::kNominalRate;
            double peakL = 0, peakR = 0;
            juce::AudioBuffer<float> buf (2, block);
            juce::MidiBuffer mb;
            for (double t = 0; t < 0.5; t += block / 48000.0)
            {
                while ((double) frames < (t + 0.004) * src)
                {
                    uint8_t pkt[2 + 192 * 4] {};
                    pkt[0] = (uint8_t) (seq & 0xFF);
                    pkt[1] = (uint8_t) (seq >> 8);
                    ++seq;
                    for (int i = 0; i < 192; ++i)
                    {
                        auto v = (int16_t) std::lround (16000.0 * std::sin (2.0 * M_PI * 440.0 * (double) (frames + (uint64_t) i) / src));
                        pkt[2 + i * 4] = (uint8_t) (v & 0xFF);
                        pkt[3 + i * 4] = (uint8_t) ((uint16_t) v >> 8);   // left only
                    }
                    frames += 192;
                    ++sent;
                    udp.write ("127.0.0.1", rx.stats().port, pkt, (int) sizeof pkt);
                }
                // UDP on localhost can still drop a packet on a busy machine (GitHub's Windows
                // runner did): wait for it a while, but don't fail on one; the total is checked below
                waitFor ([&] { return rx.stats().packets >= sent; }, 200);
                buf.clear();
                p.processBlock (buf, mb);
                if (t > 0.2)
                {
                    peakL = std::max (peakL, (double) buf.getMagnitude (0, 0, block));
                    peakR = std::max (peakR, (double) buf.getMagnitude (1, 0, block));
                }
            }
            REQUIRE (rx.stats().packets >= sent * 9 / 10);
            rx.stop (false);
            INFO ("peaks: left " << peakL << ", right " << peakR);
            if (stereo)
            {
                CHECK (peakL > 0.4);
                CHECK (peakR < 0.01);
            }
            else
            {
                CHECK (peakL > 0.2);
                CHECK_THAT (peakR, WithinAbs (peakL, 0.01));
                CHECK (peakL < 0.3);   // the average of the two sides: half the left alone
            }
        }
    }
}

TEST_CASE ("the C64U stream's buffer grows to ride over repeated late packets", "[audio]")
{
    // a 25 ms hole every 0.7 s (the real stream: clusters up to ~30 ms late a few times in 30 s)
    std::vector<std::pair<double, double>> holes;
    for (double t = 1.0; t < 7.0; t += 0.7)
        holes.push_back ({ t, 0.025 });
    auto r = runStream (holes, 8.0);
    INFO ("underruns " << r.stats.underruns << ", buffer " << r.stats.bufferMs << " ms of " << r.stats.targetMs);
    CHECK (r.stats.underruns <= 3);   // the target grows past the holes after a few
    CHECK (r.stats.targetMs >= 30.0);
    CHECK (r.stats.targetMs <= AudioStreamReceiver::kMaxTargetMs);
    for (double at : r.underrunAt)
        CHECK (at < 4.0);
    const double worst = worstDetune (r.out, holes);
    INFO ("worst detuning " << worst << " cents");
    CHECK (worst < 1.5);
    WARN ("repeated holes: " << r.stats.underruns << " underrun(s), target now " << r.stats.targetMs << " ms, worst detuning "
          << worst << " cents");
}

TEST_CASE ("state round trip keeps the C64U settings and the dry level", "[link]")
{
    juce::MemoryBlock blob;
    {
        SidStringProcessor p;
        LinkSettings s;
        s.host = "10.0.0.99";
        s.voices = "24";
        s.video = "NTSC";
        p.link().setSettings (s);
        auto* dry = p.apvts.getParameter ("dry");
        dry->setValueNotifyingHost (dry->convertTo0to1 (40.0f));
        p.getStateInformation (blob);
    }
    SidStringProcessor p;
    p.setStateInformation (blob.getData(), (int) blob.getSize());
    auto s = p.link().getSettings();
    CHECK (s.host == "10.0.0.99");
    CHECK (s.voices == "24");
    CHECK (s.video == "NTSC");
    auto* dry = p.apvts.getParameter ("dry");
    CHECK (dry->convertFrom0to1 (dry->getValue()) == 40.0f);
}

TEST_CASE ("the editor opens (and renders SIDSTRING_SNAPSHOT pages)", "[editor]")
{
    Rig r;
    std::unique_ptr<juce::AudioProcessorEditor> ed (r.proc.createEditor());
    auto* editor = dynamic_cast<SidStringEditor*> (ed.get());
    REQUIRE (editor != nullptr);
    pump (200);
    auto shot = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_SNAPSHOT", {});
    if (shot.isNotEmpty())
    {
        auto save = [&] (const juce::String& path) {
            pump (300);
            auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
            juce::File out (path);
            out.deleteFile();
            juce::FileOutputStream os (out);
            REQUIRE (juce::PNGImageFormat().writeImageToStream (img, os));
        };
        editor->showTab (SidStringEditor::Tab::setup);
        save (shot.replace (".png", "-setup.png"));
        editor->showTab (SidStringEditor::Tab::play);
        runSine (r.proc, 0.25f);
        // a pick on A4 (5th fret of the high E), so the readout shows a note
        auto take = sstr::test::synthTake ({ 69 }, 48000.0, 1.0, 2);
        r.proc.prepareToPlay (48000.0, 256);
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer mb;
        const size_t upTo = (size_t) take.truth[0].first + 12000;
        for (size_t i = 0; i + 256 <= upTo; i += 256)
        {
            buf.clear();
            buf.copyFrom (0, 0, take.signal.data() + i, 256);
            r.proc.processBlock (buf, mb);
        }
        save (shot.replace (".png", "-play.png"));
    }
}

// ------------------------------------------------------------------ Match the SIDs

namespace {

msid::Preset presetAt (int volume, const char* name = "Test")
{
    msid::Preset p;
    p.name = name;
    p.waveform = "saw";
    p.filterMode = "lp";
    p.filterVoices = true;
    p.cutoff = 1000;
    p.volume = volume;
    return p;
}

} // namespace

TEST_CASE ("match the SIDs: every sound down to the quietest that holds, alike on both SIDs", "[match]")
{
    // four sounds as levels on two chips: socket gains, what a pick's envelope takes off, and
    // whether the sound holds; the volume step isn't linear (v^1.4)
    struct Model
    {
        double g[4][2] { { 2.0, 2.0 }, { 1.0, 0.6 }, { 1.4, 2.0 }, { 0.8, 0.5 } };
        int calls = 0;
        double operator() (int sound, int socket, int volume)
        {
            ++calls;
            return 20.0 * std::log10 (g[sound][socket - 1] * std::pow (volume / 15.0, 1.4));
        }
    } m;
    std::vector<msid::Preset> presets { presetAt (5, "Lead"), presetAt (15, "Bass"), presetAt (12, "Organ"), presetAt (15, "Pluck") };
    std::vector<sidmatch::SoundInfo> info { { 0.0, true }, { -1.0, true }, { 0.0, true }, { -6.0, false } };
    std::vector<std::pair<int, bool>> seen;
    auto r = sidmatch::levelSounds (presets, info, std::ref (m), [&] (int k, bool lev) { seen.emplace_back (k, lev); });
    REQUIRE (r);
    REQUIRE (r->size() == 4);
    auto& lead = (*r)[0];
    auto& bass = (*r)[1];
    auto& organ = (*r)[2];
    auto& pluck = (*r)[3];
    // Bass on its quieter SID at 15 is the quietest that holds: the others come down to it
    CHECK (bass.volume[1] == 15);
    CHECK (bass.volume[0] < 15);
    CHECK_THAT (bass.before, WithinAbs (20 * std::log10 (1.0 / 0.6), 0.01));
    for (auto* s : { &lead, &bass, &organ })
    {
        INFO (s->name << ": volumes " << s->volume[0] << " / " << s->volume[1] << ", level " << s->level << ", after " << s->after);
        CHECK (std::abs (s->level) < 1.5);
        CHECK (std::abs (s->after) < 1.0);
        CHECK (s->settings == sidmatch::settingsOf (presets[(size_t) (s - &(*r)[0])]));
    }
    CHECK (lead.volume[0] < 8);
    CHECK (organ.volume[1] < organ.volume[0]);   // Organ's SID 2 is the louder
    // Pluck dies away and can't reach them: it doesn't hold them down, and is alike on both SIDs
    INFO ("Pluck: volumes " << pluck.volume[0] << " / " << pluck.volume[1] << ", level " << pluck.level);
    CHECK (pluck.level < -1.0);
    CHECK (pluck.volume[1] == 15);
    CHECK (std::abs (pluck.after) < 1.5);
    // each sound at 15 first, then each one's volumes
    REQUIRE (seen.size() == 8);
    CHECK (seen[0] == std::pair<int, bool> { 0, false });
    CHECK (seen[4] == std::pair<int, bool> { 0, true });
    CHECK (m.calls < 30);

    SECTION ("two SIDs that would round apart come together, the level second")
    {
        // coarse steps (v^3 near the bottom): each socket's closest alone can sit a step apart
        struct Coarse
        {
            double operator() (int sound, int socket, int volume) const
            {
                const double g = sound == 0 ? (socket == 1 ? 2.2 : 2.6) : (socket == 1 ? 1.0 : 0.5);
                return 20.0 * std::log10 (g * std::pow (volume / 15.0, 3.0));
            }
        };
        std::vector<msid::Preset> two { presetAt (4, "Lead"), presetAt (15, "Bass") };
        std::vector<sidmatch::SoundInfo> both { { 0.0, true }, { 0.0, true } };
        auto c = sidmatch::levelSounds (two, both, Coarse {});
        REQUIRE (c);
        INFO ("Lead: volumes " << (*c)[0].volume[0] << " / " << (*c)[0].volume[1] << ", level " << (*c)[0].level
                               << ", after " << (*c)[0].after);
        CHECK (std::abs ((*c)[0].after) < 1.5);
    }

    SECTION ("a measurement that stops (NaN) gives nothing")
    {
        int n = 0;
        auto stopped = sidmatch::levelSounds (presets, info, [&] (int, int, int) { return ++n > 5 ? std::nan ("") : -3.0 * n; });
        CHECK (! stopped);
    }
}

TEST_CASE ("match the SIDs: used only for the same chips and sound, Mono on SID 1's; kept per C64U", "[match]")
{
    std::vector<msid::Preset> presets { presetAt (15, "A"), presetAt (12, "B") };
    sidmatch::Result r;
    r.chips = "socket 1 (6581), socket 2 (6581)";
    r.when = juce::Time::getCurrentTime();
    r.levelled = true;
    sidmatch::Sound a;
    a.name = "A";
    a.settings = sidmatch::settingsOf (presets[0]);
    a.volume[0] = 9;
    a.volume[1] = 15;
    a.before = 4.4;
    a.after = 0.1;
    a.level = -0.2;
    r.sounds.push_back (a);
    const auto chips = r.chips;
    CHECK (sidmatch::volumeFor (r, chips, presets, 0, 1, 2) == 9);    // Fifths, socket 1
    CHECK (sidmatch::volumeFor (r, chips, presets, 0, 2, 2) == 15);
    CHECK (sidmatch::volumeFor (r, chips, presets, 0, 1, 0) == 9);    // Mono: SID 1's
    auto older = r;
    older.levelled = false;   // a match from before the sounds were evened out
    CHECK (sidmatch::volumeFor (older, chips, presets, 0, 1, 2) == 9);
    CHECK (sidmatch::volumeFor (older, chips, presets, 0, 1, 0) == 15);   // not in Mono: its own
    CHECK_THAT (sidmatch::summary (older, chips, presets).toStdString(), ContainsSubstring ("even out the sounds"));
    CHECK (sidmatch::volumeFor (r, chips, presets, 0, 0, 2) == 15);   // not a socket's chip
    CHECK (sidmatch::volumeFor (r, "socket 1 (8580), socket 2 (6581)", presets, 0, 1, 2) == 15);
    CHECK (sidmatch::volumeFor (r, chips, presets, 1, 1, 2) == 12);   // never matched
    auto changed = presets;
    changed[0].cutoff = 900;
    CHECK (sidmatch::volumeFor (r, chips, changed, 0, 1, 2) == 15);   // the sound has changed since
    CHECK_THAT (sidmatch::summary (r, chips, changed).toStdString(), ContainsSubstring ("changed since"));
    CHECK_THAT (sidmatch::summary (r, "socket 1 (8580)", presets).toStdString(), ContainsSubstring ("other chips"));

    sidmatch::save ("192.168.2.64", r);
    sidmatch::save ("other", {});
    auto back = sidmatch::load ("192.168.2.64");
    REQUIRE (back.sounds.size() == 1);
    CHECK (back.chips == chips);
    CHECK (back.sounds[0].volume[0] == 9);
    CHECK (back.sounds[0].settings == a.settings);
    CHECK (back.levelled);
    CHECK_THAT (back.sounds[0].level, WithinAbs (-0.2, 0.001));
    CHECK (sidmatch::volumeFor (back, chips, presets, 0, 1, 1) == 9);
    CHECK (sidmatch::load ("nobody").empty());
    sidmatch::fileOverride().deleteFile();
}

TEST_CASE ("match the SIDs: the level leaves out the DC", "[match]")
{
    AudioStreamReceiver::Energy a, b;
    b.frames = 1000;
    for (int i = 0; i < 1000; ++i)
        for (int c = 0; c < 2; ++c)
        {
            const double v = 0.3 + (i % 2 ? 0.1 : -0.1);   // a square of 0.1 on 0.3 of DC
            b.sum[c] += v;
            b.sumSq[c] += v * v;
        }
    CHECK_THAT (sidmatch::levelDb (a, b), WithinAbs (-20.0, 0.01));
    CHECK (sidmatch::levelDb (b, b) < -199.0);   // nothing in between: -200
}

// The whole match against the fake C64U, with a fake audio stream: each SID's level from its
// registers (volume, gates, filter routing), socket 2's filter 4.4 dB quieter, plus DC that
// moves with the volume, as a 6581's does.
TEST_CASE ("match the SIDs: against the fake C64U and its stream, then played in Fifths and Mono", "[match]")
{
    FakeC64U fake;
    SidStringProcessor proc;
    LinkSettings s;
    s.host = "127.0.0.1:" + juce::String (fake.port);
    s.transport = "http";
    s.hearC64 = false;   // the match starts the stream for itself
    proc.link().setSettings (s);
    proc.link().matchTimeScale = 0.4;
    REQUIRE (waitFor ([&] { return proc.link().status().state == LinkStatus::State::connected; }));
    REQUIRE (waitFor ([&] { return proc.link().matchState().possible; }));
    CHECK_THAT (proc.link().matchState().text.toStdString(), ContainsSubstring ("Not matched yet"));

    std::atomic<bool> run { true };
    std::thread stream ([&] {
        auto sock = msid::net::open (SOCK_DGRAM);
        uint8_t pkt[2 + 192 * 4];
        uint16_t seq = 0;
        juce::Random rnd (7);
        while (run)
        {
            std::this_thread::sleep_for (std::chrono::microseconds (4000));
            const int port = proc.link().audioStream().isActive() ? proc.link().audioStream().stats().port : 0;
            if (port == 0)
                continue;
            double amp = 0, dc = 0;
            for (int sid = 0; sid < 2; ++sid)
            {
                const int b = sid == 0 ? 0xD400 : 0xD420;
                const int vol = fake.at (b + 0x18) & 15;
                const bool gated = (fake.at (b + 4) & 1) || (fake.at (b + 11) & 1) || (fake.at (b + 18) & 1);
                const bool filtered = (fake.at (b + 0x17) & 7) != 0;
                const double gain = sid == 1 && filtered ? 0.6 : 1.0;
                amp += gated ? 0.2 * gain * vol / 15.0 : 0.0;
                dc += 0.05 * vol / 15.0;
            }
            pkt[0] = (uint8_t) seq;
            pkt[1] = (uint8_t) (seq >> 8);
            ++seq;
            for (int i = 0; i < 192; ++i)
            {
                const double v = dc + ((i / 24) % 2 ? amp : -amp) + (rnd.nextDouble() - 0.5) * 1e-4;
                const auto x = (int16_t) juce::jlimit (-32768.0, 32767.0, v * 32768.0);
                for (int c = 0; c < 2; ++c)
                {
                    pkt[2 + i * 4 + c * 2] = (uint8_t) (x & 0xFF);
                    pkt[3 + i * 4 + c * 2] = (uint8_t) ((uint16_t) x >> 8);
                }
            }
            sockaddr_in to {};
            msid::net::resolve ("127.0.0.1", port, to);
            msid::net::sendTo (sock, pkt, sizeof pkt, to);
        }
        msid::net::close (sock);
    });

    proc.link().startMatch();
    REQUIRE (waitFor ([&] { return proc.link().matchState().running; }, 3000));
    const bool done = waitFor ([&] { return ! proc.link().matchState().running; }, 60000);
    run = false;
    stream.join();
    REQUIRE (done);
    auto m = proc.link().matchState();
    INFO (m.text << "\n" << m.tip);
    CHECK (! m.problem);
    CHECK_THAT (m.text.toStdString(), ContainsSubstring ("Matched"));
    CHECK (! proc.link().audioStream().isActive());   // the stream was only for the match

    auto r = sidmatch::load (s.host);
    const auto& presets = sounds::presets();
    REQUIRE (r.sounds.size() == presets.size());
    CHECK (r.levelled);
    // the fake's chips: SID 2 0.6 x through the filter, every sound alike otherwise, so the
    // quietest that holds is a filtered one (Synth Bass: the lowest sustain) on SID 2 at 15
    CHECK (r.sounds[4].volume[1] == 15);
    for (size_t k = 0; k < presets.size(); ++k)
    {
        const auto& got = r.sounds[k];
        INFO (got.name << ": volumes " << got.volume[0] << " / " << got.volume[1] << ", level " << got.level << ", after " << got.after);
        CHECK (std::abs (got.after) < 1.5);
        if (sounds::holds ((int) k))
            CHECK (std::abs (got.level) < 1.0);
        else
            CHECK (got.level < 0.5);
        if (sounds::usesFilter ((int) k))
            CHECK_THAT (got.before, WithinAbs (4.4, 0.3));
        else
            CHECK (std::abs (got.before) < 0.3);
    }

    // Fuzz Saw in Fifths, and in Mono: each socket at the match's volume
    const int v1 = r.sounds[1].volume[0], v2 = r.sounds[1].volume[1];
    proc.link().setSynth (1, 2, 0);
    CHECK (waitFor ([&] { return (fake.at (0xD418) & 0x0F) == v1 && (fake.at (0xD438) & 0x0F) == v2; }));
    proc.link().setSynth (0, 0, 0);
    CHECK (waitFor ([&] { return (fake.at (0xD418) & 0x0F) == r.sounds[0].volume[0]; }));
    proc.link().setSynth (1, 0, 0);
    CHECK (waitFor ([&] { return (fake.at (0xD418) & 0x0F) == v1; }));
    sidmatch::fileOverride().deleteFile();
}

int main (int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    // never the user's real theme or C64U restore file
    auto tmp = juce::File::getSpecialLocation (juce::File::tempDirectory);
    ui::themeFileOverride() = tmp.getChildFile ("sidstring-test.theme");
    ui::themeFileOverride().deleteFile();
    sidrestore::fileOverride() = tmp.getChildFile ("sidstring-test.c64u-restore");
    sidrestore::fileOverride().deleteFile();
    sidmatch::fileOverride() = tmp.getChildFile ("sidstring-test.sid-match");
    sidmatch::fileOverride().deleteFile();
    return Catch::Session().run (argc, argv);
}

// Not run by default: Match the SIDs on the real C64U at SIDSTRING_HW_HOST (the result goes to the
// tests' own file, not SIDstring's).
TEST_CASE ("hardware: match the SIDs", "[.hardware]")
{
    auto host = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_HW_HOST", {});
    if (host.isEmpty())
        SKIP ("set SIDSTRING_HW_HOST");
    SidStringProcessor p;
    LinkSettings s;
    s.host = host;
    p.link().setSettings (s);
    REQUIRE (waitFor ([&] { return p.link().matchState().possible; }, 10000));
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    p.link().startMatch();
    REQUIRE (waitFor ([&] { return p.link().matchState().running; }, 5000));
    juce::String last;
    while (p.link().matchState().running && juce::Time::getMillisecondCounterHiRes() - t0 < 180000)
    {
        if (auto t = p.link().matchState().text; t != last)
            std::fprintf (stderr, "%5.1f s  %s\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, (last = t).toRawUTF8());
        pump (50);
    }
    auto m = p.link().matchState();
    std::fprintf (stderr, "%5.1f s  %s\n%s\n", (juce::Time::getMillisecondCounterHiRes() - t0) / 1000.0, m.text.toRawUTF8(), m.tip.toRawUTF8());
    CHECK (! m.running);
    CHECK (! m.problem);
}

// Not run by default: the real C64U at SIDSTRING_HW_HOST, over DMA. The test note must come back
// through the C64U's audio stream into SIDstring's own output, at 440 Hz.
//   sidstring-tests "[.hardware]"
TEST_CASE ("hardware: test note through DMA and back through the audio stream", "[.hardware]")
{
    auto host = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_HW_HOST", {});
    if (host.isEmpty())
        SKIP ("set SIDSTRING_HW_HOST");
    SidStringProcessor p;
    auto* dry = p.apvts.getParameter ("dry");
    dry->setValueNotifyingHost (0.0f);   // only the C64 in the output
    p.prepareToPlay (48000.0, 256);
    LinkSettings s;
    s.host = host;
    s.hearC64 = true;
    p.link().setSettings (s);
    REQUIRE (waitFor ([&] { return p.link().status().state == LinkStatus::State::connected; }, 8000));
    CHECK (p.link().status().via == "DMA");
    REQUIRE (waitFor ([&] { return p.link().status().audio.startsWith ("C64 audio") && p.link().status().audio.contains ("buffer"); }, 5000));

    // render in real time while the note plays; collect the output
    std::vector<float> out;
    juce::AudioBuffer<float> buf (2, 256);
    juce::MidiBuffer mb;
    auto block = [&] {
        buf.clear();
        p.processBlock (buf, mb);
        out.insert (out.end(), buf.getReadPointer (0), buf.getReadPointer (0) + 256);
        pump (5);   // ~5.3 ms of audio per block
    };
    for (int i = 0; i < 60; ++i) block();
    p.link().testNote();
    for (int i = 0; i < 200; ++i) block();

    // where it sounds: the loudest 200 ms; its pitch by zero crossings
    size_t win = 9600, best = 0;
    double bestE = 0;
    for (size_t at = 0; at + win < out.size(); at += 960)
    {
        double e = 0;
        for (size_t i = at; i < at + win; ++i) e += out[i] * out[i];
        if (e > bestE) { bestE = e; best = at; }
    }
    double rms = std::sqrt (bestE / (double) win);
    // the stream passes DC (a pulse wave has its own): count crossings of the mean, with hysteresis
    double mean = 0;
    for (size_t i = best; i < best + win; ++i) mean += out[i];
    mean /= (double) win;
    int crossings = 0;
    bool above = out[best] > mean;
    for (size_t i = best + 1; i < best + win; ++i)
    {
        double v = out[i] - mean;
        if (above && v < -0.3 * rms) { above = false; ++crossings; }
        else if (! above && v > 0.3 * rms) { above = true; ++crossings; }
    }
    double hz = crossings / 2.0 / ((double) win / 48000.0);
    INFO ("rms " << rms << ", " << hz << " Hz");
    CHECK (rms > 0.01);
    CHECK_THAT (hz, WithinAbs (440.0, 15.0));
    p.link().silence();
    pump (200);
}

// A guitar take through the guitar synth to the real C64U, in real time; the C64's stream comes
// back into the output. Writes a stereo WAV: left the guitar, right what the C64 played.
//   SIDSTRING_HW_HOST=192.168.2.64 SIDSTRING_HW_WAV=take.wav SIDSTRING_HW_OUT=out.wav
//   [SIDSTRING_HW_FROM=seconds SIDSTRING_HW_SECONDS=seconds SIDSTRING_HW_SOUND=index SIDSTRING_HW_BLOCK=samples]
TEST_CASE ("hardware: a guitar take plays the C64U", "[.hardware]")
{
    auto env = [] (const char* n) { return juce::SystemStats::getEnvironmentVariable (n, {}); };
    auto host = env ("SIDSTRING_HW_HOST"), wav = env ("SIDSTRING_HW_WAV"), outPath = env ("SIDSTRING_HW_OUT");
    if (host.isEmpty() || wav.isEmpty() || outPath.isEmpty())
        SKIP ("set SIDSTRING_HW_HOST, SIDSTRING_HW_WAV and SIDSTRING_HW_OUT");
    double rate = 0;
    auto x = sstr::test::loadWav (wav.toStdString(), rate);
    REQUIRE (! x.empty());
    REQUIRE (juce::approximatelyEqual (rate, 48000.0));
    const double from = env ("SIDSTRING_HW_FROM").getDoubleValue();
    const double secs = env ("SIDSTRING_HW_SECONDS").isEmpty() ? 30.0 : env ("SIDSTRING_HW_SECONDS").getDoubleValue();
    const int n = env ("SIDSTRING_HW_BLOCK").isEmpty() ? 128 : env ("SIDSTRING_HW_BLOCK").getIntValue();
    const size_t start = std::min (x.size(), (size_t) (from * rate)), end = std::min (x.size(), start + (size_t) (secs * rate));

    SidStringProcessor p;
    p.apvts.getParameter ("dry")->setValueNotifyingHost (0.0f);
    if (auto snd = env ("SIDSTRING_HW_SOUND"); snd.isNotEmpty())
    {
        auto* sp = p.apvts.getParameter ("sound");
        sp->setValueNotifyingHost (sp->convertTo0to1 ((float) snd.getIntValue()));
    }
    p.prepareToPlay (rate, n);
    LinkSettings s;
    s.host = host;
    s.hearC64 = true;
    p.link().setSettings (s);
    REQUIRE (waitFor ([&] { return p.link().status().state == LinkStatus::State::connected; }, 8000));
    REQUIRE (waitFor ([&] { return p.link().status().audio.contains ("buffer"); }, 5000));
    pump (500);

    juce::AudioBuffer<float> rec (2, (int) (end - start));
    juce::AudioBuffer<float> buf (2, n);
    juce::MidiBuffer mb;
    int notesOn = 0, last = -1;
    // SIDSTRING_HW_CLOCKLOG=file: each block's first sample (in the WAV) and CLOCK_MONOTONIC_RAW just
    // before it is processed, to line the take up with a recording of the C64U's analog out
    std::unique_ptr<juce::FileOutputStream> clockLog;
    if (auto cl = env ("SIDSTRING_HW_CLOCKLOG"); cl.isNotEmpty())
    {
        juce::File (cl).deleteFile();
        clockLog = std::make_unique<juce::FileOutputStream> (juce::File (cl));
    }
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    for (size_t at = start; at + (size_t) n <= end; at += (size_t) n)
    {
        buf.clear();
        buf.copyFrom (0, 0, x.data() + at, n);
        rec.copyFrom (0, (int) (at - start), x.data() + at, n);
        if (clockLog)
        {
            *clockLog << juce::String ((juce::int64) at) << " " << juce::String (monoSeconds(), 6) << "\n";
        }
        p.processBlock (buf, mb);
        rec.copyFrom (1, (int) (at - start), buf, 0, 0, n);
        int now = p.heard().sidNote;
        if (now >= 0 && now != last)
            ++notesOn;
        last = now;
        // real time: wait until this block's audio would have played
        const double due = t0 + 1000.0 * (double) (at + (size_t) n - start) / rate;
        while (juce::Time::getMillisecondCounterHiRes() < due)
            pump (1);
    }
    p.link().silence();
    pump (300);
    auto st = p.link().status();
    INFO (notesOn << " notes; " << st.writesPerSec << " writes/s, " << st.errors << " errors; " << st.audio);
    CHECK (notesOn > 0);
    CHECK (st.errors == 0);

    juce::File out (outPath);
    out.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::OutputStream> os (out.createOutputStream());
    REQUIRE (os != nullptr);
    auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24));
    REQUIRE (w != nullptr);
    w->writeFromAudioSampleBuffer (rec, 0, rec.getNumSamples());
    WARN (notesOn << " notes played; " << st.via << ", " << st.errors << " errors; wrote " << outPath);
}

// Notes straight into the engine (no tracker), recorded from the C64's stream: what the SID path
// itself does to pitch. SIDSTRING_HW_HOST, SIDSTRING_HW_OUT (mono WAV); 0.3 s gap, 1 s per note.
TEST_CASE ("hardware: fixed notes without the tracker", "[.hardware]")
{
    auto env = [] (const char* n) { return juce::SystemStats::getEnvironmentVariable (n, {}); };
    auto host = env ("SIDSTRING_HW_HOST"), outPath = env ("SIDSTRING_HW_OUT");
    if (host.isEmpty() || outPath.isEmpty())
        SKIP ("set SIDSTRING_HW_HOST and SIDSTRING_HW_OUT");
    juce::StringArray noteList;
    noteList.addTokens (env ("SIDSTRING_HW_NOTES").isEmpty() ? "40,45,50,55,59,64,69,76" : env ("SIDSTRING_HW_NOTES"), ",", {});
    // SIDSTRING_HW_MATCH=file: Match the SIDs' volumes from that file (a copy of the user's
    // SIDstring.sid-match; this test only reads it), as SIDstring plays them. Otherwise the tests' own
    // file, empty: each sound at its own volume on both SIDs.
    if (auto m = env ("SIDSTRING_HW_MATCH"); m.isNotEmpty())
        sidmatch::fileOverride() = juce::File (m);
    SidStringProcessor p;
    p.apvts.getParameter ("dry")->setValueNotifyingHost (0.0f);
    p.apvts.getParameter ("synth")->setValueNotifyingHost (0.0f);   // nothing from the (silent) input
    if (auto snd = env ("SIDSTRING_HW_SOUND"); snd.isNotEmpty())   // sounds::presets() index
    {
        auto* sp = p.apvts.getParameter ("sound");
        sp->setValueNotifyingHost (sp->convertTo0to1 ((float) snd.getIntValue()));
    }
    if (auto vm = env ("SIDSTRING_HW_VOICES"); vm.isNotEmpty())   // sounds::voiceModes() index
    {
        auto* vp = p.apvts.getParameter ("voices");
        vp->setValueNotifyingHost (vp->convertTo0to1 ((float) vm.getIntValue()));
    }
    const int n = 256;
    p.prepareToPlay (48000.0, n);
    LinkSettings s;
    s.host = host;
    s.hearC64 = true;
    p.link().setSettings (s);
    REQUIRE (waitFor ([&] { return p.link().status().state == LinkStatus::State::connected; }, 8000));
    REQUIRE (waitFor ([&] { return p.link().status().audio.contains ("buffer"); }, 5000));
    pump (500);
    std::vector<float> out;
    juce::AudioBuffer<float> buf (2, n);
    juce::MidiBuffer mb;
    const double t0 = juce::Time::getMillisecondCounterHiRes();
    size_t done = 0;
    auto run = [&] (double secs) {
        for (int b = 0; b < (int) (secs * 48000 / n); ++b)
        {
            buf.clear();
            p.processBlock (buf, mb);
            out.insert (out.end(), buf.getReadPointer (0), buf.getReadPointer (0) + n);
            done += (size_t) n;
            while (juce::Time::getMillisecondCounterHiRes() < t0 + 1000.0 * (double) done / 48000.0)
                pump (1);
        }
    };
    auto log = [&] {
        auto a = p.link().audioStream().stats();
        std::fprintf (stderr, "t %5.2f s: buffer %5.1f ms, ratio %+.4f %%, underruns %llu, lost %llu\n", (double) done / 48000.0,
                      a.bufferMs, (a.ratio - 1.0) * 100.0, (unsigned long long) a.underruns, (unsigned long long) a.lost);
    };
    // SIDSTRING_HW_ROTATE=1: each note on the next SID (as the voicer does), held / gap seconds from
    // SIDSTRING_HW_HOLD / SIDSTRING_HW_GAP; SIDSTRING_HW_CLOCKLOG=file: each note-on's push time
    // (CLOCK_MONOTONIC_RAW), to time it at the C64U's analog out
    const bool rotate = env ("SIDSTRING_HW_ROTATE") == "1";
    const double hold = env ("SIDSTRING_HW_HOLD").isEmpty() ? 1.0 : env ("SIDSTRING_HW_HOLD").getDoubleValue();
    const double gap = env ("SIDSTRING_HW_GAP").isEmpty() ? 0.3 : env ("SIDSTRING_HW_GAP").getDoubleValue();
    std::unique_ptr<juce::FileOutputStream> clockLog;
    if (auto cl = env ("SIDSTRING_HW_CLOCKLOG"); cl.isNotEmpty())
    {
        juce::File (cl).deleteFile();
        clockLog = std::make_unique<juce::FileOutputStream> (juce::File (cl));
    }
    run (0.3);
    int k = 0;
    for (auto& t : noteList)
    {
        log();
        const int ch = rotate ? k++ % juce::jmax (1, p.link().channels()) : 0;
        if (clockLog)
        {
            *clockLog << juce::String (monoSeconds(), 6) << "\n";
        }
        p.link().pushEvent (msid::MidiEvent::noteOn (ch, t.getIntValue(), 127));
        run (hold);
        p.link().pushEvent (msid::MidiEvent::noteOff (ch, t.getIntValue()));
        run (gap);
    }
    log();
    p.link().silence();
    juce::File f (outPath);
    f.deleteFile();
    juce::AudioBuffer<float> rec (1, (int) out.size());
    rec.copyFrom (0, 0, out.data(), (int) out.size());
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::OutputStream> os (f.createOutputStream());
    REQUIRE (os != nullptr);
    auto w = fmt.createWriterFor (os, juce::AudioFormatWriterOptions().withSampleRate (48000.0).withNumChannels (1).withBitsPerSample (24));
    REQUIRE (w != nullptr);
    w->writeFromAudioSampleBuffer (rec, 0, rec.getNumSamples());
}

namespace {
/// A stand-in audio device: just enough for AudioProcessorPlayer::audioDeviceAboutToStart.
struct FakeDevice : juce::AudioIODevice
{
    int ins, outs;
    FakeDevice (int i, int o) : AudioIODevice ("Fake", "Fake"), ins (i), outs (o) {}
    juce::StringArray getOutputChannelNames() override { juce::StringArray a; for (int c = 0; c < outs; ++c) a.add ("Out " + juce::String (c + 1)); return a; }
    juce::StringArray getInputChannelNames() override { juce::StringArray a; for (int c = 0; c < ins; ++c) a.add ("In " + juce::String (c + 1)); return a; }
    juce::Array<double> getAvailableSampleRates() override { return { 48000.0 }; }
    juce::Array<int> getAvailableBufferSizes() override { return { 128 }; }
    int getDefaultBufferSize() override { return 128; }
    juce::String open (const juce::BigInteger&, const juce::BigInteger&, double, int) override { return {}; }
    void close() override {}
    bool isOpen() override { return true; }
    void start (juce::AudioIODeviceCallback*) override {}
    void stop() override {}
    bool isPlaying() override { return true; }
    juce::String getLastError() override { return {}; }
    int getCurrentBufferSizeSamples() override { return 128; }
    double getCurrentSampleRate() override { return 48000.0; }
    int getCurrentBitDepth() override { return 24; }
    juce::BigInteger getActiveOutputChannels() const override { juce::BigInteger b; b.setRange (0, outs, true); return b; }
    juce::BigInteger getActiveInputChannels() const override { juce::BigInteger b; b.setRange (0, ins, true); return b; }
    int getOutputLatencyInSamples() override { return 0; }
    int getInputLatencyInSamples() override { return 0; }
};
} // namespace

TEST_CASE ("standalone wiring: the guitar on either input comes out of both outputs", "[audio]")
{
    for (int guitarOn : { 0, 1 })
    {
        DYNAMIC_SECTION ("guitar on input " << guitarOn + 1)
        {
            SidStringProcessor p;
            juce::AudioProcessorPlayer player;
            player.setProcessor (&p);
            FakeDevice dev (2, 2);
            player.audioDeviceAboutToStart (&dev);
            const int n = 128;
            std::vector<float> in0 (n, 0.0f), in1 (n, 0.0f), out0 (n, 1.0f), out1 (n, 1.0f);
            for (int i = 0; i < n; ++i)
                (guitarOn == 0 ? in0 : in1)[(size_t) i] = 0.5f * std::sin (0.06f * (float) i);
            const float* ins[] = { in0.data(), in1.data() };
            float* outs[] = { out0.data(), out1.data() };
            for (int b = 0; b < 4; ++b)
                player.audioDeviceIOCallbackWithContext (ins, 2, outs, 2, n, {});
            auto peak = [] (const std::vector<float>& v) { float m = 0; for (auto x : v) m = std::max (m, std::abs (x)); return m; };
            INFO ("in buses " << p.getTotalNumInputChannels() << ", out buses " << p.getTotalNumOutputChannels());
            CHECK_THAT (peak (out0), WithinAbs (0.5, 0.02));
            CHECK_THAT (peak (out1), WithinAbs (0.5, 0.02));
            player.audioDeviceStopped();
            player.setProcessor (nullptr);
        }
    }
}

TEST_CASE ("Auto input keeps the guitar while the C64U's own audio on the other input is louder", "[audio]")
{
    // Input 1: a pick (A3, a dark and quiet one). Input 2: the C64U's audio out (direct
    // monitoring), louder than the guitar while the SID plays. Auto used to take the louder input
    // block by block, so the tracker heard the SID instead of the guitar.
    SidStringProcessor p;
    juce::AudioProcessorPlayer player;
    player.setProcessor (&p);
    FakeDevice dev (2, 2);
    player.audioDeviceAboutToStart (&dev);
    const double sr = 48000;
    const int n = 128;
    auto take = sstr::test::synthTake ({ 57 }, sr, 1.0, 3);
    for (auto& v : take.signal)
        v *= 0.1f;                                    // about -26 dBFS peaks
    const size_t pick = (size_t) take.truth[0].first;
    std::vector<float> c64 (take.signal.size(), 0.0f);
    for (size_t i = pick + (size_t) (0.03 * sr); i < pick + (size_t) (0.6 * sr) && i < c64.size(); ++i)
        c64[i] = 0.4f * (float) std::sin (2 * 3.141592653589793 * 220.0 * (double) i / sr);   // the SID, louder
    std::vector<float> out0 (n), out1 (n);
    float* outs[] = { out0.data(), out1.data() };
    std::set<int> heard;
    int sidNote = -1;
    for (size_t at = 0; at + n <= take.signal.size(); at += n)
    {
        const float* ins[] = { take.signal.data() + at, c64.data() + at };
        player.audioDeviceIOCallbackWithContext (ins, 2, outs, 2, n, {});
        heard.insert (p.hearingInput());
        if (p.heard().sidNote >= 0)
            sidNote = p.heard().sidNote;
    }
    CHECK (heard == std::set<int> { 0 });
    CHECK (sidNote == 57);

    // the guitar moves to input 2 (input 1 now quiet): Auto follows in the next quiet spell
    std::vector<float> silence (take.signal.size(), 0.0f);
    std::vector<float> guitar2 (take.signal.size(), 0.0f);
    for (size_t i = 0; i < guitar2.size(); ++i)
        guitar2[i] = 0.01f * (float) std::sin (0.03 * (double) i);   // hum on the guitar's cable
    for (size_t at = 0; at + n <= guitar2.size(); at += n)
    {
        const float* ins[] = { silence.data() + at, guitar2.data() + at };
        player.audioDeviceIOCallbackWithContext (ins, 2, outs, 2, n, {});
    }
    CHECK (p.hearingInput() == 1);
    player.audioDeviceStopped();
    player.setProcessor (nullptr);
}

TEST_CASE ("the pick sensitivity setting reaches the tracker", "[audio]")
{
    // a soft re-pick of a ringing A3: Low lets the note ring on, High plays it again
    auto notesPlayed = [] (int sensitivity) {
        SidStringProcessor p;
        auto* prm = p.apvts.getParameter ("sensitivity");
        prm->setValueNotifyingHost (prm->convertTo0to1 ((float) sensitivity));
        const double sr = 48000;
        p.prepareToPlay (sr, 256);
        std::mt19937 rng (9);
        auto a = sstr::test::karplusStrong (sstr::test::noteHz (57), 1.0, sr, rng);
        auto b = sstr::test::karplusStrong (sstr::test::noteHz (57), 1.0, sr, rng);
        std::vector<float> x ((size_t) (0.2 * sr), 0.0f);
        const size_t at = x.size();
        x.resize (at + a.size() + (size_t) (0.5 * sr), 0.0f);
        for (size_t i = 0; i < a.size(); ++i) x[at + i] += 0.5f * a[i];
        const size_t re = at + (size_t) (0.4 * sr);
        for (size_t i = 0; i < b.size() && re + i < x.size(); ++i) x[re + i] += 0.06f * b[i];
        juce::AudioBuffer<float> buf (2, 256);
        juce::MidiBuffer mb;
        for (size_t i = 0; i + 256 <= x.size(); i += 256)
        {
            buf.clear();
            buf.copyFrom (0, 0, x.data() + i, 256);
            p.processBlock (buf, mb);
        }
        return p.notesPlayed();
    };
    SidStringProcessor p;
    CHECK (p.apvts.getParameter ("sensitivity")->getCurrentValueAsText() == "Normal");
    CHECK (notesPlayed (0) == 1);   // Low
    CHECK (notesPlayed (2) == 2);   // High
}

// Not run by default: opens the real audio device the way the standalone app does (its saved
// "audioSetup" from SIDSTRING_SETTINGS, or the default device), plays a -60 dB 1 kHz tone for
// 3 s and prints what JUCE opened. Record the interface's loopback meanwhile to see it arrive.
//   sidstring-tests "[.device]"
TEST_CASE ("device: the standalone's audio setup plays out", "[.device]")
{
    std::unique_ptr<juce::XmlElement> saved;
    auto settingsPath = juce::SystemStats::getEnvironmentVariable ("SIDSTRING_SETTINGS", {});
    if (settingsPath.isNotEmpty())
        if (auto props = juce::parseXML (juce::File (settingsPath)))
            for (auto* v : props->getChildIterator())
                if (v->getStringAttribute ("name") == "audioSetup" && v->getFirstChildElement() != nullptr)
                    saved = std::make_unique<juce::XmlElement> (*v->getFirstChildElement());
    juce::AudioDeviceManager dm;
    auto err = dm.initialise (2, 2, saved.get(), true);
    INFO ("initialise: " << err);
    auto* dev = dm.getCurrentAudioDevice();
    REQUIRE (dev != nullptr);
    std::cout << "device " << dev->getName() << " (" << dev->getTypeName() << ")"
              << "  in " << dev->getActiveInputChannels().toString (2) << " of " << dev->getInputChannelNames().size()
              << "  out " << dev->getActiveOutputChannels().toString (2) << " of " << dev->getOutputChannelNames().size()
              << "  " << dev->getCurrentSampleRate() << " Hz / " << dev->getCurrentBufferSizeSamples() << std::endl;
    auto setup = dm.getAudioDeviceSetup();
    std::cout << "setup out '" << setup.outputDeviceName << "' in '" << setup.inputDeviceName << "'  defaultOut "
              << setup.useDefaultOutputChannels << " outChans " << setup.outputChannels.toString (2) << std::endl;

    struct Tone : juce::AudioIODeviceCallback
    {
        double phase = 0;
        std::atomic<int> calls { 0 }, outs { 0 };
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const* out, int numOut, int n,
                                               const juce::AudioIODeviceCallbackContext&) override
        {
            ++calls;
            outs = numOut;
            for (int i = 0; i < n; ++i)
            {
                auto v = (float) (0.001 * std::sin (phase));
                phase += juce::MathConstants<double>::twoPi * 1000.0 / 48000.0;
                for (int c = 0; c < numOut; ++c)
                    if (out[c] != nullptr) out[c][i] = v;
            }
        }
        void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
        void audioDeviceStopped() override {}
    } tone;
    dm.addAudioCallback (&tone);
    pump (3000);
    dm.removeAudioCallback (&tone);
    std::cout << "callbacks " << tone.calls.load() << ", output channels given to the callback " << tone.outs.load() << std::endl;
    CHECK (tone.outs.load() == 2);
}
