// node build_bodies.js <map met .bin> [type]  ->  <type>_body.glb : het bestaande model met één verfvlak (PAINT) voor de atlas
const fs = require('fs'), path = require('path');
const { ATLAS, BODIES, around } = require('./bodies.js');
const { jets } = require('./engines.js');

function load(file) {
	const b = fs.readFileSync(file);
	let o = 0;
	const n = b.readInt32LE(o);
	o += 4;
	const S = [];
	for (let i = 0; i < n; i++) {
		const ln = b.readInt32LE(o), nv = b.readInt32LE(o + 4), nt = b.readInt32LE(o + 8);
		o += 12 + ln;
		const V = [];
		for (let k = 0; k < nv; k++) { const a = []; for (let q = 0; q < 8; q++) a.push(b.readFloatLE(o + q * 4)); o += 32; V.push(a); }
		const T = [];
		for (let k = 0; k < nt; k += 3) { T.push([b.readInt32LE(o), b.readInt32LE(o + 4), b.readInt32LE(o + 8)]); o += 12; }
		S.push({ i, V, T });
	}
	return S;
}
const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]], dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const unit = a => { const l = Math.hypot(...a) || 1; return a.map(v => v / l); };

// Gladde normalen per groep: hoeken op dezelfde plek met minder dan 40 graden verschil delen hun normaal
function smoothNormals(tris) {
	const map = new Map(), key = p => Math.round(p[0] * 10) + ',' + Math.round(p[1] * 10) + ',' + Math.round(p[2] * 10);
	for (const t of tris) {
		// de voorkant van een driehoek in Unreal: (P2 - P0) x (P1 - P0)
		t.n = cross(sub(t.p[2], t.p[0]), sub(t.p[1], t.p[0]));
		t.u = unit(t.n);
		for (const p of t.p) { const k = key(p); let a = map.get(k); if (!a) map.set(k, a = []); a.push(t); }
	}
	for (const t of tris) t.nor = t.p.map(p => { const s = [0, 0, 0]; for (const q of map.get(key(p))) if (dot(q.u, t.u) > 0.766) for (let k = 0; k < 3; k++) s[k] += q.n[k]; return unit(s); });
}

