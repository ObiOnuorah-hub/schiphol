// Runway centrelines of the map: the OSM runways (Data/OSM/EHAM.json), shifted sideways onto the white runway paint.
// Each: { ref: '09/27', ends: ['09', '27'], a: [x, y] (threshold of ends[0]), b: [x, y], len, w (half width), dir: [dx, dy] }
const L = require('./lib.js');
const R0 = 6378137, la0 = 52.3075170, lo0 = 4.7624393;
const xy = g => [(g.lon - lo0) * Math.PI / 180 * R0 * Math.cos(la0 * Math.PI / 180), -(g.lat - la0) * Math.PI / 180 * R0];
function load(routes) {
  const j = JSON.parse(L.fs.readFileSync(__dirname + '/../../Data/OSM/EHAM.json', 'utf8'));
  const by = new Map();
  for (const e of j.elements || []) {
    if (!e.tags || e.tags.aeroway !== 'runway' || !e.tags.ref || !e.geometry) continue;
    const r = by.get(e.tags.ref) || { ref: e.tags.ref, pts: [], width: +e.tags.width || 45 };
    r.pts.push(...e.geometry.map(xy)); by.set(e.tags.ref, r);
  }
  // white paint (centroids), for the sideways shift
  const W = [];
  try { const b = L.fs.readFileSync(L.dir + 'white.bin'); for (let i = 0; i < b.length / 28; i++) { const o = i * 28; let x = 0, y = 0; for (let k = 0; k < 3; k++) { x += b.readFloatLE(o + k * 8) / 300; y += b.readFloatLE(o + k * 8 + 4) / 300; } W.push([x, y]); } } catch (e) { }
  const out = [];
  for (const r of by.values()) {
    // the two points farthest apart are the ends
    let a = r.pts[0], b = r.pts[0], best = -1;
    for (const p of r.pts) for (const q of r.pts) { const d = Math.hypot(p[0] - q[0], p[1] - q[1]); if (d > best) { best = d; a = p; b = q; } }
    let dir = [(b[0] - a[0]) / best, (b[1] - a[1]) / best];
    // which end is which: the heading from a to b (0 north, 90 east) is that of the first designator
    const [n1, n2] = r.ref.split('/');
    const hd = (Math.atan2(dir[0], -dir[1]) * 180 / Math.PI + 360) % 360, h1 = parseInt(n1, 10) * 10;
    if (Math.abs(((hd - h1 + 540) % 360) - 180) > 90) { [a, b] = [b, a]; dir = [-dir[0], -dir[1]]; }
    // sideways onto the map's runway: where the taxi routes run straight along it (lineups, landings), that is where the
    // editor put the centreline; a runway without routes: the median offset of the white marks over it
    const side = (x, y) => { const dx = x - a[0], dy = y - a[1], al = dx * dir[0] + dy * dir[1]; return al > 0 && al < best ? dx * -dir[1] + dy * dir[0] : 1e9; };
    const off = [];
    for (const t of routes || []) for (let i = 1; i < t.pts.length; i++) {
      const p = t.pts[i - 1], q = t.pts[i], l = Math.hypot(q[0] - p[0], q[1] - p[1]) || 1, si = side(p[0], p[1]);
      if (Math.abs(si) < 30 && Math.abs((q[0] - p[0]) / l * dir[0] + (q[1] - p[1]) / l * dir[1]) > 0.9995) off.push(si);
    }
    const from = off.length >= 50 ? 'routes' : 'paint';
    if (from === 'paint') { off.length = 0; for (const p of W) { const si = side(p[0], p[1]); if (Math.abs(si) < r.width * 0.75) off.push(si); } }
    off.sort((p, q) => p - q);
    const s = off.length > 50 ? off[off.length >> 1] : 0;
    a = [a[0] - dir[1] * s, a[1] + dir[0] * s]; b = [b[0] - dir[1] * s, b[1] + dir[0] * s];
    out.push({ ref: r.ref, ends: [n1, n2], a, b, len: best, w: r.width / 2, dir, shift: s, from, marks: off.length });
  }
  return out;
}
// along (from a) and sideways (signed) of a point
const locate = (r, x, y) => { const dx = x - r.a[0], dy = y - r.a[1]; return [dx * r.dir[0] + dy * r.dir[1], dx * -r.dir[1] + dy * r.dir[0]]; };
module.exports = { load, locate };
if (require.main === module) for (const r of load(L.loadRoutes())) console.log(r.ref, r.ends.join(" "), "len", r.len.toFixed(0), "shift", r.shift.toFixed(2), r.from, r.marks, 'a', r.a.map(v => v.toFixed(0)).join(','), 'b', r.b.map(v => v.toFixed(0)).join(','));
