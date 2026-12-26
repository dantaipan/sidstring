#include "Report.h"
#include "Synth.h"

#include "sstr/Fft.h"
#include "sstr/GuitarVoicer.h"
#include "sstr/Mpm.h"
#include "sstr/NeckGuess.h"
#include "sstr/PitchTracker.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <filesystem>
#include <random>

using namespace sstr;
using Catch::Approx;

namespace {
double cents (double a, double b) { return 1200.0 * std::log2 (a / b); }
const std::vector<int> kOpenStrings { 40, 45, 50, 55, 59, 64 };   // E2 A2 D3 G3 B3 E4
} // namespace

TEST_CASE ("FFT matches a direct DFT and inverts", "[dsp]")
{
    const int n = 64;
    Fft fft (256);
    std::vector<float> re (n), im (n);
    std::mt19937 rng (3);
    std::uniform_real_distribution<float> u (-1, 1);
    for (int i = 0; i < n; ++i)
    {
        re[(size_t) i] = u (rng);
        im[(size_t) i] = u (rng);
    }
    auto r0 = re, i0 = im;
    fft.transform (re.data(), im.data(), n, false);
    for (int k = 0; k < n; k += 7)
    {
        std::complex<double> s;
        for (int t = 0; t < n; ++t)
            s += std::complex<double> (r0[(size_t) t], i0[(size_t) t]) * std::polar (1.0, -2 * M_PI * k * t / n);
        CHECK (re[(size_t) k] == Approx (s.real()).margin (1e-4));
        CHECK (im[(size_t) k] == Approx (s.imag()).margin (1e-4));
    }
    fft.transform (re.data(), im.data(), n, true);
    for (int i = 0; i < n; ++i)
        CHECK (re[(size_t) i] / n == Approx (r0[(size_t) i]).margin (1e-5));
}

TEST_CASE ("MPM finds the pitch of rich tones across the neck, no octave errors", "[dsp]")
{
    const double sr = 48000;
    Mpm mpm (sr, 2048);
    for (double hz : { 82.41, 110.0, 146.8, 196.0, 246.9, 329.6, 659.3, 1174.7 })
    {
        std::vector<float> x (2048);
        for (size_t i = 0; i < x.size(); ++i)   // a band-limited sawtooth
        {
            double v = 0;
            for (int h = 1; h * hz < 8000; ++h)
                v += std::sin (2 * M_PI * hz * h * (double) i / sr) / h;
            x[i] = (float) (0.3 * v);
        }
        auto p = mpm.estimate (x.data(), (int) x.size());
        INFO (hz << " Hz -> " << p.hz << " (clarity " << p.clarity << ")");
        REQUIRE (p.hz > 0);
        CHECK (std::abs (cents (p.hz, hz)) < 3.0);
        CHECK (p.clarity > 0.95f);
    }
    std::vector<float> noise (1024);
    std::mt19937 rng (5);
    std::normal_distribution<float> g (0, 0.1f);
    for (auto& v : noise)
        v = g (rng);
    CHECK (mpm.estimate (noise.data(), 1024).clarity < 0.7f);
}

TEST_CASE ("Tracker: synthetic plucks on each open string, as Phase 0 measured", "[dsp]")
{
    for (double sr : { 48000.0, 44100.0, 96000.0 })
    {
        auto take = test::synthTake (kOpenStrings, sr);
        auto notes = test::trackAll (take.signal, sr);
        INFO ("rate " << sr);
        REQUIRE (notes.size() == take.truth.size());
        // E2 (~27 ms) ... E4 (~8 ms) at 48 kHz: the window needs about two periods
        const double maxFirst[] = { 0.032, 0.025, 0.020, 0.016, 0.014, 0.011 };
        for (size_t k = 0; k < notes.size(); ++k)
        {
            const auto& r = notes[k];
            const double t0 = take.truth[k].first / sr;
            const double hz = test::noteHz (take.truth[k].second);
            INFO ("note " << test::noteName (hz) << ": onset " << (r.onset - t0) * 1000 << " ms, first "
                          << r.first * 1000 << " ms " << test::noteName (r.firstHz) << ", settled " << test::noteName (r.settledHz));
            CHECK (r.onset - t0 >= 0.0);
            CHECK (r.onset - t0 < 0.004);
            REQUIRE (r.first > 0);
            CHECK (r.first < maxFirst[k] + 0.003);
            CHECK (std::abs (cents (r.firstHz, hz)) < 25.0);
            CHECK (std::abs (cents (r.settledHz, hz)) < 5.0);
        }
    }
}

