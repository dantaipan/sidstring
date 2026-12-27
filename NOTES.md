# SIDstring notes

Measured facts and decisions, like SIDwire's NOTES.md. The plan is in PLAN.md.

## Setup (2026-12-15)
- Own repo, separate from SIDwire. `external/sidwire` = github.com/dantaipan/sidwire at v0.3.3
  (read-only: only `cpp/core`, and `listen.py` for the probes). `external/JUCE` = 9.0.4 (3fb5cbc).
- C64U address in `config.local.toml` (git-ignored). Python venv in `.venv` (numpy, scipy, requests).
- Probes take SIDwire's C64U lock (`/tmp/midi-sid-bridge-<host>.lock`) and refuse to run while
  SIDwire is open.

## Phase 0 — pitch tracking (synthetic plucks, 2026-12-15)
`probes/pitch_probe.py`: onset detector (high-passed energy, short/long ratio, 64-sample hops)
plus streaming MPM, Karplus-Strong plucks at 48 kHz with a -54 dBFS noise floor.
- Onset detected 1.3 ms (one hop) after the pick, every note.
- Pick → accepted pitch (two hops agreeing within 30 cents, clarity ≥ 0.70):
  E2 26.7, F2 25.3, A2 20.0, C3 17.3, D3 16.0, G3 12.0, B3 10.7, E4/F#4 8.0, A4 6.7, E5 5.3,
  B5 4.0 ms. First estimate within 3 cents.
- What made it fast: no pre-onset audio in the window, and once a pitch is known a sliding window
  of 3 periods (+1 hop), so the pick noise drops out. With the window growing from the onset and
  acceptance at 0.88 clarity, every note took 35–61 ms: the transient holds clarity near 0.8.
- The "settled" error (up to 9 cents on B5) comes from the synthetic string drifting sharp, not
  the tracker.
- Still to check on real DI takes: octave errors (strong 2nd harmonic), inharmonicity, string and
  fret noise, palm mutes, bends, chords.

## Phase 0 — SID sustain behaviour, real 6581 in socket 1 (2026-12-15)
`probes/sustain_probe.py`: triangle 440 Hz on $D400 voice 1, A0 D0 R0, volume 15, no filter,
captured from the C64U audio stream (`captures/sustain.wav`).
| Step (gate held) | Level |
|---|---|
| S=10 gated | −23.5 dBFS |
| lower S to 6 | −27.5 (settles in ~20 ms) |
| lower S to 3 | −33.0 |
| raise S to 10 | **falls to silence within ~40 ms and stays there** |
| re-gate (gate off 30 ms, on), S=10 | −23.5 within 10 ms |
| lower S to 3, then re-gate back to back (gate-off and gate-on as consecutive DMA writes) | −23.5 within 10 ms |
- Level is linear in S (4.4 dB for 10→6, 10.5 dB for 10→3, as 20·log10 predicts).
- A higher S while in sustain makes the envelope count down to zero and stick (the counter only
  moves down in sustain). So per-voice loudness in Spectral SID: **lower S in place; raise by
  re-gating** (gate off, then gate on with the new S, as two DMA commands). A raise costs one
  extra command in that frame.
- Gotcha: the DMA service drops a connection after 1.0 s idle (as SIDwire found); the probes'
  `Dma.sleep()` sends an IDENTIFY every 0.3 s. The first run hit it and left the voice gated: the
  probe now always gates off and zeroes the frequency in a `finally`.

## Phase 0 — DMA sample streaming (2026-12-15)
`probes/stream_probe.py`: a DMAWRITE of N bytes into $C000-$CFFF, then an IDENTIFY, on a fixed
schedule; lateness = IDENTIFY reply time − scheduled send time. Wired LAN, C64U at the BASIC prompt.
| Chunk | Period | Commands/s | Run | p50 / p99 / max late | Holes |
|---|---|---|---|---|---|
| 256 B | 32.8 ms | 61 | 60 s | 5.3 / 6.1 / 6.7 ms | none |
| 128 B | 16.4 ms | 122 | 60 s | 5.1 / 5.9 / 9.1 ms | none |
| 128 B, audio stream running | 16.4 ms | 122 | 30 s | 5.1 / 5.8 / 8.8 ms | none |
| 64 B | 8.2 ms | 244 | 20 s | 4.5 / 5.3 / 5.9 ms | none |
- Far better than SIDwire's sustained-write numbers (143/s ceiling, 70–120 ms holes). Pairing every
  write with an IDENTIFY seems to keep the service out of its slow mode. Worth remembering for
  SIDwire too (not changed there).
- Jitter buffer for Digi mode: one chunk + ~10 ms. With 128 B chunks at 7.8 kHz that is ~26 ms,
  so Digi can aim at ~30–40 ms total, not the ~100 ms the plan assumed.
- Not yet measured: the same while a CIA-NMI player runs. A DMA write halts the 6510 for about one
  cycle per byte, so a 128 B chunk delays the player's NMI by ~0.13 ms (one sample at 7.8 kHz).

## Phase 0 — pitch tracking on the user's DI take (2026-12-15)
`captures/DI for sidstring.wav`: 58 s, 48 kHz 24-bit, dual mono (L = R), bridge pickup, peaks
−12 dBFS, floor about −72 dBFS. Contents (as found): open strings ×3 (1.3–13.4 s), fretted notes
and a whole-step bend with vibrato (15–19 s), a palm-muted run played twice (21–26 s), strummed
chords every ~2 s (28–42 s), a riff (44–55 s). `probes/di_report.py` lists every note.
- **Onset floor:** the first version had an absolute floor of 1e-5 on high-passed energy (tuned on
  the synthetic take). Bass-string picks from the bridge pickup reach only ~4e-6, so the whole A
  string and several other picks were missed. Floor now 3e-8 (noise here ~1e-9): every open-string
  pick found (18/18).
- **Open strings, pick → accepted pitch:** E2 28, A2 21, D3 16, G3 13, B3 11, E4 8 ms, same as
  the synthetic plucks. First estimates within ±7 cents. No octave errors anywhere.
- **Riff:** 10–16 ms per note; first estimates up to +25 cents (hard picking goes sharp, then
  settles within 10 cents).
- **Bend:** tracked continuously (G#4 → A#4 with vibrato), so continuous pitch bend will work.
- **Palm mutes:** 33–50 ms from the first transient. The mute or pick noise comes about 20 ms
  before the string sounds, and the pitch then takes about 17 ms. Trying several shorter windows
  until the first pitch (512/768/1024/1400 samples + since onset, clearest wins) helped a little
  (45–67 → 33–50 ms). The rest is physics: it is what the pick mask (noise burst on the onset) is
  for.
- **Chords:** a monophonic tracker gives the bass note, an octave flip, or nothing. The chord arp
  needs its own chroma-based detector (Phase 2 extra).
- So Mode 1 latency at the C64U ≈ tracker (8–28 ms) + one flush (≤5 ms) + DMA (~1 ms) + audio
  interface input buffer.

## Phase 1 — skeleton (2026-12-15)
- Layout: `appkit/` (copies of SIDwire's AudioStreamReceiver, InstanceLock, LocalNetwork,
  SidRestore, Ui with SIDwire → SIDstring names; a slim Migration.h; new `C64Link`), `plugin/`
  (processor, editor with Play / Setup, standalone app, tests). SIDwire's `cpp/core` builds from
  the submodule as `msid-core` (its own tests off).
- `C64Link` = BridgeController's connection side: SIDwire's lock file name (so the two apps
  lock each other out), Find, DMA probe + HTTP fallback, auto SID detection, Voices 24/30 with
  restore (`SIDstring.c64u-restore`), merged DMA writes and soft $D418 for many SIDs, the audio
  stream (UDP port 11004; SIDwire uses 11003), Local Network check. No MIDI ports, learn,
  profiles or parameter write-back. Engine: mono mode, generic profile with a ±12 bend range
  (Phase 2 rides the guitar's pitch on bends). Events come from the audio thread through a
  lock-free FIFO (`pushEvent`).
- Plugin: audio effect (AU `aufx Sstr Msid`, VST3 Fx), mono "Guitar" input (stereo accepted:
  the louder channel), stereo out = dry guitar × "dry" parameter + the C64U stream. Meter =
  peak / RMS / clip. Standalone: the holder's feedback input mute is switched off (otherwise no
  guitar), Setup shows JUCE's audio device selector; microphone permission text + the
  audio-input hardened-runtime entitlement.
- Test hooks: `SIDSTRING_HOST`, `SIDSTRING_TRANSPORT`, `SIDSTRING_HEAR_C64`, and
  `SIDSTRING_INPUT_WAV` (a WAV looped instead of the input).
- Tests (`ctest --preset release`): 10 headless cases against SIDwire's FakeC64U (connect, SIDs
  found, test note, audio-thread events, silence, lock-out, DMA→HTTP fallback, no blocking when
  unreachable, dry pass-through and meter, state round trip, editor). `SIDSTRING_SNAPSHOT=x.png`
  renders the pages.
- **Hardware** (`SIDSTRING_HW_HOST=192.168.2.64 sidstring-tests "[.hardware]"`): connected via
  DMA, stream started, the test note came back through the stream into SIDstring's output at
  440 Hz. Gotcha: count crossings of the mean with hysteresis — the stream passes DC, and plain
  zero crossings of the pulse wave read 297 Hz.
