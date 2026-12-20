# Resona

LIVTRA Resona Box wrapper: sound module around the shared core, running inside the factory app. Module only for the first version; a Box App is a future expansion.

- `resona.project.json` — module project, id `org.looptail.resona`, version 0.1.0.
- `src/main.cpp` — module glue, one PSRAM pool buffer (16 seconds mono, 16-bit compact storage).
- `src/params.h` — the twelve parameters in design order; pitch direction folds into the delay character choice.
- `src/ui.cpp` — three pages LOOP / DELAY / REVERB, status line with layers active and maximum.
- `src/engine_glue.cpp` — compiles the shared core from `../../core`.

Status: wrapper written; build and hardware check pending.
