"""Serialize verified meshes in bed coordinates using 3MF Core 1.0."""

import math
import zipfile
from hashlib import sha256
import xml.etree.ElementTree as ET

import networkx as nx
import numpy as np
import trimesh as tm


def mesh(model):
    m = model.to_mesh64()
    t = tm.Trimesh(np.asarray(m.vert_properties)[:, :3], m.tri_verts, process=False)
    # Round only sub-micron numerical drift before binary STL export.
    t.vertices = np.round(t.vertices, 6)
    t.merge_vertices()
    t.update_faces(t.nondegenerate_faces(height=1.0e-6))
    t.remove_unreferenced_vertices()
    t.apply_translation(-t.bounds[0])
    validate(t)
    return t


def validate(t):
    assert t.is_volume and t.is_winding_consistent and t.is_watertight
    g = nx.Graph()
    g.add_nodes_from(range(len(t.vertices)))
    g.add_edges_from(t.edges_unique)
    assert nx.is_connected(g) and np.min(t.area_faces) > 1.0e-10


def metrics(t):
    return dict(
        size_mm=np.round(t.extents, 4).tolist(),
        volume_cm3=round(t.volume / 1e3, 4),
        faces=len(t.faces),
        closed=bool(t.is_watertight),
        single_body=True,
        consistent=bool(t.is_winding_consistent),
    )


def read_mesh(f):
    if isinstance(f, tm.Scene):
        return f.to_geometry()
    return f


def plate(OUT, filename, positions, meshes):
    # Pure 3MF Core 1.0. One printable object per mesh, no vendor-specific settings.
    core = "http://schemas.microsoft.com/3dmanufacturing/core/2015/02"
    doc = ET.Element("model", {"unit": "millimeter", "xml:lang": "en-US", "xmlns": core})
    ET.SubElement(doc, "metadata", {"name": "Title"}).text = filename
    resources = ET.SubElement(doc, "resources")
    build = ET.SubElement(doc, "build")
    extents = {}
    for n, (name, x, y) in enumerate(positions, 1):
        t = meshes[name]
        obj = ET.SubElement(resources, "object", id=str(n), type="model", name=name)
        node = ET.SubElement(obj, "mesh")
        vertices = ET.SubElement(node, "vertices")
        triangles = ET.SubElement(node, "triangles")
        for vx, vy, vz in t.vertices:
            ET.SubElement(vertices, "vertex", x=f"{vx:.6f}", y=f"{vy:.6f}", z=f"{vz:.6f}")
        for i, j, k in t.faces:
            ET.SubElement(triangles, "triangle", v1=str(i), v2=str(j), v3=str(k))
        ET.SubElement(build, "item", objectid=str(n), transform=f"1 0 0 0 1 0 0 0 1 {x} {y} 0")
        box = [x, y, x + t.extents[0], y + t.extents[1]]
        assert min(box[:2]) >= 5 and max(box[2:]) <= 175
        for old in extents.values():
            assert (
                max(old[0] - box[2], old[1] - box[3], box[0] - old[2], box[1] - old[3]) >= 10.0 - 1e-5
            ), (name, old, box)
        extents[name] = box
    types = b'<?xml version="1.0" encoding="UTF-8"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="model" ContentType="application/vnd.ms-package.3dmanufacturing-3dmodel+xml"/></Types>'
    rels = b'<?xml version="1.0" encoding="UTF-8"?><Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Target="/3D/3dmodel.model" Id="rel01" Type="http://schemas.microsoft.com/3dmanufacturing/2013/01/3dmodel"/></Relationships>'
    dest = OUT / (filename + ".3mf")
    with zipfile.ZipFile(dest, "w") as z:
        for k, data in [
            ("[Content_Types].xml", types),
            ("_rels/.rels", rels),
            ("3D/3dmodel.model", ET.tostring(doc, encoding="utf-8", xml_declaration=True)),
        ]:
            info = zipfile.ZipInfo(k, (2026, 12, 30, 0, 0, 0))
            z.writestr(info, data, compress_type=zipfile.ZIP_DEFLATED)
    scene = tm.load_scene(dest)
    assert len(scene.geometry) == len(positions)
    for t in scene.geometry.values():
        validate(t)
    assert math.isclose(scene.volume, sum(meshes[name].volume for name, x, y in positions), rel_tol=1e-5)
    assert np.min(scene.bounds[0, :2]) >= 5 and np.max(scene.bounds[1, :2]) <= 175
    return {
        "objects": len(positions),
        "boxes_xy_mm": {k: np.round(v, 4).tolist() for k, v in extents.items()},
        "readback_ok": True,
        "sha256": sha256(dest.read_bytes()).hexdigest(),
    }
