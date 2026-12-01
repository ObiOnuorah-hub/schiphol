// De beschilderingen per maatschappij, als tekenopdrachten in meters op de romp. node airlines.js [map met .bin]  ->  jobs.json voor atlas.ps1
// Vlakverdeling nagetekend van foto's (Wikimedia Commons), logo's uit logos/parts (parts.js), en de staart en titel van
// American, Qatar en Emirates overgenomen van de modellen die al in het project stonden (layers).
const fs = require('fs'), path = require('path');
const { ATLAS, BODIES, around } = require('./bodies.js');
const px = require('./pixels.js');
const RATIO = JSON.parse(fs.readFileSync(path.join(__dirname, 'logos', 'parts.json'), 'utf8'));
for (const k in BODIES) if (BODIES[k].raw) delete BODIES[k];
// De ontwerpen rekenen in hoogtes langs de ronding van de romp (around in bodies.js); flat = de hoogtes zoals je ze van opzij ziet
for (const k in BODIES) {
	const B = BODIES[k];
	B.key = k;
	B.roll = around(B);
	B.flat = { zTop: B.zTop, win: B.win };
	for (const q of ['zTop', 'zBot', 'win', 'nose', 'tz']) B[q] = B.roll(B[q]);
	if (B.top) B.top = B.top.map(p => [p[0], B.roll(p[1])]);
	B.doors = B.doors.map(d => [d[0], d[1], B.roll(d[2]), B.roll(d[3])]);
}

// ---------------------------------------------------------------- tekenhulp
const rd = v => Math.round(v * 1000) / 1000;
const fill = c => ({ t: 'fill', c });
const poly = (c, p) => ({ t: 'poly', c, p: p.map(q => q.map(rd)) });
const disc = (c, x, z, r) => ({ t: 'disc', c, x, z, r });
const ring = (c, x, z, r, w) => ({ t: 'ring', c, x, z, r, w });
const img = (n, x, z, h, o = {}) => ({ t: 'img', n, x, z, h, w: h * RATIO[n] * (o.k || 1), c: o.c, rot: o.rot, mir: o.mir });
const ii = (n, h, o = {}) => ({ img: n, h, w: h * RATIO[n], c: o.c, gap: o.gap, dz: o.dz, mir: o.mir });
const item = (s, c, cap, o = {}) => ({ s, c, cap, f: o.f || 'Arial', st: o.st === undefined ? 1 : o.st, ref: o.ref, k: o.k, gap: o.gap, dz: o.dz });
const seq = (x0, z, ...items) => ({ t: 'seq', x0, z, items });
const layer = f => ({ t: 'layer', f });
// vlak met een kleurverloop van c (bij a) naar c2 (bij b); daarbuiten effen
const grad = (c, c2, p, a, b) => ({ t: 'grad', c, c2, p: p.map(q => q.map(rd)), a: a.map(rd), b: b.map(rd) });
function smooth(p, n = 14) {
	const r = [];
	for (let i = 0; i < p.length - 1; i++) {
		const a = p[Math.max(i - 1, 0)], b = p[i], c = p[i + 1], d = p[Math.min(i + 2, p.length - 1)];
		for (let k = 0; k < n; k++) {
			const t = k / n, t2 = t * t, t3 = t2 * t;
			r.push([0, 1].map(q => 0.5 * (2 * b[q] + (c[q] - a[q]) * t + (2 * a[q] - 5 * b[q] + 4 * c[q] - d[q]) * t2 + (3 * b[q] - a[q] - 3 * c[q] + d[q]) * t3)));
		}
	}
	r.push(p[p.length - 1]);
	return r;
}
const area = (c, one, two) => poly(c, [...smooth(one), ...smooth(two).reverse()]);
const below = (B, c, curve) => { const s = smooth(curve); return poly(c, [...s, [s[s.length - 1][0], B.zBot - 1], [s[0][0], B.zBot - 1]]); };
const above = (B, c, curve) => { const s = smooth(curve); return poly(c, [...s, [s[s.length - 1][0], B.zTop + 1], [s[0][0], B.zTop + 1]]); };
// alles achter een kromme van onder naar boven
const behind = (B, c, curve) => { const s = smooth(curve); return poly(c, [...s, [B.L + 2, s[s.length - 1][1]], [B.L + 2, s[0][1]]]); };
function band(c, p, w) {
	const s = smooth(p), n = s.length, L = [], R = [];
	for (let i = 0; i < n; i++) {
		const a = s[Math.max(i - 1, 0)], b = s[Math.min(i + 1, n - 1)], l = Math.hypot(b[0] - a[0], b[1] - a[1]) || 1;
		const ww = Array.isArray(w) ? (() => { const u = i / (n - 1) * (w.length - 1), k = Math.min(Math.floor(u), w.length - 2); return w[k] + (w[k + 1] - w[k]) * (u - k); })() : w;
		const nx = -(b[1] - a[1]) / l * ww / 2, nz = (b[0] - a[0]) / l * ww / 2;
		L.push([s[i][0] + nx, s[i][1] + nz]);
		R.push([s[i][0] - nx, s[i][1] - nz]);
	}
	return poly(c, [...L, ...R.reverse()]);
}
const T = (B, h) => B.roll(B.zc + h * B.r);
const FV = B => { const f = B.fin, w = f.x1 - f.x0, h = f.z1 - f.z0; return (a, q) => [f.x0 + a * w, f.z0 + q * h]; };
// grijze deurlijsten voor rompen waar het model ze niet zelf (meer) heeft
function doors(B, c = '#a3a9ae', list) {
	if (!list && !['b77w', 'b789', 'e190'].includes(B.key)) return [];
	return (list || B.doors).flatMap(([x0, x1, z0, z1]) => { const r = 0.12; return [band(c, [[x0 + r, z0], [x1 - r, z0]], 0.05), band(c, [[x1, z0 + r], [x1, z1 - r]], 0.05), band(c, [[x0 + r, z1], [x1 - r, z1]], 0.05), band(c, [[x0, z0 + r], [x0, z1 - r]], 0.05), band(c, [[x0 + r, z0], [x0, z0 + r]], 0.05), band(c, [[x1 - r, z0], [x1, z0 + r]], 0.05), band(c, [[x1 - r, z1], [x1, z1 - r]], 0.05), band(c, [[x0 + r, z1], [x0, z1 - r]], 0.05)]; });
}
// de voet van het kielvlak, die bij de romp hoort: alles boven de rug van de romp
const finBase = (B, c) => B.top ? [poly(c, [...smooth(B.top).map(q => [q[0], q[1] + 0.03]), [B.L + 1, B.zTop + 1], [B.top[0][0], B.zTop + 1]])] : [];
const engText = (B, s, c, o = {}) => B.engine ? [seq(B.engine.cx - (o.w || 0.5) * B.r, B.engine.cz - 0.02 * B.r, item(s, c, (o.cap || 0.12) * B.r, o))] : [];
const engImg = (B, n, h, o = {}) => B.engine ? [img(n, B.engine.cx, B.engine.cz, h * B.r, o)] : [];
const reg = (B, s, c) => seq(B.rear, B.tz + 0.02 * B.r, item(s, c, 0.12 * B.r * B.th));
const title = (B, ...items) => seq(B.d1 + 0.4 * B.r, B.tz, ...items);

