# core

The Loop+Tail engine in plain C++17, no platform code, no allocation after init. The caller owns the recording pool buffer.

- `include/loop_tail/engine.h` — parameters with design defaults, reverb tail ranges, engine interface.
- `src/engine.cpp` — detector with pre-buffer, layered gestures over one shared pool, dynamic layer count, oldest-layer early fade, shared delay with four characters, shared reverb with six types, parallel timed tails.

Status: built and host-tested. See `tests/`.