TEST_CASE ("Tracker: silence and a fading note end it", "[dsp]")
{
    const double sr = 48000;
    std::mt19937 rng (2);
    auto tone = test::karplusStrong (test::noteHz (57), 1.5, sr, rng);
    std::vector<float> x ((size_t) (0.2 * sr), 0.0f);
    for (auto v : tone)
        x.push_back (0.5f * v);
    x.resize (x.size() + (size_t) (0.5 * sr), 0.0f);   // the string stops dead
    auto notes = test::trackAll (x, sr);
    REQUIRE (notes.size() == 1);
    CHECK (notes[0].first > 0);
    REQUIRE (notes[0].endedAt > 0);
    CHECK (notes[0].endedAt < 0.2 + 1.5 + 0.12);   // ends by its decay, or within ~100 ms of the stop

    std::vector<float> quiet ((size_t) sr, 0.0f);   // nothing: no onset, nothing tracked
    CHECK (test::trackAll (quiet, sr).empty());
}

namespace {
/// A darker, quieter pickup: two one-pole low-passes at fc, then a gain in dB.
std::vector<float> darken (std::vector<float> x, double sr, double fc, double db)
{
    const double a = std::exp (-2.0 * 3.141592653589793 * fc / sr), g = std::pow (10.0, db / 20.0);
    double y1 = 0.0, y2 = 0.0;
    for (auto& v : x)
    {
        y1 = (1.0 - a) * v + a * y1;
        y2 = (1.0 - a) * y1 + a * y2;
        v = (float) (y2 * g);
    }
    return x;
}
} // namespace

TEST_CASE ("Tracker: a dark, quiet pickup still triggers; buzz between notes doesn't", "[dsp]")
{
    // The neck pickup didn't trigger at all: the onset floor was a fixed level of high-passed
    // energy, which a dark signal at a modest level never reaches (the DI take rolled off at
    // 1 kHz: nothing 30 dB down). The floor is now relative to the input's measured noise.
    // Each string plucked from silence (the one before damped), over a little hiss. (A pluck over
    // a string still ringing needs the jump in treble a dark pickup hasn't got; the tracker then
    // follows the new pitch and the voicer bends the sounding SID note to it.)
    const double sr = 48000;
    std::mt19937 rng (5);
    std::normal_distribution<double> hiss (0.0, 0.002);
    std::vector<float> take ((size_t) (0.3 * sr), 0.0f);
    std::vector<size_t> at;
    for (int n : kOpenStrings)
    {
        at.push_back (take.size());
        for (auto v : test::karplusStrong (test::noteHz (n), 0.45, sr, rng))
            take.push_back (0.5f * v);
        take.resize (take.size() + (size_t) (0.35 * sr), 0.0f);
    }
    for (auto& v : take)
        v += (float) hiss (rng);
    for (double db : { 0.0, -24.0, -36.0 })
    {
        auto x = darken (take, sr, 500.0, db);
        auto notes = test::trackAll (x, sr);
        INFO ("rolled off at 500 Hz, " << db << " dB: " << notes.size() << " onsets");
        REQUIRE (notes.size() == kOpenStrings.size());
        for (size_t k = 0; k < notes.size(); ++k)
        {
            INFO ("string " << k << ": onset " << (notes[k].onset - (double) at[k] / sr) * 1000 << " ms after the pluck, "
                            << test::noteName (notes[k].firstHz));
            CHECK (notes[k].onset - (double) at[k] / sr < 0.006);
            CHECK (notes[k].first > 0);
            CHECK (test::midiOf (notes[k].firstHz) == kOpenStrings[k]);
        }
    }

    // single-coil buzz: 60 Hz harmonics with sharp spikes, plus hiss, at any level
    std::normal_distribution<double> unit (0.0, 1.0);
    for (double db : { -60.0, -40.0, -25.0 })
        for (auto sens : { Sensitivity::Normal, Sensitivity::High })
        {
            std::vector<float> buzz ((size_t) (5 * sr));
            const double g = std::pow (10.0, db / 20.0);
            for (size_t i = 0; i < buzz.size(); ++i)
            {
                const double ph = std::fmod (60.0 * (double) i / sr, 1.0);
                const double spike = ph < 0.02 ? 1.0 - ph / 0.02 : 0.0;   // a sharp edge every cycle
                buzz[i] = (float) (g * (0.5 * std::sin (2 * 3.141592653589793 * ph) + 0.6 * spike + 0.05 * unit (rng)));
            }
            PitchTracker::Settings set;
            set.sensitivity = sens;
            INFO ("buzz at " << db << " dB, sensitivity " << (int) sens);
            CHECK (test::trackAll (buzz, sr, set).empty());
        }
}

