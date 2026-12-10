// De wegen op Schiphol uit OpenStreetMap, voor het verkeer op de weg (URoadTrafficSubsystem).
//   node roads.js <osm wegen.json> <osm schiphol-grens.json>   ->  Data/OSM/EHAM_wegen.txt
// Alleen wegen binnen de grens van het vliegveld (aeroway=aerodrome, EHAM). Niet: snelwegen, parkeerpaden en opritten, en
// het stuk van een weg over of vlak naast een baan (de rest van die weg blijft). Tunnels (onder de taxibanen door) blijven,
// met tunnel = 1: daar is een auto onzichtbaar.
// Alleen het grootste samenhangende net blijft.
// Per kruising met het taxi-netwerk een "cross"-regel: daar wacht een auto op vliegtuigen. De hoogte komt uit de hoogtekaart
// van de map (editor: ATC.MapGrids 14 5), om de 10 m een punt. Daarna: shots.js (plaatjes in de game), snap.js (de wegen op
// de weg van de map leggen) en in de editor ATC.BakeRoads.
const fs = require('fs'), path = require('path');
const { project, inside, loadGrids } = require('../Scenery/buildings.js');
const ROOT = path.join(__dirname, '..', '..', '..', '..');

const KEEP = new Set(['primary', 'secondary', 'tertiary', 'unclassified', 'residential', 'living_street', 'service']);
const SKIP_SERVICE = new Set(['parking_aisle', 'driveway', 'emergency_access', 'drive-through']);
const KMH = { primary: 70, secondary: 50, tertiary: 50, unclassified: 50, residential: 30, living_street: 15, service: 30 };

