#!/usr/bin/env python3
"""TLMan: preset manager for Loop+Tail and the Resona Box.

Runs on Windows and Mac with Python 3 standard library only.

Two preset kinds:
- Loop+Tail internal presets (8 slots) and current settings, over
  USB MIDI SysEx to the Loop+Tail Box App (protocol v1, see README).
- Box presets (50 slots), through Creator Lab (resona-lab).

Interfaces: command line, and an MCP server over stdio
(`tlman.py mcp`) speaking JSON-RPC with tools/list and tools/call.
"""
import argparse
import ctypes
import json
import os
import queue
import shutil
import subprocess
import sys
import threading
import time

VERSION = "0.1.0"
PROTOCOL_VERSION = 1

# Parameter table. Order, names, ranges and defaults match the
# Loop+Tail Box App. Scale is the SysEx encoding: the wire code is
# round((value - min) * scale), sent as two 7-bit bytes, high first.
PARAMS = [
    # key, label, min, max, default, scale, choices or None
    ("rec_time", "REC TIME", 0.5, 8.0, 2.0, 1000, None),
    ("rec_mode", "REC MODE", 0, 1, 0, 1, ["FIXED", "AUTO"]),
    ("loop_count", "LOOP COUNT", 1, 16, 4, 1, None),
    ("threshold", "THRESHOLD", -60, -6, -36, 100, None),
    ("fade", "FADE", 0, 4, 0, 1,
     ["OFF", "DECAY", "BUILD", "EDGE UP", "EDGE DN"]),
    ("delay_time", "DELAY TIME", 1, 200, 50, 10, None),
    ("tail", "TAIL", 0, 10000, 200, 1, None),
    ("delay_on", "DELAY", 0, 1, 1, 1, ["OFF", "ON"]),
    ("delay_char", "DELAY CHAR", 0, 4, 0, 1,
     ["TAPE", "CLEAN", "ANALOG", "CLIMB/DROP", "PITCH"]),
    ("octave", "OCTAVE", -12, 12, 0, 1, None),
    ("reverb_type", "REVERB TYPE", 0, 5, 1, 1,
     ["ROOM", "HALL", "PLATE", "SPRING", "CLOUD", "SHIMMER"]),
    ("reverb_tail", "REVERB TAIL", 0, 10000, 1000, 1, None),
    ("reverb_on", "REVERB", 0, 1, 1, 1, ["OFF", "ON"]),
]
PARAM_KEYS = [p[0] for p in PARAMS]
PRESET_SLOTS = 8
BOX_SLOTS = 50

CMD_CURRENT = 1
CMD_LIST = 2
CMD_READ_SLOT = 3
CMD_WRITE_SLOT = 4
CMD_LOAD_SLOT = 5
CMD_SAVE_CURRENT = 6
CMD_SET_CURRENT = 7

STATUS_TEXT = {0: "ok", 1: "bad slot", 2: "empty slot", 3: "bad payload"}


class TlmanError(Exception):
    pass


# ---------------------------------------------------------------- codec

def clamp(value, lo, hi):
    return lo if value < lo else hi if value > hi else value


def encode_values(values):
    """Dict of parameter values -> SysEx payload bytes (26 bytes)."""
    out = bytearray()
    for key, _label, lo, hi, _default, scale, _choices in PARAMS:
        if key not in values:
            raise TlmanError("missing parameter: %s" % key)
        code = int(round((clamp(float(values[key]), lo, hi) - lo) * scale))
        out.append((code >> 7) & 0x7F)
        out.append(code & 0x7F)
    return bytes(out)


def decode_values(payload):
    """SysEx payload bytes -> dict of parameter values."""
    if len(payload) != len(PARAMS) * 2:
        raise TlmanError("value payload must be %d bytes, got %d"
                         % (len(PARAMS) * 2, len(payload)))
    values = {}
    for i, (key, _label, lo, hi, _default, scale, _choices) in enumerate(PARAMS):
        code = ((payload[i * 2] & 0x7F) << 7) | (payload[i * 2 + 1] & 0x7F)
        max_code = int(round((hi - lo) * scale))
        if code > max_code:
            raise TlmanError("value code out of range for %s" % key)
        value = lo + code / scale
        # Whole-number controls come back as int for clean JSON.
        if scale == 1:
            value = int(round(value))
        values[key] = value
    return values


def build_frame(cmd, seq, payload=b""):
    body = bytes([0x7D, 0x54, 0x4C, PROTOCOL_VERSION, cmd & 0x7F,
                  seq & 0x7F]) + bytes(b & 0x7F for b in payload)
    checksum = sum(body) & 0x7F
    return b"\xF0" + body + bytes([checksum, 0xF7])


def parse_frame(data):
    """Parse one SysEx frame. Returns (cmd, seq, payload) or None."""
    if len(data) < 9 or data[0] != 0xF0 or data[-1] != 0xF7:
        return None
    if data[1] != 0x7D or data[2] != 0x54 or data[3] != 0x4C:
        return None
    if data[4] != PROTOCOL_VERSION:
        return None
    if (sum(data[1:-2]) & 0x7F) != data[-2]:
        return None
    return data[5], data[6], bytes(data[7:-2])


