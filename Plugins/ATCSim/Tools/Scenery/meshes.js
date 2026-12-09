// De gebouwen (Data/OSM/EHAM_gebouwen.txt) als 3D-blokken, per vak van 1 km een glb in Saved/ATC/Scenery.
//   node meshes.js
// Muren met ramen (het materiaal tekent ze: UV = meter langs de muur en omhoog, alpha van de kleur = soort gevel), platte daken,
// huizen met een puntdak. Daarna import_scenery.py in de editor.
const fs = require('fs'), path = require('path');
const ROOT = path.join(__dirname, '..', '..', '..', '..');
const OUT = path.join(ROOT, 'Saved', 'ATC', 'Scenery');
const TILE = 1000;

// gevelsoort in de alpha (M_Scenery): 0 effen, 0.2 golfplaat, 0.4 huis, 0.6 flat, 0.8 kantoorglas, 1 kas
const FACADE = { plain: 0, ribs: 0.2, house: 0.4, flat: 0.6, office: 0.8, glass: 1 };
const PAL = {
	house: { wall: [[146, 74, 54], [128, 62, 46], [160, 96, 70], [176, 132, 96], [110, 58, 48], [150, 84, 60]], roof: [[105, 52, 40], [78, 72, 72], [60, 58, 60], [124, 64, 46], [88, 60, 52]], facade: 'house' },
	apartments: { wall: [[176, 170, 160], [150, 90, 70], [196, 190, 178], [132, 120, 110], [170, 110, 80], [120, 72, 56]], roof: [[90, 90, 92], [70, 70, 72], [110, 108, 104]], facade: 'flat' },
	office: { wall: [[150, 160, 170], [120, 130, 140], [180, 180, 175], [96, 110, 124]], roof: [[96, 96, 98], [120, 120, 118]], facade: 'office' },
	hotel: { wall: [[190, 185, 175], [140, 150, 160], [170, 160, 150]], roof: [[96, 96, 98]], facade: 'office' },
	industrial: { wall: [[184, 186, 188], [120, 134, 150], [205, 205, 200], [100, 116, 104], [150, 150, 150], [70, 92, 120]], roof: [[150, 150, 152], [130, 130, 132], [165, 165, 160]], facade: 'ribs' },
	warehouse: { wall: [[196, 196, 192], [130, 140, 150], [176, 172, 160], [90, 104, 92], [210, 208, 200]], roof: [[150, 150, 152], [140, 140, 140]], facade: 'ribs' },
	commercial: { wall: [[170, 165, 155], [150, 140, 130], [190, 185, 175], [140, 96, 76]], roof: [[100, 100, 100], [120, 118, 114]], facade: 'flat' },
	greenhouse: { wall: [[196, 210, 210], [186, 204, 206]], roof: [[200, 214, 214]], facade: 'glass' },
	public: { wall: [[160, 100, 75], [175, 170, 160], [140, 80, 62]], roof: [[90, 90, 92], [100, 60, 48]], facade: 'flat' },
	other: { wall: [[150, 140, 130], [130, 110, 100], [170, 160, 150], [140, 80, 60]], roof: [[90, 90, 92], [110, 70, 56]], facade: 'ribs' },
};
const lin = c => { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); };
const pick = (list, id, salt) => list[((id * 2654435761 + salt * 40503) >>> 0) % list.length];

// ---- driehoeken in een veelhoek (oren knippen) ---------------------------------------------------------------------------
function earClip(p) {
	const n = p.length; if (n < 3) return [];
	let a = 0; for (let i = 0; i < n; i++) { const q = p[(i + 1) % n]; a += p[i][0] * q[1] - q[0] * p[i][1]; }
	const idx = []; for (let i = 0; i < n; i++) idx.push(i);
	if (a < 0) idx.reverse();   // linksom
	const tris = [];
	const cross = (o, b, c) => (b[0] - o[0]) * (c[1] - o[1]) - (b[1] - o[1]) * (c[0] - o[0]);
	const inTri = (pt, a2, b2, c2) => cross(a2, b2, pt) >= 0 && cross(b2, c2, pt) >= 0 && cross(c2, a2, pt) >= 0;
	let guard = 0;
	while (idx.length > 3 && guard++ < 10000) {
		let cut = false;
		for (let i = 0; i < idx.length; i++) {
			const i0 = idx[(i - 1 + idx.length) % idx.length], i1 = idx[i], i2 = idx[(i + 1) % idx.length];
			if (cross(p[i0], p[i1], p[i2]) <= 1e-9) continue;
			let ok = true;
			for (const j of idx) { if (j === i0 || j === i1 || j === i2) continue; if (inTri(p[j], p[i0], p[i1], p[i2])) { ok = false; break; } }
			if (!ok) continue;
			tris.push([i0, i1, i2]); idx.splice(i, 1); cut = true; break;
		}
		if (!cut) break;   // kapotte veelhoek: de rest als waaier
	}
	if (idx.length >= 3) for (let k = 1; k + 1 < idx.length; k++) tris.push([idx[0], idx[k], idx[k + 1]]);
	return tris;
}

