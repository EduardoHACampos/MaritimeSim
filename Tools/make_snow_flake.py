# MaritimeSim - writes the marine snow flake mesh: SourceArt/Models/marine_snow/snow_flake.glb
#
# An 80-triangle icosphere, slightly flattened and lumpy like an organic aggregate, 1 m across (the ocean
# scales each instance down to 0.4-2.6 cm). Smooth normals, so under a lamp it reads as a soft round speck
# instead of the little box a cube shows once flakes are big enough to be seen. No dependencies: run with
# any Python 3 (e.g. Unreal's own: Engine/Binaries/ThirdParty/Python3/Win64/python.exe).

import json
import math
import os
import random
import struct

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "SourceArt", "Models", "marine_snow", "snow_flake.glb")


def normalize(v):
    n = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / n, v[1] / n, v[2] / n)


def icosphere():
    t = (1.0 + math.sqrt(5.0)) / 2.0
    verts = [normalize(v) for v in [(-1, t, 0), (1, t, 0), (-1, -t, 0), (1, -t, 0), (0, -1, t), (0, 1, t),
                                     (0, -1, -t), (0, 1, -t), (t, 0, -1), (t, 0, 1), (-t, 0, -1), (-t, 0, 1)]]
    faces = [(0, 11, 5), (0, 5, 1), (0, 1, 7), (0, 7, 10), (0, 10, 11), (1, 5, 9), (5, 11, 4), (11, 10, 2),
             (10, 7, 6), (7, 1, 8), (3, 9, 4), (3, 4, 2), (3, 2, 6), (3, 6, 8), (3, 8, 9), (4, 9, 5), (2, 4, 11),
             (6, 2, 10), (8, 6, 7), (9, 8, 1)]
    cache = {}

    def mid(a, b):
        key = (min(a, b), max(a, b))
        if key not in cache:
            va, vb = verts[a], verts[b]
            verts.append(normalize(((va[0] + vb[0]) / 2, (va[1] + vb[1]) / 2, (va[2] + vb[2]) / 2)))
            cache[key] = len(verts) - 1
        return cache[key]

    out = []
    for a, b, c in faces:   # one subdivision: 20 -> 80 triangles
        ab, bc, ca = mid(a, b), mid(b, c), mid(c, a)
        out += [(a, ab, ca), (b, bc, ab), (c, ca, bc), (ab, bc, ca)]
    return verts, out


def main():
    verts, faces = icosphere()
    rnd = random.Random(7)
    # Flattened and lumpy (marine snow is loose aggregates, not beads), 1 m across at most.
    verts = [(v[0] * 0.5 * (1 + rnd.uniform(-0.12, 0.12)), v[1] * 0.42 * (1 + rnd.uniform(-0.12, 0.12)),
              v[2] * 0.33 * (1 + rnd.uniform(-0.12, 0.12))) for v in verts]
    # Outward winding (glTF front faces are counter-clockwise), then smooth vertex normals.
    fixed = []
    for a, b, c in faces:
        pa, pb, pc = verts[a], verts[b], verts[c]
        e1 = [pb[i] - pa[i] for i in range(3)]
        e2 = [pc[i] - pa[i] for i in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        centre = [(pa[i] + pb[i] + pc[i]) / 3 for i in range(3)]
        fixed.append((a, b, c) if sum(n[i] * centre[i] for i in range(3)) > 0 else (a, c, b))
    normals = [[0.0, 0.0, 0.0] for _ in verts]
    for a, b, c in fixed:
        pa, pb, pc = verts[a], verts[b], verts[c]
        e1 = [pb[i] - pa[i] for i in range(3)]
        e2 = [pc[i] - pa[i] for i in range(3)]
        n = (e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0])
        for v in (a, b, c):
            for i in range(3):
                normals[v][i] += n[i]
    normals = [normalize(n) for n in normals]

    pos = b"".join(struct.pack("<3f", *v) for v in verts)
    nrm = b"".join(struct.pack("<3f", *n) for n in normals)
    idx = b"".join(struct.pack("<3H", *f) for f in fixed)
    blob = pos + nrm + idx
    lo = [min(v[i] for v in verts) for i in range(3)]
    hi = [max(v[i] for v in verts) for i in range(3)]
    gltf = {
        "asset": {"version": "2.0", "generator": "MaritimeSim make_snow_flake.py"},
        "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": "snow_flake"}],
        "meshes": [{"name": "snow_flake", "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "indices": 2}]}],
        "buffers": [{"byteLength": len(blob)}],
        "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": len(pos), "target": 34962},
                        {"buffer": 0, "byteOffset": len(pos), "byteLength": len(nrm), "target": 34962},
                        {"buffer": 0, "byteOffset": len(pos) + len(nrm), "byteLength": len(idx), "target": 34963}],
        "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(verts), "type": "VEC3", "min": lo, "max": hi},
                      {"bufferView": 1, "componentType": 5126, "count": len(verts), "type": "VEC3"},
                      {"bufferView": 2, "componentType": 5123, "count": len(fixed) * 3, "type": "SCALAR"}],
    }
    js = json.dumps(gltf, separators=(",", ":")).encode("utf-8")
    js += b" " * ((4 - len(js) % 4) % 4)
    blob += b"\0" * ((4 - len(blob) % 4) % 4)
    data = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(js) + 8 + len(blob))
    data += struct.pack("<I4s", len(js), b"JSON") + js + struct.pack("<I4s", len(blob), b"BIN\0") + blob
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as f:
        f.write(data)
    print("wrote %s: %d vertices, %d triangles" % (os.path.normpath(OUT), len(verts), len(fixed)))


if __name__ == "__main__":
    main()
