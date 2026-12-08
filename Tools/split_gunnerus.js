// MaritimeSim - prepares the R/V Gunnerus model (NTNU Gunnerus Open Data, CC BY-NC 4.0) for Unreal.
//
// The open-data glTF has 24 unnamed parts ("part00".."part23") and a single grey material. This script:
//  1. paints the parts with a realistic colour scheme (one material per group), so the imported ship isn't all grey;
//  2. writes two files: the ship, and the swinging part of the stern A-frame alone, so the LARS can swing it
//     about its hinge. The A-frame part (part02) is cut in two: legs + top beam swing; the deck foundations and
//     the hydraulic rams that drive it stay on the ship (on the real one they are bolted to the deck).
// The parts were identified from their size and position (see the notes): part02 = stern A-frame,
// part19/20 = azimuth thrusters, part03 = Palfinger crane, part08 = mast, part00 = hull, part01/14 = superstructure.
//
//  3. optimises the geometry for import: the scan-derived mesh has ~1.6 M triangles and no normals, which makes
//     Unreal's static mesh build run for 20+ minutes. Coincident duplicate faces are removed, vertices are welded,
//     the mesh is simplified within a 1-2 cm error, and normals are written with a crease angle (smooth on curved
//     plating, sharp on box corners).
//
// Usage (needs @gltf-transform/core, @gltf-transform/functions and meshoptimizer; NODE_PATH pointing at their
// node_modules):
//   node Tools/split_gunnerus.js SourceArt/Models/gunnerus/gunnerus_unreal.glb SourceArt/Models/gunnerus

const path = require("path");
const { NodeIO } = require("@gltf-transform/core");
const { weld, simplify, prune } = require("@gltf-transform/functions");
const { MeshoptSimplifier } = require("meshoptimizer");

const [, , source, outDir] = process.argv;
const AFRAME = 2;
const SIMPLIFY_RATIO = 0.25; // target fraction of triangles kept
const SIMPLIFY_ERROR = 0.0005; // max deviation as a fraction of each part's size (hull: ~2 cm)
const CREASE_DEG = 40; // faces meeting at a sharper angle than this get a hard edge

// Colours (linear RGB) of the real vessel: dark blue hull, white superstructure, orange A-frame, yellow cranes,
// red antifouling on the parts below the waterline.
const GROUPS = {
  hull: { rgb: [0.015, 0.03, 0.09], metal: 0.2, rough: 0.5, parts: [0] },
  superstructure: { rgb: [0.85, 0.85, 0.83], metal: 0.0, rough: 0.5, parts: [1, 8, 14] },
  deck: { rgb: [0.25, 0.27, 0.28], metal: 0.3, rough: 0.6, parts: [11, 17, 18] },
  aframe: { rgb: [0.8, 0.22, 0.02], metal: 0.3, rough: 0.45, parts: [AFRAME] },
  crane: { rgb: [0.85, 0.6, 0.02], metal: 0.3, rough: 0.45, parts: [3, 6] },
  underwater: { rgb: [0.3, 0.04, 0.03], metal: 0.1, rough: 0.7, parts: [19, 20, 21, 22, 23] },
  equipment: { rgb: [0.4, 0.42, 0.44], metal: 0.4, rough: 0.5, parts: [4, 5, 7, 9, 10, 12, 13, 15, 16] },
};

function partIndex(node) {
  const m = /^part(\d+)$/.exec(node.getName() || "");
  return m ? parseInt(m[1], 10) : -1;
}

function paint(doc) {
  const materials = {};
  for (const [name, g] of Object.entries(GROUPS)) {
    materials[name] = doc.createMaterial("M_Gunnerus_" + name)
      .setBaseColorFactor([...g.rgb, 1]).setMetallicFactor(g.metal).setRoughnessFactor(g.rough).setDoubleSided(true);
  }
  const groupOf = (index) => Object.keys(GROUPS).find((k) => GROUPS[k].parts.includes(index)) || "equipment";
  const old = doc.getRoot().listMaterials().filter((m) => !m.getName().startsWith("M_Gunnerus_"));

  for (const node of doc.getRoot().listNodes()) {
    const index = partIndex(node);
    if (index < 0) continue;
    for (const child of node.listChildren()) {
      const mesh = child.getMesh();
      if (mesh) mesh.listPrimitives().forEach((p) => p.setMaterial(materials[groupOf(index)]));
    }
  }
  old.forEach((m) => m.dispose());
}