// ---- een vak: hoekpunten (meter, UE: X oost, Y zuid, Z omhoog) -----------------------------------------------------------
class Mesh {
	constructor() { this.P = []; this.N = []; this.C = []; this.U = []; this.I = []; }
	// een vlak driehoek of vierhoek met normaal n; uv per punt; voorkant naar n
	face(pts, n, uv, col) {
		const base = this.P.length / 3;
		for (let k = 0; k < pts.length; k++) { this.P.push(...pts[k]); this.N.push(...n); this.C.push(...col); this.U.push(...uv[k]); }
		for (let k = 1; k + 1 < pts.length; k++) this.tri(base, base + k, base + k + 1, n);
	}
	tri(a, b, c, n) {
		// glTF wil linksom van voren gezien, in zijn eigen assen (x, z, y): kijk naar de normaal daar.
		// Unreal leest glTF als (X, Z, Y) (GLTFCore ConversionUtilities.h) en draait de volgorde zelf om.
		const g = i => [this.P[i * 3], this.P[i * 3 + 2], this.P[i * 3 + 1]];
		const A = g(a), B = g(b), C = g(c), gn = [n[0], n[2], n[1]];
		const u = [B[0] - A[0], B[1] - A[1], B[2] - A[2]], v = [C[0] - A[0], C[1] - A[1], C[2] - A[2]];
		const cr = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]];
		if (cr[0] * gn[0] + cr[1] * gn[1] + cr[2] * gn[2] < 0) this.I.push(a, c, b); else this.I.push(a, b, c);
	}
}

