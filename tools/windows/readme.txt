SIDstring for Windows
=====================

Play the real SID chips in a C64 Ultimate from an electric guitar.

This is an early release. It has the guitar synth only, and was tested on one C64 Ultimate
with two 6581 SIDs (8580s should work, but haven't been tried).

What was installed
------------------
- The app: Start menu > SIDstring.
- The VST3 plug-in (if you ticked it): C:\Program Files\Common Files\VST3\SIDstring.vst3.
  Rescan plug-ins in your DAW. SIDstring is an effect: put it on the track the guitar is
  recorded on, with input monitoring on.
- A Windows Firewall rule that lets the SIDstring app receive the C64U's audio (used by
  Match the SIDs and "Stream C64U audio"). Uninstalling SIDstring removes it again.

Before you start
----------------
- The C64 Ultimate must be on the same network as this PC, with
  C64U menu > Network Settings > Web Remote Control switched on, and preferably
  Ultimate DMA Service too (faster; without it SIDstring uses the REST API).
- Plug the guitar into your audio interface's instrument (Hi-Z) input, and install the
  interface's ASIO driver if it has one. The first time, SIDstring picks that driver by
  itself, with a buffer of 128 samples: the lowest latency. Check it in the app's Setup tab.
  SIDstring finds which input the guitar is on by itself.
- With "Windows Audio" instead of ASIO, Windows must let desktop apps use the microphone
  (Settings > Privacy & security > Microphone), because it treats the interface's input
  as a microphone.
- Listen to the C64U's own audio out for playing. Its network audio stream also works,
  but arrives about 70 ms later.
- Press "Match the SIDs" once (about 50 seconds). It evens out the sounds and your two
  SIDs; press it again after swapping a chip.
- Only one program can drive a C64U at a time: quit SIDwire before connecting SIDstring.
- In a DAW, the plug-in runs inside the DAW: if Windows asks whether your DAW may use
  the network, allow it on private networks.

Windows SmartScreen
-------------------
This version isn't signed yet, so Windows may say it "protected your PC" the first
time. Click "More info", then "Run anyway".

More: https://github.com/dantaipan/sidstring

SIDstring is free software under the GNU AGPL 3.0 or later. It is built with JUCE
(https://juce.com), used under the AGPLv3, and with Steinberg's ASIO SDK, used under
the GPLv3. ASIO is a registered trademark of Steinberg Media Technologies GmbH.
