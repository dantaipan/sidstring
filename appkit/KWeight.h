// The K-weighting of ITU-R BS.1770 (LUFS): a high shelf of about +4 dB above 2 kHz (the head),
// then a high-pass at about 40 Hz. Levels through it follow how loud a sound seems, so a dark bass
// and a bright lead can be compared. Coefficients for 48 kHz (the C64U's stream is 47.98 kHz).
#pragma once

struct KWeight
{
    double process (double x) noexcept
    {
        const double y1 = 1.53512485958697 * x + s1[0];
        s1[0] = -2.69169618940638 * x + 1.69065929318241 * y1 + s1[1];
        s1[1] = 1.19839281085285 * x - 0.73248077421585 * y1;
        const double y2 = y1 + s2[0];
        s2[0] = -2.0 * y1 + 1.99004745483398 * y2 + s2[1];
        s2[1] = y1 - 0.99007225036621 * y2;
        return y2;
    }
    void reset() noexcept { s1[0] = s1[1] = s2[0] = s2[1] = 0.0; }

private:
    double s1[2] {}, s2[2] {};   // transposed direct form II, one per biquad
};