function building(m, b, ox, oy) {
	const pal = PAL[b.kind] || PAL.other;
	// huizen in dezelfde rij of buurt (vak van 35 m) krijgen dezelfde kleuren, met een klein verschil per huis
	const cx = b.pts.reduce((t, v) => t + v[0], 0) / b.pts.length, cy = b.pts.reduce((t, v) => t + v[1], 0) / b.pts.length;
	const group = b.kind === 'house' ? (Math.floor(cx / 35) * 7919 + Math.floor(cy / 35) * 104729) >>> 0 : b.id;
	const jitter = b.kind === 'house' ? 0.94 + (((b.id * 2654435761) >>> 0) % 1000) / 1000 * 0.12 : 1;
	const wc = pick(pal.wall, group, 1).map(v => Math.min(255, v * jitter)), rc = pick(pal.roof, group, 2).map(v => Math.min(255, v * jitter));
	const facade = b.kind === 'commercial' && b.h < 8 ? 'ribs' : pal.facade;
	const wallCol = [lin(wc[0]), lin(wc[1]), lin(wc[2]), FACADE[facade]];
	const roofCol = [lin(rc[0]), lin(rc[1]), lin(rc[2]), b.kind === 'greenhouse' ? FACADE.glass : FACADE.plain];
	const p = b.pts.map(v => [v[0] - ox, v[1] - oy]);
	const z0 = b.ground - 1.0, zg = b.ground;
	let a = 0; for (let i = 0; i < p.length; i++) { const q = p[(i + 1) % p.length]; a += p[i][0] * q[1] - q[0] * p[i][1]; }
	const sgn = a > 0 ? 1 : -1;   // naar buiten: in deze assen is (dy, -dx) buiten als de oppervlakte positief is
	const outward = (i) => { const q = p[(i + 1) % p.length]; const dx = q[0] - p[i][0], dy = q[1] - p[i][1], l = Math.hypot(dx, dy) || 1; return [sgn * dy / l, -sgn * dx / l, 0]; };

	// puntdak: rechthoekige huizen
	let gable = null;
	if (b.kind === 'house' && p.length === 4 && Math.abs(a) / 2 < 260) {
		const e = [0, 1, 2, 3].map(i => { const q = p[(i + 1) % 4]; return [q[0] - p[i][0], q[1] - p[i][1]]; });
		const len = e.map(v => Math.hypot(v[0], v[1]));
		const dot01 = Math.abs(e[0][0] * e[1][0] + e[0][1] * e[1][1]) / (len[0] * len[1]);
		const dot12 = Math.abs(e[1][0] * e[2][0] + e[1][1] * e[2][1]) / (len[1] * len[2]);
		if (dot01 < 0.17 && dot12 < 0.17) {
			const short = (len[0] + len[2]) < (len[1] + len[3]) ? 0 : 1;   // de korte zijden: 0/2 of 1/3
			const aspect = Math.max(len[0] + len[2], len[1] + len[3]) / Math.min(len[0] + len[2], len[1] + len[3]);
			// rijtjeshuis (smal en diep): de nok evenwijdig aan de straat (de korte zijde); vrijstaand: langs de lange zijde
			const eaveEdges = aspect > 1.4 ? short : 1 - short;
			const span = (len[1 - eaveEdges] + len[3 - eaveEdges]) / 2;
			const rise = Math.min(span / 2, 5);
			const eave = Math.max(2.8, b.h - rise);
			gable = { eaveEdges, eave, ridge: eave + rise };
		}
	}
	const top = gable ? gable.eave : b.h;

	// muren: u = meter langs de muur, doorlopend rond het gebouw, met een eigen begin per gebouw (dan staan de ramen niet overal gelijk)
	let run = (((b.id * 2654435761) >>> 0) % 997) / 997 * 40;
	for (let i = 0; i < p.length; i++) {
		const q = p[(i + 1) % p.length], n = outward(i), l = Math.hypot(q[0] - p[i][0], q[1] - p[i][1]);
		m.face([[p[i][0], p[i][1], z0], [q[0], q[1], z0], [q[0], q[1], zg + top], [p[i][0], p[i][1], zg + top]], n,
			[[run, -1], [run + l, -1], [run + l, top], [run, top]], wallCol);
		run += l;
	}
	if (!gable) {
		const tris = earClip(p);
		const base = m.P.length / 3;
		for (const v of p) { m.P.push(v[0], v[1], zg + b.h); m.N.push(0, 0, 1); m.C.push(...roofCol); m.U.push(v[0], v[1]); }
		for (const t of tris) m.tri(base + t[0], base + t[1], base + t[2], [0, 0, 1]);
		return;
	}
	// puntdak: twee schuine vlakken boven de dakgoot-zijden, driehoeken op de twee andere muren
	const E = gable.eaveEdges;           // zijden E en E+2 zijn de goten
	const c = i => p[i % 4];
	const mid = (u, v) => [(u[0] + v[0]) / 2, (u[1] + v[1]) / 2];
	// de nok loopt van het midden van zijde E+1 naar het midden van zijde E+3
	const r0 = mid(c(E + 1), c(E + 2)), r1 = mid(c(E + 3), c(E + 4));
	const zt = zg + gable.eave, zr = zg + gable.ridge;
	for (const side of [E, E + 2]) {
		const a0 = c(side), a1 = c(side + 1);
		// de nokpunten aan deze kant: bij a1 hoort het nokpunt op zijde side+1
		const n1 = side === E ? r0 : r1, n0 = side === E ? r1 : r0;
		const on = outward(side % 4), slope = [on[0] * (zr - zt), on[1] * (zr - zt), Math.hypot(...mid(a0, a1).map((v, k) => v - mid(n0, n1)[k]))];
		const sl = Math.hypot(...slope) || 1, n = slope.map(v => v / sl);
		m.face([[a0[0], a0[1], zt], [a1[0], a1[1], zt], [n1[0], n1[1], zr], [n0[0], n0[1], zr]], n,
			[[0, 0], [Math.hypot(a1[0] - a0[0], a1[1] - a0[1]), 0], [Math.hypot(n1[0] - a0[0], n1[1] - a0[1]) * Math.cos(Math.atan2(n1[1] - a0[1], n1[0] - a0[0]) - Math.atan2(a1[1] - a0[1], a1[0] - a0[0])), sl], [0, sl]], roofCol);
	}
	for (const side of [E + 1, E + 3]) {
		const a0 = c(side), a1 = c(side + 1), n = outward(side % 4), l = Math.hypot(a1[0] - a0[0], a1[1] - a0[1]);
		const r = side === E + 1 ? r0 : r1;
		m.face([[a0[0], a0[1], zt], [a1[0], a1[1], zt], [r[0], r[1], zr]], n, [[run, gable.eave], [run + l, gable.eave], [run + l / 2, gable.ridge]], wallCol);
		run += l;
	}
}

