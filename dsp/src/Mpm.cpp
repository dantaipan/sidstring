#include "sstr/Mpm.h"

#include <algorithm>
#include <cmath>

namespace sstr {

Mpm::Mpm (double sampleRate, int maxWindow, double minHz, double maxHz, double keyThreshold)
    : sr (sampleRate),
      maxWin (maxWindow),
      minLag ((int) (sampleRate / maxHz)),
      lagCap ((int) (sampleRate / minHz) + 2),
      key (keyThreshold),
      fft (maxWindow + maxWindow / 2 + 1)
{
    re.resize ((size_t) fft.maxSize());
    im.resize ((size_t) fft.maxSize());
    nsdf.resize ((size_t) maxWin / 2 + 2);
    cs.resize ((size_t) maxWin + 1);
    peakLag.reserve ((size_t) maxWin);
    peakVal.reserve ((size_t) maxWin);
}

Pitch Mpm::estimate (const float* x, int n)
{
    n = std::min (n, maxWin);
    const int maxLag = std::min (n / 2, lagCap);
    if (maxLag <= minLag + 2)
        return {};

    double mean = 0.0;
    for (int i = 0; i < n; ++i)
        mean += x[i];
    mean /= n;

    // autocorrelation by FFT (zero-padded so lags up to maxLag don't wrap)
    const int size = nextPow2 (n + maxLag + 1);
    cs[0] = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const float v = (float) (x[i] - mean);
        re[(size_t) i] = v;
        im[(size_t) i] = 0.0f;
        cs[(size_t) i + 1] = cs[(size_t) i] + (double) v * v;
    }
    std::fill (re.begin() + n, re.begin() + size, 0.0f);
    std::fill (im.begin() + n, im.begin() + size, 0.0f);
    fft.transform (re.data(), im.data(), size, false);
    for (int i = 0; i < size; ++i)
    {
        re[(size_t) i] = re[(size_t) i] * re[(size_t) i] + im[(size_t) i] * im[(size_t) i];
        im[(size_t) i] = 0.0f;
    }
    fft.transform (re.data(), im.data(), size, true);
    const float scale = 1.0f / (float) size;

    for (int lag = 0; lag <= maxLag; ++lag)
    {
        const double m = cs[(size_t) (n - lag)] + (cs[(size_t) n] - cs[(size_t) lag]);
        nsdf[(size_t) lag] = (float) (2.0 * re[(size_t) lag] * scale / std::max (m, 1e-12));
    }

    // key maxima: the highest point between each positive-going and negative-going zero crossing
    peakLag.clear();
    peakVal.clear();
    bool pos = false;
    int bestI = 0;
    float bestV = -1.0f;
    for (int i = 1; i < maxLag; ++i)
    {
        const float a = nsdf[(size_t) i - 1], b = nsdf[(size_t) i];
        if (a <= 0.0f && b > 0.0f)
        {
            pos = true;
            bestI = i;
            bestV = b;
        }
        else if (pos && a > 0.0f && b <= 0.0f)
        {
            if (bestI >= minLag)
            {
                peakLag.push_back (bestI);
                peakVal.push_back (bestV);
            }
            pos = false;
        }
        else if (pos && b > bestV)
        {
            bestI = i;
            bestV = b;
        }
    }
    // a lobe still open at the last lag counts when its top is clearly inside (a low string's
    // fundamental: a sawtooth-like wave stays positive to about 1.2 periods)
    if (pos && bestI >= minLag && bestI < maxLag - 3 && nsdf[(size_t) maxLag - 1] < bestV)
    {
        peakLag.push_back (bestI);
        peakVal.push_back (bestV);
    }
    if (peakLag.empty())
        return {};
    const float top = *std::max_element (peakVal.begin(), peakVal.end());
    for (size_t k = 0; k < peakLag.size(); ++k)
        if (peakVal[k] >= key * top)
        {
            const int i = peakLag[k];
            const float a = nsdf[(size_t) i - 1], b = nsdf[(size_t) i], c = nsdf[(size_t) i + 1];
            const float d = a - 2.0f * b + c;
            const float shift = d != 0.0f ? 0.5f * (a - c) / d : 0.0f;
            return { (float) (sr / (i + shift)), peakVal[k] };
        }
    return {};
}

} // namespace sstr
