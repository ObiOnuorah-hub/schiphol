// De gebouwen rond Schiphol uit OpenStreetMap, alleen waar de map nog leeg is.
//   node buildings.js <osm buildings.json> [meer.json ...]   ->  Data/OSM/EHAM_gebouwen.txt (dubbele id's tellen een keer)
// Nodig: Saved/ATC/grid_ground.bin, grid_built.bin, grid.txt (editor: ATC.MapGrids 14 5; de nep-wijken eerst weg met hide_filler.py).
// Per gebouw een regel: id soort hoogte_dm grond_dm aantal x y x y ... (decimeter, X oost, Y zuid; de map is gemaakt rond de
// toren op 52.3075170 N 4.7624393 E).
const fs = require('fs'), path = require('path');
const ROOT = path.join(__dirname, '..', '..', '..', '..');
const LAT0 = 52.3075170, LON0 = 4.7624393;

const rad = d => d * Math.PI / 180;
const mLat = p => 111132.92 - 559.82 * Math.cos(2 * rad(p)) + 1.175 * Math.cos(4 * rad(p)) - 0.0023 * Math.cos(6 * rad(p));
const mLon = p => 111412.84 * Math.cos(rad(p)) - 93.5 * Math.cos(3 * rad(p)) + 0.118 * Math.cos(5 * rad(p));
// zoals UAirportData::ProjectGeo met noord = -90 graden: X = oost, Y = zuid (meter)
const project = (lat, lon) => { const mid = (LAT0 + lat) / 2; return [(lon - LON0) * mLon(mid), -(lat - LAT0) * mLat(mid)]; };

// ---- de rasters uit de editor --------------------------------------------------------------------------------------------
function loadGrids() {
	const dir = path.join(ROOT, 'Saved', 'ATC');
	const info = {}; for (const l of fs.readFileSync(path.join(dir, 'grid.txt'), 'utf8').split('\n')) { const p = l.trim().split(' '); if (p.length === 2) info[p[0]] = +p[1]; }
	const read = f => { const b = fs.readFileSync(path.join(dir, f)); return new Int16Array(b.buffer, b.byteOffset, b.length / 2); };
	const g = { half: info.half_m, cell: info.cell_m, n: info.n, ground: read('grid_ground.bin'), built: read('grid_built.bin') };
	g.at = (arr, x, y) => { const i = Math.floor((x + g.half) / g.cell), j = Math.floor((y + g.half) / g.cell); return i < 0 || j < 0 || i >= g.n || j >= g.n ? -32768 : arr[j * g.n + i]; };
	return g;
}

// ---- veelhoeken ----------------------------------------------------------------------------------------------------------
const area = p => { let a = 0; for (let i = 0; i < p.length; i++) { const q = p[(i + 1) % p.length]; a += p[i][0] * q[1] - q[0] * p[i][1]; } return a / 2; };
const inside = (p, x, y) => { let c = false; for (let i = 0, j = p.length - 1; i < p.length; j = i++) { if ((p[i][1] > y) !== (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0]) c = !c; } return c; };
// punten die bijna op een rechte lijn liggen en heel korte stukjes eruit
function simplify(p) {
	let q = p.slice();
	for (let pass = 0; pass < 3; pass++) {
		const r = [];
		for (let i = 0; i < q.length; i++) {
			const a = r.length ? r[r.length - 1] : q[(i - 1 + q.length) % q.length], b = q[i], c = q[(i + 1) % q.length];
			const ab = Math.hypot(b[0] - a[0], b[1] - a[1]), bc = Math.hypot(c[0] - b[0], c[1] - b[1]);
			const cross = ((b[0] - a[0]) * (c[1] - b[1]) - (b[1] - a[1]) * (c[0] - b[0])) / Math.max(ab * bc, 1e-9);
			if (ab < 0.4 || Math.abs(cross) < 0.035) continue;   // < 0,4 m of minder dan 2 graden knik
			r.push(b);
		}
		if (r.length < 3) return q;
		q = r;
	}
	return q;
}
// een buitenring uit losse stukken (multipolygon)
function rings(ways) {
	const open = ways.map(w => w.slice()), out = [];
	const same = (a, b) => Math.abs(a.lat - b.lat) < 1e-9 && Math.abs(a.lon - b.lon) < 1e-9;
	while (open.length) {
		let r = open.shift();
		let grown = true;
		while (!same(r[0], r[r.length - 1]) && grown) {
			grown = false;
			for (let k = 0; k < open.length; k++) {
				const w = open[k];
				if (same(r[r.length - 1], w[0])) r = r.concat(w.slice(1));
				else if (same(r[r.length - 1], w[w.length - 1])) r = r.concat(w.slice().reverse().slice(1));
				else continue;
				open.splice(k, 1); grown = true; break;
			}
		}
		if (same(r[0], r[r.length - 1])) out.push(r);
	}
	return out;
}

