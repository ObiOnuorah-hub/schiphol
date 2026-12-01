// Voorbeeldplaatje: links hoe het nu is (vaste spline per gate), rechts het node-netwerk met één route die tijdens het
// spelen gemaakt wordt (knooppunten + tijdelijke gladde spline). Echte data van Schiphol (Saved/ATC/Lines).
// node nodeexample.js <out.png> [route tag]
const LINES = 'D:/Import_testing_obi/Plugins/ATCSim/Tools/Lines/';
const A = require(LINES + 'audit.js'), L = A.L, Img = require(LINES + 'png.js'), PV = require(LINES + 'pave.js');
const out = process.argv[2], tag = process.argv[3] || 'Route.EHAM.C9.Rwy24';
const PC = { 0: [38, 58, 34], 1: [92, 92, 94], 2: [80, 80, 82], 3: [66, 66, 68], 4: [112, 112, 110], 5: [74, 74, 80] };
const T = L.loadPaint();
const R = A.R;
const push = R.find(r => r.tag === tag.replace(/\.Rwy.*/, '.Pushback'));
const route = R.find(r => r.tag === tag);
if (!route) { console.error('geen route ' + tag); process.exit(1); }
const path = [...(push ? push.pts : []), ...route.pts];

// Douglas-Peucker: de hoekpunten van een lijn (= knooppunten)
function dp(pts, tol) {
	if (pts.length < 3) return pts.slice();
	const a = pts[0], b = pts[pts.length - 1], l = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
	let best = -1, bi = 0;
	for (let i = 1; i < pts.length - 1; i++) { const d = Math.abs((pts[i][0] - a[0]) * (b[1] - a[1]) - (pts[i][1] - a[1]) * (b[0] - a[0])) / l; if (d > best) { best = d; bi = i; } }
	if (best < tol) return [a, b];
	return [...dp(pts.slice(0, bi + 1), tol).slice(0, -1), ...dp(pts.slice(bi), tol)];
}

// gebied om de route
let x0 = 1e9, x1 = -1e9, y0 = 1e9, y1 = -1e9;
for (const p of path) { x0 = Math.min(x0, p[0]); x1 = Math.max(x1, p[0]); y0 = Math.min(y0, p[1]); y1 = Math.max(y1, p[1]); }
const cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, half = Math.max(x1 - x0, y1 - y0) / 2 + 120;
const inside = (x, y, m = 0) => x > cx - half - m && x < cx + half + m && y > cy - half - m && y < cy + half + m;
const W = 1000;
function panel() {
	const im = new Img(cx - half, cy - half, cx + half, cy + half, W);
	for (let Y = 0; Y < im.h; Y++) for (let X = 0; X < im.w; X++) im.px(X, Y, PC[PV.paved(im.x0 + (X + 0.5) / im.s, im.y0 + (Y + 0.5) / im.s)]);
	for (const t of T) if (inside(t[0], t[1], 5)) im.tri(t, t[6] ? [150, 100, 40] : [170, 150, 60]);
	return im;
}

// NU: alle vaste routes in dit stuk (elk een eigen spline van gate tot baan)
const now = panel();
let shown = 0;
for (const r of R) {
	if (!r.pts.some(p => inside(p[0], p[1]))) continue;
	shown++;
	const c = /Pushback/.test(r.tag) ? [0, 200, 255] : /Arr/.test(r.tag) ? [255, 90, 200] : [90, 170, 255];
	for (let i = 1; i < r.pts.length; i++) if (inside(r.pts[i][0], r.pts[i][1], 5)) now.line(r.pts[i - 1][0], r.pts[i - 1][1], r.pts[i][0], r.pts[i][1], c);
}
now.text(cx - half + 10, cy - half + 12, 'NU - ' + shown + ' VASTE ROUTES IN DIT STUK', [255, 255, 255], 3);
now.text(cx - half + 10, cy - half + 40, 'ELKE GATE EIGEN SPLINES - OVERLAPPEN', [220, 220, 220], 2);

// NIEUW: het netwerk van knooppunten (uit alle lijnen in dit stuk), en één route die het spel zelf uitrekent
const net = panel();
const nodes = [], edges = new Set();
const nodeAt = p => { for (let i = 0; i < nodes.length; i++) if (Math.hypot(nodes[i][0] - p[0], nodes[i][1] - p[1]) < 22) return i; nodes.push([p[0], p[1]]); return nodes.length - 1; };
for (const r of R) {
	if (/Pushback/.test(r.tag) || !r.pts.some(p => inside(p[0], p[1]))) continue;
	const v = dp(r.pts, 5).filter(p => inside(p[0], p[1], 40)).map(nodeAt);
	for (let i = 1; i < v.length; i++) if (v[i] !== v[i - 1] && Math.hypot(nodes[v[i]][0] - nodes[v[i - 1]][0], nodes[v[i]][1] - nodes[v[i - 1]][1]) < 160) edges.add(Math.min(v[i], v[i - 1]) + ',' + Math.max(v[i], v[i - 1]));
}
for (const e of edges) { const [a, b] = e.split(',').map(Number); net.line(nodes[a][0], nodes[a][1], nodes[b][0], nodes[b][1], [140, 140, 150]); }
for (const n of nodes) net.pt(n[0], n[1], [235, 235, 240], 3);
// de route: knooppunten op volgorde, de tijdelijke spline er glad doorheen (bochten volgen de gele lijn)
const corners = dp(path, 5);
for (let i = 1; i < path.length; i++) net.line(path[i - 1][0], path[i - 1][1], path[i][0], path[i][1], [60, 230, 90], 2);
corners.forEach((p, i) => { net.pt(p[0], p[1], [255, 150, 30], 6); net.text(p[0] + 4, p[1] - 22 / net.s * 2, String(i + 1), [255, 255, 255], 2); });
const g = tag.match(/EHAM\.([A-Z0-9]+)\.Rwy(\w+)/);
net.text(cx - half + 10, cy - half + 12, 'NIEUW - KNOOPPUNTEN ' + nodes.length + ' VERBINDINGEN ' + edges.size, [255, 255, 255], 3);
net.text(cx - half + 10, cy - half + 40, 'ROUTE ' + (g ? g[1] + ' - BAAN ' + g[2] : '') + ' - ' + corners.length + ' KNOOPPUNTEN - TIJDELIJKE SPLINE', [120, 255, 140], 2);
const p0 = path[0], pe = path[path.length - 1];
net.text(p0[0] + 6, p0[1] + 6, 'GATE', [255, 255, 255], 2);
net.text(pe[0] + 6, pe[1] + 6, 'BAAN', [255, 255, 255], 2);

// naast elkaar
const big = new Img(0, 0, 2 * W + 20, now.h, 2 * W + 20);
for (let y = 0; y < now.h; y++) for (let x = 0; x < W; x++) {
	for (let k = 0; k < 3; k++) { big.d[(y * big.w + x) * 3 + k] = now.d[(y * W + x) * 3 + k]; big.d[(y * big.w + W + 20 + x) * 3 + k] = net.d[(y * W + x) * 3 + k]; }
}
big.save(out);
console.log(out, 'routes', shown, 'knooppunten', nodes.length, 'verbindingen', edges.size, 'route', corners.length, 'knooppunten');
