"""Generate a Bambu Studio project then reopen and slice that exact project offline."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import zipfile
from xml.dom import minidom
from xml.etree import ElementTree as ET

EXE = Path(os.getenv("D1_STUDIO", "C:/Program Files/Bambu Studio/bambu-studio.exe"))
PROFILES = Path(os.environ["APPDATA"]) / "BambuStudio/system/BBL"


def js(p):
    return json.loads(p.read_text(encoding="utf-8-sig"))


def dump(p, x):
    p.write_text(json.dumps(x, ensure_ascii=False, indent=2) + "\n", "utf-8")


def sha(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()


def expanded(t, name, cache):
    f = PROFILES / t / (name + ".json")
    raw = js(f)
    cache[t + "/" + name] = sha(f)
    out = expanded(t, raw["inherits"], cache) if raw.get("inherits") else {}
    for part in raw.get("include", []):
        out.update(expanded(t, part, cache))
    out.update({k: v for k, v in raw.items() if k not in ("inherits", "include")})
    return out


def profiles(out, process):
    names = {
        "machine": "Bambu Lab A1 mini 0.4 nozzle",
        "process": process + " @BBL A1M",
        "filament": "Bambu PLA Basic @BBL A1M",
    }
    ids = {
        "machine": "printer_settings_id",
        "process": "print_settings_id",
        "filament": "filament_settings_id",
    }
    src = {}
    for typ, name in names.items():
        d = expanded(typ, name, src)
        assert d["type"] == typ and d["name"] == name
        d[ids[typ]] = [name] if typ == "filament" else name
        if typ == "machine":
            assert (
                d["printable_area"] == ["0x0", "180x0", "180x180", "0x180"]
                and float(d["printable_height"]) == 180
            )
            assert "A1 mini" in d["machine_start_gcode"]
        dump(out / (typ + ".json"), d)
    dump(out / "sources.json", {"settings": names, "profiles_sha256": src})


def run(args, folder):
    r = subprocess.run(
        [str(EXE), "--debug", "2", "--arrange", "0", "--outputdir", ".", *args],
        cwd=folder,
        capture_output=True,
        timeout=240,
        creationflags=subprocess.CREATE_NO_WINDOW,
    )
    (folder / "studio.log").write_bytes(r.stdout + r.stderr)
    if r.returncode != 0:
        raise RuntimeError((folder, r.returncode, (r.stdout + r.stderr)[-800:]))


def direct_print(source, destination):
    """Mirror Studio's SkipModel export. Keep the original sliced toolpath intact."""
    machine = js(PROFILES / "machine" / "Bambu Lab A1 mini.json")
    assert machine["model_id"] == "N1"
    with zipfile.ZipFile(source) as src:
        settings = json.loads(src.read("Metadata/project_settings.config"))
        assert settings["printer_model"] == machine["name"] == "Bambu Lab A1 mini"
        plate = json.loads(src.read("Metadata/plate_1.json"))
        code = "Metadata/plate_1.gcode"
        assert [n for n in src.namelist() if n.endswith(".gcode")] == [code]
        assert hashlib.md5(src.read(code)).hexdigest() == src.read(code + ".md5").decode().strip().lower()
        with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED) as out:
            for name in src.namelist():
                if name.startswith(("3D/Objects/", "3D/_rels/")) or name == "Metadata/cut_information.xml":
                    continue
                data = src.read(name)
                if name == "3D/3dmodel.model":
                    # Preserve Studio's metadata, including its XML namespaces.
                    doc = minidom.parseString(data)
                    for tag in ("resources", "build"):
                        node, = doc.getElementsByTagName(tag)
                        for child in list(node.childNodes):
                            node.removeChild(child)
                        node.appendChild(doc.createTextNode("\n "))
                    data = doc.toxml(encoding="UTF-8")
                elif name == "Metadata/model_settings.config":
                    doc = minidom.parseString(data)
                    for tag in ("object", "model_instance", "assemble"):
                        for node in doc.getElementsByTagName(tag):
                            node.parentNode.removeChild(node)
                    data = doc.toxml(encoding="UTF-8")
                elif name == "Metadata/slice_info.config":
                    # The CLI can leave the model ID blank and first-layer time uninitialized.
                    doc = minidom.parseString(data)
                    meta = {m.getAttribute("key"): m for m in doc.getElementsByTagName("metadata")}
                    assert meta["printer_model_id"].getAttribute("value") in ("", machine["model_id"])
                    seconds = plate["first_layer_time"]
                    assert 0 <= seconds <= float(meta["prediction"].getAttribute("value"))
                    meta["printer_model_id"].setAttribute("value", machine["model_id"])
                    meta["first_layer_time"].setAttribute("value", f"{seconds:.6f}")
                    data = doc.toxml(encoding="UTF-8")
                out.writestr(name, data)
        with zipfile.ZipFile(destination) as check:
            assert not check.testzip() and check.read(code) == src.read(code)


