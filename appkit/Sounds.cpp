#include "Sounds.h"

namespace sounds {

namespace {
struct Sound
{
    msid::Preset chip;          // what the SID runs: A = D = R, sustain 15
    SoftDecay::Envelope env;    // the sound's own attack, decay and sustain (SoftDecay)
};

// `a`, `d`, `s`: the sound as a SID patch would give it. The chip gets decay and release equal to
// the attack and sustain 15; SoftDecay plays the decay to `s` by lowering the sustain.
Sound make (const char* name, const char* wave, int pw, int a, int d, int s, const char* filter, int cutoff, int res,
           int volume = 15)
{
    msid::Preset p;
    p.name = name;
    p.waveform = wave;
    p.pulseWidth = pw;
    p.attack = a;
    p.decay = a;
    p.sustain = 15;
    p.release = a;
    p.filterMode = filter;
    p.filterVoices = std::string (filter) != "off";
    p.cutoff = cutoff;
    p.resonance = res;
    p.volume = volume;
    return { p, { a, d, s } };
}

// A held note sits at its sustain level, so the sounds keep a high sustain (the guitar's own decay
// ends the note).
// The 6581's "ADSR delay": a gate-on waits up to 33 ms (the envelope's 15-bit rate counter
// wrapping) when a rate before it was slower than the attack. Measured on the C64U: only
// A = D = R never delays a note; a slower decay (even D1 after A0) delays 7-15 % of them, a slower
// release (A0 D9 R4) every one. So the decay is SoftDecay's, and the release is the attack's.
// Every pick also takes a voice that has been resting (voiceModes(): "poly", split layout).
// The 6581's filter differs from chip to chip: on the user's C64U, Square Lead through a fully
// open low-pass (cutoff 2047, no resonance) came out 5.8 dB quieter on one SID than the other, so
// in Mono repeated notes went loud, soft, loud (NOTES.md "Alternating loud/quiet notes in Mono").
// A filter that is fully open does nothing for the sound, so those sounds skip it ("off"). Even
// unfiltered, Square Lead still differed by 2.2 dB between the chips, so Mono plays every sound on
// one SID (monoOnOneSid()). Skipping the filter made those three sounds about 8 dB louder (the
// 6581's filter path loses 7.5-11 dB on these chips), so they run the SID's volume at 5 (-9.5 dB).
// Measured on the C64U after that, Square Lead and Organ were about 4 dB above the other five, so
// the user had them 2 dB lower: Square Lead at 4, Organ at 12 (-1.9 dB each).
// Organ held at full level with no decay, so a repeated pick (a fresh voice at the same level, and
// the two SIDs matched) made no sound of its own: it has an accent, 15 to 11 (-2.7 dB) in 0.2 s.
const std::vector<Sound>& sounds()
{
    static const std::vector<Sound> list {
        make ("Square Lead", "pulse", 2048, 0, 9, 11, "off", 2047, 0, 4),
        make ("Fuzz Saw", "saw", 2048, 0, 8, 11, "lp", 1300, 6),
        make ("Thin Pulse", "pulse", 500, 0, 6, 12, "off", 2047, 0, 5),
        make ("Flute", "tri", 2048, 2, 8, 12, "off", 2047, 0, 5),
        make ("Synth Bass", "saw", 2048, 0, 8, 8, "lp", 650, 10),
        make ("Pluck", "pulse", 1024, 0, 7, 0, "lp", 1200, 6),
        make ("Organ", "tri+pulse", 2048, 0, 11, 11, "off", 2047, 0, 12),
    };
    return list;
}
} // namespace

const std::vector<msid::Preset>& presets()
{
    static const std::vector<msid::Preset> list = [] {
        std::vector<msid::Preset> out;
        for (auto& s : sounds())
            out.push_back (s.chip);
        return out;
    }();
    return list;
}

SoftDecay::Envelope envelope (int sound)
{
    const auto& l = sounds();
    return sound >= 0 && sound < (int) l.size() ? l[(size_t) sound].env : SoftDecay::Envelope {};
}

bool usesFilter (int sound)
{
    const auto& l = sounds();
    return sound >= 0 && sound < (int) l.size() && l[(size_t) sound].chip.filterVoices.value_or (false);
}

bool monoOnOneSid (int voiceMode)
{
    return voiceMode == 0;
}

std::vector<std::string> names()
{
    std::vector<std::string> out;
    for (auto& p : presets())
        out.push_back (*p.name);
    return out;
}

const std::vector<std::string>& voiceModes()
{
    // "Mono" plays as the engine's poly mode: the voicer sends one note at a time anyway, and poly
    // gives each pick the voice released longest ago (no ADSR delay, see presets()). The engine's
    // own mono mode re-gates one voice, which waits up to 33 ms on most picks.
    static const std::vector<std::string> m { "poly", "octave", "fifth", "unison" };
    return m;
}

const std::vector<std::string>& voiceModeLabels()
{
    static const std::vector<std::string> l { "Mono", "Octaves", "Fifths", "Unison" };
    return l;
}

} // namespace sounds
