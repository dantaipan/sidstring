# SIDstring (working name): a guitar plays the C64U's SIDs

## Context
SIDwire turns MIDI into SID register writes sent over the C64U's DMA service (about 1 ms per
write). The user wants a sibling app in which an ordinary guitar, plugged into an audio
interface, drives the C64U in near real time.

The user chose:
- **Three sound modes:** a pitch-tracked guitar synth, a "Spectral SID" resynthesis across 24 or
  30 voices, and a "Digi" mode in which a player on the C64 plays guitar samples through the SID.
- **Gear:** a normal mono guitar and an audio interface.
- **Form:** a new sibling JUCE plugin plus a standalone app, sharing SIDwire's core.
- **Monitoring:** not decided yet. We measure both the C64U's analog out and the network stream,
  then recommend one.

Hard limits, already measured (see NOTES.md, "Phase 4"):
- DMA sustains about 143 commands/s.
- The cost is per command, not per byte, and merged DMA writes cover all SIDs in one command.
- The network adds 5–9 ms of jitter, with 70–120 ms holes now and then.
- The network audio stream is 40–60 ms late.

## Keeping SIDwire untouched
- **No change of any kind to SIDwire.** Not to the SIDwire folder
  (`~/Documents/dev/USB MIDI to SID`), and not to the github.com/dantaipan/sidwire repo: no new
  files, no edits, no refactors, no commits, no scratch files.
- **A new project folder:** `~/Documents/dev/SIDstring/`, with its own `git init`.
  - Its own NOTES.md, PLAN.md and README.
  - Its own GitHub repo, created only when the user asks; whether it is public is the user's
    decision.
- **SIDwire's core, used read-only.** It comes in as a git submodule at
  `SIDstring/external/sidwire`, pinned to the v0.3.3 tag. SIDstring's CMake uses only its
  `cpp/core` library, with `add_subdirectory`.
  - The submodule is never edited.
  - If core ever needs a change, I ask the user first, and the change happens in the SIDwire
    project as its own SIDwire task.
- **JUCE** is SIDstring's own submodule (the same 9.0.4 commit).

## Architecture (all inside `~/Documents/dev/SIDstring/`)
- **`plugin/`:** a JUCE audio-effect plugin plus a standalone app, with audio input enabled.
- **`dsp/`:** a pure C++ library with no JUCE, unit-tested like SIDwire's core.
- **`appkit/`: copies, adapted, of the SIDwire plugin files it needs.** Both projects are
  AGPL-3.0 and by the same author. The files:
  - BridgeController (connection, Finder, DMA/HTTP fallback, reconnect)
  - SetupPage and Ui (palettes, C64 theme)
  - InstanceLock, LocalNetwork, SidRestore
  - AudioStreamReceiver and Updates

  These are copies, not shared files, so SIDwire stays exactly as it is.
- **Reused from the core submodule:** `Engine` (fed by synthesized `MidiEvent`s), `Flusher`
  (merged writes, `setMergeSpan`, soft $17/$18), `DmaSocketTransport`, `SidDetect`, and the
  24/30-voice SID Addressing put and restore.
- **The same C64U lock-file name** (`/tmp/midi-sid-bridge-<host>.lock`) is used in the copied
  InstanceLock, so SIDwire and SIDstring never fight over the SIDs. SIDwire needs no change for
  this.
- **Settings:** in `~/Library/Application Support/SIDstring.*`, with their own bundle ID and
  plugin codes, so nothing collides with SIDwire.

## DSP building blocks (`cpp/guitar/dsp/`)
- **`OnsetDetector`:** high-frequency content, or spectral flux on 64-sample hops. It fires
  within about 3 ms of a pick attack.
- **`PitchTracker`:** McLeod (MPM, a pitch-detection method) on a window that adapts to the last
  pitch heard:
  - It needs about 2 periods: about 24 ms for low E (82 Hz), under 10 ms on the high strings.
  - It gives an early estimate after 1 period and refines it afterwards.
  - It outputs Hz plus a clarity score, with hysteresis so notes don't flicker between
    semitones.
- **`EnvelopeFollower`:** the picking level, used for velocity, volume and filter.
- **`SpectralAnalyzer`:** an FFT at about 100 frames/s, peak picking and partial tracking. It
  produces the top N partials (frequency and amplitude).
- **`DigiEncoder`:** resamples to the player's rate (about 7.8 kHz, from a CIA timer), applies a
  compressor and gate, and quantizes to 4-bit or an 8-bit table.

## Mode 1: Guitar synth (built first)
- **Signal flow.** Tracker events go to a `GuitarVoicer`, then to `Engine` `MidiEvent`s:
  - note on and note off
  - 14-bit pitch bend with a ±12 bend range, so bends and vibrato track continuously
  - velocity from the envelope
- **Engine modes.** The voice modes already in the Engine all work as they are: mono, octave,
  fifth, chord, unison, arp, and the Effects (layers, echo, drift, filter env).
