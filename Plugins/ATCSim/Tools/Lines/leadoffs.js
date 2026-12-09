// Painted lead-off lines from the runway centre line onto the exits (user 09-12-2026: "baan af over de lijn").
// The network (bake.js) stops the yellow line at the runway edge and makes up a curve to the centre line; on many exits the
// paint goes on all the way to the centre line. This finds that paint for every made-up exit curve (kind exit, shape
// connector) and writes it to Data/TaxiGraph/EHAM_leadoffs.txt; ATC.BakeLeadOffs puts it into DA_TaxiGraph_EHAM.
//   node leadoffs.js [png <out.png>]
// Line format: leadoff <runway> <paint node x y (cm)> <points> <x y (cm)>...  from the centre line to the paint node.
const L = require('./lib.js'), C = require('./chains.js'), fs = require('fs');
const GRAPH = __dirname + '/../../Data/TaxiGraph/EHAM.txt', OUT = __dirname + '/../../Data/TaxiGraph/EHAM_leadoffs.txt';

const runways = new Map(), nodes = new Map(), edges = [];
for (const l of fs.readFileSync(GRAPH, 'utf8').split('\n')) {
  const p = l.trim().split(' ').filter(Boolean);
  if (p[0] === 'runway') runways.set(p[1], { ref: p[1], a: [+p[4] / 100, +p[5] / 100], b: [+p[6] / 100, +p[7] / 100] });
  if (p[0] === 'node') nodes.set(+p[1], { x: +p[2] / 100, y: +p[3] / 100, flags: p[4], runway: p[5] });
  if (p[0] === 'edge') { const n = +p[14], pts = []; for (let k = 0; k < n; k++) pts.push([+p[15 + 2 * k] / 100, +p[16 + 2 * k] / 100]); edges.push({ id: +p[1], a: +p[2], b: +p[3], kind: p[4], shape: p[5], runway: p[9], pts }); }
}
const frame = r => { const dx = r.b[0] - r.a[0], dy = r.b[1] - r.a[1], len = Math.hypot(dx, dy); return { a: r.a, d: [dx / len, dy / len], len }; };
const side = (f, x, y) => (x - f.a[0]) * -f.d[1] + (y - f.a[1]) * f.d[0];
const along = (f, x, y) => (x - f.a[0]) * f.d[0] + (y - f.a[1]) * f.d[1];

// The painted lines as chains (m), on a grid
const chains = C.build().filter(c => c.len > 5);
const grid = new Map(), cell = 2, key = (x, y) => Math.floor(x / cell) + ',' + Math.floor(y / cell);
chains.forEach((c, ci) => c.p.forEach((q, pi) => { const k = key(q[0], q[1]); (grid.get(k) || grid.set(k, []).get(k)).push([ci, pi]); }));
const nearest = (x, y, r) => { let best = null, bd = r; for (let i = -2; i <= 2; i++) for (let j = -2; j <= 2; j++) for (const [ci, pi] of grid.get((Math.floor(x / cell) + i) + ',' + (Math.floor(y / cell) + j)) || []) { const q = chains[ci].p[pi], d = Math.hypot(q[0] - x, q[1] - y); if (d < bd) { bd = d; best = [ci, pi]; } } return best; };

