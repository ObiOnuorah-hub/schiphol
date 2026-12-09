// node pigeon.js  ->  Pigeon_Body.glb, Pigeon_Head.glb, Pigeon_Eye.glb, Pigeon_Lid.glb, Pigeon_Wing.glb: de duif van de towercamera
// (ACameraPigeon), op ware grootte. Daarna import_pigeon.py.
// Gemaakt als gladde vormen die in elkaar overlopen (afstandsvelden van ellipsoïdes, "smooth union"), daar een net van driehoeken
// over (surface nets) en een kleur per hoekpunt: grijs lijf, groen-paarse nek, twee zwarte vleugelstrepen, donkere staartband.
// x = vooruit (naar de lens), y = links, z = omhoog, in cm; oorsprong: lijf = tussen de voeten, kop = waar de nek erin gaat,
// oog = midden van het oog (kijkt naar links-voor), vleugel = schouder (spanwijdte naar links). Rechts = gespiegeld in Unreal.
const fs = require('fs'), path = require('path');

// ---- vormen -------------------------------------------------------------------------------------------------------------
const rad = d => d * Math.PI / 180;
// ellipsoïde met middelpunt c, stralen r, gedraaid: pitch (neus omhoog +) en yaw (naar links +); benaderde afstand (iq)
function ellipsoid(c, r, pitch = 0, yaw = 0) {
	const cp = Math.cos(rad(pitch)), sp = Math.sin(rad(pitch)), cy = Math.cos(rad(yaw)), sy = Math.sin(rad(yaw));
	return p => {
		let x = p[0] - c[0], y = p[1] - c[1], z = p[2] - c[2];
		[x, y] = [x * cy + y * sy, -x * sy + y * cy];          // terugdraaien: yaw
		[x, z] = [x * cp + z * sp, -x * sp + z * cp];          // pitch
		const k0 = Math.hypot(x / r[0], y / r[1], z / r[2]), k1 = Math.hypot(x / (r[0] * r[0]), y / (r[1] * r[1]), z / (r[2] * r[2]));
		return k1 > 1e-9 ? k0 * (k0 - 1) / k1 : -Math.min(...r);
	};
}
// staafje van a naar b met straal r
function capsule(a, b, r) {
	const ab = [b[0] - a[0], b[1] - a[1], b[2] - a[2]], l2 = ab[0] ** 2 + ab[1] ** 2 + ab[2] ** 2;
	return p => {
		const t = Math.max(0, Math.min(1, ((p[0] - a[0]) * ab[0] + (p[1] - a[1]) * ab[1] + (p[2] - a[2]) * ab[2]) / l2));
		return Math.hypot(p[0] - a[0] - ab[0] * t, p[1] - a[1] - ab[1] * t, p[2] - a[2] - ab[2] * t) - r;
	};
}
const smin = (a, b, k) => { if (k <= 0) return Math.min(a, b); const h = Math.max(k - Math.abs(a - b), 0) / k; return Math.min(a, b) - h * h * k / 4; };

// Een model: onderdelen { d: afstand, k: hoe zacht het aansluit, color: p => [r, g, b] (sRGB 0-255) }
function field(parts) {
	return p => { let d = 1e9; for (const part of parts) d = smin(d, part.d(p), part.k); return d; };
}
function colorAt(parts, p) {
	// kleur van de onderdelen die het dichtst bij zijn, zacht gemengd
	let ws = 0; const c = [0, 0, 0]; let best = 1e9;
	const ds = parts.map(part => part.d(p)); for (const d of ds) best = Math.min(best, d);
	parts.forEach((part, i) => { const w = Math.exp(-(ds[i] - best) / 0.35); const col = part.color(p); ws += w; for (let k = 0; k < 3; k++) c[k] += w * col[k]; });
	return c.map(v => v / ws);
}

