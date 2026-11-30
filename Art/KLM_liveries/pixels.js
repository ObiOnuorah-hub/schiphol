// PNG lezen/schrijven (RGBA), logo's bijsnijden, en vlakken van een bestaand model als laag voor een ander model
const fs = require('fs'), zlib = require('zlib'), path = require('path');

function readPng(file) {
	const b = fs.readFileSync(file);
	let o = 8, w, h, type, depth, data = [], pal = null, trns = null;
	while (o < b.length) {
		const n = b.readUInt32BE(o), t = b.toString('ascii', o + 4, o + 8), d = b.slice(o + 8, o + 8 + n);
		if (t === 'IHDR') { w = d.readUInt32BE(0); h = d.readUInt32BE(4); depth = d[8]; type = d[9]; }
		if (t === 'PLTE') pal = d;
		if (t === 'tRNS') trns = d;
		if (t === 'IDAT') data.push(d);
		o += 12 + n;
	}
	if (depth !== 8) throw new Error(file + ' diepte ' + depth);
	const ch = { 0: 1, 2: 3, 3: 1, 4: 2, 6: 4 }[type], raw = zlib.inflateSync(Buffer.concat(data)), line = w * ch, out = Buffer.alloc(w * h * 4);
	let prev = Buffer.alloc(line);
	for (let y = 0; y < h; y++) {
		const f = raw[y * (line + 1)], cur = Buffer.from(raw.slice(y * (line + 1) + 1, (y + 1) * (line + 1)));
		for (let i = 0; i < line; i++) {
			const a = i >= ch ? cur[i - ch] : 0, u = prev[i], c = i >= ch ? prev[i - ch] : 0;
			if (f === 1) cur[i] = (cur[i] + a) & 255;
			else if (f === 2) cur[i] = (cur[i] + u) & 255;
			else if (f === 3) cur[i] = (cur[i] + ((a + u) >> 1)) & 255;
			else if (f === 4) { const p = a + u - c, pa = Math.abs(p - a), pb = Math.abs(p - u), pc = Math.abs(p - c); cur[i] = (cur[i] + (pa <= pb && pa <= pc ? a : pb <= pc ? u : c)) & 255; }
		}
		for (let x = 0; x < w; x++) {
			const q = (y * w + x) * 4, s = x * ch;
			if (type === 6) { out[q] = cur[s]; out[q + 1] = cur[s + 1]; out[q + 2] = cur[s + 2]; out[q + 3] = cur[s + 3]; }
			else if (type === 2) { out[q] = cur[s]; out[q + 1] = cur[s + 1]; out[q + 2] = cur[s + 2]; out[q + 3] = 255; }
			else if (type === 3) { const k = cur[s]; out[q] = pal[k * 3]; out[q + 1] = pal[k * 3 + 1]; out[q + 2] = pal[k * 3 + 2]; out[q + 3] = trns && k < trns.length ? trns[k] : 255; }
			else { out[q] = out[q + 1] = out[q + 2] = cur[s]; out[q + 3] = type === 4 ? cur[s + 1] : 255; }
		}
		prev = cur;
	}
	return { w, h, d: out };
}
const CRC = Array.from({ length: 256 }, (_, n) => { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; return c >>> 0; });
function writePng(file, im) {
	const raw = Buffer.alloc((im.w * 4 + 1) * im.h);
	for (let y = 0; y < im.h; y++) im.d.copy(raw, y * (im.w * 4 + 1) + 1, y * im.w * 4, (y + 1) * im.w * 4);
	const crc = b => { let c = 0xffffffff; for (const v of b) c = CRC[(c ^ v) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; };
	const ch = (t, d) => { const b = Buffer.alloc(12 + d.length); b.writeUInt32BE(d.length, 0); b.write(t, 4); d.copy(b, 8); b.writeUInt32BE(crc(b.slice(4, 8 + d.length)), 8 + d.length); return b; };
	const ih = Buffer.alloc(13);
	ih.writeUInt32BE(im.w, 0); ih.writeUInt32BE(im.h, 4); ih[8] = 8; ih[9] = 6;
	fs.writeFileSync(file, Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), ch('IHDR', ih), ch('IDAT', zlib.deflateSync(raw)), ch('IEND', Buffer.alloc(0))]));
}
// Uitsnede (breuken van de breedte/hoogte), doorzichtige randen eraf; round = alleen de cirkel erin
function cutOut(im, [x0, y0, x1, y1], round) {
	const X0 = Math.floor(x0 * im.w), Y0 = Math.floor(y0 * im.h), X1 = Math.min(im.w, Math.ceil(x1 * im.w)), Y1 = Math.min(im.h, Math.ceil(y1 * im.h));
	let a = X1, b = Y1, c = X0, d = Y0;
	const keep = (x, y) => !round || Math.hypot((x - (X0 + X1) / 2) / ((X1 - X0) / 2), (y - (Y0 + Y1) / 2) / ((Y1 - Y0) / 2)) <= 1;
	for (let y = Y0; y < Y1; y++) for (let x = X0; x < X1; x++) if (keep(x, y) && im.d[(y * im.w + x) * 4 + 3] > 24) { a = Math.min(a, x); b = Math.min(b, y); c = Math.max(c, x); d = Math.max(d, y); }
	if (c < a) throw new Error('lege uitsnede');
	const w = c - a + 1, h = d - b + 1, out = { w, h, d: Buffer.alloc(w * h * 4) };
	for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) if (keep(x + a, y + b)) im.d.copy(out.d, (y * w + x) * 4, ((y + b) * im.w + x + a) * 4, ((y + b) * im.w + x + a) * 4 + 4);
	return out;
}