def describe_values(values):
    """Add choice names beside raw numbers for display."""
    out = {}
    for key, label, _lo, _hi, _d, _s, choices in PARAMS:
        value = values[key]
        entry = {"label": label, "value": value}
        if choices is not None:
            idx = int(round(value))
            if 0 <= idx < len(choices):
                entry["choice"] = choices[idx]
        out[key] = entry
    return out


def validate_values(values):
    if not isinstance(values, dict):
        raise TlmanError("values must be an object")
    clean = {}
    for key, _label, lo, hi, _d, _s, _c in PARAMS:
        if key not in values:
            raise TlmanError("missing parameter: %s" % key)
        clean[key] = clamp(float(values[key]), lo, hi)
        if _s == 1:
            clean[key] = int(round(clean[key]))
    return clean


# ------------------------------------------------------- MIDI transports
# A transport has send(bytes), recv(timeout) -> bytes or None (one
# complete SysEx frame), list_ports() and close().

class FakeTransport:
    """In-memory Box App model for tests. Mirrors the App protocol."""

    def __init__(self, values=None, presets=None, used_mask=0,
                 current_preset=None):
        self.values = values or {p[0]: p[4] for p in PARAMS}
        self.presets = presets or [{p[0]: p[4] for p in PARAMS}
                                    for _ in range(PRESET_SLOTS)]
        self.used_mask = used_mask
        self.current_preset = current_preset
        self._inbox = queue.Queue()
        self.sent = []

    def list_ports(self):
        return {"inputs": ["Fake Resona"], "outputs": ["Fake Resona"]}

    def send(self, data):
        self.sent.append(bytes(data))
        parsed = parse_frame(bytes(data))
        if parsed is None:
            return
        cmd, seq, payload = parsed
        status, body = self._handle(cmd, payload)
        reply = build_frame(cmd | 0x40, seq, bytes([status]) + body)
        self._inbox.put(reply)

    def _handle(self, cmd, payload):
        cur = 0x7F if self.current_preset is None else self.current_preset
        if cmd == CMD_CURRENT and not payload:
            return 0, bytes([cur]) + encode_values(self.values)
        if cmd == CMD_LIST and not payload:
            return 0, bytes([self.used_mask, cur, PRESET_SLOTS])
        if cmd in (CMD_READ_SLOT, CMD_LOAD_SLOT, CMD_SAVE_CURRENT):
            if len(payload) != 1:
                return 3, b""
            slot = payload[0]
            if slot >= PRESET_SLOTS:
                return 1, b""
            if cmd == CMD_READ_SLOT:
                used = 1 if self.used_mask & (1 << slot) else 0
                return 0, bytes([slot, used]) + encode_values(self.presets[slot])
            if cmd == CMD_LOAD_SLOT:
                if not self.used_mask & (1 << slot):
                    return 2, b""
                self.values = dict(self.presets[slot])
                self.current_preset = slot
                return 0, bytes([slot])
            self.presets[slot] = dict(self.values)
            self.used_mask |= 1 << slot
            self.current_preset = slot
            return 0, bytes([slot, self.used_mask])
        if cmd == CMD_WRITE_SLOT:
            if len(payload) != 1 + len(PARAMS) * 2:
                return 3, b""
            slot = payload[0]
            if slot >= PRESET_SLOTS:
                return 1, b""
            try:
                self.presets[slot] = decode_values(payload[1:])
            except TlmanError:
                return 3, b""
            self.used_mask |= 1 << slot
            return 0, bytes([slot, self.used_mask])
        if cmd == CMD_SET_CURRENT:
            try:
                self.values = decode_values(payload)
            except TlmanError:
                return 3, b""
            self.current_preset = None
            return 0, b""
        return 3, b""

    def recv(self, timeout):
        try:
            return self._inbox.get(timeout=max(timeout, 0.0))
        except queue.Empty:
            return None

    def close(self):
        pass


def _pick_port(names, wanted, kind):
    if not names:
        raise TlmanError("no MIDI %s ports found" % kind)
    if wanted:
        for name in names:
            if wanted.lower() in name.lower():
                return name
        raise TlmanError("MIDI %s port matching %r not found; ports: %s"
                         % (kind, wanted, ", ".join(names)))
    for name in names:
        if "resona" in name.lower():
            return name
    return names[0]