TEST_CASE ("Tracker: the hum filter finds picks under monitor buzz; without buzz it changes nothing", "[dsp]")
{
    // A neck pickup facing computer monitors: 60 Hz buzz (60 Hz and a cluster at 1.2-3.4 kHz, as in
    // the user's take), the grid drifting a little. The buzz's treble hid the picks from the onset
    // detector; its buzz-free view (minus one mains period) still sees them.
    const double sr = 48000;
    std::mt19937 rng (6);
    std::vector<float> take ((size_t) (0.5 * sr), 0.0f);
    std::vector<size_t> at;
    for (int n : kOpenStrings)
    {
        at.push_back (take.size());
        for (auto v : test::karplusStrong (test::noteHz (n), 0.5, sr, rng))
            take.push_back (0.3f * v);   // about the neck take's level
        take.resize (take.size() + (size_t) (0.4 * sr), 0.0f);
    }
    take = darken (take, sr, 1500.0, 0.0);
    std::uniform_real_distribution<double> u (0.0, 1.0);
    std::vector<double> amp, phase;
    for (int k = 1; k < 70; ++k)
    {
        amp.push_back ((k == 1 ? 1.0 : k < 15 ? 0.5 / k : (k >= 20 && k <= 56) ? 0.6 : 0.05) * (0.5 + 0.5 * u (rng)));
        phase.push_back (6.283185307179586 * u (rng));
    }
    std::vector<float> buzz (take.size());
    double ph = 0.0, ss = 0.0;
    for (size_t i = 0; i < buzz.size(); ++i)
    {
        ph += 6.283185307179586 * 60.0 * (1.0 + 0.0002 * std::sin (6.283185307179586 * (double) i / sr / 7.0)) / sr;
        double v = 0.0;
        for (size_t k = 0; k < amp.size(); ++k)
            v += amp[k] * std::sin ((double) (k + 1) * ph + phase[k]);
        buzz[i] = (float) v;
        ss += v * v;
    }
    const float g = (float) (std::pow (10.0, -38.0 / 20.0) / std::sqrt (ss / (double) buzz.size()));   // -38 dBFS of buzz
    auto noisy = take;
    for (size_t i = 0; i < noisy.size(); ++i)
        noisy[i] += g * buzz[i];

    auto notesFound = [&] (const std::vector<float>& x, Mains m) {
        PitchTracker::Settings set;
        set.mains = m;
        int found = 0;
        for (auto& r : test::trackAll (x, sr, set))
            for (size_t k = 0; k < at.size(); ++k)
                if (r.first > 0 && std::abs (r.onset - (double) at[k] / sr) < 0.01 && test::midiOf (r.firstHz) == kOpenStrings[k])
                    ++found;
        return found;
    };
    const int off = notesFound (noisy, Mains::Off), on = notesFound (noisy, Mains::Hz60);
    INFO ("under buzz: " << off << " of 6 picks without the filter, " << on << " with it");
    CHECK (off <= 3);
    CHECK (on == 6);
    CHECK (notesFound (take, Mains::Hz60) == 6);   // no buzz: the same picks
    CHECK (notesFound (take, Mains::Off) == 6);
}

TEST_CASE ("Tracker: sensitivity orders how readily a soft pick on a ringing note counts", "[dsp]")
{
    // a note ringing, then the same string picked again softly: Low ignores the soft re-pick,
    // High takes it
    const double sr = 48000;
    std::mt19937 rng (9);
    auto a = test::karplusStrong (test::noteHz (57), 1.0, sr, rng);
    auto b = test::karplusStrong (test::noteHz (57), 1.0, sr, rng);
    std::vector<float> x ((size_t) (0.2 * sr), 0.0f);
    const size_t at = x.size();
    x.resize (at + a.size() + (size_t) (0.5 * sr), 0.0f);
    for (size_t i = 0; i < a.size(); ++i)
        x[at + i] += 0.5f * a[i];
    const size_t re = at + (size_t) (0.4 * sr);
    for (size_t i = 0; i < b.size() && re + i < x.size(); ++i)
        x[re + i] += 0.06f * b[i];
    auto count = [&] (Sensitivity s) {
        PitchTracker::Settings set;
        set.sensitivity = s;
        return test::trackAll (x, sr, set).size();
    };
    const auto low = count (Sensitivity::Low), normal = count (Sensitivity::Normal), high = count (Sensitivity::High);
    INFO ("onsets: low " << low << ", normal " << normal << ", high " << high);
    CHECK (low == 1);
    CHECK (high == 2);
    CHECK (low <= normal);
    CHECK (normal <= high);
}

// ------------------------------------------------------------------ the voicer