// ---- surface nets ----------------------------------------------------------------------------------------------------------
function mesh(parts, min, max, step) {
	const f = field(parts), n = [0, 1, 2].map(a => Math.ceil((max[a] - min[a]) / step) + 1);
	const at = (i, j, k) => [min[0] + i * step, min[1] + j * step, min[2] + k * step];
	const val = new Float64Array(n[0] * n[1] * n[2]), id = (i, j, k) => (k * n[1] + j) * n[0] + i;
	for (let k = 0; k < n[2]; k++) for (let j = 0; j < n[1]; j++) for (let i = 0; i < n[0]; i++) val[id(i, j, k)] = f(at(i, j, k));
	const grad = p => { const e = step * 0.25; return [0, 1, 2].map(a => { const q = p.slice(), r = p.slice(); q[a] += e; r[a] -= e; return (f(q) - f(r)) / (2 * e); }); };
	const norm = v => { const l = Math.hypot(...v) || 1; return v.map(x => x / l); };
	// een hoekpunt per cel waar de rand doorheen gaat: gemiddelde van de randkruisingen, dan op het oppervlak getrokken
	const cellVert = new Map(), pos = [], nor = [], col = [];
	const corners = [[0, 0, 0], [1, 0, 0], [0, 1, 0], [1, 1, 0], [0, 0, 1], [1, 0, 1], [0, 1, 1], [1, 1, 1]];
	const edges = [[0, 1], [2, 3], [4, 5], [6, 7], [0, 2], [1, 3], [4, 6], [5, 7], [0, 4], [1, 5], [2, 6], [3, 7]];
	for (let k = 0; k < n[2] - 1; k++) for (let j = 0; j < n[1] - 1; j++) for (let i = 0; i < n[0] - 1; i++) {
		const v = corners.map(c => val[id(i + c[0], j + c[1], k + c[2])]);
		if (v.every(x => x > 0) || v.every(x => x <= 0)) continue;
		const sum = [0, 0, 0]; let cnt = 0;
		for (const [a, b] of edges) {
			if ((v[a] > 0) === (v[b] > 0)) continue;
			const t = v[a] / (v[a] - v[b]), pa = at(i + corners[a][0], j + corners[a][1], k + corners[a][2]), pb = at(i + corners[b][0], j + corners[b][1], k + corners[b][2]);
			for (let c = 0; c < 3; c++) sum[c] += pa[c] + (pb[c] - pa[c]) * t; cnt++;
		}
		let p = sum.map(s => s / cnt);
		for (let it = 0; it < 3; it++) { const g = grad(p), g2 = g[0] ** 2 + g[1] ** 2 + g[2] ** 2, d = f(p); if (g2 < 1e-9) break; p = p.map((x, c) => x - d * g[c] / g2); }
		cellVert.set(id(i, j, k), pos.length / 3);
		pos.push(...p); nor.push(...norm(grad(p))); col.push(...colorAt(parts, p));
	}
	// een vierhoek per rooster-rand die de rand kruist, tussen de vier cellen eromheen
	const idx = [];
	const quad = (a, b, c, d, outward) => {
		const P = q => pos.slice(q * 3, q * 3 + 3), A = P(a), B = P(b), C = P(c);
		const cr = [(B[1] - A[1]) * (C[2] - A[2]) - (B[2] - A[2]) * (C[1] - A[1]), (B[2] - A[2]) * (C[0] - A[0]) - (B[0] - A[0]) * (C[2] - A[2]), (B[0] - A[0]) * (C[1] - A[1]) - (B[1] - A[1]) * (C[0] - A[0])];
		const flip = cr[0] * outward[0] + cr[1] * outward[1] + cr[2] * outward[2] < 0;
		if (flip) idx.push(a, c, b, a, d, c); else idx.push(a, b, c, a, c, d);
	};
	for (let k = 1; k < n[2] - 1; k++) for (let j = 1; j < n[1] - 1; j++) for (let i = 1; i < n[0] - 1; i++) {
		const v0 = val[id(i, j, k)];
		for (let a = 0; a < 3; a++) {
			const o = [0, 0, 0]; o[a] = 1;
			if (i + o[0] >= n[0] || j + o[1] >= n[1] || k + o[2] >= n[2]) continue;
			const v1 = val[id(i + o[0], j + o[1], k + o[2])];
			if ((v0 > 0) === (v1 > 0)) continue;
			// de vier cellen rond deze rand (in het vlak loodrecht op as a)
			const b = (a + 1) % 3, c = (a + 2) % 3, cell = (db, dc) => { const q = [i, j, k]; q[b] -= db; q[c] -= dc; return cellVert.get(id(...q)); };
			const q = [cell(0, 0), cell(1, 0), cell(1, 1), cell(0, 1)];
			if (q.some(x => x === undefined)) continue;
			const outward = [0, 0, 0]; outward[a] = v0 > 0 ? -1 : 1;   // van binnen (negatief) naar buiten
			quad(q[0], q[1], q[2], q[3], outward);
		}
	}
	return { pos, nor, col, idx };
}

