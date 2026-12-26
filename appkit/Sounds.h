// SIDstring's sounds for the guitar synth (SIDwire engine presets), and the voice modes it offers.
#pragma once

#include "msid/Engine.h"
#include "SoftDecay.h"

#include <string>
#include <vector>

namespace sounds {

/// The guitar synth's sounds, in the order of the "sound" parameter, as the chip runs them:
/// attack = decay = release and sustain 15 (the 6581's ADSR delay, see Sounds.cpp).
const std::vector<msid::Preset>& presets();
/// A sound's own decay and sustain, which SoftDecay plays on top of presets()[sound].
SoftDecay::Envelope envelope (int sound);
std::vector<std::string> names();
/// Whether the sound plays through the SID's filter (which differs from one 6581 to the next).
bool usesFilter (int sound);
/// Mono ("voices" 0) plays every note on the first SID (its three voices in turn), so the notes
/// don't alternate between two chips that sound different (their filters, and a little their
/// waveforms: NOTES.md "Alternating loud/quiet notes in Mono").
bool monoOnOneSid (int voiceMode);

/// The engine's voice modes the guitar uses ("voices" parameter order), and their labels.
const std::vector<std::string>& voiceModes();
const std::vector<std::string>& voiceModeLabels();

} // namespace sounds
