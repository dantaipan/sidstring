// The guitar's notes, hop by hop: an onset detector (the pick) and a streaming MPM pitch
// tracker, as measured in Phase 0 (probes/pitch_probe.py, NOTES.md). C++, no allocation after
// construction: runs on the audio thread.
//
// Per note: onset -> (pitch estimates) -> first (two estimates within 30 cents: the note can
// start) -> pitch every hop (bends, vibrato) -> ended (quiet, or no pitch for a while).
#pragma once

#include "sstr/Fft.h"
#include "sstr/HumFilter.h"
#include "sstr/Mpm.h"

#include <vector>

namespace sstr {

/// Mains buzz the onset detector ignores: a single-coil pickup near monitors or lights picks up
/// exact harmonics of the mains frequency.
enum class Mains { Off, Hz50, Hz60, Both };

/// How readily a pick starts a note. Normal suits a bridge pickup at a sensible input level;
/// High catches a dark or quiet pickup (neck, tone rolled off, low interface gain) and soft picking.
enum class Sensitivity { Low, Normal, High };

/// The pick: high-passed (first difference) energy that jumps against its recent average. The jump
/// must also stand clear of the input's own noise, measured as it goes (the quietest recent hops),
/// not of a fixed level: the same settings work for a dark or quiet pickup and at any interface
/// gain. (Phase 0's fixed floor missed a neck pickup: rolled off at 1 kHz, nothing 30 dB down.)
///
/// A second check, after aubio's "hfc" onset detector (aubio 0.4.9, read from its source): the
/// high-frequency content of a 1024-point Hann spectrum every hop, sum (k + 1) log (1 + |X_k|), and
/// a pick where it peaks above the median plus `hfcThreshold` times the mean of its last 7 values
/// (smoothed as aubio does, its biquad included). Its threshold moves with the signal, so it finds
/// a re-pick of a string that is still ringing, or a pick on another string, which the first check
/// (a 4-8 x jump over a slow average) misses (NOTES.md "SIDstring's tracker against aubio").
class OnsetDetector
{
public:
    OnsetDetector (double sampleRate, int hop);
    bool process (const float* x, int n);   // n <= 1024
    void reset();
    void setSensitivity (Sensitivity);
    /// RT-safe (the combs are made in the constructor).
    void setMains (Mains);
    /// The HFC check's threshold: < 0 by the sensitivity, 0 off (for the comparison harness).
    void setHfcThreshold (double);

private:
    struct View
    {
        double shortE = 0.0, longE = 0.0, noise = -1.0;
        // this hop's energy e: does it jump (ratio over the long average, overNoise over the noise)?
        bool update (double e, double ratio, double overNoise, double rise);
    };
    View edge, quiet;   // the signal as it is, and with the mains buzz cancelled
    double prev = 0.0, prevQuiet = 0.0;
    // A second view with the buzz cancelled: the signal minus itself one mains period ago
    // (x[n] - x[n - P]). The buzz repeats every period and cancels; a pick doesn't. A jump in
    // either view counts: the comb alone loses re-picks of a ringing string (its partials partly
    // cancel too), the plain view alone loses picks under buzz. Not the recursive comb of
    // HumFilter: averaging many periods makes the notches narrower than the grid's drift
    // (±0.012 Hz: 3-11 dB of buzz removed); one period tolerates it.
    HumFilter comb50, comb60;
    bool use50 = false, use60 = false;
    int sinceOnset = 1 << 20;   // hops
    float scratch[1024] {};
    double ratio = 6.0, overNoise = 16.0, rise;
    int hold = 0, holdHops, warmHops;

    bool hfcPeak (const float* x, int n, double thr);   // the HFC check, this hop
    Fft fft;
    int hfcN;                                // the spectrum's size (1024 at 48 kHz)
    std::vector<float> hfcRing, hfcWin, hfcRe, hfcIm;
    int hfcPos = 0;
    double keep[7] {}, peek[3] {};
    double hfcThr = 0.25, hfcOverride = -1.0;
};

struct TrackFrame
{
    bool onset = false;          // a pick, in this hop
    bool first = false;          // the note's first settled pitch (hz): the note can start
    bool ended = false;          // the note is over: quiet, or no pitch for a while
    bool active = false;         // a note is being tracked (from the onset to ended)
    float hz = 0.0f;             // this hop's accepted pitch, 0 = none
    float clarity = 0.0f;
    float peak = 0.0f;           // this hop's peak |x|
    float level = 0.0f;          // RMS envelope
    double time = 0.0;           // seconds since reset, at the end of the hop
};

class PitchTracker
{
public:
    struct Settings
    {
        double accept = 0.70;          // clarity needed for an estimate
        double stableCents = 30.0;     // two estimates this close: the first pitch
        double periods = 3.0;          // the window, once the pitch is known
        double gateOverNoiseDb = 6.0;  // the note ends this close to the input's noise ...
        double releaseDb = -30.0;      // ... or this far below its loudest
        double searchMs = 120.0;       // no pitch this long after the pick: no note
        double lostMs = 100.0;         // no pitch this long during a note: it ended
        double minNoteMs = 30.0;       // the level can't end a note sooner
        Sensitivity sensitivity = Sensitivity::Normal;   // the onset detector's
        Mains mains = Mains::Off;                        // buzz the onset detector ignores
        double hfcThreshold = -1.0;    // the onset detector's HFC check: < 0 by the sensitivity, 0 off
    };

    explicit PitchTracker (double sampleRate);
    PitchTracker (double sampleRate, Settings);

    double sampleRate() const { return sr; }
    int hopSize() const { return hop; }
    const Settings& settings() const { return cfg; }
    void setSettings (const Settings& s)
    {
        cfg = s;
        onsets.setSensitivity (s.sensitivity);
        onsets.setMains (s.mains);
        onsets.setHfcThreshold (s.hfcThreshold);
    }
    void setMains (Mains m) { cfg.mains = m; onsets.setMains (m); }
    void setSensitivity (Sensitivity v) { cfg.sensitivity = v; onsets.setSensitivity (v); }
    /// The input's noise (RMS), as measured between notes.
    double noiseLevel() const { return noise; }
    void reset();

    /// Feed samples; onFrame (const TrackFrame&) runs once per hop. Any block size.
    template <typename F>
    void process (const float* x, int n, F&& onFrame)
    {
        for (int i = 0; i < n; ++i)
        {
            push (x[i]);
            if (++fill == hop)
            {
                fill = 0;
                onFrame (step());
            }
        }
    }

private:
    void push (float v);
    TrackFrame step();
    Pitch at (int n);   // MPM on the last n samples

    double sr;
    int hop, maxWin;
    Settings cfg;
    std::vector<int> searchWins;
    OnsetDetector onsets;
    Mpm mpm;
    std::vector<float> ring, window;
    int writePos = 0, fill = 0;
    long long total = 0;

    double env = 0.0, envCoef, noise = -1.0, noiseRise;
    bool active = false, firstDone = false;
    int since = 0, lost = 0;
    float lastEst = 0.0f;
    double notePeak = 0.0;
};

} // namespace sstr