namespace {
constexpr double kHopS = 64.0 / 48000.0;   // the tracker's hop at 48 kHz
double clockS = 0.0;                        // each frame() is the next hop
TrackFrame frame (bool onset, bool first, float hz, bool ended = false, float peak = 0.25f)
{
    TrackFrame f;
    clockS += kHopS;
    f.time = clockS;
    f.onset = onset;
    f.first = first;
    f.hz = hz;
    f.ended = ended;
    f.peak = peak;
    f.active = ! ended;
    return f;
}
using T = NoteEvent::Type;
float hzAt (double midi) { return (float) (440.0 * std::pow (2.0, (midi - 69.0) / 12.0)); }
// Frames until `seconds` pass, the pitch and peak given per hop's time since the start; the
// furthest the SID's pitch got from `ref` (semitones, signed), and the last event's count.
template <typename P, typename L>
double run (GuitarVoicer& v, double seconds, P pitchAt, L peakAt, double ref, int* bends = nullptr)
{
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    double far = 0.0;
    for (double t = 0.0; t < seconds; t += kHopS)
    {
        const int k = v.process (frame (false, false, hzAt (pitchAt (t)), false, (float) peakAt (t)), ev);
        for (int i = 0; i < k; ++i)
            if (bends && ev[i].type == T::Bend)
                ++*bends;
        if (std::abs (v.playedPitch() - ref) > std::abs (far))
            far = v.playedPitch() - ref;
    }
    return far;
}
// A note started on `midi`, held 0.2 s at a steady level.
void startNote (GuitarVoicer& v, double midi, float peak = 0.25f)
{
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    v.process (frame (true, false, 0), ev);
    v.process (frame (false, true, hzAt (midi), false, peak), ev);
    run (v, 0.2, [=] (double) { return midi; }, [=] (double) { return peak; }, midi);
}
} // namespace

TEST_CASE ("Voicer: a note starts on its first pitch, bends follow, it ends", "[dsp]")
{
    GuitarVoicer v (12.0);
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    CHECK (v.process (frame (true, false, 0), ev) == 0);          // pick: nothing until the pitch
    CHECK (v.process (frame (false, false, 110.5f), ev) == 0);    // one estimate isn't settled
    int k = v.process (frame (false, true, 110.0f * std::pow (2.0f, 0.1f / 12)), ev);   // A2 +10 cents
    REQUIRE (k == 2);
    CHECK (ev[0].type == T::Bend);
    CHECK (ev[0].value == Approx (0.1 / 12 * 8191).margin (1));
    CHECK (ev[1].type == T::NoteOn);
    CHECK (ev[1].note == 45);
    CHECK (ev[1].value == GuitarVoicer::velocityFor (0.25f));
    CHECK (v.sounding() == 45);

    // a bend up a whole tone over 120 ms: bend events, no new note
    int bends = 0;
    for (int i = 1; i <= 90; ++i)
    {
        k = v.process (frame (false, false, (float) (110.0 * std::pow (2.0, 2.0 * i / 90 / 12))), ev);
        for (int j = 0; j < k; ++j)
        {
            CHECK (ev[j].type == T::Bend);
            bends += 1;
        }
    }
    CHECK (bends > 20);
    for (int i = 0; i < 3; ++i)   // held there
        v.process (frame (false, false, (float) (110.0 * std::pow (2.0, 2.0 / 12))), ev);
    CHECK (v.playedPitch() == Approx (45.0 + 2.0).margin (0.03));
    // a tiny wobble (1 cent): no event
    CHECK (v.process (frame (false, false, (float) (110.0 * std::pow (2.0, 2.01 / 12))), ev) == 0);
    // a one-hop octave glitch is ignored; it only counts when a second hop agrees
    CHECK (v.process (frame (false, false, 220.0f * std::pow (2.0f, 2.0f / 12)), ev) == 0);
    CHECK (v.process (frame (false, false, (float) (110.0 * std::pow (2.0, 2.0 / 12))), ev) == 0);
    k = v.process (frame (false, false, 0.0f, true), ev);
    REQUIRE (k == 1);
    CHECK (ev[0].type == T::NoteOff);
    CHECK (ev[0].note == 45);
    CHECK (v.sounding() == -1);
}

TEST_CASE ("Voicer: a new pick re-gates once its pitch is known; transpose; release", "[dsp]")
{
    GuitarVoicer v;
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    v.process (frame (true, false, 0), ev);
    REQUIRE (v.process (frame (false, true, 196.0f), ev) == 2);   // G3
    CHECK (v.process (frame (true, false, 0), ev) == 0);          // new pick: G3 keeps sounding
    CHECK (v.process (frame (false, false, 246.9f), ev) == 0);    // B3 not settled yet: still G3
    CHECK (v.sounding() == 55);
    int k = v.process (frame (false, true, 246.9f), ev);
    REQUIRE (k == 3);
    CHECK (ev[0].type == T::NoteOff);
    CHECK (ev[0].note == 55);
    CHECK (ev[2].type == T::NoteOn);
    CHECK (ev[2].note == 59);

    v.setTranspose (-12);   // from the next note
    v.process (frame (true, false, 0), ev);
    k = v.process (frame (false, true, 329.6f), ev);   // E4 -> E3
    REQUIRE (k == 3);
    CHECK (ev[2].note == 52);
    k = v.release (ev);
    REQUIRE (k == 1);
    CHECK (ev[0].type == T::NoteOff);
    CHECK (ev[0].note == 52);
    CHECK (v.release (ev) == 0);

    // a pick whose pitch never settles ends the old note
    v.process (frame (true, false, 0), ev);
    v.process (frame (false, true, 196.0f), ev);
    v.process (frame (true, false, 0), ev);
    k = v.process (frame (false, false, 0.0f, true), ev);
    REQUIRE (k == 1);
    CHECK (ev[0].type == T::NoteOff);
}