class WindowsMidiTransport:
    """winmm via ctypes. SysEx in through prepared buffers."""

    def __init__(self, in_name=None, out_name=None):
        self._winmm = ctypes.windll.winmm
        self._inbox = queue.Queue()
        self._closed = False
        inputs = self._names(input_side=True)
        outputs = self._names(input_side=False)
        self.in_port = _pick_port(inputs, in_name, "input")
        self.out_port = _pick_port(outputs, out_name, "output")
        in_id = inputs.index(self.in_port)
        out_id = outputs.index(self.out_port)

        callback_type = ctypes.WINFUNCTYPE(
            None, ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p,
            ctypes.c_void_p, ctypes.c_void_p)
        self._callback = callback_type(self._on_message)
        self._hin = ctypes.c_void_p()
        rc = self._winmm.midiInOpen(ctypes.byref(self._hin), in_id,
                                    self._callback, None, 0x30000)
        if rc:
            raise TlmanError("midiInOpen failed: %d" % rc)
        self._buffers = []
        for _ in range(4):
            self._add_buffer()
        rc = self._winmm.midiInStart(self._hin)
        if rc:
            raise TlmanError("midiInStart failed: %d" % rc)
        self._hout = ctypes.c_void_p()
        rc = self._winmm.midiOutOpen(ctypes.byref(self._hout), out_id,
                                     None, None, 0)
        if rc:
            raise TlmanError("midiOutOpen failed: %d" % rc)

    def _names(self, input_side):
        winmm = self._winmm

        class InCaps(ctypes.Structure):
            _fields_ = [("wMid", ctypes.c_ushort),
                        ("wPid", ctypes.c_ushort),
                        ("vDriverVersion", ctypes.c_uint),
                        ("szPname", ctypes.c_wchar * 32),
                        ("dwSupport", ctypes.c_uint)]

        class OutCaps(ctypes.Structure):
            _fields_ = [("wMid", ctypes.c_ushort),
                        ("wPid", ctypes.c_ushort),
                        ("vDriverVersion", ctypes.c_uint),
                        ("szPname", ctypes.c_wchar * 32),
                        ("wTechnology", ctypes.c_ushort),
                        ("wVoices", ctypes.c_ushort),
                        ("wNotes", ctypes.c_ushort),
                        ("wChannelMask", ctypes.c_ushort),
                        ("dwSupport", ctypes.c_uint)]

        Caps = InCaps if input_side else OutCaps

        count = (winmm.midiInGetNumDevs() if input_side
                 else winmm.midiOutGetNumDevs())
        names = []
        for i in range(count):
            caps = Caps()
            if input_side:
                winmm.midiInGetDevCapsW(i, ctypes.byref(caps),
                                        ctypes.sizeof(caps))
            else:
                winmm.midiOutGetDevCapsW(i, ctypes.byref(caps),
                                         ctypes.sizeof(caps))
            names.append(caps.szPname)
        return names

    def list_ports(self):
        return {"inputs": self._names(True), "outputs": self._names(False)}

    class _MidiHdr(ctypes.Structure):
        _fields_ = [("lpData", ctypes.c_char_p),
                    ("dwBufferLength", ctypes.c_uint),
                    ("dwBytesRecorded", ctypes.c_uint),
                    ("dwUser", ctypes.c_void_p),
                    ("dwFlags", ctypes.c_uint),
                    ("lpNext", ctypes.c_void_p),
                    ("reserved", ctypes.c_void_p),
                    ("dwOffset", ctypes.c_uint),
                    ("dwReserved", ctypes.c_void_p * 8)]

    def _add_buffer(self):
        data = ctypes.create_string_buffer(512)
        hdr = self._MidiHdr()
        hdr.lpData = ctypes.cast(data, ctypes.c_char_p)
        hdr.dwBufferLength = 512
        self._buffers.append((data, hdr))
        self._winmm.midiInPrepareHeader(self._hin, ctypes.byref(hdr),
                                        ctypes.sizeof(hdr))
        self._winmm.midiInAddBuffer(self._hin, ctypes.byref(hdr),
                                    ctypes.sizeof(hdr))

    def _on_message(self, _hin, msg, _inst, param1, _param2):
        # MM_MIM_LONGDATA = 0x3C4
        if msg != 0x3C4 or self._closed:
            return
        hdr = ctypes.cast(param1, ctypes.POINTER(self._MidiHdr)).contents
        recorded = hdr.dwBytesRecorded
        if recorded:
            self._inbox.put(ctypes.string_at(hdr.lpData, recorded))
        self._winmm.midiInAddBuffer(self._hin, ctypes.byref(hdr),
                                    ctypes.sizeof(hdr))

    def send(self, data):
        buf = ctypes.create_string_buffer(bytes(data), len(data))
        hdr = self._MidiHdr()
        hdr.lpData = ctypes.cast(buf, ctypes.c_char_p)
        hdr.dwBufferLength = len(data)
        self._winmm.midiOutPrepareHeader(self._hout, ctypes.byref(hdr),
                                         ctypes.sizeof(hdr))
        rc = self._winmm.midiOutLongMsg(self._hout, ctypes.byref(hdr),
                                        ctypes.sizeof(hdr))
        deadline = time.time() + 2.0
        while not (hdr.dwFlags & 0x1) and time.time() < deadline:  # MHDR_DONE
            time.sleep(0.005)
        self._winmm.midiOutUnprepareHeader(self._hout, ctypes.byref(hdr),
                                           ctypes.sizeof(hdr))
        if rc:
            raise TlmanError("midiOutLongMsg failed: %d" % rc)

    def recv(self, timeout):
        try:
            return self._inbox.get(timeout=max(timeout, 0.0))
        except queue.Empty:
            return None

    def close(self):
        self._closed = True
        try:
            self._winmm.midiInStop(self._hin)
            self._winmm.midiInReset(self._hin)
            self._winmm.midiInClose(self._hin)
            self._winmm.midiOutClose(self._hout)
        except Exception:
            pass


