# Platforms, repository structure and workflow

Adopted 20 December 2026. One repository, one shared engine, one release version across all platforms.

## Platforms

1. **LIVTRA Resona Box.** Route proven: a sound module inside the factory app, mono 48 kHz. Module only for the first version; a Box App is a future expansion. The design was shaped for this platform first.
2. **Akai MPC standalone.** Official route: the inMusic MPC Plugin SDK (MIT licence) builds effect plugins for standalone MPCs. Effects also run on the MPC Sample as Knob FX, with six knob parameters.
3. **VST3, Windows and Mac.** JUCE wrapper around the shared core.
4. **Valeton GP-50.** Research item. The GP-50 is an enhanced GP-5: 44.1 kHz, stereo output, TRS MIDI in and thru, dual footswitch. No open firmware or plugin route is known yet. Code starts only if a route is proven. The item stays named here until then; it is not silently dropped and no date is promised.

## Repository structure

- `core/` — the Loop+Tail engine in plain C++17 with no platform code: layers, recording pool, delay characters, six reverb types, presets, parameter definitions. Mono inside; the platform sets the sample rate. Written once, used by every platform.
- `platforms/resona/` — sound module wrapping the core. Box App wrapper joins it as a future expansion.
- `platforms/mpc/` — MPC Plugin SDK wrapper, including the six-parameter Knob FX mapping for MPC Sample.
- `platforms/vst3/` — JUCE wrapper, Windows and Mac.
- `platforms/gp50/` — research notes first; code only if a route opens.
- `docs/` — the design, this document, the prior art check, and one page per platform as each platform starts: build steps, install steps, known limits.
- `tests/` — core tests that run on a computer: layer timing, tail lengths, pool behaviour, preset save and load. Every platform inherits the same proven engine.

One preset format lives in the core, so a preset made on one platform means the same numbers on the others.

## Workflow

1. **Core first, one platform at a time.** Build and prove the core with computer tests, then Resona. MPC and VST3 follow in the order decided for the project.
2. **One version number for the whole project.** A release tags the repository once, for example v0.1.0, and every platform build from that tag carries the same number. No platform drifts ahead silently.
3. **GitHub Releases hold the downloads.** Each release attaches one clearly named file per platform: Resona pack, MPC plugin zip, VST3 Windows, VST3 Mac. Users pick their platform; nobody builds from source unless they want to.
4. **Review branch, then main.** Work happens on a review branch, is built and tested there, and merges into main only on explicit instruction.
5. **Platform differences stay in the wrappers.** Knob counts, screens, stereo handling and MIDI details differ per platform and live under `platforms/`. The sound itself never forks. If a platform cannot do something, that limit is written in its docs page, plainly.
6. **GP-50 stays a named research item** until a route is proven.
