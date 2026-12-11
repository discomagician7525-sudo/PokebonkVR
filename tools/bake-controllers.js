// Bakes the Quest controller models (from vendor/controllers/*.glb, MIT, WebXR input-profiles) into what the app loads:
//   src/android/assets/ctl/<name>.bin  : int32 vertex count, then per vertex 9 floats
//                                        position(3) normal(3) uv(2) part(1), in the controller's grip space
//   src/android/assets/ctl/<name>.tex  : the model's colour texture (PNG or JPEG bytes)
// part: 0 body, 1 thumbstick (painted as the Poke Ball button), 2 face buttons / other small parts
// Run:  node tools\bake-controllers.js
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

/** Minimal PNG reader (8-bit, not interlaced): returns { w, h, px(x, y) -> [r, g, b] }. */
function decodePng(buf) {
  let o = 8, w = 0, h = 0, depth = 0, type = 0, pal = null;
  const idat = [];
  while (o < buf.length) {
    const len = buf.readUInt32BE(o), tag = buf.toString('ascii', o + 4, o + 8), d = buf.slice(o + 8, o + 8 + len);
    if (tag === 'IHDR') { w = d.readUInt32BE(0); h = d.readUInt32BE(4); depth = d[8]; type = d[9]; if (d[12]) throw new Error('interlaced png'); }
    if (tag === 'PLTE') pal = d;
    if (tag === 'IDAT') idat.push(d);
    o += 12 + len;
  }
  if (depth !== 8) throw new Error('png depth ' + depth);
  const ch = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[type];
  const raw = zlib.inflateSync(Buffer.concat(idat));
  const stride = w * ch, img = Buffer.alloc(h * stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)];
    for (let x = 0; x < stride; x++) {
      const v = raw[y * (stride + 1) + 1 + x];
      const a = x >= ch ? img[y * stride + x - ch] : 0, b = y ? img[(y - 1) * stride + x] : 0, c = x >= ch && y ? img[(y - 1) * stride + x - ch] : 0;
      let r;
      if (f === 0) r = v; else if (f === 1) r = v + a; else if (f === 2) r = v + b; else if (f === 3) r = v + ((a + b) >> 1);
      else { const p = a + b - c, pa = Math.abs(p - a), pb = Math.abs(p - b), pc = Math.abs(p - c); r = v + (pa <= pb && pa <= pc ? a : pb <= pc ? b : c); }
      img[y * stride + x] = r & 255;
    }
  }
  return { w, h, px(x, y) {
    x = Math.min(w - 1, Math.max(0, x | 0)); y = Math.min(h - 1, Math.max(0, y | 0));
    const i = y * stride + x * ch;
    if (type === 3) { const k = img[i] * 3; return [pal[k], pal[k + 1], pal[k + 2]]; }
    if (type === 0 || type === 4) return [img[i], img[i], img[i]];
    return [img[i], img[i + 1], img[i + 2]];
  } };
}

const root = path.join(__dirname, '..');
const inDir = path.join(root, 'vendor', 'controllers');
const outDir = path.join(root, 'src', 'android', 'assets', 'ctl');
fs.mkdirSync(outDir, { recursive: true });

function mul(a, b) { // column-major 4x4
  const r = new Array(16).fill(0);
  for (let c = 0; c < 4; c++) for (let rr = 0; rr < 4; rr++) {
    let s = 0;
    for (let k = 0; k < 4; k++) s += a[k * 4 + rr] * b[c * 4 + k];
    r[c * 4 + rr] = s;
  }
  return r;
}
function local(n) {
  if (n.matrix) return n.matrix.slice();
  const t = n.translation || [0, 0, 0], q = n.rotation || [0, 0, 0, 1], s = n.scale || [1, 1, 1];
  const [x, y, z, w] = q;
  const m = [
    1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w), 0,
    2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w), 0,
    2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y), 0,
    0, 0, 0, 1];
  for (let i = 0; i < 3; i++) { m[i] *= s[0]; m[4 + i] *= s[1]; m[8 + i] *= s[2]; }
  m[12] = t[0]; m[13] = t[1]; m[14] = t[2];
  return m;
}

