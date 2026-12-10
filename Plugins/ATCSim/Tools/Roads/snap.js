// De wegen van OpenStreetMap op de weg van de map gelegd: OSM en het beeld van de map verschillen hier en daar 3 tot 10 m.
//   node snap.js   (na roads.js en de plaatjes van shots.js)  ->  past Data/OSM/EHAM_wegen.txt aan, en Saved/ATC/roads_snap.png
// Per wegpunt kijkt het 12 m naar links en rechts op het bovenaanzicht: grijs = weg, groen = gras. Het punt gaat naar het midden
// van de grijze strook (3 tot 16 m breed) die het dichtst bij ligt; bredere vlakken (platform, parkeerplaats) laten het staan.
// Die verschuiving wordt langs de weg gladgestreken, en is 0 op een kruising. Per weg een regel "grass <weg> <deel> <m>": welk
// deel er daarna nog op gras ligt, en het langste stuk gras achter elkaar (de editor laat een weg met meer dan de helft, of 30 m, weg).
// En "width <weg> <dm>": hoe breed de weg op het beeld is (200 = 20 m of breder), daar hangen de rijstroken van af. Twee keer draaien
// mag: een weg die al in het midden ligt, schuift niet meer.
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const Img = require('../Lines/png.js');
const ROOT = path.join(__dirname, '..', '..', '..', '..');
const FILE = path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_wegen.txt');
const SHOTS = path.join(ROOT, 'Saved', 'Screenshots', 'ATC');
const REACH = 12, STEP = 0.5, MIN_ROAD = 3, MAX_ROAD = 16, TAPER = 30;

function readPng(file) {
	const b = fs.readFileSync(file); let p = 8, w, h, ct; const idat = [];
	while (p < b.length) {
		const len = b.readUInt32BE(p), t = b.toString('ascii', p + 4, p + 8);
		if (t === 'IHDR') { w = b.readUInt32BE(p + 8); h = b.readUInt32BE(p + 12); ct = b[p + 17]; }
		if (t === 'IDAT') idat.push(b.slice(p + 8, p + 8 + len));
		p += 12 + len;
	}
	const raw = zlib.inflateSync(Buffer.concat(idat)), bpp = ct === 6 ? 4 : 3, st = w * bpp, d = Buffer.alloc(w * h * 3);
	let prev = Buffer.alloc(st);
	for (let y = 0; y < h; y++) {
		const ft = raw[y * (st + 1)], line = Buffer.from(raw.slice(y * (st + 1) + 1, (y + 1) * (st + 1)));
		for (let i = 0; i < st; i++) {
			const a = i >= bpp ? line[i - bpp] : 0, up = prev[i], c = i >= bpp ? prev[i - bpp] : 0; let v = line[i];
			if (ft === 1) v += a; else if (ft === 2) v += up; else if (ft === 3) v += (a + up) >> 1;
			else if (ft === 4) { const pp = a + up - c, pa = Math.abs(pp - a), pb = Math.abs(pp - up), pc = Math.abs(pp - c); v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? up : c); }
			line[i] = v & 255;
		}
		for (let x = 0; x < w; x++) for (let k = 0; k < 3; k++) d[(y * w + x) * 3 + k] = line[x * bpp + k];
		prev = line;
	}
	return { w, h, d };
}

// De plaatjes: per plaatje het midden en de hoogte (= halve breedte); een paar tegelijk in het geheugen
const tiles = fs.readFileSync(path.join(ROOT, 'Saved', 'ATC', 'road_tiles.txt'), 'utf8').trim().split('\n').map(l => {
	const [name, x, y, h] = l.split(' '); return { name, x: +x, y: +y, h: +h };
});
const loaded = new Map();
function image(tile) {
	if (!loaded.has(tile.name)) {
		if (loaded.size > 24) loaded.delete(loaded.keys().next().value);
		const file = path.join(SHOTS, tile.name + '.png');
		loaded.set(tile.name, fs.existsSync(file) ? readPng(file) : null);
	}
	return loaded.get(tile.name);
}
/** De kleur van het beeld op een plek (m), uit het plaatje met het midden het dichtstbij; null = geen beeld. */
function colourAt(x, y) {
	let best = null, bestD = Infinity;
	for (const t of tiles) {
		const dx = Math.abs(x - t.x), dy = Math.abs(y - t.y);
		if (dx < t.h - 2 && dy < t.h * 720 / 1280 - 2 && dx + dy < bestD) { best = t; bestD = dx + dy; }
	}
	const im = best && image(best);
	if (!im) return null;
	const s = im.w / (2 * best.h), X = Math.floor((x - best.x + best.h) * s), Y = Math.floor((y - best.y + best.h * im.h / im.w) * s);
	if (X < 0 || Y < 0 || X >= im.w || Y >= im.h) return null;
	const o = (Y * im.w + X) * 3;
	return [im.d[o], im.d[o + 1], im.d[o + 2]];
}
/** R = weg (grijs, ook de witte strepen), G = gras, O = iets anders (water, schaduw, gekleurd), U = geen beeld. */
function look(c) {
	if (!c) return 'U';
	const [r, g, b] = c, bright = (r + g + b) / 3, sat = Math.max(r, g, b) - Math.min(r, g, b);
	if (g >= r - 4 && g >= b + 30) return 'G';   // ook geelgroen en dof gras
	if (bright >= 45 && sat < 45 && b <= r + 12) return 'R';
	return 'O';
}

