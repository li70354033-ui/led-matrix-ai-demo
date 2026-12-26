"""与纸面规格、现有工位工具、D1 正视图分别对照。所有测试均离线。"""

import struct
import unittest
from hashlib import sha256
from xml.etree import ElementTree

from tools import patterns
from .panel import Content, DEFAULT_TEXT, FRAME_US, Panel, SAVE_FRAMES
from .render import FONT_PATH, ROOT, Matrix16, Motion, Strip

GOOD = dict(supply_ok=True, current_ok=True, quiet_ms=100, permission=True, arm_fb=True)
GOLDEN = "e8156dab5cc69024a077c3364933ccdc0a69892e81950d79fea30fd16d38b78a"


def capture(panel):
    rows = [panel.tick() for _ in range(16)]
    assert [r.index for r in rows] == list(range(16))
    assert all(r.serial == rows[0].serial for r in rows)
    assert all(r.prefetched == s.data for r, s in zip(rows, rows[1:]))
    return b"".join(r.data for r in rows)


def solid(width):
    return Strip(width, ((1 << width) - 1,) * 16)


class RenderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.font = Matrix16()

    def test_welcome_against_d1_drawing(self):
        image = self.font.text(bytes.fromhex("e6aca2e8bf8e"))
        frame = image.frame()
        self.assertEqual(image.width, 32)
        self.assertEqual(len(frame), 96)
        self.assertEqual(sum(b.bit_count() for b in frame), 117)
        self.assertEqual(sha256(frame).hexdigest(), GOLDEN)
        doc = ElementTree.parse(ROOT / "docs/id-d/front-40.svg")
        dots = [e for e in doc.iter() if e.tag.endswith("circle")]
        self.assertEqual(len(dots), 768)
        dots.sort(key=lambda e: (float(e.get("cy")), float(e.get("cx"))))
        lines = ["".join("#" if dot.get("class") == "on" else "."
                         for dot in dots[i:i+48]) for i in range(0, 768, 48)]
        self.assertEqual(frame, patterns.ascii_to_frame(lines))
        self.assertEqual(image.frame(1_000_000), frame)

    def test_entire_font_against_sequential_lookup(self):
        raw = FONT_PATH.read_bytes()
        self.assertEqual(len(raw), 7016 * 35)
        prev = -1
        for cp, width, bitmap in struct.iter_unpack(">HB32s", raw):
            self.assertGreater(cp, prev)
            self.assertIn(width, (8, 16))
            self.assertEqual(self.font.glyph(cp), (width, bitmap))
            if width == 8:
                self.assertEqual(bitmap[1::2], bytes(16))
            prev = cp

    def test_768_bit_positions_against_station(self):
        for i in range(768):
            x, y = i % 48, i // 48
            reference = patterns.ascii_to_frame(patterns.pattern(f"pixel {x} {y}"))
            self.assertEqual(Strip.bitmap(48, reference).frame(), reference)
            self.assertEqual(reference, (1 << (767-i)).to_bytes(96, "big"))

    def test_bitmap_bounds_and_odd_centering(self):
        item = Strip.bitmap(9, b"\x80\xff" * 16)
        row = "." * 19 + "#.......#" + "." * 20
        self.assertEqual(patterns.frame_to_ascii(item.frame()), [row] * 16)
        largest = Strip.bitmap(4096, b"\xff" * 8192)
        self.assertEqual(largest.frame(4095, Motion(gap=0)), b"\xff" * 96)
        for w, buf in [(0, b""), (4097, b""), (4096, bytes(8191)), (1, bytes(17))]:
            with self.assertRaises(ValueError):
                Strip.bitmap(w, buf)

    def test_auto_scroll_against_reference_windows(self):
        # 人工逐行拼接字库记录，再按可视窗口取字符串，与整数位移实现交叉核对。
        records = {chr(cp): (w, bitmap) for cp, w, bitmap in
                   struct.iter_unpack(">HB32s", FONT_PATH.read_bytes())}
        for text in ("欢迎AB", "欢迎ABC", "欢迎欢迎"):
            image = self.font.text(text.encode())
            lines = []
            for y in range(16):
                line = ""
                for c in text:
                    w, bitmap = records[c]
                    line += "".join(f"{b:08b}" for b in bitmap[2*y:2*y+2])[:w]
                lines.append(line.replace("1", "#").replace("0", "."))
            for sign, direction in [(1, "left"), (-1, "right")]:
                motion = Motion(direction=direction)
                for step in range(image.width + 17):
                    if image.width == 48:
                        expected = lines
                    else:
                        i = sign * step % (image.width + 16)
                        expected = [((s + "."*16)*2)[i:i+48] for s in lines]
                    self.assertEqual(patterns.frame_to_ascii(image.frame(step, motion)),
                                     expected)

    def test_short_forced_single_copy_both_directions(self):
        for w in (1, 8, 16, 32, 40, 47, 48):
            image = solid(w)
            for gap in (0, 16):
                for direction in ("left", "right"):
                    motion = Motion(force=True, gap=gap, direction=direction)
                    period = w + 47 + gap
                    self.assertEqual(image.frame(period, motion), image.frame())
                    blanks = 0
                    for step in range(period):
                        frame = image.frame(step, motion)
                        blanks += not any(frame)
                        row = patterns.frame_to_ascii(frame)[0]
                        self.assertLessEqual(row.count("#"), w)
                        self.assertNotIn(".", row.strip("."))
                    self.assertEqual(blanks, gap)

    def test_controls_and_elapsed_time(self):
        for speed in (30, 59, 60, 119, 120):
            m = Motion(speed=speed)
            self.assertEqual(m.step_at(999_999), speed - 1)
            self.assertEqual(m.step_at(60_000_000), speed * 60)
        for args in [dict(speed=29), dict(speed=121), dict(direction="up"),
                     dict(gap=-1), dict(gap=4097), dict(force=1)]:
            with self.assertRaises(ValueError):
                Motion(**args)
        for brightness in [-1, 9, 15]:
            with self.assertRaisesRegex(ValueError, "brightness"):
                Content(solid(1), brightness=brightness)

    def test_utf8_limit_in_bytes(self):
        self.assertEqual(self.font.text(DEFAULT_TEXT * 24).width, 768)
        self.assertEqual(self.font.text(b"X"*1024).width, 8192)
        self.assertEqual(self.font.text(("欢"*341+"A").encode()).width, 5464)
        with self.assertRaisesRegex(ValueError, "too_long"):
            self.font.text(("欢"*341+"AB").encode())