class MacMidiTransport:
    """CoreMIDI via ctypes."""

    def __init__(self, in_name=None, out_name=None):
        self._cm = ctypes.CDLL(
            "/System/Library/Frameworks/CoreMIDI.framework/CoreMIDI")
        self._cf = ctypes.CDLL(
            "/System/Library/Frameworks/CoreFoundation.framework/"
            "CoreFoundation")
        self._inbox = queue.Queue()
        self._sysex = bytearray()
        inputs = self._names(input_side=True)
        outputs = self._names(input_side=False)
        self.in_port = _pick_port(inputs, in_name, "input")
        self.out_port = _pick_port(outputs, out_name, "output")
        self._source = self._endpoint(True, inputs.index(self.in_port))
        self._dest = self._endpoint(False, outputs.index(self.out_port))

        cm = self._cm
        cm.MIDIClientCreate.restype = ctypes.c_int
        self._client = ctypes.c_void_p()
        rc = cm.MIDIClientCreate(self._cfstr("TLMan"), None, None,
                                 ctypes.byref(self._client))
        if rc:
            raise TlmanError("MIDIClientCreate failed: %d" % rc)
        read_proc_type = ctypes.CFUNCTYPE(
            None, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p)
        self._read_proc = read_proc_type(self._on_packets)
        self._inport = ctypes.c_void_p()
        rc = cm.MIDIInputPortCreate(self._client, self._cfstr("TLMan In"),
                                    self._read_proc, None,
                                    ctypes.byref(self._inport))
        if rc:
            raise TlmanError("MIDIInputPortCreate failed: %d" % rc)
        rc = cm.MIDIPortConnectSource(self._inport, self._source, None)
        if rc:
            raise TlmanError("MIDIPortConnectSource failed: %d" % rc)
        self._outport = ctypes.c_void_p()
        rc = cm.MIDIOutputPortCreate(self._client, self._cfstr("TLMan Out"),
                                     ctypes.byref(self._outport))
        if rc:
            raise TlmanError("MIDIOutputPortCreate failed: %d" % rc)

    def _cfstr(self, text):
        self._cf.CFStringCreateWithCString.restype = ctypes.c_void_p
        return self._cf.CFStringCreateWithCString(
            None, text.encode("utf-8"), 0x08000100)  # kCFStringEncodingUTF8

    def _endpoint(self, input_side, index):
        fn = (self._cm.MIDIGetSource if input_side
              else self._cm.MIDIGetDestination)
        fn.restype = ctypes.c_void_p
        return fn(index)

    def _names(self, input_side):
        cm = self._cm
        count = (cm.MIDIGetNumberOfSources() if input_side
                 else cm.MIDIGetNumberOfDestinations())
        # kMIDIPropertyName is a CFStringRef global in CoreMIDI.
        name_key = ctypes.c_void_p.in_dll(cm, "kMIDIPropertyName")
        names = []
        for i in range(count):
            endpoint = self._endpoint(input_side, i)
            value = ctypes.c_void_p()
            rc = cm.MIDIObjectGetStringProperty(
                endpoint, name_key, ctypes.byref(value))
            if rc or not value:
                names.append("MIDI %s %d" % ("in" if input_side else "out", i))
                continue
            buf = ctypes.create_string_buffer(256)
            self._cf.CFStringGetCString(value, buf, 256, 0x08000100)
            names.append(buf.value.decode("utf-8", "replace"))
        return names

    def list_ports(self):
        return {"inputs": self._names(True), "outputs": self._names(False)}

    def _on_packets(self, pktlist, _refcon, _src):
        # MIDIPacketList: UInt32 numPackets, then MIDIPacket records
        # of MIDITimeStamp (8 bytes), UInt16 length, Byte data[].
        base = pktlist
        num = ctypes.c_uint32.from_address(base).value
        offset = 4
        for _ in range(num):
            length = ctypes.c_uint16.from_address(base + offset + 8).value
            data = ctypes.string_at(base + offset + 10, length)
            self._feed(data)
            offset += 10 + length

    def _feed(self, data):
        for byte in data:
            if byte == 0xF0:
                self._sysex = bytearray([byte])
            elif self._sysex:
                self._sysex.append(byte)
                if byte == 0xF7:
                    self._inbox.put(bytes(self._sysex))
                    self._sysex = bytearray()

    def send(self, data):
        cm = self._cm
        buf = ctypes.create_string_buffer(1024)
        cm.MIDIPacketListInit.restype = ctypes.c_void_p
        packet = cm.MIDIPacketListInit(buf)
        cm.MIDIPacketListAdd.restype = ctypes.c_void_p
        packet = cm.MIDIPacketListAdd(
            buf, 1024, packet, 0, len(data),
            ctypes.create_string_buffer(bytes(data), len(data)))
        if not packet:
            raise TlmanError("MIDIPacketListAdd failed")
        rc = cm.MIDISend(self._outport, self._dest, buf)
        if rc:
            raise TlmanError("MIDISend failed: %d" % rc)

    def recv(self, timeout):
        try:
            return self._inbox.get(timeout=max(timeout, 0.0))
        except queue.Empty:
            return None

    def close(self):
        try:
            self._cm.MIDIPortDisconnectSource(self._inport, self._source)
            self._cm.MIDIPortDispose(self._inport)
            self._cm.MIDIPortDispose(self._outport)
            self._cm.MIDIClientDispose(self._client)
        except Exception:
            pass