// ---- soort en hoogte -----------------------------------------------------------------------------------------------------
// soorten: house apartments office hotel industrial warehouse commercial greenhouse public other
const SKIP = new Set(['shed', 'garage', 'garages', 'carport', 'roof', 'construction', 'houseboat', 'static_caravan', 'allotment_house', 'hut', 'cabin', 'kiosk', 'bunker', 'container', 'ruins', 'no', 'bridge', 'toilets', 'transformer_tower', 'boathouse', 'stable', 'farm_auxiliary']);
function kindOf(t, a) {
	const b = t.building;
	if (b === 'house' || b === 'terrace' || b === 'detached' || b === 'semidetached_house' || b === 'bungalow' || b === 'farm' || b === 'residential' && a < 160) return 'house';
	if (b === 'apartments' || b === 'residential' || b === 'dormitory') return 'apartments';
	if (b === 'office' || t.office) return a > 20000 ? 'warehouse' : 'office';   // de bloemenveiling (45 ha) is geen glazen kantoor
	if (b === 'hotel' || t.tourism === 'hotel') return 'hotel';
	if (b === 'industrial' || b === 'manufacture' || b === 'hangar' || b === 'service' || t.aeroway === 'hangar') return 'industrial';
	if (b === 'warehouse' || b === 'storage_tank' || b === 'silo') return 'warehouse';
	if (b === 'commercial' || b === 'retail' || b === 'supermarket' || b === 'parking') return 'commercial';
	if (b === 'greenhouse' || b === 'glasshouse') return 'greenhouse';
	if (b === 'school' || b === 'hospital' || b === 'church' || b === 'university' || b === 'college' || b === 'public' || b === 'civic' || b === 'government' || b === 'train_station' || b === 'sports_hall' || b === 'fire_station') return 'public';
	// building=yes: naar de maat (de meeste kleine zijn huizen, de grote bedrijfshallen)
	if (a < 140) return 'house';
	if (a > 2500) return 'warehouse';
	return 'other';
}
const num = s => { if (!s) return NaN; const m = String(s).replace(',', '.').match(/-?[0-9.]+/); return m ? parseFloat(m[0]) : NaN; };
function heightOf(t, kind, a, id) {
	let h = num(t.height);
	if (!(h > 1.5)) { const lv = num(t['building:levels']); if (lv > 0) h = lv * 3.1 + 1 + (num(t['roof:levels']) > 0 ? 2 : 0); }
	if (h > 1.5) return Math.min(h, 160);
	const r = ((id * 2654435761) % 1000) / 1000;   // vaste spreiding per gebouw
	switch (kind) {
		case 'house': return 8.5 + r * 2;
		case 'apartments': return a < 300 ? 11 + r * 4 : 13 + r * 9;
		case 'office': return 14 + r * 16;
		case 'hotel': return 18 + r * 15;
		case 'industrial': return a > 4000 ? 12 + r * 4 : 8 + r * 4;
		case 'warehouse': return a > 8000 ? 13 + r * 3 : 9 + r * 4;
		case 'commercial': return 7 + r * 5;
		case 'greenhouse': return 5 + r * 1.5;
		case 'public': return 9 + r * 6;
		default: return 6 + r * 4;
	}
}

