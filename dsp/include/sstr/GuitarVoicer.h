// Tracker frames -> note events for a mono synth (SIDwire's engine in "mono" mode, a ±range
// pitch bend). A note starts on its first settled pitch, at the nearest semitone, with the rest
// as bend; from then on every pitch rides on the bend (bends, vibrato, slides, hammer-ons), so the
// SID follows the string continuously and never re-gates mid-note. A new pick re-gates only
// when its pitch is known, so the old note sounds until the new one can start.
//
// Each new note goes to the next of `channels` MIDI channels (one SID each, in the engine's split
// layout), round robin: the 6581 delays a gate-on up to 33 ms when it re-gates a voice that was
// just playing (its "ADSR delay"), so a new pick, even of the same note, plays a voice that has
// been resting. Bends go to the sounding note's channel only. (SIDstring gives it one channel
// unless Play on is Both: two 6581s sound different. The engine then takes that SID's voices in
// turn, and attack = decay = release keeps the ADSR delay away.)
//
// What it doesn't follow (a live session, NOTES.md "First live session"): a pitch moving faster than
// a finger bends, a string being damped, or a jump up to a harmonic of the sounding pitch (2x to 8x,
// an overtone outweighing a fading or lightly picked fundamental; NOTES.md "Harmonics"). Before a pick, the pick touches the ringing string for
// 30-50 ms: its pitch slides up 2-6 semitones while its level falls ~20 dB, then the new note
// starts. Followed, that is a scoop on the SID, at full level, before most picks. So a pitch is
// taken only when it is steady (it agrees, within kMaxRate, with the pitches of the last kSteadyS;
// kJumpSteadyS for a move of more than kJump from the SID's pitch: a fretted note stays put, a
// touched string keeps moving or goes quiet), and the string isn't being
// damped: its recent level (the last 1.5 periods) more than kDampDb below its loudest in the last
// 40 ms of this note. Then the SID goes back to the pitch it had at that loudest hop (the slide
// starts a little before the level falls far enough to tell) and holds it until the level comes
// back up to where it fell from (that level fading at kDampFade, faster than a string dies away),
// or for kDampMaxS at most: a pick follows its touch within ~50 ms, and a slide that loses level
// should not stay held. A low string's touch is gentler (the level falls only a few dB before the
// pick), so a pick's onset also puts the old note back to its pitch at its loudest hop of the last
// 60 ms, held until the new note starts.
#pragma once

#include "sstr/PitchTracker.h"

#include <array>
#include <cmath>

namespace sstr {

struct NoteEvent
{
    enum class Type { NoteOn, NoteOff, Bend, Level };
    Type type = Type::NoteOn;
    int note = 0;    // MIDI note
    int value = 0;   // velocity 1-127, bend -8192..8191, or level 0-127 (the string against its pick)
    int channel = 0; // 0-based MIDI channel
};

class GuitarVoicer
{
public:
    static constexpr int kMaxEvents = 4;

    explicit GuitarVoicer (double bendRangeSemitones = 12.0);

    void setTranspose (int semitones) { transpose = semitones; }   // from the next note on
    int getTranspose() const { return transpose; }
    void setChannels (int n) { channels = n < 1 ? 1 : (n > 16 ? 16 : n); }   // from the next note on
    /// Fade with the string: Level events for the sounding note, the string's level against its
    /// loudest around the pick (0-127), each time that falls by a SID sustain step (1/15). It only
    /// falls: a SID envelope can't rise again while the note holds.
    void setFollowLevel (bool on) { followLevel = on; }

    /// Events for one tracker frame, into out (at most kMaxEvents). Returns how many.
    int process (const TrackFrame& f, NoteEvent* out);
    /// End the sounding note now (the synth is turned off). Returns 0 or 1 events.
    int release (NoteEvent* out);

    /// The sounding note (-1: none), and the pitch it plays (MIDI note + bend, without transpose).
    int sounding() const { return note; }
    double playedPitch() const { return pitch; }

    static int velocityFor (float peak);   // the pick's peak |x| -> 1-127
    static double midiOf (double hz) { return 69.0 + 12.0 * std::log2 (hz / 440.0); }

private:
    int bendFor (double semitones) const;

    double range;
    int transpose = 0;
    int channels = 1, channel = 0;
    int note = -1;          // the MIDI note sent (with transpose)
    int sentBend = 0;
    double pitch = 0.0;     // last pitch followed (semitones, without transpose)
    double offset = 0.0;    // pitch - (note - transpose): rides on the bend
    // the tracker's recent pitches (semitones; time s), for the steadiness check
    static constexpr int kHistory = 16;
    double lastP[kHistory] = {}, lastT[kHistory] = {};
    int lastPos = 0, lastCount = 0;
    void remember (double p, double t);
    // this note's level, hop by hop since its NoteOn (time s, peak |x|), for the damping check
    struct Hop { double t = 0.0; float peak = 0.0f; double pitch = 0.0; };   // pitch: the SID's, before the hop
    std::array<Hop, 128> hops {};
    int hopPos = 0, hopCount = 0;
    bool damped (double now, double& backTo);   // backTo: set when the damping starts
    float dampRef = 0.0f;   // damped: the level it fell from, fading at kDampFade
    double dampT = 0.0;
    bool waiting = false;   // a pick, pitch not settled yet
    float pickPeak = 0.0f;
    // fade with the string
    bool followLevel = false;
    float pickLevel = 0.0f;   // the string's loudest (RMS envelope) from the pick to kLevelRefS after its NoteOn
    double noteOnT = 0.0;
    int levelStep = 15;       // the last level sent, in sustain steps
};

} // namespace sstr
