// Mains buzz out of the tracker's input: a comb of narrow notches at every multiple of the mains
// frequency (50 or 60 Hz), flat between them.
//
// Why: a single-coil (neck) pickup facing computer monitors picks up their power supplies' buzz,
// which is all exact harmonics of the mains: 60 Hz plus a cluster at 1.3-3.3 kHz in the user's
// take. It is strong in the treble the onset detector listens to, so picks stopped counting (the
// neck take with buzz at -40 dB: 19 notes of 47; at -30 dB: none).
//
//   y[n] = (1 + g) / 2 * (x[n] - x[n - P]) + g * y[n - P],   P = rate / mains (800 at 48 kHz, 60 Hz)
//
// Each notch is about (1 - g) / pi * mains wide (g = 0.95: 1 Hz, so a small drift of the grid
// stays inside even at the 55th harmonic) and settles in about P / (1 - g) samples (0.3 s). A
// guitar partial lands that close to a mains harmonic only now and then. The filter subtracts a
// decaying average of earlier mains periods (5 % of the last one): the stationary buzz goes, a
// pick barely changes.
#pragma once

#include <vector>

namespace sstr {

class HumFilter
{
public:
    /// mainsHz 0 = off (process() leaves the signal as it is). Allocates: not on the audio thread.
    void prepare (double sampleRate, double mainsHz, double g = 0.95);
    bool active() const { return period > 0; }
    void reset();
    /// In place. RT-safe.
    void process (float* x, int n);

private:
    std::vector<float> xs, ys;
    int period = 0, pos = 0;
    float g = 0.95f, norm = 0.975f;
};

} // namespace sstr
