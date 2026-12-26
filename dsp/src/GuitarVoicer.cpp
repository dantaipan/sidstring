#include "sstr/GuitarVoicer.h"

#include <algorithm>
#include <cmath>

namespace sstr {

namespace {
constexpr double kBendStep = 0.02;   // semitones: smaller pitch moves send no bend (2 cents)
constexpr double kMaxRate = 40.0;    // semitones a second: faster isn't a finger bending (a live session: bends
                                     // and vibrato 90% under 19; a pick's touch 75 and up)
constexpr double kRateS = 0.008;     // seconds the rate is measured over
constexpr double kSteadyS = 0.0026;  // seconds a pitch must agree with the ones before it (2 hops) ...
constexpr double kJump = 1.0;        // ... or, more than this many semitones from the SID's pitch,
constexpr double kJumpSteadyS = 0.0053;   // this long (4 hops)
constexpr double kJitter = 0.08;     // semitones: the tracker's hop-to-hop wobble on a held note
constexpr double kDampDb = 12.0;     // the level this far below the note's recent loudest: damped
constexpr double kDampMaxS = 0.080;
constexpr double kLevelRefS = 0.030;   // seconds after a NoteOn the string's loudest still counts
constexpr double kOnsetBackS = 0.060;  // seconds back a pick looks for the old note's pitch before its touch  // seconds a damping holds at most
constexpr double kDampFade = 30.0;   // dB a second: the level a damped string must come back to
constexpr double kShortS = 0.004, kShortPeriods = 1.5;   // "now": at least this long
constexpr double kLongS = 0.040, kLongPeriods = 4.0;     // "recently": at least this long
constexpr double kHarmonicTol = 0.4; // semitones: a pitch this close to 2-8 times the SID's is a harmonic

// Whether `p` sits on a harmonic (2x to 8x) of `pitch` (MIDI). A fading or lightly picked string
// lets an overtone outweigh its fundamental (a live session: A2 read as A3 for most of a second, a
// note's tail as its 3rd harmonic, +19), and the tracker reports that steady overtone as the pitch.
// A finger can't move a sounding string up an octave or more without a new pick.
bool onHarmonic (double p, double pitch)
{
    const double up = p - pitch;
    if (up < 12.0 - kHarmonicTol)
        return false;
    const double n = std::round (std::pow (2.0, up / 12.0));
    return n >= 2.0 && n <= 8.0 && std::abs (up - 12.0 * std::log2 (n)) < kHarmonicTol;
}
} // namespace

GuitarVoicer::GuitarVoicer (double bendRangeSemitones) : range (bendRangeSemitones) {}

int GuitarVoicer::velocityFor (float peak)
{
    // -40 dBFS (a soft pick) -> 20, -6 dBFS (hard) -> 127
    const double db = 20.0 * std::log10 (std::max (peak, 1e-6f));
    return std::clamp ((int) std::lround (20.0 + (db + 40.0) / 34.0 * 107.0), 1, 127);
}

int GuitarVoicer::bendFor (double semitones) const
{
    const double s = std::clamp (semitones, -range, range);
    return std::clamp ((int) std::lround (s / range * (s < 0 ? 8192.0 : 8191.0)), -8192, 8191);
}

int GuitarVoicer::release (NoteEvent* out)
{
    waiting = false;
    if (note < 0)
        return 0;
    out[0] = { NoteEvent::Type::NoteOff, note, 0, channel };
    note = -1;
    return 1;
}

bool GuitarVoicer::damped (double now, double& backTo)
{
    const double period = 1.0 / (440.0 * std::pow (2.0, (pitch - 69.0) / 12.0));
    const double shortS = std::max (kShortS, kShortPeriods * period);
    const double longS = std::max (kLongS, kLongPeriods * period);
    float recent = 0.0f, loudest = 0.0f;
    double oldest = now, loudestPitch = pitch;
    for (int i = 0; i < hopCount; ++i)
    {
        const Hop& h = hops[(size_t) ((hopPos - 1 - i + (int) hops.size()) % (int) hops.size())];
        const double age = now - h.t;
        if (age > longS)
            break;
        oldest = h.t;
        if (h.peak > loudest)
        {
            loudest = h.peak;
            loudestPitch = h.pitch;
        }
        if (age <= shortS)
            recent = std::max (recent, h.peak);
    }
    const float down = std::pow (10.0f, (float) (-kDampDb / 20.0));
    if (dampRef > 0.0f)
    {
        const float ref = dampRef * (float) std::pow (10.0, -kDampFade * (now - dampT) / 20.0);
        if (recent >= ref * down || now - dampT > kDampMaxS)
            dampRef = 0.0f;   // back up, or held long enough: follow again
        return dampRef > 0.0f;
    }
    if (now - oldest < 2.0 * shortS)   // too little of this note yet to tell
        return false;
    if (recent < loudest * down)
    {
        dampRef = loudest;
        dampT = now;
        backTo = loudestPitch;
        return true;
    }
    return false;
}

void GuitarVoicer::remember (double p, double t)
{
    lastP[lastPos] = p;
    lastT[lastPos] = t;
    lastPos = (lastPos + 1) % kHistory;
    lastCount = std::min (lastCount + 1, kHistory);
}

int GuitarVoicer::process (const TrackFrame& f, NoteEvent* out)
{
    int k = 0;
    if (f.onset && note >= 0 && ! waiting && ! f.first)
    {
        // a pick: the old note goes back to its pitch before the pick touched the string (its
        // loudest hop in the last kOnsetBackS) and holds there until the new note starts
        float loudest = 0.0f;
        double back = pitch;
        for (int i = 0; i < hopCount; ++i)
        {
            const Hop& h = hops[(size_t) ((hopPos - 1 - i + (int) hops.size()) % (int) hops.size())];
            if (f.time - h.t > kOnsetBackS)
                break;
            if (h.peak > loudest)
            {
                loudest = h.peak;
                back = h.pitch;
            }
        }
        const double base = pitch - offset;
        pitch = back;
        offset = back - base;
        const int b = bendFor (offset);
        if (std::abs (b - sentBend) >= (int) (kBendStep / range * 8192.0))
        {
            sentBend = b;
            out[k++] = { NoteEvent::Type::Bend, note, b, channel };
        }
    }
    if (f.onset)
    {
        waiting = true;
        pickPeak = 0.0f;
        pickLevel = 0.0f;
    }
    if (waiting)
    {
        pickPeak = std::max (pickPeak, f.peak);
        pickLevel = std::max (pickLevel, f.level);
    }

    if (f.first && waiting && f.hz > 0.0f && ! f.ended)
    {
        // a new note: the nearest semitone, the rest on the bend; the old note re-gates
        waiting = false;
        pitch = midiOf (f.hz);
        lastCount = 0;
        remember (pitch, f.time);
        hops[0] = { f.time, f.peak, pitch };
        dampRef = 0.0f;
        hopPos = hopCount = 1;
        noteOnT = f.time;
        levelStep = 15;
        const int base = (int) std::lround (pitch);
        offset = pitch - base;
        if (note >= 0)
            out[k++] = { NoteEvent::Type::NoteOff, note, 0, channel };
        channel = (channel + 1) % channels;   // a resting SID (see the header)
        note = std::clamp (base + transpose, 0, 127);
        sentBend = bendFor (offset);
        out[k++] = { NoteEvent::Type::Bend, note, sentBend, channel };
        out[k++] = { NoteEvent::Type::NoteOn, note, velocityFor (pickPeak), channel };
        return k;
    }

    if (note >= 0 && ! waiting)
    {
        hops[(size_t) hopPos] = { f.time, f.peak, pitch };
        hopPos = (hopPos + 1) % (int) hops.size();
        hopCount = std::min (hopCount + 1, (int) hops.size());
    }

    if (note >= 0 && ! waiting)
    {
        // the string's pitch, on the bend, when it is steady and the string isn't being damped
        double backTo = NAN;
        const bool damp = damped (f.time, backTo);   // every hop, pitch or not: it sees the fall as it happens
        double target = backTo;
        if (f.hz <= 0.0f)
            lastCount = 0;   // no pitch this hop: steadiness starts over
        else
        {
            const double p = midiOf (f.hz);
            // steady: how far back the recent pitches agree with this one (each within kMaxRate of
            // it, up to kRateS back). A bend or vibrato agrees all the way; a fast slide never more
            // than a hop or so; a hammer-on's new note from the hop it landed on.
            double agreeS = 0.0;
            for (int i = 0; i < lastCount; ++i)
            {
                const int j = (lastPos - 1 - i + kHistory) % kHistory;
                const double dt = f.time - lastT[j];
                if (dt > kRateS || std::abs (p - lastP[j]) > kJitter + kMaxRate * dt)
                    break;
                agreeS = dt;
            }
            remember (p, f.time);
            // a move of more than kJump (a hammer-on, a slide's landing, a touched string's pitch)
            // must agree for longer: a fretted note stays put, a touched string keeps moving
            const double need = std::abs (p - pitch) > kJump ? kJumpSteadyS : kSteadyS;
            // and an overtone taking over isn't the string's pitch: hold it until the next pick
            bool take = agreeS >= need - 1e-6 && ! damp && ! onHarmonic (p, pitch);
            if (take && std::isnan (target))
                target = p;
        }
        if (! std::isnan (target))
        {
            const double base = pitch - offset;
            pitch = target;
            offset = target - base;
            const int b = bendFor (offset);
            if (std::abs (b - sentBend) >= (int) (kBendStep / range * 8192.0))
            {
                sentBend = b;
                out[k++] = { NoteEvent::Type::Bend, note, b, channel };
            }
        }
    }

    if (followLevel && note >= 0 && ! waiting)
    {
        // fade with the string: its level against its loudest around the pick, in sustain steps
        if (f.time - noteOnT <= kLevelRefS)
            pickLevel = std::max (pickLevel, f.level);
        else if (pickLevel > 0.0f)
        {
            const double ratio = std::clamp ((double) f.level / pickLevel, 0.0, 1.0);
            const int step = (int) std::lround (15.0 * ratio);
            if (step < levelStep)
            {
                levelStep = step;
                out[k++] = { NoteEvent::Type::Level, note, (int) std::lround (127.0 * ratio), channel };
            }
        }
    }

    if (f.ended)
    {
        waiting = false;
        if (note >= 0)
        {
            out[k++] = { NoteEvent::Type::NoteOff, note, 0, channel };
            note = -1;
        }
    }
    return k;
}

} // namespace sstr
