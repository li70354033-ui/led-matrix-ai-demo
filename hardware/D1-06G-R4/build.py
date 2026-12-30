"""Build two bed layouts. The optional --nominal setting omits take-up nibs
for a replacement acrylic cut to full 142 x 48. Use its own output root.
"""

import argparse
import json
from pathlib import Path

import numpy as np
import trimesh as tm
import core3mf
from design import make, HERE

JOBS = {
    "01_case": [("front", 16.0, 26.0), ("back", 16.0, 96.0)],
    "02_mask_keys": [("mask", 19.1, 51.0), ("key_1", 75.7, 116.0), ("key_2", 95.7, 116.0)],
}


def build(work, out, nominal=False):
    parts, _, _ = make(0 if nominal else 0.2)
    meshes = {}
    record = {"nominal": nominal, "stl": {}, "plates": {}}
    work.mkdir(parents=True, exist_ok=True)
    (out / "models").mkdir(parents=True, exist_ok=True)
    for name, m in parts.items():
        assert len(m.decompose()) == 1
        mesh = core3mf.mesh(m)
        dest = out / "models" / (name + ".stl")
        mesh.export(dest)
        read = tm.load_mesh(dest)
        core3mf.validate(read)
        assert np.allclose(mesh.extents, read.extents, atol=1e-5)
        assert abs(mesh.volume - read.volume) < 0.01
        record["stl"][name] = dict(
            core3mf.metrics(read), sha256=core3mf.sha256(dest.read_bytes()).hexdigest()
        )
        meshes[name] = mesh
    meshes["key_1"] = meshes["key_2"] = meshes["key"]
    for label, objs in JOBS.items():
        record["plates"][label] = core3mf.plate(work, label, objs, meshes)
    (work / "mesh.json").write_text(json.dumps(record, indent=2) + "\n", encoding="utf8")
    print("Two layouts, five objects verified", work)


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("work", type=Path)
    p.add_argument("out", type=Path)
    p.add_argument("--nominal", action="store_true")
    args = p.parse_args()
    if args.nominal and args.out.resolve() == HERE:
        raise SystemExit("Keep alternative geometry separate from the release.")
    build(args.work.resolve(), args.out.resolve(), args.nominal)