// Het wegenbestand
const lines = fs.readFileSync(FILE, 'utf8').split('\n').filter(l => l.trim() && !l.startsWith('grass ') && !l.startsWith('width '));
const nodes = {}, edges = [];
for (const l of lines) {
	const p = l.trim().split(' ');
	if (p[0] === 'node') nodes[p[1]] = { x: +p[2] / 10, y: +p[3] / 10, z: +p[4] / 10, edges: [] };
}
for (const l of lines) {
	const p = l.trim().split(' ');
	if (p[0] !== 'edge') continue;
	const n = +p[8], pts = [];
	for (let k = 0; k < n; k++) pts.push([+p[9 + 3 * k] / 10, +p[10 + 3 * k] / 10, +p[11 + 3 * k] / 10]);
	const e = { id: +p[1], a: p[2], b: p[3], head: p.slice(0, 8), tunnel: p[7] === '1', pts, before: pts.map(q => q.slice()) };
	edges[e.id] = e;
	nodes[e.a].edges.push(e.id); nodes[e.b].edges.push(e.id);
}
const rightAt = (pts, i) => {
	const a = pts[Math.max(i - 1, 0)], b = pts[Math.min(i + 1, pts.length - 1)], l = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
	return [-(b[1] - a[1]) / l, (b[0] - a[0]) / l];   // rechts van de rijrichting (x oost, y zuid)
};
const lengthAt = pts => { const d = [0]; for (let i = 1; i < pts.length; i++) d.push(d[i - 1] + Math.hypot(pts[i][0] - pts[i - 1][0], pts[i][1] - pts[i - 1][1])); return d; };

// Per punt: hoe ver opzij het midden van de weg op het beeld ligt
let moved = 0, total = 0;
const width = [];   // per weg: hoe breed hij op het beeld is (m, 20 = breder of op een platform), voor de rijstroken
for (const e of edges) {
	if (!e || e.tunnel) continue;
	const seen = [];
	const raw = e.pts.map((q, i) => {
		const r = rightAt(e.pts, i), n = Math.round(REACH / STEP);
		let k = [];
		for (let s = -n; s <= n; s++) k.push(look(colourAt(q[0] + r[0] * s * STEP, q[1] + r[1] * s * STEP)));
		k = k.map((v, i2) => { const w = [k[i2 - 1], v, k[i2 + 1]].filter(Boolean); const c = w.filter(x => x === 'R').length; return c * 2 > w.length ? 'R' : v === 'R' ? 'O' : v; });
		// de grijze stroken
		const runs = [];
		for (let s = 0; s < k.length; ) {
			if (k[s] !== 'R') { s++; continue; }
			let t = s; while (t + 1 < k.length && k[t + 1] === 'R') t++;
			runs.push({ lo: s, hi: t, mid: ((s + t) / 2 - n) * STEP, width: (t - s + 1) * STEP, open: s === 0 || t === k.length - 1 });
			s = t + 1;
		}
		const here = runs.find(u => u.lo <= n && u.hi >= n);
		if (here) { const fits = here.width <= MAX_ROAD && !here.open; seen.push(fits ? here.width : 20); return fits ? here.mid : 0; }
		const near = runs.filter(u => u.width >= MIN_ROAD && u.width <= MAX_ROAD && !u.open).sort((u, v) => Math.abs(u.mid) - Math.abs(v.mid))[0];
		if (near) seen.push(near.width);
		return near ? near.mid : 0;
	});
	if (seen.length >= 0.3 * e.pts.length) width[e.id] = seen.sort((a, b) => a - b)[seen.length >> 1];
	// gladstrijken: het midden van vijf, dan het gemiddelde van drie; niets op een kruising
	const med = raw.map((v, i) => { const w = raw.slice(Math.max(0, i - 2), i + 3).sort((a, b) => a - b); return w[w.length >> 1]; });
	const s = med.map((v, i) => (med[Math.max(i - 1, 0)] + v + med[Math.min(i + 1, med.length - 1)]) / 3);
	const d = lengthAt(e.pts), L = d[d.length - 1];
	for (let i = 0; i < s.length; i++) {
		if (nodes[e.a].edges.length >= 3) s[i] *= Math.min(d[i] / TAPER, 1);
		if (nodes[e.b].edges.length >= 3) s[i] *= Math.min((L - d[i]) / TAPER, 1);
		total++; if (Math.abs(s[i]) > 0.5) moved++;
	}
	e.pts = e.pts.map((q, i) => { const r = rightAt(e.before, i); return [q[0] + r[0] * s[i], q[1] + r[1] * s[i], q[2]]; });
}
// Een punt waar een of twee wegen samenkomen schuift mee; de tunnels volgen hun monden
for (const [id, node] of Object.entries(nodes)) {
	const ends = node.edges.map(i => edges[i]).filter(e => !e.tunnel).map(e => e.a === id ? e.pts[0] : e.pts[e.pts.length - 1]);
	node.was = [node.x, node.y];
	if (node.edges.length < 3 && ends.length > 0) { node.x = ends.reduce((a, q) => a + q[0], 0) / ends.length; node.y = ends.reduce((a, q) => a + q[1], 0) / ends.length; }
}
for (const e of edges) {
	if (!e) continue;
	if (e.tunnel) {
		const d = lengthAt(e.pts), L = d[d.length - 1] || 1, A = nodes[e.a], B = nodes[e.b];
		e.pts = e.pts.map((q, i) => { const f = d[i] / L; return [q[0] + (A.x - A.was[0]) * (1 - f) + (B.x - B.was[0]) * f, q[1] + (A.y - A.was[1]) * (1 - f) + (B.y - B.was[1]) * f, q[2]]; });
	}
	e.pts[0] = [nodes[e.a].x, nodes[e.a].y, e.pts[0][2]];
	e.pts[e.pts.length - 1] = [nodes[e.b].x, nodes[e.b].y, e.pts[e.pts.length - 1][2]];
}
// Hoeveel van elke weg nog op gras ligt, om de 2 m: welk deel, en het langste stuk achter elkaar (m)
const grass = [], grassRun = [];
for (const e of edges) {
	if (!e) continue;
	grass[e.id] = 0; grassRun[e.id] = 0;
	if (e.tunnel) continue;
	let g = 0, all = 0, run = 0;
	for (let i = 0; i + 1 < e.pts.length; i++) {
		const a = e.pts[i], b = e.pts[i + 1], l = Math.hypot(b[0] - a[0], b[1] - a[1]);
		if (l < 0.01) continue;
		const r = [-(b[1] - a[1]) / l, (b[0] - a[0]) / l];
		for (let s = 0; s < l; s += 2) {
			const q = [a[0] + (b[0] - a[0]) * s / l, a[1] + (b[1] - a[1]) * s / l];
			// gras als de weg daar niet minstens zo'n 2,5 m breed te zien is (een dun bleek spoortje in het gras telt niet)
			const k = [-1.5, -0.75, 0, 0.75, 1.5].map(o => look(colourAt(q[0] + r[0] * o, q[1] + r[1] * o)));
			all++;
			if (k.filter(v => v === 'G').length >= 2) { g++; run += 2; grassRun[e.id] = Math.max(grassRun[e.id], run); }
			else run = 0;
		}
	}
	grass[e.id] = all ? g / all : 0;
}
const offRoad = i => grass[i] > 0.5 || grassRun[i] > 30;

