// Bakes the taxi network for the game (step 1 of Docs/Plan_Knooppuntennetwerk.md): nodes and links over the painted
// yellow lines (the same network Tools/Lines lays the fixed routes on), with the runways, holding points, stands,
// taxiway names, width and the keep-right side of the dual taxiways.
//   node bake.js        -> Data/TaxiGraph/EHAM.txt, read into the map by the editor command ATC.BakeTaxiGraph
//   node bake.js png    -> also Saved/ATC/Lines/taxigraph.png (whole airport) and taxigraph_zoom.png, to check by eye
// Metres here (x east, y south), cm in the file. Edges are two-way; which way and which turn is allowed follows from
// the direction at their ends (no sharp kink, no turning back), like on the painted lines.
const L = require('./lib.js'), PV = require('./pave.js'), NET = require('./net.js'), RW = require('./runways.js'), GR = require('./graph.js');
const t0 = Date.now();
const routes = L.loadRoutes();
const net = NET.buildNet(routes);
const { chains, N, near, extra, ends, tan } = net;
const runways = RW.load(routes);
const hyp = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]);

// ---- 1. Key points on the centre lines: ends, links, holding points, stands ----
const keyset = new Set();
for (const c of chains) if (c.centre) { keyset.add(c.first); keyset.add(c.first + c.p.length - 1); }
for (const [x, list] of extra) for (const e of list) { keyset.add(x >> 1); keyset.add(e.to >> 1); }

// Holding points: where a centre line runs over a painted runway-holding position marking
const holdGrid = new L.Grid(2), holdPts = [];
for (const t of L.loadPaint()) if (t[6] === 1) { const p = [(t[0] + t[2] + t[4]) / 3, (t[1] + t[3] + t[5]) / 3]; holdGrid.addSeg([p[0], p[1], p[0], p[1]], holdPts.length); holdPts.push(p); }
const onHold = (x, y) => { let hit = false; holdGrid.query(x, y, 1, i => { if (!hit && Math.hypot(holdPts[i][0] - x, holdPts[i][1] - y) < 0.9) hit = true; }); return hit; };
const holds = [];
for (const c of chains) {
  if (!c.centre || c.virtual) continue;
  let run = [];
  const flush = () => { if (run.length) { const v = run[run.length >> 1]; keyset.add(v); holds.push(v); } run = []; };
  for (let k = 0; k < c.p.length; k++) { if (onHold(c.p[k][0], c.p[k][1])) run.push(c.first + k); else if (run.length && k - (run[run.length - 1] - c.first) > 3) flush(); }
  flush();
}
// Stands: the map's stands (the traffic gates) and the OSM parking positions, on the nearest lead-in line
const stands = [];
for (const l of L.fs.readFileSync(L.dir + 'stands.txt', 'utf8').split('\n')) { const p = l.trim().split(' '); if (p.length >= 4) stands.push({ name: p[0], x: +p[1] / 100, y: +p[2] / 100, yaw: +p[3], gate: true }); }
{
  const R0 = 6378137, la0 = 52.3075170, lo0 = 4.7624393, xy = g => [(g.lon - lo0) * Math.PI / 180 * R0 * Math.cos(la0 * Math.PI / 180), -(g.lat - la0) * Math.PI / 180 * R0];
  const j = JSON.parse(L.fs.readFileSync(__dirname + '/../../Data/OSM/EHAM.json', 'utf8'));
  for (const e of j.elements) {
    if (!e.tags || e.tags.aeroway !== 'parking_position' || !e.tags.ref) continue;
    let p = null;
    if (e.type === 'node') p = xy(e);
    else if (e.geometry) {   // a lead-in line: the end that is a dead end of a centre line (away from the taxilane)
      const ga = xy(e.geometry[0]), gb = xy(e.geometry[e.geometry.length - 1]);
      const deadAt = q => { let d = 1e9; for (const E of ends) d = Math.min(d, Math.hypot(N[E.v].x - q[0], N[E.v].y - q[1])); return d; };
      p = deadAt(ga) < deadAt(gb) ? ga : gb;
    }
    if (p && !stands.some(s => Math.hypot(s.x - p[0], s.y - p[1]) < 15)) stands.push({ name: 'Stand.EHAM.' + e.tags.ref.replace(/[^A-Za-z0-9]/g, ''), x: p[0], y: p[1], yaw: null, gate: false });
  }
}
for (const s of stands) {
  let best = -1, bd = 1e9;
  near(s.x, s.y, 14, (v, d) => {
    const c = chains[N[v].c]; if (!c.centre) return;
    const along = s.yaw === null ? 1 : Math.abs(N[v].tx * Math.cos(s.yaw * Math.PI / 180) + N[v].ty * Math.sin(s.yaw * Math.PI / 180));
    const score = d + (c.stand > 0.3 ? 0 : 4) + (along < 0.7 ? 6 : 0);
    if (score < bd) { bd = score; best = v; }
  });
  s.v = best;
  if (best >= 0) keyset.add(best);
}