def open_transport(in_name=None, out_name=None):
    if sys.platform.startswith("win"):
        return WindowsMidiTransport(in_name, out_name)
    if sys.platform == "darwin":
        return MacMidiTransport(in_name, out_name)
    raise TlmanError(
        "MIDI transport runs on Windows and Mac; this system is %s"
        % sys.platform)


def list_midi_ports():
    if sys.platform.startswith("win"):
        transport = WindowsMidiTransport.__new__(WindowsMidiTransport)
        transport._winmm = ctypes.windll.winmm
        return transport.list_ports()
    if sys.platform == "darwin":
        transport = MacMidiTransport.__new__(MacMidiTransport)
        transport._cm = ctypes.CDLL(
            "/System/Library/Frameworks/CoreMIDI.framework/CoreMIDI")
        transport._cf = ctypes.CDLL(
            "/System/Library/Frameworks/CoreFoundation.framework/"
            "CoreFoundation")
        return transport.list_ports()
    raise TlmanError(
        "MIDI transport runs on Windows and Mac; this system is %s"
        % sys.platform)


# --------------------------------------------------------- Loop+Tail API

class LoopTail:
    def __init__(self, transport, timeout=3.0):
        self.transport = transport
        self.timeout = timeout
        self._seq = 0

    def _request(self, cmd, payload=b""):
        self._seq = (self._seq + 1) & 0x7F
        seq = self._seq
        self.transport.send(build_frame(cmd, seq, payload))
        deadline = time.time() + self.timeout
        while True:
            remaining = deadline - time.time()
            if remaining <= 0:
                raise TlmanError(
                    "no reply from Loop+Tail Box App. Check the Box is "
                    "connected by USB, running the Loop+Tail App "
                    "0.2.6 or later, and the MIDI port is the Resona Box.")
            data = self.transport.recv(remaining)
            if data is None:
                continue
            parsed = parse_frame(data)
            if parsed is None:
                continue
            rcmd, rseq, body = parsed
            if rcmd != (cmd | 0x40) or rseq != seq or not body:
                continue
            status = body[0]
            if status != 0:
                raise TlmanError("Loop+Tail replied: %s"
                                 % STATUS_TEXT.get(status, status))
            return body[1:]

    @staticmethod
    def _slot_number(slot):
        # Slots are 1..8 for people, 0..7 on the wire.
        slot = int(slot)
        if not 1 <= slot <= PRESET_SLOTS:
            raise TlmanError("slot must be 1..%d" % PRESET_SLOTS)
        return slot - 1

    def current(self):
        body = self._request(CMD_CURRENT)
        if len(body) != 1 + len(PARAMS) * 2:
            raise TlmanError("bad current-settings reply")
        values = decode_values(body[1:])
        return {"current_preset": None if body[0] == 0x7F else body[0] + 1,
                "values": values, "described": describe_values(values)}

    def list_slots(self):
        body = self._request(CMD_LIST)
        if len(body) != 3:
            raise TlmanError("bad slot-list reply")
        used_mask, current, count = body
        return {
            "slots": [{"slot": i + 1, "used": bool(used_mask & (1 << i))}
                      for i in range(count)],
            "current_preset": None if current == 0x7F else current + 1,
        }

    def read_slot(self, slot):
        wire = self._slot_number(slot)
        body = self._request(CMD_READ_SLOT, bytes([wire]))
        if len(body) != 2 + len(PARAMS) * 2:
            raise TlmanError("bad slot reply")
        values = decode_values(body[2:])
        return {"slot": wire + 1, "used": bool(body[1]),
                "values": values, "described": describe_values(values)}

    def write_slot(self, slot, values):
        wire = self._slot_number(slot)
        clean = validate_values(values)
        body = self._request(CMD_WRITE_SLOT,
                             bytes([wire]) + encode_values(clean))
        return {"slot": wire + 1, "used_mask": body[1] if len(body) > 1 else None,
                "values": clean}

    def load_slot(self, slot):
        wire = self._slot_number(slot)
        self._request(CMD_LOAD_SLOT, bytes([wire]))
        return {"slot": wire + 1, "loaded": True}

    def save_current(self, slot):
        wire = self._slot_number(slot)
        body = self._request(CMD_SAVE_CURRENT, bytes([wire]))
        return {"slot": wire + 1,
                "used_mask": body[1] if len(body) > 1 else None,
                "saved": True}

    def set_current(self, values):
        clean = validate_values(values)
        self._request(CMD_SET_CURRENT, encode_values(clean))
        return {"values": clean, "applied": True}


# ------------------------------------------------------------- Box presets

