"""D1-06G B01 thin enclosure. Dimensions in mm.

Assembly axes are X towards the USB end, Y towards row 16 and Z from
the viewing face to the rear. Never use the bed coordinates as PCB axes.
"""

import json
from pathlib import Path
from manifold3d import Manifold as M, CrossSection as C

HERE = Path(__file__).resolve().parent
BOARD = json.loads((HERE / "inputs/board-bbox.json").read_bytes())
MOUNTS = [(16.0, 45.0), (16.0, 9.0), (132.0, 9.0), (132.0, 45.0)]
PINS = [3.10, 3.00, 3.00, 3.00]
SEAM = 7.2
FLEX_X = [36.0, 112.0]
# Six on long edges and four on ends. End stops avoid the USB void and button.
LIP_X = [18.0, 74.0, 130.0]
LIP_Y = [17.8, 36.2]
TRIM = 0.20
KEY_D = 7.0
KEY_HOLE = 7.5
FLANGE = 8.6
SEAT = 9.2
PMMA = (142.0, 48.0, 5.0)
CUTOUT = (138.8, 44.8, 4.0)
CABLE = (12.0, 6.4, 1.5)


def board_y(y):
    return 51.0 - y


def centre(ref):
    _, b, _, t = BOARD[ref]["body"]
    return round(board_y((b + t) / 2), 3)


KEY, USB, LIGHT = map(centre, ("SW1", "J1", "D769"))
assert (KEY, USB, LIGHT) == (12.0, 27.0, 42.0)
assert [54 - y for y in (LIGHT, USB, KEY)] == [12.0, 27.0, 42.0]


def section(w, h, r):
    if not r:
        return C.square((w, h), True)
    return C.square((w - 2 * r, h - 2 * r), True).offset(r, quality=96)


def layer(w, h, r, a, b, x=74, y=27):
    return section(w, h, r).extrude(b - a).translate((x, y, a))


def block(l, r, b, t, a, z):
    return M.cube((r - l, t - b, z - a)).translate((l, b, a))


def post(x, y, r, a, b, end=None):
    return M.cylinder(b - a, r, r if end is None else end, quality=80).translate((x, y, a))


def rim(x, width, points):
    # Extrude a YZ section along X, allow either winding.
    twice_area = sum(a[0] * b[1] - a[1] * b[0] for a, b in zip(points, points[1:] + points[:1]))
    cs = C([points if twice_area > 0 else points[::-1]])
    assert cs.area() > 0
    return cs.extrude(width).transform(((0, 0, 1, x - width / 2), (1, 0, 0, 0), (0, 1, 0, 0)))


def both(m):
    return m, m.mirror((0, 1, 0)).translate((0, 54, 0))


def ends(m):
    left = m.mirror((1, -1, 0))
    return left, left.mirror((1, 0, 0)).translate((148, 0, 0))


def port(y, z, w, h, r, x0=144, x1=151):
    return section(h, w, r).extrude(x1 - x0).rotate((0, 90, 0)).translate((x0, y, z))


def bore(y, z, d, x1):
    return post(0, 0, d / 2, 0, x1 - 144).rotate((0, 90, 0)).translate((144, y, z))


def key_cap():
    # On flange, two 45 degree edge breaks. All heights on 0.20 mm layers.
    r = FLANGE / 2
    return (
        post(0, 0, r - 0.2, 0, 0.2, r)
        + post(0, 0, r, 0.2, 0.8)
        + post(0, 0, KEY_D / 2, 0.8, 3.2)
        + post(0, 0, KEY_D / 2, 3.2, 3.6, KEY_D / 2 - 0.4)
    )


def screen_stops(trim):
    # A hard guide for the mask, with 0.20 mm local take-up on the acrylic side.
    # Each stop is rooted on the bezel, never suspended over the clear opening.
    edge = 2.85 + trim
    section = [(2.1, 1.1), (edge, 1.1), (edge, 1.8)]
    if trim:
        section.extend([(2.85, 2.0), (2.85, 3.2)])
    else:
        section.append((2.85, 3.2))
    section.extend([(2.4, 3.8), (2.1, 3.8)])
    for x in LIP_X:
        yield from both(rim(x, 7.0, section))
    for y in LIP_Y:
        yield from ends(rim(y, 4.0, section))