// ---- 2. Runway connectors: from the runway centreline to the yellow line of every exit and entry ----
// The paint stops at the runway edge or at the holding position; the curve from there to the centreline (radius at
// least 25 m, turn at most 100 degrees) is made here, for both directions of the runway.
const connectors = [];
for (const r of runways) {
  for (const E of ends) {
    const c = chains[E.c], n = N[E.v], [al, si] = RW.locate(r, n.x, n.y);
    if (al < -60 || al > r.len + 60 || Math.abs(si) > 140 || Math.abs(si) < 3) continue;
    const side = [-r.dir[1], r.dir[0]], toward = -(Math.sign(si) || 1) * (E.t[0] * side[0] + E.t[1] * side[1]);
    if (toward < 0.45) continue;
    for (const sign of [1, -1]) {
      const t0 = [r.dir[0] * sign, r.dir[1] * sign];
      let best = null;
      for (let j = 0; j <= 60; j += 3) {   // join the yellow line up to 60 m in from its end
        const k = E.s === 0 ? n.k - j : n.k + j; if (k < 0 || k >= c.p.length) break;
        const w = c.first + k, P = [N[w].x, N[w].y], t1 = E.s === 0 ? [-N[w].tx, -N[w].ty] : [N[w].tx, N[w].ty];
        if (t0[0] * t1[0] + t0[1] * t1[1] < Math.cos(100 * Math.PI / 180)) continue;
        const [aw] = RW.locate(r, P[0], P[1]);
        for (let q = -700; q <= 700; q += 5) {
          const aq = aw + q; if (aq < 0 || aq > r.len) continue;
          const Q = [r.a[0] + r.dir[0] * aq, r.a[1] + r.dir[1] * aq], d = hyp(P, Q);
          if ((P[0] - Q[0]) * t0[0] + (P[1] - Q[1]) * t0[1] < 0) continue;
          const p = NET.hermite(Q[0], Q[1], t0[0], t0[1], P[0], P[1], t1[0], t1[1]), rad = NET.minRadius(p), len = NET.plen(p);
          if (rad < 25 || len > 1.6 * d) continue;
          const score = len * 2.5 + NET.turning(p) * 10 + Math.max(0, 80 - rad) * 2 + j * 1.5;
          if (best && score >= best.score) continue;
          let off = 0; for (const z of p) if (!PV.paved(z[0], z[1])) off++;
          if (off > p.length * 0.05) continue;
          best = { score, r, aq, w, p, rad };
        }
      }
      if (best) { best.t0 = t0; best.t1 = E.s === 0 ? [-N[best.w].tx, -N[best.w].ty] : [N[best.w].tx, N[best.w].ty]; connectors.push(best); keyset.add(best.w); }
    }
  }
}