// ---------------------------------------------------------------- de maatschappijen
const A = {
	klm(B, o = {}) {
		const r = B.r, n = B.nose, b = B.win - 0.28 * r, v = o.belly || '#d6d9dc';
		const line = [[0, n - 0.27 * r], [0.6 * r, n - 0.27 * r], [1.4 * r, n - 0.26 * r], [2.3 * r, n - 0.12 * r], [3.6 * r, (b + n) / 2 + 0.06 * r], [5.0 * r, b - 0.05 * r], [6.6 * r, b], [9 * r, b], [B.tailX - 1.5 * r, b], [B.tailX, b + 0.01], [B.tailX + (B.L - B.tailX) * 0.5, b + 0.14 * r], [B.L, B.tailZ - 0.08 * r]];
		const h = 0.23 * r * B.th;
		return {
			base: v, tip: '#e9ebed',
			skin: [fill(v), above(B, '#009bde', line), band('#12205c', line.map(p => [p[0], p[1] + 0.03 * r]), 0.065 * r), poly('#009bde', [[0, B.zBot], [0.26 * r, B.zBot], [0.32 * r, n], [0, n]]),
				...(o.noTitle ? [] : [title(B, ii('KLM_all', 2.2 * h, { c: '#ffffff', gap: 0.16 * r }), item(o.name || 'Royal Dutch Airlines', '#ffffff', 0.12 * r * (o.name ? 1.1 : 1), { f: 'Segoe UI Semibold', st: 0, ref: o.name ? 'h' : 'H' }))]), reg(B, o.reg || 'PH-BXK', '#ffffff'), ...doors(B, '#ffffff')],
			fin: [fill('#eef0f2'), img('KLM_all', B.fin.cx + 0.06 * B.fin.w, B.fin.cz + 0.06 * B.fin.w, 0.6 * B.fin.w)],
			engine: [fill('#ced2d5'), ...engImg(B, 'KLM_all', 0.2)],
		};
	},
	turkish(B) {
		const r = B.r, f = B.fin, red = '#c70a0c';
		const tulip = (x, c) => [area(c, [[x, B.zBot - 0.3], [x - 1.2 * r, T(B, -0.35)], [x - 3.2 * r, T(B, 0.05)], [x - 4.6 * r, T(B, 0.1)]], [[x + 1.1 * r, B.zBot - 0.3], [x - 0.2 * r, T(B, -0.35)], [x - 2.4 * r, T(B, 0.02)], [x - 4.6 * r, T(B, 0.1)]])];
		return {
			base: '#f4f4f3', tip: red,
			skin: [fill('#f4f4f3'), ...tulip(B.rear + 0.5 * r, '#dfe1e4'), ...tulip(B.rear - 2.2 * r, '#e6e8ea'), ...tulip(B.rear - 4.9 * r, '#e0e2e5'),
				title(B, ii('THY_tx', 0.27 * r, { c: '#20407f', gap: 0.22 * r }), ii('THY_em', 0.42 * r, { dz: -0.08 * r })), reg(B, 'TC-JVK', '#20407f'), poly(red, [[B.tailX - 0.8 * r, B.zTop + 1], [B.tailX + 0.3 * r, T(B, 0.86)], [B.L + 1, T(B, 0.98)], [B.L + 1, B.zTop + 1]]), ...doors(B)],
			fin: [fill(red), img('THY_em', f.cx + 0.1 * f.w, f.cz + 0.08 * f.w, 0.9 * f.w)],
			engine: [fill('#f4f4f3'), ...engImg(B, 'THY_em', 0.3)],
		};
	},
	pegasus(B) {
		const r = B.r, f = B.fin, y = '#f9b000', red = '#e30613';
		return {
			base: '#f5f5f4', tip: y,
			skin: [fill('#f5f5f4'), poly(y, [[B.tailX - 1.3 * r, B.zTop + 1], [B.tailX + 0.2 * r, T(B, 0.62)], [B.tailX + 1.8 * r, T(B, 0.3)], [B.L + 1, T(B, 0.25)], [B.L + 1, B.zTop + 1]]), seq(B.d1 + 0.35 * r, B.win - 0.34 * r, item('flypgs.com', red, 0.72 * r, { f: 'Trebuchet MS', st: 1, ref: 'f', k: 0.95 })), reg(B, 'TC-CPY', '#3d3d3d'), ...doors(B)],
			fin: [fill(y), poly('#f28c00', [[f.x0, f.z0], [f.cx + 0.3 * f.w, f.z0], [f.cx + 0.75 * f.w, f.z1], [f.cx + 0.1 * f.w, f.z1]]), img('PGT_tx', f.cx + 0.05 * f.w, f.cz + 0.12 * f.w, 0.26 * f.w, { rot: 38 })],
			engine: [fill('#4a4d52')],
		};
	},
	cargolux(B) {
		const r = B.r, f = B.fin, red = '#d3082b';
		return {
			base: '#f5f5f3', tip: red,
			skin: [fill('#f5f5f3'), below(B, '#c3c7cb', [[0, T(B, -0.78)], [B.L * 0.5, T(B, -0.78)], [B.tailX - 2 * r, T(B, -0.7)], [B.L, T(B, 0.2)]]),
				area(red, [[B.L * 0.3, T(B, -0.5)], [B.L * 0.5, T(B, -0.36)], [B.tailX - 2 * r, T(B, -0.1)], [B.L, T(B, 0.75)]], [[B.L * 0.3, T(B, -0.5)], [B.L * 0.5, T(B, -0.46)], [B.tailX - 2 * r, T(B, -0.3)], [B.L, T(B, 0.45)]]), area('#4aa3d8', [[B.L * 0.3, T(B, -0.56)], [B.L * 0.5, T(B, -0.5)], [B.tailX - 2 * r, T(B, -0.36)], [B.L, T(B, 0.4)]], [[B.L * 0.3, T(B, -0.56)], [B.L * 0.5, T(B, -0.58)], [B.tailX - 2 * r, T(B, -0.5)], [B.L, T(B, 0.25)]]),
				seq(B.d1 + 0.2 * r, T(B, -0.05), ii('CLX_tx', 0.55 * r)), reg(B, 'LX-VCF', '#555b60')],
			fin: [fill(red), poly('#f5f5f3', [[f.x0 - 1, f.z0 - 1], [f.cx - 0.95 * f.w, f.z0 - 1], [f.cx - 0.45 * f.w, f.cz], [f.x0 - 1, f.cz]]), img('CLX_em', f.cx + 0.08 * f.w, f.cz + 0.12 * f.w, 0.85 * f.w, { c: '#ffffff' })],
			engine: [],
		};
	},
	atlas(B) {
		const r = B.r, f = B.fin, navy = '#0c2074';
		return {
			base: '#f5f5f3', tip: navy,
			skin: [fill('#f5f5f3'), behind(B, navy, [[B.L * 0.5, B.zBot - 0.5], [B.L * 0.66, T(B, -0.55)], [B.tailX - 0.8 * r, T(B, -0.05)], [B.tailX + 0.2 * r, B.zTop + 1]]), seq(B.d1 + 0.3 * r, T(B, 0.02), ii('GTI_at', 0.62 * r, { gap: 0.2 * r }), ii('GTI_ai', 0.62 * r)), reg(B, 'N498MC', '#f5f5f3')],
			fin: [fill(navy), img('GTI_gold', f.cx + 0.06 * f.w, f.cz + 0.14 * f.w, 1.4 * f.w, { mir: 'R' })],
			engine: [],
		};
	},
	ups(B) {
		const r = B.r, f = B.fin, br = '#351c15', gold = '#ffb500';
		const edge = [[B.L * 0.46, T(B, -0.62)], [B.L * 0.62, T(B, -0.42)], [B.tailX - 1.6 * r, T(B, 0.12)], [B.tailX - 0.4 * r, B.zTop + 1]];
		return {
			base: '#f5f5f3', tip: br,
			skin: [fill('#f5f5f3'), poly(gold, [...smooth(edge.map(p => [p[0] - 0.25 * r, p[1] + 0.12 * r])), [B.L + 2, B.zTop + 1], [B.L + 2, T(B, -0.5)], [B.L * 0.46, T(B, -0.75)]]), poly(br, [...smooth(edge), [B.L + 2, B.zTop + 1], [B.L + 2, T(B, -0.75)], [B.L * 0.6, T(B, -0.66)]]), below(B, '#cfd2d4', [[0, T(B, -0.8)], [B.L * 0.5, T(B, -0.72)], [B.tailX, T(B, -0.55)], [B.L, T(B, 0.25)]]),
				seq(B.d1 + 0.2 * r, T(B, 0.2), item('Worldwide Services', br, 0.28 * r, { f: 'Segoe UI', st: 1 })), seq(B.tailX - 0.35 * r, T(B, -0.12), item('N607UP', '#f5f5f3', 0.12 * r))],
			fin: [fill(br), img('UPS_em', f.cx + 0.1 * f.w, f.cz + 0.06 * f.w, 0.9 * f.w)],
			engine: [],
		};
	},
	cathay(B, cargo) {
		const r = B.r, f = B.fin, g = '#005d63';
		return {
			base: '#f4f5f4', tip: g,
			skin: [fill('#f4f5f4'), ...(cargo ? [] : finBase(B, g)), below(B, '#d3d7d8', [[0, T(B, -0.8)], [B.L * 0.4, T(B, -0.8)], [B.tailX, T(B, -0.65)], [B.L, T(B, 0.2)]]), img('CPA_em', cargo ? 5.2 : B.d1 - 2.05 * r * 0.62, cargo ? T(B, -0.05) : B.win - 0.72 * r, 0.5 * r, { mir: 'L' }),
				cargo ? seq(B.d1 + 0.6 * r, T(B, 0.16), ii('CPA_tx', 0.28 * r, { c: g, gap: 0.2 * r }), item('CARGO', g, 0.28 * r, { f: 'Georgia', st: 0 })) : title(B, ii('CPA_tx', 0.24 * r, { c: g })), reg(B, cargo ? 'B-LJF' : 'B-LRD', g), poly(g, [[B.tailX + 0.4 * r, B.zTop + 1], [B.tailX + 1.2 * r, T(B, 0.9)], [B.L + 1, T(B, 0.9)], [B.L + 1, B.zTop + 1]])],
			fin: [fill(g), img('CPA_em', f.cx + 0.06 * f.w, f.cz + 0.14 * f.w, 1.25 * f.w, { c: '#f4f5f4', mir: 'L' })],
			engine: [fill('#f4f5f4')],
		};
	},
	martinair(B) {
		const r = B.r, f = B.fin, red = '#e2231a', navy = '#1b2a66';
		return {
			base: '#f6f6f5', tip: '#f6f6f5',
			skin: [fill('#f6f6f5'), behind(B, red, [[B.tailX - 1.9 * r, B.zBot - 0.5], [B.tailX - 0.5 * r, T(B, 0.0)], [B.tailX + 1.2 * r, B.zTop + 1]]), img('MPH_em', B.d1 + 0.5 * r, T(B, 0.02), 0.56 * r, { mir: 'R' }),
				seq(B.d1 + 1.15 * r, T(B, -0.06), ii('MPH_tx', 0.36 * r, { gap: 0.18 * r }), item('CARGO', '#17375e', 0.34 * r, { st: 0, k: 1.15 })), reg(B, 'PH-MPS', navy), band('#f6f6f5', [[B.tailX + 0.2 * r, T(B, -0.6)], [B.tailX + 3.2 * r, B.zTop + 1]], 0.22 * r)],
			fin: [fill(red), band('#f6f6f5', [[f.x0 - 0.5, f.z0 - 0.4], [f.cx + 0.9 * f.w, f.z1]], 0.1 * f.w), band('#f6f6f5', [[f.x0 + 0.55 * f.w, f.z0 - 0.4], [f.cx + 1.3 * f.w, f.z1]], 0.1 * f.w)],
			engine: [],
		};
	},
	silkway(B) {
		const r = B.r, f = B.fin, bl = '#17398f', red = '#e30613';
		const edge = [[0, B.nose - 0.45 * r], [B.L * 0.14, T(B, -0.62)], [B.L * 0.36, T(B, -0.5)], [B.L * 0.56, T(B, -0.3)], [B.tailX - 1.2 * r, T(B, 0.16)], [B.tailX + 0.2 * r, B.zTop + 1]];
		return {
			base: '#f6f6f6', tip: bl,
			skin: [fill('#f6f6f6'), poly(bl, [...smooth(edge), [B.L + 2, B.zTop + 1], [B.L + 2, B.zBot - 1], [0, B.zBot - 1]]), band(red, edge.slice(0, 5).map(p => [p[0], p[1] + 0.1 * r]), [0.02, 0.07 * r, 0.09 * r, 0.07 * r, 0.02]),
				seq(B.d1 + 0.5 * r, T(B, 0.06), item('SILKWAY', bl, 0.4 * r, { f: 'Arial', st: 3, gap: 0.16 * r }), item('WEST', '#7d8790', 0.22 * r, { f: 'Arial', st: 1 })), img('AZG_wave', B.d1 + 2.3 * r, T(B, -0.06), 0.14 * r), reg(B, 'VQ-BVB', '#f6f6f6')],
			fin: [fill(bl), seq(f.cx - 0.2 * f.w, f.cz - 0.02 * f.w, item('SW', '#f6f6f6', 0.26 * f.w, { f: 'Arial', st: 3, k: 1.15 })), img('AZG_wave', f.cx + 0.1 * f.w, f.cz - 0.15 * f.w, 0.14 * f.w, { c: '#f6f6f6' }), img('AZG_wave', f.cx + 0.1 * f.w, f.cz - 0.25 * f.w, 0.14 * f.w)],
			engine: [],
		};
	},
	emirates(B) {
		const f = B.fin, w = '#f7f6f4';
		return { base: w, tip: w, skin: [fill(w), layer(B.key + '_UAE_skin'), seq(8.65, B.key === 'a359' ? 5.92 : 5.64, ii('UAE_tx', 2.17, { c: '#a67c3e' })), seq(B.rear - 1.0 * B.r, B.tz, item('A6-EPQ', '#26272a', 0.12 * B.r)), ...doors(B)], fin: [fill(w), layer(B.key + '_UAE_fin')], engine: [fill(w), ...engText(B, 'Emirates', '#a67c3e', { w: 0.45, cap: 0.17, f: 'Georgia' })] };
	},
	qatar(B) {
		const g = '#c3c5c3';
		return { base: g, tip: g, skin: [fill(g), below(B, '#f2f2f1', [[0, B.nose - 0.02 * B.r], [B.L * 0.1, T(B, -0.16)], [B.tailX, T(B, -0.16)], [B.L, T(B, -0.16)]]), layer(B.key + '_QTR_skin'), seq(B.d1 + 0.5 * B.r, B.win - 0.34 * B.r, ii('QTR_tx', 1.1 * B.r, { c: '#651a3c', gap: 0.5 * B.r }), ii('QTR_ar', 0.46 * B.r, { c: '#651a3c', dz: 0.56 * B.r })), reg(B, 'A7-BEE', '#26272a'), ...doors(B, '#8e9294')], fin: [fill(g), layer(B.key + '_QTR_fin')], engine: [fill(g)] };
	},
	american(B) {
		const s = '#cfd2d4';
		return { base: s, tip: s, skin: [fill(s), layer(B.key + '_AAL_skin'), img('AAL_em', B.d1 + 0.75 * B.r, B.win + 0.04 * B.r, 0.92 * B.r, { mir: 'L' }), seq(B.d1 + 1.25 * B.r, B.win - 0.24 * B.r, ii('AAL_tx', 0.76 * B.r)), seq(B.rear - 0.5 * B.r, B.tz, item('N839AA', '#3f4c59', 0.11 * B.r)), ...doors(B, '#f3f4f5')], fin: [fill(s), layer(B.key + '_AAL_fin')], engine: [fill(s)] };
	},
	british(B) {
		const r = B.r, f = B.fin, navy = '#0a2a66', red = '#d61f26', w = '#f4f4f2', v = FV(B);
		return {
			base: w, tip: navy,
			skin: [fill(w), below(B, navy, [[0, B.nose - 0.3 * r], [1.0 * r, B.nose - 0.16 * r], [3 * r, T(B, -0.2)], [B.L * 0.35, T(B, -0.2)], [B.tailX - 2 * r, T(B, -0.26)], [B.tailX + 1.0 * r, T(B, -0.5)], [B.L, T(B, -0.6)]]), title(B, ii('BAW_tx', 0.26 * r, { c: navy })), img('BAW_rb', 6.35, B.roll(7.42), 0.62, { mir: 'L' }), reg(B, 'G-STBK', navy), poly(red, [[B.L - 0.75 * r, B.zBot], [B.L - 0.75 * r, B.zTop], [B.L + 1, B.zTop], [B.L + 1, B.zBot]]), ...doors(B)],
			fin: [fill(w), area(red, [v(0.1, 0.55), v(0.5, 0.70), v(0.75, 0.80), v(1.1, 0.79)], [v(0.1, 0.43), v(0.45, 0.50), v(0.7, 0.57), v(1.1, 0.55)]), area(navy, [v(0.40, 0.335), v(0.58, 0.39), v(0.72, 0.43), v(1.1, 0.44)], [v(0.40, 0.335), v(0.58, 0.28), v(0.72, 0.23), v(1.1, 0.10)]), area(red, [v(0.16, 0.20), v(0.40, 0.27), v(0.62, 0.17), v(0.95, -0.02)], [v(0.0, 0.1), v(0.36, 0.02), v(0.6, -0.04), v(0.95, -0.12)])],
			engine: [fill(navy)],
		};
	},
	eva(B) {
		const r = B.r, f = B.fin, g = '#00a650', dk = '#00402c', o = '#f15a22';
		const edge = [[0, B.nose - 0.3 * r], [1.4 * r, T(B, -0.36)], [B.L * 0.3, T(B, -0.36)], [B.tailX - 2 * r, T(B, -0.34)], [B.tailX, T(B, -0.05)], [B.L, T(B, 0.5)]];
		return {
			base: '#f6f7f5', tip: g,
			skin: [fill('#f6f7f5'), poly(g, [[B.tailX - 2.2 * r, B.zTop + 1], [B.tailX - 1.0 * r, T(B, 0.45)], [B.tailX - 0.2 * r, T(B, 0.0)], [B.L + 1, T(B, 0.2)], [B.L + 1, B.zTop + 1]]), below(B, dk, edge), band(o, edge.map(p => [p[0], p[1] + 0.03 * r]), 0.06 * r), title(B, ii('EVA_tx', 0.27 * r, { c: g, gap: 0.3 * r }), item('長榮航空', g, 0.28 * r, { f: 'Microsoft JhengHei', ref: '長' })), reg(B, 'B-16718', '#1f2a25'), ...doors(B)],
			fin: [fill(g), disc('#ffffff', f.cx + 0.08 * f.w, f.cz + 0.1 * f.w, 0.47 * f.w), ring(o, f.cx + 0.08 * f.w, f.cz + 0.1 * f.w, 0.47 * f.w, 0.03 * f.w), ...[-0.32, 0.32].map(k => band(o, [[f.cx + (0.08 + k) * f.w, f.cz - 0.24 * f.w], [f.cx + (0.08 + k * 1.35) * f.w, f.cz + 0.1 * f.w], [f.cx + (0.08 + k) * f.w, f.cz + 0.44 * f.w]], 0.02 * f.w)), img('EVA_gl', f.cx + 0.08 * f.w, f.cz + 0.1 * f.w, 0.94 * f.w)],
			engine: [fill('#f6f7f5'), ...engImg(B, 'EVA_tx', 0.11, { c: g })],
		};
	},
	united(B) {
		const r = B.r, f = B.fin, bl = '#0f2fb5', sky = '#1f8ceb';
		const edge = [[0, T(B, -0.28)], [B.L * 0.1, T(B, -0.36)], [B.L * 0.35, T(B, -0.55)], [B.L * 0.6, T(B, -0.52)], [B.tailX, T(B, -0.25)], [B.L, T(B, 0.45)]];
		return {
			base: '#f5f6f8', tip: bl,
			skin: [fill('#f5f6f8'), ...finBase(B, '#1650d8'), below(B, '#c7cbd0', edge), band(bl, edge, [0.05 * r, 0.1 * r, 0.14 * r, 0.12 * r, 0.14 * r, 0.3 * r]), title(B, ii('UAL_tx', 0.36 * r, { c: bl })), reg(B, 'N24976', bl), ...doors(B)],
			fin: [fill('#0a1f86'), poly(bl, [[f.x0 - 1, f.z0 - 1], [f.x1 + 1, f.z0 - 1], [f.x1 + 1, f.cz + 0.2 * f.w], [f.x0 - 1, f.cz + 0.2 * f.w]]), poly('#1650d8', [[f.x0 - 1, f.z0 - 1], [f.x1 + 1, f.z0 - 1], [f.x1 + 1, f.cz - 0.3 * f.w], [f.x0 - 1, f.cz - 0.3 * f.w]]), img('UAL_wh', f.cx + 0.1 * f.w, f.cz + 0.12 * f.w, 1.75 * f.w, { c: sky })],
			engine: [fill(bl)],
		};
	},
	latam(B) {
		const r = B.r, f = B.fin, ind = '#1b0a68', cor = '#e8114b', v = FV(B);
		return {
			base: '#f6f6f6', tip: ind,
			skin: [fill('#f6f6f6'), ...finBase(B, ind), poly(ind, [[B.tailX - 2.9 * r, B.zBot - 0.5], [B.tailX - 1.0 * r, T(B, -0.2)], [B.tailX + 1.2 * r, T(B, 0.62)], [B.tailX + 3.2 * r, T(B, 0.66)], [B.tailX + 1.4 * r, T(B, -0.1)], [B.tailX - 0.9 * r, B.zBot - 0.5]]), poly(cor, [[B.tailX - 0.6 * r, B.zBot - 0.5], [B.tailX + 1.6 * r, T(B, -0.1)], [B.tailX + 3.2 * r, T(B, 0.5)], [B.tailX + 3.9 * r, T(B, 0.5)], [B.tailX + 2.2 * r, T(B, -0.2)], [B.tailX + 0.3 * r, B.zBot - 0.5]]),
				title(B, ii('LAN_em', 0.46 * r, { gap: 0.14 * r, dz: -0.1 * r }), ii('LAN_tx', 0.28 * r)), reg(B, 'CC-BGM', ind), ...doors(B)],
			fin: [fill('#f6f6f6'), poly(ind, [v(0.05, -0.1), v(0.62, 0.52), v(1.1, 0.64), v(1.1, 0.36), v(0.75, 0.24), v(0.42, -0.1)]), poly(cor, [v(0.48, 0.42), v(0.74, 0.70), v(1.1, 0.80), v(1.1, 0.66), v(0.66, 0.56)]), poly(ind, [v(0.66, 0.66), v(0.84, 0.90), v(1.1, 1.02), v(1.1, 0.83), v(0.78, 0.74)]), poly(cor, [v(0.5, -0.1), v(0.8, 0.2), v(1.1, 0.32), v(1.1, 0.14), v(0.72, -0.1)])],
			engine: [fill('#f6f6f6'), ...engImg(B, 'LAN_em', 0.28)],
		};
	},
	lot(B) {
		const r = B.r, f = B.fin, n = '#14296b';
		const big = 0.8 * r;
		return {
			base: '#f5f5f5', tip: n,
			skin: [fill('#f5f5f5'), seq(B.d1 + 0.3 * r, B.win - 0.62 * r, ii('LOT_big', big, { c: n, gap: 0.12 * r }), ii('LOT_pl', 0.17 * r, { c: n, dz: B.tz - B.win + 0.64 * r })), reg(B, B.key === 'e190' ? 'SP-LMB' : 'SP-LSF', n), ...finBase(B, n), ...(B.top ? [band('#d8232a', B.top.map(q => [q[0], q[1] + 0.1]), 0.04 * r)] : [band('#d8232a', [[B.tailX + 0.2 * r, T(B, 0.9)], [B.L, T(B, 0.72)]], 0.05 * r)]), ...doors(B)],
			fin: [fill(n), img('LOT_cr', f.cx + 0.1 * f.w, f.cz + 0.1 * f.w, 1.0 * f.w, { c: '#f5f5f5', mir: 'R' })],
			engine: [fill('#f5f5f5'), ...engImg(B, 'LOT_big', 0.26, { c: n })],
		};
	},
	wizz(B) {
		const r = B.r, f = B.fin, p = '#c6007e', b = '#5b1c7a', w = '#f7f6f7', v = FV(B);
		return {
			base: w, tip: p,
			skin: [fill(w), poly(b, [[-1, B.zBot - 1], [B.L * 0.34, B.zBot - 1], [B.L * 0.42, T(B, -0.1)], [B.L * 0.56, B.zTop + 1], [-1, B.zTop + 1]]), poly(p, [[-1, B.zBot - 1], [B.L * 0.24, B.zBot - 1], [B.L * 0.31, T(B, -0.1)], [B.L * 0.36, T(B, 0.4)], [B.L * 0.4, B.zTop + 1], [-1, B.zTop + 1]]), title(B, item('wizzair.com', '#ffffff', 0.3 * r, { f: 'Trebuchet MS', st: 1, ref: 'i' })), img('WZZ_tx', B.L * 0.62, B.win - 0.28 * r, 0.82 * r), reg(B, 'HA-LXD', b)],
			fin: [fill(w), poly(p, [v(-0.1, -0.1), v(0.2, -0.1), v(0.62, 0.52), v(1.1, 0.95), v(1.1, 1.1), v(-0.1, 1.1)]), poly(b, [v(0.2, -0.1), v(0.62, 0.52), v(1.1, 0.95), v(1.1, 0.62), v(0.66, 0.18), v(0.46, -0.1)])],
			engine: [fill(p), ...engText(B, 'wizzair.com', '#ffffff', { w: 0.5, cap: 0.13, f: 'Trebuchet MS', ref: 'i' })],
		};
	},
	lufthansa(B) {
		const r = B.r, f = B.fin, n = '#05164d';
		return {
			base: '#f5f6f7', tip: '#f5f6f7',
			skin: [fill('#f5f6f7'), behind(B, n, [[B.L - 1.4 * r, B.zBot - 0.5], [B.tailX + 1.6 * r, T(B, 0.1)], [B.tailX + 0.2 * r, T(B, 0.6)], [B.tailX - 1.2 * r, B.zTop + 1]]), title(B, ii('DLH_tx', 0.34 * r, { c: n })), reg(B, 'D-AIWC', n)],
			fin: [fill(n), img('DLH_em', f.cx + 0.1 * f.w, f.cz + 0.1 * f.w, 1.0 * f.w, { c: '#f5f6f7', mir: 'R' })],
			engine: [fill('#f5f6f7'), ...engImg(B, 'DLH_em', 0.34, { c: n, mir: 'R' })],
		};
	},
	sas(B) {
		const r = B.r, f = B.fin, b = '#00106e', s = '#ecebe8', g = '#b4b0a8';
		return {
			base: s, tip: b,
			skin: [fill(s), behind(B, b, [[B.tailX - 1.6 * r, B.zBot - 0.5], [B.tailX - 0.6 * r, T(B, 0.0)], [B.tailX + 0.5 * r, B.zTop + 1]]), seq(B.d1 + 0.35 * r, B.win - 0.6 * r, ii('SAS_tx', 1.05 * r, { c: g })), seq(B.rear - 3.6 * r, B.tz, item('Scandinavian', '#8b8984', 0.2 * r, { f: 'Segoe UI', st: 0, ref: 'S' })), reg(B, 'SE-ROX', '#8b8984')],
			fin: [fill(b), img('SAS_tx', f.cx + 0.06 * f.w, f.cz + 0.02 * f.w, 0.44 * f.w, { c: '#f2f1ee' })],
			engine: [fill(s), ...engText(B, 'Scandinavian', '#8b8984', { w: 0.5, cap: 0.12, f: 'Segoe UI', st: 0, ref: 'S' })],
		};
	},
	chinaeastern(B) {
		const r = B.r, f = B.fin, b = '#1c1f86', red = '#e50012';
		return {
			base: '#f7f7f6', tip: '#f7f7f6',
			skin: [fill('#f7f7f6'), title(B, ii('CES_cn', 0.34 * r, { gap: 0.22 * r }), ii('CES_en', 0.22 * r)), reg(B, 'B-5902', b), area(red, [[B.rear - 3 * r, B.zBot - 0.3], [B.tailX - 1.5 * r, T(B, -0.3)], [B.tailX + 1 * r, T(B, 0.45)], [B.L, T(B, 0.8)]], [[B.rear - 1.6 * r, B.zBot - 0.3], [B.tailX - 1.0 * r, T(B, -0.45)], [B.tailX + 1.2 * r, T(B, 0.25)], [B.L, T(B, 0.7)]]), area(b, [[B.rear - 1.2 * r, B.zBot - 0.3], [B.tailX - 0.8 * r, T(B, -0.55)], [B.tailX + 1.4 * r, T(B, 0.15)], [B.L, T(B, 0.65)]], [[B.rear + 0.4 * r, B.zBot - 0.3], [B.tailX - 0.2 * r, T(B, -0.72)], [B.tailX + 1.7 * r, T(B, 0.0)], [B.L, T(B, 0.55)]])],
			fin: [fill('#f7f7f6'), img('CES_em', f.cx + 0.1 * f.w, f.cz + 0.12 * f.w, 0.9 * f.w, { mir: 'R' })],
			engine: [fill('#f7f7f6'), ...engImg(B, 'CES_em', 0.26, { mir: 'R' })],
		};
	},
	chinaairlines(B) {
		const r = B.r, f = B.fin, b = '#2b3a7c', lav = '#b7b3d6';
		return {
			base: '#f6f5f7', tip: b,
			skin: [fill('#f6f5f7'), below(B, lav, [[0, B.nose + 0.12 * r], [1.2 * r, T(B, -0.28)], [B.L * 0.2, T(B, -0.44)], [B.L * 0.42, T(B, -0.66)], [B.tailX, T(B, -0.6)], [B.L, T(B, 0.25)]]), area(b, [[0, B.nose + 0.1 * r], [1.4 * r, T(B, -0.3)], [B.L * 0.2, T(B, -0.48)], [B.L * 0.36, T(B, -0.64)]], [[0, B.nose - 0.45 * r], [1.4 * r, T(B, -0.75)], [B.L * 0.18, T(B, -0.78)], [B.L * 0.36, T(B, -0.64)]]), title(B, ii('CAL_tx', 0.26 * r, { c: '#26315f' })), reg(B, 'B-18317', '#26315f')],
			fin: [fill('#dcd8ec'), poly('#c3bde0', [[f.x0 - 1, f.z0 - 1], [f.x1 + 1, f.z0 - 1], [f.x1 + 1, f.cz - 0.2 * f.w], [f.x0 - 1, f.cz - 0.2 * f.w]]), img('CAL_em', f.cx + 0.1 * f.w, f.cz + 0.1 * f.w, 0.98 * f.w)],
			engine: [fill('#f6f5f7')],
		};
	},
	airtransat(B) {
		const r = B.r, f = B.fin, b = '#1b2a63', t = '#00aeef';
		return {
			base: '#f6f7f7', tip: b,
			skin: [fill('#f6f7f7'), seq(B.d1 + 0.4 * r, B.tz - 0.06 * r, ii('TSC_tx', 0.42 * r, { c: b })), reg(B, 'C-GKTS', b), poly(b, [[B.tailX + 0.2 * r, B.zTop + 1], [B.tailX + 1.6 * r, T(B, 0.82)], [B.L + 1, T(B, 0.75)], [B.L + 1, B.zTop + 1]])],
			fin: [fill('#12468c'), poly(b, [[f.x0 - 1, f.cz + 0.2 * f.w], [f.x1 + 1, f.cz + 0.5 * f.w], [f.x1 + 1, f.z1 + 1], [f.x0 - 1, f.z1 + 1]]), poly('#0f6bb5', [[f.x0 - 1, f.z0 - 1], [f.x1 + 1, f.z0 - 1], [f.x1 + 1, f.cz - 0.1 * f.w], [f.x0 - 1, f.cz - 0.5 * f.w]]), img('TSC_em', f.cx + 0.08 * f.w, f.cz + 0.1 * f.w, 1.2 * f.w, { c: '#5fd0ff' })],
			engine: [fill('#f6f7f7'), ...engImg(B, 'TSC_em', 0.3, { c: t })],
		};
	},
	thai(B) {
		const r = B.r, f = B.fin, p = '#4a2a91', gold = '#e8a91c', mag = '#d0368f';
		const wave = (a, b2, c) => area(c, [[B.L * 0.44, T(B, 1.02 - a)], [B.L * 0.58, T(B, 0.78 - a)], [B.L * 0.72, T(B, 0.2 - a)], [B.L * 0.84, T(B, -0.35 - a)]], [[B.L * 0.40, T(B, 1.02 - a)], [B.L * 0.55, T(B, 0.78 - a - b2)], [B.L * 0.68, T(B, 0.15 - a - b2)], [B.L * 0.84, T(B, -0.35 - a)]]);
		return {
			base: '#f6f5f6', tip: p,
			skin: [fill('#f6f5f6'), behind(B, p, [[B.tailX - 1.2 * r, T(B, -0.36)], [B.tailX - 2.6 * r, T(B, 0.2)], [B.L * 0.62, T(B, 0.75)], [B.L * 0.5, B.zTop + 1]]), poly('#f6f5f6', [...smooth([[B.L * 0.47, B.zTop + 1], [B.L * 0.6, T(B, 0.72)], [B.L * 0.74, T(B, 0.1)], [B.L * 0.9, T(B, -0.3)]]), ...smooth([[B.L * 0.64, B.zTop + 1], [B.L * 0.72, T(B, 0.8)], [B.L * 0.8, T(B, 0.2)], [B.L * 0.9, T(B, -0.3)]]).reverse()]),
				area(p, [[B.L * 0.45, T(B, 1.05)], [B.L * 0.58, T(B, 0.72)], [B.L * 0.7, T(B, 0.05)], [B.L * 0.86, T(B, -0.42)]], [[B.L * 0.37, T(B, 1.05)], [B.L * 0.5, T(B, 0.6)], [B.L * 0.64, T(B, -0.25)], [B.L * 0.86, T(B, -0.42)]]), area(mag, [[B.L * 0.47, T(B, 1.05)], [B.L * 0.6, T(B, 0.72)], [B.L * 0.73, T(B, 0.05)], [B.L * 0.87, T(B, -0.4)]], [[B.L * 0.45, T(B, 1.05)], [B.L * 0.585, T(B, 0.7)], [B.L * 0.705, T(B, 0.05)], [B.L * 0.87, T(B, -0.4)]]), area(gold, [[B.L * 0.52, T(B, 1.05)], [B.L * 0.64, T(B, 0.72)], [B.L * 0.76, T(B, 0.08)], [B.L * 0.88, T(B, -0.38)]], [[B.L * 0.47, T(B, 1.05)], [B.L * 0.6, T(B, 0.72)], [B.L * 0.73, T(B, 0.05)], [B.L * 0.88, T(B, -0.38)]]),
				title(B, ii('THA_em', 0.46 * r, { gap: 0.12 * r, dz: -0.1 * r, mir: 'R' }), ii('THA_tx', 0.32 * r)), reg(B, 'HS-THF', '#f6f5f6')],
			fin: [fill(p), poly('#6a3fb0', [[f.x0 - 1, f.z0 - 1], [f.cx + 0.2 * f.w, f.z0 - 1], [f.cx + 1.0 * f.w, f.z1], [f.cx + 0.4 * f.w, f.z1]]), img('THA_em', f.cx + 0.1 * f.w, f.cz + 0.1 * f.w, 0.98 * f.w, { mir: 'R' })],
			engine: [fill('#f6f5f6'), ...engImg(B, 'THA_em', 0.28, { mir: 'R' })],
		};
	},
	vietnam(B) {
		const r = B.r, f = B.fin, t = '#0a5482', gold = '#dfa01e', cream = '#e9dfc2';
		const edge = [[0, B.nose - 0.35 * r], [1.2 * r, T(B, -0.4)], [B.L * 0.2, T(B, -0.28)], [B.L * 0.5, T(B, -0.26)], [B.tailX, T(B, -0.2)], [B.L, T(B, 0.4)]];
		return {
			base: t, tip: t,
			skin: [fill(t), below(B, cream, edge), area(gold, edge.map(p => [p[0], p[1] + 0.05 * r]), [[0, B.nose - 0.36 * r], [1.2 * r, T(B, -0.44)], [B.L * 0.2, T(B, -0.36)], [B.L * 0.5, T(B, -0.42)], [B.tailX, T(B, -0.3)], [B.L, T(B, 0.38)]]), title(B, ii('HVN_tx', 0.36 * r, { c: '#f3efe2', gap: 0.2 * r }), ii('HVN_em', 0.34 * r, { c: gold })), reg(B, 'VN-A887', '#f3efe2')],
			fin: [fill(t), img('HVN_em', f.cx + 0.02 * f.w, f.cz - 0.12 * f.w, 1.1 * f.w, { c: gold })],
			engine: [fill(t)],
		};
	},
	austrian(B) {
		const r = B.r, f = B.fin, red = '#d81e05', v = FV(B);
		return {
			base: '#f6f6f5', tip: red,
			skin: [fill('#f6f6f5'), below(B, '#dfe3e6', [[0, T(B, -0.75)], [B.L * 0.4, T(B, -0.75)], [B.tailX, T(B, -0.6)], [B.L, T(B, 0.2)]]), title(B, ii('AUA_ar', 0.4 * r * B.th * 1.2, { mir: 'L', gap: 0.1 * r }), ii('AUA_tx', 0.4 * r * B.th * 1.2)), reg(B, 'OE-LWM', '#6b6b6b'), poly(red, [[B.tailX + 0.4 * r, B.zTop + 1], [B.tailX + 1.4 * r, T(B, 0.75)], [B.L + 1, T(B, 0.55)], [B.L + 1, B.zTop + 1]]), ...doors(B)],
			fin: [fill(red), poly('#f6f6f5', [v(-0.1, 0.10), v(0.5, 0.36), v(1.1, 0.62), v(1.1, 0.36), v(0.6, 0.12), v(0.2, -0.1), v(-0.1, -0.1)]), img('AUA_ar', f.cx + 0.02 * f.w, f.cz + 0.02 * f.w, 0.36 * f.w, { mir: 'L', rot: 0 })],
			engine: [fill(red), ...engText(B, 'austrian.com', '#f6f6f5', { w: 0.5, cap: 0.11, ref: 'i' })],
		};
	},
	airdolomiti(B) {
		const r = B.r, f = B.fin, t = '#009090', v = FV(B);
		return {
			base: '#f6f6f5', tip: t,
			skin: [fill('#f6f6f5'), band(t, [[3.4 * r, T(B, 0.02)], [4.8 * r, T(B, 0.1)], [6.2 * r, T(B, 0.02)], [5.4 * r, T(B, -0.2)], [3.6 * r, T(B, -0.28)], [1.6 * r, T(B, -0.3)]], [0.03 * r, 0.06 * r, 0.07 * r, 0.07 * r, 0.06 * r, 0.03 * r]), area(t, [[B.L * 0.34, T(B, -0.1)], [B.L * 0.6, T(B, -0.28)], [B.tailX - 0.6 * r, T(B, -0.05)], [B.tailX + 0.6 * r, B.zTop + 1]], [[B.L * 0.34, T(B, -0.1)], [B.L * 0.62, T(B, -0.42)], [B.tailX, T(B, -0.35)], [B.L + 1, T(B, 0.1)]]), behind(B, t, [[B.tailX + 0.4 * r, T(B, -0.3)], [B.tailX + 0.0 * r, T(B, 0.3)], [B.tailX + 0.5 * r, B.zTop + 1]]),
				title(B, ii('DLA_em', 0.3 * r * B.th * 1.3, { gap: 0.08 * r }), ii('DLA_tx', 0.28 * r * B.th * 1.3)), reg(B, 'I-ADJR', '#33414a'), ...doors(B)],
			fin: [fill(t), poly('#0a7078', [v(0.3, -0.1), v(1.1, -0.1), v(1.1, 0.5), v(0.75, 0.3)]), img('DLA_em', f.cx + 0.04 * f.w, f.cz + 0.12 * f.w, 0.75 * f.w, { c: '#f6f6f5' })],
			engine: [fill('#f6f6f5'), ...engImg(B, 'DLA_em', 0.24)],
		};
	},
	helvetic(B) {
		const r = B.r, f = B.fin, red = '#da291c';
		const s = 0.34 * f.w, q = 0.11 * f.w, cx = f.cx + 0.02 * f.w, cz = f.cz + 0.14 * f.w;
		return {
			base: '#f7f7f6', tip: '#f7f7f6',
			skin: [fill('#f7f7f6'), seq(B.d1 + 0.6 * r, B.win - 0.5 * r, ii('OAW_tx', 0.85 * r, { c: '#5f6468' })), behind(B, red, [[B.L - 0.6 * r, B.zBot], [B.tailX + 1.6 * r, T(B, 0.1)], [B.tailX + 0.2 * r, T(B, 0.5)], [B.tailX - 0.6 * r, B.zTop + 1]]), reg(B, 'HB-AZE', '#5f6468'), ...doors(B)],
			fin: [fill(red), poly('#ffffff', [[cx - q, cz - s], [cx + q, cz - s], [cx + q, cz - q], [cx + s, cz - q], [cx + s, cz + q], [cx + q, cz + q], [cx + q, cz + s], [cx - q, cz + s], [cx - q, cz + q], [cx - s, cz + q], [cx - s, cz - q], [cx - q, cz - q]])],
			engine: [fill('#f7f7f6')],
		};
	},
	flyone(B) {
		const r = B.r, f = B.fin, b = '#203c94', n = '#14246b';
		return {
			base: '#f7f7f7', tip: b,
			skin: [fill('#f7f7f7'), seq(B.d1 + 0.45 * r, B.tz - 0.14 * r, ii('FIE_tx', 0.5 * r)), seq(B.d1 + 0.45 * r, B.win - 0.5 * r, ii('FIE_ar', 0.22 * r)), seq(B.rear - 4.2 * r, B.tz, item('flyone.eu', b, 0.2 * r, { f: 'Arial', st: 1, ref: 'l' })), area(b, [[B.L * 0.56, B.zBot - 0.2], [B.L * 0.72, T(B, -0.6)], [B.tailX + 1 * r, T(B, 0.1)], [B.L, T(B, 0.75)]], [[B.L * 0.66, B.zBot - 0.2], [B.L * 0.8, T(B, -0.6)], [B.tailX + 2 * r, T(B, -0.05)], [B.L, T(B, 0.45)]]), reg(B, 'EK-32008', n)],
			fin: [fill('#f7f7f7'), img('FIE_em', f.cx - 0.02 * f.w, f.cz + 0.06 * f.w, 1.75 * f.w, { mir: 'R' })],
			engine: [fill(b)],
		};
	},
};

