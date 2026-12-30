"""Reopen exported printer files and compare the true bed-space triangles.

Build a portable package from an allowlist. No personal printer profiles,
log files or original electrical designs are needed in the delivery.
"""

import argparse
import json
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZipFile, ZIP_DEFLATED

import numpy as np
import trimesh as tm

from audit import audit, digest
from build import JOBS
from core3mf import validate, mesh
from design import HERE, make


def triangles(t):
    # Compare triangles by the same vertex coordinates, independent of ordering.
    return {(tuple(sorted(tuple(v) for v in face))) for face in t.triangles.round(3)}


def verify_direct(z, root, cfg, layout, project):
    """Only a toolpath should be loadable. Geometry belongs in the project."""
    code = "Metadata/plate_1.gcode"
    assert [n for n in z.namelist() if n.endswith(".gcode")] == [code]
    assert not any(n.startswith(("3D/Objects/", "3D/_rels/")) for n in z.namelist())
    assert len(root.find("{*}resources")) == len(root.find("{*}build")) == 0
    assert not cfg.findall(".//model_instance") and not cfg.findall("./object")
    plate, = cfg.findall("./plate")
    assert plate.find("metadata[@key='gcode_file']").get("value") == code
    links = ET.fromstring(z.read("Metadata/_rels/model_settings.config.rels"))
    assert [rel.get("Target") for rel in links] == ["/" + code]
    assert z.read("Metadata/plate_1.png").startswith(b"\x89PNG\r\n\x1a\n")
    data = json.loads(z.read("Metadata/plate_1.json"))
    info, = ET.fromstring(z.read("Metadata/slice_info.config")).findall("./plate")
    attrs = {m.get("key"): m.get("value") for m in info.findall("metadata")}
    assert attrs["printer_model_id"] == "N1" and attrs["nozzle_diameters"] == "0.4"
    assert abs(float(attrs["first_layer_time"]) - data["first_layer_time"]) < 1e-5
    names = [name for name, _, _ in layout]
    assert [obj["name"] for obj in data["bbox_objects"]] == names
    objects = info.findall("object")
    assert [obj.get("name") for obj in objects] == names
    assert all(obj.get("skipped") == "false" for obj in objects)
    labels = ",".join(obj.get("identify_id") for obj in objects)
    assert f"; model label id: {labels}\n".encode() in z.read(code)
    with ZipFile(project) as editable:
        key = "Metadata/project_settings.config"
        assert json.loads(z.read(key)) == json.loads(editable.read(key))
    print(project.name, "direct print OK", names)


