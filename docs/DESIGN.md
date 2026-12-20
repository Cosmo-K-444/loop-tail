# Loop+Tail — Design Document

Status:

- Design complete. All 14 walkthrough decisions locked by Kramer, 20 Dec 2026.
- Design only. Nothing is built. Building needs Kramer's literal "go ahead".
- A simpler looper plus delay plus reverb pedal on the LIVTRA Resona Box.
- Separate from GoodMood. GoodMood stays paused and untouched.
- Name: **Loop+Tail**, Kramer's choice.

## The idea, in Kramer's words

- Reference: Lowtide LOOP+TAIL mode.
- Kramer: "looper records for x seconds (set via knob), and loops x times (set via knob), once loop finishes, delay for x (knob) ms and/or reverb for x (knob) ms and fades to silence".
- One finite gesture per layer: record, loop a set number of times, delay and/or reverb tail, fade to silence.
- Not an infinite looper. Every gesture ends by itself.
- Defaults guidance, Kramer: defaults mimic guitar pedals, not too ambient-like.

## How one layer plays out

1. Autodetect is always on, no arming. A note crossing the threshold starts a cycle by itself, attack included via a tiny rolling pre-buffer.
2. Recording runs for the set seconds, or until the phrase ends in auto mode.
3. The recording loops the set number of times, equal level each time.
4. Loops end. The layer feeds the shared delay and the shared reverb in parallel, each fading on its own tail knob. The longer tail sets the total ending.
5. Silence. The layer is done.
6. Live dry sound passes through underneath the whole time. The fade applies to the layer only.
7. A new note at any point starts a new layer over the running ones. Gestures stack.
8. If the memory pool is full, the oldest cycle fades out early to make room. The pedal never refuses a new note.
9. After a cycle, the detector waits for input to fall below the threshold before it can trigger again, so a ringing tail cannot retrigger itself.

## Controls

Thirteen control items across four screen pages. Status line on every page: layers active now, current maximum layers. SELECTOR click turns the page, SELECTOR turn picks a control, CUSTOMIZE turn changes it.

LOOP page:

1. RECORD TIME — 0.5 to 8.0 seconds, default 2.0. Fixed length, or maximum cap in auto mode.
2. RECORD MODE — fixed or auto phrase length.
   - Fixed: knob sets exact seconds.
   - Auto: recording stops when level falls below threshold for a short gap; knob is the cap.
3. LOOP COUNT — 1 to 16 times, default 4. No endless setting.
4. THRESHOLD — minus 60 to minus 6 dB, default minus 36. Loudness line a note must cross to start a layer; also ends auto-mode phrases.
5. LOOP LEVEL — 0 to 100 percent, default 80. Loop and tail loudness against live playing. Live dry never changed.

DELAY page:

6. DELAY TIME — 20 to 1,000 ms, default 50. Gap between repeats.
7. DELAY TAIL — 0 to 3,000 ms, default 200. Total delay ending length. Zero is off.
8. DELAY toggle — on/off, settings remembered.
9. DELAY CHARACTER — selector, four options. Default TAPE.
   - TAPE: repeats darken each time.
   - CLEAN: repeats identical, only quieter as the tail fades.
   - ANALOG: darker, slight pitch wobble.
   - PITCH: repeats shift pitch in GoodMood Clock steps, pitch and speed together. Each repeat steps one step further. Direction up/down selectable, active only in PITCH position.

REVERB page:

10. REVERB TYPE — selector, six types, BigSky-style. Start type: Hall.
    - Room: small, close, short reflections.
    - Hall: warm, spacious, everyday default.
    - Plate: bright, smooth, studio-style.
    - Spring: amp-tank boing and drip.
    - Cloud: slow, diffuse ambient wash.
    - Shimmer: wash with octave-up glow.
    - Type ideas and behaviour only. No Strymon name, no Strymon code.
11. REVERB TAIL — range follows the type, screen always shows ms. Decay fills the tail time. Zero is off.
    - Room: 0 to 2,000 ms, default 800.
    - Hall: 0 to 4,000 ms, default 1,000.
    - Plate: 0 to 4,000 ms, default 1,000.
    - Spring: 0 to 3,000 ms, default 800.
    - Cloud: 0 to 10,000 ms, default 3,000.
    - Shimmer: 0 to 10,000 ms, default 3,000.
    - Switching type keeps the ms value where the new range allows, clamped where it does not.
12. REVERB toggle — on/off, settings remembered.

PRESET page:

13. PRESETS — 8 slots, save and load.
    - A preset stores all thirteen control items as one snapshot.
    - Stored in the App's own data area. Never touches Resona's 50 preset slots.
    - Load applies at once. Running layers finish their gesture; new layers use loaded settings.
    - MIDI program change loads presets.

Naming rule: delay, not echo, everywhere.

## UI and engine

UI (Box App):