// ---- 3. Nodes and edges ----
const nodes = [], edges = [], nodeOf = new Map();
const keysOf = new Map();
for (const v of keyset) { const c = N[v].c; let a = keysOf.get(c); if (!a) keysOf.set(c, a = []); a.push(N[v].k); }
for (const [c, ks] of keysOf) {
  ks.sort((a, b) => a - b);
  for (const k of ks) { const v = chains[c].first + k; nodeOf.set(v, nodes.length); nodes.push({ x: N[v].x, y: N[v].y, flags: '' }); }
}
const addEdge = (a, b, pts, shape, extraFields = {}) => { edges.push(Object.assign({ a, b, pts, shape, kind: '', name: '', width: 0, keep: 0, runway: '', ta: [0, 0], tb: [0, 0] }, extraFields)); };
// along the lines
for (const [c, ks] of keysOf) {
  const ch = chains[c];
  for (let i = 1; i < ks.length; i++) {
    const p = ch.p.slice(ks[i - 1], ks[i] + 1);
    const n0 = N[ch.first + ks[i - 1]], n1 = N[ch.first + ks[i]];
    addEdge(nodeOf.get(ch.first + ks[i - 1]), nodeOf.get(ch.first + ks[i]), p, ch.virtual ? 'osm' : 'line', { chain: c, ta: [n0.tx, n0.ty], tb: [n1.tx, n1.ty] });
  }
}
// the links (each one is in `extra` both ways: once is enough)
const seenLink = new Set(), dropped = { leadin: 0, runway: 0, parking: 0 };
const leadGrid = new L.Grid(2), leadPts = [];
for (const c of chains) if (c.centre && c.stand > 0.5) for (const p of c.p) { leadGrid.addSeg([p[0], p[1], p[0], p[1]], leadPts.length); leadPts.push([p[0], p[1], c.id]); }
const overLeadIn = (pts, ca, cb) => {
  const len = NET.plen(pts); let at = 0;
  for (let i = 1; i < pts.length; i++) {
    at += hyp(pts[i - 1], pts[i]); if (at < 4 || at > len - 4) continue;
    let hit = false; leadGrid.query(pts[i][0], pts[i][1], 1, j => { const q = leadPts[j]; if (!hit && q[2] !== ca && q[2] !== cb && Math.hypot(q[0] - pts[i][0], q[1] - pts[i][1]) < 0.8) hit = true; });
    if (hit) return true;
  }
  return false;
};
// a link the fixed routes drive over (most of its points within 2 m of a route point)
const routeGrid = new L.Grid(4), routePts = [];
for (const r of routes) if (!/Pushback/.test(r.tag)) for (const p of r.pts) { routeGrid.addSeg([p[0], p[1], p[0], p[1]], routePts.length); routePts.push(p); }
const routeUses = pts => { if (!pts.length) return false; let hit = 0; for (const p of pts) { let ok = false; routeGrid.query(p[0], p[1], 2, i => { if (!ok && Math.hypot(routePts[i][0] - p[0], routePts[i][1] - p[1]) < 2) ok = true; }); if (ok) hit++; } return hit >= 0.7 * pts.length; };
// where a line crosses the runway centreline: the sine of its angle with it (0 = does not cross)
const crossesAt = (r, pts) => { for (let i = 1; i < pts.length; i++) { const [a0, s0] = RW.locate(r, pts[i - 1][0], pts[i - 1][1]), [a1, s1] = RW.locate(r, pts[i][0], pts[i][1]); if (a0 < 0 || a0 > r.len || Math.sign(s0) === Math.sign(s1)) continue; const l = hyp(pts[i - 1], pts[i]) || 1; return Math.max(0.01, Math.abs((s1 - s0) / l)); } return 0; };
for (const [x, list] of extra) for (const e of list) {
  const v = x >> 1, w = e.to >> 1, len = Math.round(NET.plen([[N[v].x, N[v].y], ...(e.pts || []), [N[w].x, N[w].y]]) * 2);
  const k = Math.min(v, w) + '_' + Math.max(v, w) + '_' + e.kind + '_' + len;
  if (seenLink.has(k) || v === w) continue; seenLink.add(k);
  // a curve from one stand's lead-in line into another's runs through both parking places: not a way
  if (e.kind !== 'join' && chains[N[v].c].stand > 0.5 && chains[N[w].c].stand > 0.5 && !routeUses(e.pts || [])) { dropped.leadin++; continue; }
  // nor a curve over the lead-in line of a stand (its own further on, or another's): that runs through a parking place
  if (e.kind !== 'join' && (chains[N[v].c].stand > 0.5 || chains[N[w].c].stand > 0.5) && overLeadIn(e.pts || [], N[v].c, N[w].c) && !routeUses(e.pts || [])) { dropped.parking++; continue; }
  // over a runway only straight across (a painted taxiway that crosses it), never a bend
  const pts = [[N[v].x, N[v].y], ...(e.pts || []), [N[w].x, N[w].y]];
  if (e.kind !== 'join' && runways.some(r => crossesAt(r, pts) && (e.kind === 'turn' || crossesAt(r, pts) < 0.7))) { dropped.runway++; continue; }
  addEdge(nodeOf.get(v), nodeOf.get(w), pts, e.kind, { ta: tan(v, x & 1), tb: tan(w, e.to & 1) });
}
// runways: a node at every connector and at both ends, the centreline between them
const rwyNodes = new Map();
const rwyNode = (r, aq) => {
  let list = rwyNodes.get(r.ref); if (!list) rwyNodes.set(r.ref, list = []);
  const f = list.find(o => Math.abs(o.aq - aq) < 3); if (f) return f.id;
  const id = nodes.length; nodes.push({ x: r.a[0] + r.dir[0] * aq, y: r.a[1] + r.dir[1] * aq, flags: 'R', runway: r.ref, along: aq }); list.push({ aq, id }); return id;
};
for (const r of runways) { nodes[rwyNode(r, 0)].flags += 'T'; nodes[rwyNode(r, r.len)].flags += 'T'; }
for (const C of connectors) addEdge(rwyNode(C.r, C.aq), nodeOf.get(C.w), C.p, 'connector', { kind: 'exit', runway: C.r.ref, ta: C.t0, tb: C.t1 });
// a yellow line that runs onto the centreline and ends there (a lead-on or lead-off line painted on the runway): joined
let onCentre = 0;
for (const r of runways) for (const E of ends) {
  const n = N[E.v], [al, si] = RW.locate(r, n.x, n.y);
  if (al < -30 || al > r.len + 30 || Math.abs(si) >= 3 || Math.abs(E.t[0] * r.dir[0] + E.t[1] * r.dir[1]) < 0.9) continue;
  const id = rwyNode(r, Math.max(0, Math.min(r.len, al)));
  addEdge(nodeOf.get(E.v), id, [[n.x, n.y], [nodes[id].x, nodes[id].y]], 'join', { kind: 'exit', runway: r.ref, ta: E.t, tb: E.t });
  onCentre++;
}
console.log('lines ending on a runway centreline', onCentre);
// The Oostbaan (04/22): its OSM taxiway lines (G5/G6 at the 04 end, the entries 690-750 m in) curve onto the runway but
// stop 6.4 m beside the centre line, so the join above (within 3 m) missed them and there was no entry at the 04 end
// (22-12-2026: GA departures from 04 had to start at the intersection 1303 m in). Joined here with a smooth merge 25 m on.
// Only this runway (the near misses on 18L and 18R are not needed by their traffic). After the other runway nodes, so the
// numbers of all earlier nodes stay the same.
const nearCentre = [];
for (const r of runways) if (r.ref === '04/22') for (const E of ends) {
  const n = N[E.v], [al, si] = RW.locate(r, n.x, n.y), along = E.t[0] * r.dir[0] + E.t[1] * r.dir[1];
  if (al < -30 || al > r.len + 30 || Math.abs(si) < 3 || Math.abs(si) >= 8 || Math.abs(along) < 0.9) continue;
  if (nearCentre.some(p => Math.hypot(p[0] - n.x, p[1] - n.y) < 0.5)) continue;   // two lines ending on the same spot (joined already)
  const id = rwyNode(r, Math.max(0, Math.min(r.len, al + Math.sign(along) * 25)));
  const Q = [nodes[id].x, nodes[id].y], tq = [r.dir[0] * Math.sign(along), r.dir[1] * Math.sign(along)];
  addEdge(nodeOf.get(E.v), id, NET.hermite(n.x, n.y, E.t[0], E.t[1], Q[0], Q[1], tq[0], tq[1]), 'join', { kind: 'exit', runway: r.ref, ta: E.t, tb: tq });
  nearCentre.push([n.x, n.y]);
}
console.log('Oostbaan lines ending just beside the centre line, joined', nearCentre.length);
for (const r of runways) {
  const list = rwyNodes.get(r.ref).sort((a, b) => a.aq - b.aq);
  for (let i = 1; i < list.length; i++) addEdge(list[i - 1].id, list[i].id, [[nodes[list[i - 1].id].x, nodes[list[i - 1].id].y], [nodes[list[i].id].x, nodes[list[i].id].y]], 'runway', { kind: 'runway', runway: r.ref, ta: r.dir, tb: r.dir });
}
for (const v of holds) { const n = nodes[nodeOf.get(v)]; n.flags += 'H'; let best = '', bd = 200; for (const r of runways) { const [al, si] = RW.locate(r, n.x, n.y); if (al > -150 && al < r.len + 150 && Math.abs(si) < bd) { bd = Math.abs(si); best = r.ref; } } n.runway = best; }
for (const s of stands) if (s.v >= 0) { const n = nodes[nodeOf.get(s.v)]; if (n.stand) continue; n.flags += s.gate ? 'G' : 'S'; n.stand = s.name; }