const found = [], why = {};
for (const e of edges) {
  if (e.kind !== 'exit' || e.shape !== 'connector') continue;
  const r = runways.get(e.runway); if (!r) { why.norunway = (why.norunway || 0) + 1; continue; }
  const f = frame(r);
  const A = nodes.get(e.a), B = nodes.get(e.b);
  const P = Math.abs(side(f, A.x, A.y)) > Math.abs(side(f, B.x, B.y)) ? A : B;   // the paint end: the one off the centre line
  if (!nearest(P.x, P.y, 1.5)) { why.nopaint = (why.nopaint || 0) + 1; continue; }
  // Towards the centre line: first the way the made-up curve goes from the paint node, then over the painted chains (a
  // line is often cut in pieces where hold bars or edge stripes touch it): from the end of one on to the nearest one
  // ahead that goes on the same way
  const ept = Math.hypot(e.pts[0][0] - P.x, e.pts[0][1] - P.y) < 1 ? e.pts : e.pts.slice().reverse();
  let q = ept.find(p => Math.hypot(p[0] - P.x, p[1] - P.y) > 8) || ept[ept.length - 1];
  let dir = [q[0] - P.x, q[1] - P.y]; let dl = Math.hypot(...dir); dir = [dir[0] / dl, dir[1] / dl];
  const pts = [[P.x, P.y]], usedChains = new Set();
  let last = Math.abs(side(f, P.x, P.y));
  for (let jump = 0; jump < 20 && last > 0.5; jump++) {
    const cur = pts[pts.length - 1];
    let best = null, bd = 6;
    for (let gi = -4; gi <= 4; gi++) for (let gj = -4; gj <= 4; gj++) for (const [ci, pi] of grid.get((Math.floor(cur[0] / cell) + gi) + ',' + (Math.floor(cur[1] / cell) + gj)) || []) {
      if (usedChains.has(ci)) continue;
      const c = chains[ci].p, p = c[pi], d = Math.hypot(p[0] - cur[0], p[1] - cur[1]);
      if (d >= bd || (d > 1 && ((p[0] - cur[0]) * dir[0] + (p[1] - cur[1]) * dir[1]) / d < 0.5)) continue;
      for (const st of [-1, 1]) { const n = c[pi + 3 * st]; if (!n) continue; const v = [n[0] - p[0], n[1] - p[1]], vl = Math.hypot(...v); if ((v[0] * dir[0] + v[1] * dir[1]) / vl > 0.8) { best = [ci, pi, st]; bd = d; } }
    }
    if (!best) break;
    usedChains.add(best[0]);
    const c = chains[best[0]].p;
    let i = best[1], moved = 0;
    while (i >= 0 && i < c.length) { const s = Math.abs(side(f, ...c[i])); if (s > last + 0.5) break; last = Math.min(last, s); pts.push(c[i]); moved++; if (s < 0.5) break; i += best[2]; }
    if (moved < 2) break;
    const a = pts[Math.max(pts.length - 4, 0)], b = pts[pts.length - 1]; dl = Math.hypot(b[0] - a[0], b[1] - a[1]); if (dl > 0.1) dir = [(b[0] - a[0]) / dl, (b[1] - a[1]) / dl];
  }
  const end = pts[pts.length - 1], endSide = Math.abs(side(f, ...end));
  if (endSide > 4.5) { why.short = (why.short || 0) + 1; if (process.env.DBG) console.log("short", e.runway, e.id, "paint side", Math.round(Math.abs(side(f, P.x, P.y))), "reached", Math.round(endSide), "pts", pts.length, "chains", usedChains.size); continue; }
  pts.reverse();   // from the centre line to the paint node
  // resampled every 2 m, lightly smoothed, the first point on the centre line itself
  const res = [pts[0]]; let acc = 0;
  for (let k = 1; k < pts.length; k++) { acc += Math.hypot(pts[k][0] - pts[k - 1][0], pts[k][1] - pts[k - 1][1]); if (acc >= 2 || k === pts.length - 1) { res.push(pts[k]); acc = 0; } }
  for (let pass = 0; pass < 3; pass++) for (let k = 1; k < res.length - 1; k++) res[k] = [(res[k - 1][0] + 2 * res[k][0] + res[k + 1][0]) / 4, (res[k - 1][1] + 2 * res[k][1] + res[k + 1][1]) / 4];
  // tangent onto the centre line: leaves it at under 20 degrees
  const d0 = [res[Math.min(3, res.length - 1)][0] - res[0][0], res[Math.min(3, res.length - 1)][1] - res[0][1]];
  const cos = Math.abs(d0[0] * f.d[0] + d0[1] * f.d[1]) / Math.hypot(...d0);
  if (cos < Math.cos(20 * Math.PI / 180)) { why.steep = (why.steep || 0) + 1; continue; }
  // where the paint stops a few metres beside the centre line: blended onto the centre line over its first 60 m (no kink)
  const off0 = side(f, ...res[0]), nrm = [-f.d[1], f.d[0]];
  let run = 0;
  for (let k = 0; k < res.length; k++) {
    if (k) run += Math.hypot(res[k][0] - res[k - 1][0], res[k][1] - res[k - 1][1]);
    const u = Math.min(run / 60, 1), keep = 1 - u * u * (3 - 2 * u);
    res[k] = [res[k][0] - nrm[0] * off0 * keep, res[k][1] - nrm[1] * off0 * keep];
  }
  // one smooth line, no zigzag over pieces of other paint: nowhere a bend under 30 m (three points 6 m apart)
  let minR = 1e9;
  for (let k = 3; k + 3 < res.length; k++) { const a = res[k - 3], b = res[k], c = res[k + 3];
    const ab = Math.hypot(b[0] - a[0], b[1] - a[1]), bc = Math.hypot(c[0] - b[0], c[1] - b[1]), ca = Math.hypot(a[0] - c[0], a[1] - c[1]);
    const cross = Math.abs((b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])); if (cross > 1e-6) minR = Math.min(minR, ab * bc * ca / (2 * cross)); }
  if (minR < 30) { why.bend = (why.bend || 0) + 1; if (process.env.DBG) console.log('bend', e.runway, e.id, Math.round(minR)); continue; }
  const len = res.reduce((s, q, k) => k ? s + Math.hypot(q[0] - res[k - 1][0], q[1] - res[k - 1][1]) : 0, 0);
  found.push({ edge: e, runway: r.ref, P, res, len, minR, off0, from: Math.round(along(f, ...res[0])) });
}
fs.writeFileSync(OUT, '# Painted lead-off lines from the runway centre line onto an exit (Tools/Lines/leadoffs.js); ATC.BakeLeadOffs puts them into the taxi graph.\n'
  + '# leadoff <runway> <paint node x y (cm)> <points> <x y (cm)>...  (from the centre line to the paint node)\n'
  + found.map(o => ['leadoff', o.runway, (o.P.x * 100).toFixed(1), (o.P.y * 100).toFixed(1), o.res.length, ...o.res.flatMap(q => [(q[0] * 100).toFixed(1), (q[1] * 100).toFixed(1)])].join(' ')).join('\n') + '\n');
