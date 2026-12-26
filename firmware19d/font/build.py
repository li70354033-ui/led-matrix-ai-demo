"""Build D1 Matrix 19 from the pinned Matrix 16 subset. Pure Python 3.10+.

Keep 35-byte records so the C firmware and both local web pages read the
same bytes. Only ASCII letters and digits are replaced. See OFL-1.1.txt.
"""
from hashlib import sha256
from pathlib import Path
from struct import Struct
from string import ascii_letters, digits
import argparse

HERE = Path(__file__).resolve().parent
BASE = HERE.parents[1] / 'docs/structure-network/font/matrix16.bin'
BASE_SHA = "e17368571f4401a235efac41a9265fd17dad840abeb854d6b09faaa250b08ffe"
RECORD = Struct(">HB16H")
# Hand-drawn seven-bit masks, high bit at left. The 8th column is a spacer.
# Rows 0 and 15 remain clear. Cap line at row 1, x-height starts at row 5.
# Digits, A, I, B, a and i reproduce the reviewed prototype exactly.
ART = {
    '0':[30,33,33,33,35,35,37,41,49,49,33,33,33,30],
    '1':[8,24,40,8,8,8,8,8,8,8,8,8,8,62],
    '2':[30,33,33,1,1,2,4,8,16,32,32,32,32,63],
    '3':[30,33,33,1,1,2,12,2,1,1,1,33,33,30],
    '4':[2,6,6,10,10,18,18,34,34,63,2,2,2,2],
    '5':[63,32,32,32,32,62,33,1,1,1,1,33,33,30],
    '6':[14,16,32,32,32,46,49,33,33,33,33,33,33,30],
    '7':[63,1,1,2,2,4,4,8,8,16,16,16,16,16],
    '8':[30,33,33,33,33,33,30,33,33,33,33,33,33,30],
    '9':[30,33,33,33,33,33,33,35,29,1,1,1,2,28],
    'A':[28,34,34,34,34,65,65,65,127,65,65,65,65,65],
    'B':[62,33,33,33,33,33,62,33,33,33,33,33,33,62],
    'C':[30,33,33,32,32,32,32,32,32,32,32,33,33,30],
    'D':[60,34,33,33,33,33,33,33,33,33,33,33,34,60],
    'E':[63,32,32,32,32,32,62,32,32,32,32,32,32,63],
    'F':[63,32,32,32,32,32,62,32,32,32,32,32,32,32],
    'G':[30,33,33,32,32,32,32,39,33,33,33,33,35,29],
    'H':[33,33,33,33,33,33,63,33,33,33,33,33,33,33],
    'I':[62,8,8,8,8,8,8,8,8,8,8,8,8,62],
    'J':[31,2,2,2,2,2,2,2,2,2,2,34,34,28],
    'K':[33,33,34,34,36,40,48,48,40,36,36,34,34,33],
    'L':[32,32,32,32,32,32,32,32,32,32,32,32,32,63],
    'M':[65,65,99,99,85,85,73,73,65,65,65,65,65,65],
    'N':[65,65,97,97,81,81,73,73,69,69,67,67,65,65],
    'O':[30,33,33,33,33,33,33,33,33,33,33,33,33,30],
    'P':[62,33,33,33,33,33,33,62,32,32,32,32,32,32],
    'Q':[28,34,65,65,65,65,65,65,65,65,73,38,28,3],
    'R':[62,33,33,33,33,33,33,62,36,36,34,34,33,33],
    'S':[30,33,33,32,32,16,12,2,1,1,1,33,33,30],
    'T':[127,8,8,8,8,8,8,8,8,8,8,8,8,8],
    'U':[33,33,33,33,33,33,33,33,33,33,33,33,33,30],
    'V':[65,65,65,65,34,34,34,34,20,20,20,20,8,8],
    'W':[65,65,65,65,65,65,65,73,73,73,85,85,34,34],
    'X':[65,65,34,34,20,20,8,8,20,20,34,34,65,65],
    'Y':[65,65,34,34,20,20,8,8,8,8,8,8,8,8],
    'Z':[63,1,1,2,2,4,4,8,8,16,16,32,32,63],
    'a':[0,0,0,0,30,33,1,1,31,33,33,33,35,29],
    'b':[32,32,32,32,46,49,33,33,33,33,33,33,49,46],
    'c':[0,0,0,0,30,33,33,32,32,32,32,33,33,30],
    'd':[1,1,1,1,29,35,33,33,33,33,33,33,35,29],
    'e':[0,0,0,0,30,33,33,33,63,32,32,32,33,30],
    'f':[6,9,8,8,62,8,8,8,8,8,8,8,8,8],
    'g':[0,0,0,0,29,35,33,33,33,35,29,1,33,30],
    'h':[32,32,32,32,46,49,33,33,33,33,33,33,33,33],
    'i':[8,8,0,0,56,8,8,8,8,8,8,8,8,62],
    'j':[4,4,0,0,28,4,4,4,4,4,4,4,36,24],
    'k':[32,32,32,32,33,34,36,40,48,40,36,36,34,33],
    'l':[24,8,8,8,8,8,8,8,8,8,8,8,8,6],
    'm':[0,0,0,0,118,73,73,73,73,73,73,73,73,73],
    'n':[0,0,0,0,46,49,33,33,33,33,33,33,33,33],
    'o':[0,0,0,0,30,33,33,33,33,33,33,33,33,30],
    'p':[0,0,0,0,46,49,33,33,33,49,46,32,32,32],
    'q':[0,0,0,0,29,35,33,33,33,35,29,1,1,1],
    'r':[0,0,0,0,46,49,32,32,32,32,32,32,32,32],
    's':[0,0,0,0,30,33,32,16,12,2,1,1,33,30],
    't':[0,0,8,8,62,8,8,8,8,8,8,8,9,6],
    'u':[0,0,0,0,33,33,33,33,33,33,33,33,35,29],
    'v':[0,0,0,0,65,65,65,34,34,34,20,20,8,8],
    'w':[0,0,0,0,65,65,65,65,73,73,73,85,85,34],
    'x':[0,0,0,0,65,34,34,20,8,8,20,34,34,65],
    'y':[0,0,0,0,33,33,33,33,33,35,29,1,2,28],
    'z':[0,0,0,0,63,1,2,4,4,8,8,16,32,63],
}

def build(base: bytes) -> bytes:
    if sha256(base).hexdigest() != BASE_SHA or len(base) != 7016*RECORD.size:
        raise ValueError("Unexpected Matrix 16 input")
    if set(ART) != set(ascii_letters + digits):
        raise ValueError("Incomplete ASCII masks")
    result = bytearray(base)
    for i, (cp, w, *_) in enumerate(RECORD.iter_unpack(base)):
        glyph = ART.get(chr(cp))
        if glyph is None:
            continue
        if w != 8 or len(glyph) != 14 or not all(0 <= m < 128 for m in glyph):
            raise ValueError(f"Invalid glyph {cp}")
        RECORD.pack_into(result, i*RECORD.size, cp, w, 0, *(m << 9 for m in glyph), 0)
    return bytes(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="read-only consistency check")
    options = parser.parse_args()
    data = build(BASE.read_bytes())
    target = HERE / "matrix16.bin"
    if options.check:
        if target.read_bytes() != data:
            raise SystemExit("matrix16.bin differs from the generated data")
    else:
        target.write_bytes(data)
    print(f"{target.name}  {len(data)} bytes  SHA-256 {sha256(data).hexdigest()}")
