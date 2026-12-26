// The tracker over a whole signal, one entry per pick: as probes/di_report.py, to compare the two.
#pragma once

#include "sstr/PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace sstr::test {

struct NoteReport
{
    double onset = 0;       // seconds (end of the onset hop)
    double first = -1;      // seconds from the onset to the first settled pitch, -1: none
    double firstHz = 0;
    double settledHz = 0;   // median pitch 60-250 ms after the onset
    double endedAt = -1;    // seconds
};

inline std::vector<NoteReport> trackAll (const std::vector<float>& x, double sr, PitchTracker::Settings s = {})
{
    PitchTracker tr (sr, s);
    std::vector<NoteReport> out;
    std::vector<std::vector<double>> settled;
    tr.process (x.data(), (int) x.size(), [&] (const TrackFrame& f) {
        if (f.onset)
        {
            out.push_back ({ f.time });
            settled.emplace_back();
        }
        if (out.empty())
            return;
        auto& r = out.back();
        if (f.first)
        {
            r.first = f.time - r.onset;
            r.firstHz = f.hz;
        }
        const double since = f.time - r.onset;
        if (f.hz > 0 && since > 0.06 && since < 0.25)
            settled.back().push_back (f.hz);
        if (f.ended && r.endedAt < 0)
            r.endedAt = f.time;
    });
    for (size_t i = 0; i < out.size(); ++i)
        if (auto& v = settled[i]; ! v.empty())
        {
            std::sort (v.begin(), v.end());
            out[i].settledHz = v[v.size() / 2];
        }
    return out;
}

inline std::string noteName (double hz)
{
    if (hz <= 0)
        return "-";
    static const char* names[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
    const double m = 69 + 12 * std::log2 (hz / 440);
    const int r = (int) std::lround (m);
    char buf[32];
    std::snprintf (buf, sizeof buf, "%s%d%+.0fc", names[((r % 12) + 12) % 12], r / 12 - 1, (m - r) * 100);
    return buf;
}

inline int midiOf (double hz) { return hz > 0 ? (int) std::lround (69 + 12 * std::log2 (hz / 440)) : -1; }

} // namespace sstr::test
