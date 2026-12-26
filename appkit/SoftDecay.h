// SoftDecay: a sound's decay, done by stepping the SID's sustain level down while the note holds.
//
// Why: the 6581's "ADSR delay". A gate-on waits up to 32768 cycles (33 ms) for the envelope's
// 15-bit rate counter to wrap when an earlier, slower rate left the counter past the attack's
// period. Measured on the C64U (NOTES.md, "Analog out measured"): only decay = attack (and release
// = attack) never delays a note; any slower decay delays 7-15 % of them by about 33 ms.
//
// So the chip runs every sound with A = D = R and sustain 15, and SoftDecay walks the sustain
// register down along the SID's own decay curve (its rate table and exponential steps) to the
// sound's sustain level. Lowering the sustain while gated makes the envelope fall to it at the
// (fast) hardware decay rate: a staircase of up to 15 steps that follows the real curve.
//
// Fade with the string (follow()): the guitar's level caps the sustain too, so the SID fades as the
// string does; the lower of the two is written.
//
// Pure: no engine, no JUCE, no allocation after construction. Parts are indexes (one per SID in
// the engine's split layout); the caller writes the levels.
#pragma once

#include <array>
#include <vector>

class SoftDecay
{
public:
    struct Envelope
    {
        int attack = 0, decay = 0, sustain = 15;   // SID rates 0-15, sustain level 0-15
    };

    static constexpr double kPalClock = 985248.0;
    static constexpr double kNtscClock = 1022727.0;

    /// Cycles one envelope step takes at a rate (the SID's rate period table).
    static int ratePeriod (int rate);
    /// Seconds the attack takes from 0 to the peak (255).
    static double attackSeconds (int rate, double clockHz);
    /// The envelope counter (0-255) `cycles` into a decay from the peak toward sustain * 17.
    static int decayLevel (int rate, int sustain, double cycles);

    explicit SoftDecay (int maxParts = 16) : parts ((size_t) maxParts) {}

    void setClock (double hz) { clock = hz; }

    /// A note starts on a part at time `now` (seconds). Returns true when the part's sustain must
    /// be raised to 15 first (it was left lower by an earlier note).
    bool noteOn (int part, const Envelope& env, double now);
    /// The part's note ends: its sustain no longer matters (release ignores it).
    void noteOff (int part);
    /// Fade with the string: the held note's sustain at most `ratio` (0-1) of the peak, until its
    /// next noteOn.
    void follow (int part, double ratio);
    /// Forget every part (a new sound, a panic, a new connection). The caller set the sustain.
    void reset();

    /// Calls write (part, level) for each part whose sustain level should change now.
    template <typename F>
    void tick (double now, F&& write)
    {
        for (int i = 0; i < (int) parts.size(); ++i)
        {
            auto& p = parts[(size_t) i];
            if (! p.gated)
                continue;
            if (p.decaying && levelAt (p, now) <= p.env.sustain)
                p.decaying = false;   // at the sound's sustain: its own decay is done
            const int own = p.decaying ? levelAt (p, now) : p.env.sustain;
            const int level = std::min (own, p.cap);
            if (level != p.written)
            {
                write (i, level);
                p.written = level;
            }
        }
    }

    /// The sustain level last written for a part (15 for a part never decayed).
    int written (int part) const { return valid (part) ? parts[(size_t) part].written : 15; }

private:
    struct PartState
    {
        bool gated = false;      // a note holds
        bool decaying = false;   // ... and its sound's decay is still on the way down
        int cap = 15;            // the string's level, in sustain steps (follow())
        Envelope env;
        double start = 0;
        int written = 15;
    };
    bool valid (int part) const { return part >= 0 && part < (int) parts.size(); }
    int levelAt (const PartState& p, double now) const;

    std::vector<PartState> parts;
    double clock = kPalClock;
};