- auval: AU VALIDATION SUCCEEDED. pluginval (strictness 5, no GUI tests): SUCCESS.
- A release build copies SIDstring.component / .vst3 into ~/Library/Audio/Plug-Ins.
- First run by the user (2026-12-15): macOS blocked Local Network; the user switched SIDstring on
  while it ran, but the window kept saying "blocked" (no sockets open). Fixes:
  - C64Link rechecks every 2 s while blocked and **reconnects from scratch** once allowed
    (otherwise it stays on the HTTP it fell back to when the DMA probe was refused).
  - Setup no longer shows an old "macOS is blocking" Find result once connected.
  - Standalone opens **two inputs** (StandalonePluginHolder channels {2, 2}): the processor
    plays the louder, so a guitar in a Scarlett 2i2's input 2 works too (a mono bus got only
    input 1).
  - The holder reloads `shouldMuteInput` (default on) when it opens the device, possibly after
    the microphone permission arrives, overriding a setValue(false) made earlier. It is now
    written as false into the settings before the holder is created.
- **No sound from the standalone (2026-12-15), my bug:** `Array<PluginInOuts> { { 2, 2 } }` for the
  holder's channel layout picked the initializer-list constructor for the inner braces and made
  two `{ 2 ins, 0 outs }` entries, so the holder opened the device with **no outputs**. The meters
  moved (the processor ran), but even JUCE's own Test beep was silent. Fixed with `add ({ 2, 2 })`.
- How it was found, without the user listening:
  - The Scarlett 2i2 4th Gen has loopback inputs 3–4 that carry what the Mac plays to it.
    `sounddevice` in .venv recorded them (VS Code needed microphone access).
  - A −60 dB tone from Python came back at −60.0; the app's output came back as exact zeros.
  - A hidden test `sidstring-tests "[.device]"` (SIDSTRING_SETTINGS=<the .settings file>) opens
    the device with JUCE like the holder does. It worked, so the holder was the difference.
  - `SIDSTRING_AUDIO_LOG=<file>` makes the app log its device, the active channels and the
    holder's channel counts: "out 0 … holder outs 0".
- Also tested: AudioProcessorPlayer with a fake 2-in / 2-out device (guitar on input 1 or 2 →
  both outputs).
- **User check (2026-12-15):** the Test beep, the dry guitar (input 1) and the C64 test note are
  all heard over the stream. Phase 1 done.

## Phase 2 — the guitar synth (2026-12-15)
- `dsp/` (plain C++, `sstr::dsp`): `Fft` (radix-2), `Mpm`, `OnsetDetector` + `PitchTracker`
  (Phase 0's Python ported: 64-sample hops at 48 kHz, scaled for other rates; no allocation on
  the audio thread), `GuitarVoicer` (frames → note on / off / 14-bit bend). Tests:
  `sstr-dsp-tests` (FFT, MPM across the neck, synthetic plucks at 44.1 / 48 / 96 kHz, note
  ending, voicer, DI take); `sstr-track-report take.wav` prints what `probes/di_report.py` does.
- Differences from the Python tracker, both deliberate:
  - **An open last NSDF lobe counts** when its top is clearly inside. A sawtooth-like low E
    stays positive to about 1.2 periods, past the longest lag checked, so the period was never
    "closed". Result: E2 first pitch 25.3 ms (Python 28.0), and every string 1–3 ms sooner.
  - **No onsets in the first 100 ms after reset:** the long average starts near zero, and at
    44.1 kHz the noise floor fired an onset in the first hop.
- On the DI take the C++ tracker finds the same 67 picks and notes as Python. It runs at 1.7 %
  of one core in real time.
- The voicer:
  - A note starts at the nearest semitone; the rest of the pitch goes on the bend.
  - From then on every pitch rides on the bend, so bends, vibrato, slides and hammer-ons never
    re-gate.
  - A one-hop jump over a semitone needs a second hop to agree, so octave glitches are ignored.
  - A new pick re-gates only when its pitch is known; the old note sounds until then.
  - The end of a note:
    - the level drops below −60 dBFS, or 30 dB below the note's peak
    - or no pitch for 100 ms (120 ms before the first pitch)
  - Velocity: pick peak −40 dBFS → 20, −6 dBFS → 127. The "Dynamics" amount scales the
    engine's velocity → sustain.
- Plugin:
  - Parameters: `synth` (Play the C64), `sound` (7 presets in appkit/Sounds.cpp), `voices`
    (mono / octave / fifth / unison), `octave` (−2…+2), `dynamics`, `input` (Auto / 1 / 2).
  - C64Link applies sound, mode and dynamics on its own thread (atomics, RT-safe), and again
    after every reconnect.
  - The Play page shows a readout: the note heard, a tuner needle and the note the SID plays.
- Tests against FakeC64U:
  - picks land on the right SID note (within 10 cents), and the octave shift works
  - a whole-tone bend on the string bends the SID with no re-gate
  - silence ends the note, and so does switching the synth off
- **Hardware** (hidden `"hardware: a guitar take plays the C64U"`, which plays a WAV in real time
  and records the stream): the DI take's first 30 s over DMA, 0 errors.
  - 36 / 41 notes matched on the first pass. The rest: a note mid-bend, the chord at 28 s, and
    the low E, which the 2048-sample analysis window couldn't read (it was there).
  - Pitch follows to ±1.4 cents on every single note after the stream fix below.
  - Pick → pitch known: median 21 ms (7–51 ms).
  - Pick → the C64's note in the stream: median 85 ms (67–117 ms). The stream path (C64U
    stream + jitter buffer) adds about 70 ms, so for playing, listen to the C64U's analog out.
- **The stream monitor was detuned by up to 9 cents** (AudioStreamReceiver, copied from SIDwire).
  - How it showed:
    - Fixed notes sent straight to the engine read ±1 cent at first, then +6 to +10 cents.
    - The SID itself is exact: SIDwire computes Hz × 2²⁴ / 985248.
  - Cause:
    - A network hole leads to an underrun.
    - The delayed packets then arrive in a burst, and the buffer overshoots (34 ms against a
      15 ms target).
    - The rate control drains the overshoot by playing up to 0.5 % fast (8.6 cents) for seconds.
  - Measured on the stream (30 s):
    - packets every 4.0 ms
    - 99 % within 6.8 ms of the ideal clock
    - 99.9 % within 27 ms, max 31.5 ms
    - clusters of lateness a few times in 30 s
  - Fix, in SIDstring's copy:
    - The ratio is capped at ±0.05 %, under 1 cent; clock drift needs only about 0.01 %.
    - A burst just after a re-prime is dropped at once, next to the underrun's own gap.
    - A lasting excess over 20 ms is dropped as well.
    - The target adapts: +8 ms per underrun up to 48 ms, and −1 ms after each 10 s without one.
  - Tests:
    - Fake UDP stream with one hole: 1 underrun, buffer back to 24 ms, worst 0.22 cents.
    - A hole every 0.7 s: 2 underruns, then the target reaches 31 ms and no more,
      0.24 cents.
    - The old settings fail both: 8.6 cents, and 92 ms left in the buffer.
  - Hardware after the fix: 16 fixed notes all within ±0.6 cents.
  - **SIDwire has the same ±0.5 % control.** It may detune its stream monitor too. This is a
    candidate SIDwire task, not done here (SIDwire untouched).
- Hazard: "Auto" input picks the louder channel. With the C64U's audio out on the interface's
  other input, set Guitar on to the guitar's input, or the tracker can follow the C64 itself.
- auval: AU VALIDATION SUCCEEDED. pluginval (strictness 5): SUCCESS. ctest: 23 / 23.

## Analog out measured (2026-12-16)
- Setup: the C64U's audio out (stereo plug, one channel) goes into Scarlett input 2. Both SIDs
  are on it, and in both channels of the stream.
- Input 2's gain was first far too high (every note clipped). After the user turned it down,
  notes peak around −20 dBFS and the results below are from clean runs.
- C64U Audio Mixer (read only, not changed): Socket 1 0 dB panned Left 3, Socket 2 +3 dB panned
  Right 3. So on the right channel (input 2) SID 1 reads about 10 dB below SID 2, and the
  stream's right channel can reach 0 dBFS.
- `probes/monitor_probe.py`: notes over raw DMA. For each note: the time the write was sent →
  its onset in the interface input (driver ADC timestamps) and in the stream (packet arrival),
  all on one clock, CLOCK_MONOTONIC_RAW.
  - **DMA write → analog out: 4.0 ms** (3.3–4.8), when no ADSR delay.
  - The stream packet holding the onset arrives about 1.5 ms after the analog out. The stream
    is barely later at the source; SIDstring's jitter buffer (15–48 ms) is what adds latency
    when monitoring through it.
- **The 6581's ADSR delay (up to 32768 cycles = 33 ms) was most of the latency**, in SIDwire too:
  - A gate-on waits for the envelope's 15-bit rate counter to wrap when the counter is past the
    attack rate's period. That happens when the rate before it was slower: release, or decay
    when re-gating quickly.
  - Same voice, 0.3 s between notes:

    | Envelope | Write → analog out |
    |---|---|
    | A0 D9 R4 | 37.1 ms (12 / 12 notes) |
    | A0 D0 R0 | 4.0 ms |
    | A1 D1 R1 | 4.0 ms |
    | A0 D9 R0 | 4.5 ms |

  - SIDwire's end-to-end "≈ 40 ms MIDI → sound" (its NOTES, README) is this delay plus about
    4 ms; the README's guess of "analog out a few ms" doesn't hold for its default patch.
  - **Candidate SIDwire task, not done here.**
- SIDstring's changes:
  - Every preset's release is no slower than its attack (mostly R0, Flute A2 / R2).
  - Engine: poly mode, split layout (a part, so a MIDI channel and its own bend, per SID).
  - The voicer sends each new note to the next channel, so a re-pick, even of the same note,
    plays a resting voice on another SID. Poly allocation in a part takes the voice released
    longest ago.
  - Tests:
    - every voice of both SIDs has release ≤ attack
    - consecutive picks (the same note three times) take 4 different voices
    - the voicer's channel rotation
- **End-to-end on the analog out** (`probes/e2e_analog.py`; synthetic take with silence between
  picks, 128-sample blocks, the processor in real time):
  - Pick → analog is 10–20 ms on D3 and up: tracking plus about 6 ms.
  - E2 / A2 are 35–45 ms on this take, because the tracker needs 39 / 29 ms for them.
  - Live playing adds the interface input, about 4 ms at 128 samples.