def slice_job(label, data, work, out):
    case = label == "01_case"
    a = work / "editable" / label
    b = work / "sliced" / label
    for path in [a, b, out / "print", out / "projects", out / "review"]:
        path.mkdir(exist_ok=True, parents=True)
    profiles(a, "0.20mm Strength" if case else "0.20mm Standard")
    p = js(a / "process.json")
    p.update(
        wall_loops="6" if case else "3",
        sparse_infill_density="25%" if case else "20%",
        top_shell_layers="5",
        bottom_shell_layers="5",
        enable_support="0",
        brim_type="no_brim",
        initial_layer_print_height="0.2",
        outer_wall_speed=["48" if case else "30"],
        inner_wall_speed=["80" if case else "55"],
        initial_layer_speed=["25" if case else "18"],
        initial_layer_infill_speed=["45" if case else "30"],
        enable_arc_fitting="0",
        seam_position="aligned" if case else "back",
        elefant_foot_compensation="0.10",
        small_perimeter_speed=["55%"],
        small_perimeter_threshold=["12"],
        gap_infill_speed=["32"],
        reduce_crossing_wall="1",
        outer_wall_acceleration=["750"],
    )
    if not case:
        p.update(
            default_acceleration=["1500"], top_surface_speed=["26"], internal_solid_infill_speed=["45"]
        )
    dump(a / "process.json", p)
    f = js(a / "filament.json")
    f.update(
        slow_down_layer_time=["10"],
        slow_down_min_speed=["10"],
        filament_colour=["#E3D8C5" if case else "#212325"],
    )
    dump(a / "filament.json", f)
    name = label + ".3mf"
    suffix = "_full142" if js(work / "mesh.json")["nominal"] else ""
    project = "D1_R4_" + label + suffix + "_A1mini.3mf"
    sliced = project[:-4] + ".gcode.3mf"
    assert data["sha256"] == sha(work / name)
    shutil.copyfile(work / name, a / name)
    run(
        [
            "--curr-bed-type",
            "Textured PEI Plate",
            "--load-settings",
            "machine.json;process.json",
            "--load-filaments",
            "filament.json",
            "--export-3mf",
            project,
            name,
        ],
        a,
    )
    with zipfile.ZipFile(a / project) as z:
        assert not z.testzip() and not any(n.endswith(".gcode") for n in z.namelist())
        xml = ET.fromstring(z.read("Metadata/model_settings.config"))
        assert len(xml.findall("./object")) == data["objects"]
        for item in xml.findall(".//mesh_stat"):
            assert all(int(v) == 0 for k, v in item.attrib.items() if k != "face_count")
        cfg = json.loads(z.read("Metadata/project_settings.config"))
        assert cfg["printer_model"] == "Bambu Lab A1 mini" and cfg["nozzle_diameter"] == ["0.4"]
        assert cfg["curr_bed_type"] == "Textured PEI Plate" and cfg["filament_settings_id"] == [
            "Bambu PLA Basic @BBL A1M"
        ]
        assert cfg["filament_colour"] == f["filament_colour"], cfg["filament_colour"]
        assert cfg["printable_area"] == ["0x0", "180x0", "180x180", "0x180"]
        for key in [
            "layer_height",
            "wall_loops",
            "sparse_infill_density",
            "enable_support",
            "brim_type",
            "outer_wall_speed",
            "enable_arc_fitting",
        ]:
            assert cfg[key] == p[key], (key, cfg[key], p[key])
    shutil.copyfile(a / project, b / project)
    run(["--slice", "0", "--export-3mf", sliced, project], b)
    assert js(b / "result.json")["return_code"] == 0
    with zipfile.ZipFile(b / sliced) as z:
        assert not z.testzip()
        current = json.loads(z.read("Metadata/project_settings.config"))
        fields = [
            "printer_settings_id",
            "print_settings_id",
            "filament_settings_id",
            "curr_bed_type",
            "nozzle_diameter",
            "layer_height",
            "wall_loops",
            "sparse_infill_density",
            "enable_arc_fitting",
            "outer_wall_speed",
            "seam_position",
            "brim_type",
            "enable_support",
            "elefant_foot_compensation",
        ]
        assert all(current[k] == cfg[k] for k in fields + ["filament_colour"])
        xml = ET.fromstring(z.read("Metadata/slice_info.config"))
        stat = {q.get("key"): q.get("value") for q in xml.findall(".//metadata")}
        assert (
            stat["outside"] == stat["support_used"] == "false" and stat.get("pause_count", "0") == "0"
        ), stat
        assert all(x.get("skipped", "false") == "false" for x in xml.findall(".//object"))
        alerts = sorted({x.get("msg") for x in xml.findall(".//warning")})
        assert not set(alerts) - {"not_support_traditional_timelapse"}, alerts
        objs = json.loads(z.read("Metadata/plate_1.json"))["bbox_objects"]
        assert [k["name"] for k in objs] == list(data["boxes_xy_mm"]) and all(
            k["area"] > 0 for k in objs
        )
        raw = z.read("Metadata/plate_1.gcode")
        assert (
            z.read("Metadata/plate_1.gcode.md5").decode().strip().lower() == hashlib.md5(raw).hexdigest()
        )
        (out / "review" / (label + ".png")).write_bytes(z.read("Metadata/plate_1.png"))
        print(label, "slice OK", stat.get("prediction"), stat.get("weight"), alerts, flush=True)
    shutil.copyfile(a / project, out / "projects" / project)
    direct_print(b / sliced, out / "print" / sliced)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--case-only", action="store_true")
    args = parser.parse_args()
    work, out = args.work.resolve(), args.out.resolve()
    for name, job in js(work / "mesh.json")["plates"].items():
        if not args.case_only or name == "01_case":
            slice_job(name, job, work, out)
