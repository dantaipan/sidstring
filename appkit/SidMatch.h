// Match the SIDs: two 6581s seldom sound alike. Their filters differ most (one of the user's
// chips was 3-5 dB quieter through the same filter settings), and their volume steps differ a
// little, so with notes going to alternate SIDs, repeated notes went loud, quiet, loud. SIDstring
// plays each sound on both of the C64U's sockets, measures them from the C64U's audio stream and
// sets each socket's volume for that sound so that they match (NOTES.md "Matching the two SIDs").
//
//   - SID 2 is moved to match SID 1, so the sound stays as loud as in Mono (which plays on SID 1
//     only): turned down, or up as far as 15. Only when SID 2 at 15 is still quieter does SID 1
//     come down. The volume register isn't linear on these chips (15 -> 10 gave about -2 dB, not
//     -3.5), so each step is measured, not worked out.
//   - Kept per C64U in SIDstring's folder, with the chips the C64U reported and each sound's
//     settings: a match made for other chips, or a sound that has changed since, isn't used.
//     A swap to another chip of the same type can't be seen: Match the SIDs again.
//   - Not in Mono, and only for the chips in the C64U's two sockets (UltiSIDs are all alike).
#pragma once

#include "AudioStreamReceiver.h"

#include "msid/Engine.h"
#include "msid/SidDetect.h"

#include <juce_core/juce_core.h>

#include <functional>
#include <optional>
#include <vector>

namespace sidmatch {

/// Closer than this, two levels count as the same (the volume steps are 0.6-2.5 dB apart).
constexpr double kEvenDb = 0.5;

struct Sound
{
    juce::String name, settings;   // settings: what the match depends on (settingsOf)
    int volume[2] { 15, 15 };      // socket 1, socket 2
    double before = 0, after = 0;  // socket 1 minus socket 2 (dB) at the sound's own volume, matched
};

struct Result
{
    juce::String chips;            // the C64U's sockets when matched (chipsOf)
    juce::Time when;
    std::vector<Sound> sounds;
    bool empty() const noexcept { return sounds.empty(); }
};

/// A preset's waveform, pulse width, filter and volume as text.
juce::String settingsOf (const msid::Preset&);
/// The C64U's sockets as SidDetect describes them, e.g. "socket 1 (6581), socket 2 (6581)".
juce::String chipsOf (const std::vector<msid::FoundSid>&);

/// The two sockets' volumes for one sound. measure (socket, volume) plays the sound on that
/// socket at that volume and returns its level in dB, or NaN to stop (nothing is returned then).
std::optional<Sound> matchSound (const msid::Preset&, const std::function<double (int socket, int volume)>& measure);

/// The SID volume to run presets[sound] at on socket (1 or 2; 0 = another SID) in voiceMode
/// (sounds::voiceModes() index): the match when it is for these chips and this sound as it is now,
/// otherwise the sound's own volume. Mono plays on SID 1 alone: its own volume.
int volumeFor (const Result&, const juce::String& chips, const std::vector<msid::Preset>& presets, int sound, int socket, int voiceMode);

/// For the Setup page: what the match changed, in one or two lines; tip: every sound.
juce::String summary (const Result&, const juce::String& chips, const std::vector<msid::Preset>& presets);
juce::String details (const Result&);

/// The level between two energy() readings: the mean power of both channels, without their DC
/// (the 6581's output moves with its volume register). -200 when nothing came in between.
double levelDb (const AudioStreamReceiver::Energy& from, const AudioStreamReceiver::Energy& to);

/// For tests: the file to use instead of the one in SIDstring's folder.
juce::File& fileOverride();
juce::File file();
Result load (const juce::String& host);
void save (const juce::String& host, const Result&);

} // namespace sidmatch