- **Why 10–15 % of notes still took 33 ms** (clean runs, SID 2, A0 R0 S11, 40 notes each):

  | Decay | Slow notes (≈ 37 ms) |
  |---|---|
  | D0 | 0 / 40 |
  | A1 D1 R1 | 0 / 29 found |
  | D1 | 3 / 40 |
  | D3 | 3 / 31 found |
  | D6 | 4 / 40 |
  | D9 | 5 / 40 (2 / 30 with 1 s rests; 3 / 40 with AD set to D0 while resting) |

  - **Only decay = attack is free of the delay.** Any slower decay gives 7–15 % late notes,
    whatever the rest length or the AD value written while resting. Likely: the decay phase
    leaves the rate counter past the attack period when the note is released (and R0 then
    keeps it there), so the next gate-on waits for the wrap.
  - Earlier "A0 D9 R0: 4.5 ms" was a lucky 12-note run.
  - Through C64Link it is the same (34 / 40 fast, 6 / 40 slow), so it is the chip, not the
    engine.
  - Fixed in SIDstring: see "Software decay" below.

## Software decay (2026-12-16)
- **The chip runs every sound with A = D = R and sustain 15.** `appkit/SoftDecay` plays the
  sound's own decay by stepping the sustain register down while the note holds:
  - It follows the SID's own decay curve (its rate table and exponential steps), starting after
    the attack. The decay times match the datasheet: 6.9 ms at rate 0, 750 ms at 9, 3 s at 12.
  - The level written is the nearest one to the curve, so the chip falls to it at its fast
    hardware rate: a staircase of up to 15 steps, then nothing more is sent.
  - A new note raises its part's sustain back to 15 before the gate-on.
- **Sounds.cpp:** each sound is a chip preset (A = D = R, S 15) plus its envelope (A, D, S).
  The shapes are unchanged: Square Lead D9 S11, Fuzz Saw D8 S11, Thin Pulse D6 S12, Flute A2 D8
  S12, Synth Bass D8 S8, Pluck D7 S0, Organ no decay.
- **C64Link:**
  - every engine note event goes through `play()`, which keeps SoftDecay in step
  - the link loop ticks it (about every 1 ms)
  - a new sound, silence or a reconnect resets it
  - It uses `Engine::setParam (part, Sustain)` from SIDwire's core, unchanged. The split layout
    gives each note its own part.
- **Differences from a real decay:**
  - With dynamics on, a soft pick drops quickly to its scaled sustain level, then decays. Before,
    it decayed from the peak at the sound's rate.
  - Pluck reaches silence at about 176 ms instead of 240 ms; the last, slow counts are skipped.
- **Tests:**
  - [decay]: the curve against the datasheet; the staircase and when it stops; every sound's
    chip patch is A = D = R with S 15
  - against the fake C64U: a held note steps 15 → 11, and the next note on the same SID starts
    at the peak again
  - the rested-voice test now checks A = D = R on all six voices
- **Hardware (C64U, analog out on input 2):**
  - Through C64Link (`probes/link_analog.py`): 60 / 60 notes at 3.7–6.1 ms, and 24 / 24 more;
    none of them late. Before the change, 6 / 40 took about 38 ms.
  - A held Square Lead note falls 2.9 dB from just after the attack to the end of the note,
    which is its sustain level.
  - Pick → analog out (`probes/e2e_analog.py`, 4 runs, 48 picks): the same picks within a
    millisecond or two every run, with no +33 ms outliers. Median 16–17 ms. E4 and up are
    10–13 ms; D3–G4 are 14–22 ms. E2 / A2 are 46 / 37 ms, limited by the tracker.
- **Probe fix:** `monitor_probe.InputRecorder.signal()` used to lay the 64-sample blocks end to
  end. When the interface drops input (it does now and then, at 64 samples from Python), every
  later sample shifted early: that was the "not found / negative" tail of earlier runs. Silence
  now fills the drop, and t0 is the median over all blocks. Readings across a drop can still be
  off by about 5 ms.
- **Seen in passing:** the "state round trip" test points C64Link at an unreachable 10.0.0.99,
  and its thread is killed by force after 3 s, because the connect attempt outlasts the
  shutdown. Not new, and not from this change.


## Neck pickup didn't trigger: pick detection and Auto input (2026-12-16)
- **Report:** the neck pickup triggered no notes at all.
- **Cause: the onset floor was a fixed level** (3e-8 of first-difference energy, from Phase 0).
  The first difference favours treble, so a dark, quiet signal never reaches it. On the bridge DI
  take, rolled off and turned down (`sstr-track-report`), out of 67 picks:

  | Take | Old detector | New, Normal |
  |---|---|---|
  | as recorded | 67 onsets | 65 notes (+1 no pitch) |
  | 1 kHz low-pass, −24 dB | 33 | 63 |
  | 1 kHz low-pass, −30 dB | 4 | 63 |
  | 500 Hz low-pass, −24 / −36 dB | 0 | 63 / 62 |
  | idle input 1 (guitar hum, −70 dBFS), +0 / +30 dB | 0 | 0 |

- **OnsetDetector now:**
  - It needs the same ratio-6 jump over its long average as before, plus 12 dB over the input's
    own noise. The noise is measured as it goes: the quietest hops, creeping up 1.5 dB/s. Any
    interface gain and any pickup now behave the same.
  - A pass that also used the whole signal's energy, not just the treble, re-triggered held notes
    (94 onsets on the bridge take), so it was dropped.
- **PitchTracker:**
  - An onset that comes while the last one is still looking for its first pitch continues that
    search instead of restarting it. The pick touching the string (about 40 ms before the pluck)
    is now above the noise, and restarting at the pluck only delayed the note.
  - The note's end gate is 6 dB over the measured noise (it was −60 dBFS), measured between notes
    only.
- **Cost on the bridge take:** the first pitch is 0.14 ms later on average, and 3 of 65 notes are
  2.6–5.3 ms later. The earlier onset lets the search windows reach back past the pick. Shorter
  search windows (256 / 384 samples) didn't help.
- **Pick sensitivity setting** (Guitar synth card; parameter `sensitivity`):
  - Low: ratio 8, 16 dB over the noise
  - Normal: ratio 6, 12 dB
  - High: ratio 4, 8 dB
  - Normal fixes the dark pickup. High is for soft picking: it takes a soft re-pick of a ringing
    note, but on the bridge take it gives 77 notes for 65 picks (re-triggers).
- **Still not caught:** a pluck while another string rings loudly, on a dark pickup. The treble
  doesn't jump 6×. The tracker follows the new pitch and the voicer bends the sounding SID note to
  it, so you hear the note without a new attack. The old detector missed these too.
- **Auto input:**
  - It took the louder input every block. With the C64U's audio out on input 2 (since the
    analog-out measurements), the SID's note (peaks around −20 dBFS) is as loud as a neck
    pickup, so the tracker could hear the SID instead of the guitar.
  - Now it compares the inputs only once the SID has been silent for 0.25 s (0.5 s average), and
    switches only when the other input is 6 dB louder.
  - The "Guitar on" label shows which input Auto is hearing.
- **Tests:**
  - [dsp]: dark plucks at 0 / −24 / −36 dB all trigger, on time and in tune; 60 Hz buzz with
    spikes at −60 / −40 / −25 dB triggers nothing at Normal or High; the sensitivity order (Low
    ignores a soft re-pick, High takes it)
  - [audio]: Auto keeps input 1 while a louder "C64" plays on input 2, and follows the guitar to
    input 2; the parameter reaches the tracker (notes played, Low 1 / High 2)
  - The DI take test checks the median of each string's three picks (an onset at the pick's
    scrape counts its time from there).

## Monitor buzz on the neck pickup: hum filter (2026-12-17)
- **The user found the cause:** the neck pickup (single coil) facing the computer monitors picks
  up buzz, and SIDstring then misses notes. Pointing the pickup away fixes it.
- **The buzz is mains:** in the neck take (`~/Music/RoughTrack/DI for sidstring/Mixdowns/DI for
  sidstring neck.wav`), even its low noise is all exact 60 Hz harmonics: 60, 1380, 1620, 2340,
  3060 and 3300 Hz.
- **Simulation:** synthetic buzz of that shape, with the grid drifting ±0.012 Hz, added to the
  neck take. Normal sensitivity, notes with a pitch:

  | Buzz level | No filter | Hum filter 60 Hz |
  |---|---|---|
  | none (the take) | 47 | 48 |
  | −55 dB | 42 | 46 |
  | −45 dB | 30 | 44 |
  | −40 dB | 19 | 41 |
  | −35 dB | 4 | 35 |
  | −30 dB | 0 | 25 |
  | bridge take, no buzz | 65 | 65 (+1, likely a real pick) |

  - The buzz never stopped the pitch from being found once a note started; it stopped the
    onsets, because the buzz is treble-heavy and the onset detector weighs treble.
- **First try, dropped:** a recursive comb (`sstr::HumFilter` with g > 0) on the tracker's
  input. Its notches are narrower than the grid's drift: ±0.012 Hz leaves 3–11 dB of buzz
  removed, not 40–70. `HumFilter` stays, used with g = 0.
- **Now:**
  - The OnsetDetector has a second view of the signal: the signal minus itself one mains period
    ago (P = rate / 50 or 60). The buzz repeats every period and cancels, while a pick doesn't, and
    comparing one period at a time tolerates the drift.
  - A jump in either view counts. The comb view alone lost re-picks of a ringing string (its
    partials partly cancel too).
  - Within 100 ms of an onset, the comb view alone doesn't count. It re-triggered a ringing B2
    50 ms after the pick.
  - MPM, the voicer and the dry guitar are untouched.
