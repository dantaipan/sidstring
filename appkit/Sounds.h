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
/// How much quieter a pick on this sound is than the same note held at full level (the chip's
/// sustain 15, as Match the SIDs plays it): its envelope's mean power over the first 0.3 s (the
/// attack, then SoftDecay's decay to the sustain), in dB, 0 or less.
double pickDb (int sound);
/// Whether the sound holds a level (sustain above 0) rather than dying away after the pick.
bool holds (int sound);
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
