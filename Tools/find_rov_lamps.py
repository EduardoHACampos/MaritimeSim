"""
MaritimeSim - finds the floodlights and the camera pieces on the Doc Ricketts model (read only).

The model's emissive texture (doc_ricketts_equipment_emissive.png) lights ONE small patch of the equipment's UV map: every
lamp lens is mapped onto it. So the lamps are the equipment polygons whose UVs fall in that patch; grouped by position,
each group is one lamp, and its average normal is where the lamp points. It also lists the loose pieces (connected
components) of the equipment near the front, to find the pan-and-tilt camera housing.

Positions are printed in the imported static mesh's axes (FBX (x, y, z) -> Unreal mesh (x, z, y), cm), the space of
ModelMesh in ARovPawn (the vehicle's front is +Y there; ModelOffset turns it to +X).

Standard library only, runs with Unreal's bundled Python:
  python.exe Tools/find_rov_lamps.py SourceArt/Models/doc_ricketts/source/doc_ricketts_rov_noarm.fbx
"""

import math
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from split_rov_arm import block_span, corners, components, read_fbx  # noqa: E402

# The lit patch of the emissive texture, in UV (v measured from the top of the image, as the texture is drawn).
PATCH_U, PATCH_V, PATCH_R = 0.605, 0.889, 0.045


def model_info(txt):
    models = {m.group(2): m.group(1) for m in re.finditer(r'Model: (-?\d+), "Model::([^"]*)"', txt)}
    geoms = [m.group(1) for m in re.finditer(r'Geometry: (-?\d+), "Geometry::[^"]*", "Mesh"', txt)]
    out = {}
    for name, mid in models.items():
        geom = next((g for g in geoms if re.search(r'C: "OO",%s,%s\b' % (g, mid), txt)), None)
        start, end = block_span(txt, txt.index('Model: %s,' % mid))
        block = txt[start:end]

        def prop(p, default):
            m = re.search(r'P: "%s",[^\n]*?,([-\d.e]+),([-\d.e]+),([-\d.e]+)' % p, block)
            return tuple(float(m.group(i)) for i in (1, 2, 3)) if m else default
        parent = re.search(r'C: "OO",%s,(-?\d+)' % mid, txt)
        parent_name = next((n for n, i in models.items() if parent and i == parent.group(1)), None)
        out[name] = dict(id=mid, geom=geom, t=prop("Lcl Translation", (0, 0, 0)), r=prop("Lcl Rotation", (0, 0, 0)),
                         s=prop("Lcl Scaling", (1, 1, 1)), parent=parent_name)
    return out


def rotate(p, r):
    # FBX Euler XYZ (applied X, then Y, then Z), degrees.
    x, y, z = p
    ax, ay, az = (math.radians(a) for a in r)
    y, z = y * math.cos(ax) - z * math.sin(ax), y * math.sin(ax) + z * math.cos(ax)
    x, z = x * math.cos(ay) + z * math.sin(ay), -x * math.sin(ay) + z * math.cos(ay)
    x, y = x * math.cos(az) - y * math.sin(az), x * math.sin(az) + y * math.cos(az)
    return (x, y, z)


def to_global(p, name, info, is_dir=False):
    while name:
        m = info[name]
        p = tuple(p[i] * m["s"][i] for i in range(3))
        p = rotate(p, m["r"])
        if not is_dir:
            p = tuple(p[i] + m["t"][i] for i in range(3))
        name = m["parent"]
    return p


def to_mesh(p):
    return (p[0], p[2], p[1])


def main():
    txt = read_fbx(sys.argv[1])
    info = model_info(txt)
    print("models (translation, rotation, scale, parent):")
    for name, m in info.items():
        print("  %-12s t=%s r=%s s=%s parent=%s geom=%s" % (name, m["t"], m["r"], m["s"], m["parent"], bool(m["geom"])))

    eq = info["equipment"]
    verts, polys = corners(txt, eq["geom"])
    # Lamp polygons: every corner's UV inside the patch (v flipped: FBX v grows upward, the image row downward).
    lamp_polys = []
    for p in polys:
        if all(math.hypot(c[2][0] - PATCH_U, (1.0 - c[2][1]) - PATCH_V) < PATCH_R for c in p):
            lamp_polys.append(p)
    print("\n%d lamp polygons" % len(lamp_polys))
    # Group them: polygons sharing vertices (or within 4 cm) are one lens.
    groups = []
    for p in lamp_polys:
        c = tuple(sum(verts[k[0]][a] for k in p) / len(p) for a in range(3))
        n = tuple(sum(k[1][a] for k in p) / len(p) for a in range(3))
        for g in groups:
            if math.dist(g["c"], c) < 12.0:
                g["pts"].append(c)
                g["ns"].append(n)
                g["c"] = tuple(sum(q[a] for q in g["pts"]) / len(g["pts"]) for a in range(3))
                break
        else:
            groups.append(dict(c=c, pts=[c], ns=[n]))
    print("lamps (mesh axes, cm; direction = average lens normal; radius = lens size):")
    for i, g in enumerate(sorted(groups, key=lambda g: (round(to_global(g["c"], "equipment", info)[0]), g["c"][1]))):
        centre = to_mesh(to_global(g["c"], "equipment", info))
        nsum = [sum(n[a] for n in g["ns"]) for a in range(3)]
        length = math.sqrt(sum(v * v for v in nsum)) or 1.0
        d = to_mesh(to_global(tuple(v / length for v in nsum), "equipment", info, is_dir=True))
        radius = max(math.dist(g["c"], q) for q in g["pts"])
        print("  lamp %d: at (%.1f, %.1f, %.1f) pointing (%.2f, %.2f, %.2f), %d polys, ~%.0f cm across"
              % (i, centre[0], centre[1], centre[2], d[0], d[1], d[2], len(g["pts"]), 2 * radius + 4))

    # Loose pieces of the equipment, biggest first, with their box in mesh axes: the camera housings are among them.
    print("\nequipment pieces (mesh axes, cm): centre / size / vertices")
    pieces = []
    for ids in components(verts, polys):
        pts = [to_mesh(to_global(verts[v], "equipment", info)) for v in ids]
        lo = [min(p[a] for p in pts) for a in range(3)]
        hi = [max(p[a] for p in pts) for a in range(3)]
        pieces.append((lo, hi, len(ids)))
    for lo, hi, n in sorted(pieces, key=lambda x: -x[2])[:80]:
        c = tuple((lo[a] + hi[a]) / 2 for a in range(3))
        size = tuple(hi[a] - lo[a] for a in range(3))
        print("  (%7.1f %7.1f %7.1f)  size (%6.1f %6.1f %6.1f)  %d" % (c + size + (n,)))


if __name__ == "__main__":
    main()