// part02 geometry (model metres): the legs stand upright at X ~ -0.8 (0.35 m inside the transom) on hinge
// brackets at deck level (Y 4.1-4.3); the rams run from deck foundations at X 0.5-1.5 up to lugs on the legs at
// X ~ -0.57, Y ~4.85. A triangle belongs to the swinging frame if it is aft of the ram lugs or above them.
function isSwingingFrame(c) {
  return c[0] < -0.575 || c[1] > 5.1;
}

// Keeps only the triangles of a part for which keep(world-space centroid) is true.
function filterPart(doc, node, keep) {
  for (const child of [node, ...node.listChildren()]) {
    const mesh = child.getMesh();
    if (!mesh) continue;
    const m = child.getWorldMatrix();
    for (const prim of mesh.listPrimitives()) {
      const pos = prim.getAttribute("POSITION").getArray();
      const idx = prim.getIndices().getArray();
      const world = (i) => [0, 1, 2].map((r) => m[r] * pos[3 * i] + m[4 + r] * pos[3 * i + 1] + m[8 + r] * pos[3 * i + 2] + m[12 + r]);
      const kept = [];
      for (let t = 0; t < idx.length; t += 3) {
        const a = world(idx[t]), b = world(idx[t + 1]), c = world(idx[t + 2]);
        if (keep([(a[0] + b[0] + c[0]) / 3, (a[1] + b[1] + c[1]) / 3, (a[2] + b[2] + c[2]) / 3])) kept.push(idx[t], idx[t + 1], idx[t + 2]);
      }
      prim.setIndices(doc.createAccessor().setType("SCALAR").setArray(new Uint32Array(kept)).setBuffer(doc.getRoot().listBuffers()[0]));
    }
  }
}

function removePart(node) {
  for (const child of node.listChildren()) {
    const mesh = child.getMesh();
    if (mesh) mesh.dispose();
    child.dispose();
  }
  node.dispose();
}

// Vertex normals with a crease angle: each triangle corner averages (area-weighted) only the neighbouring faces
// within CREASE_DEG of its own face, and corners that end up with different normals become separate vertices.
function creaseNormals(doc, prim) {
  const pos = prim.getAttribute("POSITION").getArray();
  const idx = prim.getIndices().getArray();
  const triCount = idx.length / 3;
  const vertCount = pos.length / 3;
  const cosCrease = Math.cos((CREASE_DEG * Math.PI) / 180);

  const faceN = new Float32Array(triCount * 3); // unit face normal
  const faceA = new Float32Array(triCount); // twice the area (weight)
  for (let t = 0; t < triCount; t++) {
    const a = idx[3 * t] * 3, b = idx[3 * t + 1] * 3, c = idx[3 * t + 2] * 3;
    const ux = pos[b] - pos[a], uy = pos[b + 1] - pos[a + 1], uz = pos[b + 2] - pos[a + 2];
    const vx = pos[c] - pos[a], vy = pos[c + 1] - pos[a + 1], vz = pos[c + 2] - pos[a + 2];
    let nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
    const len = Math.hypot(nx, ny, nz);
    faceA[t] = len;
    if (len > 0) { nx /= len; ny /= len; nz /= len; }
    faceN[3 * t] = nx; faceN[3 * t + 1] = ny; faceN[3 * t + 2] = nz;
  }

  // faces around each vertex (CSR layout)
  const start = new Uint32Array(vertCount + 1);
  for (let i = 0; i < idx.length; i++) start[idx[i] + 1]++;
  for (let v = 0; v < vertCount; v++) start[v + 1] += start[v];
  const fill = start.slice(0, vertCount);
  const faces = new Uint32Array(idx.length);
  for (let i = 0; i < idx.length; i++) faces[fill[idx[i]]++] = (i / 3) | 0;

  const outPos = [], outNrm = [], outIdx = new Uint32Array(idx.length), seen = new Map();
  for (let i = 0; i < idx.length; i++) {
    const v = idx[i], t = (i / 3) | 0;
    let nx = 0, ny = 0, nz = 0;
    for (let k = start[v]; k < start[v + 1]; k++) {
      const f = faces[k];
      if (faceN[3 * f] * faceN[3 * t] + faceN[3 * f + 1] * faceN[3 * t + 1] + faceN[3 * f + 2] * faceN[3 * t + 2] < cosCrease) continue;
      nx += faceN[3 * f] * faceA[f]; ny += faceN[3 * f + 1] * faceA[f]; nz += faceN[3 * f + 2] * faceA[f];
    }
    const len = Math.hypot(nx, ny, nz) || 1;
    nx /= len; ny /= len; nz /= len;
    const key = v + ":" + Math.round(nx * 512) + ":" + Math.round(ny * 512) + ":" + Math.round(nz * 512);
    let out = seen.get(key);
    if (out === undefined) {
      out = outPos.length / 3;
      seen.set(key, out);
      outPos.push(pos[3 * v], pos[3 * v + 1], pos[3 * v + 2]);
      outNrm.push(nx, ny, nz);
    }
    outIdx[i] = out;
  }

  const buffer = doc.getRoot().listBuffers()[0];
  prim.setAttribute("POSITION", doc.createAccessor().setType("VEC3").setArray(new Float32Array(outPos)).setBuffer(buffer));
  prim.setAttribute("NORMAL", doc.createAccessor().setType("VEC3").setArray(new Float32Array(outNrm)).setBuffer(buffer));
  prim.setIndices(doc.createAccessor().setType("SCALAR").setArray(outIdx).setBuffer(buffer));
}

