"""Measure effective sections using Bambu Studio's deposited paths.

Each road is screened conservatively as a rectangular slab of nominal line
width and layer height. These checks cannot predict shrinkage or friction.
"""

import hashlib
import json
import math
from collections import defaultdict
from pathlib import Path
import re
import sys
from xml.etree import ElementTree as ET
from zipfile import ZipFile

ARGS = re.compile(r"([XYEF])([-+.0-9]+)")


def paths(lines, boxes):
    ids = next(s.split(": ", 1)[1].split(",") for s in lines if s.startswith("; model label id:"))
    mapping = dict(zip(ids, boxes, strict=True))
    x = y = w = z = 0
    feature = part = None
    for line in lines:
        if line.startswith("; Z_HEIGHT:"):
            z = float(line.split(": ", 1)[1])
        elif line.startswith("; LINE_WIDTH:"):
            w = float(line.split(": ", 1)[1])
        elif line.startswith("; FEATURE:"):
            feature = line.split(": ", 1)[1]
        elif line.startswith("; start printing object, unique label id:"):
            part = mapping[line.split(": ", 1)[1]]
        elif line.startswith("; stop printing object, unique label id:"):
            part = None
        if not line.startswith(("G0 ", "G1 ", "G2 ", "G3 ")):
            continue
        t = {k: float(v) for k, v in ARGS.findall(line.partition(";")[0])}
        xp, yp = x, y
        x, y = t.get("X", x), t.get("Y", y)
        if part is None or feature == "Custom" or t.get("E", 0) <= 0 or not ("X" in t or "Y" in t):
            continue
        assert line.startswith("G1 ") and 0.05 < w < 1.3, (line, w)
        name = part["name"]
        l, b, r, u = part["bbox"]
        assert l - 1 <= x <= r + 1 and b - 1 <= y <= u + 1 and 0 < x < 180 and 0 < y < 180
        assert abs(z * 5 - round(z * 5)) < 0.0001
        if name.startswith("key_"):
            # Plate metadata bounds the first layer only. Recover the true
            # centre after the flange chamfer and elephant-foot compensation.
            l = (l + r) / 2 - 4.3
            b = (b + u) / 2 - 4.3
        if name == "back":
            yield name, round(110 - z * 5), xp - l, u - yp, x - l, u - y, w / 2, feature
        else:
            yield name, round(z * 5) - 1, xp - l, yp - b, x - l, y - b, w / 2, feature


def digest(file):
    return hashlib.sha256(file.read_bytes()).hexdigest()