// Motor: alleen de buitenkant van de gondel krijgt verf (binnenkant = DUCT), en oude letters op de gondel verdwijnen onder de verf
function engineParts(tris) {
	const grid = [];
	for (let a = 0; a <= 4; a++) for (let b = 0; a + b <= 4; b++) grid.push([a / 4, b / 4, 1 - (a + b) / 4]);
	const points = t => grid.map(w => [0, 1, 2].map(k => t.m[0][k] * w[0] + t.m[1][k] * w[1] + t.m[2][k] * w[2]));
	for (const side of [1, -1]) {
		const E = tris.filter(t => t.kind === 'ENGINE' && t.c[1] * side > 0), D = tris.filter(t => t.kind === 'DECAL' && t.c[1] * side > 0);
		if (!E.length) continue;
		const box = new Map(), bin = x => Math.floor(x / 0.25);
		for (const t of E) for (const p of points(t)) { let q = box.get(bin(p[0])); if (!q) box.set(bin(p[0]), q = [1e9, -1e9, 1e9, -1e9]); q[0] = Math.min(q[0], p[1]); q[1] = Math.max(q[1], p[1]); q[2] = Math.min(q[2], p[2]); q[3] = Math.max(q[3], p[2]); }
		const polar = p => { const q = box.get(bin(p[0])); if (!q) return null; const y = p[1] - (q[0] + q[1]) / 2, z = p[2] - (q[2] + q[3]) / 2; return [bin(p[0]), Math.floor((Math.atan2(z, y) + Math.PI) / (2 * Math.PI) * 15.999), Math.hypot(y, z)]; };
		const outer = new Map();
		for (const t of E) for (const p of points(t)) { const q = polar(p), k = q[0] + ',' + q[1]; outer.set(k, Math.max(outer.get(k) || 0, q[2])); }
		const ratio = t => { const r = points(t).map(p => { const q = polar(p); return q ? q[2] / (outer.get(q[0] + ',' + q[1]) || q[2]) : 1; }); return r.reduce((a, b) => a + b, 0) / r.length; };
		for (const t of E) if (ratio(t) < 0.93) t.inner = true;
		for (const t of D) t.kind = polar(t.c) && ratio(t) > 0.9 ? 'ENGINE' : null;
		for (const t of E) if (t.inner) t.kind = 'DUCT';
	}
	for (const t of tris) if (t.kind === 'DECAL') t.kind = null;
}
// Fan: gedraaide bladen, spinner met witte krul. Maten in meters (x vanaf de neus), as langs de romp. Geeft driehoeken in het assenstelsel van het model
function fan(F, side, add) {
	const tri = (kind, a, b, c) => add(kind, [a, b, c]);
	const at = (x, r, a) => [x, side * F.y + r * Math.cos(a), F.z + r * Math.sin(a)];
	const N = 7;
	for (let k = 0; k < F.n; k++) {
		const A = 2 * Math.PI * k / F.n, rows = [];
		for (let i = 0; i <= N; i++) {
			const u = i / N, r = F.hub * 0.9 + (F.R - F.hub * 0.9) * u, tw = (0.5 + 0.75 * u), chord = F.depth * (1.25 + 0.5 * Math.sin(Math.PI * u)), half = chord * Math.sin(tw) / r / 2 * 1.05, dx = chord * Math.cos(tw) / 2, bow = 0.10 * Math.sin(u * 3.1) / F.n * 8 * 0.6;
			rows.push([at(F.x - dx, r, A - half + bow), at(F.x, r, A + bow * 1.1), at(F.x + dx, r, A + half + bow)]);
		}
		for (let i = 0; i < N; i++) for (let q = 0; q < 2; q++) { const [a, b, c, d] = [rows[i][q], rows[i][q + 1], rows[i + 1][q + 1], rows[i + 1][q]]; tri('FAN', a, b, c); tri('FAN', a, c, d); }
	}
	// schijf achter de bladen
	for (let k = 0; k < 48; k++) { const a = 2 * Math.PI * k / 48, c = 2 * Math.PI * (k + 1) / 48, x = F.x + F.depth * 0.75; tri('SPIN', at(x, 0, 0), at(x, F.R * 1.01, a), at(x, F.R * 1.01, c)); }
	// spinner: kogelvorm
	const prof = Array.from({ length: 9 }, (_, i) => { const u = i / 8; return [F.x + F.depth * 0.6 - F.spin * Math.pow(1 - u, 0.62) * 1.15, F.hub * Math.pow(u, 0.62)]; });
	for (let i = 0; i < 8; i++) for (let k = 0; k < 32; k++) { const a = 2 * Math.PI * k / 32, c = 2 * Math.PI * (k + 1) / 32; const [p, q, r, s] = [at(prof[i][0], prof[i][1], a), at(prof[i][0], prof[i][1], c), at(prof[i + 1][0], prof[i + 1][1], c), at(prof[i + 1][0], prof[i + 1][1], a)]; tri('SPIN', p, q, r); tri('SPIN', p, r, s); }
	// krul
	const on = u => { const i = Math.min(7, Math.floor(u * 8)), t = u * 8 - i; return [prof[i][0] + (prof[i + 1][0] - prof[i][0]) * t - 0.006, (prof[i][1] + (prof[i + 1][1] - prof[i][1]) * t) * 1.012]; };
	for (let i = 0; i < 16; i++) { const u0 = 0.12 + 0.7 * i / 16, u1 = 0.12 + 0.7 * (i + 1) / 16, A0 = i / 16 * 4.2, A1 = (i + 1) / 16 * 4.2, w = 0.1; const p = [at(...on(u0), A0), at(...on(u0 + w * (i / 16)), A0), at(...on(u1 + w * ((i + 1) / 16)), A1), at(...on(u1), A1)]; tri('SWIRL', p[0], p[1], p[2]); tri('SWIRL', p[0], p[2], p[3]); }
}
// Ronde inlaatrand (draaivorm)
function lip(P, side, add, only) {
	const S = 72, at = (x, r, a) => [x, side * P.y + r * Math.cos(a), P.z + r * Math.sin(a)];
	for (let i = 0; i + 1 < P.p.length; i++) for (let k = 0; k < S; k++) { const a = 2 * Math.PI * k / S, c = 2 * Math.PI * (k + 1) / S, kind = only || (P.p[i][0] > 21.65 && i > 5 ? 'DUCT' : 'LIP'); const [p, q, r, s] = [at(...P.p[i], a), at(...P.p[i], c), at(...P.p[i + 1], c), at(...P.p[i + 1], a)]; add(kind, [p, q, r]); add(kind, [p, r, s]); }
}

