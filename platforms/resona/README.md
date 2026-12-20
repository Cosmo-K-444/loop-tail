# Resona

LIVTRA Resona Box wrapper: sound module plus Box App around the shared core.

- `resona.project.json` — module project, id `org.looptail.resona`, version 0.3.0.
- `src/main.cpp` — module glue, one PSRAM pool buffer (16 seconds mono, 16-bit compact storage), dry passthrough if buffers are unavailable.
- `src/params.h` — the twelve module parameters. Extra TUNE and FADE strength knobs fold into stored values; see `src/fold.h`.
- `src/fold.h` — exact packing for folded values, with old-preset defaults.
- `src/ui.cpp` — standalone module screen, three pages LOOP / DELAY / REVERB, status line with layers active and maximum. Folded controls show base choices only.
- `box-app/` — Box App with LOOP, DELAY, REVERB, TUNE, FADE and PRESET pages.
- `src/engine_glue.cpp` — compiles the shared core from `../../core`.

Status: version 0.3.0 built in staging, not installed.
