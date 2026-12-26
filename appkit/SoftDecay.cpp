#include "SoftDecay.h"

#include <algorithm>
#include <cmath>

namespace {
// cycles per envelope step at each rate (6581 / 8580; the datasheet's 2 ms .. 8 s attack)
constexpr std::array<int, 16> kRatePeriod { 9, 32, 63, 95, 149, 220, 267, 313, 392, 977, 1954, 3126, 3907, 11720, 19532, 31251 };

// decay and release slow down as the counter falls: the exponential counter's period for a step
// down from `env` (reSID's thresholds 0x5d, 0x36, 0x1a, 0x0e, 0x06)
int expPeriod (int env)
{
    if (env > 0x5d) return 1;
    if (env > 0x36) return 2;
    if (env > 0x1a) return 4;
    if (env > 0x0e) return 8;
    if (env > 0x06) return 16;
    return 30;
}
} // namespace

int SoftDecay::ratePeriod (int rate)
{
    return kRatePeriod[(size_t) std::clamp (rate, 0, 15)];
}

double SoftDecay::attackSeconds (int rate, double clockHz)
{
    return 255.0 * ratePeriod (rate) / clockHz;
}

int SoftDecay::decayLevel (int rate, int sustain, double cycles)
{
    const int floor = std::clamp (sustain, 0, 15) * 0x11;
    const double period = ratePeriod (rate);
    int env = 0xff;
    double t = 0;
    while (env > floor)
    {
        const double step = period * expPeriod (env);
        if (t + step > cycles)
            break;
        t += step;
        --env;
    }
    return env;
}

bool SoftDecay::noteOn (int part, const Envelope& env, double now)
{
    if (! valid (part))
        return false;
    auto& p = parts[(size_t) part];
    const bool raise = p.written != 15;
    p.env = env;
    p.start = now;
    p.written = 15;
    p.gated = true;
    p.decaying = env.sustain < 15;
    p.cap = 15;
    return raise;
}

void SoftDecay::noteOff (int part)
{
    if (valid (part))
        parts[(size_t) part].gated = false;
}

void SoftDecay::follow (int part, double ratio)
{
    if (valid (part))
        parts[(size_t) part].cap = (int) std::lround (15.0 * std::clamp (ratio, 0.0, 1.0));
}

void SoftDecay::reset()
{
    for (auto& p : parts)
        p = PartState {};
}

int SoftDecay::levelAt (const PartState& p, double now) const
{
    const double t = now - p.start - attackSeconds (p.env.attack, clock);
    if (t <= 0)
        return 15;
    const int env = decayLevel (p.env.decay, p.env.sustain, t * clock);
    // the nearest sustain level: the hardware envelope falls to level * 17 (0x11)
    return std::max (p.env.sustain, (int) std::lround (env / 17.0));
}