function main() {
	const [roadFile, gateFile] = process.argv.slice(2);
	if (!roadFile || !gateFile) { console.log('node roads.js <osm wegen.json> <osm schiphol-grens.json>'); process.exit(1); }
	const A = JSON.parse(fs.readFileSync(gateFile, 'utf8')).elements.find(e => e.tags && e.tags.aeroway === 'aerodrome');
	const ring = role => A.members.filter(m => m.role === role && m.geometry).map(m => m.geometry.map(g => project(g.lat, g.lon)));
	const outer = ring('outer'), inner = ring('inner');
	const onAirport = (x, y) => outer.some(p => inside(p, x, y)) && !inner.some(p => inside(p, x, y));

	// banen en taxi-netwerk (cm -> m)
	const taxi = [], runways = [];
	for (const l of fs.readFileSync(path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'TaxiGraph', 'EHAM.txt'), 'utf8').split(String.fromCharCode(10))) {
		const p = l.trim().split(' ').filter(Boolean);
		if (p[0] === 'runway') runways.push({ a: [+p[4] / 100, +p[5] / 100], b: [+p[6] / 100, +p[7] / 100], half: +p[8] / 100 });
		if (p[0] === 'edge' && p[3] !== 'runway') { const n = +p[14], pts = []; for (let k = 0; k < n; k++) pts.push([+p[15 + 2 * k] / 100, +p[16 + 2 * k] / 100]); taxi.push(pts); }
	}
	const segDist = (x, y, a, b) => { const dx = b[0] - a[0], dy = b[1] - a[1]; const u = Math.max(0, Math.min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / Math.max(dx * dx + dy * dy, 1e-9))); return Math.hypot(a[0] + dx * u - x, a[1] + dy * u - y); };
	const onRunway = (x, y) => runways.some(r => segDist(x, y, r.a, r.b) < r.half + 15);
	const cross = (a, b, c, d) => {   // snijpunt van a-b met c-d: fractie op a-b, of -1
		const r = [b[0] - a[0], b[1] - a[1]], s = [d[0] - c[0], d[1] - c[1]], den = r[0] * s[1] - r[1] * s[0];
		if (Math.abs(den) < 1e-9) return -1;
		const t = ((c[0] - a[0]) * s[1] - (c[1] - a[1]) * s[0]) / den, u = ((c[0] - a[0]) * r[1] - (c[1] - a[1]) * r[0]) / den;
		return t >= 0 && t <= 1 && u >= 0 && u <= 1 ? t : -1;
	};
	// taxisegmenten in vakken van 100 m
	const tgrid = new Map(), tk = (x, y) => Math.floor(x / 100) + ',' + Math.floor(y / 100);
	for (const pts of taxi) for (let k = 0; k + 1 < pts.length; k++) {
		const a = pts[k], b = pts[k + 1];
		for (let x = Math.floor(Math.min(a[0], b[0]) / 100); x <= Math.floor(Math.max(a[0], b[0]) / 100); x++)
			for (let y = Math.floor(Math.min(a[1], b[1]) / 100); y <= Math.floor(Math.max(a[1], b[1]) / 100); y++) {
				const key = x + ',' + y; if (!tgrid.has(key)) tgrid.set(key, []); tgrid.get(key).push([a, b]);
			}
	}

	// de wegen: stukken tussen kruispunten (OSM-knopen die in meer wegen zitten of aan een eind)
	const ways = [], uses = new Map(), stats = { ways: 0, type: 0, off: 0, tunnel: 0, runway: 0 };
	for (const e of JSON.parse(fs.readFileSync(roadFile, 'utf8')).elements) {
		const t = e.tags || {};
		if (e.type !== 'way' || !t.highway || !e.nodes) continue;
		if (!KEEP.has(t.highway) || SKIP_SERVICE.has(t.service) || t.area === 'yes') { stats.type++; continue; }
		const pts = e.geometry.map(g => project(g.lat, g.lon));
		if (pts.filter(v => onAirport(v[0], v[1])).length < pts.length / 2) { stats.off++; continue; }
		const tunnel = t.tunnel && t.tunnel !== 'no' || t.covered === 'yes' ? 1 : 0;
		const oneway = t.oneway === 'yes' || t.oneway === '1' || t.junction === 'roundabout' ? 1 : t.oneway === '-1' ? -1 : 0;
		const kmh = parseInt(t.maxspeed) || KMH[t.highway];
		// Over or right next to a runway: only the parts beside it stay (the Ceintuurbaan, the way to the J platform, touches
		// 06/24 with 1 of its 111 points). A straight piece over a runway without a point on it is cut too (Rijkweg over 24).
		const parts = [];
		if (tunnel) { stats.tunnel++; parts.push([0, pts.length]); }
		else {
			let from = 0;
			for (let i = 0; i <= pts.length; i++) {
				const on = i < pts.length && onRunway(pts[i][0], pts[i][1]);
				const over = !on && i > 0 && i < pts.length && runways.some(r => cross(pts[i - 1], pts[i], r.a, r.b) >= 0);
				if (i < pts.length && !on && !over) continue;
				if (i - from >= 2) parts.push([from, i]);
				from = on ? i + 1 : i;
			}
			if (parts.length !== 1 || parts[0][1] - parts[0][0] !== pts.length) stats.runway++;
		}
		for (const [from, to] of parts) {
			const nodes = e.nodes.slice(from, to);
			ways.push({ id: e.id, nodes, pts: pts.slice(from, to), kind: t.highway, oneway, kmh, tunnel });
			nodes.forEach((n, i) => uses.set(n, (uses.get(n) || 0) + (i === 0 || i === nodes.length - 1 ? 2 : 1)));
			stats.ways++;
		}
	}
	const nodeIndex = new Map(), nodes = [], edges = [];
	const nodeOf = (id, p) => { if (!nodeIndex.has(id)) { nodeIndex.set(id, nodes.length); nodes.push(p); } return nodeIndex.get(id); };
	for (const w of ways) {
		let from = 0;
		for (let i = 1; i < w.nodes.length; i++) {
			if (i < w.nodes.length - 1 && uses.get(w.nodes[i]) < 2) continue;
			let pts = w.pts.slice(from, i + 1), a = nodeOf(w.nodes[from], w.pts[from]), b = nodeOf(w.nodes[i], w.pts[i]);
			if (w.oneway === -1) { pts = pts.reverse(); [a, b] = [b, a]; }
			if (a !== b) edges.push({ a, b, pts, kind: w.kind, oneway: w.oneway !== 0 ? 1 : 0, kmh: w.kmh, tunnel: w.tunnel });
			from = i;
		}
	}
	// grootste samenhangende deel
	const adj = nodes.map(() => []);
	edges.forEach((e, i) => { adj[e.a].push(e.b); adj[e.b].push(e.a); });
	const comp = new Array(nodes.length).fill(-1); let best = -1, bestSize = 0;
	for (let s = 0; s < nodes.length; s++) {
		if (comp[s] >= 0 || !adj[s].length) continue;
		const stack = [s]; comp[s] = s; let size = 0;
		while (stack.length) { const n = stack.pop(); size++; for (const m of adj[n]) if (comp[m] < 0) { comp[m] = s; stack.push(m); } }
		if (size > bestSize) { bestSize = size; best = s; }
	}
	const keptEdges = edges.filter(e => comp[e.a] === best);
	const renum = new Map(), outNodes = [];
	for (const e of keptEdges) for (const n of [e.a, e.b]) if (!renum.has(n)) { renum.set(n, outNodes.length); outNodes.push(nodes[n]); }

	// kruisingen met het taxi-netwerk
	const lines = [], dm = v => Math.round(v * 10), G = loadGrids();
	// grond: het midden van de cel en de buurcellen (geen sloot ernaast of rand van een talud), in dm
	const ground = (x, y) => { const v = []; for (const [dx, dy] of [[0, 0], [5, 0], [-5, 0], [0, 5], [0, -5]]) { const z = G.at(G.ground, x + dx, y + dy); if (z !== -32768) v.push(z); } v.sort((p, q) => p - q); return v.length ? v[v.length >> 1] : 0; };
	const dense = pts => { const out = [pts[0]]; for (let k = 1; k < pts.length; k++) { const a = pts[k - 1], b = pts[k], n = Math.max(1, Math.ceil(Math.hypot(b[0] - a[0], b[1] - a[1]) / 10)); for (let j = 1; j <= n; j++) out.push([a[0] + (b[0] - a[0]) * j / n, a[1] + (b[1] - a[1]) * j / n]); } return out; };
	outNodes.forEach((p, i) => lines.push(`node ${i} ${dm(p[0])} ${dm(p[1])} ${ground(p[0], p[1])}`));
	let crossings = 0, length = 0;
	keptEdges.forEach((e, i) => {
		lines.push(`edge ${i} ${renum.get(e.a)} ${renum.get(e.b)} ${e.kind} ${e.oneway} ${e.kmh} ${e.tunnel} ${dense(e.pts).length} ${dense(e.pts).map(p => dm(p[0]) + ' ' + dm(p[1]) + ' ' + ground(p[0], p[1])).join(' ')}`);
		let along = 0; const at = [];
		if (e.tunnel) { e.pts.slice(1).forEach((p, k) => along += Math.hypot(p[0] - e.pts[k][0], p[1] - e.pts[k][1])); length += along; return; }
		for (let k = 0; k + 1 < e.pts.length; k++) {
			const a = e.pts[k], b = e.pts[k + 1], l = Math.hypot(b[0] - a[0], b[1] - a[1]), seen = new Set();
			for (let x = Math.floor(Math.min(a[0], b[0]) / 100); x <= Math.floor(Math.max(a[0], b[0]) / 100); x++)
				for (let y = Math.floor(Math.min(a[1], b[1]) / 100); y <= Math.floor(Math.max(a[1], b[1]) / 100); y++)
					for (const s of tgrid.get(x + ',' + y) || []) {
						if (seen.has(s)) continue; seen.add(s);
						const f = cross(a, b, s[0], s[1]);
						if (f >= 0) at.push(along + f * l);
					}
			along += l;
		}
		length += along;
		// kruisingen dichter dan 30 m bij elkaar zijn een plek
		at.sort((p, q) => p - q);
		let last = -1e9;
		for (const d of at) if (d - last > 30) { lines.push(`cross ${i} ${dm(d)}`); crossings++; last = d; }
	});
	const out = path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_wegen.txt');
	fs.writeFileSync(out, '# Wegen op Schiphol uit OpenStreetMap (ODbL, (c) OpenStreetMap-bijdragers), node Tools/Roads/roads.js\n' +
		'# node <i> <x> <y> <z>; edge <i> <van> <naar> <soort> <eenrichting 0|1> <km/h> <tunnel 0|1> <n> <x y z>...; cross <edge> <afstand>  (dm, X oost, Y zuid)\n' +
		lines.join('\n') + '\n');
	console.log(stats, { nodes: outNodes.length, edges: keptEdges.length, droppedEdges: edges.length - keptEdges.length, km: (length / 1000).toFixed(1), crossings }, out);
}
main();
