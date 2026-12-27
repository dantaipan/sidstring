# SIDstring

<img src="docs/icon.png" alt="SIDstring icon" width="128" align="right">

Play the SIDs in a Commodore 64 Ultimate from an electric guitar: **real SID chips** in its
sockets, **or the Ultimate's own emulated SIDs** (the UltiSIDs), with no chips at all. SIDstring
listens to the guitar through an audio interface and works out each note you pick, plus every
bend, slide and vibrato. It plays them on the C64U's SIDs over the network, through the Ultimate
DMA Service. Nothing runs on the C64, which just sits at the BASIC prompt.

SIDstring is a sibling of [SIDwire](https://github.com/dantaipan/sidwire), which does the same
from a MIDI keyboard. It uses SIDwire's engine unchanged. SIDstring is a JUCE effect plugin
(VST3 and AU) plus a standalone app, for macOS and Windows.

**Status:** work in progress.

- **Built:** the guitar synth, played on real hardware.
- **Planned:** Spectral SID, which spreads the guitar's partials over 24 or 30 SID voices.
- **Planned:** Digi, where a small player on the C64 plays guitar samples.

[PLAN.md](PLAN.md) has the plan, and [NOTES.md](NOTES.md) has every measurement behind it.

## What you need

- **A C64 Ultimate** on your network, with **Web Remote Control** turned on. Turning on the
  **Ultimate DMA Service** (in Network Settings) makes SIDstring faster. Without it, SIDstring
  falls back to HTTP by itself.
- **SIDs: real chips or the UltiSIDs.** SIDstring plays whichever SIDs the C64U has mapped
  (its "SID Addressing" settings), and doesn't mind which kind they are:
  - **Real SID chips** (6581 or 8580) in the C64U's sockets. SIDstring was developed on two
    6581s. One chip is enough to play; Match the SIDs needs a chip in each socket.
  - **The UltiSIDs**, the C64U's built-in SID emulations: no chips needed. An empty socket is
    skipped, so with no chips SIDstring plays the UltiSIDs the C64U has mapped. Setting Voices to
    24 or 30 (Setup, More settings) splits them into 8 SIDs, for the planned Spectral SID.
  - Real chips and UltiSIDs can also be mixed, for example a chip as SID 1 and an UltiSID as
    SID 2.
  - **Only for real chips:** Match the SIDs and Play on. UltiSIDs all sound alike, so there is
    nothing to match or choose between.
- **An electric guitar and an audio interface.** SIDstring was developed on a Focusrite
  Scarlett 2i2 4th Gen, with the guitar in input 1.
- **A way to hear the C64.** Its own audio out is best for playing. You can also play the
  C64U's network audio stream through SIDstring, but it arrives about 70 ms later.

Only one program can drive a C64U at a time. SIDstring and SIDwire share a lock, so quit one
before connecting the other.

## Playing

1. **Setup** page: press **Find**, or type the C64U's address. If there's only one C64U on the
   network, SIDstring connects to it by itself the first time.
2. Press **Match the SIDs** once. It takes about 50 seconds; see below.
3. **Play** page: pick a sound and play. **Test note** checks the connection to the C64U
   without a guitar, and **Silence** stops every voice.

| Setting | What it does |
|---|---|
| Sound | Square Lead, Fuzz Saw, Thin Pulse, Flute, Synth Bass, Pluck or Organ |
| Voices | **Mono**: one voice per note. **Octaves** and **Fifths**: a second voice an octave or a fifth up. **Unison**: all three voices of a SID, slightly detuned |
| Play on | Which SID chip plays: **SID 1** (the default), **SID 2**, or **Both**, each pick on the next. No two 6581s sound alike, so on Both alternate notes can differ in tone. Mono always plays on one chip. Only for real chips: with 24 or 30 voices it's dimmed, since UltiSIDs all sound alike |
| Octave | Moves the C64 up or down, from −2 to +2 octaves |
| Dynamics | How much your picking sets each note's level. At 0, every note plays at the same level |
| Fade | **Sound**: the note fades the way the sound does. **With the string**: it also follows your guitar's level |
| Pick sensitivity | Low, Normal or High. Raise it if soft picks or the neck pickup don't trigger notes |
| Hum filter | Off, 50 Hz or 60 Hz. Use it when monitors or lights put mains buzz into the guitar's pickups (single coils especially) |
| Guitar input | Auto, Input 1 or Input 2 |
| Dry Guitar | How much of the guitar's own sound SIDstring passes to its output. At 0%, you hear only the C64 |
| Play the C64 | When off, the guitar passes through and the C64 stays quiet |
| C64 audio | **Mono** (the default) puts both SIDs in the middle. **Stereo** keeps the C64U's own panning |
| Stream C64U audio | In the top bar. Plays the C64U's network audio stream through SIDstring's output |

**Tips**

- **Guitar level:** set the interface's input gain so hard picks peak around −12 to −6 dBFS,
  and never clip. When the input clips, SIDstring can miss the pick that follows.
- **Delay:** on the hardware it was developed on, a pick reached the C64's audio out in about
  27 ms (median), and about 40–50 ms on the low strings.
- **What it follows:**
  - A new pick always plays the note you picked.
  - Between picks, SIDstring follows bends, slides and hammer-ons.
  - If an overtone takes over a ringing string, the C64 keeps playing the original note.

### Match the SIDs

For real chips in both sockets; with UltiSIDs there is nothing to match.

No two 6581 chips sound exactly alike, and their filters differ most. On the development C64U,
one chip was 4–6 dB quieter than the other with the same filter settings. Notes go to the two
SIDs in turn, so repeated notes went loud, quiet, loud. The sounds weren't equally loud either:
through the filter, Synth Bass came out about 10 dB under Organ.

**Match the SIDs** (on the Setup page) fixes both:

- It plays a few held notes of each sound on each chip and measures them from the C64U's audio
  stream. If the stream is off, it turns it on for the match.
- It then sets each chip's volume for each sound, so that every sound is about as loud as the
  others, and a note sounds the same on either chip.
- When it's done, the line next to the button says how close it got. Hover over the line to
  see every sound.

How it decides:

- Loudness is measured the way the ear weighs it (the K-weighting used for LUFS), allowing for
  how each sound's envelope fades after a pick.
- A chip's volume can only turn a sound down. So every sound comes down to the level of the
  quietest one that holds a note, on its quieter chip at full volume. Pluck dies away after the
  pick, so it doesn't pull the others down; it gets as close as it can (on the development
  C64U, about 3 dB under the rest).
