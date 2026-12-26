#include "sstr/HumFilter.h"

#include <algorithm>
#include <cmath>

namespace sstr {

void HumFilter::prepare (double sampleRate, double mainsHz, double gain)
{
    period = mainsHz > 0.0 ? std::max (1, (int) std::lround (sampleRate / mainsHz)) : 0;
    g = (float) gain;
    norm = (1.0f + g) / 2.0f;
    xs.assign ((size_t) std::max (1, period), 0.0f);
    ys.assign ((size_t) std::max (1, period), 0.0f);
    pos = 0;
}

void HumFilter::reset()
{
    std::fill (xs.begin(), xs.end(), 0.0f);
    std::fill (ys.begin(), ys.end(), 0.0f);
    pos = 0;
}

void HumFilter::process (float* x, int n)
{
    if (period <= 0)
        return;
    for (int i = 0; i < n; ++i)
    {
        const float in = x[i];
        const float y = norm * (in - xs[(size_t) pos]) + g * ys[(size_t) pos];
        xs[(size_t) pos] = in;
        ys[(size_t) pos] = y;
        x[i] = y;
        if (++pos == period)
            pos = 0;
    }
}

} // namespace sstr
