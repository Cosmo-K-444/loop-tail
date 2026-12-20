# TLMan

Preset manager for Loop+Tail and the Resona Box. Runs on Windows and
Mac. Python 3 standard library only, nothing to install.

## What it manages

- **Loop+Tail presets**: the 8 internal slots and the current
  settings, over USB MIDI SysEx to the Loop+Tail Box App 0.2.6 or
  later. List, read, write, load, save current, set current, and
  export or import named preset files (JSON) on the computer.
- **Box presets**: the 50 Box slots, through Creator Lab
  (`resona-lab`). List, read, load, back up to a file, and restore
  one slot from a backup file.

Slots are numbered from 1 in TLMan: Loop+Tail 1 to 8, Box 1 to 50.

## Run it

Windows, from this folder:

```
py tlman.py ports
py tlman.py current
py tlman.py list
py tlman.py read 1
py tlman.py export-slot 1 my-preset.json --name "My Preset"
py tlman.py import-slot 2 my-preset.json
py tlman.py box-list
py tlman.py box-backup box-backup.bin
```

Mac, from this folder:

```
python3 tlman.py ports
python3 tlman.py current
```

The Box must be connected by USB and running the Loop+Tail Box App
for Loop+Tail commands. TLMan picks the MIDI port with "Resona" in
its name; use `--midi-in` and `--midi-out` to choose by name part.
Box commands need Creator Lab installed; TLMan looks for
`resona-lab` on PATH, then in the standard install places, or set
`TLMAN_RESONA_LAB` to its full path.

## MCP server

```
py tlman.py mcp        (Windows)
python3 tlman.py mcp   (Mac)
```

JSON-RPC over stdio, `initialize`, `tools/list`, `tools/call`.
Tools: `tlman_ports`, `loop_tail_current`, `loop_tail_list_slots`,
`loop_tail_read_slot`, `loop_tail_write_slot`, `loop_tail_load_slot`,
`loop_tail_save_current`, `loop_tail_set_current`,
`loop_tail_export_slot`, `loop_tail_export_current`,
`loop_tail_import_to_slot`, `loop_tail_import_to_current`,
`preset_file_read`, `box_list_slots`, `box_read_slot`,
`box_load_slot`, `box_backup`, `box_restore_slot`.

Example client entry:

```json
{"mcpServers": {"tlman": {"command": "py",
  "args": ["C:\\path\\to\\loop-tail\\tools\\tlman\\tlman.py", "mcp"]}}}
```

## SysEx protocol v1

Frame: `F0 7D 54 4C 01 cmd seq payload checksum F7`.

- `7D` is the educational / non-commercial manufacturer ID, `54 4C`
  is "TL", `01` is the protocol version.
- Commands: `01` current settings, `02` list slots, `03` read slot,
  `04` write slot, `05` load slot, `06` save current into slot,
  `07` set current settings. Slot payloads use 0 to 7 on the wire.
- Replies use `cmd | 0x40`, the same `seq`, then a status byte:
  0 ok, 1 bad slot, 2 empty slot, 3 bad payload.
- Checksum is the sum of every byte after `F0` and before the
  checksum, modulo 128.
- Values: 13 controls in Box App order, each a scaled integer sent
  as two 7-bit bytes, high first. Wire code is
  `round((value - min) * scale)`. Scale is 1000 for REC TIME
  (milliseconds of record time above 0.5 s), 100 for THRESHOLD,
  10 for DELAY TIME, and 1 for every other control. TAIL and
  REVERB TAIL travel as whole milliseconds, 0 to 10000.

Parameter keys in preset files and MCP values: `rec_time`,
`rec_mode`, `loop_count`, `threshold`, `fade`, `delay_time`,
`tail`, `delay_on`, `delay_char`, `octave`, `reverb_type`,
`reverb_tail`, `reverb_on`. Choice controls travel as their index;
reads also return the choice name.

## Tests

```
python3 -m unittest -v test_tlman
```

Tests cover the codec, a fake Box App, MCP tools, preset files, and
the Creator Lab request shapes with a fake runner. Live SysEx needs
the Box App 0.2.6 installed on a Box; the Mac MIDI transport is
implemented against CoreMIDI and needs a Mac check.