// ---- 4. What every edge is: name, kind, width, keep right ----
const osm = GR.loadOsm ? null : null;
const osmSegs = new L.Grid(10), osmS = [];
{
  const R0 = 6378137, la0 = 52.3075170, lo0 = 4.7624393, xy = g => [(g.lon - lo0) * Math.PI / 180 * R0 * Math.cos(la0 * Math.PI / 180), -(g.lat - la0) * Math.PI / 180 * R0];
  const j = JSON.parse(L.fs.readFileSync(__dirname + '/../../Data/OSM/EHAM.json', 'utf8'));
  for (const e of j.elements) {
    if (!e.tags || e.tags.aeroway !== 'taxiway' || !e.geometry) continue;
    const name = (e.tags.name || e.tags.ref || '').replace(/[^A-Za-z0-9]/g, ''); if (!name) continue;
    const g = e.geometry.map(xy);
    for (let i = 1; i < g.length; i++) { const s = [g[i - 1][0], g[i - 1][1], g[i][0], g[i][1]], l = Math.hypot(s[2] - s[0], s[3] - s[1]); if (l < 0.1) continue; s.d = [(s[2] - s[0]) / l, (s[3] - s[1]) / l]; s.name = name; s.width = +e.tags.width || 0; osmSegs.addSeg(s, osmS.length); osmS.push(s); }
  }
}
const samples = (p, n) => { const out = [], len = NET.plen(p); if (len < 0.01) return [[p[0][0], p[0][1], 1, 0]]; let acc = 0, i = 1; for (let s = 0; s < n; s++) { const at = len * (s + 0.5) / n; while (i < p.length - 1 && acc + hyp(p[i - 1], p[i]) < at) { acc += hyp(p[i - 1], p[i]); i++; } const l = hyp(p[i - 1], p[i]) || 1, u = (at - acc) / l; out.push([p[i - 1][0] + (p[i][0] - p[i - 1][0]) * u, p[i - 1][1] + (p[i][1] - p[i - 1][1]) * u, (p[i][0] - p[i - 1][0]) / l, (p[i][1] - p[i - 1][1]) / l]); } return out; };
const widthAt = (x, y, tx, ty) => { const reach = s => { for (let q = 0.5; q < 50; q += 0.5) if (!PV.paved(x - ty * q * s, y + tx * q * s)) return q; return 50; }; return reach(1) + reach(-1); };
const median = a => { const b = a.slice().sort((p, q) => p - q); return b.length ? b[b.length >> 1] : 0; };
for (const e of edges) {
  const S = samples(e.pts, Math.max(1, Math.min(9, Math.round(NET.plen(e.pts) / 8))));
  // name: the OSM taxiway it runs along
  const votes = new Map(), widths = new Map();
  for (const [x, y, tx, ty] of S) { let best = null, bd = 8; osmSegs.query(x, y, 8, i => { const s = osmS[i]; if (Math.abs(s.d[0] * tx + s.d[1] * ty) < 0.85) return; const d = L.segDist(x, y, s)[0]; if (d < bd) { bd = d; best = s; } }); if (best) { votes.set(best.name, (votes.get(best.name) || 0) + 1); if (best.width) widths.set(best.name, best.width); } }
  let top = 0; for (const [k, n] of votes) if (n > top && n * 2 >= S.length) { top = n; e.name = k; }
  // width: the runway's own, or the OSM width of the taxiway (0 = not known; the paved area with its shoulders is much wider)
  e.width = e.kind === 'runway' ? 2 * runways.find(r => r.ref === e.runway).w : widths.get(e.name) || 0;
  if (e.kind) continue;
  // kind: lead-in line of a stand, apron, taxiway; over a runway: crossing
  const ch = e.chain !== undefined ? chains[e.chain] : null, kinds = {};
  for (const [x, y] of S) { const k = PV.paved(x, y); kinds[k] = (kinds[k] || 0) + 1; }
  e.kind = ch && ch.stand > 0.5 ? 'leadin' : (kinds[4] || 0) * 2 > S.length && !e.name ? 'apron' : 'taxiway';
  for (const r of runways) {
    let s0 = null;
    for (const p of e.pts) { const [al, si] = RW.locate(r, p[0], p[1]); if (al < 0 || al > r.len) { s0 = null; continue; } if (s0 !== null && Math.sign(s0) !== Math.sign(si) && Math.abs(si) < 30) { e.kind = 'crossing'; e.runway = r.ref; break; } s0 = si; }
  }
}
// keep right on the dual taxiways: the other one is on the left
for (const e of edges) {
  if (e.kind !== 'taxiway' || !['line', 'gap', 'osm'].includes(e.shape)) continue;
  const [x, y, tx, ty] = samples(e.pts, 1)[0];
  let left = false, right = false;
  near(x, y, 115, (v, d) => {
    if (d < 40 || N[v].c === e.chain) return; const c = chains[N[v].c]; if (!c.centre || c.stand > 0.5) return;
    if (Math.abs(N[v].tx * tx + N[v].ty * ty) < 0.97) return;
    const dx = N[v].x - x, dy = N[v].y - y, along = Math.abs(dx * tx + dy * ty), side = dx * ty - dy * tx;   // left = (ty, -tx)
    if (along > 25 || Math.abs(side) < 40) return;
    if (side > 0) left = true; else right = true;
  });
  e.keep = left && !right ? 1 : right && !left ? -1 : 0;
}
// One way by the chart (Schiphol ground movement chart, AIRAC 03/2026, standard taxi routing): A round the terminal
// clockwise, B the other way round (their keep right). keep 2 / -2: one-way, the planner keeps to it; 1 / -1: only keep
// right on a dual taxiway. Also where A or B has no other lane beside it (the corner at P-holding, the way down to Q).
const RING = { A: 1, B: -1 };   // 1 = clockwise: x east, y south, so r x v > 0
{
  let cx = 0, cy = 0, n = 0;
  for (const e of edges) if (RING[e.name]) for (const p of e.pts) { cx += p[0]; cy += p[1]; n++; }
  cx /= n; cy /= n;
  let set = 0;
  for (const e of edges) {
    const sense = RING[e.name];
    if (!sense || e.kind !== 'taxiway') continue;
    let turn = 0, len = 0;
    for (let i = 1; i < e.pts.length; i++) {
      const a = e.pts[i - 1], b = e.pts[i], vx = b[0] - a[0], vy = b[1] - a[1], l = Math.hypot(vx, vy);
      if (l < 1e-6) continue;
      const rx = (a[0] + b[0]) / 2 - cx, ry = (a[1] + b[1]) / 2 - cy, rl = Math.hypot(rx, ry) || 1;
      turn += (rx * vy - ry * vx) / rl; len += l;
    }
    const keep = 2 * Math.sign(turn) * sense;
    // not clearly round the ring (a link between A and B, a bend off it): as it was. Keep right that agrees may be less clear.
    if (len < 1 || Math.abs(turn) < (e.keep ? 0.4 : 0.7) * len || (e.keep && Math.sign(e.keep) !== Math.sign(keep))) continue;
    if (!e.keep) set++;
    e.keep = keep;
  }
  // where the ring is not clear (far from the centre, a bend): the same way as the A or B it runs straight on from
  const at = new Map(); edges.forEach(e => { for (const v of [e.a, e.b]) { if (!at.has(v)) at.set(v, []); at.get(v).push(e); } });
  const leaving = (e, v) => v === e.a ? e.ta : [-e.tb[0], -e.tb[1]];   // direction leaving node v along e
  const leaves = (e, v) => (v === e.a) === (e.keep > 0);            // one-way e is driven away from v
  let spread = 0;
  for (let round = 0, more = true; more && round < 50; round++) {
    more = false;
    for (const e of edges) {
      if (!RING[e.name] || e.keep || e.kind !== 'taxiway') continue;
      for (const v of [e.a, e.b]) {
        const o = leaving(e, v), f = at.get(v).find(f => f !== e && f.name === e.name && Math.abs(f.keep) === 2 && leaving(f, v)[0] * o[0] + leaving(f, v)[1] * o[1] < -0.9);
        if (!f) continue;
        const away = !leaves(f, v);                                   // f comes in at v, so e goes on away from it
        e.keep = (v === e.a) === away ? 2 : -2; spread++; more = true; break;
      }
    }
  }
  console.log('one-way A and B (chart): ring centre', cx.toFixed(0), cy.toFixed(0), 'm, newly one-way', set, '+', spread, 'running on');
}

