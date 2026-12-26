"""Compile the real C renderer and compare against D1's independent Python model.

    python -B -X utf8 -m unittest -v firmware19d.host_sim.test_d1_render

Requires a C11 compiler. The temporary shared library only substitutes the linked
font pointer/size. No IDF, MCU, serial port or permanent build products needed.
"""
import ctypes as c
from hashlib import sha256
import os
from pathlib import Path
import random
import shutil
import struct
import subprocess
import tempfile
import unittest

from .panel import DEFAULT_TEXT
from .render import FONT_PATH, Matrix16, Motion, ROOT, Strip

MAIN = Path(__file__).resolve().parents[1] / "main"
FRAME = c.c_uint8 * 96
STORE = c.c_uint8 * (1024 * 16)


class Image(c.Structure):
    _fields_ = [("pixels", c.c_void_p), ("bytes", c.c_size_t), ("width", c.c_uint)]


class Move(c.Structure):
    _fields_ = [("speed", c.c_uint), ("gap", c.c_uint),
                ("right", c.c_bool), ("force", c.c_bool)]


def cleanup_render_fixture(temp):
    # On Windows a compiler or scanner may briefly retain the working directory
    # after DLL unload. Retry sharing violations only. Never suppress a failure.
    import time
    for attempt in range(7):
        try:
            temp.cleanup()
            return
        except PermissionError as exc:
            if getattr(exc, "winerror", None) != 32 or attempt == 6:
                raise
            time.sleep(0.04 * 2**attempt)


def compile_library(tmp):
    (tmp / "host.c").write_text(
        '#include "d1_render.h"\n'
        'const uint8_t *d1_test_matrix16;\n'
        'size_t d1_test_matrix16_bytes;\n', encoding="ascii")
    if os.name == "nt" and (shutil.which("cl") or not os.environ.get("CC")):
        (tmp / "host.def").write_text(
            "EXPORTS\n d1_render_text\n d1_render_normalize\n d1_render_bitmap\n d1_render_frame\n"
            " d1_render_welcome\n d1_render_reason\n d1_test_matrix16 DATA\n"
            " d1_test_matrix16_bytes DATA\n", encoding="ascii")
        env = dict(os.environ, D1_SOURCE=str(MAIN))
        setup = ""
        if not shutil.which("cl"):
            vswhere = (Path(os.environ["ProgramFiles(x86)"]) /
                       "Microsoft Visual Studio/Installer/vswhere.exe")
            root = subprocess.check_output(
                [str(vswhere), "-latest", "-products", "*", "-requires",
                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
                 "-property", "installationPath", "-utf8"]).decode("utf-8-sig").strip()
            vc = Path(root) / "VC/Auxiliary/Build/vcvars64.bat"
            if not vc.is_file():
                raise RuntimeError("MSVC x64 Build Tools unavailable")
            env["D1_VC"] = str(vc)
            setup = 'call "%D1_VC%" >nul || exit /b 1\n'
        (tmp / "build.cmd").write_text(
            "@echo off\n" + setup +
            'cl /nologo /std:c11 /utf-8 /O2 /W4 /WX /DD1_RENDER_HOST_TEST /LD '
            '/I"%D1_SOURCE%" "%D1_SOURCE%\\d1_render.c" host.c '
            '/link /DEF:host.def /OUT:host.dll\n', encoding="ascii")
        subprocess.run(["cmd.exe", "/d", "/c", "build.cmd"], cwd=tmp, env=env, check=True)
        return tmp / "host.dll"
    output = tmp / ("host.dll" if os.name == "nt" else "host.so")
    subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-Wall", "-Wextra",
                    "-Werror", "-O2", "-fPIC", "-shared", "-DD1_RENDER_HOST_TEST",
                    "-I", str(MAIN), str(MAIN / "d1_render.c"), "host.c",
                    "-o", str(output)], cwd=tmp, check=True)
    return output


