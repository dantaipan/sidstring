// A small in-place radix-2 complex FFT (no allocation after construction), for the pitch
// tracker's autocorrelation. Unnormalized: inverse(forward(x)) = n * x.
#pragma once

#include <vector>

namespace sstr {

class Fft
{
public:
    explicit Fft (int maxSize);   // a power of two
    int maxSize() const { return maxN; }
    /// re/im: n values each, n a power of two <= maxSize.
    void transform (float* re, float* im, int n, bool inverse) const;

private:
    int maxN;
    std::vector<float> cosT, sinT;   // e^{-2 pi i k / maxN}, k < maxN / 2
};

int nextPow2 (int n);

} // namespace sstr