// Wegschrijven (decimeters, zoals roads.js)
const out = [];
for (const l of lines) {
	const p = l.trim().split(' ');
	if (p[0] === 'node') { const n = nodes[p[1]]; out.push(`node ${p[1]} ${Math.round(n.x * 10)} ${Math.round(n.y * 10)} ${p[4]}`); }
	else if (p[0] === 'edge') { const e = edges[+p[1]]; out.push(e.head.join(' ') + ' ' + e.pts.length + ' ' + e.pts.map(q => `${Math.round(q[0] * 10)} ${Math.round(q[1] * 10)} ${Math.round(q[2] * 10)}`).join(' ')); }
	else out.push(l.trim());
}
edges.forEach((e, i) => { if (e && grass[i] > 0) out.push(`grass ${i} ${grass[i].toFixed(2)} ${Math.round(grassRun[i])}`); });
edges.forEach((e, i) => { if (e && width[i]) out.push(`width ${i} ${Math.round(width[i] * 10)}`); });
fs.writeFileSync(FILE, out.join('\n') + '\n');
const onGrass = edges.filter(e => e && offRoad(e.id)).length;
console.log(`${moved} van ${total} punten verschoven naar het midden van de weg; ${onGrass} wegen liggen op gras (meer dan de helft, of een stuk van 30 m)`);

// Een plaatje om te checken: voor (rood) en na (blauw) over het bovenaanzicht van het vliegveld, als dat er is
const over = path.join(SHOTS, 'tv_apt.png');
if (fs.existsSync(over)) {
	const im = readPng(over), X = -1500, Y = -300, H = 4600;
	const o = new Img(X - H, Y - H * im.h / im.w, X + H, Y + H * im.h / im.w, im.w);
	for (let i = 0; i < im.d.length; i++) o.d[i] = Math.round(im.d[i] * 0.55);
	for (const e of edges) {
		if (!e) continue;
		for (let i = 0; i + 1 < e.pts.length; i++) {
			o.line(e.before[i][0], e.before[i][1], e.before[i + 1][0], e.before[i + 1][1], [255, 60, 60], 1);
			o.line(e.pts[i][0], e.pts[i][1], e.pts[i + 1][0], e.pts[i + 1][1], offRoad(e.id) ? [255, 200, 0] : [0, 220, 255], 1);
		}
	}
	o.save(path.join(ROOT, 'Saved', 'ATC', 'roads_snap.png'));
}