def verify_archive(path, layout, objs):
    with ZipFile(path) as z:
        assert not z.testzip() and len(z.namelist()) == len(set(z.namelist()))
        assert ("Metadata/plate_1.gcode" in z.namelist()) == path.name.endswith(".gcode.3mf")
        for name in z.namelist():
            if name.endswith((".config", ".model", ".gcode", ".json")):
                data = z.read(name)
                assert all(k not in data for k in [b":/Users/", b":\\Users\\", b".dpapi", b"@qq.com"])
        root = ET.fromstring(z.read("3D/3dmodel.model"))
        cfg = ET.fromstring(z.read("Metadata/model_settings.config"))
        assert root.get("unit") == "millimeter"
        if path.name.endswith(".gcode.3mf"):
            project = path.parent.parent / "projects" / path.name.replace(".gcode.3mf", ".3mf")
            verify_direct(z, root, cfg, layout, project)
            return
        items = root.findall("./{*}build/{*}item")
        assert len(items) == len(layout)
        for item, (name, x, y) in zip(items, layout, strict=True):
            assert item.get("printable") == "1"
            no = item.get("objectid")
            assert cfg.find(f"./object[@id='{no}']/metadata[@key='name']").get("value") == name
            part = root.find(f"./{{*}}resources/{{*}}object[@id='{no}']/{{*}}components/{{*}}component")
            ident = part.get("objectid")
            fn = next(v for k, v in part.attrib.items() if k.endswith("}path"))
            contents = ET.fromstring(z.read(fn.lstrip("/")))
            body = contents.find(f".//{{*}}object[@id='{ident}']/{{*}}mesh")
            vertices = np.array(
                [[float(v.get(axis)) for axis in "xyz"] for v in body.find("{*}vertices")]
            )
            faces = [[int(t.get(f"v{i}")) for i in (1, 2, 3)] for t in body.find("{*}triangles")]
            for obj in (part, item):
                mat = np.array(list(map(float, obj.get("transform").split()))).reshape(4, 3)
                assert np.allclose(mat[:3], np.eye(3)), (name, mat)
                vertices += mat[3]
            t = tm.Trimesh(vertices, faces, process=False)
            validate(t)
            target = objs["key" if name.startswith("key_") else name]
            assert np.allclose(t.bounds[0], [x, y, 0], rtol=0, atol=0.0001), (name, t.bounds)
            assert np.allclose(t.extents, target.extents, rtol=0, atol=0.0001)
            assert len(t.faces) == len(target.faces)
            assert abs(t.volume - target.volume) < 0.02
            # The Studio split files preserve vertex topology while re-centering.
            # Compare STL and export as sorted edge-connected triangle sets.
            t.apply_translation([-x, -y, 0])
            same = triangles(t) & triangles(target)
            if len(same) != len(target.faces):
                # Rounding at a decimal midpoint can split equivalent triples.
                # Reconcile only using exact vertex matches within 0.02 micron.
                table = {}
                for j, v in enumerate(target.vertices):
                    table.setdefault(tuple(np.floor(v * 100).astype(int)), []).append(j)
                mapping = []
                for v in t.vertices:
                    js = table.get(tuple(np.floor(v * 100).astype(int)), [])
                    valid = [k for k in js if np.max(np.abs(target.vertices[k] - v)) < 0.00002]
                    if len(valid) != 1:
                        valid = np.flatnonzero(np.max(np.abs(target.vertices - v), axis=1) < 0.00002)
                    assert len(valid) == 1, (name, v, valid)
                    mapping.append(valid[0])
                assert len(set(mapping)) == len(t.vertices) == len(target.vertices)

                def topology(f):
                    return {tuple(sorted(v)) for v in f}

                assert topology(np.asarray(mapping)[t.faces]) == topology(target.faces)
        print(path.name, len(items), "meshes, identity transforms, positions OK")


def verify():
    for base, alt in [(HERE, False), (HERE / "full142", True)]:
        audit(base, alt)
        parts = make(0 if alt else 0.2)[0]
        sources = {}
        for key, m in parts.items():
            src = base / "front.stl" if alt and key == "front" else HERE / "models" / (key + ".stl")
            t = tm.load_mesh(src)
            validate(t)
            cad = mesh(m)
            assert len(t.faces) == len(cad.faces)
            assert np.allclose(t.triangles, cad.triangles, atol=0.00002, rtol=0)
            sources[key] = t
        for k, v in JOBS.items():
            if alt and k == "02_mask_keys":
                continue
            for kind in ("projects", "print"):
                (p,) = (base / kind).glob("D1_R4_" + k + "*.3mf")
                verify_archive(p, v, sources)


def pack(dest):
    files = [HERE / "START.html", HERE / "README.md"]
    for folder in ("print", "projects", "acrylic", "models", "full142", "review"):
        files += sorted(f for f in (HERE / folder).rglob("*") if f.is_file())
    entries = {p.relative_to(HERE).as_posix(): p for p in files}
    assert all(
        p.suffix.lower() in (".png", ".json", ".3mf", ".stl", ".dxf", ".step", ".md", ".html")
        for p in files
    )
    sums = "".join(f"{digest(p)}  {n}\n" for n, p in sorted(entries.items()))
    (HERE / "SHA256SUMS.txt").write_text(sums, encoding="utf8", newline="\n")
    entries["SHA256SUMS.txt"] = HERE / "SHA256SUMS.txt"
    dest.parent.mkdir(parents=True, exist_ok=True)
    with ZipFile(dest, "w", compression=ZIP_DEFLATED) as z:
        for n, p in entries.items():
            z.write(p, n)
    with ZipFile(dest) as z:
        assert z.testzip() is None and set(z.namelist()) == entries.keys()
        for n, p in entries.items():
            assert z.read(n) == p.read_bytes()
        print(len(entries), "files packed", digest(dest))


if __name__ == "__main__":
    cli = argparse.ArgumentParser()
    cli.add_argument("--zip", type=Path)
    args = cli.parse_args()
    verify()
    if args.zip:
        pack(args.zip)