- **Hiding the detection delay ("pick mask").** On an onset, a noise-waveform voice gates at once
  for 5–15 ms. Pitched voices enter on the first pitch estimate, and their pitch is corrected as
  the estimate settles.
- **Extras:**
  - A "C64 chord arp": strum a chord, the guess at it (a chroma template) feeds the arpeggiator.
  - Sub-octave plus pulse-width modulation from picking dynamics.
  - The envelope drives the filter cutoff, an auto-wah on the SID's own filter.
- **Latency target:** under 15 ms on the high strings and under 30 ms on low E, from string to
  the C64U's analog out.

## Mode 2: Spectral SID
- The top 24 or 30 partials each map to one SID voice, with its frequency updated each frame.
  One merged DMA write per frame across every SID keeps it within the command budget.
- **Amplitude is the open question.** A SID voice has no volume of its own. Candidates:
  - re-gate with a new sustain level when a partial grows
  - lower sustain in place, since lowering it works while the note holds
  - narrow pulse widths for quiet partials
  - drop partials below a threshold

  The Phase 0 probe decides between them.
- **Character controls:** waveform per band (triangle sounds cleanest; saw and pulse sound
  gnarlier), "freeze", "quantize partials to a scale", and the SID filter as a global tone
  control.

## Mode 3: Digi guitar (runs on the C64)
- **The C64 player.** A small 6502 player, installed the way the archived SIDlink was: writemem,
  then DMARUN or a SYS typed into the keyboard buffer. That archive
  (`attic/with-sidlink-2026-11-24.tar.gz`, `companion/sidlink.asm`) is only read, and is
  extracted into SIDstring or the scratchpad, never into the SIDwire folder.
- **How it plays.**
  - An NMI on a CIA2 timer reads a ring buffer in C64 RAM.
  - It writes $D418 as a 4-bit digi first. Mahoney's 8-bit $D418 technique is optional; it suits
    the 6581.
  - The Mac sends chunks of about 256 bytes (around 30 commands/s) plus a write pointer.
  - When the buffer runs dry, the player fades and does not click.
- **Buffering.** A jitter buffer of about 100 ms (adaptive) rides over the network holes, so
  this mode is a lo-fi effect, not a tight instrument.
- **Screen.** The C64 screen shows a SIDstring display: the buffer level and an oscilloscope or
  tuner. When the user rejected SIDlink, they had expected to see something on screen.
- **Mixing.** It plays alongside Mode 1 voices: the digi takes $D418, and the voices keep the
  other registers.
- **Fallback, research only.** The Ultimate Audio sampler ($DF20, which plays from REU memory) is
  only a fallback if $D418 sounds too poor.
- **Toolchain.** Install `64tass` (Homebrew) to build the player. Ask the user before
  installing.

## Phases (each verified on the hardware before the next, as with SIDwire)
0. **Feasibility probes.** These are Python scripts in `SIDstring/probes/`. They copy what they
   need from SIDwire's `bench.py` and `listen.py`, or run those scripts from the submodule;
   they never run inside the SIDwire folder. The probes cover:
   - Pitch-tracker latency and accuracy on DI guitar takes the user records (all six open strings,
     bends, chords).
   - Measure on the hardware how raising and lowering sustain behaves, for the spectral mode's
     amplitude.
   - DMA chunk streaming for the digi mode: rate, holes, the buffer size needed.
   - Monitoring: analog out compared with the network stream, plus what the round trip feels
     like.
1. **Skeleton.** Create the SIDstring repo with its submodules, the appkit copies and a plugin
   that has audio in, the Setup page, connect, a level meter and the dry guitar passed through.
2. **Mode 1**, the guitar synth.
3. **Mode 2**, Spectral SID: needs Voices 24/30.
4. **Mode 3**, Digi: the C64 player and its screen.
5. **Release:**
   - check the name isn't taken
   - an icon
   - SIDstring's own release script, adapted from a copy of SIDwire's `make_release.sh`
   - its own README and GitHub releases

## Verification
- **Unit tests** (Catch2, `ctest --preset release`) on synthetic Karplus-Strong plucks plus the
  user's DI WAVs:
  - onset time
  - pitch error under 5 cents after settling
  - time to the first estimate for each string
  - the tracker's note and bend output, through `DryRunTransport`, checked as golden write
    sequences
- **Plugin harness:** feed WAVs through the processor offline and check the SID writes. Run
  pluginval and auval.
- **Hardware:**
  - Play WAVs into the standalone app (a file input for tests). Capture the C64U with `listen.py`
    and compare the output pitch and onset to the input.
  - Adapt `tools/e2e_latency.py` to measure onset to sound.
  - Ask the user to play live only for the feel.
- **SIDwire stays clean:** after each phase, `git status` in the SIDwire folder shows nothing
  new from SIDstring. Its two existing uncommitted changes (`.gitignore` and the demo files)
  aren't ours and stay as they are.
