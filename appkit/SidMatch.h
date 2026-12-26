// Match the SIDs: two 6581s seldom sound alike, and SIDstring's sounds weren't equally loud
// either. Their filters differ most (one of the user's chips was 3-5 dB quieter through the same
// filter settings), so with notes going to alternate SIDs, repeated notes went loud, quiet, loud;
// and a filtered sound such as Synth Bass came out 5-10 dB under Organ. SIDstring plays each
// sound on both of the C64U's sockets, measures them from the C64U's audio stream and sets each
// socket's volume for each sound, so that every sound is as loud as the others on either SID
// (NOTES.md "Matching the two SIDs", "Evening out the sounds").
//
//   - Loudness: the stream through the K-weighting (KWeight.h), with a note held at full level,
//     less what the sound's envelope takes off a pick (sounds::pickDb).
//   - The volume register only turns a sound down, so the sounds meet at the level of the one with
//     the least to give: the quietest sound that holds a level, on its quieter SID at 15. A sound
//     that dies away (Pluck) doesn't hold the others down; it comes as close as it can.
//   - The volume register isn't linear on these chips (15 -> 10 gave about -2 dB, not -3.5), so
//     each step is measured, not worked out.
//   - Kept per C64U in SIDstring's folder, with the chips the C64U reported and each sound's
//     settings: a match made for other chips, or a sound that has changed since, isn't used.
//     A swap to another chip of the same type can't be seen: Match the SIDs again.
//   - Only for the chips in the C64U's two sockets (UltiSIDs are all alike).
#pragma once

#include "AudioStreamReceiver.h"

#include "msid/Engine.h"
#include "msid/SidDetect.h"

#include <juce_core/juce_core.h>

#include <functional>
#include <optional>
#include <vector>

namespace sidmatch {

/// Closer than this, two levels count as the same (the volume steps are 0.6-3.5 dB apart).
constexpr double kEvenDb = 0.5;

struct Sound
{
    juce::String name, settings;   // settings: what the match depends on (settingsOf)
    int volume[2] { 15, 15 };      // socket 1, socket 2
    double before = 0, after = 0;  // socket 1 minus socket 2 (dB): both at 15, then as matched
    double level = 0;              // its loudness minus the others' (dB): below 0 when it couldn't
                                   // reach them (its quieter SID at 15)
};

struct Result
{
    juce::String chips;            // the C64U's sockets when matched (chipsOf)
    juce::Time when;
    std::vector<Sound> sounds;
    bool levelled = false;         // the sounds evened out too (a match from before: the SIDs only)
    bool empty() const noexcept { return sounds.empty(); }
};

/// A preset's waveform, pulse width, filter and volume as text.
juce::String settingsOf (const msid::Preset&);
/// The C64U's sockets as SidDetect describes them, e.g. "socket 1 (6581), socket 2 (6581)".
juce::String chipsOf (const std::vector<msid::FoundSid>&);

/// What levelling needs to know of a sound: sounds::pickDb and sounds::holds.
struct SoundInfo
{
    double pickDb = 0.0;
    bool holds = true;
};

/// Matches every sound. measure (sound, socket, volume) plays presets[sound] on that socket at
/// that volume, held at full level, and returns its loudness in dB, or NaN to stop (nothing is
/// returned then). progress (sound, levelling) says what it is on: each sound at 15 first, then
/// each one's volumes.
std::optional<std::vector<Sound>> levelSounds (const std::vector<msid::Preset>&, const std::vector<SoundInfo>&,
                                               const std::function<double (int sound, int socket, int volume)>& measure,
                                               const std::function<void (int sound, bool levelling)>& progress = {});

/// The SID volume to run presets[sound] at on socket (1 or 2; 0 = another SID) in voiceMode
/// (sounds::voiceModes() index): the match when it is for these chips and this sound as it is now,
/// otherwise the sound's own volume. Mono plays on SID 1 alone: socket 1's volume (a match from
/// before the sounds were evened out: the sound's own volume).
int volumeFor (const Result&, const juce::String& chips, const std::vector<msid::Preset>& presets, int sound, int socket, int voiceMode);

/// For the Setup page: what the match changed, in one or two lines; tip: every sound.
juce::String summary (const Result&, const juce::String& chips, const std::vector<msid::Preset>& presets);
juce::String details (const Result&);

/// The level between two energy() readings: the mean power of both channels, without their DC
/// (the 6581's output moves with its volume register). -200 when nothing came in between.
double levelDb (const AudioStreamReceiver::Energy& from, const AudioStreamReceiver::Energy& to);
/// The same through the K-weighting: how loud it was (the weighting's high-pass leaves out the DC).
double loudnessDb (const AudioStreamReceiver::Energy& from, const AudioStreamReceiver::Energy& to);

/// For tests: the file to use instead of the one in SIDstring's folder.
juce::File& fileOverride();
juce::File file();
Result load (const juce::String& host);
void save (const juce::String& host, const Result&);

} // namespace sidmatch
