"""
MaritimeSim - splits the Doc Ricketts manipulator into jointed segments.

The MBARI model (CC BY 4.0) ships the manipulator as ONE rigid mesh ("robotic_arm"), folded in its stowed pose,
merged with the rest of the vehicle on import. To articulate it, this script:
  1. reads the arm geometry from the ASCII FBX (positions, per-corner normals and UVs);
  2. separates its 9 loose pieces (connected components) and names them after the real arm's parts;
  3. finds each joint as the contact region between two consecutive pieces;
  4. writes one .glb per moving segment, with its origin ON its joint (so rotating the segment in Unreal
     rotates it about the joint), in the arm's own frame;
  5. writes a copy of the FBX without the arm, so the vehicle mesh no longer contains a frozen arm.
It prints the joint positions and the arm's mounting transform for ManipulatorArmComponent.cpp.

Standard library only, runs with Unreal's bundled Python:
  python.exe Tools/split_rov_arm.py SourceArt/Models/doc_ricketts/source/doc_ricketts_rov.fbx SourceArt/Models/doc_ricketts/arm
"""

import json
import math
import os
import re
import struct
import sys
from collections import defaultdict

# Reference centres (arm frame, cm) of the 9 pieces in this file, used only to tell them apart.
PIECES = {
    "base": (0.0, 10.8, 0.0),          # fixed pedestal bolted to the frame
    "turret": (-4.3, 13.2, 0.0),       # shoulder housing, turns on the pedestal (azimuth / slew)
    "upper": (-25.3, 61.5, 0.0),       # upper arm (shoulder pitch)
    "forearm": (-47.5, 81.0, 0.0),     # forearm (elbow)
    "wrist": (-60.3, 53.7, 0.0),       # wrist pitch housing
    "collar": (-61.0, 45.0, 0.0),      # wrist rotate collar
    "gripper": (-61.7, 35.1, 0.0),     # jaw body
    "jaw_a": (-63.3, 21.6, -2.4),
    "jaw_b": (-63.3, 21.6, 2.4),
}
# Moving segments (what Unreal animates) and the pieces each one carries.
SEGMENTS = {
    "Base": ["base"],
    "Turret": ["turret"],
    "Upper": ["upper"],
    "Forearm": ["forearm"],
    "Wrist": ["wrist"],
    "Gripper": ["collar", "gripper"],
    "JawA": ["jaw_a"],
    "JawB": ["jaw_b"],
}


def read_fbx(path):
    with open(path, encoding="latin-1") as f:
        return f.read()


def block_span(txt, pos):
    """(start, end) of the {...} block that opens after pos; end is just past the closing brace."""
    i = txt.index("{", pos)
    depth = 0
    for j in range(i, len(txt)):
        if txt[j] == "{":
            depth += 1
        elif txt[j] == "}":
            depth -= 1
            if depth == 0:
                return i, j + 1
    raise ValueError("unbalanced block")


def numbers(block, name):
    m = re.search(name + r": \*\d+ \{\s*a: ([^}]*)\}", block)
    return [float(v) for v in m.group(1).replace("\n", "").split(",") if v.strip()] if m else []


def find_ids(txt):
    models = {m.group(2): m.group(1) for m in re.finditer(r'Model: (-?\d+), "Model::([^"]*)"', txt)}
    geoms = [m.group(1) for m in re.finditer(r'Geometry: (-?\d+), "Geometry::[^"]*", "Mesh"', txt)]
    arm = models["robotic_arm"]
    geom = next(g for g in geoms if re.search(r'C: "OO",%s,%s\b' % (g, arm), txt))
    return arm, geom


def arm_transform(txt, arm):
    start, end = block_span(txt, txt.index('Model: %s,' % arm))
    block = txt[start:end]

    def prop(name, default):
        m = re.search(r'P: "%s",[^\n]*?,([-\d.e]+),([-\d.e]+),([-\d.e]+)' % name, block)
        return tuple(float(m.group(i)) for i in (1, 2, 3)) if m else default
    return prop("Lcl Translation", (0, 0, 0)), prop("Lcl Rotation", (0, 0, 0)), prop("Lcl Scaling", (1, 1, 1))


