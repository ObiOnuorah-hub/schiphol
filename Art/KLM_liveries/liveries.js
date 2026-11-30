// De OrangePride van KLM op het bestaande 777-model (texturen: ../KLM_777_OrangePride/textures.ps1).
//   node liveries.js glb <map met .bin>   maakt b77w_orange.glb
// De .bin-bestanden komen uit dump_models.py (Unreal). Maten: x = meters van de neus, y = naar bakboord, z = hoogte.
const fs = require('fs'), path = require('path');
const HERE = __dirname;

// ---------------------------------------------------------------- de toestellen
const PLANES = {
	b77w_orange: {
		bin: 'b77w', textures: '../KLM_777_OrangePride/textures', files: { SKIN_LEFT: 'op_left.png', SKIN_RIGHT: 'op_right.png' },
		L: 73.9, zTop: 9.2, zBot: 2.0,
		classify(slot, c) {
			const [x, y, z] = c, ay = Math.abs(y);
			if (ay > 3.35 || z > 9.05) return null;
			const inBox = (x0, x1, z0, z1) => x > x0 && x < x1 && z > z0 && z < z1;
			const door = [[5.80, 7.16], [16.2, 17.55], [32.05, 33.35], [45.55, 46.85], [58.8, 60.15]].some(d => x > d[0] && x < d[1]);
			if (slot === 4) return 'SKIN';
			if (slot === 14) {
				if (inBox(57.3, 58.5, 6.4, 7.3) || inBox(56.1, 57.35, 6.4, 7.3) || inBox(60.2, 62.4, 6.4, 7.0) || inBox(53.2, 56.8, 4.8, 5.34)) return null;
				if (door && z < 5.36 && z > 4.95) return null;
				return 'SKIN';
			}
			if (slot === 1) {
				if (z > 8.95) return null;                                        // antennes
				if (inBox(7.5, 16.2, 6.46, 8.4)) return null;                     // KLM, kroon, Royal Dutch Airlines
				if (door && z > 5.28) return null;                                // deurlijsten
				if (inBox(56.1, 57.35, 6.4, 7.3)) return null;                    // vlag
				return 'SKIN';
			}
			return null;
		},
	},
};

// ---------------------------------------------------------------- inlezen en wegschrijven
function load(file) {
	const b = fs.readFileSync(file);
	let o = 0;
	const n = b.readInt32LE(o);
	o += 4;
	const S = [];
	for (let i = 0; i < n; i++) {
		const ln = b.readInt32LE(o), nv = b.readInt32LE(o + 4), nt = b.readInt32LE(o + 8);
		o += 12;
		const name = b.slice(o, o + ln).toString();
		o += ln;
		const V = [];
		for (let k = 0; k < nv; k++) { const a = []; for (let q = 0; q < 8; q++) a.push(b.readFloatLE(o + q * 4)); o += 32; V.push(a); }
		const T = [];
		for (let k = 0; k < nt; k += 3) { T.push([b.readInt32LE(o), b.readInt32LE(o + 4), b.readInt32LE(o + 8)]); o += 12; }
		S.push({ i, name, V, T });
	}
	return S;
}

function writeGlb(file, groups, images) {
	const chunks = [], views = [], accessors = [], meshPrims = [], materials = [], texIndex = {}, gltfImages = [], gltfTextures = [];
	let size = 0;
	const add = (buf, target) => { while (size % 4) { chunks.push(Buffer.from([0])); size++; } views.push({ buffer: 0, byteOffset: size, byteLength: buf.length, target }); chunks.push(buf); size += buf.length; return views.length - 1; };
	for (const [name, g] of Object.entries(groups)) {
		const n = g.pos.length / 3, mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9];
		for (let k = 0; k < n; k++) for (let q = 0; q < 3; q++) { mn[q] = Math.min(mn[q], g.pos[k * 3 + q]); mx[q] = Math.max(mx[q], g.pos[k * 3 + q]); }
		const f = a => Buffer.from(new Float32Array(a).buffer);
		accessors.push({ bufferView: add(f(g.pos), 34962), componentType: 5126, count: n, type: 'VEC3', min: mn, max: mx });
		accessors.push({ bufferView: add(f(g.nor), 34962), componentType: 5126, count: n, type: 'VEC3' });
		accessors.push({ bufferView: add(f(g.uv), 34962), componentType: 5126, count: n, type: 'VEC2' });
		accessors.push({ bufferView: add(Buffer.from(new Uint32Array(g.idx).buffer), 34963), componentType: 5125, count: g.idx.length, type: 'SCALAR' });
		const m = { name, pbrMetallicRoughness: { baseColorFactor: g.color || [0.8, 0.8, 0.8, 1], metallicFactor: 0, roughnessFactor: 0.35 } };
		if (images[name]) {
			if (texIndex[images[name]] === undefined) {
				gltfImages.push({ bufferView: add(fs.readFileSync(images[name])), mimeType: 'image/png', name: path.basename(images[name], '.png') });
				gltfTextures.push({ source: gltfImages.length - 1 });
				texIndex[images[name]] = gltfTextures.length - 1;
			}
			m.pbrMetallicRoughness.baseColorFactor = [1, 1, 1, 1];
			m.pbrMetallicRoughness.baseColorTexture = { index: texIndex[images[name]] };
		}
		materials.push(m);
		const a = accessors.length;
		meshPrims.push({ attributes: { POSITION: a - 4, NORMAL: a - 3, TEXCOORD_0: a - 2 }, indices: a - 1, material: materials.length - 1 });
	}
	for (const v of views) if (v.target === undefined) delete v.target;
	const base = path.basename(file, '.glb');
	const json = { asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, name: base }], meshes: [{ name: base, primitives: meshPrims }], materials, accessors, bufferViews: views, buffers: [{ byteLength: size }] };
	if (gltfImages.length) { json.images = gltfImages; json.textures = gltfTextures; }
	let j = Buffer.from(JSON.stringify(json));
	while (j.length % 4) j = Buffer.concat([j, Buffer.from(' ')]);
	let bin = Buffer.concat(chunks);
	while (bin.length % 4) bin = Buffer.concat([bin, Buffer.from([0])]);
	const head = Buffer.alloc(12), h1 = Buffer.alloc(8), h2 = Buffer.alloc(8);
	head.write('glTF', 0); head.writeUInt32LE(2, 4); head.writeUInt32LE(12 + 8 + j.length + 8 + bin.length, 8);
	h1.writeUInt32LE(j.length, 0); h1.write('JSON', 4); h2.writeUInt32LE(bin.length, 0); h2.writeUInt32LE(0x004E4942, 4);
	fs.writeFileSync(file, Buffer.concat([head, h1, j, h2, bin]));
}

