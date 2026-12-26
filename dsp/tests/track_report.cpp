// sstr-track-report take.wav: every pick the C++ tracker finds, as probes/di_report.py prints.
#include "Report.h"
#include "sstr/NeckGuess.h"
#include "Synth.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::fprintf (stderr, "usage: %s take.wav [low|normal|high] [off|50|60|both: mains buzz the onsets ignore] [--csv]\n", argv[0]);
        return 2;
    }
    // --csv (anywhere): one line per onset, "onset,first,firstHz,settledHz,endedAt", for scripts
    bool csv = false;
    for (int i = 1; i < argc; ++i)
        if (std::string (argv[i]) == "--csv")
        {
            csv = true;
            for (int j = i; j + 1 < argc; ++j)
                argv[j] = argv[j + 1];
            --argc;
            break;
        }
    double sr = 0;
    auto x = sstr::test::loadWav (argv[1], sr);
    if (x.empty())
    {
        std::fprintf (stderr, "can't read %s\n", argv[1]);
        return 1;
    }
    auto t0 = std::chrono::steady_clock::now();
    sstr::PitchTracker::Settings set;
    if (argc > 2)
        set.sensitivity = std::string (argv[2]) == "high" ? sstr::Sensitivity::High
                        : std::string (argv[2]) == "low"  ? sstr::Sensitivity::Low : sstr::Sensitivity::Normal;
    if (argc > 3)
        set.mains = std::string (argv[3]) == "50" ? sstr::Mains::Hz50 : std::string (argv[3]) == "60" ? sstr::Mains::Hz60
                  : std::string (argv[3]) == "both" ? sstr::Mains::Both : sstr::Mains::Off;
    auto notes = sstr::test::trackAll (x, sr, set);
    if (csv)
    {
        std::printf ("onset,first,firstHz,settledHz,endedAt\n");
        for (auto& r : notes)
            std::printf ("%.5f,%.5f,%.3f,%.3f,%.5f\n", r.onset, r.first, r.firstHz, r.settledHz, r.endedAt);
        return 0;
    }
    double secs = std::chrono::duration<double> (std::chrono::steady_clock::now() - t0).count();
    std::printf ("%zu onsets (%.1f s of audio tracked in %.0f ms: %.2f%% of real time)\n", notes.size(),
                 (double) x.size() / sr, secs * 1000, 100.0 * secs / ((double) x.size() / sr));
    std::printf ("%7s %8s  %10s  %10s  %7s  %-6s note\n", "t (s)", "->pitch", "first", "settled", "ends", "neck");
    sstr::NeckGuess neck;
    const char* names[] = { "E", "A", "D", "G", "B", "e" };
    for (auto& r : notes)
    {
        char ms[16] = "      -", ends[16] = "-";
        if (r.first > 0)
            std::snprintf (ms, sizeof ms, "%6.1fms", r.first * 1000);
        if (r.endedAt > 0)
            std::snprintf (ends, sizeof ends, "%.2f", r.endedAt);
        std::string flag;
        if (r.first < 0)
            flag = "no pitch";
        else if (r.settledHz > 0 && std::abs (1200 * std::log2 (r.firstHz / r.settledHz)) > 50)
            flag = "first off by " + std::to_string ((int) std::lround (1200 * std::log2 (r.firstHz / r.settledHz))) + "c";
        char at[16] = "-";
        double hz = r.first > 0 ? r.firstHz : 0;   // the note the voicer plays (its first pitch)
        if (hz > 0)
        {
            auto place = neck.play ((int) std::lround (69 + 12 * std::log2 (hz / 440)), r.onset);
            if (place.valid())
                std::snprintf (at, sizeof at, "%s%d", names[place.string], place.fret);
            if (r.endedAt > 0)
                neck.holding (r.endedAt);
        }
        std::printf ("%7.2f %8s  %10s  %10s  %7s  %-6s %s\n", r.onset, ms, sstr::test::noteName (r.first > 0 ? r.firstHz : 0).c_str(),
                     sstr::test::noteName (r.settledHz).c_str(), ends, at, flag.c_str());
    }
}