console.log('exit curves made up', edges.filter(e => e.kind === 'exit' && e.shape === 'connector').length, '; painted lead-off found', found.length, '; not:', JSON.stringify(why));
for (const o of found) console.log(' ', o.runway, 'edge', o.edge.id, 'from', o.from, 'm,', Math.round(o.len), 'm of paint, paint starts', o.off0.toFixed(1), 'm beside the centre line');

if (process.argv[2] === 'png') {
  const Img = require('./png.js'); const paint = L.loadPaint(); const H = 110, S = 700, cols = 6;
  const tiles = found.map(o => { const cx = o.res[Math.floor(o.res.length / 2)][0], cy = o.res[Math.floor(o.res.length / 2)][1]; const im = new Img(cx - H, cy - H, cx + H, cy + H, S);
    for (let q = 0; q < im.d.length; q++) im.d[q] = 55;
    for (const t of paint) if (Math.abs(t[0] - cx) < H + 20 && Math.abs(t[1] - cy) < H + 20) im.tri(t, t[6] ? [150, 90, 30] : [230, 190, 40]);
    const ept = o.edge.pts; for (let k = 0; k + 1 < ept.length; k++) im.line(ept[k][0], ept[k][1], ept[k + 1][0], ept[k + 1][1], [0, 230, 230], 0);
    const rr = runways.get(o.runway); im.line(rr.a[0], rr.a[1], rr.b[0], rr.b[1], [220, 220, 220], 0);
    for (let k = 0; k + 1 < o.res.length; k++) im.line(o.res[k][0], o.res[k][1], o.res[k + 1][0], o.res[k + 1][1], [60, 230, 60], 0);
    im.text(cx - H + 3, cy - H + 3, o.runway.replace('/', '-') + ' ' + o.edge.id, [255, 255, 255], 2); return im; });
  const rows = Math.ceil(tiles.length / cols), sheet = new Img(0, 0, cols * S, rows * S, cols * S);
  tiles.forEach((im, k) => { const ox = (k % cols) * S, oy = Math.floor(k / cols) * S; for (let y = 0; y < S; y++) im.d.copy(sheet.d, ((oy + y) * cols * S + ox) * 3, y * S * 3, (y + 1) * S * 3); });
  sheet.h = rows * S; sheet.d = sheet.d.subarray(0, sheet.w * sheet.h * 3); sheet.save(process.argv[3]);
}