// ---- glb ---------------------------------------------------------------------------------------------------------------------
const lin = c => { c /= 255; return c <= 0.04045 ? c / 12.92 : Math.pow((c + 0.055) / 1.055, 2.4); };
function write(name, m) {
	const n = m.pos.length / 3, P = [], N = [], C = [];
	for (let v = 0; v < n; v++) {
		const x = m.pos[v * 3], y = m.pos[v * 3 + 1], z = m.pos[v * 3 + 2];
		P.push(x / 100, z / 100, -y / 100);   // zoals vehicles.js: glTF is y-omhoog, in meters
		N.push(m.nor[v * 3], m.nor[v * 3 + 2], -m.nor[v * 3 + 1]);
		C.push(lin(m.col[v * 3]), lin(m.col[v * 3 + 1]), lin(m.col[v * 3 + 2]), 1);
	}
	const chunks = [], views = []; let size = 0;
	const add = (buf, target) => { while (size % 4) { chunks.push(Buffer.from([0])); size++; } views.push({ buffer: 0, byteOffset: size, byteLength: buf.length, target }); chunks.push(buf); size += buf.length; return views.length - 1; };
	const f32 = a => Buffer.from(new Float32Array(a).buffer);
	const mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9]; for (let k = 0; k < P.length; k++) { mn[k % 3] = Math.min(mn[k % 3], P[k]); mx[k % 3] = Math.max(mx[k % 3], P[k]); }
	const accessors = [
		{ bufferView: add(f32(P), 34962), componentType: 5126, count: n, type: 'VEC3', min: mn, max: mx },
		{ bufferView: add(f32(N), 34962), componentType: 5126, count: n, type: 'VEC3' },
		{ bufferView: add(f32(C), 34962), componentType: 5126, count: n, type: 'VEC4' },
		{ bufferView: add(f32(new Array(n * 2).fill(0)), 34962), componentType: 5126, count: n, type: 'VEC2' },
		{ bufferView: add(Buffer.from(new Uint32Array(m.idx).buffer), 34963), componentType: 5125, count: m.idx.length, type: 'SCALAR' }];
	const gltf = { asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, name }], materials: [{ name: 'Pigeon', pbrMetallicRoughness: { baseColorFactor: [1, 1, 1, 1], metallicFactor: 0, roughnessFactor: 0.7 } }],
		meshes: [{ name, primitives: [{ attributes: { POSITION: 0, NORMAL: 1, COLOR_0: 2, TEXCOORD_0: 3 }, indices: 4, material: 0 }] }], accessors, bufferViews: views, buffers: [{ byteLength: size }] };
	let j = Buffer.from(JSON.stringify(gltf)); while (j.length % 4) j = Buffer.concat([j, Buffer.from(' ')]);
	const bin = Buffer.concat(chunks), head = Buffer.alloc(12), h1 = Buffer.alloc(8), h2 = Buffer.alloc(8);
	head.write('glTF', 0); head.writeUInt32LE(2, 4); head.writeUInt32LE(28 + j.length + bin.length, 8); h1.writeUInt32LE(j.length, 0); h1.write('JSON', 4); h2.writeUInt32LE(bin.length, 0); h2.writeUInt32LE(0x004E4942, 4);
	fs.writeFileSync(path.join(__dirname, name + '.glb'), Buffer.concat([head, h1, j, h2, bin]));
	console.log(name, n, 'hoekpunten', m.idx.length / 3, 'driehoeken', 'van', mn.map(v => (v * 100).toFixed(1)).join(' '), 'tot', mx.map(v => (v * 100).toFixed(1)).join(' '), 'cm (glTF x,y,z)');
}