def corners(txt, geom):
    """Per polygon corner: (vertex index, normal, uv); and the polygon list."""
    start, end = block_span(txt, txt.index('Geometry: %s,' % geom))
    block = txt[start:end]
    pos = numbers(block, "Vertices")
    idx = [int(v) for v in numbers(block, "PolygonVertexIndex")]
    nrm = numbers(block, "Normals")
    uv = numbers(block, "UV")
    uvi = [int(v) for v in numbers(block, "UVIndex")]
    polys, cur = [], []
    for c, i in enumerate(idx):
        v = i if i >= 0 else ~i
        cur.append((v, tuple(nrm[3 * c:3 * c + 3]), (uv[2 * uvi[c]], uv[2 * uvi[c] + 1])))
        if i < 0:
            polys.append(cur)
            cur = []
    verts = [tuple(pos[3 * v:3 * v + 3]) for v in range(len(pos) // 3)]
    return verts, polys


def components(verts, polys):
    parent = list(range(len(verts)))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    for p in polys:
        for c in p[1:]:
            parent[find(c[0])] = find(p[0][0])
    groups = defaultdict(list)
    for v in range(len(verts)):
        groups[find(v)].append(v)
    return list(groups.values())


def centre(verts, ids):
    lo = [min(verts[v][a] for v in ids) for a in range(3)]
    hi = [max(verts[v][a] for v in ids) for a in range(3)]
    return tuple((lo[a] + hi[a]) / 2 for a in range(3))


def contact(verts, a_ids, b_ids):
    """Joint estimate: centroid of the vertices of either piece that come closest to the other piece."""
    def nearest(src, dst):
        return [(min(math.dist(verts[s], verts[d]) for d in dst), s) for s in src]
    pairs = nearest(a_ids, b_ids) + nearest(b_ids, a_ids)
    best = min(d for d, _ in pairs)
    close = [s for d, s in pairs if d <= best + 2.0]
    return tuple(sum(verts[s][a] for s in close) / len(close) for a in range(3)), best, len(close)


def write_glb(path, verts, polys, origin):
    """glTF 2.0 binary: positions in metres relative to origin, per-corner normals/UVs (vertices split where
    they differ), one material named like the FBX one. Same axes as the FBX (both are Y-up, right-handed), so
    Unreal converts both the same way."""
    keys, out_pos, out_nrm, out_uv, indices = {}, [], [], [], []
    for p in polys:
        ids = []
        for v, n, uv in p:
            key = (v, n, uv)
            if key not in keys:
                keys[key] = len(out_pos)
                out_pos.append(tuple((verts[v][a] - origin[a]) / 100.0 for a in range(3)))
                out_nrm.append(n)
                out_uv.append((uv[0], 1.0 - uv[1]))  # glTF's V axis points down
            ids.append(keys[key])
        for k in range(1, len(ids) - 1):  # fan triangulation (quads and n-gons)
            indices += [ids[0], ids[k], ids[k + 1]]

    pos_b = b"".join(struct.pack("<3f", *p) for p in out_pos)
    nrm_b = b"".join(struct.pack("<3f", *n) for n in out_nrm)
    uv_b = b"".join(struct.pack("<2f", *t) for t in out_uv)
    idx_b = b"".join(struct.pack("<I", i) for i in indices)
    binary = pos_b + nrm_b + uv_b + idx_b
    offsets = [0, len(pos_b), len(pos_b) + len(nrm_b), len(pos_b) + len(nrm_b) + len(uv_b)]
    lo = [min(p[a] for p in out_pos) for a in range(3)]
    hi = [max(p[a] for p in out_pos) for a in range(3)]
    gltf = {
        "asset": {"version": "2.0", "generator": "MaritimeSim split_rov_arm.py"},
        "scene": 0, "scenes": [{"nodes": [0]}],
        "nodes": [{"mesh": 0, "name": os.path.splitext(os.path.basename(path))[0]}],
        "materials": [{"name": "doc_ricketts_robotic_arm"}],
        "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1, "TEXCOORD_0": 2}, "indices": 3, "material": 0}]}],
        "buffers": [{"byteLength": len(binary)}],
        "bufferViews": [
            {"buffer": 0, "byteOffset": offsets[0], "byteLength": len(pos_b), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[1], "byteLength": len(nrm_b), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[2], "byteLength": len(uv_b), "target": 34962},
            {"buffer": 0, "byteOffset": offsets[3], "byteLength": len(idx_b), "target": 34963},
        ],
        "accessors": [
            {"bufferView": 0, "componentType": 5126, "count": len(out_pos), "type": "VEC3", "min": lo, "max": hi},
            {"bufferView": 1, "componentType": 5126, "count": len(out_nrm), "type": "VEC3"},
            {"bufferView": 2, "componentType": 5126, "count": len(out_uv), "type": "VEC2"},
            {"bufferView": 3, "componentType": 5125, "count": len(indices), "type": "SCALAR"},
        ],
    }
    js = json.dumps(gltf, separators=(",", ":")).encode()
    js += b" " * (-len(js) % 4)
    binary += b"\0" * (-len(binary) % 4)
    with open(path, "wb") as f:
        f.write(struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(binary)))
        f.write(struct.pack("<II", len(js), 0x4E4F534A) + js)
        f.write(struct.pack("<II", len(binary), 0x004E4942) + binary)
    return len(indices) // 3


def remove_arm(txt, arm, geom):
    """The FBX without the arm: its Model and Geometry blocks and every connection line naming them."""
    for obj in ('Model: %s,' % arm, 'Geometry: %s,' % geom):
        line_start = txt.rindex("\n", 0, txt.index(obj)) + 1
        _, end = block_span(txt, txt.index(obj))
        txt = txt[:line_start] + txt[end:]
    lines = [ln for ln in txt.split("\n") if not re.search(r'C: "O[OP]",(%s|%s)\b|C: "O[OP]",-?\d+,(%s|%s)\b' % (arm, geom, arm, geom), ln)]
    return "\n".join(lines)


def main():
    fbx_path, out_dir = sys.argv[1], sys.argv[2]
    os.makedirs(out_dir, exist_ok=True)
    txt = read_fbx(fbx_path)
    arm, geom = find_ids(txt)
    translation, rotation, scaling = arm_transform(txt, arm)
    verts, polys = corners(txt, geom)

    pieces = {}
    for ids in components(verts, polys):
        c = centre(verts, ids)
        name = min(PIECES, key=lambda k: math.dist(PIECES[k], c))
        if name in pieces:
            raise SystemExit("two pieces matched '%s': the file differs from the one this script was written for" % name)
        pieces[name] = ids
    if len(pieces) != len(PIECES):
        raise SystemExit("expected %d pieces, found %d" % (len(PIECES), len(pieces)))

    base_c = centre(verts, pieces["base"])
    gripper_c = centre(verts, pieces["gripper"] + pieces["collar"])
    joints = {
        # azimuth: vertical axis through the pedestal
        "Turret": (base_c[0], 0.0, base_c[2]),
        "Upper": contact(verts, pieces["turret"], pieces["upper"])[0],
        "Forearm": contact(verts, pieces["upper"], pieces["forearm"])[0],
        "Wrist": contact(verts, pieces["forearm"], pieces["wrist"])[0],
        # wrist rotate: along the jaw body's axis, at the joint with the wrist housing
        "Gripper": (gripper_c[0], contact(verts, pieces["wrist"], pieces["collar"])[0][1], gripper_c[2]),
        "JawA": centre(verts, pieces["jaw_a"]),
        "JawB": centre(verts, pieces["jaw_b"]),
        "Base": (0.0, 0.0, 0.0),
    }
    for a, b in (("turret", "upper"), ("upper", "forearm"), ("forearm", "wrist"), ("wrist", "collar")):
        point, gap, count = contact(verts, pieces[a], pieces[b])
        print("joint %-8s/%-8s at (%.2f, %.2f, %.2f) cm  closest gap %.2f cm  (%d vertices)" % ((a, b) + point + (gap, count)))

    triangles = 0
    for seg, names in SEGMENTS.items():
        ids = set(v for n in names for v in pieces[n])
        seg_polys = [p for p in polys if p[0][0] in ids]
        triangles += write_glb(os.path.join(out_dir, "arm_%s.glb" % seg.lower()), verts, seg_polys, joints[seg])

    no_arm = remove_arm(txt, arm, geom)
    no_arm_path = os.path.join(os.path.dirname(fbx_path), "doc_ricketts_rov_noarm.fbx")
    with open(no_arm_path, "w", encoding="latin-1", newline="\n") as f:
        f.write(no_arm)

    print("\narm node: translation %s rotation %s scaling %s (FBX, cm, deg)" % (translation, rotation, scaling))
    print("joints in the arm frame (FBX axes, cm):")
    for seg in SEGMENTS:
        print("  %-8s %s" % (seg, tuple(round(v, 2) for v in joints[seg])))
    print("%d segments, %d triangles -> %s" % (len(SEGMENTS), triangles, out_dir))
    print("vehicle without the arm -> %s" % no_arm_path)


if __name__ == "__main__":
    main()