def make(trim=TRIM):
    outer = lambda a, b: layer(148, 54, 7, a, b)
    cavity = lambda a, b: layer(143.2, 49.2, 4.6, a, b)
    front = outer(0, 12) - cavity(1.2, 14) - layer(*CUTOUT, -1, 2)
    front -= block(138, 151, -2, 56, SEAM, 14)
    for rib in screen_stops(trim):
        front += rib
    rear = outer(SEAM, 22) - cavity(6, 20)
    rear -= block(-2, 138.2, -2, 56, 6, 12)
    for (x, y), d in zip(MOUNTS, PINS):
        rear += post(x, y, 4.1, 5.6, 20.2)
        rear += post(x, y, d / 2, 4.4, 5.8)
        rear += post(x, y, d / 2 - 0.2, 4.2, 4.4, d / 2)

    # Clearance guides and vertical glue faces. No latching undercuts.
    # The tapered feet of the guides grow in from the rear wall during printing.
    tongue = [
        (2.6, 10.8),
        (2.9, 10.4),
        (3.7, 10.4),
        (3.7, 12.6),
        (2.35, 14.0),
        (2.1, 14.0),
        (2.1, 12.4),
        (2.6, 12.4),
    ]
    for x, w in [(17.0, 12.0), (74.0, 25.0), (129.0, 10.0)]:
        for g in both(rim(x, w, tongue)):
            rear += g
    # Register X at midspan: a rectangular step, never a hook. Nominal
    # clearances +/-0.16 in X, 0.30 at pocket floor, 0.4 in depth.
    for pocket in both(block(66.84, 81.16, 1.45, 3.2, 10.2, 12.4)):
        front -= pocket
    stop = [(1.75, 12.6), (3.1, 12.6), (3.1, 10.6), (2.15, 10.6), (1.75, 11.0)]
    for g in both(rim(74.0, 14.0, stop)):
        rear += g
    for y in (12.0, 42.0):
        rear += ends(rim(y, 6.0, tongue))[0]
    # Short contact plateau and two slopes. Interference is confined to
    # the four flexible pads, not the rest of the joint or a hooked catch.
    pad = [
        (2.90, 20.2),
        (4.70, 20.2),
        (4.70, 20.0),
        (4.1, 19.4),
        (4.1, 7.0),
        (2.90, 7.0),
        (2.9, 7.4),
        (2.32, 8.2),
        (2.32, 9.0),
        (2.9, 9.8),
    ]
    pads = []
    for x in FLEX_X:
        for sign, p in zip((1, -1), both(rim(x, 7.2, pad))):
            rear += p
            pads.append((sign, p))
    for tool in (
        port(USB, 7.13, 13.2, 7.4, 2.0),
        bore(KEY, SEAM, KEY_HOLE, 151),
        bore(KEY, SEAM, SEAT, 146.9),
        bore(LIGHT, 5.7, 3.6, 151),
    ):
        front -= tool
        rear -= tool

    # Open notches at the connector edge avoid a thin, unsupported end wall.
    mask = layer(141.8, 47.8, 4.9, 0, 1.6) - layer(103, 39, 1.8, -1, 2)
    for yc, h in [(USB, 12.4), (KEY, 11.6)]:
        mask -= layer(10.0, h, 0.7, 0.8, 2.0, 141.4, yc)
    # Extra setback below the flange, including combined movement of mask and board.
    mask -= block(144.25, 146.0, KEY - 4.8, KEY + 4.8, -1.0, 2.0)
    cap = key_cap()
    assembly = dict(
        front=front,
        back=rear,
        mask=mask.translate((0, 0, 2.2)),
        key=cap.rotate((0, 90, 0)).translate((145.8, KEY, SEAM)),
    )
    printable = dict(
        front=front, back=rear.rotate((180, 0, 0)).translate((0, 54, 22)), mask=mask, key=cap
    )
    return printable, assembly, pads


def electronics():
    pcb = layer(142, 48, 4, 3.8, 5.4) - block(-0.4, 9.6, 17.0, 37.0, 3.0, 7.0)
    for x, y in MOUNTS:
        pcb -= post(x, y, 1.7, 0, 10)

    def component(ref, h):
        l, b, r, t = BOARD[ref]["body"]
        return block(l + 3, r + 3, board_y(t), board_y(b), 5.4, 5.4 + h)

    return dict(
        pcb=pcb,
        leds=layer(96, 32, 0, 3.4, 3.8),
        antenna=component("U6", 3.2),
        jack=component("J1", 3.26),
        lamp=component("D769", 0.6),
        switch=block(142.135, 144.5, KEY - 3.85, KEY + 3.85, 5.4, 9.7),
        actuator=block(144.5, 145.63515, KEY - 1.5, KEY + 1.5, 6.45, 7.95),
    )