function build(name, P, binDir) {
	const S = load(path.join(binDir, P.bin + '.bin'));
	let nose = -1e9;
	for (const s of S) for (const v of s.V) nose = Math.max(nose, v[1]);
	const groups = {}, count = {};
	const tex = P.textures ? path.join(HERE, P.textures) : path.join(HERE, 'textures', name);
	const files = P.files || { SKIN_LEFT: 'skin_left.png', SKIN_RIGHT: 'skin_right.png', FIN_LEFT: 'fin_left.png', FIN_RIGHT: 'fin_right.png', ENGINE_LEFT: 'engine_left.png', ENGINE_RIGHT: 'engine_right.png' };
	const images = {};
	for (const k in files) if (fs.existsSync(path.join(tex, files[k]))) images[k] = path.join(tex, files[k]);
	for (const s of S) {
		for (const t of s.T) {
			const v = t.map(k => s.V[k].slice());
			if (P.mirror) for (const q of v) { q[0] = -q[0]; q[3] = -q[3]; }
			const m = v.map(q => [(nose - q[1]) / 100, q[0] / 100, q[2] / 100]);
			const c = [0, 1, 2].map(k => (m[0][k] + m[1][k] + m[2][k]) / 3);
			const kind = P.classify(s.i, c);
			let key = kind ? (kind === 'WHITE' ? 'PAINT_WHITE' : null) : 'S' + String(s.i).padStart(2, '0');
			let uv = v.map(q => [q[6], q[7]]);
			if (kind && kind !== 'WHITE') {
				// Bij een motor telt de kant van de gondel die je ziet: de buitenkant of de binnenkant
				let left = c[1] > 0;
				if (kind === 'ENGINE') { const e = P.engine, mid = (e.yMin + e.yMax) / 2; left = c[1] > 0 ? c[1] > mid : c[1] > -mid; }
				key = kind + (left ? '_LEFT' : '_RIGHT');
				const r = kind === 'SKIN' ? { x0: 0, x1: P.L, z0: P.zBot, z1: P.zTop } : kind === 'FIN' ? P.fin : P.engine;
				uv = m.map(q => { const u = (q[0] - r.x0) / (r.x1 - r.x0); return [left ? u : 1 - u, (r.z1 - q[2]) / (r.z1 - r.z0)]; });
			}
			count[key] = (count[key] || 0) + 1;
			const g = groups[key] = groups[key] || { pos: [], nor: [], uv: [], idx: [], map: new Map() };
			const order = P.mirror ? [0, 2, 1] : [0, 1, 2];
			for (const k of order) {
				const q = v[k];
				const id = [q[0], q[1], q[2], q[3], q[4], q[5], uv[k][0], uv[k][1]].map(x => x.toFixed(4)).join(',');
				let i = g.map.get(id);
				if (i === undefined) {
					i = g.pos.length / 3;
					g.map.set(id, i);
					// Unreal (x, y, z cm) wordt glTF (x, z, y meter)
					g.pos.push(q[0] / 100, q[2] / 100, q[1] / 100);
					const l = Math.hypot(q[3], q[4], q[5]) || 1;
					g.nor.push(q[3] / l, q[5] / l, q[4] / l);
					g.uv.push(uv[k][0], uv[k][1]);
				}
				g.idx.push(i);
			}
		}
	}
	for (const k in groups) if (k === 'PAINT_WHITE') groups[k].color = [0.86, 0.87, 0.88, 1];
	const out = path.join(HERE, name + '.glb');
	writeGlb(out, groups, images);
	const paint = Object.entries(count).filter(([k]) => !/^S\d/.test(k)).map(([k, n]) => k + ' ' + n).join(', ');
	console.log(name, 'driehoeken', Object.values(count).reduce((a, b) => a + b, 0), '|', paint, '| texturen', Object.keys(images).join(' '));
}

const mode = process.argv[2], only = process.argv[4];
for (const [name, P] of Object.entries(PLANES)) {
	if (only && only !== name) continue;
	if (mode === 'glb') build(name, P, process.argv[3]);
}
