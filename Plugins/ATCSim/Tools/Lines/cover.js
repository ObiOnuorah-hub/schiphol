// how much of every fixed route lies on the baked network (Data/TaxiGraph/EHAM.txt): node cover.js [rows]
const L = require('./lib.js');
const lines = L.fs.readFileSync(__dirname + '/../../Data/TaxiGraph/EHAM.txt', 'utf8').split('\n');
const G = new L.Grid(4), P = [];
for (const l of lines) { if (!l.startsWith('edge ')) continue; const p = l.split(' '); const n = +p[10]; const q = []; for (let i = 0; i < n; i++) q.push([+p[11 + 2 * i] / 100, +p[12 + 2 * i] / 100]);
  for (let i = 1; i < q.length; i++) { const d = Math.hypot(q[i][0] - q[i - 1][0], q[i][1] - q[i - 1][1]), m = Math.max(1, Math.ceil(d)); for (let k = 0; k < m; k++) { const x = q[i - 1][0] + (q[i][0] - q[i - 1][0]) * k / m, y = q[i - 1][1] + (q[i][1] - q[i - 1][1]) * k / m; G.addSeg([x, y, x, y], P.length); P.push([x, y]); } } }
const dist = (x, y) => { let d = 99; G.query(x, y, 12, i => { const e = Math.hypot(P[i][0] - x, P[i][1] - y); if (e < d) d = e; }); return d; };
const R = L.loadRoutes(); const rows = []; const tot = { a: 0, b: 0, n: 0 };
for (const r of R) { if (/Pushback/.test(r.tag)) continue; let a = 0, b = 0, n = 0, worst = 0, wx = 0, wy = 0;
  for (let i = 0; i < r.pts.length; i += 2) { const p = r.pts[i], d = dist(p[0], p[1]); n++; if (d < 2) a++; if (d < 6) b++; if (d > worst) { worst = d; wx = p[0]; wy = p[1]; } }
  tot.a += a; tot.b += b; tot.n += n; rows.push([r.tag, (100 * a / n).toFixed(0), (100 * b / n).toFixed(0), worst.toFixed(0), Math.round(wx) + ',' + Math.round(wy)]); }
console.log('all routes: within 2 m', (100 * tot.a / tot.n).toFixed(1) + '%', 'within 6 m', (100 * tot.b / tot.n).toFixed(1) + '%');
rows.sort((p, q) => +p[1] - +q[1]); for (const r of rows.slice(0, +(process.argv[2] || 25))) console.log(r.join(' '));