TEST_CASE ("Voicer: each new note takes the next channel; bends and its note off stay on it", "[dsp]")
{
    GuitarVoicer v;
    v.setChannels (2);
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    v.process (frame (true, false, 0), ev);
    REQUIRE (v.process (frame (false, true, 110.0f), ev) == 2);
    const int first = ev[1].channel;
    CHECK (ev[0].channel == first);                                  // its bend too
    int got = 0;                                                     // a bend on the sounding note
    for (int i = 0; i < 4; ++i)                                      // (once the pitch is steady)
        if (v.process (frame (false, false, 112.0f), ev) == 1)
        {
            CHECK (ev[0].type == T::Bend);
            CHECK (ev[0].channel == first);
            ++got;
        }
    CHECK (got == 1);
    v.process (frame (true, false, 0), ev);                          // the same note picked again
    REQUIRE (v.process (frame (false, true, 110.0f), ev) == 3);
    CHECK (ev[0].type == T::NoteOff);
    CHECK (ev[0].channel == first);
    CHECK (ev[2].type == T::NoteOn);
    CHECK (ev[2].channel != first);                                  // a resting SID
    CHECK (ev[1].channel == ev[2].channel);
    v.process (frame (true, false, 0), ev);
    REQUIRE (v.process (frame (false, true, 110.0f), ev) == 3);
    CHECK (ev[2].channel == first);                                  // and round again
    v.setChannels (1);
    v.process (frame (true, false, 0), ev);
    REQUIRE (v.process (frame (false, true, 110.0f), ev) == 3);
    CHECK (ev[2].channel == 0);
}

// A live session (NOTES.md, "First live session"): before a pick, the pick touches the ringing
// string for 30-50 ms; its pitch slides up while its level falls. The SID must not follow that.
TEST_CASE ("Voicer: a pick touching the string doesn't bend the SID", "[dsp]")
{
    GuitarVoicer v;
    startNote (v, 57.0);   // A3
    // 40 ms: up 3 semitones, the level falling 24 dB (as at 7.85 s in the session)
    const double far = run (v, 0.040, [] (double t) { return 57.0 + 3.0 * t / 0.040; },
                            [] (double t) { return 0.25 * std::pow (10.0, -24.0 * t / 0.040 / 20.0); }, 57.0);
    CHECK (std::abs (far) < 0.5);
    // the pick: the old note goes back to where it was before the touch, then the new note starts
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    v.process (frame (true, false, 0, false, 0.3f), ev);
    CHECK (v.playedPitch() == Approx (57.0).margin (0.1));
    REQUIRE (v.process (frame (false, true, hzAt (60.0), false, 0.3f), ev) == 3);
    CHECK (ev[2].type == T::NoteOn);
    CHECK (ev[2].note == 60);
}

TEST_CASE ("Voicer: a low string's gentle touch is put back at the pick", "[dsp]")
{
    GuitarVoicer v;
    startNote (v, 40.0);   // E2
    // 30 ms: up 0.9 semitone, the level only 4 dB down (too little to call it damped)
    run (v, 0.030, [] (double t) { return 40.0 + 0.9 * t / 0.030; },
         [] (double t) { return 0.25 * std::pow (10.0, -4.0 * t / 0.030 / 20.0); }, 40.0);
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    v.process (frame (true, false, 0, false, 0.3f), ev);   // the pick
    CHECK (v.playedPitch() == Approx (40.0).margin (0.15));
}

