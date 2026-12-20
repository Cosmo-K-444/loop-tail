# Delay fault: one repeat at LOOP 0

Repo: `E:\antigravity\loop-tail`, branch `core-engine`. Work there.

Find the root cause in code. Smallest fix. Add or update tests.

## Fault

- Version 0.3.1 on Resona Box, slot 48.
- Settings: LOOP COUNT 0, DELAY TIME 200 ms, TAIL 2000 ms, DELAY on (screen).
- Heard: one softer repeat only.
- Expected: repeats every 200 ms, each quieter, fading over about 2 s.
- Computer model with same settings repeats correctly, level roughly halving each repeat.

## Known

- Under 0.3.0, saved slot 45 held LOOP 0, DELAY TIME 200, TAIL 2000 correctly, but DELAY toggle saved as 0 (off). Boosts were folded into the toggle value then.
- 0.3.1: DELAY toggle is plain 0/1, SPRING/ANALOG boosts fold into the DELAY TIME stored value. Still one repeat on hardware.
- Other folded controls: REC MODE (stepped), DELAY CHAR (choice), OCTAVE (stepped), REVERB TYPE (choice). Check whether platform handling of stepped/choice/toggle parameters changes folded values between Box App write, module `apply_param`, and preset save.

## Files

- `core/src/engine.cpp` — `processDelay`, `precomputeGains`, `setParams`
- `platforms/resona/src/main.cpp` — `apply_param`
- `platforms/resona/src/params.h` — parameter ranges and extensions
- `platforms/resona/src/fold.h` — folding encode/decode
- `platforms/resona/box-app/src/app.cpp` — `module_value`, `sync_all_dsp`, readback

## Deliver

- Root cause, with file and line references.
- Smallest code change that fixes it.
- Test covering the fault path.
- Note any folded control with the same problem.