def find_resona_lab(explicit=None):
    candidates = []
    if explicit:
        candidates.append(explicit)
    if os.environ.get("TLMAN_RESONA_LAB"):
        candidates.append(os.environ["TLMAN_RESONA_LAB"])
    found = shutil.which("resona-lab")
    if found:
        candidates.append(found)
    if sys.platform.startswith("win"):
        candidates.append(
            r"C:\Program Files\CreatorLab-1.0.2-windows-x64\resona-lab.exe")
    if sys.platform == "darwin":
        candidates.append(
            "/Applications/ResonaLab.app/Contents/MacOS/resona-lab")
        candidates.append(
            "/Applications/CreatorLab.app/Contents/MacOS/resona-lab")
    for candidate in candidates:
        if candidate and os.path.isfile(candidate):
            return candidate
    raise TlmanError(
        "Creator Lab (resona-lab) not found. Install Creator Lab, put "
        "resona-lab on PATH, or set TLMAN_RESONA_LAB to its full path.")


class BoxPresets:
    """Box 50 presets through Creator Lab. Slots are 1..50 here."""

    def __init__(self, lab_path=None, runner=None):
        self.lab_path = lab_path
        self._runner = runner or self._run

    def _run(self, operation, request=None):
        lab = find_resona_lab(self.lab_path)
        argv = [lab, "presets", operation]
        if request is not None:
            argv += ["--request", json.dumps(request)]
        proc = subprocess.run(argv, capture_output=True, text=True,
                              timeout=120)
        if proc.returncode != 0:
            detail = (proc.stderr or proc.stdout).strip()
            raise TlmanError("resona-lab presets %s failed: %s"
                             % (operation, detail))
        text = proc.stdout.strip()
        if not text:
            return {}
        try:
            return json.loads(text)
        except ValueError:
            return {"output": text}

    @staticmethod
    def _slot(slot):
        slot = int(slot)
        if not 1 <= slot <= BOX_SLOTS:
            raise TlmanError("Box slot must be 1..%d" % BOX_SLOTS)
        return slot

    def view(self):
        return self._runner("view")

    def list_slots(self):
        data = self.view()
        slots = []
        for entry in data.get("presets", []):
            slots.append({
                "slot": entry.get("slot", 0) + 1,
                "name": entry.get("name"),
                "used": entry.get("used"),
                "shape": entry.get("shape"),
                "summary": entry.get("summary"),
            })
        return {"slots": slots, "status": data.get("status", {})}

    def read_slot(self, slot):
        slot = self._slot(slot)
        data = self.view()
        for entry in data.get("presets", []):
            if entry.get("slot") == slot - 1:
                result = dict(entry)
                result["slot"] = slot
                return result
        raise TlmanError("Box slot %d not in Creator Lab view" % slot)

    def load_slot(self, slot):
        slot = self._slot(slot)
        result = self._runner("load", {"preset": slot})
        return {"slot": slot, "loaded": True, "result": result}

    def backup(self, path):
        result = self._runner("backup", {"path": os.path.abspath(path)})
        return {"path": os.path.abspath(path), "result": result}

    def restore_plan(self, path, slot):
        slot = self._slot(slot)
        return self._runner("restore_plan",
                            {"path": os.path.abspath(path), "preset": slot})

    def restore_slot(self, path, slot):
        slot = self._slot(slot)
        plan = self.restore_plan(path, slot)
        result = self._runner("restore",
                              {"path": os.path.abspath(path), "preset": slot})
        return {"slot": slot, "restored": True, "plan": plan,
                "result": result}


# ------------------------------------------------------------ preset files

PRESET_FILE_KIND = "tlman-loop-tail-preset"


def save_preset_file(path, name, values):
    clean = validate_values(values)
    doc = {"kind": PRESET_FILE_KIND, "version": 1, "name": name,
           "values": clean}
    with open(path, "w", encoding="utf-8") as fh:
        json.dump(doc, fh, indent=2)
        fh.write("\n")
    return {"path": os.path.abspath(path), "name": name, "values": clean}


def load_preset_file(path):
    with open(path, "r", encoding="utf-8") as fh:
        doc = json.load(fh)
    if doc.get("kind") != PRESET_FILE_KIND:
        raise TlmanError("%s is not a TLMan preset file" % path)
    return {"path": os.path.abspath(path), "name": doc.get("name", ""),
            "values": validate_values(doc.get("values", {}))}


# ------------------------------------------------------------------- MCP

class Service:
    """One place behind both the CLI and the MCP tools."""

    def __init__(self, transport_factory=None, box=None):
        self._transport_factory = transport_factory or (
            lambda: open_transport())
        self._transport = None
        self._loop_tail = None
        self.box = box or BoxPresets()

    def loop_tail(self):
        if self._loop_tail is None:
            self._transport = self._transport_factory()
            self._loop_tail = LoopTail(self._transport)
        return self._loop_tail

    def close(self):
        if self._transport is not None:
            self._transport.close()
            self._transport = None
            self._loop_tail = None


def _obj(props, required=()):
    return {"type": "object", "properties": props,
            "required": list(required)}


_SLOT = {"type": "integer", "minimum": 1, "maximum": 8,
         "description": "Loop+Tail preset slot, 1 to 8"}
_BOX_SLOT = {"type": "integer", "minimum": 1, "maximum": 50,
             "description": "Box preset slot, 1 to 50"}
_VALUES = {"type": "object",
           "description": "All 13 Loop+Tail parameter values by key: "
                          + ", ".join(PARAM_KEYS),
           "properties": {k: {"type": "number"} for k in PARAM_KEYS},
           "required": PARAM_KEYS}