TEST_CASE ("Voicer: bends, vibrato, hammer-ons and level-losing slides are still followed", "[dsp]")
{
    SECTION ("a fast bend: up 2 semitones in 60 ms")
    {
        GuitarVoicer v;
        startNote (v, 45.0);
        run (v, 0.060, [] (double t) { return 45.0 + 2.0 * t / 0.060; }, [] (double) { return 0.25; }, 45.0);
        run (v, 0.010, [] (double) { return 47.0; }, [] (double) { return 0.25; }, 45.0);
        CHECK (v.playedPitch() == Approx (47.0).margin (0.05));
    }
    SECTION ("vibrato: ±0.4 semitone at 6 Hz, followed within 0.15")
    {
        GuitarVoicer v;
        startNote (v, 57.0);
        const double kTwoPi = 6.283185307179586;
        double worst = 0.0;
        NoteEvent ev[GuitarVoicer::kMaxEvents];
        for (double t = 0.0; t < 0.5; t += kHopS)
        {
            const double p = 57.0 + 0.4 * std::sin (kTwoPi * 6.0 * t);
            v.process (frame (false, false, hzAt (p)), ev);
            worst = std::max (worst, std::abs (v.playedPitch() - p));
        }
        CHECK (worst < 0.15);
    }
    SECTION ("a hammer-on: 2 semitones up at once, taken within 8 ms")
    {
        GuitarVoicer v;
        startNote (v, 50.0);
        NoteEvent ev[GuitarVoicer::kMaxEvents];
        double at = -1.0;
        for (double t = 0.0; t < 0.03; t += kHopS)
        {
            v.process (frame (false, false, hzAt (52.0)), ev);
            if (at < 0.0 && std::abs (v.playedPitch() - 52.0) < 0.05)
                at = t;
        }
        REQUIRE (at >= 0.0);
        CHECK (at < 0.008);
    }
    SECTION ("a slide down 2 semitones in 60 ms, losing 10 dB (as at 80.5 s in the session)")
    {
        GuitarVoicer v;
        startNote (v, 42.0);
        run (v, 0.060, [] (double t) { return 42.0 - 2.0 * t / 0.060; },
             [] (double t) { return 0.25 * std::pow (10.0, -10.0 * t / 0.060 / 20.0); }, 42.0);
        run (v, 0.010, [] (double) { return 40.0; }, [] (double) { return 0.25 * std::pow (10.0, -0.5); }, 42.0);
        CHECK (v.playedPitch() == Approx (40.0).margin (0.05));
    }
    SECTION ("a mute: the level falls 22 dB in 15 ms; its drift isn't followed, then the note can still bend")
    {
        GuitarVoicer v;
        startNote (v, 45.0);
        const double far = run (v, 0.015, [] (double t) { return 45.0 + 2.0 * t / 0.015; },
                                [] (double t) { return 0.25 * std::pow (10.0, -22.0 * t / 0.015 / 20.0); }, 45.0);
        CHECK (std::abs (far) < 0.5);
        run (v, 0.040, [] (double) { return 47.0; }, [] (double) { return 0.25 * std::pow (10.0, -1.1); }, 45.0);
        CHECK (v.playedPitch() == Approx (45.0).margin (0.5));   // still held
        // held at most 80 ms: after that it follows again
        run (v, 0.060, [] (double) { return 47.0; }, [] (double) { return 0.25 * std::pow (10.0, -1.1); }, 45.0);
        CHECK (v.playedPitch() == Approx (47.0).margin (0.05));
    }
}

TEST_CASE ("Voicer: an overtone taking over a sounding note isn't followed", "[dsp]")
{
    // a live session: an A2 read as A3 for most of a second; note tails read as their 3rd harmonic
    for (double up : { 12.0, 12.3, 19.02, 24.0, 27.86, 31.0 })
    {
        INFO ("jump up " << up << " semitones");
        GuitarVoicer v;
        startNote (v, 45.0);
        const double far = run (v, 0.5, [=] (double) { return 45.0 + up; }, [] (double) { return 0.25; }, 45.0);
        CHECK (std::abs (far) < 0.05);
    }
    SECTION ("a bent note's harmonic is measured from where the SID is")
    {
        GuitarVoicer v;
        startNote (v, 45.0);
        run (v, 0.060, [] (double t) { return 45.0 + 1.0 * t / 0.060; }, [] (double) { return 0.25; }, 45.0);
        run (v, 0.020, [] (double) { return 46.0; }, [] (double) { return 0.25; }, 45.0);
        REQUIRE (v.playedPitch() == Approx (46.0).margin (0.05));
        run (v, 0.3, [] (double) { return 58.0; }, [] (double) { return 0.25; }, 45.0);
        CHECK (v.playedPitch() == Approx (46.0).margin (0.05));
    }
    SECTION ("a jump that isn't a harmonic (a 5-semitone hammer-on) is still taken")
    {
        GuitarVoicer v;
        startNote (v, 45.0);
        run (v, 0.03, [] (double) { return 50.0; }, [] (double) { return 0.25; }, 45.0);
        CHECK (v.playedPitch() == Approx (50.0).margin (0.05));
    }
    SECTION ("down to the fundamental is still taken (a note that started on its overtone)")
    {
        GuitarVoicer v;
        startNote (v, 57.0);
        run (v, 0.03, [] (double) { return 45.0; }, [] (double) { return 0.25; }, 57.0);
        CHECK (v.playedPitch() == Approx (45.0).margin (0.05));
    }
    SECTION ("a new pick on the harmonic plays it")
    {
        GuitarVoicer v;
        startNote (v, 45.0);
        NoteEvent ev[GuitarVoicer::kMaxEvents];
        v.process (frame (true, false, 0), ev);
        v.process (frame (false, true, hzAt (57.0)), ev);
        CHECK (v.playedPitch() == Approx (57.0).margin (0.05));
    }
}

