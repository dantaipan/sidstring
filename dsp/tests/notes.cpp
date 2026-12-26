// sstr-notes take.wav [low|normal|high] [off|50|60] [hfc threshold: < 0 by the sensitivity, 0 off]
// SIDstring's tracker and voicer on a mono take, for probes/compare: "onset,<s>" for each pick the
// tracker detects, "noteon,<s>,<midi>" for each note the voicer plays.
#include "Synth.h"
#include "sstr/GuitarVoicer.h"

#include <cstdio>
#include <cstdlib>
#include <string>

int main (int argc, char** argv)
{
    using namespace sstr;
    if (argc < 2)
    {
        std::fprintf (stderr, "usage: %s take.wav [low|normal|high] [off|50|60] [hfc threshold]\n", argv[0]);
        return 2;
    }
    double sr = 0;
    auto x = test::loadWav (argv[1], sr);
    if (x.empty())
    {
        std::fprintf (stderr, "can't read %s\n", argv[1]);
        return 1;
    }
    PitchTracker::Settings s;
    const std::string sens = argc > 2 ? argv[2] : "normal", hum = argc > 3 ? argv[3] : "off";
    s.sensitivity = sens == "high" ? Sensitivity::High : sens == "low" ? Sensitivity::Low : Sensitivity::Normal;
    s.mains = hum == "50" ? Mains::Hz50 : hum == "60" ? Mains::Hz60 : Mains::Off;
    if (argc > 4)
        s.hfcThreshold = std::atof (argv[4]);
    PitchTracker tr (sr, s);
    GuitarVoicer v;
    v.setChannels (2);
    NoteEvent out[8];
    tr.process (x.data(), (int) x.size(), [&] (const TrackFrame& f) {
        if (f.onset)
            std::printf ("onset,%.5f\n", f.time);
        const int n = v.process (f, out);
        for (int i = 0; i < n; ++i)
            if (out[i].type == NoteEvent::Type::NoteOn)
                std::printf ("noteon,%.5f,%d\n", f.time, out[i].note);
    });
}