class PanelTests(unittest.TestCase):
    def setUp(self):
        self.font = Matrix16()
        self.panel = Panel(self.font)
        self.panel.set_online(True)
        self.assertEqual(self.panel.authorize(**GOOD), "primed")
        self.welcome = self.font.text(DEFAULT_TEXT).frame()

    def test_power_gates_and_reauthorization(self):
        p = Panel(self.font)
        self.assertIsNone(p.tick())
        p.set_online(True)
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "blocked")
        for changes, result in [({"quiet_ms": 99}, "settling"),
                                ({"permission": False}, "blocked"),
                                ({"supply_ok": "unknown"}, "blocked"),
                                ({"current_ok": None}, "current_fault"),
                                ({"current_ok": False}, "current_fault"),
                                ({"supply_ok": False}, "blocked")]:
            self.assertEqual(p.authorize(**(GOOD | changes)), result)
            self.assertIsNone(p.tick())
        p.authorize(**GOOD)
        self.assertEqual(p.tick().index, 0)
        p.authorize(**(GOOD | {"supply_ok": False}))
        self.assertIsNone(p.tick())
        self.assertIsNone(p.active)
        p.authorize(**GOOD)
        self.assertEqual(capture(p), self.welcome)

    def test_row_15_prefetch_row_0_publish_and_late_arrival(self):
        p = self.panel
        p.mode("local")
        for y in range(15):
            self.assertEqual(p.tick().data, self.welcome[6*y:6*y+6])
        first = p.active
        self.assertEqual(p.local(Content(solid(48))), "queued")
        last = p.tick()
        self.assertTrue(last.completed)
        self.assertEqual(last.prefetched, b"\xff"*6)
        self.assertIs(p.active, first)
        p.local(Content(solid(8)))
        row0 = p.tick()
        self.assertEqual(row0.data, last.prefetched)
        self.assertNotEqual(p.active.serial, first.serial)
        self.assertEqual(p.state, "scanning")
        for _ in range(14):
            self.assertEqual(p.tick().data, b"\xff"*6)
        self.assertEqual(p.state, "scanning")
        self.assertTrue(p.tick().completed)
        self.assertEqual(p.state, "displaying")
        self.assertEqual(capture(p), solid(8).frame())

    def test_transfer_fault_cancels_partial_picture(self):
        p = self.panel
        p.cloud(p.topic, DEFAULT_TEXT * 2)
        capture(p)
        p.tick()
        self.assertIsNone(p.tick(transfer_ok=False))
        self.assertEqual((p.missed_rows, p.state), (1, "missed_row"))
        self.assertIsNone(p.tick())
        p.authorize(**GOOD)
        self.assertEqual(capture(p), self.welcome)

    def test_topic_isolation_and_missing_input(self):
        a, b = self.panel, Panel(self.font, topic="matrixBtext")
        b.authorize(**GOOD)
        b.set_online(True)
        payload = DEFAULT_TEXT * 2
        self.assertEqual(a.cloud(a.topic, payload), "queued")
        self.assertEqual(b.cloud(a.topic, payload), "topic")
        original = a.pending
        for data, code in [(b"", "empty"), (b"   ", "empty"), (b"\xc0\xaf", "bad_utf8"),
                           (DEFAULT_TEXT[:-1], "bad_utf8"), (b"\0", "control"),
                           (b"\r\n", "control"), ("🧪".encode(), "missing_glyph"),
                           (b"A"*1025, "too_long")]:
            self.assertEqual(a.cloud(a.topic, data), code)
            self.assertIs(a.pending, original)
        self.assertEqual(capture(a), capture(b))
        self.assertEqual(capture(a), self.font.text(payload).frame())
        self.assertEqual(capture(b), self.welcome)

    def test_network_drop_keeps_scroll_and_does_not_replay(self):
        p = self.panel
        payload = DEFAULT_TEXT * 2
        p.cloud(p.topic, payload)
        capture(p)
        p.cloud(p.topic, DEFAULT_TEXT)
        p.set_online(False)
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "offline")
        self.assertIsNone(p.pending)
        image = self.font.text(payload)
        for i in range(201):
            if i == 50:
                p.set_online(True)
                self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT, retained=True), "retained")
            self.assertEqual(capture(p), image.frame(i * FRAME_US * 60 // 1_000_000))

    def test_local_and_test_have_priority(self):
        p = self.panel
        p.cloud(p.topic, DEFAULT_TEXT * 2)
        p.mode("local")
        self.assertIsNone(p.pending)
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "busy")
        p.local(Content(solid(8)))
        p.mode("normal")
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "busy")
        capture(p)
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "busy")
        self.assertEqual(capture(p), solid(8).frame())
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "queued")
        p.mode("test")
        self.assertEqual(p.cloud(p.topic, DEFAULT_TEXT), "busy")
        self.assertEqual(p.local(Content(solid(1))), "busy")
        p.test_pattern(solid(48))
        capture(p)
        self.assertEqual(capture(p), b"\xff"*96)
        p.mode("normal")
        capture(p)
        self.assertEqual(capture(p), solid(8).frame())

    def test_brightness_zero_disables_oe(self):
        p = self.panel
        p.mode("local")
        p.local(Content(solid(48), brightness=0))
        capture(p)
        self.assertFalse(any(p.tick().oe_allowed for _ in range(16)))

    def test_save_coalescing_and_restore_with_settings(self):
        p = self.panel
        p.mode("local")
        settings = Content(solid(8), Motion(120, "right", 7, True), 8)
        p.local(settings)
        capture(p)
        for _ in range(SAVE_FRAMES-1):
            capture(p)
        self.assertIsNone(p.saved)
        capture(p)
        self.assertEqual(p.saved, settings)
        for _ in range(10):
            capture(p)
        self.assertEqual(p.save_count, 1)
        reboot = Panel(self.font, saved=p.saved)
        self.assertIsNone(reboot.tick())
        reboot.authorize(**GOOD)
        self.assertEqual(capture(reboot), settings.image.frame())
        self.assertEqual(reboot.active.content, settings)
        reboot.set_online(True)
        reboot.cloud(reboot.topic, DEFAULT_TEXT)
        capture(reboot)
        for i in range(30):
            expected = self.font.text(DEFAULT_TEXT).frame(i * 120 // 200, settings.motion)
            self.assertEqual(capture(reboot), expected)
        self.assertEqual(reboot.active.content.brightness, 8)
        self.assertEqual(reboot.saved, settings)


if __name__ == "__main__":
    unittest.main()