function build(name, B, binDir) {
	const roll = around(B);
	const S = load(path.join(binDir, B.bin + '.bin'));
	let nose = -1e9;
	for (const s of S) for (const v of s.V) nose = Math.max(nose, v[1]);
	const kinds = {}, count = {}, all = [];
	for (const s of S) {
		for (const t of s.T) {
			const v = t.map(k => s.V[k].slice());
			if (B.mirror) for (const q of v) { q[0] = -q[0]; q[3] = -q[3]; }
			if (B.mirror) v.reverse();
			const m = v.map(q => [(nose - q[1]) / 100, q[0] / 100, q[2] / 100]);
			const c = [0, 1, 2].map(k => (m[0][k] + m[1][k] + m[2][k]) / 3);
			all.push({ slot: s.i, v, m, c, kind: B.classify(s.i, c, m) });
		}
	}
	// zelfgemaakte onderdelen: meters terug naar het assenstelsel van Unreal (mine = al goed gericht, niet meer omdraaien)
	const own = (kind, m, mine) => {
		const p = m.map(q => [q[1] * 100 + (B.yc || 0) * 100, nose - q[0] * 100, q[2] * 100]);
		count[kind] = (count[kind] || 0) + 1;
		(kinds[kind] = kinds[kind] || []).push({ p, m, mine, nor: [[0, 0, 1], [0, 0, 1], [0, 0, 1]], uv: [[0, 0], [0, 0], [0, 0]], c: [0, 1, 2].map(k => (m[0][k] + m[1][k] + m[2][k]) / 3) });
	};
	// motoren: oude binnenkant weg, nieuwe inlaat, fan, spinner en uitlaat (engines.js)
	const jetLog = jets(all, B, own);
	engineParts(all);
	{
		for (const { slot, v, m, c, kind: k0 } of all) {
			const kind = k0 || 'S' + String(slot).padStart(2, '0');
			if (kind === 'DROP') continue;
			count[kind] = (count[kind] || 0) + 1;
			const tri = { p: v.map(q => q.slice(0, 3)), nor: v.map(q => unit(q.slice(3, 6))), uv: v.map(q => [q[6], q[7]]), m, c };
			if (kind === 'SKIN') {
				// naar buiten gericht, weg van de as van de romp
				const face = cross(sub(tri.p[2], tri.p[0]), sub(tri.p[1], tri.p[0]));
				const tail = Math.max(0, (c[0] - B.tailX) / (B.L - B.tailX));
				const out = [c[1] - (B.yc || 0), 0, c[2] - (B.zc + (B.tailZ - B.zc) * tail)];
				if (face[0] * out[0] + face[2] * out[2] < 0) for (const a of [tri.p, tri.nor, tri.uv, tri.m]) a.reverse();
			}
			if (['SKIN', 'FIN', 'ENGINE'].includes(kind)) {
				let left = c[1] > (B.yc || 0);
				if (kind === 'ENGINE') { const mid = (B.engine.yMin + B.engine.yMax) / 2; left = c[1] > 0 ? c[1] > mid : c[1] > -mid; }
				const r = kind === 'SKIN' ? { x0: 0, x1: B.L, z0: roll(B.zBot), z1: roll(B.zTop) } : kind === 'FIN' ? B.fin : B.engine;
				const R = ATLAS[kind + (left ? '_LEFT' : '_RIGHT')];
				tri.uv = tri.m.map(q => {
					let u = (q[0] - r.x0) / (r.x1 - r.x0), w = (r.z1 - (kind === 'SKIN' ? roll(q[2]) : q[2])) / (r.z1 - r.z0);
					if (!left) u = 1 - u;
					u = Math.min(Math.max(u, 0.0015), 0.9985);
					w = Math.min(Math.max(w, 0.004), 0.996);
					return [(R[0] + u * R[2]) / ATLAS.w, (R[1] + w * R[3]) / ATLAS.h];
				});
			}
			if (kind === 'TIP') tri.uv = tri.m.map(() => [(ATLAS.TIP[0] + ATLAS.TIP[2] / 2) / ATLAS.w, (ATLAS.TIP[1] + ATLAS.TIP[3] / 2) / ATLAS.h]);
			(kinds[kind] = kinds[kind] || []).push(tri);
		}
	}
	// zonder motoren uit engines.js: de oude losse fans en randen
	if (!B.jets) {
		for (const F of B.fans || []) for (const side of [1, -1]) fan(F, side, own);
		for (const P of B.lips || []) for (const side of [1, -1]) lip(P, side, own);
		for (const P of B.ducts || []) for (const side of [1, -1]) lip(P, side, own, 'DUCT');
	}
	// voorkant van de zelfgemaakte vlakken: naar voren (fan) of van de as af
	for (const k of ['FAN', 'SPIN', 'SWIRL', 'LIP', 'DUCT']) for (const t of (kinds[k] || []).filter(t => !t.mine)) { const f = cross(sub(t.p[2], t.p[0]), sub(t.p[1], t.p[0])); if (f[1] < 0) for (const a of [t.p, t.nor, t.uv, t.m]) a.reverse(); }
	for (const k of ['SKIN', 'FIN', 'ENGINE', 'TIP', 'FAN', 'SPIN', 'SWIRL', 'LIP', 'DUCT', 'CORE', 'PLUG']) if (kinds[k]) smoothNormals(kinds[k]);
	const groups = {};
	for (const [kind, tris] of Object.entries(kinds)) {
		const key = ['SKIN', 'FIN', 'ENGINE', 'TIP'].includes(kind) ? 'PAINT' : kind;
		const g = groups[key] = groups[key] || { pos: [], nor: [], uv: [], idx: [], map: new Map() };
		for (const t of tris) for (let k = 0; k < 3; k++) {
			const p = t.p[k], n = t.nor[k], u = t.uv[k];
			const id = [...p, ...n, ...u].map(x => x.toFixed(4)).join(',');
			let i = g.map.get(id);
			if (i === undefined) { i = g.pos.length / 3; g.map.set(id, i); g.pos.push(p[0] / 100, p[2] / 100, p[1] / 100); g.nor.push(n[0], n[2], n[1]); g.uv.push(u[0], u[1]); }
			g.idx.push(i);
		}
	}
	writeGlb(path.join(__dirname, name + '_body.glb'), groups);
	for (const l of jetLog) console.log('  motor', l);
	console.log(name, Object.entries(count).filter(([k]) => !/^S\d/.test(k)).map(([k, n]) => k + ' ' + n).join(', '), '| totaal', Object.values(count).reduce((a, b) => a + b, 0));
}

