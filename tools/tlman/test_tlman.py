#!/usr/bin/env python3
"""TLMan tests: protocol codec, fake Box App, MCP, preset files."""
import json
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tlman


def sample_values():
    return {
        "rec_time": 0.5, "rec_mode": 1, "loop_count": 16,
        "threshold": -6, "fade": 4, "delay_time": 200, "tail": 10000,
        "delay_on": 0, "delay_char": 4, "octave": -12,
        "reverb_type": 5, "reverb_tail": 0, "reverb_on": 0,
    }


class CodecTest(unittest.TestCase):
    def test_values_round_trip_edges(self):
        values = sample_values()
        self.assertEqual(tlman.decode_values(tlman.encode_values(values)),
                         values)

    def test_values_round_trip_defaults(self):
        values = {p[0]: p[4] for p in tlman.PARAMS}
        decoded = tlman.decode_values(tlman.encode_values(values))
        for key, value in values.items():
            self.assertEqual(decoded[key], value, key)

    def test_fractional_scaling(self):
        values = sample_values()
        values.update({"rec_time": 1.234, "threshold": -36.25,
                       "delay_time": 55.5})
        decoded = tlman.decode_values(tlman.encode_values(values))
        self.assertAlmostEqual(decoded["rec_time"], 1.234)
        self.assertAlmostEqual(decoded["threshold"], -36.25)
        self.assertAlmostEqual(decoded["delay_time"], 55.5)

    def test_frame_round_trip_and_checksum(self):
        frame = tlman.build_frame(tlman.CMD_WRITE_SLOT, 9,
                                  bytes([2]) + tlman.encode_values(
                                      sample_values()))
        self.assertEqual(frame[0], 0xF0)
        self.assertEqual(frame[-1], 0xF7)
        cmd, seq, payload = tlman.parse_frame(frame)
        self.assertEqual((cmd, seq), (tlman.CMD_WRITE_SLOT, 9))
        self.assertEqual(payload[0], 2)
        broken = bytearray(frame)
        broken[8] ^= 1
        self.assertIsNone(tlman.parse_frame(bytes(broken)))


class FakeBoxTest(unittest.TestCase):
    def setUp(self):
        self.transport = tlman.FakeTransport()
        self.lt = tlman.LoopTail(self.transport, timeout=1.0)

    def test_current_list_save_load(self):
        current = self.lt.current()
        self.assertIsNone(current["current_preset"])
        self.assertEqual(current["values"]["rec_time"], 2.0)
        self.assertEqual(current["described"]["reverb_type"]["choice"],
                         "HALL")
        listing = self.lt.list_slots()
        self.assertEqual(len(listing["slots"]), 8)
        self.assertFalse(any(s["used"] for s in listing["slots"]))
        self.lt.set_current(sample_values())
        self.lt.save_current(1)
        self.lt.set_current({p[0]: p[4] for p in tlman.PARAMS})
        self.lt.load_slot(1)
        self.assertEqual(self.lt.current()["values"], sample_values())
        self.assertEqual(self.lt.current()["current_preset"], 1)

    def test_write_read_slot(self):
        self.lt.write_slot(8, sample_values())
        read = self.lt.read_slot(8)
        self.assertTrue(read["used"])
        self.assertEqual(read["values"], sample_values())

    def test_empty_and_bad_slot(self):
        with self.assertRaises(tlman.TlmanError):
            self.lt.load_slot(3)
        with self.assertRaises(tlman.TlmanError):
            self.lt.read_slot(9)


class PresetFileTest(unittest.TestCase):
    def test_round_trip(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "preset.json")
            tlman.save_preset_file(path, "Test Preset", sample_values())
            loaded = tlman.load_preset_file(path)
            self.assertEqual(loaded["name"], "Test Preset")
            self.assertEqual(loaded["values"], sample_values())


class BoxPresetsTest(unittest.TestCase):
    def test_list_read_load_backup_restore(self):
        calls = []

        def runner(operation, request=None):
            calls.append((operation, request))
            if operation == "view":
                return {"presets": [
                    {"slot": i, "name": "P%d" % (i + 1), "used": True,
                     "shape": "factory", "summary": "x"}
                    for i in range(50)],
                    "status": {"active_preset": None}}
            return {"ok": True}

        box = tlman.BoxPresets(runner=runner)
        listing = box.list_slots()
        self.assertEqual(len(listing["slots"]), 50)
        self.assertEqual(listing["slots"][48]["slot"], 49)
        self.assertEqual(box.read_slot(49)["name"], "P49")
        box.load_slot(49)
        box.backup("/tmp/box-backup.bin")
        box.restore_slot("/tmp/box-backup.bin", 49)
        self.assertIn(("load", {"preset": 49}), calls)
        self.assertIn(("backup", {"path": "/tmp/box-backup.bin"}), calls)
        self.assertIn(("restore_plan",
                       {"path": "/tmp/box-backup.bin", "preset": 49}), calls)
        self.assertIn(("restore",
                       {"path": "/tmp/box-backup.bin", "preset": 49}), calls)


class McpTest(unittest.TestCase):
    def setUp(self):
        self.service = tlman.Service(
            transport_factory=lambda: tlman.FakeTransport(),
            box=tlman.BoxPresets(runner=lambda op, req=None: {"ok": True}))

    def call(self, message):
        return tlman.mcp_handle(self.service, message)

    def test_initialize_and_tools_list(self):
        reply = self.call({"jsonrpc": "2.0", "id": 1, "method": "initialize",
                           "params": {"protocolVersion": "2024-11-05"}})
        self.assertEqual(reply["result"]["serverInfo"]["name"], "tlman")
        reply = self.call({"jsonrpc": "2.0", "id": 2,
                           "method": "tools/list"})
        names = [t["name"] for t in reply["result"]["tools"]]
        for expected in ("loop_tail_current", "loop_tail_read_slot",
                         "loop_tail_write_slot", "loop_tail_load_slot",
                         "box_list_slots", "box_backup", "box_restore_slot"):
            self.assertIn(expected, names)

    def test_tools_call_with_fake_transport(self):
        reply = self.call({"jsonrpc": "2.0", "id": 3, "method": "tools/call",
                           "params": {"name": "loop_tail_save_current",
                                      "arguments": {"slot": 1}}})
        self.assertFalse(reply["result"]["isError"])
        result = json.loads(reply["result"]["content"][0]["text"])
        self.assertEqual(result["slot"], 1)
        reply = self.call({"jsonrpc": "2.0", "id": 4, "method": "tools/call",
                           "params": {"name": "loop_tail_read_slot",
                                      "arguments": {"slot": 1}}})
        result = json.loads(reply["result"]["content"][0]["text"])
        self.assertTrue(result["used"])

    def test_unknown_tool_and_tool_error(self):
        reply = self.call({"jsonrpc": "2.0", "id": 5, "method": "tools/call",
                           "params": {"name": "nope", "arguments": {}}})
        self.assertIn("error", reply)
        reply = self.call({"jsonrpc": "2.0", "id": 6, "method": "tools/call",
                           "params": {"name": "loop_tail_load_slot",
                                      "arguments": {"slot": 2}}})
        self.assertTrue(reply["result"]["isError"])


if __name__ == "__main__":
    unittest.main()