// ---- 5. Check and write ----
// connected parts (two-way, without the direction rule)
const adj = nodes.map(() => []); edges.forEach((e, i) => { adj[e.a].push(i); adj[e.b].push(i); });
const part = new Int32Array(nodes.length).fill(-1); let parts = 0; const size = [];
for (let s = 0; s < nodes.length; s++) { if (part[s] >= 0) continue; const st = [s]; part[s] = parts; let n = 0; while (st.length) { const u = st.pop(); n++; for (const i of adj[u]) { const o = edges[i].a === u ? edges[i].b : edges[i].a; if (part[o] < 0) { part[o] = parts; st.push(o); } } } size.push(n); parts++; }
const main = size.indexOf(Math.max(...size));
const count = (f) => nodes.filter(f).length;
console.log('dropped links: lead-in to lead-in', dropped.leadin, 'over a parking place', dropped.parking, 'bends over a runway', dropped.runway);
console.log('nodes', nodes.length, 'edges', edges.length, 'connected parts', parts, 'main part', size[main], 'nodes');
console.log('holding points', count(n => n.flags.includes('H')), 'stands', count(n => n.stand), 'traffic gates', count(n => n.flags.includes('G')), 'of', stands.filter(s => s.gate).length, 'runway nodes', count(n => n.flags.includes('R')), 'connectors', connectors.length);
const kinds = {}; for (const e of edges) kinds[e.kind] = (kinds[e.kind] || 0) + 1; console.log('edges by kind', kinds);
const lost = stands.filter(s => s.gate && (s.v < 0 || part[nodeOf.get(s.v)] !== main)); if (lost.length) console.log('gates not on the main network:', lost.map(s => s.name).join(' '));
for (const r of runways) { const list = rwyNodes.get(r.ref) || []; console.log('runway', r.ref, list.length, 'nodes,', connectors.filter(c => c.r === r).length, 'connectors', list.every(o => part[o.id] === main) ? '' : '(not all on the main network)'); }

