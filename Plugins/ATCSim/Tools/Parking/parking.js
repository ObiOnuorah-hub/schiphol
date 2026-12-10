// Geparkeerde auto's op de parkeerplaatsen rond Schiphol, uit OpenStreetMap.
//   node parking.js <osm parkeren.json> <osm wegen.json>   ->  Data/OSM/EHAM_parkeren.txt
// OSM-download via Overpass (met "out geom"): way/relation["amenity"="parking"] en way["amenity"="parking_space"] in het vak
// 52.2757,4.6911 - 52.3779,4.8245 (Schiphol met 1 km rand). De wegen: dezelfde download als voor Tools/Roads/roads.js.
// - Een vak dat in OSM is ingetekend (parking_space) krijgt een auto in dat vak.
// - Een terrein zonder ingetekende vakken krijgt rijen: vakken van 2,5 x 5 m, twee rijen tegen elkaar en dan een rijpad van 6 m,
//   in de richting van de randen van het terrein. Smal terrein of langs de straat (street_side): achter elkaar, om de 6 m.
// - Niet: parkeergarages (multi-storey, underground, rooftop, overdekt), op een weg of parkeerpad, in een gebouw (de map of de
//   OSM-gebouwen van Tools/Scenery).
// - Per terrein 60 tot 95% vol. Soorten: 0 auto, 1 kleine auto, 2 SUV; kleuren 0-8 = ParkedCarSubsystem.cpp.
// Per auto een regel: car x y z yaw soort kleur (x, y, z in dm, X oost, Y zuid; yaw in graden, neus naar X = 0).
// Daarna in de editor: ATC.BakeParking (de hoogte van het oppervlak van de map) -> DA_Parking_EHAM.
const fs = require('fs'), path = require('path');
const { project, inside, loadGrids } = require('../Scenery/buildings.js');
const ROOT = path.join(__dirname, '..', '..', '..', '..');

