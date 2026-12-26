// Test signals: Karplus-Strong plucks (as probes/pitch_probe.py), and a small WAV reader.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace sstr::test {

inline double noteHz (int midi) { return 440.0 * std::pow (2.0, (midi - 69) / 12.0); }

inline std::vector<float> karplusStrong (double hz, double seconds, double sr, std::mt19937& rng, double bright = 0.5)
{
    const int n = (int) (seconds * sr);
    const double period = sr / hz;
    const int p = (int) period;
    const double frac = period - p, c = (1 - frac) / (1 + frac);
    std::uniform_real_distribution<double> u (-1.0, 1.0);
    std::vector<double> buf ((size_t) p);
    for (auto& v : buf)
        v = u (rng);
    const int pos = std::max (1, p / 5);   // pluck position comb
    std::vector<double> combed ((size_t) p);
    for (int i = 0; i < p; ++i)
        combed[(size_t) i] = buf[(size_t) i] - buf[(size_t) ((i - pos + p) % p)];
    buf = combed;
    std::vector<double> out ((size_t) n);
    int idx = 0;
    double prevX = 0, prevY = 0, peak = 1e-9;
    const double damp = 0.996 + 0.003 * bright;
    for (int i = 0; i < n; ++i)
    {
        const double x = buf[(size_t) idx];
        out[(size_t) i] = x;
        peak = std::max (peak, std::abs (x));
        const double nxt = buf[(size_t) ((idx + 1) % p)];
        const double avg = damp * (bright * x + (1 - bright) * 0.5 * (x + nxt));
        const double y = c * avg + prevX - c * prevY;
        prevX = avg;
        prevY = y;
        buf[(size_t) idx] = y;
        idx = (idx + 1) % p;
    }
    std::vector<float> f ((size_t) n);
    for (int i = 0; i < n; ++i)
        f[(size_t) i] = (float) (out[(size_t) i] / peak);
    return f;
}

struct Take
{
    std::vector<float> signal;
    std::vector<std::pair<int, int>> truth;   // (onset sample, MIDI note)
};

/// Plucks one after another, each muted just before the next (as pitch_probe.synth_take).
inline Take synthTake (const std::vector<int>& notes, double sr, double gap = 0.8, unsigned seed = 1)
{
    std::mt19937 rng (seed);
    std::normal_distribution<double> noise (0.0, 0.002);
    Take t;
    const int total = (int) ((0.3 + gap * (double) notes.size() + 0.5) * sr);
    t.signal.resize ((size_t) total);
    for (auto& v : t.signal)
        v = (float) noise (rng);
    for (size_t k = 0; k < notes.size(); ++k)
    {
        const int t0 = (int) ((0.3 + gap * (double) k) * sr);
        auto tone = karplusStrong (noteHz (notes[k]), gap + 0.3, sr, rng);
        const int end = std::min (total, t0 + (int) tone.size());
        const int fade = (int) (96 * sr / 48000);
        for (int i = 0; i < fade; ++i)
            t.signal[(size_t) (t0 - fade + i)] *= (float) (1.0 - 0.95 * i / fade);
        for (int i = t0; i < total; ++i)
            t.signal[(size_t) i] *= 0.05f;
        for (int i = t0; i < end; ++i)
            t.signal[(size_t) i] += 0.5f * tone[(size_t) (i - t0)];
        t.truth.push_back ({ t0, notes[k] });
    }
    return t;
}

/// PCM 16/24/32-bit or float WAV: the louder channel, and its rate. Empty if unreadable.
inline std::vector<float> loadWav (const std::string& path, double& rate)
{
    std::ifstream in (path, std::ios::binary);
    if (! in)
        return {};
    std::vector<char> d ((std::istreambuf_iterator<char> (in)), {});
    auto u16 = [&] (size_t o) { uint16_t v; std::memcpy (&v, &d[o], 2); return v; };
    auto u32 = [&] (size_t o) { uint32_t v; std::memcpy (&v, &d[o], 4); return v; };
    if (d.size() < 12 || std::memcmp (d.data(), "RIFF", 4) != 0 || std::memcmp (&d[8], "WAVE", 4) != 0)
        return {};
    int fmt = 0, ch = 0, bits = 0;
    size_t dataAt = 0, dataLen = 0;
    for (size_t o = 12; o + 8 <= d.size();)
    {
        const uint32_t len = u32 (o + 4);
        if (std::memcmp (&d[o], "fmt ", 4) == 0)
        {
            fmt = u16 (o + 8);
            ch = u16 (o + 10);
            rate = u32 (o + 12);
            bits = u16 (o + 22);
            if (fmt == 0xFFFE)   // extensible: the sub-format's first two bytes
                fmt = u16 (o + 32);
        }
        else if (std::memcmp (&d[o], "data", 4) == 0)
        {
            dataAt = o + 8;
            dataLen = std::min<size_t> (len, d.size() - dataAt);
        }
        o += 8 + len + (len & 1);
    }
    if (dataAt == 0 || ch <= 0 || bits <= 0)
        return {};
    const int bytes = bits / 8;
    const size_t frames = dataLen / (size_t) (bytes * ch);
    std::vector<std::vector<float>> chans ((size_t) ch, std::vector<float> (frames));
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < ch; ++c)
        {
            const char* p = &d[dataAt + (i * (size_t) ch + (size_t) c) * (size_t) bytes];
            float v = 0;
            if (fmt == 3 && bits == 32)
                std::memcpy (&v, p, 4);
            else if (bits == 16)
            {
                int16_t s;
                std::memcpy (&s, p, 2);
                v = s / 32768.0f;
            }
            else if (bits == 24)
            {
                int32_t s = (uint8_t) p[0] | ((uint8_t) p[1] << 8) | ((int8_t) p[2] << 16);
                v = (float) s / 8388608.0f;
            }
            else if (bits == 32)
            {
                int32_t s;
                std::memcpy (&s, p, 4);
                v = (float) ((double) s / 2147483648.0);
            }
            chans[(size_t) c][i] = v;
        }
    size_t best = 0;
    double bestE = -1;
    for (size_t c = 0; c < chans.size(); ++c)
    {
        double e = 0;
        for (float v : chans[c])
            e += (double) v * v;
        if (e > bestE)
        {
            bestE = e;
            best = c;
        }
    }
    return chans[best];
}

} // namespace sstr::test