_PATH = {"type": "string", "description": "File path on this computer"}
_NAME = {"type": "string", "description": "Preset name"}

TOOLS = [
    ("tlman_ports", "List MIDI input and output ports.",
     _obj({}), lambda s, a: list_midi_ports()),
    ("loop_tail_current", "Read current Loop+Tail settings.",
     _obj({}), lambda s, a: s.loop_tail().current()),
    ("loop_tail_list_slots", "List the 8 Loop+Tail preset slots.",
     _obj({}), lambda s, a: s.loop_tail().list_slots()),
    ("loop_tail_read_slot", "Read one Loop+Tail preset slot.",
     _obj({"slot": _SLOT}, ["slot"]),
     lambda s, a: s.loop_tail().read_slot(a["slot"])),
    ("loop_tail_write_slot", "Write settings into a Loop+Tail slot.",
     _obj({"slot": _SLOT, "values": _VALUES}, ["slot", "values"]),
     lambda s, a: s.loop_tail().write_slot(a["slot"], a["values"])),
    ("loop_tail_load_slot", "Load a Loop+Tail preset slot.",
     _obj({"slot": _SLOT}, ["slot"]),
     lambda s, a: s.loop_tail().load_slot(a["slot"])),
    ("loop_tail_save_current",
     "Save current Loop+Tail settings into a slot.",
     _obj({"slot": _SLOT}, ["slot"]),
     lambda s, a: s.loop_tail().save_current(a["slot"])),
    ("loop_tail_set_current", "Apply settings as current Loop+Tail settings.",
     _obj({"values": _VALUES}, ["values"]),
     lambda s, a: s.loop_tail().set_current(a["values"])),
    ("loop_tail_export_slot",
     "Export a Loop+Tail slot to a named preset file (JSON).",
     _obj({"slot": _SLOT, "path": _PATH, "name": _NAME},
          ["slot", "path", "name"]),
     lambda s, a: save_preset_file(
         a["path"], a["name"],
         s.loop_tail().read_slot(a["slot"])["values"])),
    ("loop_tail_export_current",
     "Export current Loop+Tail settings to a named preset file (JSON).",
     _obj({"path": _PATH, "name": _NAME}, ["path", "name"]),
     lambda s, a: save_preset_file(
         a["path"], a["name"], s.loop_tail().current()["values"])),
    ("loop_tail_import_to_slot",
     "Import a preset file into a Loop+Tail slot.",
     _obj({"slot": _SLOT, "path": _PATH}, ["slot", "path"]),
     lambda s, a: s.loop_tail().write_slot(
         a["slot"], load_preset_file(a["path"])["values"])),
    ("loop_tail_import_to_current",
     "Import a preset file as current Loop+Tail settings.",
     _obj({"path": _PATH}, ["path"]),
     lambda s, a: s.loop_tail().set_current(
         load_preset_file(a["path"])["values"])),
    ("preset_file_read", "Read a TLMan preset file without touching the Box.",
     _obj({"path": _PATH}, ["path"]),
     lambda s, a: load_preset_file(a["path"])),
    ("box_list_slots", "List the 50 Box preset slots through Creator Lab.",
     _obj({}), lambda s, a: s.box.list_slots()),
    ("box_read_slot", "Read one Box preset slot through Creator Lab.",
     _obj({"slot": _BOX_SLOT}, ["slot"]),
     lambda s, a: s.box.read_slot(a["slot"])),
    ("box_load_slot", "Load a Box preset slot through Creator Lab.",
     _obj({"slot": _BOX_SLOT}, ["slot"]),
     lambda s, a: s.box.load_slot(a["slot"])),
    ("box_backup", "Back up Box presets to a file through Creator Lab.",
     _obj({"path": _PATH}, ["path"]),
     lambda s, a: s.box.backup(a["path"])),
    ("box_restore_slot",
     "Restore one Box preset slot from a backup file through Creator Lab.",
     _obj({"path": _PATH, "slot": _BOX_SLOT}, ["path", "slot"]),
     lambda s, a: s.box.restore_slot(a["path"], a["slot"])),
]
TOOL_MAP = {name: fn for name, _d, _s, fn in TOOLS}


def mcp_tools_list():
    return [{"name": name, "description": desc, "inputSchema": schema}
            for name, desc, schema, _fn in TOOLS]


def mcp_handle(service, message):
    """Handle one JSON-RPC message. Returns a reply dict or None."""
    method = message.get("method")
    msg_id = message.get("id")
    if method == "initialize":
        return {"jsonrpc": "2.0", "id": msg_id, "result": {
            "protocolVersion": message.get("params", {}).get(
                "protocolVersion", "2024-11-05"),
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "tlman", "version": VERSION}}}
    if method in ("notifications/initialized", "notifications/cancelled"):
        return None
    if method == "ping":
        return {"jsonrpc": "2.0", "id": msg_id, "result": {}}
    if method == "tools/list":
        return {"jsonrpc": "2.0", "id": msg_id,
                "result": {"tools": mcp_tools_list()}}
    if method == "tools/call":
        params = message.get("params", {})
        name = params.get("name")
        arguments = params.get("arguments") or {}
        fn = TOOL_MAP.get(name)
        if fn is None:
            return {"jsonrpc": "2.0", "id": msg_id, "error": {
                "code": -32602, "message": "unknown tool: %s" % name}}
        try:
            result = fn(service, arguments)
            return {"jsonrpc": "2.0", "id": msg_id, "result": {
                "content": [{"type": "text",
                             "text": json.dumps(result, indent=2)}],
                "structuredContent": result,
                "isError": False}}
        except Exception as exc:  # tool errors go back as results
            return {"jsonrpc": "2.0", "id": msg_id, "result": {
                "content": [{"type": "text", "text": str(exc)}],
                "isError": True}}
    if msg_id is None:
        return None
    return {"jsonrpc": "2.0", "id": msg_id, "error": {
        "code": -32601, "message": "unknown method: %s" % method}}