// ---- toeval met een vast begin: elke keer dezelfde auto's ----------------------------------------------------------------
function random(seed) {
	let a = seed >>> 0;
	return () => { a = (a + 0x6D2B79F5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
}
const pick = (r, weights) => { let x = r() * weights.reduce((a, b) => a + b, 0); for (let i = 0; i < weights.length; i++) { x -= weights[i]; if (x < 0) return i; } return weights.length - 1; };
const KINDS = [0.34, 0.33, 0.33];                                       // auto, klein, SUV (de bestelbus heeft een zwaailicht)
const COLOURS = [0.18, 0.2, 0.18, 0.16, 0.1, 0.07, 0.05, 0.03, 0.03];   // wit, zwart, donkergrijs, zilver, blauw, rood, lichtgrijs, groen, beige

// ---- een raster van 50 m om snel te zoeken ---------------------------------------------------------------------------
function grid() {
	const cells = new Map(), key = (x, y) => Math.floor(x / 50) + ',' + Math.floor(y / 50);
	return {
		add(item, pts) {
			let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
			for (const p of pts) { x0 = Math.min(x0, p[0]); y0 = Math.min(y0, p[1]); x1 = Math.max(x1, p[0]); y1 = Math.max(y1, p[1]); }
			for (let i = Math.floor(x0 / 50); i <= Math.floor(x1 / 50); i++) for (let j = Math.floor(y0 / 50); j <= Math.floor(y1 / 50); j++) {
				const k = i + ',' + j; if (!cells.has(k)) cells.set(k, []); cells.get(k).push(item);
			}
		},
		near(x, y) { return cells.get(key(x, y)) || []; },
	};
}
const segDist = (x, y, a, b) => { const dx = b[0] - a[0], dy = b[1] - a[1]; const u = Math.max(0, Math.min(1, ((x - a[0]) * dx + (y - a[1]) * dy) / Math.max(dx * dx + dy * dy, 1e-9))); return Math.hypot(a[0] + dx * u - x, a[1] + dy * u - y); };

// Ringen van een relatie: losse stukken aan elkaar
function rings(members, role) {
	const parts = members.filter(m => m.role === role && m.geometry).map(m => m.geometry.map(g => project(g.lat, g.lon)));
	const out = [], same = (a, b) => Math.hypot(a[0] - b[0], a[1] - b[1]) < 0.01;
	while (parts.length) {
		let ring = parts.shift();
		for (let grew = true; grew && !same(ring[0], ring[ring.length - 1]);) {
			grew = false;
			for (let i = 0; i < parts.length; i++) {
				const p = parts[i], end = ring[ring.length - 1];
				if (same(p[0], end)) ring = ring.concat(p.slice(1));
				else if (same(p[p.length - 1], end)) ring = ring.concat(p.slice(0, -1).reverse());
				else continue;
				parts.splice(i, 1); grew = true; break;
			}
		}
		if (ring.length >= 4) out.push(ring);
	}
	return out;
}

function main() {
	const [parkFile, roadFile] = process.argv.slice(2);
	if (!parkFile || !roadFile) { console.error('node parking.js <osm parkeren.json> <osm wegen.json>'); process.exit(1); }
	const G = loadGrids();
	const groundAt = (x, y) => { const v = []; for (const [dx, dy] of [[0, 0], [3, 0], [-3, 0], [0, 3], [0, -3]]) { const z = G.at(G.ground, x + dx, y + dy); if (z !== -32768) v.push(z); } v.sort((p, q) => p - q); return v.length ? v[v.length >> 1] : null; };
	const builtAt = (x, y) => { const g = G.at(G.ground, x, y), b = G.at(G.built, x, y); return g !== -32768 && b !== -32768 && b - g > 25; };   // > 2,5 m: iets van de map

	// wegen: hoe ver een auto er minstens vanaf staat (m, vanaf de middellijn)
	const CLEAR = { motorway: 9, trunk: 8, primary: 7, secondary: 6.5, tertiary: 5.5, unclassified: 5, residential: 5, living_street: 4.5, service: 4, footway: 1.5, cycleway: 2, path: 1.5, pedestrian: 2.5, track: 3 };
	const roads = grid();
	for (const e of JSON.parse(fs.readFileSync(roadFile, 'utf8')).elements) {
		const t = e.tags || {};
		if (e.type !== 'way' || !t.highway || !e.geometry || t.tunnel && t.tunnel !== 'no' || t.bridge && t.bridge !== 'no' || t.layer && +t.layer !== 0) continue;
		const clear = t.service === 'parking_aisle' ? 3.5 : CLEAR[t.highway];
		if (!clear) continue;
		const pts = e.geometry.map(g => project(g.lat, g.lon));
		for (let i = 0; i + 1 < pts.length; i++) roads.add({ a: pts[i], b: pts[i + 1], clear, aisle: t.service === 'parking_aisle' }, [pts[i], pts[i + 1]]);
	}
	const onRoad = (x, y) => roads.near(x, y).some(s => segDist(x, y, s.a, s.b) < s.clear);
	const roadDist = (x, y) => { let d = Infinity; for (const s of roads.near(x, y)) d = Math.min(d, segDist(x, y, s.a, s.b)); return d; };

	// gebouwen van Tools/Scenery (OSM) in een raster
	const houses = grid();
	for (const l of fs.readFileSync(path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_gebouwen.txt'), 'utf8').split('\n')) {
		const p = l.trim().split(' ');
		if (p.length < 6 || p[0].startsWith('#')) continue;
		const n = +p[4], pts = [];
		for (let k = 0; k < n; k++) pts.push([+p[5 + 2 * k] / 10, +p[6 + 2 * k] / 10]);
		if (Math.abs(pts[0][0]) > 9000 || Math.abs(pts[0][1]) > 9000) continue;
		houses.add(pts, pts);
	}
	const inHouse = (x, y) => houses.near(x, y).some(p => inside(p, x, y));

	// terreinen en ingetekende vakken
	const lots = [], skipped = [], spaces = [];
	const NO = new Set(['multi-storey', 'underground', 'rooftop']);
	for (const e of JSON.parse(fs.readFileSync(parkFile, 'utf8')).elements) {
		const t = e.tags || {};
		if (t.amenity === 'parking_space' && e.type === 'way' && e.geometry) {
			if (t.level && t.level !== '0' || t.layer && +t.layer !== 0 || t.indoor && t.indoor !== 'no' || t.covered === 'yes') continue;
			spaces.push({ id: e.id, pts: e.geometry.map(g => project(g.lat, g.lon)) });
			continue;
		}
		if (t.amenity !== 'parking') continue;
		const outer = e.type === 'way' && e.geometry ? [e.geometry.map(g => project(g.lat, g.lon))] : e.type === 'relation' ? rings(e.members, 'outer') : [];
		const holes = e.type === 'relation' ? rings(e.members, 'inner') : [];
		const off = NO.has(t.parking) || t.covered === 'yes' || t.building && t.building !== 'no' || t.layer && +t.layer > 0;
		for (const ring of outer) (off ? skipped : lots).push({ id: e.id, ring, holes, kind: t.parking || '-', spaces: 0 });
	}
	const inLot = (lot, x, y) => inside(lot.ring, x, y) && !lot.holes.some(h => inside(h, x, y));
	const lotGrid = grid(), skipGrid = grid();
	lots.forEach(l => lotGrid.add(l, l.ring));
	skipped.forEach(l => skipGrid.add(l, l.ring));

	const out = [], stats = { spaces: 0, spaceSkipped: 0, rows: 0, parallel: 0, lots: 0, onRoad: 0, built: 0, house: 0, overlap: 0 };
	const fillOf = id => 0.6 + 0.35 * random(id * 7 + 1)();
	// de auto's die er al staan (om de 5 m), om te zien of een nieuwe er niet half op staat (overlappende vakken in OSM)
	const placed = new Map(), cellKey = (x, y) => Math.floor(x / 5) + ',' + Math.floor(y / 5);
	const corners = (x, y, yaw) => {
		const a = yaw * Math.PI / 180, f = [Math.cos(a), Math.sin(a)], s = [-f[1], f[0]];
		return [[1, 1], [1, -1], [-1, 1], [-1, -1]].map(([i, j]) => [x + f[0] * 2.15 * i + s[0] * 0.88 * j, y + f[1] * 2.15 * i + s[1] * 0.88 * j]);
	};
	const apart = (A, B) => [A, B].some(P => [0, 1].some(k => {
		const ax = [P[2 - k][0] - P[0][0], P[2 - k][1] - P[0][1]];   // twee randen van de auto als assen
		const pa = A.map(p => p[0] * ax[0] + p[1] * ax[1]), pb = B.map(p => p[0] * ax[0] + p[1] * ax[1]);
		return Math.max(...pa) < Math.min(...pb) || Math.max(...pb) < Math.min(...pa);
	}));
	const add = (r, x, y, yaw) => {
		const z = groundAt(x, y);
		if (z === null) return false;
		if (builtAt(x, y)) { stats.built++; return false; }
		if (inHouse(x, y)) { stats.house++; return false; }
		const box = corners(x, y, yaw), cx = Math.floor(x / 5), cy = Math.floor(y / 5);
		for (let dx = -1; dx <= 1; dx++) for (let dy = -1; dy <= 1; dy++) {
			if ((placed.get((cx + dx) + ',' + (cy + dy)) || []).some(b => !apart(box, b))) { stats.overlap++; return false; }
		}
		const k = cellKey(x, y);
		if (!placed.has(k)) placed.set(k, []);
		placed.get(k).push(box);
		const kind = pick(r, KINDS), colour = pick(r, COLOURS);
		out.push(`car ${Math.round(x * 10)} ${Math.round(y * 10)} ${z} ${(((yaw + (r() - 0.5) * 4) % 360 + 360) % 360).toFixed(1)} ${kind} ${colour}`);
		return true;
	};

	// 1. de ingetekende vakken
	for (const s of spaces) {
		const p = s.pts.slice(0, s.pts.length - 1);
		if (p.length < 4) continue;
		const c = p.reduce((a, b) => [a[0] + b[0] / p.length, a[1] + b[1] / p.length], [0, 0]);
		if (skipGrid.near(c[0], c[1]).some(l => inLot(l, c[0], c[1]))) { stats.spaceSkipped++; continue; }
		const lot = lotGrid.near(c[0], c[1]).find(l => inLot(l, c[0], c[1]));
		if (lot) lot.spaces++;
		// lange kant = de richting van de auto
		let best = 0, dir = [1, 0];
		for (let i = 0; i < p.length; i++) { const a = p[i], b = p[(i + 1) % p.length], l = Math.hypot(b[0] - a[0], b[1] - a[1]); if (l > best) { best = l; dir = [(b[0] - a[0]) / l, (b[1] - a[1]) / l]; } }
		let short = Infinity;
		for (let i = 0; i < p.length; i++) { const a = p[i], b = p[(i + 1) % p.length]; short = Math.min(short, Math.hypot(b[0] - a[0], b[1] - a[1])); }
		if (best < 3.5 || best > 7.5 || short > 4.5) { stats.spaceSkipped++; continue; }
		const r = random(s.id);
		if (r() > (lot ? fillOf(lot.id) : 0.8)) continue;
		// neus van het rijpad af (meestal achteruit geparkeerd is minder: 85% vooruit erin)
		const front = [c[0] + dir[0] * 2, c[1] + dir[1] * 2], back = [c[0] - dir[0] * 2, c[1] - dir[1] * 2];
		const flip = roadDist(front[0], front[1]) < roadDist(back[0], back[1]);
		const yaw = Math.atan2(dir[1], dir[0]) * 180 / Math.PI + (flip !== (r() < 0.15) ? 180 : 0);
		if (add(r, c[0], c[1], yaw)) stats.spaces++;
	}

	// 2. terreinen zonder ingetekende vakken: rijen
	for (const lot of lots) {
		if (lot.spaces >= 4) continue;
		const p = lot.ring;
		// de richting van de randen (modulo 90 graden), gewogen naar lengte
		const hist = new Array(90).fill(0);
		for (let i = 0; i + 1 < p.length; i++) {
			const l = Math.hypot(p[i + 1][0] - p[i][0], p[i + 1][1] - p[i][1]);
			const a = ((Math.atan2(p[i + 1][1] - p[i][1], p[i + 1][0] - p[i][0]) * 180 / Math.PI) % 90 + 90) % 90;
			hist[Math.floor(a) % 90] += l;
		}
		let bestA = 0, bestW = -1;
		for (let a = 0; a < 90; a++) { let w = 0; for (let d = -2; d <= 2; d++) w += hist[(a + d + 90) % 90] * (3 - Math.abs(d)); if (w > bestW) { bestW = w; bestA = a + 0.5; } }
		let th = bestA * Math.PI / 180;
		const span = t => { let u0 = Infinity, u1 = -Infinity, v0 = Infinity, v1 = -Infinity; for (const q of p) { const u = q[0] * Math.cos(t) + q[1] * Math.sin(t), v = -q[0] * Math.sin(t) + q[1] * Math.cos(t); u0 = Math.min(u0, u); u1 = Math.max(u1, u); v0 = Math.min(v0, v); v1 = Math.max(v1, v); } return { u0, u1, v0, v1 }; };
		let S = span(th);
		if (S.v1 - S.v0 > S.u1 - S.u0) { th += Math.PI / 2; S = span(th); }   // rijen langs de lange kant
		const cs = Math.cos(th), sn = Math.sin(th);
		const toXY = (u, v) => [u * cs - v * sn, u * sn + v * cs];
		const fits = (u, v, hu, hv) => [[0, 0], [hu, hv], [hu, -hv], [-hu, hv], [-hu, -hv]].every(([du, dv]) => { const q = toXY(u + du, v + dv); return inLot(lot, q[0], q[1]); });
		const r = random(lot.id), fill = fillOf(lot.id);
		let cars = [];
		if (lot.kind === 'street_side' || lot.kind === 'lane' || S.v1 - S.v0 < 7) {
			// achter elkaar, om de 6 m, in het midden van de strook
			let bestList = [];
			for (let du = 0; du < 6; du += 1.5) {
				const list = [];
				for (let u = S.u0 + 3 + du; u < S.u1 - 2.5; u += 6) {
					for (let v = S.v0 + 1; v <= S.v1 - 1; v += 0.5) {
						if (fits(u, v, 2.2, 0.85) && !onRoad(...toXY(u, v))) { list.push([u, v, th * 180 / Math.PI + (r() < 0.5 ? 180 : 0)]); break; }
					}
				}
				if (list.length > bestList.length) bestList = list;
			}
			cars = bestList; stats.parallel += cars.length;
		} else {
			// vak, vak, rijpad: 16 m; het beste begin over de breedte en de lengte
			let bestList = [];
			for (let dv = 0; dv < 16; dv += 1) {
				for (const du of [0, 0.8, 1.6]) {
					const list = [];
					for (let v = S.v0 - 16 + dv; v < S.v1; v += 16) {
						for (const [vc, nose] of [[v + 2.5, 90], [v + 7.5, -90]]) {   // eerste rij: neus naar +v, tweede rij: naar -v (van het rijpad af)
							for (let u = S.u0 + 1.25 + du; u < S.u1 - 1; u += 2.5) {
								if (!fits(u, vc, 1.05, 2.3)) continue;
								const q = toXY(u, vc);
								if (onRoad(q[0], q[1])) continue;
								list.push([u, vc, th * 180 / Math.PI + nose]);
							}
						}
					}
					if (list.length > bestList.length) bestList = list;
				}
			}
			cars = bestList; stats.rows += cars.length;
		}
		stats.lots++;
		for (const [u, v, yaw] of cars) {
			if (r() > fill) continue;
			const q = toXY(u, v);
			add(r, q[0], q[1], r() < 0.15 ? yaw + 180 : yaw);
		}
	}

	const file = path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_parkeren.txt');
	fs.writeFileSync(file, '# Geparkeerde auto\'s rond Schiphol uit OpenStreetMap (ODbL, (c) OpenStreetMap-bijdragers), node Tools/Parking/parking.js\n' +
		'# car x y z yaw soort kleur (x, y, z in dm, X oost, Y zuid; yaw in graden; soort 0 auto, 1 klein, 2 SUV)\n' + out.join('\n') + '\n');
	console.log({ lots: lots.length, garages: skipped.length, mappedSpaces: spaces.length, ...stats, cars: out.length }, file);
}
main();