class RenderC(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.font = Matrix16()  # Includes whole-file SHA-256 verification.
        cls.raw = FONT_PATH.read_bytes()
        cls.data = c.create_string_buffer(cls.raw)
        temp = tempfile.TemporaryDirectory(prefix="d1-render-")
        cls.addClassCleanup(cleanup_render_fixture, temp)
        lib = cls.lib = c.CDLL(str(compile_library(Path(temp.name))))
        if os.name == "nt":
            from _ctypes import FreeLibrary
            cls.addClassCleanup(FreeLibrary, lib._handle)
        c.c_void_p.in_dll(lib, "d1_test_matrix16").value = c.addressof(cls.data)
        cls.nbytes = c.c_size_t.in_dll(lib, "d1_test_matrix16_bytes")
        cls.nbytes.value = len(cls.raw)
        ptr, n, uint = c.c_void_p, c.c_size_t, c.c_uint
        for name, args, result in [
            ("text", [c.POINTER(Image), ptr, n, ptr, n], c.c_int),
            ("normalize", [ptr, c.POINTER(n), ptr, n, c.POINTER(uint)], c.c_int),
            ("bitmap", [c.POINTER(Image), uint, ptr, n], c.c_int),
            ("frame", [c.POINTER(Image), c.POINTER(Move), c.c_uint64, ptr], c.c_int),
            ("welcome", [ptr], c.c_bool), ("reason", [c.c_int], c.c_char_p)
        ]:
            fn = getattr(lib, "d1_render_" + name)
            fn.argtypes, fn.restype = args, result

    def setUp(self):
        self.image = Image()
        self.storage = STORE()
        self.frame = FRAME()

    def reason(self, code):
        return self.lib.d1_render_reason(code).decode()

    def text(self, payload, cap=None):
        result = self.lib.d1_render_text(self.image, self.storage,
                                         len(self.storage) if cap is None else cap,
                                         payload, len(payload))
        return self.reason(result)

    def render(self, us=0, motion=None):
        m = None if motion is None else Move(motion.speed, motion.gap,
                                             motion.direction == "right", motion.force)
        result = self.lib.d1_render_frame(self.image, m, us, self.frame)
        self.assertEqual(result, 0, self.reason(result))
        return bytes(self.frame)

    def test_d119_approved_typography(self):
        # Fixed SHA-256 of each row-major 96-byte D1-19-UX candidate frame.
        examples = (
            ("AI时代", 48, "fd7c725be35343690e73dd42e512d189d27af674656909b8fd4bb47dcc73dc3e"),
            ("ai时代", 48, "b4b97f088d5621ef224b7c60bd16fa2fd774eb62d38a8dc4ea3bcb5609dde198"),
            ("A1B2", 32, "d52221eb4307f2f9901817924d2d932dbe99987e0d773914c4cd76ac80c09ef6"),
            ("01234", 40, "dc82673558516559bd2cf7b1163ad612bf777b84e928e0a946289646a3e45b4e"),
            ("2026", 32, "a2521aa1f4d23bc0adb363cfb09a81fa43e3b4b8d14cb1b85e2d9c851bfa0608"),
            ("56789", 40, "2f8be87aa20dd4c2328b1d1b373d41aa9f089d8be2cdc2f5d2ecd195fbfb23c8"),
            ("AI", 16, "a7ed0c7ab005164d157b93be06eedee13ca8627a6ed71308e2c93c408e6c35bb"),
            ("ai", 16, "db1ea37de32db3743ec5e9211fd7e83debf089d0fa2cf5b9283a5a1ef1d6c0a8"),
            ("123456", 48, "9190fd0c1a2c972494201e209f24ac57eed954cb77227188876a36e27c1a3c94"),
            ("欢迎AI", 48, "28fa9588757f9645f40ae661de69f1d334ab8db7bddcc79b4f107d469215bf5e"),
        )
        for value, width, digest in examples:
            with self.subTest(text=value):
                self.assertEqual(self.text(value.encode()), "ok")
                self.assertEqual(self.image.width, width)
                self.assertEqual(sha256(self.render()).hexdigest(), digest)

    def test_d119_alphabet_and_no_chinese_regression(self):
        from ..font import build as font_builder
        import string
        old = font_builder.BASE.read_bytes()
        self.assertEqual(self.raw, font_builder.build(old))
        wanted = set(string.ascii_letters + string.digits)
        changed = set()
        mask_set = set()
        for (cp, w, *rows), (old_cp, old_w, *old_rows) in zip(
            struct.iter_unpack(">HB16H", self.raw), struct.iter_unpack(">HB16H", old)
        ):
            self.assertEqual((cp, w), (old_cp, old_w))
            if old_rows == rows:
                continue
            char = chr(cp)
            changed.add(char)
            self.assertEqual(w, 8)
            self.assertEqual(rows[0] | rows[15], 0)
            self.assertFalse(any(r & 0x1ff for r in rows))  # 1px right gutter
            self.assertNotIn(tuple(rows), mask_set, char)
            mask_set.add(tuple(rows))
            if char.isupper() or char.isdigit():
                self.assertTrue(all(rows[1:15]), char)
            if char in "acegmnopqrsuvwxyz":
                self.assertFalse(any(rows[:5]), char)
                self.assertTrue(rows[5] and rows[14], char)
        self.assertEqual(changed, wanted)

    def test_welcome_and_mixed_width(self):
        self.assertTrue(self.lib.d1_render_welcome(self.frame))
        expected = self.font.text(DEFAULT_TEXT).frame()
        self.assertEqual(bytes(self.frame), expected)
        self.assertEqual(sum(b.bit_count() for b in expected), 117)
        self.assertEqual(sha256(self.frame).hexdigest(),
                         "e8156dab5cc69024a077c3364933ccdc0a69892e81950d79fea30fd16d38b78a")
        for msg in (DEFAULT_TEXT, b"X"*144, DEFAULT_TEXT*24, "A 中Ｂ".encode(),
                    "  欢迎AB ".encode(), "欢迎ABC".encode(), "   $　".encode()):
            item = self.font.text(msg)
            self.assertEqual(self.text(msg), "ok")
            self.assertEqual(self.image.width, item.width)
            for us in (0, 16666, 16667, 999999, 1000000, 19123456789, 2**64-1):
                self.assertEqual(self.render(us), item.frame(Motion().step_at(us)))

    def test_all_glyph_records(self):
        total = 0
        for cp, width, bits in struct.iter_unpack(">HB32s", self.raw):
            # Prefix ensures single-space glyphs pass nonblank validation.
            self.assertEqual(self.text(("X"+chr(cp)).encode()), "ok")
            self.assertEqual(self.image.width, 8+width)
            stride = 1 + width//8
            self.assertEqual(self.image.bytes, 16*stride)
            self.assertEqual(bytes(self.storage[1:16*stride:stride]), bits[::2])
            if width == 16:
                self.assertEqual(bytes(self.storage[2:16*stride:stride]), bits[1::2])
            total += 1
        self.assertEqual(total, 7016)

    def test_cloud_lengths_frames_and_maximum_storage(self):
        for payload in (b"A"*145, b"X"*512+b"Y", b"A"*1023+b"Z",
                        ("欢"*341).encode(), ("欢"*341+"Z").encode()):
            self.assertEqual(self.text(payload), "ok")
            item = self.font.text(payload)
            self.assertEqual(self.image.width, item.width)
            self.assertEqual(self.image.bytes, item.width*2)
            m = Motion(speed=30, gap=53)
            for step in (0, 4095, 4096, item.width - 48, item.width - 1,
                         item.width, item.width + 5, item.width + 53):
                self.assertEqual(self.render((step*1000000+29)//30, m), item.frame(step, m))
        self.assertEqual(self.text(b"Z"*1024, 16383), "capacity")
        self.assertEqual(self.text(b"Z"*1024), "ok")
        self.assertEqual(self.image.bytes, 16384)
        self.image.width = 8193
        self.assertEqual(self.reason(self.lib.d1_render_frame(self.image, None, 0, self.frame)), "width")

    def test_cloud_normalize_in_place_and_separate(self):
        for raw, expected, count in (("欢迎", "欢迎", 0), ("😀欢🧪迎", "?欢?迎", 2),
                                     ("?", "?", 0), ("Z"*1024, "Z"*1024, 0),
                                     ("欢"*341+"A", "欢"*341+"A", 0),
                                     ("😀"*255+"ABCD", "?"*255+"ABCD", 255)):
            payload = raw.encode()
            if count:
                self.assertEqual(self.text(payload), "missing_glyph")
            for in_place in (True, False):
                buf = c.create_string_buffer(payload, 1025)
                buf[1024] = b"!"
                n, replacements = c.c_size_t(9900), c.c_uint(9900)
                result = self.lib.d1_render_normalize(buf, c.byref(n), buf if in_place else payload,
                                                       len(payload), c.byref(replacements))
                self.assertEqual(self.reason(result), "ok")
                self.assertEqual(replacements.value, count)
                self.assertEqual(buf[:n.value], expected.encode())
                self.assertEqual(buf[1024], b"!")
                self.assertEqual(self.text(buf[:n.value]), "ok")

    def test_cloud_rejections_leave_previous_message(self):
        buf = c.create_string_buffer(b"preserved", 1024)
        n, replacements = c.c_size_t(9), c.c_uint(2)
        for payload, reason in ((b"A"*1025, "too_long"), (("欢"*341+"AB").encode(), "too_long"),
                                (("A"+"😀"*256).encode(), "too_long"), (b"", "empty"),
                                (" 　".encode(), "empty"), ("  😀 　".encode(), "missing_glyph"),
                                ("😀🧪".encode(), "missing_glyph"), ("A😀\n".encode(), "control"),
                                (b"X\0", "control"), ("😀".encode()+b"\xff", "bad_utf8"),
                                (b"Z"*1023+b"\xe4", "bad_utf8")):
            result = self.lib.d1_render_normalize(buf, c.byref(n), payload, len(payload),
                                                   c.byref(replacements))
            self.assertEqual(self.reason(result), reason)
            self.assertEqual(bytes(buf), b"preserved"+bytes(1015))
            self.assertEqual((n.value, replacements.value), (9, 2))

    def test_utf8_errors_preserve_previous(self):
        self.assertEqual(self.text(DEFAULT_TEXT), "ok")
        before = bytes(self.image), bytes(self.storage)
        bad = [b"", b" ", "\u3000\u2005\u00a0".encode(), b"x"*1025, DEFAULT_TEXT*171,
               b"z\x00X", b"\x80", b"\xc0\x80", b"\xc1\xaf", b"\xc2",
               b"\xe0\x80\x80", b"\xe6\xac", b"\xed\xa0\x80", b"\xed\xbf\xbf",
               b"\xf4\x90\x80\x80", b"\xf5\x80\x80\x80", b"\xf0\x80\x80\x80",
               b"\xf0\x90\x80", b"\xe3\x20\xa0", b"\xc2\xa0", b"\xff", b"A"*1023+b"\xe4",
               "🙂".encode(), "\U0010ffff".encode(), "\U00010000".encode(),
               "🙂\x00".encode(), "🙂".encode()+b"\xff", b"\n\x80"]
        bad += [chr(cp).encode() for cp in (*range(32), *range(127,160), 0x2028, 0x2029)]
        for msg in bad:
            with self.assertRaises(ValueError) as failure:
                self.font.text(msg)
            self.assertEqual(self.text(msg), str(failure.exception), repr(msg))
            self.assertEqual((bytes(self.image), bytes(self.storage)), before)
        self.assertEqual(self.text(DEFAULT_TEXT, 63), "capacity")
        self.assertEqual((bytes(self.image), bytes(self.storage)), before)
        self.assertEqual(self.render(), self.font.text(DEFAULT_TEXT).frame())

    def test_motion_against_independent_model(self):
        rng = random.Random(716)
        for width in (1, 7, 8, 9, 16, 32, 40, 47, 48, 49, 56, 65, 4095, 4096):
            payload = rng.randbytes(16*((width+7)//8))
            item = Strip.bitmap(width, payload)
            self.assertEqual(self.lib.d1_render_bitmap(self.image, width, payload, len(payload)), 0)
            self.assertEqual(self.render(), item.frame())
            for speed, gap in ((30, 0), (59, 16), (120, 4096)):
                for direction in ("left", "right"):
                    m = Motion(speed, direction, gap, True)
                    period = width + gap + (47 if width <= 48 else 0)
                    steps = list(range(min(period, 120))) + [period-1,period,period+1]
                    for step in steps:
                        us = (step*1000000+speed-1)//speed
                        self.assertEqual(self.render(us,m), item.frame(step,m),
                                         (width, speed, gap, direction, step))
                    us = 2**64-1
                    self.assertEqual(self.render(us,m), item.frame(m.step_at(us),m))

    def test_bounds_corruption_and_black_fallback(self):
        self.assertEqual(self.text(DEFAULT_TEXT), "ok")
        before = bytes(self.image)
        for width, buf, code in ((0,b"", "width"), (4097,b"", "width"),
                                 (1,b"x"*15, "length"), (4096, b"x"*8193,"length")):
            status = self.lib.d1_render_bitmap(self.image, width, buf, len(buf))
            self.assertEqual(self.reason(status), code)
            self.assertEqual(bytes(self.image), before)
        saved = self.render()
        for speed,gap,code in ((29,16,"speed"),(121,16,"speed"),(60,4097,"gap")):
            m = Move(speed, gap, False, False)
            status = self.lib.d1_render_frame(self.image,m,0,self.frame)
            self.assertEqual(self.reason(status),code)
            self.assertEqual(bytes(self.frame),saved)
        self.nbytes.value -= 1
        try:
            self.assertEqual(self.text(DEFAULT_TEXT), "font_integrity")
            self.assertFalse(self.lib.d1_render_welcome(self.frame))
            self.assertEqual(bytes(self.frame), bytes(96))
        finally:
            self.nbytes.value = len(self.raw)


if __name__ == "__main__":
    unittest.main()