- When the volume steps are too coarse to get both, the two chips sounding alike wins over the
  sounds matching each other exactly.
- It keeps the result for each C64U, along with the chips that C64U reported. SIDstring doesn't
  use a match made for different chips, or for a sound that has changed since.
- SIDstring can't tell when one chip is swapped for another of the same type, so **press the
  button again after changing a chip**.
- With Play on set to one chip, every note plays at that chip's volumes from the match.

### What SIDstring changes on your C64U

SIDstring changes two kinds of C64U setting:

- **With C64 audio set to Mono:** the Audio Mixer's SID pans go to Center.
- **With Voices set to 24 or 30** (Setup, More settings): the SID Addressing settings, which
  split the UltiSIDs into 8 SIDs.

These changes last only while SIDstring is connected, and are never saved to the C64U's flash.
SIDstring puts the settings back when it disconnects or quits. If it was killed instead, it puts
them back the next time it connects. It never changes the mixer's volumes.

## Install

Download `SIDstring-<version>.dmg` from the
[releases page](https://github.com/dantaipan/sidstring/releases) (macOS 13 or later, Apple
Silicon or Intel). It is signed and notarized. Drag the app onto Applications, and the plug-ins
onto the Audio Unit and VST3 folders the disk image links to. Its Read Me covers the rest.

## Build

```sh
git clone --recurse-submodules https://github.com/dantaipan/sidstring.git
cd sidstring
cmake --preset release && cmake --build --preset release   # also copies the AU / VST3 to ~/Library/Audio/Plug-Ins
ctest --preset release
open build/release/plugin/SidString_artefacts/Release/Standalone/SIDstring.app
```

You need CMake 3.22 or later and Xcode's command-line tools. `cmake --preset debug` builds
without copying the plugins. SIDstring keeps its settings, its restore file and the SID match in
`~/Library/Application Support/SIDstring.*`.

The standalone app asks for microphone access, because macOS treats the audio interface's input
as a microphone. In a DAW, put SIDstring on the track the guitar is recorded on, with input
monitoring on. A buffer of 64–128 samples keeps the C64 tight.

`tools/make_release.sh` builds the release disk image: universal, signed with a Developer ID,
notarized and stapled, in `dist/`. It needs the Developer ID certificate and notarytool
credentials (see the top of the script).

