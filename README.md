# SIDstring (working name)

Play the SID chips in a Commodore 64 Ultimate from an electric guitar: a sibling of
[SIDwire](https://github.com/dantaipan/sidwire). Work in progress, see PLAN.md and NOTES.md.

```sh
git clone --recursive <this repo>
python3.12 -m venv .venv && .venv/bin/pip install numpy scipy requests
.venv/bin/python probes/pitch_probe.py            # synthetic plucks, or a DI WAV
.venv/bin/python probes/sustain_probe.py          # hardware: SID sustain behaviour
.venv/bin/python probes/stream_probe.py           # hardware: DMA sample-stream timing
```

## Build (plugin + standalone app)

```sh
cmake --preset release && cmake --build --preset release   # also installs the AU/VST3 in ~/Library
ctest --preset release
open build/release/plugin/SidString_artefacts/Release/Standalone/SIDstring.app
```