// ---- kleuren (sRGB) ----------------------------------------------------------------------------------------------------------
const mix = (a, b, t) => a.map((v, i) => v + (b[i] - v) * Math.max(0, Math.min(1, t)));
const GREY = [124, 130, 146], LIGHT = [150, 156, 170], DARKGREY = [96, 102, 120], BAR = [30, 30, 36], GREEN = [58, 118, 92], PURPLE = [122, 74, 132];
const PINK = [196, 86, 96], BEAK = [44, 40, 42], CERE = [232, 232, 222], TAIL = [110, 116, 134];
// rimpeling in de kleur, als veren (klein, vast patroon)
const grain = p => 0.5 + 0.5 * Math.sin(p[0] * 2.1 + Math.sin(p[1] * 1.7) * 2 + p[2] * 1.3) * Math.sin(p[1] * 2.6 - p[2] * 1.9);
const feathered = (c, p, amount = 10) => c.map(v => v + (grain(p) - 0.5) * amount);
// nek: groen bovenop en opzij, paars naar de borst, met een glans die per plek verschuift
const neck = p => feathered(mix(PURPLE, GREEN, (p[2] - 16) / 7 + 0.35 * Math.sin(p[1] * 0.9 + p[2] * 0.6)), p, 16);

// ---- het lijf ----------------------------------------------------------------------------------------------------------------
const body = [];
const part = (d, k, color) => body.push({ d, k, color });
part(ellipsoid([-3, 0, 13], [13.5, 8.3, 7.8], 16), 0, p => feathered(mix(GREY, LIGHT, (p[2] - 12) / 8), p));
part(ellipsoid([4, 0, 14.5], [6.2, 6.4, 6.8], -10), 3, p => feathered(mix([118, 112, 136], PURPLE, (p[2] - 12) / 9), p, 12));   // borst
part(ellipsoid([5.6, 0, 21.2], [4.5, 4.9, 6.4], -12), 3, neck);
part(ellipsoid([-17.5, 0, 8.6], [9, 5.4, 1.5], 15), 1.6, p => feathered(p[0] < -22.5 ? BAR : p[0] < -21 ? mix(TAIL, BAR, (-21 - p[0]) / 1.5) : TAIL, p, 8));
for (const s of [1, -1]) {
	// toegevouwen vleugel met twee zwarte strepen
	part(ellipsoid([-7, 5.9 * s, 14.4], [12, 2.6, 5.8], 13), 2, p => {
		const bar1 = Math.abs(p[0] + 8.5 - (p[2] - 13) * 0.7), bar2 = Math.abs(p[0] + 12.5 - (p[2] - 13) * 0.7);
		const onBar = Math.min(bar1, bar2) < 1.0 && p[2] < 16 && p[2] > 10;
		const base = p[0] < -15 ? mix(LIGHT, [78, 82, 96], (-15 - p[0]) / 3) : mix(LIGHT, GREY, (14 - p[2]) / 6);   // donkere slagpennen achteraan
		return feathered(onBar ? BAR : base, p, 8);
	});
	part(ellipsoid([0.5, 3.2 * s, 6.5], [3.2, 2.6, 3.2]), 2.5, p => feathered(DARKGREY, p));   // dij
	part(capsule([0.8, 3.1 * s, 5], [1.2, 3.1 * s, 0.6], 0.55), 0.6, () => PINK);              // poot
	for (const [dx, dy] of [[3.6, 0.9], [3.8, 0], [3.4, -0.9], [-2, 0]]) part(capsule([1.2, 3.1 * s, 0.45], [1.2 + dx, 3.1 * s + dy * s, 0.35], 0.38), 0.4, () => PINK);
}
write('Pigeon_Body', mesh(body, [-28, -12, -0.5], [13, 12, 27], 0.45));

