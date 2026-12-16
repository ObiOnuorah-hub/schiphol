// The painted nose-gear stop marks of a stand (16-12-2026, user: "the nose gear must stop exactly at the assigned stop
// marking"): the short yellow bars across the lead-in line near its end, one per aircraft size. Metres (x east, y south).
//   find(line, at) -> [[x, y], ...]: the points where a bar crosses the lead-in line (polyline line), within 60 m of at
//   node stopmarks.js        -> Data/TaxiGraph/EHAM_stopmarks.txt for every stand of Data/TaxiGraph/EHAM.txt (cm), read
//                               into DA_TaxiGraph_EHAM by the editor command ATC.BakeStopMarks
//   node stopmarks.js x y   -> the marks near a stand at (x, y) m, to check by hand
const CH = require('./chains.js'), L = require('./lib.js'), fs = require('fs');

let bars = null, grid = null;
function load() {
  if (bars) return;
  // Every painted chain of 1 to 8 m: a bar is about 3 m long (sometimes in two halves, one each side of the line)
  bars = CH.build().filter(c => c.len >= 1 && c.len <= 8).map(c => {
    const a = c.p[0], b = c.p[c.p.length - 1], l = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
    return { a, b, d: [(b[0] - a[0]) / l, (b[1] - a[1]) / l], straight: l / c.len };
  }).filter(b => b.straight > 0.9);
  grid = new L.Grid(4);
  bars.forEach((b, i) => grid.addSeg([b.a[0], b.a[1], b.b[0], b.b[1]], i));
}

function find(line, at) {
  load();
  const out = [];
  const seen = new Set();
  for (let k = 1; k < line.length; k++) {
    const p = line[k - 1], q = line[k];
    const sl = Math.hypot(q[0] - p[0], q[1] - p[1]) || 1, t = [(q[0] - p[0]) / sl, (q[1] - p[1]) / sl];
    // Skip segments that stay more than 60 m away (a long straight edge can start far away and still end at the stand)
    const w = Math.max(0, Math.min(sl, (at[0] - p[0]) * t[0] + (at[1] - p[1]) * t[1]));
    if (Math.hypot(p[0] + t[0] * w - at[0], p[1] + t[1] * w - at[1]) > 60) continue;
    grid.query((p[0] + q[0]) / 2, (p[1] + q[1]) / 2, sl / 2 + 5, i => {
      if (seen.has(i)) return;
      const b = bars[i];
      if (Math.abs(b.d[0] * t[0] + b.d[1] * t[1]) > 0.5) return;   // across the line (more than 60 degrees)
      // Where the bar's line meets the lead-in segment
      const den = t[0] * b.d[1] - t[1] * b.d[0];
      if (Math.abs(den) < 1e-6) return;
      const u = ((b.a[0] - p[0]) * b.d[1] - (b.a[1] - p[1]) * b.d[0]) / den;   // along the lead-in segment
      const v = ((b.a[0] - p[0]) * t[1] - (b.a[1] - p[1]) * t[0]) / den;      // along the bar
      const len = Math.hypot(b.b[0] - b.a[0], b.b[1] - b.a[1]);
      if (u < -0.3 || u > sl + 0.3 || v < -1.2 || v > len + 1.2) return;   // the bar reaches the line (a half may stop beside it)
      const m = [p[0] + t[0] * u, p[1] + t[1] * u];
      if (Math.hypot(m[0] - at[0], m[1] - at[1]) > 60) return;
      seen.add(i);
      out.push(m);
    });
  }
  // One per bar: the two halves of a bar meet the line at the same place
  const marks = [];
  for (const m of out) if (!marks.some(n => Math.hypot(n[0] - m[0], n[1] - m[1]) < 0.8)) marks.push(m);
  return marks;
}

module.exports = { find };

if (require.main === module) {
  if (process.argv.length > 3) {
    const all = CH.build().filter(c => c.len > 10);
    const x = +process.argv[2], y = +process.argv[3];
    let best = null, bd = 1e9;
    for (const c of all) for (const p of c.p) { const d = Math.hypot(p[0] - x, p[1] - y); if (d < bd) { bd = d; best = c; } }
    console.log('line', best.len.toFixed(1), 'm,', bd.toFixed(1), 'm away; marks:', find(best.p, [x, y]).map(m => m.map(v => v.toFixed(1)).join(',')).join('  '));
  } else {
    // The lead-in line of a stand: the nearest painted line of 10 m or more, and the edges of the taxi graph at its node
    // (the painted line itself is cut into short pieces where bars touch it); the marks of both
    const all = CH.build().filter(c => c.len > 10);
    const lineAt = (x, y) => { let best = null, bd = 1e9; for (const c of all) for (const p of c.p) { const d = Math.hypot(p[0] - x, p[1] - y); if (d < bd) { bd = d; best = c; } } return [best, bd]; };
    const dir = __dirname + '/../../Data/TaxiGraph/';
    const nodes = [], edgesAt = new Map();
    for (const l of fs.readFileSync(dir + 'EHAM.txt', 'utf8').split('\n')) {
      const p = l.trim().split(' ');
      if (p[0] === 'node' && p.length >= 7) nodes[+p[1]] = { x: +p[2] / 100, y: +p[3] / 100, stand: p[6] };
      else if (p[0] === 'edge' && p.length >= 15) {
        const n = +p[14], pts = [];
        for (let i = 0; i < n; i++) pts.push([+p[15 + 2 * i] / 100, +p[16 + 2 * i] / 100]);
        for (const end of [+p[2], +p[3]]) { if (!edgesAt.has(end)) edgesAt.set(end, []); edgesAt.get(end).push(pts); }
      }
    }
    const out = ['# Made by Plugins/ATCSim/Tools/Lines/stopmarks.js, put into the game by ATC.BakeStopMarks: the painted nose-gear stop marks of',
      '# every stand of EHAM.txt, where a bar crosses its lead-in line (cm, x east, y south).', '# stopmarks <stand> <count> <x> <y> ...'];
    let stands = 0, withMarks = 0, marks = 0; const hist = {};
    nodes.forEach((n, id) => {
      if (!n || n.stand === '-') return;
      ++stands;
      const m = [];
      const [line, d] = lineAt(n.x, n.y);
      const lines = (edgesAt.get(id) || []).concat(d < 3 ? [line.p] : []);
      for (const pts of lines) for (const q of find(pts, [n.x, n.y])) if (!m.some(o => Math.hypot(o[0] - q[0], o[1] - q[1]) < 0.8)) m.push(q);
      hist[m.length] = (hist[m.length] || 0) + 1;
      if (!m.length) return;
      ++withMarks; marks += m.length;
      out.push(['stopmarks', n.stand, m.length].concat(...m.map(q => [Math.round(q[0] * 100), Math.round(q[1] * 100)])).join(' '));
    });
    fs.writeFileSync(dir + 'EHAM_stopmarks.txt', out.join('\n') + '\n');
    console.log('stands', stands, 'with marks', withMarks, 'marks', marks, 'marks per stand', JSON.stringify(hist));
  }
}