TEST_CASE ("Voicer: fade with the string sends the string's level, falling only", "[dsp]")
{
    auto at = [] (bool onset, bool first, float level) {
        TrackFrame f = frame (onset, first, first || ! onset ? hzAt (57.0) : 0.0f);
        f.level = level;
        return f;
    };
    NoteEvent ev[GuitarVoicer::kMaxEvents];
    for (bool follow : { false, true })
    {
        GuitarVoicer v;
        v.setFollowLevel (follow);
        v.process (at (true, false, 0.2f), ev);
        v.process (at (false, true, 0.2f), ev);
        std::vector<std::pair<double, int>> levels;   // (time since NoteOn, value)
        double t = 0.0;
        for (; t < 1.0; t += kHopS)
        {
            // the string: 0.2, then 20 dB down over the second; a 3 dB swell at 0.5 s
            float level = (float) (0.2 * std::pow (10.0, -20.0 * t / 20.0));
            if (t > 0.5 && t < 0.55)
                level *= 1.41f;
            const int k = v.process (at (false, false, level), ev);
            for (int i = 0; i < k; ++i)
                if (ev[i].type == T::Level)
                {
                    CHECK (ev[i].channel == 0);
                    levels.push_back ({ t, ev[i].value });
                }
        }
        if (! follow)
        {
            CHECK (levels.empty());
            continue;
        }
        REQUIRE (levels.size() >= 10);
        CHECK (levels.front().first > 0.029);   // not while the pick's loudest may still come
        for (size_t i = 1; i < levels.size(); ++i)
            CHECK (levels[i].second < levels[i - 1].second);   // only ever down (the swell too)
        CHECK (levels.back().second == Approx (127 * 0.1).margin (2));   // -20 dB
    }
}

TEST_CASE ("Voicer: velocity follows the pick", "[dsp]")
{
    CHECK (GuitarVoicer::velocityFor (0.5f) == 127);
    CHECK (GuitarVoicer::velocityFor (0.01f) == 20);
    CHECK (GuitarVoicer::velocityFor (0.0f) == 1);
    CHECK (GuitarVoicer::velocityFor (0.1f) > GuitarVoicer::velocityFor (0.03f));
}

// The user's DI take (captures/, not in the repo): the same notes as Phase 0's Python tracker.
TEST_CASE ("Tracker: the DI take's open strings, as probes/di_report.py", "[dsp][di]")
{
    std::filesystem::path wav = SSTR_SOURCE_DIR "/captures/DI for sidstring.wav";
    if (auto* e = std::getenv ("SIDSTRING_DI_WAV"))
        wav = e;
    if (! std::filesystem::exists (wav))
        SKIP ("no DI take at " << wav);
    double sr = 0;
    auto x = test::loadWav (wav.string(), sr);
    REQUIRE (! x.empty());
    auto all = test::trackAll (x, sr);
    // the picks that found a pitch: an onset without one (the pick touching the string just before
    // it plucks, now above the measured noise) never plays
    std::vector<test::NoteReport> notes;
    for (auto& r : all)
        if (r.first > 0)
            notes.push_back (r);
    INFO (all.size() << " onsets, " << notes.size() << " with a pitch");
    CHECK (notes.size() >= 60);
    CHECK (all.size() - notes.size() <= 6);
    // Python: 28.0 / 21.3 / 16.0 / 13.3 / 10.7 / 8.0 ms for E2 ... E4, three picks each. The
    // median of each string's three: an onset can come from the pick touching the string ~40 ms
    // before it plucks (above the measured noise since the fixed floor went), which counts its
    // time from there. The noise-relative onset also fires a hop or two sooner than the fixed
    // floor did, and the first pitch then sometimes takes a hop longer: hence 3 ms, not 1.5.
    const double pyMs[] = { 28.0, 21.3, 16.0, 13.3, 10.7, 8.0 };
    REQUIRE (notes.size() >= 18);
    for (int s = 0; s < 6; ++s)
    {
        std::vector<double> ms;
        for (int j = 0; j < 3; ++j)
        {
            const auto& r = notes[(size_t) (s * 3 + j)];
            INFO ("pick " << s * 3 + j << " at " << r.onset << " s: " << r.first * 1000 << " ms " << test::noteName (r.firstHz)
                          << ", settled " << test::noteName (r.settledHz));
            CHECK (test::midiOf (r.firstHz) == kOpenStrings[(size_t) s]);
            CHECK (test::midiOf (r.settledHz) == kOpenStrings[(size_t) s]);
            ms.push_back (r.first * 1000);
        }
        std::sort (ms.begin(), ms.end());
        INFO ("string " << s << ": median " << ms[1] << " ms");
        CHECK (ms[1] <= pyMs[s] + 3.0);
    }
}