// ---------------------------------------------------------------- lagen uit een bestaand model
function loadBin(file) {
	const b = fs.readFileSync(file);
	let o = 0;
	const n = b.readInt32LE(o);
	o += 4;
	const S = [];
	for (let i = 0; i < n; i++) {
		const ln = b.readInt32LE(o), nv = b.readInt32LE(o + 4), nt = b.readInt32LE(o + 8);
		o += 12 + ln;
		const P = [];
		for (let k = 0; k < nv; k++) { P.push([b.readFloatLE(o), b.readFloatLE(o + 4), b.readFloatLE(o + 8)]); o += 32; }
		const T = [];
		for (let k = 0; k < nt; k += 3) { T.push([b.readInt32LE(o), b.readInt32LE(o + 4), b.readInt32LE(o + 8)]); o += 12; }
		S.push({ i, P, T });
	}
	let nose = -1e9;
	for (const s of S) for (const p of s.P) nose = Math.max(nose, p[1]);
	for (const s of S) s.M = s.P.map(p => [(nose - p[1]) / 100, p[0] / 100, p[2] / 100]);
	return S;
}
// Voor- en achterrand van een kielvlak: per hoogte de kleinste en grootste x van de driehoeken die test() goedkeurt
function finEdges(S, test, zs) {
	return zs.map(z => {
		let a = 1e9, b = -1e9;
		for (const s of S) for (const t of s.T) {
			const m = t.map(k => s.M[k]);
			if (!test(s.i, m)) continue;
			for (let e = 0; e < 3; e++) { const p = m[e], q = m[(e + 1) % 3]; if ((p[2] - z) * (q[2] - z) <= 0 && p[2] !== q[2]) { const x = p[0] + (q[0] - p[0]) * (z - p[2]) / (q[2] - p[2]); a = Math.min(a, x); b = Math.max(b, x); } }
		}
		return [z, a, b];
	});
}
// Tekent driehoeken (meters -> map() -> paneelmeters) in een laag van w x h pixels, 3x overbemonsterd
function layer(w, h, view, left, tris) {
	const K = 3, W = w * K, H = h * K, buf = new Uint8Array(W * H * 4);
	const sx = W / (view.x1 - view.x0), sz = H / (view.z1 - view.z0);
	for (const { p, c } of tris) {
		const q = p.map(([x, z]) => [(left ? x - view.x0 : view.x1 - x) * sx, (view.z1 - z) * sz]);
		const D = (q[1][0] - q[0][0]) * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * (q[1][1] - q[0][1]);
		if (Math.abs(D) < 1e-9) continue;
		const X0 = Math.max(0, Math.floor(Math.min(q[0][0], q[1][0], q[2][0]))), X1 = Math.min(W - 1, Math.ceil(Math.max(q[0][0], q[1][0], q[2][0])));
		const Y0 = Math.max(0, Math.floor(Math.min(q[0][1], q[1][1], q[2][1]))), Y1 = Math.min(H - 1, Math.ceil(Math.max(q[0][1], q[1][1], q[2][1])));
		for (let Y = Y0; Y <= Y1; Y++) for (let X = X0; X <= X1; X++) {
			const px = X + 0.5 - q[0][0], py = Y + 0.5 - q[0][1];
			const u = (px * (q[2][1] - q[0][1]) - (q[2][0] - q[0][0]) * py) / D, v = ((q[1][0] - q[0][0]) * py - px * (q[1][1] - q[0][1])) / D;
			if (u >= -0.03 && v >= -0.03 && u + v <= 1.03) { const k = (Y * W + X) * 4; buf[k] = c[0]; buf[k + 1] = c[1]; buf[k + 2] = c[2]; buf[k + 3] = 255; }
		}
	}
	const out = { w, h, d: Buffer.alloc(w * h * 4) };
	for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
		let r = 0, g = 0, b = 0, a = 0;
		for (let j = 0; j < K; j++) for (let i = 0; i < K; i++) { const k = ((y * K + j) * W + x * K + i) * 4; if (buf[k + 3]) { r += buf[k]; g += buf[k + 1]; b += buf[k + 2]; a++; } }
		const k = (y * w + x) * 4;
		if (a) { out.d[k] = r / a; out.d[k + 1] = g / a; out.d[k + 2] = b / a; out.d[k + 3] = 255 * a / (K * K); }
	}
	return out;
}
module.exports = { readPng, writePng, cutOut, loadBin, finEdges, layer };
