// Where on the neck a note is probably played. SIDstring hears the pitch, not the string, and most
// notes can be played in 2-5 places (E4: the open high E, 5th fret B, 9th fret G, 14th fret D).
// NeckGuess lists them all and picks the likely one: near where the hand has been playing, with a
// small pull toward the lower frets; after a pause the hand goes back to open position.
//
// Standard tuning, frets 0-15. Plain C++, no allocation.
#pragma once

#include <array>

namespace sstr {

struct NeckPlace
{
    int string = -1;   // 0 = low E ... 5 = high E
    int fret = -1;
    bool valid() const { return string >= 0; }
    bool operator== (const NeckPlace&) const = default;
};

class NeckGuess
{
public:
    static constexpr int kStrings = 6, kFrets = 15;
    static constexpr std::array<int, kStrings> kOpen { 40, 45, 50, 55, 59, 64 };   // E2 A2 D3 G3 B3 E4
    static constexpr double kRestHand = 2.0;   // open position
    static constexpr double kPauseS = 2.0;     // this long without a note: the hand goes back there

    /// Every place a MIDI note can be played, low string first; returns how many.
    static int places (int note, std::array<NeckPlace, kStrings>& out);

    /// A new note at time t (seconds): its likely place (invalid if off the neck). Moves the hand.
    NeckPlace play (int note, double t);
    /// A note is still sounding at time t (a long note isn't a pause).
    void holding (double t) { last = t; }
    double hand() const { return handFret; }
    void reset() { handFret = kRestHand; last = -1e9; }

    /// How far a bend takes the pitch (Hz) from the note, in semitones (= frets along the string).
    static double bend (double hz, int note);

private:
    double handFret = kRestHand, last = -1e9;
};

} // namespace sstr