// The same take: five picks that Basic Pitch hears (probes/compare/compare.py) and the energy
// jump alone misses, each a re-pick while the last note still rings. The HFC check (aubio's
// onset detector) finds them, and adds no more than a few onsets elsewhere.
TEST_CASE ("Tracker: the HFC check finds the DI take's re-picks the energy jump misses", "[dsp][di]")
{
    std::filesystem::path wav = SSTR_SOURCE_DIR "/captures/DI for sidstring.wav";
    if (auto* e = std::getenv ("SIDSTRING_DI_WAV"))
        wav = e;
    if (! std::filesystem::exists (wav))
        SKIP ("no DI take at " << wav);
    double sr = 0;
    auto x = test::loadWav (wav.string(), sr);
    REQUIRE (! x.empty());
    auto onsets = [&] (double hfc) {
        PitchTracker::Settings set;
        set.hfcThreshold = hfc;
        return test::trackAll (x, sr, set);
    };
    const auto off = onsets (0.0), on = onsets (-1.0);
    auto caught = [] (const std::vector<test::NoteReport>& all, double t) {
        return std::any_of (all.begin(), all.end(), [t] (const auto& r) { return r.onset >= t - 0.015 && r.onset <= t + 0.12; });
    };
    int missedOff = 0;
    for (double t : { 15.598, 16.859, 18.560, 18.887, 47.670 })
    {
        INFO ("the re-pick at " << t << " s");
        CHECK (caught (on, t));
        missedOff += caught (off, t) ? 0 : 1;
    }
    CHECK (missedOff >= 4);
    INFO (off.size() << " onsets without the HFC check, " << on.size() << " with it");
    CHECK (on.size() >= off.size() + 4);
    CHECK (on.size() <= off.size() + 8);
}

// ------------------------------------------------------------------ the neck view

TEST_CASE ("NeckGuess: every place a note can be played", "[dsp]")
{
    std::array<NeckPlace, NeckGuess::kStrings> p;
    REQUIRE (NeckGuess::places (64, p) == 4);   // E4: open high E, B 5, G 9, D 14 (A would be fret 19)
    CHECK (p[0] == NeckPlace { 2, 14 });
    CHECK (p[1] == NeckPlace { 3, 9 });
    CHECK (p[2] == NeckPlace { 4, 5 });
    CHECK (p[3] == NeckPlace { 5, 0 });
    CHECK (NeckGuess::places (40, p) == 1);     // low E: only the open low E
    CHECK (NeckGuess::places (39, p) == 0);     // below the guitar
    CHECK (NeckGuess::places (79, p) == 1);     // G5: high E, 15th fret
}

TEST_CASE ("NeckGuess: the likely place follows the hand, and goes back to open position after a pause", "[dsp]")
{
    NeckGuess g;
    // open position: E4 is the open high E, A3 the 2nd fret of G
    CHECK (g.play (64, 0.0) == NeckPlace { 5, 0 });
    CHECK (g.play (57, 0.3) == NeckPlace { 3, 2 });
    // a phrase up the neck: E5 is only at the 12th fret, then A4 at the 5th of high E
    CHECK (g.play (76, 0.6) == NeckPlace { 5, 12 });
    CHECK (g.play (69, 0.9) == NeckPlace { 5, 5 });
    // with the hand there, E4 and A3 stay up there too (B 5th, D 7th), not open
    CHECK (g.play (64, 1.2) == NeckPlace { 4, 5 });
    CHECK (g.play (57, 1.5) == NeckPlace { 2, 7 });
    // a long note isn't a pause
    g.holding (3.0);
    CHECK (g.play (64, 4.0) == NeckPlace { 4, 5 });
    // a pause: back to open position
    CHECK (g.play (64, 7.0) == NeckPlace { 5, 0 });
    CHECK (g.hand() == NeckGuess::kRestHand);
}

TEST_CASE ("NeckGuess: a bend shows as frets along the string", "[dsp]")
{
    CHECK (NeckGuess::bend (440.0, 69) == Approx (0.0).margin (1e-9));
    CHECK (NeckGuess::bend (440.0 * std::pow (2.0, 2.0 / 12.0), 69) == Approx (2.0).margin (1e-6));   // a whole-tone bend
    CHECK (NeckGuess::bend (440.0 * std::pow (2.0, 0.25 / 12.0), 69) == Approx (0.25).margin (1e-6));
    CHECK (NeckGuess::bend (0.0, 69) == 0.0);
}