def run_mcp(service, stdin=None, stdout=None):
    stdin = stdin or sys.stdin
    stdout = stdout or sys.stdout
    for line in stdin:
        line = line.strip()
        if not line:
            continue
        try:
            message = json.loads(line)
        except ValueError:
            continue
        reply = mcp_handle(service, message)
        if reply is not None:
            stdout.write(json.dumps(reply) + "\n")
            stdout.flush()


# ------------------------------------------------------------------- CLI

def _print(result):
    print(json.dumps(result, indent=2))


def main(argv=None):
    parser = argparse.ArgumentParser(
        prog="tlman",
        description="TLMan preset manager for Loop+Tail and the Resona Box.")
    parser.add_argument("--midi-in", help="MIDI input port name contains")
    parser.add_argument("--midi-out", help="MIDI output port name contains")
    parser.add_argument("--resona-lab", help="path to resona-lab")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("ports", help="list MIDI ports")
    sub.add_parser("current", help="read current Loop+Tail settings")
    sub.add_parser("list", help="list Loop+Tail slots")
    for name, help_text in [("read", "read a Loop+Tail slot"),
                            ("load", "load a Loop+Tail slot"),
                            ("save-current", "save current into a slot")]:
        p = sub.add_parser(name, help=help_text)
        p.add_argument("slot", type=int)
    p = sub.add_parser("export-slot", help="export a slot to a preset file")
    p.add_argument("slot", type=int)
    p.add_argument("path")
    p.add_argument("--name", required=True)
    p = sub.add_parser("export-current",
                       help="export current settings to a preset file")
    p.add_argument("path")
    p.add_argument("--name", required=True)
    p = sub.add_parser("import-slot", help="import a preset file into a slot")
    p.add_argument("slot", type=int)
    p.add_argument("path")
    p = sub.add_parser("import-current",
                       help="import a preset file as current settings")
    p.add_argument("path")
    p = sub.add_parser("read-file", help="read a preset file")
    p.add_argument("path")
    sub.add_parser("box-list", help="list Box 50 slots")
    for name, help_text in [("box-read", "read a Box slot"),
                            ("box-load", "load a Box slot")]:
        p = sub.add_parser(name, help=help_text)
        p.add_argument("slot", type=int)
    p = sub.add_parser("box-backup", help="back up Box presets to a file")
    p.add_argument("path")
    p = sub.add_parser("box-restore", help="restore a Box slot from backup")
    p.add_argument("slot", type=int)
    p.add_argument("path")
    sub.add_parser("mcp", help="run the MCP server over stdio")

    args = parser.parse_args(argv)
    service = Service(
        transport_factory=lambda: open_transport(args.midi_in, args.midi_out),
        box=BoxPresets(lab_path=args.resona_lab))
    try:
        if args.command == "mcp":
            run_mcp(service)
        elif args.command == "ports":
            _print(list_midi_ports())
        elif args.command == "current":
            _print(service.loop_tail().current())
        elif args.command == "list":
            _print(service.loop_tail().list_slots())
        elif args.command == "read":
            _print(service.loop_tail().read_slot(args.slot))
        elif args.command == "load":
            _print(service.loop_tail().load_slot(args.slot))
        elif args.command == "save-current":
            _print(service.loop_tail().save_current(args.slot))
        elif args.command == "export-slot":
            _print(save_preset_file(
                args.path, args.name,
                service.loop_tail().read_slot(args.slot)["values"]))
        elif args.command == "export-current":
            _print(save_preset_file(
                args.path, args.name,
                service.loop_tail().current()["values"]))
        elif args.command == "import-slot":
            _print(service.loop_tail().write_slot(
                args.slot, load_preset_file(args.path)["values"]))
        elif args.command == "import-current":
            _print(service.loop_tail().set_current(
                load_preset_file(args.path)["values"]))
        elif args.command == "read-file":
            _print(load_preset_file(args.path))
        elif args.command == "box-list":
            _print(service.box.list_slots())
        elif args.command == "box-read":
            _print(service.box.read_slot(args.slot))
        elif args.command == "box-load":
            _print(service.box.load_slot(args.slot))
        elif args.command == "box-backup":
            _print(service.box.backup(args.path))
        elif args.command == "box-restore":
            _print(service.box.restore_slot(args.path, args.slot))
    except TlmanError as exc:
        print("tlman: %s" % exc, file=sys.stderr)
        return 1
    finally:
        service.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
