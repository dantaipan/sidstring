#include "sstr/PitchTracker.h"

#include <algorithm>
#include <cmath>

namespace sstr {

namespace {
constexpr double kRefRate = 48000.0;   // Phase 0's constants are for 48 kHz: scaled to the rate
int scaled (int samplesAt48k, double sr) { return std::max (1, (int) std::lround (samplesAt48k * sr / kRefRate)); }
double dbToGain (double db) { return std::pow (10.0, db / 20.0); }
} // namespace

// ------------------------------------------------------------------ OnsetDetector

OnsetDetector::OnsetDetector (double sampleRate, int hop)
    : rise (std::pow (10.0, 1.5 / 10.0 * hop / sampleRate)),               // the noise estimate creeps up 1.5 dB/s
      holdHops ((int) (0.05 * sampleRate / hop)),
      warmHops ((int) (0.1 * sampleRate / hop))
{
    comb50.prepare (sampleRate, 50.0, 0.0);
    comb60.prepare (sampleRate, 60.0, 0.0);
    reset();
}

void OnsetDetector::setMains (Mains m)
{
    const bool a = m == Mains::Hz50 || m == Mains::Both, b = m == Mains::Hz60 || m == Mains::Both;
    if (a != use50 || b != use60)
    {
        use50 = a;
        use60 = b;
        comb50.reset();
        comb60.reset();
        quiet = View {};
        prevQuiet = 0.0;
        hold = std::max (hold, warmHops);   // the combs fill a period first: no onset from that
    }
}

void OnsetDetector::reset()
{
    edge = quiet = View {};
    sinceOnset = 1 << 20;
    prev = prevQuiet = 0.0;
    comb50.reset();
    comb60.reset();
    hold = warmHops;   // the averages start from nothing: no onsets until they have settled
}

void OnsetDetector::setSensitivity (Sensitivity v)
{
    // ratios are energy over the long average; overNoise is energy over the noise (16 = 12 dB)
    switch (v)
    {
        case Sensitivity::Low:    ratio = 8.0; overNoise = 40.0; break;
        case Sensitivity::Normal: ratio = 6.0; overNoise = 16.0; break;
        case Sensitivity::High:   ratio = 4.0; overNoise = 6.0; break;
    }
}

bool OnsetDetector::View::update (double e, double ratio, double over, double creep)
{
    shortE = 0.5 * shortE + 0.5 * e;
    // no noise measured yet (digital silence so far): a jump need only be above rounding
    const bool jumps = shortE > ratio * longE && shortE > over * std::max (0.0, noise) && shortE > 1e-14;
    longE = 0.97 * longE + 0.03 * e;
    if (noise < 0.0)
    {
        if (e > 1e-14 && ! jumps)
            noise = e;   // the first sound that isn't a pick: the input's noise
    }
    else
        noise = e < noise ? noise + 0.3 * (e - noise) : noise * creep;   // follows the quietest hops
    return jumps;
}

bool OnsetDetector::process (const float* x, int n)
{
    n = std::min (n, 1024);
    double e = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double d = x[i] - prev;
        prev = x[i];
        e += d * d;
    }
    e /= std::max (1, n);
    bool jumps = edge.update (e, ratio, overNoise, rise);
    ++sinceOnset;
    if (use50 || use60)
    {
        std::copy (x, x + n, scratch);
        if (use50) comb50.process (scratch, n);
        if (use60) comb60.process (scratch, n);
        double q = 0.0;
        for (int i = 0; i < n; ++i)
        {
            const double d = scratch[i] - prevQuiet;
            prevQuiet = scratch[i];
            q += d * d;
        }
        q /= std::max (1, n);
        // the buzz-free view alone doesn't count for twice the hold after an onset: the pick's own
        // copy one mains period on, and the note's partials beating in and out of the comb's
        // notches, made it re-trigger a ringing note right after the hold
        const bool q2 = quiet.update (q, ratio, overNoise, rise);
        jumps = jumps || (q2 && sinceOnset > 2 * holdHops);
    }
    if (hold > 0)
    {
        --hold;
        return false;
    }
    if (jumps)
    {
        hold = holdHops;
        sinceOnset = 0;
        return true;
    }
    return false;
}

// ------------------------------------------------------------------ PitchTracker

PitchTracker::PitchTracker (double sampleRate) : PitchTracker (sampleRate, Settings {}) {}

