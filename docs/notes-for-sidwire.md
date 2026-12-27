# Notes for SIDwire: what SIDstring learned

SIDstring (a guitar driving the C64 Ultimate's SIDs) is built on SIDwire's core, which it uses
read-only as a submodule (SIDwire 0.3.3). Its live sessions turned up things about the C64U and
the 6581 that apply to SIDwire as well. This file lists them, with the evidence and a suggestion
for each. Nothing here has been changed in SIDwire. Each item would be its own SIDwire task.

- Measurements are from one C64 Ultimate with two 6581s (socket 1 and socket 2), December 2026.
- SIDstring paths are in `~/Documents/dev/SIDstring`. SIDstring's `NOTES.md` has the full
  measurements, under the section names quoted below.
- SIDwire was checked at 0.3.4 (`226c673`). Item 10 (Windows) was added after SIDstring 0.2.0.

## 1. Two real SIDs sound different, and SIDwire alternates notes between them

**What we found.** Two 6581s in the same C64U are not alike, and the filter differs most.

| Measured | SID 1 | SID 2 |
|---|---|---|
| Same filtered sound, level at volume 15 | reference | 4–6 dB quieter |
| Synth Bass (saw, low-pass at 650), energy above 3 kHz | −44 dB | −24 dB (much brighter) |
| Square wave, no filter | reference | within 0.2–2 dB |

When consecutive notes go to different chips, repeated notes go loud, quiet, loud. The user
heard it on every filtered sound, and in Fifths heard every other note as "distorted".

**Where SIDwire does this.** `Engine::alloc` (`cpp/core/src/Engine.cpp`) takes the free slot
released longest ago across all of a part's slots. In the layer layout those span both SIDs, so
consecutive notes alternate between the chips.

**What SIDstring did.** A **Play on: SID 1 / SID 2 / Both** setting (default SID 1).
- With one chip, every note sounds the same. All voice modes fit one chip: Fifths and Octaves use
  2 of its 3 voices, Unison all 3.
- The control is dimmed when the C64U plays UltiSIDs. Emulated SIDs all sound alike
  (`LinkStatus::realChips`).
- NOTES.md: "Play on", "Alternating loud/quiet notes in Mono".

**Suggestion for SIDwire.** SIDwire is polyphonic, so one chip (3 voices) is too few to be the
only mode. Options, smallest first:
- **Fill one chip first:** prefer a free voice on the chip the last note used, before moving to
  the other one. A phrase within three notes of polyphony then stays on one chip.
- **Choose chips per part:** let a part use only SID 1 or only SID 2. A split layout could then
  put the bass on one chip and the lead on the other.
- **Match the chips** (item 2), so alternating notes at least sound equally loud.

## 2. "Match the SIDs": measure each chip from the stream and set its volume per preset

**What it does.** SIDstring plays every sound on each socket and measures it from the C64U's UDP
audio stream, then sets each socket's volume register for that sound:
- the two chips sound alike (within 0.9 dB on the user's C64U), and
- the sounds match each other in loudness (within 1.7 dB in Fifths; 11 dB apart before).

The run takes about 50 seconds. SIDwire could do the same per preset.

**How SIDstring measures and decides:**
- **Energy count:** the stream receiver keeps running sums per channel
  (`AudioStreamReceiver::Energy`). Two readings give the level in between: no recording, no
  buffering.
- **Loudness:** K-weighted (the LUFS weighting, `appkit/KWeight.h`). Plain RMS ranks a dark bass
  far below a bright lead that sounds about as loud.
- **Notes held at full level,** less what the preset's envelope takes off a pick
  (`sounds::pickDb`).
- **Volume can only go down,** so every preset meets the level of the quietest preset that holds a
  note, on its quieter chip at volume 15. A preset that dies away (a pluck) doesn't drag the
  others down; it gets as close as it can.
- **Measure every volume step; don't compute it.** The 6581's volume register isn't linear for
  filtered sounds: 15 → 8 gave −4 dB, against −5.5 dB if linear. Unfiltered sounds are close to
  linear. At volumes 2–4 a step is up to 3.5 dB. When each chip's best step rounds the opposite
  way, SIDstring tries one step on either side, and the two chips sounding alike wins over hitting
  the exact level.
- **Stored per C64U,** with the chips the C64U reports and each preset's settings. A match made
  for other chips, or for a preset changed since, isn't used.

**Code:**
- `appkit/SidMatch.*` (`levelSounds`, `volumeFor`)
- `C64Link::runMatch`
- `probes/loudness.py`: an offline check that plays every sound and records the stream and the
  analog out.
- NOTES.md: "Matching the two SIDs", "Match the SIDs", "Evening out the sounds".

**Costs:**
- The output gets quieter: the loudest sounds dropped 5–7 dB.
- Only for the chips in the real sockets. UltiSIDs are all alike.

## 3. Presets with a fully open filter should skip the filter

**What we found.**
- **Lost level:** routing a voice through the 6581's filter at cutoff 2047 (fully open, no
  resonance) shapes nothing, but loses 7.5–11 dB on these chips.
- **Chip-dependent:** that loss differs between chips. Square Lead through the open filter was
  5.8 dB quieter on one chip than the other; with the filter off, they were 2.2 dB apart.

**In SIDwire:** `presets.toml` has three presets with `filter_mode = "lp"` and `cutoff = 2047`
(around lines 17, 40 and 51).

**Suggestion:** turn the filter off for those presets, and lower their volume about 8 dB to keep
the balance. Easy and low risk. NOTES.md: "Alternating loud/quiet notes in Mono".

## 4. Low-pass plus band-pass can overdrive a chip's filter

On the user's brighter chip, low-pass plus band-pass made Synth Bass 1.9 dB louder. It also added
7 dB more energy above 3 kHz, which the user heard as distortion on every other note. SIDstring
went back to plain low-pass. If a SIDwire preset uses `lp+bp`, or high resonance, try it on both
chips.

## 5. The stream receiver's rate control detunes the monitor by up to 9 cents

**In SIDwire:** `cpp/plugin/Source/AudioStreamReceiver.cpp:233` clamps the resampling adjustment
to ±0.5%. That moves the pitch of everything heard through the stream by up to 9 cents, which is
audible against a guitar or any other live instrument.

**What SIDstring does** (`appkit/AudioStreamReceiver.*`):
- `kMaxAdjust` = ±0.05%, under 1 cent.
- In exchange, the buffer target adapts: it grows after underruns, up to `kMaxTargetMs` = 48 ms,
  and falls back by 1 ms after a quiet stretch (`kTargetDecayS`).
- The tests "the C64U stream stays in tune through a network hole" and "buffer grows to ride over
  repeated late packets" check worst-case detuning under 1.5 cents.
- NOTES.md: "stream detune".

**Suggestion:** port both changes. They go together: a tighter clamp without the adaptive
buffer underruns more often.

## 6. Stereo: the C64U pans its sockets left and right

The C64U's Audio Mixer pans Socket 1 Left 3 and Socket 2 Right 3. Together with item 1, single
notes bounce from side to side, both in the stream and on the analog out.

**What SIDstring does:** a "C64 audio: Mono / Stereo" setting, default Mono.
- It averages the stream to the middle.
- While connected, it sets the mixer's socket and UltiSID pans to Center, through the REST API,
  not saved to flash.
- It puts the old values back on Stereo, on disconnect, and on the next connect after a crash.
  The replaced values are kept in a restore file (`appkit/SidRestore.*`).

SIDwire could offer the same. The user asked for this change and confirmed it sounded much
better.

## 7. A repeated note can make no sound of its own

**What we found.** With attack 0, sustain 15 and no decay (an organ), a repeated note on a fresh
voice at the same level is inaudible: nothing at the output marks the new attack. The user heard
this as dropped notes. Two separate causes:
- **No envelope movement:** the preset has nothing for a new attack to rise from.
- **Re-gating a releasing voice:** `Engine::alloc` reuses the slot that already has the same note.
  That voice is still releasing, so the new attack starts from its current level, not from
  silence: a weak attack.

**What SIDstring does:**
- **An accent:** Organ decays 15 → 11 (−2.7 dB) in 104 ms (decay rate 10). Decay rate 9
  (52 ms) sounded like a click, and 11 (165 ms) was still falling when a fast repeat came.
- **Retiring the old voice:** before a NoteOn, `C64Link` clears the note from released slots, so
  `alloc` takes a rested voice instead.

**Suggestion for SIDwire:**
- Check its sustain-15 presets for repeated keys.
- Consider whether `alloc`'s "same note → reuse" should skip a slot that is releasing.

## 8. The ADSR delay: a different fix that also allows one chip

SIDwire 0.3.4 fixed the 6581's ADSR delay with release parking. SIDstring uses a different fix
(NOTES.md: "Analog out measured", appkit/SoftDecay.*):
- The chip runs attack = decay = release, with sustain 15. Measured on the C64U, that never
  delays a gate-on.
- Software steps the sustain register down to play each sound's decay.
- Measured: 0 late notes in 84, pick to analog out about 16 ms.
- Because nothing waits on a rate change, a voice can be re-gated right after it was released.
  That is what lets every voice mode run on one chip (item 1).

**For SIDwire:** probably nothing to change, since release parking works. But if SIDwire ever
wants fewer chips per phrase (item 1), the A = D = R approach removes the need to rest a voice.

## 9. Smaller things

- **Thumps:** changing a 6581's volume register thumps (DC), and so does connecting. A level
  check that counts from the first rise will mistake the connect thump for the first note.
- **Test isolation:** SIDstring's test program points every user file at a temporary copy, so
  tests never change real settings. A hardware test can be given a real file through an
  environment variable (`SIDSTRING_HW_MATCH`). Worth copying if SIDwire adds per-C64U files.

## 10. Windows: what SIDstring's port turned up

SIDstring 0.2.0 runs on Windows, ported the way SIDwire was (presets, Inno Setup, the same
workflow). Measured on the Windows 11 test PC with a Scarlett 2i2. In `NOTES.md` this is
"Windows port".

**JUCE's default audio on Windows is slow.** With no saved setup, JUCE starts on Windows Audio in
shared mode. In SIDstring, pick to C64 was 138 ms (median, very steady). On the Scarlett's ASIO
driver at 128 samples it was 29 ms, the same as the Mac.
- SIDwire's notes don't wait on the audio device: device MIDI goes through `directNoteEvents` to
  `drainEvents()`, not `processBlock`. So this doesn't slow SIDwire's notes.
- It does slow **Stream C64U audio** in SIDwire's standalone app on Windows, which plays through
  that default device. It also slows host MIDI in a DAW whose buffer is large, but that is the
  host's setting.

**ASIO is now possible for an AGPL app.**
- Steinberg added a GPLv3 option to the ASIO SDK in October 2025. The licence files in the SDK
  zip say so, and GPLv3 code may be combined with AGPLv3 code.
- SIDstring downloads ASIO SDK 2.3.5 at configure time, from
  `https://download.steinberg.net/sdk_downloads/ASIO-SDK_2.3.5_2026-12-10.zip`, and checks its
  SHA-256 (`ef5c3d2d…8da6`), with FetchContent and `SOURCE_SUBDIR no-cmake` so the SDK's own
  CMake project isn't built. It then sets `JUCE_ASIO=1` and adds the SDK's `common/` to the
  include path. The SDK is never kept in the repo. See SIDstring's top-level `CMakeLists.txt`.
- Using the name "ASIO" requires the line "ASIO is a registered trademark of Steinberg Media
  Technologies GmbH" (in the README and the Windows read-me).

**SIDstring's first run picks the ASIO driver** (`pickAsioOnFirstRun` in
`plugin/Source/StandaloneApp.cpp`):
- It tries the driver whose name shares a word with a Windows Audio input first ("Focusrite USB
  ASIO" for "Analogue 1 + 2 (Focusrite USB Audio)").
- A driver whose hardware isn't there fails to open, and the next is tried. Realtek and ASIO4ALL
  are skipped.
- It asks for 128 samples, saves the choice at once, and only runs with no saved setup.
- **For SIDwire:** if Stream C64U audio's lag matters on Windows, the same build switch and a
  first-run choice would cut it. For an output-only app, the low-latency WASAPI mode may be
  enough without ASIO; that hasn't been measured.

**MSVC and Windows headers:**
- `near` (and `far`) are macros in Windows' headers: a variable named `near` doesn't compile.
- `M_PI` needs `_USE_MATH_DEFINES`.
- `clock_gettime` doesn't exist. SIDwire already builds on Windows, so this only matters for new
  code.

**Testing on Windows:**
- **JUCE ignores the `APPDATA` environment variable.** `userApplicationDataDirectory` comes from
  the shell folder API, so a test can't point the app's settings at a temporary folder that way.
  SIDstring added a diagnostics switch instead (`SIDSTRING_FIRST_RUN_TEST`).
- **UDP on localhost drops packets on GitHub's Windows runner.** A SIDstring test that waited for
  every packet of a fake audio stream failed in CI but passed on the PC. It now waits briefly per
  packet and requires 90% of them. SIDwire's stream tests don't count packets strictly, but
  avoid that pattern in new tests.
- **Over ssh, Windows `timeout` fails** ("Input redirection is not supported"), and a GUI app
  started from ssh runs without a window. A small PowerShell script with `Start-Process`,
  `Start-Sleep` and `Stop-Process` works for headless checks.
- **Python probes:** `fcntl` and `time.CLOCK_MONOTONIC_RAW` don't exist on Windows. SIDwire's
  `bridge.py` imports `fcntl`, which is fine since it is macOS only. Any probe meant for Windows
  needs a fallback, as SIDstring's `probes/c64u.py` and `monitor_probe.py` now have.
- **Recording while the app holds ASIO:** the Focusrite driver let SIDstring use ASIO while a
  recorder read the same interface through WASAPI, at 48 kHz on both.

**Release:** SIDstring's first tag push did start the Windows workflow; SIDwire's first one
didn't. Pushing the tag before creating the release, then `gh release create --verify-tag`, gave
CI's release job a release to attach to within its 30-minute wait.
