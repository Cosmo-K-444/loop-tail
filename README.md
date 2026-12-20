# Loop+Tail

A looper plus delay plus reverb effect, built for several platforms from one shared engine.

- Records for a set number of seconds, loops the recording a set number of times, then ends with a delay tail and/or reverb tail fading to silence.
- Autodetect start, always on. New notes layer over running gestures.
- Six reverb types: Room, Hall, Plate, Spring, Cloud, Shimmer.
- Four delay characters: Tape, Clean, Analog, Pitch.
- 8 presets, fixed MIDI control numbers.

Platforms:

- LIVTRA Resona Box
- Akai MPC standalone, including MPC Sample as Knob FX
- VST3, Windows and Mac
- Valeton GP-50, research item until a route is proven

Status: design complete, not yet built.

- Full design: [docs/DESIGN.md](docs/DESIGN.md)
- Repository structure and workflow: [docs/PLATFORMS.md](docs/PLATFORMS.md)
- Prior art check: [docs/PRIOR-ART.md](docs/PRIOR-ART.md)

- TLMan preset manager, Windows and Mac, with MCP: [tools/tlman/README.md](tools/tlman/README.md)

Licence: GPL-3.0. See [LICENSE](LICENSE).