function writeGlb(file, groups) {
	const chunks = [], views = [], accessors = [], prims = [], materials = [];
	let size = 0;
	const add = (buf, target) => { while (size % 4) { chunks.push(Buffer.from([0])); size++; } views.push({ buffer: 0, byteOffset: size, byteLength: buf.length, target }); chunks.push(buf); size += buf.length; return views.length - 1; };
	for (const name of Object.keys(groups).sort()) {
		const g = groups[name], n = g.pos.length / 3, mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9];
		for (let k = 0; k < n; k++) for (let q = 0; q < 3; q++) { mn[q] = Math.min(mn[q], g.pos[k * 3 + q]); mx[q] = Math.max(mx[q], g.pos[k * 3 + q]); }
		const f = a => Buffer.from(new Float32Array(a).buffer);
		accessors.push({ bufferView: add(f(g.pos), 34962), componentType: 5126, count: n, type: 'VEC3', min: mn, max: mx }, { bufferView: add(f(g.nor), 34962), componentType: 5126, count: n, type: 'VEC3' }, { bufferView: add(f(g.uv), 34962), componentType: 5126, count: n, type: 'VEC2' }, { bufferView: add(Buffer.from(new Uint32Array(g.idx).buffer), 34963), componentType: 5125, count: g.idx.length, type: 'SCALAR' });
		materials.push({ name, pbrMetallicRoughness: { baseColorFactor: [0.8, 0.8, 0.8, 1], metallicFactor: 0, roughnessFactor: 0.35 }, doubleSided: true });
		const a = accessors.length;
		prims.push({ attributes: { POSITION: a - 4, NORMAL: a - 3, TEXCOORD_0: a - 2 }, indices: a - 1, material: materials.length - 1 });
	}
	const base = path.basename(file, '.glb');
	let j = Buffer.from(JSON.stringify({ asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, name: base }], meshes: [{ name: base, primitives: prims }], materials, accessors, bufferViews: views, buffers: [{ byteLength: size }] }));
	while (j.length % 4) j = Buffer.concat([j, Buffer.from(' ')]);
	const bin = Buffer.concat(chunks), head = Buffer.alloc(12), h1 = Buffer.alloc(8), h2 = Buffer.alloc(8);
	head.write('glTF', 0); head.writeUInt32LE(2, 4); head.writeUInt32LE(28 + j.length + bin.length, 8);
	h1.writeUInt32LE(j.length, 0); h1.write('JSON', 4); h2.writeUInt32LE(bin.length, 0); h2.writeUInt32LE(0x004E4942, 4);
	fs.writeFileSync(file, Buffer.concat([head, h1, j, h2, bin]));
}
for (const [name, B] of Object.entries(BODIES)) if (!process.argv[3] || process.argv[3] === name) build(name, B, process.argv[2]);