// Corendon: de 747 PH-BFB bij het Corendon Village Hotel in Badhoevedorp (foto's Wikimedia Commons). Een passagiers-747-400,
// dus op de vrachtromp ramen en vijf deuren per kant geschilderd. De motoren worden rood met een eigen materiaal (geen motorvlak op de 747).
A.corendon = B => {
	const r = B.r, red = '#e2242b', org = '#f39a1e', w = '#f6f6f5', v = FV(B);
	// plekken op de 747-400 (PH-BFB); op de 747-8-romp (stretch) is hij 4,1 m voor en 1,5 m achter de vleugel langer
	const X = x => B.stretch ? (x < 15 ? x : x < 45 ? x + 4.1 : x + 5.6) * B.L / 76.3 : x;
	const doorX = [[7.9, 8.95], [17.1, 18.15], [30.4, 31.45], [43.0, 44.05], [53.2, 54.2]].map(([a, b]) => [X(a), X(a) + 1.05]);
	const runs = [[5.2, 7.5], [9.4, 16.8], [18.6, 30.0], [31.9, 42.6], [44.5, 52.8], [54.6, 58.6]].map(([a, b]) => [X(a), X(b)]);
	const wz = B.win - 0.15, ww = 0.24, wh = 0.36, dz0 = B.win - 1.5, dz1 = B.win + 0.5;
	const windows = runs.flatMap(([a, b]) => Array.from({ length: Math.floor((b - a) / 0.51) + 1 }, (_, i) => a + i * 0.51).flatMap(x => [
		poly('#30353b', [[x - ww / 2, wz - wh / 2 + ww / 2], [x + ww / 2, wz - wh / 2 + ww / 2], [x + ww / 2, wz + wh / 2 - ww / 2], [x - ww / 2, wz + wh / 2 - ww / 2]]),
		disc('#30353b', x, wz - wh / 2 + ww / 2, ww / 2), disc('#30353b', x, wz + wh / 2 - ww / 2, ww / 2)]));
	const finBox = [[B.fin.x0 - 1, B.fin.z0 - 1], [B.fin.x1 + 1, B.fin.z0 - 1], [B.fin.x1 + 1, B.fin.z1 + 1], [B.fin.x0 - 1, B.fin.z1 + 1]];
	// rood naar oranje onder de staart: van de onderkant van de staartkegel schuin omhoog naar achteren
	const tx = k => B.tailX + k * (B.L - B.tailX), tzr = h => B.zc + h * r / 3.35;
	const rear = [[tx(0.084), B.zBot - 1], [tx(0.196), tzr(-1.15)], [tx(0.307), tzr(0.45)], [tx(0.503), tzr(1.55)], [tx(0.726), tzr(2.65)], [B.L + 1, tzr(3.45)], [B.L + 1, B.zBot - 1]];
	return {
		base: w, tip: red,
		skin: [fill(w), below(B, '#e1e4e7', [[0, T(B, -0.85)], [B.L * 0.5, T(B, -0.85)], [B.tailX, T(B, -0.72)], [B.L, T(B, 0.1)]]),
			...windows, ...doors(B, '#a7adb3', doorX.map(([a, b]) => [a, b, dz0, dz1])),
			grad(red, org, rear, [tx(0.22), tzr(0.75)], [tx(0.84), tzr(0.75)]),
			seq(X(22.5), B.win - 2.05, ii('CND_em', 2.6, { dz: -0.15, gap: -0.25 }), ii('CND_tx', 1.9)), reg(B, 'PH-BFB', '#5a5f64')],
		fin: [grad(red, org, finBox, v(0.615, 0.59), v(0.963, 0.12)), img('CND_tx', ...v(0.647, 0.477), 1.45, { c: '#ffffff', rot: 58 })],
		engine: [],
	};
};