const simplify = (p, tol) => { if (p.length < 3) return p.slice(); const a = p[0], b = p[p.length - 1], l = hyp(a, b) || 1; let best = -1, bi = 0; for (let i = 1; i < p.length - 1; i++) { const d = Math.abs((p[i][0] - a[0]) * (b[1] - a[1]) - (p[i][1] - a[1]) * (b[0] - a[0])) / l; if (d > best) { best = d; bi = i; } } if (best < tol) return [a, b]; return [...simplify(p.slice(0, bi + 1), tol).slice(0, -1), ...simplify(p.slice(bi), tol)]; };
const cm = v => (v * 100).toFixed(1);
const out = ['# Taxi network of EHAM for the game: nodes and two-way edges over the painted yellow lines (cm, map coordinates).',
  '# Made by Plugins/ATCSim/Tools/Lines/bake.js, put into the game by ATC.BakeTaxiGraph. Node flags: H holding point, R runway, T runway end, G traffic gate, S other stand.',
  '# runway <ref> <end a> <end b> <ax> <ay> <bx> <by> <half width>',
  '# node <id> <x> <y> <flags|-> <runway|-> <stand|->',
  '# edge <id> <a> <b> <kind> <shape> <taxiway|-> <width m> <keep right: 1 along, -1 against, 0; one-way by the chart: 2 along, -2 against> <runway|-> <direction at a: x y> <direction at b: x y> <points> <x y>...',
  '#   (the directions are those of travel from a to b; driven the other way they turn round)'];