function bake(name, file) {
  const b = fs.readFileSync(file);
  const jl = b.readUInt32LE(12);
  const j = JSON.parse(b.slice(20, 20 + jl).toString());
  const binStart = 20 + jl + 8;
  const bin = b.slice(binStart);

  function accessor(i) {
    const a = j.accessors[i], bv = j.bufferViews[a.bufferView];
    const comps = { SCALAR: 1, VEC2: 2, VEC3: 3, VEC4: 4 }[a.type];
    const ct = a.componentType;
    const size = { 5120: 1, 5121: 1, 5122: 2, 5123: 2, 5125: 4, 5126: 4 }[ct];
    const stride = bv.byteStride || comps * size;
    const base = (bv.byteOffset || 0) + (a.byteOffset || 0);
    const out = [];
    for (let k = 0; k < a.count; k++) {
      const row = [];
      for (let c = 0; c < comps; c++) {
        const o = base + k * stride + c * size;
        row.push(ct === 5126 ? bin.readFloatLE(o) : ct === 5125 ? bin.readUInt32LE(o) : ct === 5123 ? bin.readUInt16LE(o) :
                 ct === 5122 ? bin.readInt16LE(o) : ct === 5121 ? bin.readUInt8(o) : bin.readInt8(o));
      }
      out.push(row);
    }
    return out;
  }

  const verts = [];
  const names = [];
  function visit(ni, parent) {
    const n = j.nodes[ni];
    const m = mul(parent, local(n));
    if (n.mesh !== undefined) {
      const nm = (n.name || '').toLowerCase();
      const part = nm.includes('thumbstick') ? 1 : /button|trigger|squeeze/.test(nm) ? 2 : 0;
      names.push(nm + '=' + part);
      const det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
      const flip = det < 0;
      for (const p of j.meshes[n.mesh].primitives) {
        if (p.mode !== undefined && p.mode !== 4) continue;
        const pos = accessor(p.attributes.POSITION), nrm = accessor(p.attributes.NORMAL);
        const uv = p.attributes.TEXCOORD_0 !== undefined ? accessor(p.attributes.TEXCOORD_0) : null;
        const idx = p.indices !== undefined ? accessor(p.indices).map(r => r[0]) : pos.map((_, i) => i);
        const corner = (vi) => {
          const P = pos[vi], N = nrm[vi];
          const wx = m[0] * P[0] + m[4] * P[1] + m[8] * P[2] + m[12];
          const wy = m[1] * P[0] + m[5] * P[1] + m[9] * P[2] + m[13];
          const wz = m[2] * P[0] + m[6] * P[1] + m[10] * P[2] + m[14];
          let nx = m[0] * N[0] + m[4] * N[1] + m[8] * N[2], ny = m[1] * N[0] + m[5] * N[1] + m[9] * N[2], nz = m[2] * N[0] + m[6] * N[1] + m[10] * N[2];
          const l = Math.hypot(nx, ny, nz) || 1;
          return [wx, wy, wz, nx / l, ny / l, nz / l, uv ? uv[vi][0] : 0, uv ? uv[vi][1] : 0, part];
        };
        for (let t = 0; t + 2 < idx.length; t += 3) {
          const tri = flip ? [idx[t], idx[t + 2], idx[t + 1]] : [idx[t], idx[t + 1], idx[t + 2]];
          for (const vi of tri) verts.push(...corner(vi));
        }
      }
    }
    for (const c of n.children || []) visit(c, m);
  }
  const scene = j.scenes[j.scene || 0];
  const ident = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1];
  for (const r of scene.nodes) visit(r, ident);

  const count = verts.length / 9;

  const tex = j.textures[j.materials[0].pbrMetallicRoughness.baseColorTexture.index];
  const img = j.images[tex.source];
  const bv = j.bufferViews[img.bufferView];
  const texBytes = bin.slice(bv.byteOffset || 0, (bv.byteOffset || 0) + bv.byteLength);
  fs.writeFileSync(path.join(outDir, name + '.tex'), texBytes);

  // where the black top plate is (the dark, upward-facing part of the body texture) and where the thumbstick stands
  const png = decodePng(texBytes);
  const plate = [];
  let sx = 0, sy = 0, sz = 0, sn = 0, top = -1e9;
  for (let i = 0; i < count; i++) {
    const v = verts.slice(i * 9, i * 9 + 9);
    if (v[8] === 1) { sx += v[0]; sz += v[2]; sn++; top = Math.max(top, v[1]); sy += v[1]; }
    if (v[8] === 0 && v[4] > 0.35) {
      const [r, g, b] = png.px(v[6] * png.w, v[7] * png.h);
      if ((0.3 * r + 0.59 * g + 0.11 * b) / 255 < 0.4) plate.push(v);
    }
  }
  if (!plate.length) { const ls = []; for (let i = 0; i < count; i++) { const v = verts.slice(i * 9, i * 9 + 9); if (v[8] === 0 && v[4] > 0.35) { const [r, g, b] = png.px(v[6] * png.w, v[7] * png.h); ls.push((0.3 * r + 0.59 * g + 0.11 * b) / 255); } } ls.sort((a, b) => a - b); console.log('  DEBUG up-facing body verts', ls.length, 'luma min/10%/50%/90%', ls[0], ls[Math.floor(ls.length*.1)], ls[Math.floor(ls.length*.5)], ls[Math.floor(ls.length*.9)]); let up=0; for (let i=0;i<count;i++){ if (verts[i*9+8]===0 && verts[i*9+4]>0.35) up++; } console.log('  normal.y>0.35 body verts', up); process.exit(1); }
  const cx = plate.reduce((s, v) => s + v[0], 0) / plate.length, cy = plate.reduce((s, v) => s + v[1], 0) / plate.length;
  const cz = plate.reduce((s, v) => s + v[2], 0) / plate.length;
  const dist = plate.map(v => Math.hypot(v[0] - cx, v[2] - cz)).sort((a, b) => a - b);
  const plateR = dist[Math.floor(dist.length * 0.97)];
  const stick = [sx / sn, top, sz / sn];
  // header: count, plate centre (3), plate radius, thumbstick centre (3) -- 8 floats after the count
  const head = [cx, cy, cz, plateR, stick[0], stick[1], stick[2], 0];
  const out = Buffer.alloc(4 + 32 + verts.length * 4);
  out.writeInt32LE(count, 0);
  head.forEach((x, i) => out.writeFloatLE(x, 4 + i * 4));
  for (let i = 0; i < verts.length; i++) out.writeFloatLE(verts[i], 36 + i * 4);
  fs.writeFileSync(path.join(outDir, name + '.bin'), out);
  console.log('  plate centre', [cx, cy, cz].map(x => +x.toFixed(4)).join(','), 'radius', +plateR.toFixed(4), 'plate verts', plate.length,
    'thumbstick', stick.map(x => +x.toFixed(4)).join(','), 'png', png.w + 'x' + png.h);
  let mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9];
  for (let i = 0; i < count; i++) for (let k = 0; k < 3; k++) { mn[k] = Math.min(mn[k], verts[i * 9 + k]); mx[k] = Math.max(mx[k], verts[i * 9 + k]); }
  console.log(name, count / 3, 'triangles', 'tex', img.mimeType, 'bounds', mn.map(x => +x.toFixed(3)).join(','), '->', mx.map(x => +x.toFixed(3)).join(','), names.join(' '));
}

for (const n of ['quest2-left', 'quest2-right', 'quest3-left', 'quest3-right']) bake(n, path.join(inDir, n + '.glb'));


