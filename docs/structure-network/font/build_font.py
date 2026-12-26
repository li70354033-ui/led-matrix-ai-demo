"""Regenerate Matrix 16 from a pinned font release, or verify both local copies offline."""
import argparse
import base64
import gzip
import hashlib
import io
from pathlib import Path
import struct
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parent
URL = "https://unifoundry.com/pub/unifont/unifont-16.0.04/font-builds/unifont-16.0.04.hex.gz"
SOURCE_SHA256 = "f9c8c7802453f47be02677176aeac2342ee96d354fad7a26cedcce48e68e1d9f"
MATRIX_SHA256 = "e17368571f4401a235efac41a9265fd17dad840abeb854d6b09faaa250b08ffe"
RECORD = struct.Struct(">HB32s")
BIN = ROOT / "matrix16.bin"
JS = ROOT / "font.js"


def codepoints():
    han = set()
    for high in range(0xB0, 0xF8):
        for low in range(0xA1, 0xFF):
            try:
                han.add(ord(bytes((high, low)).decode("gb2312")))
            except UnicodeDecodeError:
                continue
    if len(han) != 6763:
        raise ValueError("Unexpected GB2312 mapping")
    return han | set(range(32, 127)) | set(range(0x3000, 0x3040)) | set(range(0xFF01, 0xFF5F))


def build(source):
    if hashlib.sha256(source).hexdigest() != SOURCE_SHA256:
        raise ValueError("Source checksum mismatch")
    targets = codepoints()
    records = {}
    with gzip.GzipFile(fileobj=io.BytesIO(source)) as stream:
        for line in stream:
            key, text = line.strip().split(b":")
            cp = int(key, 16)
            if cp not in targets:
                continue
            bitmap = bytes.fromhex(text.decode("ascii"))
            if cp in records or len(bitmap) not in (16, 32):
                raise ValueError(f"Invalid or duplicate glyph U+{cp:04X}")
            width = len(bitmap) // 2
            if width == 8:
                padded = bytearray(32)
                padded[::2] = bitmap
                bitmap = padded
            records[cp] = RECORD.pack(cp, width, bitmap)
    if records.keys() != targets:
        raise ValueError(f"Missing codepoints: {targets - records.keys()}")
    return b"".join(records[key] for key in sorted(records))


def javascript(data):
    return b"window.MATRIX_FONT='" + base64.b64encode(data) + b"';\n"


def check(data, js):
    if hashlib.sha256(data).hexdigest() != MATRIX_SHA256:
        raise ValueError("Matrix 16 checksum mismatch")
    targets = sorted(codepoints())
    if len(data) != len(targets) * RECORD.size or js.replace(b"\r\n", b"\n") != javascript(data):
        raise ValueError("Unexpected file length or browser data")
    for expected, (cp, width, bitmap) in zip(targets, RECORD.iter_unpack(data)):
        if cp != expected or width != (8 if cp < 127 or cp == 0x303F else 16):
            raise ValueError(f"Invalid codepoint or width at U+{expected:04X}")
        if width == 8 and any(bitmap[1::2]):
            raise ValueError(f"Invalid right padding at U+{cp:04X}")
        if any(bitmap) != (cp not in (0x20, 0x3000)):
            raise ValueError(f"Unexpected blank or visible glyph U+{cp:04X}")
    print(f"OK: {len(targets)} records, {len(data)} bytes, SHA256 {hashlib.sha256(data).hexdigest()}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--check", action="store_true", help="verify existing outputs without downloading")
    group.add_argument("--source", type=Path, help="use a local copy of unifont-16.0.04.hex.gz")
    args = parser.parse_args()
    if args.check:
        check(BIN.read_bytes(), JS.read_bytes())
        return
    if args.source:
        source = args.source.read_bytes()
    else:
        with urlopen(URL, timeout=45) as response:
            source = response.read(2 * 1024 * 1024)
    data = build(source)
    js = javascript(data)
    check(data, js)
    BIN.write_bytes(data)
    JS.write_bytes(js)


if __name__ == "__main__":
    main()