### On Windows

SIDstring runs on Windows 10 and 11 (x64): the standalone app and the VST3 plug-in (there's no
AU on Windows). `SIDstring-<version>-Setup.exe` on the releases page installs both:

- The app goes in `Program Files\SIDstring`, with a Start menu entry, and the plug-in in
  `Common Files\VST3`. Rescan plug-ins in your DAW.
- The first time, the app picks your interface's **ASIO** driver by itself, if it has one, with
  a 128-sample buffer. Check it on the Setup page. Windows' own audio (JUCE's default) measured
  138 ms from pick to C64 on a Scarlett 2i2; its ASIO driver measured 29 ms, as on the Mac. With
  **Windows Audio** instead, Windows must let desktop apps use the microphone (Settings > Privacy
  & security > Microphone).
- The installer isn't signed yet, so SmartScreen may say it "protected your PC": click
  **More info**, then **Run anyway**.
- It adds a Windows Firewall rule so the app can receive the C64U's audio stream (over UDP),
  which Match the SIDs needs. Uninstalling removes it. In a DAW the plug-in runs inside the DAW:
  if Windows asks whether the DAW may use the network, allow it on private networks.
- Settings, the restore file and the SID match live in `%APPDATA%\SIDstring`.

To build it you need Visual Studio 2022 (or its Build Tools) with the C++ workload, and CMake.
Configuring downloads Steinberg's ASIO SDK and checks it against its hash (see
`CMakeLists.txt`); `-DSIDSTRING_ASIO=OFF` builds without it.

```powershell
cmake --preset win-release; cmake --build --preset win-release; ctest --preset win-release
```

`tools/make_release_windows.ps1` builds the installer with Inno Setup. Pushing a `v<version>` tag
is enough: the Windows workflow (`.github/workflows/windows.yml`) builds the installer, attaches
it to the GitHub release and adds its SHA-256 to the notes. The probes in `probes/` were written
and used on macOS.

## Layout

| Folder | What's in it |
|---|---|
| `dsp/` | The pitch tracker (pick detection, McLeod pitch, the hum filter) and the guitar voicer. Plain C++ without JUCE, with its own tests |
| `appkit/` | The C64U side: the connection (DMA or HTTP, with reconnect), the audio stream, the sounds and their software decay, Match the SIDs, the mixer pans and the UI kit. Some files began as copies of SIDwire's plugin |
| `plugin/` | The JUCE processor and editor, the standalone app, and the tests in `plugin/tests` (Catch2, run against SIDwire's fake C64U) |
| `probes/` | Python probes and a session recorder for measuring against the real C64U |
| `external/sidwire` | SIDwire as a submodule, used read-only for its `cpp/core` engine |
| `external/JUCE` | JUCE 9.0.4 |

## Measuring on the hardware

The probes need Python 3.12 and the C64U's address:

```sh
python3.12 -m venv .venv && .venv/bin/pip install numpy scipy requests sounddevice
printf '[device]\nhost = "192.168.x.x"\n' > config.local.toml
```

- **`probes/session.py`:**
  - `record` records a live session while you play, with the guitar on input 1 and the C64U's
    audio out on input 2. It only listens, so it can run next to SIDstring.
  - `analyse` then reports on each pick: how late the C64 played it, whether the note was right,
    which picks were missed, and the levels and fades.
- **`link_analog.py`, `e2e_analog.py` and `monitor_probe.py`:** measure the delay from a note,
  or a pick in a WAV file, to the C64U's audio out and its network stream.
- **`pitch_probe.py` and `di_report.py`:** run the pitch tracker on synthetic plucks or a DI
  recording.
- **`sustain_probe.py` and `stream_probe.py`:** early tests for Spectral SID and Digi.

The probes that talk to the C64U refuse to run while SIDstring or SIDwire is connected to it.

The test binary also has hidden hardware tests: run `sidstring-tests "[.hardware]"` with
`SIDSTRING_HW_HOST` set to the C64U's address. One of them runs Match the SIDs, and keeps its
result in its own file rather than SIDstring's.

## License

SIDstring is free software under the [GNU AGPL 3.0](LICENSE) or later, like SIDwire. It is built
with [JUCE](https://juce.com), used under the AGPLv3. The Windows app also uses Steinberg's ASIO
SDK, under the GPLv3. ASIO is a registered trademark of Steinberg Media Technologies GmbH.