// KLM 100 jaar: de 787-10 PH-BKA "Oranjebloesem" (2019). Gewone KLM-beschildering met tussen deur 1 en 2 het logo van 100 jaar:
// een witte 1, twee ringen (wit op blauw, blauw op de witte buik), kroon en KLM in de eerste, "Royal Dutch Airlines" door de tweede,
// en een rood-wit-blauw lint erdoor. Nagemeten op een foto (Wikimedia Commons, 52 px per meter, streep op y 195)
A.klm100 = B => {
	const base = A.klm(B, { reg: 'PH-BKA', noTitle: true });
	const r = B.r, blue = '#009bde', w = '#ffffff';
	const bs = B.flat.win - 0.28 * r, S = dz => B.roll(bs + dz);
	const X = px => B.d1 + (px - 38) / 572 * (B.d2 - B.d1), Z = py => S((195 - py) / 52);
	const P = (px, py) => [X(px), Z(py)];
	// wat boven de streep ligt (wit) en wat eronder (blauw): punten op de streep geplet
	const cut = (pts, up) => pts.map(([x, z]) => [x, up ? Math.max(z, B.win - 0.28 * r) : Math.min(z, B.win - 0.28 * r)]);
	const ringPts = (cx, cy, rx, ry, t) => {
		const out = [], inn = [];
		for (let i = 0; i <= 72; i++) { const a = 2 * Math.PI * i / 72; out.push(P(cx + rx * Math.cos(a), cy + ry * Math.sin(a))); inn.push(P(cx + (rx - t) * Math.cos(a), cy + (ry - t) * Math.sin(a))); }
		return [...out, ...inn.reverse()];
	};
	const ring = (cx, cy, rx, ry, t) => { const p = ringPts(cx, cy, rx, ry, t); return [poly(w, cut(p, true)), poly(blue, cut(p, false))]; };
	const one = [P(41, 240), P(61, 240), P(61, 62), P(45, 62), P(14, 84), P(14, 98), P(41, 82)];
	const lint = [[68, 92], [100, 150], [140, 185], [200, 197], [270, 192], [345, 175], [430, 163], [492, 168], [522, 190], [521, 212]];
	const strip = (c, dy) => band(c, lint.map(([x, y]) => P(x, y + dy)), (Z(0) - Z(7.5)) || 0.14);
	const klmH = Z(72) - Z(132), textCap = Z(112) - Z(128);
	base.skin.push(...ring(194, 147, 106, 92, 15), ...ring(412, 147, 112, 92, 15), poly(w, cut(one, true)), poly(blue, cut(one, false)),
		img('KLM_all', X(184), (Z(72) + Z(132)) / 2, klmH, { c: w }),
		seq(X(262), Z(130), item('Royal Dutch Airlines', w, textCap, { f: 'Segoe UI Semibold', st: 0, ref: 'H' })),
		strip('#c8102e', -7.5), strip(w, 0), strip('#21468b', 7.5));
	return base;
};

