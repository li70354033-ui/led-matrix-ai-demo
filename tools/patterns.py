"""Shared 48x16 LED matrix definitions.

Must stay identical to docs/05-debug-protocol.md (coordinates, bit order, test patterns).
Coordinates: x = column 0..47, y = row 0..15, (0, 0) = top-left seen from the front.
"""
import json

W, H = 48, 16
STATIC_PATTERNS = ["all", "off", "checker", "checker_inv", "border", "corners", "calib",
                   "diag", "rows_even", "cols_even", "row N", "col N", "pixel X Y"]


def pattern(name):
    """Return 16 strings of 48 chars ('#' on, '.' off) for a static pattern name.

    Examples: "checker", "row 7", "col 0", "pixel 3 4".
    """
    parts = name.strip().split()
    if not parts:
        raise ValueError("empty pattern name")
    key, args = parts[0].lower(), [int(a) for a in parts[1:]]
    corners = {(0, 0), (W - 1, 0), (W - 1, H - 1), (0, H - 1)}
    rules = {
        "all": lambda x, y: True,
        "off": lambda x, y: False,
        "checker": lambda x, y: (x + y) % 2 == 0,
        "checker_inv": lambda x, y: (x + y) % 2 == 1,
        "border": lambda x, y: x in (0, W - 1) or y in (0, H - 1),
        "corners": lambda x, y: (x, y) in corners,
        "calib": lambda x, y: (x, y) in corners or (x, y) == (2, 0),  # corners + orientation mark
        "diag": lambda x, y: x // 3 == y,
        "rows_even": lambda x, y: y % 2 == 0,
        "cols_even": lambda x, y: x % 2 == 0,
    }
    if key in rules:
        rule = rules[key]
    elif key == "row" and len(args) == 1 and 0 <= args[0] < H:
        rule = lambda x, y: y == args[0]
    elif key == "col" and len(args) == 1 and 0 <= args[0] < W:
        rule = lambda x, y: x == args[0]
    elif key == "pixel" and len(args) == 2 and 0 <= args[0] < W and 0 <= args[1] < H:
        rule = lambda x, y: (x, y) == (args[0], args[1])
    else:
        raise ValueError(f"unknown or malformed pattern: {name!r}; known: {STATIC_PATTERNS}")
    return ["".join("#" if rule(x, y) else "." for x in range(W)) for y in range(H)]


def validate_ascii(lines):
    if len(lines) != H or any(len(l) != W or set(l) - {"#", "."} for l in lines):
        raise ValueError(f"expected {H} lines of {W} chars made of '#' and '.'")
    return lines


def load_expect(path):
    """Load an expected frame from a text file (16 lines of '#'/'.') or from the JSON
    printed by `serial_capture.py cmd fb` / `GET /api/fb` (uses data.ascii or ascii)."""
    text = open(path, encoding="utf-8").read().strip()
    if text.startswith("{") or text.startswith("@{"):
        obj = json.loads(text.lstrip("@"))
        obj = obj.get("data", obj)
        return validate_ascii(list(obj["ascii"]))
    lines = [l.strip() for l in text.splitlines() if l.strip()]
    return validate_ascii(lines)


def ascii_to_frame(lines):
    """16 ASCII lines -> 96 bytes (row-major, 6 bytes per row, MSB = smallest x)."""
    validate_ascii(lines)
    out = bytearray()
    for line in lines:
        for k in range(W // 8):
            b = 0
            for i in range(8):
                if line[k * 8 + i] == "#":
                    b |= 0x80 >> i
            out.append(b)
    return bytes(out)


def frame_to_ascii(data):
    if len(data) != W * H // 8:
        raise ValueError("frame must be 96 bytes")
    lines = []
    for y in range(H):
        row = data[y * 6:(y + 1) * 6]
        lines.append("".join("#" if row[x // 8] & (0x80 >> (x % 8)) else "." for x in range(W)))
    return lines


if __name__ == "__main__":
    import sys
    name = " ".join(sys.argv[1:]) or "checker"
    lines = pattern(name)
    print("\n".join(lines))
    print(ascii_to_frame(lines).hex())