function writeGlb(file, m) {
	const n = m.P.length / 3, P = new Float32Array(n * 3), N = new Float32Array(n * 3);
	for (let v = 0; v < n; v++) { P[v * 3] = m.P[v * 3]; P[v * 3 + 1] = m.P[v * 3 + 2]; P[v * 3 + 2] = m.P[v * 3 + 1]; N[v * 3] = m.N[v * 3]; N[v * 3 + 1] = m.N[v * 3 + 2]; N[v * 3 + 2] = m.N[v * 3 + 1]; }
	const chunks = [], views = []; let size = 0;
	const add = (buf, target) => { while (size % 4) { chunks.push(Buffer.from([0])); size++; } views.push({ buffer: 0, byteOffset: size, byteLength: buf.length, target }); chunks.push(buf); size += buf.length; return views.length - 1; };
	const mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9]; for (let k = 0; k < P.length; k++) { mn[k % 3] = Math.min(mn[k % 3], P[k]); mx[k % 3] = Math.max(mx[k % 3], P[k]); }
	const accessors = [
		{ bufferView: add(Buffer.from(P.buffer), 34962), componentType: 5126, count: n, type: 'VEC3', min: mn, max: mx },
		{ bufferView: add(Buffer.from(N.buffer), 34962), componentType: 5126, count: n, type: 'VEC3' },
		{ bufferView: add(Buffer.from(new Float32Array(m.C).buffer), 34962), componentType: 5126, count: n, type: 'VEC4' },
		{ bufferView: add(Buffer.from(new Float32Array(m.U).buffer), 34962), componentType: 5126, count: n, type: 'VEC2' },
		{ bufferView: add(Buffer.from(new Uint32Array(m.I).buffer), 34963), componentType: 5125, count: m.I.length, type: 'SCALAR' }];
	const name = path.basename(file, '.glb');
	const gltf = { asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, name }], materials: [{ name: 'Scenery', pbrMetallicRoughness: { baseColorFactor: [1, 1, 1, 1], metallicFactor: 0, roughnessFactor: 0.8 } }],
		meshes: [{ name, primitives: [{ attributes: { POSITION: 0, NORMAL: 1, COLOR_0: 2, TEXCOORD_0: 3 }, indices: 4, material: 0 }] }], accessors, bufferViews: views, buffers: [{ byteLength: size }] };
	let j = Buffer.from(JSON.stringify(gltf)); while (j.length % 4) j = Buffer.concat([j, Buffer.from(' ')]);
	const bin = Buffer.concat(chunks), head = Buffer.alloc(12), h1 = Buffer.alloc(8), h2 = Buffer.alloc(8);
	head.write('glTF', 0); head.writeUInt32LE(2, 4); head.writeUInt32LE(28 + j.length + bin.length, 8); h1.writeUInt32LE(j.length, 0); h1.write('JSON', 4); h2.writeUInt32LE(bin.length, 0); h2.writeUInt32LE(0x004E4942, 4);
	fs.writeFileSync(file, Buffer.concat([head, h1, j, h2, bin]));
}

if (require.main === module) {
	const tiles = new Map();
	for (const l of fs.readFileSync(path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_gebouwen.txt'), 'utf8').split(String.fromCharCode(10))) {
		if (!l || l[0] === '#') continue;
		const s = l.trim().split(' '), n = +s[4], pts = [];
		for (let k = 0; k < n; k++) pts.push([+s[5 + 2 * k] / 10, +s[6 + 2 * k] / 10]);
		const b = { id: +s[0], kind: s[1], h: +s[2] / 10, ground: +s[3] / 10, pts };
		const cx = pts.reduce((t, v) => t + v[0], 0) / n, cy = pts.reduce((t, v) => t + v[1], 0) / n;
		const key = Math.floor(cx / TILE) + ',' + Math.floor(cy / TILE);
		if (!tiles.has(key)) tiles.set(key, []);
		tiles.get(key).push(b);
	}
	fs.mkdirSync(OUT, { recursive: true });
	for (const f of fs.readdirSync(OUT)) if (f.endsWith('.glb')) fs.unlinkSync(path.join(OUT, f));
	const list = []; let tris = 0, verts = 0;
	for (const [key, list2] of tiles) {
		const [i, j] = key.split(',').map(Number), ox = (i + 0.5) * TILE, oy = (j + 0.5) * TILE;
		const m = new Mesh();
		for (const b of list2) building(m, b, ox, oy);
		const name = `SM_Scn_${i + 50}_${j + 50}`;   // geen min-tekens in de naam
		writeGlb(path.join(OUT, name + '.glb'), m);
		list.push(`${name} ${ox} ${oy} ${list2.length} ${m.I.length / 3}`);
		tris += m.I.length / 3; verts += m.P.length / 3;
	}
	fs.writeFileSync(path.join(OUT, 'tiles.txt'), '# naam midden_x midden_y (m) gebouwen driehoeken\n' + list.join('\n') + '\n');
	console.log(tiles.size, 'vakken,', tris, 'driehoeken,', verts, 'hoekpunten in', OUT);
}
module.exports = { Mesh, building, writeGlb, earClip };
