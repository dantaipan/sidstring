SIDstring @VERSION@
=================

Play the real SID chips in a C64 Ultimate from an electric guitar.

This is an early release. It has the guitar synth only, and was tested on one C64 Ultimate
with two 6581 SIDs (8580s should work, but haven't been tried).

Install
-------
- The app: drag "SIDstring.app" onto "Applications".
- The plug-ins (for a DAW): open "Plug-ins" and drag "SIDstring.component" onto
  "Audio Unit folder" and "SIDstring.vst3" onto "VST3 folder". macOS asks for your
  password because these are the plug-in folders for all users. Then restart your DAW
  (or rescan its plug-ins). SIDstring is an effect: put it on the track the guitar is
  recorded on, with input monitoring on.

Before you start
----------------
- The C64 Ultimate must be on the same network as this Mac, with
  C64U menu > Network Settings > Web Remote Control switched on, and preferably
  Ultimate DMA Service too (faster; without it SIDstring uses the REST API).
- Plug the guitar into your audio interface's instrument (Hi-Z) input and pick the
  interface in the app's Setup tab, with a buffer of 64-128 samples. SIDstring finds
  which input the guitar is on by itself. macOS asks for microphone access the first
  time, because it treats the interface's input as a microphone: allow it, or SIDstring
  hears nothing.
- macOS also asks whether SIDstring (or your DAW) may find devices on your local network:
  allow it, or SIDstring can't reach the C64U.
- Listen to the C64U's own audio out for playing. Its network audio stream also works,
  but arrives about 70 ms later.
- Press "Match the SIDs" once (about 50 seconds). It evens out the sounds and your two
  SIDs; press it again after swapping a chip.
- Only one program can drive a C64U at a time: quit SIDwire before connecting SIDstring.

More: https://github.com/dantaipan/sidstring

SIDstring is free software under the GNU AGPL 3.0 or later. It is built with JUCE
(https://juce.com), used under the AGPLv3.
