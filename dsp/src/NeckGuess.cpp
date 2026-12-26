#include "sstr/NeckGuess.h"

#include <cmath>

namespace sstr {

int NeckGuess::places (int note, std::array<NeckPlace, kStrings>& out)
{
    int n = 0;
    for (int s = 0; s < kStrings; ++s)
        if (const int f = note - kOpen[(size_t) s]; f >= 0 && f <= kFrets)
            out[(size_t) n++] = { s, f };
    return n;
}

NeckPlace NeckGuess::play (int note, double t)
{
    if (t - last > kPauseS)
        handFret = kRestHand;
    last = t;
    std::array<NeckPlace, kStrings> all;
    const int n = places (note, all);
    NeckPlace best;
    double bestCost = 1e9;
    for (int i = 0; i < n; ++i)
    {
        // near the hand; an open string counts as close to a hand in open position only
        const double cost = std::abs (all[(size_t) i].fret - handFret) + 0.15 * all[(size_t) i].fret;
        if (cost < bestCost)
        {
            bestCost = cost;
            best = all[(size_t) i];
        }
    }
    if (best.valid() && best.fret > 0)   // an open string doesn't move the hand
        handFret += 0.5 * (best.fret - handFret);
    return best;
}

double NeckGuess::bend (double hz, int note)
{
    return hz > 0.0 ? 69.0 + 12.0 * std::log2 (hz / 440.0) - note : 0.0;
}

} // namespace sstr