// The open-data export stores many faces twice (once per side, ~200k triangles), and a few superstructure faces
// lie exactly on the hull plating. Coincident copies z-fight and shadow each other in Unreal (dark jagged patches),
// and the material is two-sided anyway, so only the first copy is kept (parts are visited in order, so the hull,
// part00, wins over the white superstructure part where they overlap). Match = same 3 corners on a 1 mm grid.
function removeDuplicateTriangles(doc) {
  const seen = new Set();
  let removed = 0;
  const nodes = doc.getRoot().listNodes().filter((n) => n.getMesh());
  for (const node of nodes) {
    const m = node.getWorldMatrix();
    for (const prim of node.getMesh().listPrimitives()) {
      const pos = prim.getAttribute("POSITION").getArray();
      const idx = prim.getIndices().getArray();
      const key = (i) => {
        const x = pos[3 * i], y = pos[3 * i + 1], z = pos[3 * i + 2];
        return Math.round((m[0] * x + m[4] * y + m[8] * z + m[12]) * 1000) + "," +
          Math.round((m[1] * x + m[5] * y + m[9] * z + m[13]) * 1000) + "," +
          Math.round((m[2] * x + m[6] * y + m[10] * z + m[14]) * 1000);
      };
      const keep = [];
      for (let t = 0; t < idx.length; t += 3) {
        const k = [key(idx[t]), key(idx[t + 1]), key(idx[t + 2])].sort().join("|");
        if (seen.has(k)) { removed++; continue; }
        seen.add(k);
        keep.push(idx[t], idx[t + 1], idx[t + 2]);
      }
      prim.setIndices(doc.createAccessor().setType("SCALAR").setArray(new Uint32Array(keep)).setBuffer(doc.getRoot().listBuffers()[0]));
    }
  }
  return removed;
}

function triangleCount(doc) {
  let n = 0;
  for (const mesh of doc.getRoot().listMeshes()) for (const p of mesh.listPrimitives()) n += p.getIndices().getCount() / 3;
  return n;
}

async function optimise(doc, ratio) {
  const before = triangleCount(doc);
  console.log("  coincident duplicate triangles removed: %d", removeDuplicateTriangles(doc));
  const steps = [weld()];
  if (ratio < 1) steps.push(simplify({ simplifier: MeshoptSimplifier, ratio, error: SIMPLIFY_ERROR }));
  await doc.transform(...steps);
  removeDuplicateTriangles(doc); // simplifying can collapse nearby layers onto each other: clean again
  for (const mesh of doc.getRoot().listMeshes()) mesh.listPrimitives().forEach((p) => creaseNormals(doc, p));
  await doc.transform(prune());
  return [before, triangleCount(doc)];
}

(async () => {
  await MeshoptSimplifier.ready;
  const io = new NodeIO();

  const hull = await io.read(source);
  paint(hull);
  hull.getRoot().listNodes().filter((n) => partIndex(n) === AFRAME).forEach((n) => filterPart(hull, n, (c) => !isSwingingFrame(c)));
  const [hullBefore, hullAfter] = await optimise(hull, SIMPLIFY_RATIO);
  await io.write(path.join(outDir, "gunnerus_hull.glb"), hull);

  const aframe = await io.read(source);
  paint(aframe);
  aframe.getRoot().listNodes().filter((n) => partIndex(n) >= 0 && partIndex(n) !== AFRAME).forEach(removePart);
  aframe.getRoot().listNodes().filter((n) => partIndex(n) === AFRAME).forEach((n) => filterPart(aframe, n, isSwingingFrame));
  const [aBefore, aAfter] = await optimise(aframe, 1); // small and seen up close: keep every triangle
  await io.write(path.join(outDir, "gunnerus_aframe.glb"), aframe);

  console.log("gunnerus_hull.glb: %d -> %d triangles", hullBefore, hullAfter);
  console.log("gunnerus_aframe.glb: %d -> %d triangles", aBefore, aAfter);
})();