for (const r of runways) out.push(['runway', r.ref, r.ends[0], r.ends[1], cm(r.a[0]), cm(r.a[1]), cm(r.b[0]), cm(r.b[1]), cm(r.w)].join(' '));
nodes.forEach((n, i) => out.push(['node', i, cm(n.x), cm(n.y), n.flags || '-', n.runway || '-', n.stand || '-'].join(' ')));
edges.forEach((e, i) => { const p = simplify(e.pts, 0.08); out.push(['edge', i, e.a, e.b, e.kind, e.shape, e.name || '-', e.width.toFixed(1), e.keep, e.runway || '-', e.ta[0].toFixed(4), e.ta[1].toFixed(4), e.tb[0].toFixed(4), e.tb[1].toFixed(4), p.length, ...p.map(q => cm(q[0]) + ' ' + cm(q[1]))].join(' ')); });
L.fs.mkdirSync(__dirname + '/../../Data/TaxiGraph', { recursive: true });
L.fs.writeFileSync(__dirname + '/../../Data/TaxiGraph/EHAM.txt', out.join('\n') + '\n');
console.log('written Data/TaxiGraph/EHAM.txt', (out.join('\n').length / 1e6).toFixed(1), 'MB,', ((Date.now() - t0) / 1000).toFixed(0) + 's');
module.exports = { nodes, edges, runways, stands, part, main };