- Owns the screen, the two encoders and MIDI.
- Receives settings from the knobs and from a controller.
- Passes settings to the engine.
- Shows controls, layers active now, and current maximum layers.
- Stores presets and remembered settings.

Engine (sound module):

- Processes all incoming layers and produces the final output.
- Aggregation, to reduce memory and CPU:
  - One shared memory pool for all recordings: 16 seconds in total, mono, compact storage. Memory never grows with layer count.
  - Dynamic layer count: maximum layers calculated from RECORD TIME. At 1 s, up to 16 layers; 2 s default, up to 8; 4 s, up to 4; 8 s, up to 2.
  - One shared delay and one shared reverb for all tails. Tail processing cost is fixed, however many layers end together. Only one reverb type and one delay character run at a time.
  - A layer's recording space returns to the pool the moment its tail starts. The tail continues inside the shared delay and reverb.
  - Loop playback only reads a recording back and applies its fade. Cheap per layer.
  - Honest limit: layers still looping keep separate recordings, because each must finish and fade at its own time.
- Reports layer state back to the UI.

## MIDI

- Fixed control numbers for every control, published in the design at build time.
- No MIDI learn in the first version.
- Program change loads presets.

## Memory, measured on Kramer's Box

Reported by the Box during the GoodMood install, 14 Dec 2026:

- PSRAM total 3,766 KiB, about 3.7 MB. Free with GoodMood running: 2,671 KiB.
- Fast RAM 489 KiB usable plus 32 KiB reserved. Free with GoodMood: 305 KiB.
- Code space 128 KiB. GoodMood used 12 KiB.
- Audio load with GoodMood: 22.4 percent of the 80 percent budget.
- Platform audio: 48 kHz mono in and out. The whole design is mono.
- 16 second mono pool at 16-bit compact storage: about 1.5 MB. Fits PSRAM with room for delay and reverb lines.
- Final pool size verified on the real Box at build time. If the Box refuses the target, Muse reports plainly and brings the largest fitting size back to Kramer. Nothing silently shrunk.

## Exclusions, first version

1. No global Clock control. The PITCH delay character is the one locked exception.
2. No freeze. Tails always fade to silence on their knobs.
3. No routing modes. Loops clean; delay and reverb in the tail only, in parallel.
4. No overdub into a running loop. New notes always start new layers.
5. Mono, one Box only. No stereo, no second Box.
6. No MIDI learn. Fixed numbers only.

## Reference figures checked

Typical delay pedal time ranges, checked 20 Dec 2026:

- Analog: MXR Carbon Copy 20–600 ms; Deluxe 40–1,200 ms.
- Digital: TC Electronic Flashback 2, 20–7,000 ms; Boss DD-8 up to 10 seconds.
- Musical use: 20–80 ms slapback and thickening; 600–800 ms and beyond, broad ambient repeats.
- Plain distinction: a typical pedal's time knob sets the gap between repeats. DELAY TIME does the same job. DELAY TAIL sets the total ending length directly.

Typical reverb decay, checked 20 Dec 2026:

- BigSky manual ranges: hall and plate 500 ms to 20 s; spring 800 ms to 10 s; room 200 ms to 20 s; cloud up to 50 s.
- Realistic acoustic spaces: decay 500 ms to 2 s. The guitar-pedal zone the defaults sit in.
- No single factory default across pedals; common starting point about 1 to 2 seconds.

## Walkthrough record

1. Name — Loop+Tail. LOCKED.
2. RECORD TIME — mode switch fixed/auto; 0.5–8.0 s, default 2.0. LOCKED.
3. LOOP COUNT — 1–16, default 4. LOCKED.
4. DELAY TAIL — 0–3,000 ms, default 200. LOCKED.
   - Added: DELAY TIME knob 20–1,000 ms, default 50. LOCKED.
   - Added: delay and reverb toggles, settings remembered. LOCKED.
5. REVERB TAIL — per-type ranges and defaults, Hall start. LOCKED.
   - Added: six reverb types, BigSky-style. LOCKED.
6. THRESHOLD — minus 60 to minus 6 dB, default minus 36. LOCKED.
7. LOOP LEVEL — 0–100 percent, default 80. LOCKED.
8. Screen layout — pages LOOP, DELAY, REVERB, later PRESET added. LOCKED.
9. Delay character — selector TAPE/CLEAN/ANALOG/PITCH, pitch stepping per repeat. LOCKED.
10. Reverb character — decay fills tail time, types as described. LOCKED.
11. Tails together — parallel, either can be off. LOCKED.
12. MIDI — fixed numbers, no learn first version. LOCKED.
13. Memory pool — 16 seconds total, mono. LOCKED.
14. Exclusions — as listed above. LOCKED.
    - Added: preset save and load, 8 slots, own page, own storage. LOCKED.

## Next step

- Kramer marks up this document, or says the design is accepted.
- Building needs Kramer's literal "go ahead" for that exact build.
- Where the project lives (repository, folder) is Kramer's decision before any build.