def inspect(path, metadata):
    with ZipFile(path) as z:
        assert not z.testzip()
        raw = z.read("Metadata/plate_1.gcode")
        assert z.read("Metadata/plate_1.gcode.md5").decode().lower() == hashlib.md5(raw).hexdigest()
        boxes = json.loads(z.read("Metadata/plate_1.json"))["bbox_objects"]
        xml = ET.fromstring(z.read("Metadata/slice_info.config"))
        stat = {q.get("key"): q.get("value") for q in xml.findall(".//metadata")}
        alerts = sorted({x.get("msg") for x in xml.findall(".//warning")})
        assert stat["outside"] == stat["support_used"] == "false" and stat["pause_count"] == "0"
        assert not set(alerts) - {"not_support_traditional_timelapse"}
        version = xml.find(".//header_item[@key='X-BBL-Client-Version']").get("value")
        settings = json.loads(z.read("Metadata/project_settings.config"))
        assert settings["printer_model"] == "Bambu Lab A1 mini" and settings["nozzle_diameter"] == [
            "0.4"
        ]
        assert settings["filament_settings_id"] == ["Bambu PLA Basic @BBL A1M"]
        assert settings["curr_bed_type"] == "Textured PEI Plate"
        assert settings["layer_height"] == "0.2" and settings["initial_layer_print_height"] == "0.2"
        case = "01_case" in path.name
        process = dict(
            wall_loops="6" if case else "3",
            top_shell_layers="5",
            bottom_shell_layers="5",
            sparse_infill_density="25%" if case else "20%",
            enable_support="0",
            brim_type="no_brim",
        )
        for key, value in process.items():
            assert settings[key] == value, (path, key, settings[key])
            assert f"; {key} = {value}\n".encode() in raw, (path, key)
    layers = defaultdict(set)
    walls = defaultdict(list)
    regs = defaultdict(list)
    lip = defaultdict(list)
    radii = defaultdict(list)
    probes = defaultdict(set)
    ports = {}
    bridges = defaultdict(float)

    def low(k, v):
        if k not in ports or v < ports[k]:
            ports[k] = round(v, 5)

    for name, i, x0, y0, x, y, h, ft in paths(raw.decode().splitlines(), boxes):
        layers[name].add(110 - i if name == "back" else i + 1)
        if ft == "Bridge":
            bridges[name] = max(bridges[name], round(math.hypot(x - x0, y - y0), 3))
        if name.startswith("key"):
            if ft == "Outer wall":
                radii[name, i].append(math.hypot(x - 4.3, y - 4.3) + h)
            continue
        if name == "mask":
            for n, px, py in [("SW1", 140.4, 8.9), ("J1", 137.2, 23.9), ("flat", 10.0, 23.9)]:
                dx, dy = x - x0, y - y0
                t = max(0, min(1, ((px - x0) * dx + (py - y0) * dy) / (dx * dx + dy * dy + 1e-12)))
                if math.hypot(px - x0 - dx * t, py - y0 - dy * t) <= h + 0.035:
                    probes[n].add(i + 1)
            continue
        if name == "back" and 22 <= i < 28 and ft == "Outer wall":
            for cx in (16, 132):
                for cy in (9, 45):
                    r = math.hypot(x - cx, y - cy)
                    if r < 2.0:
                        radii["pin%d_%d" % (cx, cy), i].append(r + h)
        if abs(y - y0) < 0.03 and abs(x - x0) > 0.10:
            mid = (y + y0) * 0.5
            side = "a" if mid < 27 else "b"
            dist = min(mid, 54 - mid)
            if dist < 5.6:
                for center in (36, 112):
                    if min(x, x0) <= center <= max(x, x0) and 35 <= i <= 59:
                        yc = y0 + (y - y0) * (center - x0) / (x - x0)
                        edge = min(yc, 54 - yc)
                        walls[center, side, name, i].append((edge - h, edge + h))
                if name == "front" and min(x, x0) <= 74 <= max(x, x0) and 6 <= i < 16:
                    lip[side, i].append(dist + h)
        if abs(x - x0) < 0.002 and min(y0, y) <= 2.05 <= max(y0, y) and 55 <= i <= 59:
            if 65 < x < 83:
                regs[name, i].append((x - h, x + h))
        if name == "front" and abs(x - x0) < 0.002 and min(y, y0) <= 17.8 <= max(y, y0) and 6 <= i < 16:
            mid = (x + x0) * 0.5
            dist = min(mid, 148 - mid)
            if dist < 4:
                lip["c" if mid < 74 else "d", i].append(dist + h)
        z0 = round(i * 0.2, 4)
        z1 = z0 + 0.2
        xmax = max(x0, x) + h
        if xmax < 145.03:
            continue

        def gap(c):
            return max(0, min(y0, y) - c - h, c - max(y0, y) - h)

        def zdist(c):
            return max(0, z0 - c, c - z1)

        # USB plug from X=145.51-0.32 to outside. Include compound shifts and slack.
        if xmax >= 145.18 and gap(27) < 10 and 2.0 < z0 < 12:
            dy = gap(27)
            dz = max(0, z0 - 7.23, 7.03 - z1)
            low(name + "_cable", math.hypot(max(0, dy - 0.32 - 4.5), max(0, dz - 1.7)) - 1.5)
        # Measure the two openings separately, since the inner and outer
        # radii differ. Preserve the rounded contour at the split.
        if gap(12) < 7 and 1.5 < z0 < 13:
            d = math.hypot(gap(12), zdist(7.2))
            if xmax >= 146.72 and min(x, x0) - h < 146.95 and d < 4.4:
                low(name + "_axial_stop_x", min(x, x0) - h)
            if min(x, x0) - h > 146.82 or max(x, x0) > 147.15:
                low(name + "_button_radius", d)
            if min(x, x0) - h < 146.68:
                low(name + "_flange_radius", d)
        if gap(42) < 4 and 3 < z0 < 8:
            low(name + "_lamp_radius", math.hypot(gap(42), zdist(5.7)))
    expected = {"front": 60, "back": 89, "mask": 8, "key_1": 18, "key_2": 18}
    assert set(layers) == {obj["name"] for obj in boxes}
    for k, v in layers.items():
        assert v == set(range(1, expected[k] + 1)), (k, v)
    info = dict(
        studio=version,
        process=process,
        sha256=digest(path),
        gcode_sha256=hashlib.sha256(raw).hexdigest(),
        time_s=int(stat["prediction"]),
        mass_g=float(stat["weight"]),
        warnings=alerts,
        support=False,
        outside=False,
        layers={n: len(v) for n, v in layers.items()},
        max_single_bridge_segment_mm=dict(bridges),
    )
    if "front" in layers:
        assert set(layers) == {"back", "front"}
        contacts = []
        for x in (36, 112):
            for s in "ab":
                interference = []
                for i in range(35, 60):
                    wall = max(hi for lo, hi in walls[x, s, "front", i])
                    finger = min(lo for lo, hi in walls[x, s, "back", i])
                    interference.append(wall - finger)
                contacts.append(round(max(interference), 4))
        lip_grid = {str(i): [round(max(lip[s, i]), 4) for s in "abcd"] for i in range(6, 16)}
        pins = {}
        for name, i in sorted(radii):
            pins.setdefault(name, []).append(round(2 * max(radii[name, i]), 4))
        gaps = []
        for i in range(55, 60):
            left = max(hi for lo, hi in regs["front", i] if hi < 74)
            right = min(lo for lo, hi in regs["front", i] if lo > 74)
            gaps.append(
                [
                    round(min(lo for lo, hi in regs["back", i]) - left, 4),
                    round(right - max(hi for lo, hi in regs["back", i]), 4),
                ]
            )
        info.update(
            flex_mm=contacts,
            pin_diameters_mm=pins,
            port_check_mm=ports,
            rib_depth_mm=lip_grid,
            registration_side_gaps_mm=gaps,
        )
    else:
        assert set(layers) == {"mask", "key_1", "key_2"}
        diameters = {k: [round(2 * max(radii[k, i]), 4) for i in range(18)] for k in ["key_1", "key_2"]}
        info.update(diameters_mm=diameters, mask_probe_layers={k: sorted(v) for k, v in probes.items()})
    if "front" in layers:
        assert len(pins) == 4 and all(len(seq) == 6 for seq in pins.values())
        for pin, diam in pins.items():
            assert all(abs(v - (3.1 if pin == "pin16_45" else 3.0)) < 0.03 for v in diam)
        assert all(0.03 < v < 0.14 for v in contacts), contacts
        assert all(0.11 <= v <= 0.21 for pair in gaps for v in pair)
        for p in ["front", "back"]:
            assert ports[p + "_cable"] > 0.10
            assert ports[p + "_button_radius"] > 3.60
            assert ports[p + "_flange_radius"] > 4.43
            assert ports[p + "_lamp_radius"] > 1.58
            assert abs(ports[p + "_axial_stop_x"] - 146.9) < 0.035
        for i, depths in lip_grid.items():
            target = (
                2.85
                if int(i) >= 10 or info["rib_depth_mm"]["6"][0] < 2.95
                else (2.95 if int(i) == 9 else 3.05)
            )
            assert all(abs(v - target) < 0.025 for v in depths)
    else:
        assert probes["SW1"] == probes["J1"] == set(range(1, 5))
        assert probes["flat"] == set(range(1, 9))
        for diam in diameters.values():
            assert all(abs(v - 8.6) < 0.03 for v in diam[1:4])
            assert all(abs(v - 7.0) < 0.03 for v in diam[4:16])
    metadata[path.name] = info


def audit(out, nominal=False):
    meta = {}
    for path in sorted((out / "print").glob("*.gcode.3mf")):
        inspect(path, meta)
    assert len(meta) == (1 if nominal else 2)
    case = next(k for k in meta if "01_case" in k)
    assert all(abs(v - (2.85 if nominal else 3.05)) < 0.025 for v in meta[case]["rib_depth_mm"]["6"])
    (out / "review" / "paths.json").write_text(
        json.dumps(meta, indent=2) + "\n", encoding="utf8", newline="\n"
    )


if __name__ == "__main__":
    audit(Path(sys.argv[1]), "--nominal" in sys.argv)
