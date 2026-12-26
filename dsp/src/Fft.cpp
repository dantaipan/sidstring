#include "sstr/Fft.h"

#include <cmath>
#include <utility>

namespace sstr {

int nextPow2 (int n)
{
    int p = 1;
    while (p < n)
        p <<= 1;
    return p;
}

Fft::Fft (int maxSize) : maxN (nextPow2 (maxSize))
{
    cosT.resize ((size_t) maxN / 2);
    sinT.resize ((size_t) maxN / 2);
    for (int k = 0; k < maxN / 2; ++k)
    {
        double a = -2.0 * M_PI * k / maxN;
        cosT[(size_t) k] = (float) std::cos (a);
        sinT[(size_t) k] = (float) std::sin (a);
    }
}

void Fft::transform (float* re, float* im, int n, bool inverse) const
{
    for (int i = 1, j = 0; i < n; ++i)   // bit reversal
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1)
            j ^= bit;
        j ^= bit;
        if (i < j)
        {
            std::swap (re[i], re[j]);
            std::swap (im[i], im[j]);
        }
    }
    const float sign = inverse ? -1.0f : 1.0f;
    for (int len = 2; len <= n; len <<= 1)
    {
        const int half = len / 2, step = maxN / len;
        for (int i = 0; i < n; i += len)
            for (int k = 0; k < half; ++k)
            {
                const float wr = cosT[(size_t) (k * step)], wi = sign * sinT[(size_t) (k * step)];
                const int a = i + k, b = a + half;
                const float vr = re[b] * wr - im[b] * wi, vi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - vr;
                im[b] = im[a] - vi;
                re[a] += vr;
                im[a] += vi;
            }
    }
}

} // namespace sstr