// type, ICAO-code, ontwerp
const LIST = [
	['b738', 'KLM', B => A.klm(B)], ['b738', 'THY', A.turkish], ['b738', 'PGT', A.pegasus],
	['b744', 'CLX', A.cargolux], ['b744', 'GTI', A.atlas], ['b744', 'UPS', A.ups], ['b744', 'CPA', B => A.cathay(B, true)], ['b744', 'MPH', A.martinair], ['b744', 'AZG', A.silkway], ['b744', 'CND', A.corendon],
	['b77w', 'UAE', A.emirates], ['b77w', 'QTR', A.qatar], ['b77w', 'BAW', A.british], ['b77w', 'EVA', A.eva],
	['b789', 'AAL', A.american], ['b789', 'UAL', A.united], ['b789', 'LOT', A.lot], ['b789', 'LAN', A.latam], ['b789', 'K100', A.klm100],
	['a320', 'WZZ', A.wizz], ['a320', 'DLH', A.lufthansa], ['a320', 'SAS', A.sas], ['a320', 'FIE', A.flyone],
	['a333', 'KLM', B => A.klm(B, { reg: 'PH-AKD' })], ['a333', 'THY', A.turkish], ['a333', 'CES', A.chinaeastern], ['a333', 'CAL', A.chinaairlines], ['a333', 'TSC', A.airtransat],
	['a359', 'KLM', B => A.klm(B, { reg: 'PH-KLA' })], ['a359', 'CPA', B => A.cathay(B)], ['a359', 'DLH', A.lufthansa], ['a359', 'UAE', A.emirates], ['a359', 'THA', A.thai], ['a359', 'HVN', A.vietnam],
	['e190', 'KLC', B => A.klm(B, { name: 'cityhopper', reg: 'PH-EZK' })], ['e190', 'LOT', A.lot], ['e190', 'AUA', A.austrian], ['e190', 'DLA', A.airdolomiti], ['e190', 'OAW', A.helvetic],
];
module.exports = { LIST };

