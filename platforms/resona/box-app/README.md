# Loop+Tail Box App

Companion Box App for the Loop+Tail module. Six pages: LOOP, DELAY, REVERB, TUNE, FADE, PRESET.

- The App drives the Box preset chain: knobs write to the playing preset, and the PRESET page loads and saves Box slots 1 to 50, warning before overwriting a used slot.
- SELECTOR turn moves selection, click changes page. CUSTOMIZE turn changes value, click jumps to the next control, long-press resets the control. On PRESET, CUSTOMIZE click loads and long-press saves.
- TUNE page: ROOM, HALL, PLATE, SPRING, CLOUD and SHIMMER wet levels plus SPRING and ANALOG boosts, 0 to 200 percent in 5 percent steps.
- FADE page: DECAY, BUILD, EDGE UP and EDGE DOWN strengths, 0 to 100 percent in 5 percent steps, plus TAIL CURVE FRONT, EVEN or BACK. Default is EVEN; old presets decode BACK.
- The module parameter limit is twelve, so TUNE and FADE strength values fold into existing stored values. Box presets save them. Old presets decode with default tuning and default FADE strengths. The standalone module screen shows base choices only; editing a folded control there resets that group to defaults.
- Fixed MIDI CC map CC20 upward in parameter order. Existing CC numbers are unchanged; TUNE and FADE knobs take CC33 to CC44, TAIL CURVE takes CC45. Program change 0 to 49 loads Box slots 1 to 50.
- Current values are remembered in the App store and carried across updates. Settings reset only if the store is corrupt, with a plain-words message.
- If the playing preset is not the Loop+Tail module, the screen warns in plain words and knobs keep working. Refusals show plain-words reasons. A failed preset load leaves the current preset playing.
- Meter bars show output level on the left edge and input level on the right edge on every page. The top output segment turns red on the exact limiter-hit flag from the module, held briefly.

Version 0.3.1, with sound module 0.3.1. Delay and reverb toggles store plain 0/1 values; SPRING and ANALOG boosts fold into the DELAY TIME stored value, so presets save them and old presets decode with default boosts. Loops and wet play at 100 percent with a gentle automatic layer level and a 95 percent limiter ceiling. Reverb type changes apply at once with bounded stored values. Delay and reverb toggles fade wet off and on over 50 milliseconds. LOOP COUNT 0 records with no repeat playback and the tail still plays; LOOP COUNT 1 plays once, then the tail.

Status: built, not installed.
