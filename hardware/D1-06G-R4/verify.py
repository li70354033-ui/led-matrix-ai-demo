"""Structural checks on R4 nominal solids, tolerance envelopes and motion."""

from itertools import combinations, product
import json
import math

import numpy as np

from design import (
    make,
    electronics,
    HERE,
    PINS,
    MOUNTS,
    BOARD,
    USB,
    CABLE,
    board_y,
    block,
    port,
    layer,
    CUTOUT,
    FLEX_X,
)


def volume(a, b):
    return abs((a ^ b).volume())


def check():
    _, a, pads = make()
    _, nominal, _ = make(0)
    board = electronics()
    checks = {}

    def clear(k, x, y):
        v = volume(x, y)
        assert v < 1e-5, (k, v)
        group = k.split("/")[0]
        checks[group] = checks.get(group, 0) + 1

    front, back, mask, key = [a[k] for k in ("front", "back", "mask", "key")]
    assert all(len(m.decompose()) == 1 and m.volume() > 0 for m in [*a.values(), *board.values()])
    for i, j in combinations({**a, **board}, 2):
        if (i, j) == ("front", "back"):
            continue
        allparts = {**a, **board}
        clear("assembly/" + i + "/" + j, allparts[i], allparts[j])
    # The four intended compliant pads are the only positive volume in common.
    raw = volume(front, back)
    local = [volume(front, p) for s, p in pads]
    assert min(local) > 0.1 and abs(raw - sum(local)) < 1e-6
    fixed = back
    for s, pad in pads:
        fixed -= pad ^ block(0, 148, -3, 57, 0, 19.5)
    # Closure and release: move the flexible ends inwards and test the rigid
    # part of the rear at the same sampled separations, without rotating it.
    for z in [0, 0.05, 0.1, 0.2, 0.4, 0.8, 1.0, 1.6, 2.0, 2.6, 3.4, 4.0, 4.8, 5.6, 6.0, 8.0, 12.0, 18.0]:
        moved = fixed.translate((0, 0, z))
        for name, p in dict(front=front, key=key, mask=mask, **board).items():
            clear("close/" + name + str(z), moved, p)
        for s, pad in pads:
            for dy in [0.10, 0.25]:
                moved = pad.translate((0, s * dy, z))
                for name, t in dict(front=front, **board).items():
                    clear("flex/" + name + str((z, dy)), moved, t)
    for name, p in dict(mask=mask, **board).items():
        for z in [0, 0.1, 0.3, 0.6, 1.0, 2.0, 3.0, 5.0, 7.0, 10.0, 13.0]:
            clear("insert/" + name + str(z), p.translate((0, 0, z)), front)
    # Supports and registration fingers. Check fitted parts and copper lands
    # independently. J_LA and J_UART are unpopulated debug footprints.
    assert len(BOARD) == 926
    assert sum(e["side"] == "T" for e in BOARD.values()) == 768
    assert sum(len(e["pads"]) for e in BOARD.values()) == 2098
    minima = {}

    def low(key, value, name):
        if key not in minima or value < minima[key][0]:
            minima[key] = [round(value, 6), name]

    for name, item in BOARD.items():
        for kind, boxes in [("body", [item["body"]]), ("pads", item["pads"])]:
            for l, b, r, t in boxes:
                if item["side"] == "T":
                    low("mask_window_" + kind, min(l - 19.5, 122.5 - r, b - 4.5, 43.5 - t), name)
                    continue
                if name in ("J_LA", "J_UART"):
                    continue
                l, b, r, t = l + 3, board_y(t), r + 3, board_y(b)

                def distance(x, y, u, v):
                    return math.hypot(max(0, l - u, x - r), max(0, b - v, y - t))

                for x, y in MOUNTS:
                    low("support_" + kind, distance(x, y, x, y) - 4.1, name)
                for x in FLEX_X:
                    for y in [0, 54 - 4.95]:
                        low("flex_" + kind, distance(x - 3.6, y, x + 3.6, y + 4.95), name)
                for x, w in [(17, 12), (74, 25), (129, 10)]:
                    for y in [0, 54 - 3.7]:
                        low("guide_" + kind, distance(x - w / 2, y, x + w / 2, y + 3.7), name)
                for y in (12, 42):
                    low("guide_" + kind, distance(0, y - 3, 3.7, y + 3), name)
                if name not in ("SW1", "J1", "D769"):
                    low("wall_" + kind, min(l - 2.4, 145.6 - r, b - 2.4, 51.6 - t), name)
    assert min(p[0] for p in minima.values()) > 0.3, minima
    assert max(PINS) < 3.4 and min(PINS) >= 3.0
    # Equal translation of PCB and all its components. A radius is not a
    # rectangular +/- tolerance. Reserve a small polygon discretization margin.
    for phi in range(0, 360, 30):
        dx = 0.145 * math.cos(math.radians(phi))
        dy = 0.145 * math.sin(math.radians(phi))
        for dz in [0, 0.20]:
            for name, p in board.items():
                for shell in [front, back]:
                    clear("pcb_float/" + name, p.translate((dx, dy, dz)), shell)
            cable = port(USB + dy, 7.03 + dz, *CABLE, 145.509893 + dx, 159)
            for shell in [front, back, key]:
                clear("plug/overmould", cable, shell)
            for stroke in [0, 0.10, 0.20, 0.30]:
                x = 145.63515 + dx - stroke
                button = key.translate((x - 145.8, 0, 0))
                rod = board["actuator"].translate((dx - stroke, dy, dz))
                assert abs(button.bounding_box()[0] - rod.bounding_box()[3]) < 1.0e-5
                assert volume(button.translate((-0.01, 0, 0)), rod) > 0.01
                assert button.bounding_box()[3] > 148.75
                for obj in [
                    front,
                    back,
                    mask,
                    board["pcb"].translate((dx, dy, dz)),
                    board["switch"].translate((dx, dy, dz)),
                ]:
                    clear("stroke/button", button, obj)
    # Two registration keys limit movement of the rear towards the plug.
    # Test independent errors, including a PCB shifted relative to its pins.
    for sx in (-1, 1):
        assert volume(fixed.translate((sx * 0.17, 0, 0)), front) > 0.01
    for rx, ry in product((-0.155, 0.155), (-0.16, 0.16)):
        moved = fixed.translate((rx, ry, 0))
        clear("rear_translation/aligned", moved, front)
        for dz in [0.1, 0.4, 1.0, 1.6, 2.0, 3.0, 4.0, 5.0, 7.0]:
            clear("rear_translation/insert", moved.translate((0, 0, dz)), front)
        for s, pad in pads:
            clear("rear_translation/pad", pad.translate((rx, ry + s * 0.25, 0)), front)
        body = back.translate((rx, ry, 0))
        for bx, by in [(0.145, 0), (-0.145, 0), (0, 0.145), (0, -0.145), (0.1, 0.1), (-0.1, -0.1)]:
            x = rx + bx
            y = ry + by
            for z in [0, 0.2]:
                for name, obj in board.items():
                    clear("compound/" + name, obj.translate((x, y, z)), front)
                for shell in (body, front):
                    clear("compound/usb", port(USB + y, 7.03 + z, *CABLE, 145.509893 + x, 159), shell)
                # Hold the key centred in the two split semicircles. Choose
                # the more restrictive of the two flange stop planes.
                x_out = 146.9 + min(rx, 0) - 0.8
                assert x_out - (145.63515 + x) > 0.15
                for stroke in [0, 0.1, 0.2, 0.3]:
                    pos = 145.63515 + x - stroke
                    button = key.translate((pos - 145.8, ry / 2, 0))
                    rod = board["actuator"].translate((x - stroke, y, z))
                    assert volume(button.translate((-0.01, 0, 0)), rod) > 0.01
                    assert button.bounding_box()[3] > 148 + max(rx, 0) + 0.63
                    for shell in (body, front):
                        clear("compound/button", button, shell)
                        clear("compound/outer_stop", key.translate((x_out - 145.8, ry / 2, 0)), shell)
                    clear("compound/switch", button, board["switch"].translate((x, y, z)))
                    clear("compound/board", button, board["pcb"].translate((x, y, z)))
                    clear("compound/mask", button, mask.translate((0.24, 0, 0)))
    # SW1 plastic pins and through USB tabs. 0.57 mm lateral allowance includes
    # independent opposite shifts of the mask and the board.
    for name, n in [("SW1", 2), ("J1", 4)]:
        rect = np.array(BOARD[name]["pads"][-n:])
        l, b = rect[:, :2].min(0)
        r, t = rect[:, 2:].max(0)
        env = block(l + 3 - 0.57, r + 3 + 0.57, board_y(t) - 0.57, board_y(b) + 0.57, 3.0, 3.8)
        clear("notch/" + name, env, mask)
        assert volume(env.translate((0, 0, -0.01)), mask) > 0.001
    for dx, dy in product((-0.24, 0.24), repeat=2):
        m = mask.translate((dx, dy, 0))
        clear("mask_float/guide", m, front)
        clear("mask_float/cap", m, key.translate((145.63515 - 0.145 - 0.3 - 145.8, 0, 0)))
    # Check sheet insertion, plus aperture coverage with the sheet pushed to
    # each opposite pair of stops. Account for rounded corners, not just sides.
    for frame, pocket, series in [
        (front, 141.90, [141.2, 141.5, 141.6, 141.7, 141.8]),
        (nominal["front"], 142.30, [141.9, 142.0, 142.1]),
    ]:
        for w, h in product(series, [n - 94 for n in series]):
            lens = layer(w, h, 5, 1.2, 2.2)
            for z in [0, 0.2, 0.6, 1.0, 2.0, 4.0, 12.0]:
                clear("pmma/load", lens.translate((0, 0, z)), frame)
            for sx, sy in product((-1, 1), repeat=2):
                dx = sx * ((pocket - w) / 2 - 0.0001)
                dy = sy * ((pocket - 94 - h) / 2 - 0.0001)
                part = lens.translate((dx, dy, 0))
                clear("pmma/corner", part, frame)
                hole = layer(*CUTOUT, 1.21, 2.19)
                assert (hole - part).volume() < 1e-6, (w, h, dx, dy)
    return dict(
        test_counts=checks,
        total=sum(checks.values()),
        min_xy_mm=minima,
        unloaded_flex_pad_contact_mm3=[round(v, 5) for v in local],
        designed_flex_mm=0.08,
        simulated_inward_mm=[0.10, 0.25],
        axial_stack_clearance_mm=0.2,
        pcb_translation_radius_test_mm=0.145,
        switch_travel_mm=0.30,
        button_min_projection_compound_mm=0.63515,
        housing_shift_test_mm=[0.155, 0.16],
        minimum_free_stroke_compound_mm=0.16485,
        max_usb_overmould_mm=CABLE,
        aperture_mm=CUTOUT,
        pmma_stops_mm=[141.9, 47.9],
        mask_stops_mm=[142.3, 48.3],
        tested_acrylic_ranges_mm=[[141.2, 141.8], [47.2, 47.8]],
        model_only=True,
    )


if __name__ == "__main__":
    test = check()
    (HERE / "review" / "fit.json").write_text(
        json.dumps(test, indent=2) + "\n", encoding="utf8", newline="\n"
    )
    print("Assembly and motion comparisons", test["total"], test["min_xy_mm"])