PitchTracker::PitchTracker (double sampleRate, Settings s)
    : sr (sampleRate),
      hop (scaled (64, sampleRate)),
      maxWin (scaled (2048, sampleRate)),
      cfg (s),
      onsets (sampleRate, hop),
      mpm (sampleRate, maxWin)
{
    onsets.setSensitivity (cfg.sensitivity);
    onsets.setMains (cfg.mains);
    for (int w : { 512, 768, 1024, 1400 })
        searchWins.push_back (scaled (w, sr));
    ring.assign ((size_t) maxWin, 0.0f);
    window.assign ((size_t) maxWin, 0.0f);
    envCoef = 1.0 - std::exp (-hop / (0.03 * sr));   // the envelope falls with a 30 ms time constant
    noiseRise = std::pow (10.0, 1.5 / 20.0 * hop / sr);   // the noise estimate creeps up 1.5 dB/s
}

void PitchTracker::reset()
{
    onsets.reset();
    std::fill (ring.begin(), ring.end(), 0.0f);
    writePos = fill = 0;
    total = 0;
    env = 0.0;
    noise = -1.0;
    active = firstDone = false;
    since = lost = 0;
    lastEst = 0.0f;
    notePeak = 0.0;
}

void PitchTracker::push (float v)
{
    ring[(size_t) writePos] = v;
    writePos = (writePos + 1) % maxWin;
    ++total;
}

Pitch PitchTracker::at (int n)
{
    n = std::min (n, maxWin);
    int start = writePos - n;
    if (start < 0)
        start += maxWin;
    for (int i = 0; i < n; ++i)
        window[(size_t) i] = ring[(size_t) ((start + i) % maxWin)];
    return mpm.estimate (window.data(), n);
}

TrackFrame PitchTracker::step()
{
    TrackFrame f;
    f.time = (double) total / sr;

    // this hop: the onset detector, peak and level
    int start = writePos - hop;
    if (start < 0)
        start += maxWin;
    float hopBuf[1024];
    const int h = std::min (hop, 1024);
    double sum = 0.0;
    for (int i = 0; i < h; ++i)
    {
        const float v = ring[(size_t) ((start + i) % maxWin)];
        hopBuf[i] = v;
        f.peak = std::max (f.peak, std::abs (v));
        sum += (double) v * v;
    }
    const double rms = std::sqrt (sum / h);
    env = rms > env ? rms : env + (rms - env) * envCoef;
    f.level = (float) env;

    // an onset while the last one is still looking for its first pitch continues that search:
    // the pick touching the string (a quiet scrape, now above the measured noise) often comes
    // some 40 ms before the pluck, and starting over would only delay the note
    const bool searching = active && ! firstDone && since * 1000.0 / sr < cfg.searchMs;
    if (onsets.process (hopBuf, h) && ! searching)
    {
        f.onset = true;
        active = true;
        firstDone = false;
        since = lost = 0;
        lastEst = 0.0f;
        notePeak = 0.0;
    }
    if (! active)
    {
        // the input's noise, between notes only (a note mustn't set its own gate): the quietest
        // hops, creeping up slowly so it follows a noisier input
        if (noise < 0.0)
        {
            if (rms > 1e-7)
                noise = rms;
        }
        else
            noise = rms < noise ? noise + 0.3 * (rms - noise) : noise * noiseRise;
        return f;
    }

    since += hop;
    notePeak = std::max (notePeak, env);
    int n = std::min (since, maxWin);
    Pitch p;
    if (lastEst > 0.0f)   // the pitch is known: a few periods, sliding off the pick
    {
        n = std::min (n, std::max (scaled (256, sr), (int) (cfg.periods * sr / lastEst) + hop));
        p = at (n);
    }
    else   // not yet (or lost): the onset may be pick noise before the tone; try shorter windows too
    {
        for (int w : searchWins)
            if (w < n)
            {
                auto q = at (w);
                if (q.hz > 0.0f && q.clarity > p.clarity)
                    p = q;
            }
        auto q = at (n);
        if (q.hz > 0.0f && q.clarity > p.clarity)
            p = q;
    }

    if (p.hz > 0.0f && p.clarity >= cfg.accept)
    {
        if (! firstDone && lastEst > 0.0f && std::abs (1200.0 * std::log2 (p.hz / lastEst)) < cfg.stableCents)
        {
            firstDone = true;
            f.first = true;
        }
        lastEst = p.hz;
        f.hz = p.hz;
        f.clarity = p.clarity;
        lost = 0;
    }
    else
    {
        lastEst = 0.0f;
        lost += hop;
    }

    const double ms = 1000.0 / sr;
    bool quiet = since * ms >= cfg.minNoteMs
              && (env < std::max (1e-5, noise * dbToGain (cfg.gateOverNoiseDb)) || env < notePeak * dbToGain (cfg.releaseDb));
    bool gone = lost * ms >= (firstDone ? cfg.lostMs : cfg.searchMs);
    if (quiet || gone)
    {
        active = false;
        f.ended = true;
    }
    f.active = active;
    return f;
}

} // namespace sstr