// ---- hoofdprogramma ------------------------------------------------------------------------------------------------------
if (require.main === module) {
	const srcs = process.argv.slice(2);
	if (!srcs.length) { console.log('node buildings.js <osm buildings.json>'); process.exit(1); }
	const G = loadGrids();
	// de taxibanen en platforms (taxi-netwerk): daar komt nooit een gebouw (punten om de 4 m, in vakken van 25 m)
	const taxi = new Map(), key = (x, y) => Math.floor(x / 25) + ',' + Math.floor(y / 25);
	for (const l of fs.readFileSync(path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'TaxiGraph', 'EHAM.txt'), 'utf8').split(String.fromCharCode(10))) {
		if (!l.startsWith('edge ')) continue;
		const p = l.trim().split(' ').filter(Boolean), n = +p[14];
		for (let k = 0; k + 1 < n; k++) {
			const ax = +p[15 + 2 * k] / 100, ay = +p[16 + 2 * k] / 100, bx = +p[17 + 2 * k] / 100, by = +p[18 + 2 * k] / 100;
			const steps = Math.max(1, Math.ceil(Math.hypot(bx - ax, by - ay) / 4));
			for (let s = 0; s <= steps; s++) { const x = ax + (bx - ax) * s / steps, y = ay + (by - ay) * s / steps, k2 = key(x, y); if (!taxi.has(k2)) taxi.set(k2, []); taxi.get(k2).push([x, y]); }
		}
	}
	const onTaxiway = (p, minX, minY, maxX, maxY) => {
		for (let cx = Math.floor((minX - 8) / 25); cx <= Math.floor((maxX + 8) / 25); cx++) for (let cy = Math.floor((minY - 8) / 25); cy <= Math.floor((maxY + 8) / 25); cy++) {
			for (const [x, y] of taxi.get(cx + ',' + cy) || []) {
				if (inside(p, x, y)) return true;
				for (let i = 0; i < p.length; i++) { const a = p[i], b = p[(i + 1) % p.length]; const dx = b[0] - a[0], dy = b[1] - a[1]; const u = Math.max(0, Math.min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / Math.max(dx * dx + dy * dy, 1e-9))); if (Math.hypot(a[0] + dx * u - x, a[1] + dy * u - y) < 8) return true; }
			}
		}
		return false;
	};
	const lines = [], stats = { total: 0, skipType: 0, tiny: 0, offMap: 0, built: 0, taxiway: 0, kept: 0 }, kinds = {}, seen = new Set();
	for (const src of srcs) for (const e of JSON.parse(fs.readFileSync(src, 'utf8')).elements) {
		if (seen.has(e.type + e.id)) continue;
		seen.add(e.type + e.id);
		const t = e.tags || {};
		let polys = [];
		if (e.type === 'way' && e.geometry) polys = [e.geometry];
		else if (e.type === 'relation' && e.members) polys = rings(e.members.filter(m => m.role === 'outer' && m.geometry).map(m => m.geometry));
		for (const geo of polys) {
			stats.total++;
			if (SKIP.has(t.building) || t['building:part']) { stats.skipType++; continue; }
			let p = geo.map(g => project(g.lat, g.lon));
			if (p.length > 1 && Math.hypot(p[0][0] - p[p.length - 1][0], p[0][1] - p[p.length - 1][1]) < 0.01) p.pop();
			if (p.length < 3) continue;
			p = simplify(p);
			const a = Math.abs(area(p));
			if (a < 25) { stats.tiny++; continue; }
			// grond en wat er al staat: alle cellen in het gebouw, de hoeken en het midden
			const xs = p.map(v => v[0]), ys = p.map(v => v[1]);
			const minX = Math.min(...xs), maxX = Math.max(...xs), minY = Math.min(...ys), maxY = Math.max(...ys);
			const samples = p.slice(); samples.push([(minX + maxX) / 2, (minY + maxY) / 2]);
			for (let x = Math.ceil(minX / G.cell) * G.cell; x < maxX; x += G.cell) for (let y = Math.ceil(minY / G.cell) * G.cell; y < maxY; y += G.cell) if (inside(p, x, y)) samples.push([x, y]);
			let ground = 1e9, built = 0, off = 0;
			for (const [x, y] of samples) {
				const gz = G.at(G.ground, x, y), bz = G.at(G.built, x, y);
				if (gz === -32768) { off++; continue; }
				ground = Math.min(ground, gz);
				if (bz !== -32768 && bz - gz > 25) built++;
			}
			if (off > samples.length / 2 || ground === 1e9) { stats.offMap++; continue; }
			if (built > samples.length * 0.25) { stats.built++; continue; }
			if (onTaxiway(p, minX, minY, maxX, maxY)) { stats.taxiway++; continue; }
			const kind = kindOf(t, a), h = heightOf(t, kind, a, e.id);
			kinds[kind] = (kinds[kind] || 0) + 1; stats.kept++;
			lines.push([e.id, kind, Math.round(h * 10), ground, p.length, ...p.flatMap(v => [Math.round(v[0] * 10), Math.round(v[1] * 10)])].join(' '));
		}
	}
	const out = path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_gebouwen.txt');
	fs.writeFileSync(out, '# OSM-gebouwen rond Schiphol (ODbL, (c) OpenStreetMap-bijdragers), node Tools/Scenery/buildings.js\n# id soort hoogte_dm grond_dm n x y ... (dm, X oost, Y zuid)\n' + lines.join('\n') + '\n');
	console.log(stats, kinds, 'bestand', out, (fs.statSync(out).size / 1e6).toFixed(1), 'MB');
}
module.exports = { project, loadGrids, area, inside, simplify };