// ---------------------------------------------------------------- staart en titel van een bestaand model overnemen
function layers(binDir) {
	const OUT = path.join(__dirname, 'textures', 'layers');
	fs.mkdirSync(OUT, { recursive: true });
	const hex = c => c;
	const SRC = {
		AAL: { bin: 'aal777', zc: 5.83, r: 3.2, win: 6.24, d1: 7.26, tail: 56, finZ: 9.2, col: { 20: [191, 189, 180], 21: [171, 170, 169], 22: [153, 2, 0], 23: [198, 8, 0], 25: [172, 0, 0], 43: [24, 75, 113], 44: [23, 37, 68], 45: [29, 106, 159], 46: [159, 159, 162], 47: [255, 255, 255], 18: [252, 255, 255], 24: [63, 76, 89], 26: [221, 29, 22], 27: [204, 204, 204], 28: [173, 14, 10], 29: [35, 176, 250], 30: [193, 193, 193], 31: [158, 158, 158], 32: [178, 178, 178], 33: [20, 142, 218], 34: [39, 85, 136], 35: [17, 100, 170], 36: [165, 165, 165], 37: [16, 110, 184], 38: [188, 26, 28], 40: [140, 1, 2], 41: [186, 19, 15], 42: [169, 23, 25] }, titleX: [0, 0], tailSlots: [18, 20, 21, 22, 23, 25, 43, 44, 45, 46, 47], k: 0.9 },
		QTR: { bin: 'qtr350', zc: 5.89, r: 3.02, win: 6.48, d1: 7.28, tail: 54.5, finZ: 8.9, col: { 21: [117, 35, 67], 22: [162, 163, 169], 29: [102, 102, 102] }, titleX: [0, 0], tailSlots: [21, 22], k: 1 },
		UAE: { bin: 'uae380', zc: 6.7, r: 4.15, win: 7.9, d1: 9.0, tail: 44, finZ: 10.9, col: { 5: [166, 124, 62], 15: [222, 26, 22], 18: [8, 8, 9], 19: [31, 126, 73] }, titleX: [10, 33], latin: [0, 0], titleSlots: [5], tailSlots: [15, 18, 19], k: 1 },
	};
	const fit = (E, z) => { let i = 0; while (i < E.length - 2 && z > E[i + 1][0]) i++; const t = (z - E[i][0]) / (E[i + 1][0] - E[i][0]); return [E[i][1] + (E[i + 1][1] - E[i][1]) * t, E[i][2] + (E[i + 1][2] - E[i][2]) * t]; };
	for (const [type, code] of [['b789', 'AAL'], ['b77w', 'QTR'], ['b77w', 'UAE'], ['a359', 'UAE']]) {
		const B = BODIES[type], s = SRC[code], S = px.loadBin(path.join(binDir, s.bin + '.bin')), D = px.loadBin(path.join(binDir, B.bin + '.bin'));
		// kielvlakken van bron en doel: hoogte 0..1 en van voor- naar achterrand 0..1
		const top = M => { let z = 0; for (const q of M) for (const p of q.M) if (Math.abs(p[1]) < 1) z = Math.max(z, p[2]); return z; };
		const sTop = top(S), dTop = top(D), sBase = s.finZ, dBase = B.fin.z0 + 0.6 + (B.flat.zTop - B.fin.z0 - 0.6) * 0.9;
		const zs = (a, b) => Array.from({ length: 9 }, (_, i) => a + (b - a) * (0.06 + 0.86 * i / 8));
		const sE = px.finEdges(S, (i, m) => m.every(p => Math.abs(p[1]) < 0.9 && p[0] > s.tail + 1), zs(sBase, sTop));
		const dE = px.finEdges(D, (i, m) => m.every(p => Math.abs(p[1]) < 0.9 && p[0] > B.tailX - 1), zs(dBase, dTop));
		const kz = (dTop - dBase) / (sTop - sBase), k = B.r / s.r * s.k;
		const finMap = ([x, z]) => { const u = (z - sBase) / (sTop - sBase), zz = dBase + u * (dTop - dBase), [a, b] = fit(sE, z), [c, d] = fit(dE, zz); return [c + (x - a) / (b - a) * (d - c), zz]; };
		const bx = fit(sE, sBase), tx = fit(dE, dBase);
		const rearMap = ([x, z]) => [tx[0] + (x - bx[0]) * k, dBase + (z - sBase) * k];
		const titleMap = ([x, z]) => [B.d1 + 0.35 * B.r + (x - s.titleX[0]) * k, B.flat.win + (z - s.win) * k + (code === 'UAE' ? 0.12 * B.r : code === 'AAL' ? 0.02 * B.r : 0.05 * B.r)];
		const around2 = ([x, z]) => [x, B.roll(z)];
		for (const left of [true, false]) {
			const skin = [], fin = [];
			for (const part of S) {
				if (!s.col[part.i]) continue;
				for (const t of part.T) {
					const m = t.map(q => part.M[q]), c = [0, 1, 2].map(q => (m[0][q] + m[1][q] + m[2][q]) / 3);
					if (left ? c[1] < -0.02 : c[1] > 0.02) continue;
					if (Math.abs(c[1]) > 4.6) continue;
					const col = s.col[part.i];
					if (s.tailSlots.includes(part.i) && c[0] > s.tail) {
						fin.push({ p: m.map(p => finMap([p[0], p[2]])), c: col });
						skin.push({ p: m.map(p => around2(rearMap([p[0], p[2]]))), c: col });
					} else if ((!s.titleSlots || s.titleSlots.includes(part.i)) && c[0] > s.titleX[0] - 0.4 && c[0] < s.titleX[1] + 0.4) {
						// rechts leest de titel andersom: het blok begint dan achteraan; het model heeft daar zijn eigen letters
						const q = m.map(p => around2(titleMap([p[0], p[2]])));
						if (code !== 'UAE' || c[0] > 25.9) skin.push({ p: q, c: col });
					}
				}
			}
			const n = type + '_' + code, sd = left ? '_left' : '_right';
			px.writePng(path.join(OUT, n + '_skin' + sd + '.png'), px.layer(ATLAS.SKIN_LEFT[2], ATLAS.SKIN_LEFT[3], { x0: 0, x1: B.L, z0: B.zBot, z1: B.zTop }, left, skin));
			px.writePng(path.join(OUT, n + '_fin' + sd + '.png'), px.layer(ATLAS.FIN_LEFT[2], ATLAS.FIN_LEFT[3], B.fin, left, fin));
		}
		console.log('laag', type, code);
	}
}
if (require.main === module) {
	if (process.argv[2]) layers(process.argv[2]);
	const jobs = LIST.map(([type, code, design]) => {
		const B = BODIES[type];
		return { name: type + '_' + code, body: { L: B.L, zTop: B.zTop, zBot: B.zBot, fin: B.fin, engine: B.engine }, ...design(B) };
	});
	fs.writeFileSync(path.join(__dirname, 'jobs.json'), '﻿' + JSON.stringify({ atlas: ATLAS, jobs }));
	console.log(jobs.length, 'beschilderingen');
}