// ---- 6. Pictures ----
if (process.argv.includes('png')) {
  const Img = require('./png.js');
  const T = L.loadPaint();
  const COL = { taxiway: [70, 200, 90], apron: [60, 170, 170], leadin: [40, 120, 150], exit: [255, 150, 40], runway: [250, 250, 250], crossing: [255, 60, 220] };
  const draw = (im, inside, big) => {
    for (let Y = 0; Y < im.h; Y++) for (let X = 0; X < im.w; X++) { const k = PV.paved(im.x0 + (X + 0.5) / im.s, im.y0 + (Y + 0.5) / im.s); im.px(X, Y, k === 0 ? [30, 42, 28] : k === 5 ? [60, 60, 66] : [80, 80, 84]); }
    if (!big) for (const t of T) if (inside(t[0], t[1])) im.tri(t, t[6] ? [150, 90, 40] : [150, 135, 50]);
    for (const e of edges) { if (!e.pts.some(p => inside(p[0], p[1]))) continue; const c = COL[e.kind] || [200, 200, 200]; for (let i = 1; i < e.pts.length; i++) im.line(e.pts[i - 1][0], e.pts[i - 1][1], e.pts[i][0], e.pts[i][1], e.keep && !big ? [c[0], Math.min(255, c[1] + 50), 255] : c, 1); }
    for (const n of nodes) { if (!inside(n.x, n.y)) continue; const c = n.flags.includes('H') ? [255, 40, 40] : n.flags.includes('G') ? [0, 220, 255] : n.flags.includes('S') ? [0, 120, 160] : n.flags.includes('R') ? [255, 255, 255] : [235, 235, 240]; if (big && !n.flags) continue; im.pt(n.x, n.y, c, big ? 3 : (n.flags ? 4 : 2)); }
  };
  let x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9; for (const n of nodes) { x0 = Math.min(x0, n.x); x1 = Math.max(x1, n.x); y0 = Math.min(y0, n.y); y1 = Math.max(y1, n.y); }
  const all = new Img(x0 - 100, y0 - 100, x1 + 100, y1 + 100, 3600);
  draw(all, () => true, true);
  all.text(x0, y0 - 90, 'TAXI NETWORK ' + nodes.length + ' NODES ' + edges.length + ' EDGES', [255, 255, 255], 4);
  all.save(L.dir + 'taxigraph.png');
  // close-ups: C-pier to 24, runway 27 exits, a junction with holding points, the D/E piers
  const spots = (process.env.SPOTS || '210,170,260 700,-1150,330 -560,-150,260 380,-130,200').split(' ').map(s => s.split(',').map(Number));
  const tile = 1100, cols = 2, rows = Math.ceil(spots.length / cols), sheet = new Img(0, 0, cols * tile, rows * tile, cols * tile);
  spots.forEach(([cx, cy, h], i) => {
    const im = new Img(cx - h, cy - h, cx + h, cy + h, tile - 6), inside = (x, y) => x > cx - h - 20 && x < cx + h + 20 && y > cy - h - 20 && y < cy + h + 20;
    draw(im, inside, false);
    for (const e of edges) if (e.name && inside(...samples(e.pts, 1)[0].slice(0, 2)) && NET.plen(e.pts) > 25) { const [x, y] = samples(e.pts, 1)[0]; im.text(x, y, e.name, [255, 255, 160], 2); }
    im.text(cx - h + 5, cy - h + 5, i + ' ' + cx + ' ' + cy, [255, 255, 255], 3);
    const ox = (i % cols) * tile, oy = Math.floor(i / cols) * tile;
    for (let y = 0; y < im.h; y++) for (let x = 0; x < im.w; x++) { const a = (y * im.w + x) * 3, b = ((oy + y) * sheet.w + ox + x) * 3; sheet.d[b] = im.d[a]; sheet.d[b + 1] = im.d[a + 1]; sheet.d[b + 2] = im.d[a + 2]; }
  });
  sheet.save(L.dir + 'taxigraph_zoom.png');
  console.log('pictures', L.dir + 'taxigraph.png', L.dir + 'taxigraph_zoom.png');
}
