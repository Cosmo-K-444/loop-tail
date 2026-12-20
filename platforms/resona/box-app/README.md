# Loop+Tail Box App

Companion Box App for the Loop+Tail module. Four pages: LOOP, DELAY, REVERB, PRESET. The App drives the Box preset chain: knobs write to the playing preset, and the PRESET page loads and saves Box slots 1 to 50, warning before overwriting a used slot. Fixed MIDI CC map CC20 to CC32 in parameter order, program change 0 to 49 loads Box slots 1 to 50, current values remembered in the App store. If the playing preset is not the Loop+Tail module, the screen says so and knobs do not write into another effect.

Version 0.2.9, with sound module 0.2.6. Meter bars show output level on the left edge and input level on the right edge on every page, red near the top, using the platform meter levels. The sound engine ending fades to true silence, layer level adjusts automatically with a safety margin before the limiter, and reverb type changes fade out and back in without clearing reverb memory in the audio path.

Status: built, not installed.
