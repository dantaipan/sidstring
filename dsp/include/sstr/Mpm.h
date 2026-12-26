// McLeod pitch method (MPM, the normalized square difference function): the pitch of a short
// window and how clearly periodic it is. A port of probes/pitch_probe.py's mpm().
#pragma once

#include "sstr/Fft.h"

#include <vector>

namespace sstr {

struct Pitch
{
    float hz = 0.0f;        // 0: no pitch
    float clarity = 0.0f;   // the NSDF peak, 0..1
};

class Mpm
{
public:
    Mpm (double sampleRate, int maxWindow, double minHz = 70.0, double maxHz = 1400.0, double keyThreshold = 0.88);
    /// x: n samples, n <= maxWindow. No allocation.
    Pitch estimate (const float* x, int n);

private:
    double sr;
    int maxWin, minLag, lagCap;
    double key;
    Fft fft;
    std::vector<float> re, im, nsdf;
    std::vector<double> cs;
    std::vector<int> peakLag;
    std::vector<float> peakVal;
};

} // namespace sstr
