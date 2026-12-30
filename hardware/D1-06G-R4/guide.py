"""Offline assembly page, using the same B-rep approximations as the two plates."""

import base64
import json
import numpy as np

from design import HERE, make, electronics, layer, port


def build():
    _, a, _ = make()
    el = electronics()

    # The PCB is simplified. The port shown here is open to illustrate orientation.
    def socket(w, h, r, x1, x2):
        return port(27.0, 7.03, w, h, r, x1, x2)

    el["jack"] = socket(8.94, 3.26, 1.48, 138.16, 145.51) - socket(8.34, 2.56, 1.22, 139.0, 145.6)
    el["inner"] = socket(8.34, 2.56, 1.22, 139.0, 144.39)
    el["tab"] = socket(6.68, 0.52, 0.15, 144.39, 145.02)
    a.update(el)
    a["glass"] = layer(141.6, 47.6, 5, 1.2, 2.2)
    colors = {
        "front": "#f6ebd8",
        "back": "#e0d7c4",
        "mask": "#343b3e",
        "key": "#f06c38",
        "pcb": "#172321",
        "jack": "#c5d1d8",
        "inner": "#152322",
        "tab": "#d7dad7",
        "lamp": "#92d274",
        "switch": "#404848",
        "actuator": "#c4c7be",
        "antenna": "#6b8580",
        "glass": "#192524",
    }
    scene = []
    for name, tint in colors.items():
        m = a[name].to_mesh64()
        v = np.array(m.vert_properties[:, :3], copy=True)
        v[:, 0] -= 74
        v[:, 1] = 27 - v[:, 1]
        v[:, 2] = 11 - v[:, 2]
        spread = {"front": -2.0, "back": 1.6, "mask": -0.58, "glass": -1.25}.get(name, 0.4)
        scene.append([name, tint, spread, 1, np.round(v, 5).tolist(), m.tri_verts.tolist()])
    html = (HERE / "guide.template.html").read_text(encoding="utf8")
    html = html.replace("@@SCENE@@", json.dumps(scene, separators=(",", ":")))
    html = html.replace("@@SCRIPT@@", (HERE / "viewer.js").read_text(encoding="utf8"))
    for k in ("01_case", "02_mask_keys"):
        png = (HERE / "review" / (k + ".png")).read_bytes()
        html = html.replace("@@" + k + "@@", "data:image/png;base64," + base64.b64encode(png).decode())
    assert "@@" not in html
    (HERE / "START.html").write_text(html, encoding="utf8", newline="\n")


if __name__ == "__main__":
    build()