- **Setting:** "Hum filter: Off / 50 Hz / 60 Hz" in the Guitar in card (parameter `hum`, default
  Off).
- **Test** [dsp]: dark plucks under −38 dB of drifting monitor buzz. Without the filter at most
  3 of 6 picks are found, with it all 6, on time and in tune. Without buzz, the filter finds the
  same 6.
- **Also, from the user's report "Guitar on makes no difference":** their saved audio setup has
  only Input 1 on (`audioDeviceInChans="1"`), so Input 2 arrives as silence. The "Guitar on"
  label now says when an input is off in Setup's audio settings.

## C64 audio Mono: stream and analog out (2026-12-17)
- **Why the notes bounced:** the split layout gives each part its own SID, and the voicer moves
  to the next channel on every pick. The C64U's Audio Mixer pans Socket 1 to Left 3 and Socket 2
  to Right 3, so in stereo single notes jump from side to side.
- **Setting:** "C64 audio: Mono / Stereo" in the C64 Ultimate card (parameter `c64audio`, default
  Mono).
  - **Stream:** `renderStream` averages L and R onto every output.
  - **Analog out:** while connected, `C64Link` sets Pan Socket 1/2 and Pan UltiSID 1/2
    (category `Audio Mixer`) to `Center`, and only the items that aren't Center already
    (`appkit/MixerPan.*`).
  - **Restore:** the old values go to `sidrestore` under `<host>|mixer` before anything changes.
    They're put back when Stereo is chosen, on disconnect, and on the next connect if a run was
    killed. The change isn't saved to the C64U's flash, so a power cycle also undoes it.
  - **Status:** the C64 card reads "Analog out: SIDs centred (Mono)", or shows the C64U's refusal.
- **Tests** [link]:
  - The stream is centred in Mono and keeps its sides in Stereo.
  - Against the fake C64U: the pans are centred and put back, and pans left by a killed run are
    restored.
- **Real C64U:**
  - During a `link_analog` run, read-only GETs showed the pans at Center; afterwards they were
    back at Left 3 / Right 3.
  - Not done: comparing the two SIDs' levels at the analog out. Input 2 no longer gets the
    C64U's audio (idle −96 dBFS), so the cable has probably moved.

## Guitar neck view (2026-12-17)
- **The limit:** SIDstring hears a pitch, not a string, and most notes can be played in 2–5
  places. The view shows every place, dim, plus one likely place in bright accent (the user
  chose this).
- **`sstr::NeckGuess` (dsp, no JUCE):**
  - Standard tuning, frets 0–15.
  - The likely place minimises |fret − hand| + 0.15 × fret.
  - The hand moves halfway to each fretted note; open strings don't move it. After 2 s with no
    note it goes back to fret 2.
  - Notes below E2 (for example drop D) have no place and aren't shown.
- **Data:** `Heard::guitarNote` is the voicer's note minus the Octave transpose, so Octave
  doesn't move the marker. A bend slides the marker along the string by the cents the tuner
  shows. The last 6 notes fade out over 1 s.
- **Removed from the app (2026-12-17):** the user tried the neck view and didn't like it. The
  card, `NeckView` and the `guitarNote` plumbing are gone. The window is 900 × 668 (the Play
  page without the neck card). `sstr::NeckGuess`, its tests and the report's neck column stay in
  dsp, unused by the app, in case it comes back in another form.
- **On the user's takes** (`sstr-track-report` now prints a neck column):
  - Notes played string by string land on the open strings.
  - The bridge take's riff at 21 s (B2–A3) stays at frets 7–9 across E/A/D, one hand position.
  - The neck take's phrases stay around frets 2–4.
- **Tests:** [dsp] 3 NeckGuess cases.

## Session recorder: dry and wet from live playing (2026-12-17)
- **What it is:** `probes/session.py` records a live session and reports how the C64 followed
  the guitar, for fine tuning.
  - It only listens: it opens the Scarlett's inputs alongside SIDstring (macOS shares an input)
    and never touches the C64U.
  - Input 1 is the guitar (dry). Input 2 is the C64U's analog out (wet). Both share one sample
    clock.
  - Commands: `check` (8 s of levels), `record [--seconds N]` (saves
    `captures/sessions/session-*.wav` plus a `.json` holding SIDstring's saved settings),
    `analyse <wav> [--sens] [--hum]`, `selftest`.
- **The analysis:**
  - **Guitar:** the dry channel goes through SIDstring's own tracker (`sstr-track-report`,
    which now has `--csv`), with the settings saved at recording time.
  - **Picks:** each pick is timed on the dry signal itself. The tracker reports the end of its
    onset hop, which comes later.
  - **C64 notes:** found by spectral flux on the wet channel (1024-point frames every 1 ms, and
    only rises over the loudest of the past 49 ms ending 8 ms back, ±1 bin).
    - A new SID note usually takes over from the last at the same level, often while 1–2 older
      voices are still releasing. So an energy rise or a cancelled period doesn't work; new
      partials do.
    - Comparing each bin with its neighbours keeps bends and vibrato from counting as notes. A
      1024-point FFT keeps low notes (A2) from hiding between partials.
  - **Pitch of each C64 note:** from the spectrum it gained at the onset (harmonic sums). The
    expected note wins if it scores at least ¾ of the best.
  - **Per pick:** latency, the note the SID played, both decay rates (dB/s over the same stretch)
    and pick level against C64 level.
  - **Lists:** extra C64 notes (labelled "probably a bend" when the pitch runs on smoothly), and
    possible picks the tracker didn't hear.
  - **Guitar input:** noise, and how much of the quiet is 50 or 60 Hz hum.
- **Calibration and check (`selftest`):**
  - **Made-up session:** plucks with a pick click, SID-like band-limited squares 12–22 ms later,
    hand-offs as the voicer does them (release and attack in the same instant, 0.25 s release),
    repeated notes, bends and vibrato. Also two skipped picks, one 65 ms late note, one wrong
    note (+7) and one extra note.
  - **Result:** C64 onsets have a median error of −0.1 ms; 90% are within 1.8 ms, the worst
    3.4 ms. The guitar side is within ±0.5 ms.
  - **Things that failed on the way:**
    - Lag-1 flux missed hand-offs.
    - Lag-8 flux without the past-max filter fired on low notes' bin beating (257 detections
      for 72 notes).
    - Period cancellation plus a sinc fractional delay was exact for one note but up to 12 ms
      off with 2+ overlapping voices.
    - A plain YIN on the wet heard release tails (octave and sub-octave errors).
  - **Note:** the synthetic plucks needed a pick click. Without one, SIDstring's onset detector
    rightly ignores a same-level pitch change, as it would a slide.
- **First check:** recording works (4 s, no dropouts). Input 2 read noise −86 dBFS with peaks
  −71 and no notes playing. On the real bridge take the analysis runs in about 2 s per minute
  of audio.

## First live session: what it showed (2026-12-24)
`captures/sessions/session-20261224-142943.wav` (+ `.report.txt`). 3 min, bridge pickup,
Square Lead, Octaves, High, 60 Hz, Dynamics 11, Mono; C64U analog out on Scarlett input 2.
- **Settings check:** the saved settings file said Fifths. It was saved when SIDstring last quit
  (12:34), and the app had been running since 14:22 with Octaves set. The C64 output confirms
  Octaves: the 2× partial is level with the note, and 1.5× (a fifth) is 56 dB down. `record` now
  warns when the app started after the file was saved, and `analyse --set voices=Octaves` corrects
  a session (kept in its .json).
- **Pick contact scoop (the main finding):**
  - Before a new pick, the pick pushes the ringing string for 30–50 ms. Its pitch slides up 2–6
    semitones while its level falls about 20 dB, then the pick lets go and the new note starts.
  - The voicer is not yet waiting (no onset), so it follows that slide as a bend, at full SID
    level.
  - Offline (tracker + voicer over the dry channel, scratch tool): 136 of the 235 notes that follow
    another one have a bend of ≥ 0.5 semitone in the 80 ms before their NoteOn, 94 of them upward.
  - The analyser's "missing" picks are mostly these. The C64 had already bent onto the new note,
    and the fresh voice at the same pitch shows no onset. Its "extras" are these scoops plus
    legato bends (by design).
- **Socket levels:** the C64 notes come in two groups, about −23 dB and −26.6 dB. The C64U's
  Audio Mixer has Vol Socket 2 at +3 dB (not set by SIDstring), most likely the cause.
- **Fading:** the C64 −3 dB/s, the guitar −21 dB/s. By design so far: Square Lead decays to
  sustain 11 and holds until the tracker ends the note.