// ---- de kop (oorsprong: waar de nek erin gaat, in het lijf op 6, 0, 24.5) -------------------------------------------------------
const head = [];
const hpart = (d, k, color) => head.push({ d, k, color });
hpart(ellipsoid([0.8, 0, 2.2], [4.0, 3.3, 3.6]), 0, p => feathered(mix(DARKGREY, [108, 114, 132], (p[2] - 1) / 4), p, 8));
hpart(ellipsoid([1.9, 0, 1.2], [2.6, 2.5, 2.3]), 1.2, p => feathered(DARKGREY, p, 8));
hpart(ellipsoid([-0.6, 0, -0.8], [3.0, 3.3, 3.0]), 1.5, p => neck([p[0] + 6, p[1], p[2] + 24.5]));   // nekaanzet
hpart(ellipsoid([3.5, 0, 1.95], [1.05, 0.8, 0.6], -6), 0.5, p => feathered(CERE, p, 14));              // witte neusdop
hpart(ellipsoid([5.0, 0, 1.45], [2.0, 0.55, 0.5], -9), 0.35, () => BEAK);                              // snavel
write('Pigeon_Head', mesh(head, [-4.5, -4.5, -4.5], [7.6, 4.5, 6.2], 0.16));

// ---- oog: oranje iris, zwarte pupil, kijkt naar links-voor (20 graden naar voren) --------------------------------------------
const look = [Math.sin(rad(20)), Math.cos(rad(20)), 0.1];
const eye = [{ d: ellipsoid([0, 0, 0], [0.85, 0.85, 0.85]), k: 0, color: p => {
	const l = Math.hypot(...p) || 1, c = (p[0] * look[0] + p[1] * look[1] + p[2] * look[2]) / l / Math.hypot(...look);
	return c > 0.93 ? [6, 6, 6] : c > 0.55 ? mix([255, 150, 30], [220, 70, 10], (0.93 - c) / 0.38) : [200, 60, 20];
} }];
write('Pigeon_Eye', mesh(eye, [-1, -1, -1], [1, 1, 1], 0.07));
write('Pigeon_Lid', mesh([{ d: ellipsoid([0, 0, 0], [0.97, 0.97, 0.97]), k: 0, color: () => DARKGREY }], [-1.1, -1.1, -1.1], [1.1, 1.1, 1.1], 0.08));

// ---- uitgeslagen vleugel (oorsprong: schouder, spanwijdte naar links) -------------------------------------------------------
const wing = [];
const wpart = (d, k, color) => wing.push({ d, k, color });
const wingColor = p => {
	const bar = Math.abs(p[0] + 3.5 + p[1] * 0.05) < 0.9 && p[1] < 13 || Math.abs(p[0] + 6.5 + p[1] * 0.05) < 0.9 && p[1] < 12;
	return feathered(bar ? BAR : p[1] > 20 ? mix(LIGHT, [70, 72, 84], (p[1] - 20) / 10) : LIGHT, p, 10);
};
wpart(ellipsoid([-1.5, 6, 0], [6.5, 7, 1.1]), 0, wingColor);                    // arm
wpart(ellipsoid([-2.5, 14, 0], [6.2, 6.5, 0.9]), 2, wingColor);                 // onderarm
wpart(ellipsoid([-3.5, 21, 0], [5.2, 5.5, 0.7], 0, -8), 1.5, wingColor);       // hand
for (let f = 0; f < 6; f++) {                                                    // slagpennen
	const a = rad(-12 - f * 13), from = [-2.5 - f * 0.6, 23.5, 0], len = 8.5 - f * 0.7;
	wpart(capsule(from, [from[0] + Math.sin(a) * len, from[1] + Math.cos(a) * len, 0], 0.55), 0.6, wingColor);
}
write('Pigeon_Wing', mesh(wing, [-16, -1.5, -2], [6, 33, 2], 0.25));
