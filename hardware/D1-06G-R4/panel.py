"""Generate and reopen exact millimetre sheet profiles. No kerf offset."""

import math
import os
from pathlib import Path

import ezdxf
from ezdxf import bbox
import gmsh
import numpy as np


def make(w, h):
    r, t = 5.0, 1.0
    name = f"D1_PMMA_{w:g}x{h:g}x1_R5"

    area = w * h - (4 - math.pi) * r * r
    gmsh.initialize([], readConfigFiles=False)
    gmsh.option.setNumber("General.Terminal", 0)
    occ = gmsh.model.occ
    step = name + ".step"
    try:
        gmsh.model.add(name)
        rect = occ.addRectangle(0.0, 0.0, 0.0, w, h, roundedRadius=r)
        occ.extrude([(2, rect)], 0, 0, t)
        occ.synchronize()
        gmsh.write(step)
        # Ensure the AP214 physical file identifies its schema even on OCCT versions emitting an empty field.
        raw = Path(step).read_text("ascii")
        assert "'automotive_design'" in raw and "SI_UNIT(.MILLI.,.METRE.)" in raw
        data = raw.split("ENDSEC;", 1)[1].replace("Open CASCADE STEP translator 8.0 1", name)
        header = f"""ISO-10303-21;
HEADER;
FILE_DESCRIPTION(('PMMA front panel, {w} x {h} x 1 mm, four R5 corners'),'2;1');
FILE_NAME('{step}','{raw.split("Shape Model','")[1].split("'")[0]}',('D1'),('D1'),'Open CASCADE STEP processor','Open CASCADE','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN'));
ENDSEC;"""
        Path(step).write_text(header + data, encoding="ascii")
        gmsh.clear()
        gmsh.model.add("readback")
        occ.importShapes(step)
        occ.synchronize()
        solids = gmsh.model.getEntities(3)
        assert len(solids) == 1
        assert len(gmsh.model.getEntities(2)) == 10
        assert np.allclose(gmsh.model.getBoundingBox(-1, -1), [0, 0, 0, w, h, t], atol=2.0e-6, rtol=0)
        assert abs(occ.getMass(*solids[0]) - area * t) < 1.0e-5
        assert np.allclose(occ.getCenterOfMass(*solids[0]), [w / 2, h / 2, 0.5])
        circles = [v for v in gmsh.model.getEntities(1) if gmsh.model.getType(*v) == "Circle"]
        assert len(circles) == 8 and all(
            abs(occ.getMass(*v) - math.pi * r / 2) < 1.0e-6 for v in circles
        )
        print("STEP", solids, occ.getMass(*solids[0]), len(circles))
    finally:
        gmsh.finalize()
    doc = ezdxf.new("R2000", units=ezdxf.units.MM)
    doc.header["$MEASUREMENT"] = 1
    doc.layers.add("CUT", color=7)
    b = math.tan(math.pi / 8)
    vertices = [
        (5, 0, 0),
        (w - r, 0, b),
        (w, r, 0),
        (w, h - r, b),
        (w - r, h, 0),
        (r, h, b),
        (0, h - r, 0),
        (0, 5, b),
    ]
    doc.modelspace().add_lwpolyline(vertices, format="xyb", close=True, dxfattribs={"layer": "CUT"})
    doc.set_modelspace_vport(65, center=(w / 2, h / 2))
    doc.saveas(name + ".dxf")
    d = ezdxf.readfile(name + ".dxf")
    audit = d.audit()
    assert (
        d.units == ezdxf.units.MM and not audit.errors and not audit.fixes and len(d.modelspace()) == 1
    )
    line = list(d.modelspace())[0]
    assert line.closed and line.dxftype() == "LWPOLYLINE" and len(line) == 8
    assert np.allclose(line.get_points("xyb"), vertices)
    edges = list(line.virtual_entities())
    assert [e.dxftype() for e in edges] == ["LINE", "ARC"] * 4 and all(
        abs(e.dxf.radius - 5) < 1.0e-6 for e in edges[1::2]
    )
    assert np.allclose(bbox.extents(edges).size, (w, h, 0), atol=1.0e-6)
    print("DXF", line.closed, bbox.extents(edges).size)


if __name__ == "__main__":
    base = Path(__file__).resolve().parent
    for folder, w, h in [("acrylic", 141.6, 47.6), ("full142/acrylic", 142.0, 48.0)]:
        target = base / folder
        target.mkdir(parents=True, exist_ok=True)
        os.chdir(target)
        make(w, h)
