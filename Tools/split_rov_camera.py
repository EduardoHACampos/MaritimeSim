"""
MaritimeSim - takes the main camera's pan-and-tilt off the Doc Ricketts model so it can move.

The model's main camera hangs at the front, low between the manipulators: a vertical pan post, a horizontal tilt axle
under it, and the camera (a clamp, a 63 cm housing and its front port) hanging from the axle. In the model it is frozen
inside the "equipment" mesh. This script (run after split_rov_arm.py, on its arm-less copy):
  1. finds those pieces (loose parts of the equipment mesh) by where they are;
  2. writes cam_pan.glb (the tilt axle: turns with the pan) and cam_tilt.glb (clamp + housing + port: tilts too), both
     with their origin on the pivot where the pan and tilt axes cross, in the model's own axes;
  3. writes doc_ricketts_rov_noarm_nocam.fbx: the same FBX with those polygons taken out of the equipment mesh (the
     per-corner normals, colours and UV indices filtered to match, the edge list rebuilt), so no frozen copy remains.
The pan post itself (the motor) stays on the vehicle.

Standard library only, runs with Unreal's bundled Python:
  python.exe Tools/split_rov_camera.py SourceArt/Models/doc_ricketts/source/doc_ricketts_rov_noarm.fbx SourceArt/Models/doc_ricketts/camera
"""

import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from split_rov_arm import block_span, components, corners, read_fbx, write_glb  # noqa: E402
from find_rov_lamps import model_info  # noqa: E402

# Box centres of the pieces in the FBX's axes (cm; the imported mesh has (x, z, y)). Measured with find_rov_lamps.py.
PIVOT = (0.0, 68.6, 117.1)            # where the pan axis (vertical) crosses the tilt axle (along x)
PAN_PIECES = {"tilt axle": (0.0, 68.6, 117.1)}
TILT_PIECES = {"clamp": (0.0, 55.9, 115.7), "housing": (0.0, 48.8, 118.2), "port": (0.0, 48.9, 146.1)}


def array_tokens(block, name):
    m = re.search(r"(%s: \*)(\d+)( \{\s*a: )([^}]*)(\})" % name, block)
    if not m:
        return None, None
    return m, [t for t in m.group(4).replace("\n", "").split(",") if t.strip()]


def replace_array(block, name, tokens):
    m, _ = array_tokens(block, name)
    lines = []
    for i in range(0, len(tokens), 16):
        lines.append(",".join(tokens[i:i + 16]))
    body = (",\n").join(lines)
    return block[:m.start()] + "%s: *%d {\n\t\t\ta: %s\n\t\t} " % (name, len(tokens), body) + block[m.end():]


def main():
    fbx_path, out_dir = sys.argv[1], sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    txt = read_fbx(fbx_path)
    info = model_info(txt)
    geom = info["equipment"]["geom"]
    verts, polys = corners(txt, geom)

    found = {}
    for ids in components(verts, polys):
        lo = [min(verts[v][a] for v in ids) for a in range(3)]
        hi = [max(verts[v][a] for v in ids) for a in range(3)]
        c = tuple((lo[a] + hi[a]) / 2 for a in range(3))
        for name, want in list(PAN_PIECES.items()) + list(TILT_PIECES.items()):
            if math.dist(c, want) < 1.0:
                if name in found:
                    raise SystemExit("two pieces matched '%s'" % name)
                found[name] = set(ids)
    missing = [n for n in list(PAN_PIECES) + list(TILT_PIECES) if n not in found]
    if missing:
        raise SystemExit("not found: %s (the file differs from the one this script was written for)" % ", ".join(missing))

    pan_v = set().union(*(found[n] for n in PAN_PIECES))
    tilt_v = set().union(*(found[n] for n in TILT_PIECES))
    pan_polys = [p for p in polys if p[0][0] in pan_v]
    tilt_polys = [p for p in polys if p[0][0] in tilt_v]
    t1 = write_glb(os.path.join(out_dir, "cam_pan.glb"), verts, pan_polys, PIVOT)
    t2 = write_glb(os.path.join(out_dir, "cam_tilt.glb"), verts, tilt_polys, PIVOT)

    # The equipment mesh without them.
    start, end = block_span(txt, txt.index("Geometry: %s," % geom))
    block = txt[start:end]
    _, pvi = array_tokens(block, "PolygonVertexIndex")
    _, nrm = array_tokens(block, "Normals")
    _, col = array_tokens(block, "Colors")
    _, uvi = array_tokens(block, "UVIndex")
    gone = pan_v | tilt_v
    keep_pvi, keep_nrm, keep_col, keep_uvi = [], [], [], []
    corner = 0
    poly = []
    for tok in pvi:
        i = int(tok)
        poly.append((corner, i))
        corner += 1
        if i < 0:
            first = poly[0][1] if poly[0][1] >= 0 else ~poly[0][1]
            if first not in gone:
                for c, j in poly:
                    keep_pvi.append(str(j))
                    keep_nrm += nrm[3 * c:3 * c + 3]
                    if col:
                        keep_col += col[4 * c:4 * c + 4]
                    if uvi:
                        keep_uvi.append(uvi[c])
            poly = []
    # Edges: for each edge, the polygon-vertex where it starts, in the order the polygons first meet it (as the FBX SDK).
    edges, seen = [], set()
    corner = 0
    poly = []
    for tok in keep_pvi:
        i = int(tok)
        poly.append(i if i >= 0 else ~i)
        if i < 0:
            for k in range(len(poly)):
                a, b = poly[k], poly[(k + 1) % len(poly)]
                key = (min(a, b), max(a, b))
                if key not in seen:
                    seen.add(key)
                    edges.append(str(corner + k))
            corner += len(poly)
            poly = []
    block = replace_array(block, "PolygonVertexIndex", keep_pvi)
    block = replace_array(block, "Edges", edges)
    block = replace_array(block, "Normals", keep_nrm)
    if col:
        block = replace_array(block, "Colors", keep_col)
    if uvi:
        block = replace_array(block, "UVIndex", keep_uvi)
    out = txt[:start] + block + txt[end:]
    out_path = os.path.join(os.path.dirname(fbx_path), "doc_ricketts_rov_noarm_nocam.fbx")
    with open(out_path, "w", encoding="latin-1", newline="\n") as f:
        f.write(out)

    removed = len(polys) - sum(1 for t in keep_pvi if int(t) < 0)
    print("pan  (tilt axle): %d triangles -> cam_pan.glb" % t1)
    print("tilt (clamp, housing, port): %d triangles -> cam_tilt.glb" % t2)
    print("pivot (FBX axes, cm): %s -> imported mesh axes (%.1f, %.1f, %.1f)" % (PIVOT, PIVOT[0], PIVOT[2], PIVOT[1]))
    print("equipment: %d of %d polygons removed -> %s" % (removed, len(polys), out_path))


if __name__ == "__main__":
    main()