- **Latency:** median 25 ms. Low E–A strings 41 ms (90% 66), middle 25, high 13. Recognition
  (the tracker's first pitch) is most of it; the rest of the chain is about 8–10 ms.
- **Sharp starts:** 14 notes started about a semitone sharp (the tracker's first pitch, 5–7 ms into
  a hard pick) and bent down to the right pitch.
- **Dynamics 11 %:** the C64 barely follows the picking (0.04 dB per dB).

## Pick-contact scoop fix and Fade with the string (2026-12-24)
- **Scoop fix (`GuitarVoicer`):** a pitch is followed only when the SID would sound right on it.
  - **Steady:** it agrees with the tracker's pitches of the last 2.7 ms, each within 40 st/s
    (+0.08 st jitter), looked at up to 8 ms back. In the session, bends and vibrato move a
    median 7 st/s (90% under 19); a pick's touch 15–75+. A move of more than 1 st from the SID's
    pitch must agree for 5.3 ms: a fretted note stays put, a touched string keeps moving.
  - **Not damped:** the string's last 1.5 periods are not 12 dB below its loudest of the last
    40 ms (4 periods for low notes). When they are, the SID goes back to its pitch at that
    loudest hop. It holds until the level comes back (its reference fading 30 dB/s), or 80 ms
    at most. 6 dB caught slides that lose level (F♯2→E2 at 80.5 s lost 10 dB in 40 ms).
  - **At a pick's onset:** the old note goes back to its pitch at its loudest hop of the last
    60 ms. A low string's touch is gentler: its level falls only 0–8 dB before the pick, while
    the pitch drifts about 0.8 st at ~34 st/s.
- **Measured on the session's dry channel** (scratch tools: tracker + old/new voicer):

  | | Old | New |
  |---|---|---|
  | Time the SID spent off the note before NoteOns | 2773 ms | 985 ms |
  | Scoops > 10 ms | 65 | 26 |
  | ... of ≥ 2 st | 37 | 4 (3 are tracker octave glitches) |
  | Legato landings (hammer-ons, pull-offs, slides), vs old | – | median +5.3 ms, 75% +8 |

  - About 16 of 136 legato landings are never followed: tracker octave glitches, and mutes
    (−22 dB in 15 ms, leaving a faint pitch) the old voicer jumped to at full level.
  - Tried and dropped: a 10 ms wait for big moves (legato +13 ms for little gain), and a 6 dB
    damping threshold.
- **Fade with the string** (Play page, "Fade: Sound / With the string", parameter `fade`,
  default Sound):
  - The voicer sends `Level` events: the string's RMS envelope against its loudest from the
    pick to 30 ms after the NoteOn, 0–127, sent each time it falls by a sustain step. It only
    falls, since a SID envelope can't rise again while gated.
  - The processor sends that as CC 11 (`C64Link::kStringLevelCc`) on the note's channel. The
    link takes it (the engine never sees it) and `SoftDecay::follow` caps that part's sustain.
    The lower of the sound's own decay and the string's level is written.
  - On the session: a held note is at step 7 of 15 after 0.3 s (median) and 6 after 0.6 s. That
    is 12.6 writes a second.
- **Tests:** 46 / 46. New voicer cases: a pick touching the string, a low string's gentle touch,
  a fast bend, vibrato, a hammer-on (< 8 ms), a level-losing slide, a mute, the Level events.
  New SoftDecay and fake-C64U cases cover the cap. The old one-hop 0.5-semitone bend test now
  bends over 120 ms (test frames have real hop times).

## Second live session (2026-12-24, 15:14)
`captures/sessions/session-20261224-151405.wav`. New build (scoop fix, Fade). The user said it
glitched more ("almost gave up") and that "With the string" sounded bad.
- **It ran at Pick sensitivity Low:** loaded at launch from the file saved at 14:44 (the first
  session was High). The tracker at Low finds 246 notes; at High, on the same take, 332. The
  analyser lists 69 picks it probably didn't hear (5 in the first session). The user also
  picked harder (peaks −5.6 dBFS against −14).
- **With Fade on (about 20–80 s, from the C64's fade rate):** re-picks every ~200 ms that Low
  missed show as +8 dB jumps on the guitar while the C64 keeps fading. So the SID gets quieter
  while the user keeps playing. Fade itself steps about −2 dB by 40 ms and −5 to −6 by 0.3 s.
- **Scoop fix on this take** (tracker + voicers offline): time off the note before NoteOns
  1456 → 309 ms at Low, 1808 → 348 ms at High.
  - Legato landings: median +5.3 ms. About 10% late by 70+ ms or never, mostly tracker glitches
    (jumps to ~85, octave jumps). A handful look real (31.9, 34.2, 38.4, 46.8, 72.3, 75.5,
    77.4 s): to check.
- `probes/session.py` now knows the `fade` parameter.

## Third live session (2026-12-24, 18:56): High sensitivity, Fade Sound then With the string
- `captures/sessions/session-20261224-185641` (170 s), analysed with `--set sensitivity=High` (the
  app's saved settings still said Low). Guitar peak −1.5 dBFS, no clipping (no sample above −1 dBFS).
- 266 pitched picks, 238 played. Of the 28 "missing", 15 are a second onset 30–40 ms after a
  played note of the same pitch (pick contact, then the pluck), so about 13 real misses (5%).
  Session 2 at Low: 69 possible picks unheard; this take: 14.
- Latency median 26 ms (low strings 47, middle 25, high 17). Some of the 68 "late" are measured
  from the pick-contact onset of a double onset, so the real figure is lower.
- Fade switched to With the string at about 85 s: the C64 fades −2 to −4 dB/s before (guitar
  −12 to −47) and −19 to −36 dB/s after (guitar −23 to −44), so it tracks the string as designed.
- Old vs new voicer, offline on this guitar take (High): scoops 38 → 12 of 223, time off the note
  before NoteOns 1561 → 400 ms. Cost: mid-note hops > 0.3 st off 0.5% → 1.4%.
- A3 played as A4 four times in the A2/A3 riff (octave error; the analyser's +12 count is 6).
- A few notes came from almost no guitar signal (2.1–2.4 s, 161.8–162.2 s, picks at −42 to −60 dBFS).

## Fourth live session (2026-12-24, 19:02): Mono, Normal, Dynamics 0, Fade Sound
- `captures/sessions/session-20261224-190207` (107 s), analysed with
  `--set sensitivity=Normal --set voices=Mono --set dynamics=0 --set fade=Sound`.
- The report's 39 "missing" notes cluster in repeated low notes (34–48 s, 81–87 s). The voicer did
  send a NoteOn for every one (`evlog`: NoteOns alternate MIDI channels 1 and 2). The C64 played
  them, but the channel 2 notes come out about 3 dB quieter than channel 1 (median −29.1 against
  −26.4 dB, 85 notes each) and with no audible attack after a louder channel 1 note, so the wet
  onset detector misses them. Repeated notes go loud, soft, loud, soft.
- Cause: the C64U Audio Mixer has Vol Socket 1 0 dB, Vol Socket 2 +3 dB (read 19:05, not changed).
  The same split showed in session 1 (−23 / −26.6 dB).
- Normal against High on this guitar take: 174 against 197 NoteOns. Scoops (new voicer, Normal):
  4 of 159, 99 ms off in total (old voicer 27, 579 ms).
- Latency median 25.8 ms; low strings 49 ms.
- 19:10: with the user's OK, Vol Socket 2 set from +3 dB to 0 dB over REST (not saved to flash,
  so a power cycle brings back +3 dB unless it is saved from the C64U's menu).

## Alternating loud/quiet notes in Mono (2026-12-24, 19:14)
- The user hears it on the stream: repeated open-string notes go up and down in volume.
- Measured on the Scarlett's loopback (input 3 = SIDstring's own output, Dry Guitar 0):
  `captures/sessions/session-20261224-191458`. Open E ×15 then open A ×17: the held level
  alternates −23.9 / −29.7 dB, every note, a 5.8 dB step.
- Not the voicer: MIDI channel parity flips against loud/quiet after one stray 70 ms note at 12.85 s,
  so the engine's voice choice (longest released, across both SIDs) decides the chip, and the chip
  decides the level. The fake C64U gets identical writes for both SIDs.
- Fits one chip about 5.8 dB quieter than the other: with Vol Socket 2 at +3 dB (session 4) the
  step was 2.8 dB; at 0 dB (sessions 5, 6) 5.8 dB. So socket 2 is most likely the quieter chip and
  the +3 dB was a partial compensation someone set (the user didn't).
- Octaves hid it: each pick sounds on both chips.
- Input 2 (the C64U's analog out through one input with centred pans) can't separate the chips
  reliably; use the loopback (input 3) for level checks.
- 19:17, Organ (filter off), open E ×13 on the loopback (`session-20261224-191702`): even,
  −22.9 / −23.1 dB, median step 0.3 dB. So the 5.8 dB step comes from the chips' filters (6581
  filters vary a lot between chips), not their volume. Square Lead, Thin Pulse and Flute route
  through the filter with the cutoff fully open (lp 2047, res 0), where it does nothing useful.
- Fix (19:25, the user said do both):
  - `appkit/Sounds.cpp`: Square Lead, Thin Pulse and Flute skip the filter ("off"); their low-pass
    was fully open. Fuzz Saw, Synth Bass and Pluck keep theirs.
  - `sounds::monoOnOneSid`: Mono with a filtered sound gives the voicer one channel, so every pick
    plays on SID 1 (its three voices in turn). Octaves / Fifths / Unison and unfiltered sounds
    still use both SIDs.
  - `C64Link::play`: the engine gave a repeated note the voice still releasing that note
    (`Engine::alloc` reuses a slot with the same note): a re-gate from the sustain level, a weak
    attack. Before a NoteOn, a released slot holding that note gets note 0, so the pick takes the
    voice released longest ago; the engine still mutes it after its release. Found by the new
    one-SID test; it also applied, rarely, to fast repeats with two SIDs.
  - Tests: the setup waits for full volume in $D418's low bits (the mode bits now depend on the
    sound); new tests for the sound list, Mono on one SID with a rested voice each pick, and Square
    Lead with no filter routing on either SID. 49 / 49.
- Check on the C64U, new build (19:28, loopback, `session-20261224-192808`, open E):
  - Fuzz Saw, Mono on SID 1: even, held −28.6 dB, median step 0.1 dB (max 0.3); every pick has
    its attack bump (+1 to +3 dB over the held level).
  - Square Lead, no filter, both SIDs: still alternates −16.4 / −18.6 dB (step 2.2 dB, was 5.8).
    The unfiltered pulse differs a little between the chips too (Organ, tri+pulse, was within
    0.3 dB). Square Lead is also about 8 dB louder than before (the 6581's filter path was
    attenuating it) and about 10 dB louder than Fuzz Saw.
- Follow-up (19:35, the user said do both):
  - Mono plays every sound on SID 1 (`sounds::monoOnOneSid (voiceMode)`), not only the filtered ones.
  - Square Lead, Thin Pulse and Flute run the SID's volume at 5 (−9.5 dB): without the filter path
    they were about 8 dB louder (the path lost 7.5–11 dB on these chips). Estimate; to be checked
    on the loopback against the other sounds.
  - Tests: 48 / 48 (the Mono test runs for Square Lead and Fuzz Saw; the old two-SID Square Lead
    test is gone; the rested-voice test expects the first SID's three voices).
- Check (19:37, loopback, `session-20261224-193706`, Mono, open E ×4 per sound; level 30–120 ms
  after each NoteOn, then 120–300 ms):
  Square Lead −24.5 / −27.3, Fuzz Saw −28.5 / −31.9, Thin Pulse −28.4 / −31.6, Flute −29.7 / −32.5,
  Synth Bass −28.2 / −30.4, Pluck −27.0 / −44 (decays to 0), Organ −24.8 / −29.
  Every sound even note to note (within about 1 dB, no alternation). Square Lead and Organ sit
  about 4 dB above the rest; the other five are within 3 dB of each other.
  - 19:38: Square Lead volume 4, Organ 12 (−1.9 dB each), the user's call after the check. 48 / 48.

## Fifth live session (2026-12-24, 19:43): after the one-chip Mono and volume fixes
- `captures/sessions/session-20261224-194311` (119 s, analog out on input 2). Saved settings say
  Organ, Mono, octave −1, Dynamics 0, Normal, hum Off, Fade Sound; the SID played the guitar's
  own octave (+0 on 133 notes), so the Octave was most likely 0 while playing.
- 175 pitched picks, 145 heard on the C64. Of the 30 "missing", 26 repeat the note before: Organ
  (A0, no decay, sustain 15) restarts on a fresh voice at the same level, so a repeated pick makes
  no level change on the C64 (flat to within 1 dB in 5 ms steps). Real misses: 4. Picks the tracker
  may not have heard: 15.
- Latency median 23.7 ms (middle 23, low strings 52 on 13 notes).

## Harmonics (2026-12-24, 19:50)
- The user: harmonics are easily triggered, adding unexpected high notes.
- In `session-20261224-194311`: some "high notes" were real (B3 and C4 played over a ringing open
  A2: the guitar's spectrum has its fundamental at 248 / 262 Hz). The wrong ones were mid-note jumps
  onto a harmonic of the sounding note: an A2 at 45.0 s whose fundamental sat 12 dB under its 2nd
  and 4th harmonics, read as A3 for 948 ms; note tails read as their 3rd harmonic (+19). Organ, with
  no decay, plays them at full level.
- Fix (`GuitarVoicer`, `onHarmonic`): while a note sounds, a pitch within 0.4 st of 2× to 8× the
  SID's pitch isn't taken as a bend; the SID holds until the next pick. Down to the fundamental is
  still taken, and a new pick plays whatever it hears (a deliberate harmonic too). Not covered: a
  note whose first pitch is already the overtone (the analyser's +12 count, 2 notes in this take).
- Offline (tracker + voicer on the guitar track), time the SID spent on a harmonic above its note:
  19:43 take 1120 → 0 ms, 19:37 sound check 1020 → 0 ms, 19:02 take 575 → 0 ms; 18:56 and 15:14
  takes had none. Scoops and new-note landing unchanged or slightly better. Tests 49 / 49.

## Sixth live session (2026-12-26, 14:26), after the harmonic guard

- **Settings:** Synth Bass, Fifths, Normal, dynamics 0, fade Sound. These are the settings
  SIDstring launched with; the recorder can't see changes made after launch.
- **Harmonics:** none. Offline, the voicer never moved a sounding note onto a harmonic, either
  before or after the guard; this take didn't have the problem.
  - The report's "SID played +7 / +19" lines are the Fifths voice (and its 2nd harmonic)
    reading louder on the analog out than the root, not wrong notes. The voicer's NoteOns all
    match the picks.
  - Five notes went more than 4.5 st above their start. All are picks the tracker didn't hear
    (60.33 A2→E3, 64.03 E2→G3), followed as legato, or the moment before a pick (58.36). None
    is a harmonic.
- **Alternating loud / quiet notes are back in Fifths:** 46 "missing" C64 notes, mostly every
  other pick on repeated notes (F2 at 38–41 s, D3 at 40–41 s). Fifths isn't Mono, so picks go
  to alternate SIDs, and Synth Bass is filtered: socket 2's filter is about 6 dB quieter (see
  "Alternating loud/quiet notes in Mono"). The Mono fix (one SID) doesn't cover Unison /
  Octaves / Fifths.
- **Latency:** median 27 ms; low strings 43.5 ms.

## Matching the two SIDs (2026-12-26, 14:50)
- Measured from the C64U's audio stream (what the user hears), no tracker: the hardware test
  "fixed notes without the tracker" with new SIDSTRING_HW_SOUND / SIDSTRING_HW_VOICES options,
  each sound's notes alternating SID 1 / SID 2, E2 A2 E3 A3 × 8, level 30–120 ms after each onset.
  Script: scratchpad `chips/chips.py`.
- One voice per note (Mono engine mode, channels rotated), socket 1 minus socket 2:
  Fuzz Saw +3.2 dB, Synth Bass +4.6 (+5.1 at A3), Pluck +2.2, Organ −2.8 (volume 12; it was even
  at 15 on 12-24, so the chips' volume steps differ too), Square Lead −0.1, Thin Pulse 0,
  Flute −0.3.
- Hand-set match, built: `sounds::volumeOnSocket` (socket 1 / socket 2 volume per sound, any
  mode but Mono), applied by `C64Link::matchSockets` to each part whose SID is a socket's chip
  alone (`FoundSid::sources`, "socket N"). Fuzz Saw socket 1 at 10, Synth Bass socket 1 at 9,
  Pluck socket 1 at 12, Organ socket 2 at 9. Mono keeps the sounds' own volumes (SID 1 only).
- Check in Octaves (two voices per note, so ±1 dB noisier), before → after:
  Fuzz Saw +3.0 → +1.1, Synth Bass +4.3 → +1.4, Pluck +1.6 → +0.8, Organ −3.7 → −1.5.
  The volume register isn't linear on these chips: 15 → 10 gave about −2 dB, not −3.5.
- Only right for these two chips. The user asked (14:50) whether SIDstring can measure the
  chips itself, for other people's C64Us and for a chip swap.
- 49 / 49.

## Match the SIDs (2026-12-26, 15:20): the chips measured by SIDstring itself
- The user asked for it in place of the hand-set table: other people's chips differ, and so would
  the user's after a chip swap. The hand-set `sounds::volumeOnSocket` is gone.
- Setup, C64 Ultimate card: "Match the SIDs" (Stop while it runs) and a line saying what the match
  does now ("Not matched yet...", "Matched 26 Dec, 15:20. Fuzz Saw, ...: 4.6 dB apart before,
  within 0.3 dB now.", "Matched for other chips", "... has changed since"); its tooltip lists
  each sound.
- How (`appkit/SidMatch.*`, `C64Link::runMatch`, on the link thread):
  - `AudioStreamReceiver::energy()`: sums of the stream's samples as they arrive (before the ring,
    so also when nothing plays it). `sidmatch::levelDb` takes the power without the DC (the 6581's
    output moves with its volume register).
  - Starts the C64U's audio stream for the match if it's off, and stops it afterwards.
  - Engine in poly, velocity off, SoftDecay off; for each sound, A2 and A3 held on one socket's
    part, 0.2 s measured after 0.15 s; the stream's noise floor first (a level under it + 15 dB
    stops the match).
  - `sidmatch::matchSound`: SID 2 to SID 1 (Mono's level), down, or up as far as 15; SID 1 down
    only if SID 2 at 15 is still quieter. Each step measured (the volume register isn't linear),
    then the two again side by side ("after").
  - Saved per C64U (host) in `SIDstring.sid-match` next to the restore file, with the sockets'
    chips (`chipsOf`: "socket 1 (6581), socket 2 (6581)") and each sound's settings
    (`settingsOf`); a match for other chips or a changed sound isn't used.
  - `C64Link::matchSockets` applies it to each part on a socket's chip, in every mode but Mono.
  - Guitar notes are dropped while it runs; a reconnect or quit stops it (the old match stays).
- Tests (53 / 53): the search against modelled chips (v^1.4 volume steps); volumeFor's rules and the
  file; levelDb without DC; the whole match against the fake C64U with a fake stream made from its
  registers (socket 2's filter 4.4 dB quieter, DC with volume): filtered sounds get socket 1 at 9,
  the others their own volume; Fuzz Saw in Fifths puts 9 / 15 in $D418 / $D438, in Mono 15 / 15.
  Hardware: `sidstring-tests "hardware: match the SIDs"` (its own result file).

## Seventh live session (2026-12-26, 15:04): Fifths after Match the SIDs, and "dropped notes"
- `captures/sessions/session-20261226-150451` (108 s, analog out on input 2). Organ (saved
  settings, and the C64 holds its level with no decay), Fifths (the user), sensitivity High.
- Match the SIDs on the C64U (15:00, the app): Synth Bass 5.8 → 0.5 dB, Pluck 4.1 → 0.1,
  Fuzz Saw 4.0 → 0.0, Organ −2.5 → 0.2; Square Lead / Thin Pulse / Flute 0.6 / 0.8 / 0.4
  left as they were (one step would overshoot). SID 1 at 7–8 for the filtered sounds.
- Levels: the C64 holds −24 ± 0.5 dB through alternating picks: no loud / quiet any more.
- The user hears more dropped notes lately. What the take shows:
  - The voicer (offline, High) sent a NoteOn for each of 220 picks, none mid-note.
  - On the C64, by pitch (autocorrelation on the analog out, 50–150 ms after each NoteOn):
    124 of 138 note changes play the new note; the other 14 are unclear readings of root + fifth,
    not clear drops. The analyser's 153 "missing" are Organ: no level onset to find.
  - 74 of the 220 picks repeat the note before. Organ (A0, sustain 15, no decay) on a fresh voice
    at the same level, and since the match both SIDs at the same level: a repeated pick makes no
    sound of its own (flat to ±0.5 dB at the C64). Before the match the chips' difference made each
    repeat audible by accident. Most likely what the user hears as dropped notes.
  - 13 possible picks the tracker didn't hear (6 %; session 3 had 5 %), 6 of them at 45–51 s,
    where the guitar input clipped (1050 clipped samples at 40–50 s, 2501 in all; peak 0 dBFS,
    earlier takes −2.5 to −8).
  - The harmonic guard changed the played note at 4 moments, 253 ms in all.
- 15:20, the user said yes: Organ gets an accent, decay 11 to sustain 11 (SoftDecay: 15 → 11,
  −2.7 dB, in 0.195 s; decay 9 took 65 ms, more a click). Its held level is 2.7 dB lower than
  before. The match stays valid (`settingsOf` has no envelope). 53 / 53.

## Eighth live session (2026-12-26, 15:15): Organ's accent, lower guitar gain
- `captures/sessions/session-20261226-151512` (33 s, analog out on input 2). Saved settings:
  Organ, Octaves, octave −1, Normal (as launched at 15:13).
- Guitar peak −12.2 dBFS (was 0 with clipping), noise −85.9.
- 76 pitched picks, 75 heard on the C64. 49 repeat the note before, and 48 of them now show at the
  C64 (the accent: C64 median −10 dB/s); in the take before, Organ's repeats made no sound.
- 2 possible picks the tracker didn't hear (2.6 %; 6 % in the clipped take).
- Latency median 27.3 ms; low strings 41 ms.

## SIDstring's tracker against aubio, refereed by Basic Pitch (2026-12-26, 16:30)
- The user asked whether existing guitar-to-MIDI libraries were worth testing against SIDstring's
  tracker; Claude recommended aubio (live, monophonic: same job) and Basic Pitch (offline,
  polyphonic) as an independent referee, and skipping Essentia and the Linux polyphonic detector.
  The user said yes.
- Setup: `.venv-compare/` (Python 3.12; ignored by git). aubio 0.4.9 built from source with
  `CFLAGS=-Wno-error=incompatible-function-pointer-types` (numpy 2 + new clang). Basic Pitch 0.4.0
  installed `--no-deps` on onnxruntime (its declared TensorFlow has no Python 3.12 macOS build),
  plus `setuptools<81` for resampy. The harness is `probes/compare/compare.py` (run it with `.venv-compare/bin/python`; takes
  and cached results go in `captures/compare/`), with `sstr-notes` (`dsp/tests/notes.cpp`) for
  SIDstring's side.
- Material: the guitar channel of the 13 session takes, `captures/DI for sidstring.wav` and the
  user's DAW takes 2 and 3: 22.9 min.
- Referee: Basic Pitch notes grouped into picks (starts within 50 ms), kept where a note has
  confidence ≥ 0.5 and the guitar's level rises ≥ 6 dB; time = where the rise starts. 2383 picks
  (703 note starts left out: overtones, ringing strings). Still counts some strums twice and some
  legato notes, so "caught" understates everyone (the latest take: SIDstring 75 of 80).
- Notes (pick → note played; delay from the attack's start):
  - SIDstring as recorded: caught 72.6 %, extra 193, delay median 11.1 ms (90 % 17.7), right note
    94.7 %, octave off 0.3 %. Low / Normal / High: caught 65.5 / 71.1 / 77.2 %, extra 118 / 152 / 342.
  - aubio notes at its own sizes (window 512, hop 256): caught 57.7 %, extra 520, delay 41 ms,
    right note 80 %. At hop 64 it names the previous note (its 6-reading median lags).
  - aubio parts (its best pick detector, tuned here, + yinfft, the note once 3 hops agree): caught
    66 %, extra 384, delay 9.9 ms, right note 70.5 %.
- Pick detection alone (when it fired; 30 ms early allowed): aubio HFC (threshold 0.25, tuned on
  these takes) F1 0.768, caught 70.2 %, extra 301; aubio MKL and energy close behind. SIDstring's
  onsets F1 0.70 (Normal: caught 65.8 %, extra 536; High 0.72). SIDstring's fire about 5 ms earlier.
- Overlap (picks caught by SIDstring's notes vs aubio HFC): both 1519, SIDstring only 227, aubio
  only 165, neither 472. The session analyses' own "possible picks the tracker didn't hear"
  (137): aubio HFC fired at 91 of them. The aubio-only picks aren't fast repeats (median 262 ms
  after the pick before).
- Conclusions: SIDstring's pitch path and voicer are clearly better than aubio's (right note 95 %
  vs 70-80 %, at the same or lower delay): nothing to take there. aubio's HFC pick detection with
  its adaptive peak picking catches about two thirds of the picks SIDstring is known to miss,
  probably re-picks and picks on another string while one rings (SIDstring's detector wants a 6×
  jump over a slow average). Worth trying in SIDstring's own OnsetDetector as a second view,
  judged on this harness (more caught without more extra notes). aubio's threshold was tuned on
  these same takes, so the real gain will be smaller.

## aubio's HFC pick detector inside OnsetDetector (2026-12-26, 17:30)
- The user said yes to trying it. `OnsetDetector` now runs a second check beside the energy jump:
  aubio's HFC detector rebuilt from the aubio 0.4.9 source. It takes a 1024-sample Hann window
  every hop (64 samples), computes HFC = Σ (k+1)·log(1+|X_k|), and applies aubio's peak picker:
  the last 7 values filtered forward and back with aubio's biquad, minus their median, minus
  threshold × their mean. A local peak above zero counts, unless the hop is under −70 dB. The
  energy detector's own noise gate (`overNoise`) still applies, so the check adds nothing in
  silence or hum. The 50 ms hold is shared, so the two checks can't both fire for one pick.
- Thresholds by sensitivity: Low 0.4, Normal 0.25, High 0.4. `Settings::hfcThreshold` overrides
  them (0 turns the check off). They were chosen on the same 22.9 min the comparison uses, so the
  gain on new playing will be somewhat smaller.
- Sweep (`compare.py --quick`, the Basic Pitch referee, 2383 picks):

  | Sensitivity | HFC | Caught | Extra | F1 |
  |---|---|---|---|---|
  | Low | off | 65.5 % | 118 | 0.768 |
  | Low | 0.4 | 73.6 % | 155 | 0.818 |
  | Normal | off | 71.1 % | 152 | 0.801 |
  | Normal | 0.25 | 77.5 % | 215 | 0.831 |
  | High | off | 77.2 % | 342 | 0.806 |
  | High | 0.4 | 78.9 % | 380 | 0.810 |
  | as recorded | off | 72.6 % | 193 | 0.804 |
  | as recorded | default | 77.6 % | 232 | 0.829 |

  - Missed picks drop from 652 to 533 (18 % fewer).
  - Right notes stay at 94.6 %. The delay median goes from 11.1 to 11.3 ms and the 90th
    percentile from 17.7 to 19.2 ms: the HFC check fires later in the attack than the energy
    jump.
  - High gains little: its 4× energy ratio already catches most of what HFC finds. Lower
    thresholds there only add extras (0.15: F1 0.802), hence 0.4.
- Many of the "extra" notes are probably real. Of the 65 the check adds at Normal, 97 % sit on a
  level rise of more than 6 dB (median 22 dB), and 22 repeat the note before within a second.
  The referee leaves out 703 note starts, so it is the likelier of the two to be wrong there.
- Synthetic re-picks (Karplus-Strong at any level, clipped, or damped by the pick first) are all
  caught by the energy jump alone, so the unit test uses the DI take instead:
  - "the HFC check finds the DI take's re-picks the energy jump misses" (`[dsp][di]`, skipped
    without the take).
  - It checks five picks the referee hears that only the HFC check finds.
  - On that take the check adds 7 onsets (66 → 73): those 5 and 2 more.
- Tests: 54 / 54.
- Not yet tried live. The next session's analysis should show whether "dropped notes" fall
  (sessions 7 and 8 missed 6 % and 2.6 %).

## Ninth live session (2026-12-26, 16:13): the HFC check live
- `captures/sessions/session-20261226-161304` (72 s, analog out on input 2). Organ, Fifths,
  Normal (the user; the saved settings were out of date). The app was the 15:54 build, with the
  HFC check.
- Guitar peak −10 dBFS, no clipping; 60 Hz hum in the quiet parts, hum filter off.
- 156 picks with a pitch, 148 heard on the C64. Possible picks the tracker didn't hear: 0
  (sessions 7 and 8: 13 = 6 % and 2 = 2.6 %).
- The HFC check's share: the same take through `sstr-notes` gives 139 notes with the check off
  and 156 with it. 18 notes come only from the check, 1 goes (the same pick, 40 ms later). 17 of
  the 18 play on the C64, 15 of them on the guitar's note. They are picks in fast runs, 0.2–0.4 s
  apart, around 30–50 s: the ones the energy jump misses.
- The 8 picks with no C64 note are all quick repeats of the note before (0.15–0.23 s after it),
  inside Organ's 0.195 s accent, so the level hardly rises at the C64. Not tracker drops.
- Latency: median 26.6 ms (session 8: 27.3), low strings 49 ms on 19 notes; 31 of 148 late.
- Notes: in Fifths the analog out carries root and fifth, so the analyser often names the fifth
  (+7, +19, +31: 28 notes); with those and its octave readings, 131 of 148 match.

## Evening out the sounds (2026-12-26, 16:20-16:55)
- The user: Organ's accent shorter, and Synth Bass sounds very quiet next to the other sounds.
- Organ's accent: decay 11 (15 to 11 in 165 ms) became decay 10 (104 ms). In session 9 the fast
  repeats came 150-230 ms apart, still inside the accent. Decay 9 (52 ms) had sounded like a click.
- `probes/loudness.py` plays seven notes (E2-A4) of every sound, each on both SIDs, through the
  hidden test "fixed notes without the tracker" (SIDstring quit). It records the stream and the
  analog out together and gives the K-weighted (LUFS weighting) level over each note's first
  0.3 s.
  - The stream and the analog out agree within 0.1 dB.
  - The plugin tests always use their own empty match file. `SIDSTRING_HW_MATCH` gives the test
    a copy of the user's, so the notes play at the match's volumes.
  - Notes are found by fitting the whole grid of notes, scored note by note in dB: the connect
    thump fooled a first-onset search. The spacing is in 256-sample blocks (944 ms, not 950).
- As the user had it (Fifths, the 15:00 match), against Flute: Organ +4.8 dB, Square Lead +3.2,
  Thin Pulse +1.6, Fuzz Saw -2.3, Synth Bass -5.5, Pluck -6.4. Synth Bass was capped there:
  SID 2 at 15 already, SID 1 down at 7 to match it.
- The user chose: Match the SIDs evens the sounds out too, for any chips, and Synth Bass and
  Pluck may get a slightly brighter tone.
- On SID 2 at 15, the chip that limits them:

  | Change | Synth Bass | Pluck |
  |---|---|---|
  | Cutoff 650 → 800 / 950 (Pluck 1200 → 1450 / 1700) | +0.2 / +0.3 dB | −0.2 / +0.5 dB |
  | Resonance 10 → 15 (Pluck 6 → 12) | +1.0 dB | −0.1 dB |
  | lp → lp+bp | +1.9 dB | −0.4 dB |

  Synth Bass is now lp+bp. Pluck keeps its filter.
- Match the SIDs now levels (`sidmatch::levelSounds`):
  - Each sound on each socket at 15, K-weighted, a note held at full level, less what the
    sound's envelope takes off over the first 0.3 s (`sounds::pickDb`).
  - Target: the least of those, each sound on its quieter socket, among the sounds that hold a
    level. Pluck (sustain 0) doesn't set it; it comes as close as it can, with its two SIDs alike.
  - Each socket's volume closest to the target: a linear first guess, then measured steps.
    Where the two sockets end more than 0.5 dB apart (a step is up to 3.5 dB at volumes 2-4), one
    step on either side is tried. The two SIDs sounding alike counts twice as much as the level.
  - Mono uses socket 1's volumes. A match saved before this (no `levelled`) keeps the old
    behaviour: its own volume in Mono.
  - The stream receiver keeps K-weighted sums (`KWeight.h`).
  - About 48 s on the C64U.
- On the C64U (the hardware test, into the tests' own file; then `loudness.py --match`):
  - The match: volumes Square Lead 2/2, Fuzz Saw 7/10, Thin Pulse 3/3, Flute 4/4, Synth Bass
    8/15, Pluck 8/15, Organ 5/4. The SIDs within 0.9 dB; the sounds within 1.6 dB by its own
    measure; Pluck 3.3 dB under.
  - Measured afterwards (Fifths, analog, against the median): Square Lead 0.0, Fuzz Saw −0.6,
    Thin Pulse 0.0, Flute +1.0, Synth Bass −0.7, Organ +1.0, Pluck −3.3. That is 1.7 dB from
    loudest to quietest among the sounds that hold, against 11 dB before. Mono: −0.4 to +1.0.
  - Against the user's setup before: Synth Bass +2.0 dB, Pluck +0.1, Fuzz Saw −1.2, Flute −1.9,
    Thin Pulse −4.5, Square Lead −6.0, Organ −6.7. The loud sounds came down to the bass.
  - Seen, not fixed: in Fifths, Thin Pulse's low notes are 3-4 dB apart between the SIDs (it was
    so before too). The match measures one voice per note, and Fifths plays two per SID.
- Tests: 54 / 54 (match tests rewritten for the levelling).
- 17:05, the user: in Fifths, every other Synth Bass note had some distortion. That was SID 2,
  the chip the app plays only outside Mono. Its filter lets through far more above 3 kHz than
  SID 1's (−24 against −48 dB of the total on low-pass), and lp+bp raised that to −17. Synth Bass
  is back on low-pass. The match has to be run again: Synth Bass changed, and it sets the target,
  so the others come down another ~1.9 dB.

## Play on (2026-12-26, 17:10-17:35)
- `captures/sessions/session-20261226-171100` (38 s): Synth Bass, Fifths, the user picking
  F#2, G#2, B2, C#3 over and over (after the match with Synth Bass back on low-pass). With the
  two SIDs taking turns, F#2 and B2 always played on SID 1 and G#2 and C#3 on SID 2.
  - Level even, as matched: every note −31 to −35 dB at the C64. Pitch steady on both (2-6 cents).
  - Tone: SID 1's notes −42 to −50 dB of their energy above 3 kHz, SID 2's −21 to −28: SID 2's
    filter is much brighter.
  - The note the user called distorted (the last, F#2) was on SID 1. It wobbles at about 7 Hz in
    level and pitch as it dies away, while the string had almost stopped. SID 1's E3 and A3 in
    the run also wobble about 3 dB in level (SID 2's under 1 dB). Which chip the user hears as
    distorted wasn't settled by the numbers. Either way the alternation is what is awkward.
- The user asked to play one chip at a time; Claude proposed "Play on: SID 1 / SID 2 / Both",
  the user said yes.
  - The `playon` parameter (default SID 1). The voicer gets one channel unless it is Both (and
    not Mono, which stays on one SID); `send()` adds 1 to the channel for SID 2. A switch first
    releases the sounding note, on the SID it started on.
  - One SID suffices: Fifths and Octaves take two of its three voices per note, Unison all three.
    The two-SID rotation was for the 6581's ADSR delay, which attack = decay = release (every
    sound since 2026-12-16) never triggers; Mono has played on one SID since.
  - Play page: Play on and Octave share a row (the card's hints keep their room).
  - Test: Mono and Fifths on SID 1, SID 2 and Both, and a switch mid-note. 55 / 55.
  - Not yet tried on the C64U: whether Fifths on one SID re-gates late, which the next session's
    latency would show.
  - The user: with 24 / 30 voices (UltiSIDs) Play on changes nothing. `LinkStatus::realChips`
    (SID 1 or SID 2 is a socket's chip) now dims it there, labelled "Play on: real SIDs only".
    Test against the fake C64U with UltiSIDs mapped. 56 / 56.

## Windows port (2026-12-26)

The user asked for a Windows port, since SIDwire has one.

**Build:** the same code builds with MSVC (VS 2022 Build Tools, on the Windows 11 test PC that
SIDwire uses). Three fixes were needed:
- `M_PI` needs `_USE_MATH_DEFINES` (set for MSVC in the top-level CMakeLists.txt).
- In the tests, `near` is a macro in Windows' headers, and `clock_gettime(CLOCK_MONOTONIC_RAW)`
  is POSIX only (now `monoSeconds()`, the steady clock on Windows).
- In the probes, `fcntl` and `time.CLOCK_MONOTONIC_RAW` don't exist on Windows. The recorder
  now runs there; the probes that drive the C64U stay macOS only.

All 56 tests pass on the PC. Two skip, because the DI take isn't in the repo.

**ASIO:** the user chose ASIO plus Windows Audio for the standalone app.
- Steinberg's ASIO SDK has had a GPLv3 option since October 2025 (the licence files in the SDK
  zip say so), and GPLv3 can be combined with SIDstring's AGPLv3.
- Configuring on Windows downloads ASIO SDK 2.3.5 from download.steinberg.net and checks its
  SHA-256. It is never kept in the repo. JUCE_ASIO=1 is set for the plugin target.
- Using the name "ASIO" is allowed under the GPLv3 option, with the attribution "ASIO is a
  registered trademark of Steinberg Media Technologies GmbH" (README, the Windows read-me).

**Live session on the PC** (Scarlett 2i2, Focusrite USB ASIO driver, recorded on the PC with
`session.py record --device <WASAPI input> --stop-file`):
- First take: the app's starting audio setup. The user found it hard to play: pick → C64 had a
  median of 138 ms, 90% within 148 ms. The delay was steady, so it came from the audio
  buffering, not the network or the tracker.
- Second take, after the user picked ASIO, Focusrite USB ASIO, 128 samples:
  - pick → C64 median 29 ms, 90% 66 ms (the Mac session the same day: 31 and 59 ms);
  - 81 of 89 picks played, 2 cents median error.
  - The 30 "extra" C64 notes were same-note level wobbles ("probably a bend A2->A2"), the
    analyser's usual artefact.
- So the first run on Windows now picks ASIO by itself (`pickAsioOnFirstRun` in
  StandaloneApp.cpp):
  - The driver tried first is the one whose name shares a word with a Windows Audio input
    (Focusrite for "Analogue 1 + 2 (Focusrite USB Audio)").
  - Drivers whose hardware isn't there fail to open, and the next is tried. Realtek and
    ASIO4ALL are skipped.
  - The buffer is 128 samples, and the choice is saved at once.
  - It only happens with no saved audio setup. `SIDSTRING_FIRST_RUN_TEST=1` runs it from
    Windows Audio without saving anything.
  - On the test PC it picked Focusrite USB ASIO, over Focusrite Thunderbolt (no hardware), the
    Ableton and Valeton drivers, and Realtek.

**Installer:** Inno Setup, adapted from SIDwire's (`tools/windows/sidstring.iss`, a new AppId):
- the app and the VST3;
- a firewall rule for UDP, since Match the SIDs needs the audio stream. The user's first
  match on the PC worked.

`tools/make_release_windows.ps1` builds the installer, and `.github/workflows/windows.yml`
builds and tests on every push and attaches the installer to a `v*` release.
