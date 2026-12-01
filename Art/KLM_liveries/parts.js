// Knipt de logo's in losse stukken (embleem, tekst): logos/parts/<naam>.png, met de verhouding breedte/hoogte in parts.json
const fs = require('fs'), path = require('path'), { readPng, writePng, cutOut } = require('./pixels.js');
const D = path.join(__dirname, 'logos');
const CUTS = {
	THY_em: ['THY', [0, 0, 0.29, 1]], THY_tx: ['THY2', [0.185, 0, 1, 1]], PGT_tx: ['PGT', [0, 0, 1, 1]], CLX_em: ['CLX', [0, 0, 0.235, 0.7]], CLX_tx: ['CLX', [0.26, 0.2, 0.765, 0.62]],
	GTI_at: ['GTI', [0, 0.4, 0.44, 1]], GTI_ai: ['GTI', [0.44, 0.4, 0.7, 1]], GTI_gl: ['GTI', [0.715, 0, 1, 1]], UPS_em: ['UPS', [0, 0, 1, 0.9]], CPA_em: ['CPA', [0, 0, 0.125, 1]], CPA_tx: ['CPA', [0.14, 0, 1, 1]],
	EVA_tx: ['EVA', [0, 0.45, 0.715, 1]], UAL_tx: ['UAL', [0, 0, 0.76, 1]], UAL_gl: ['UAL', [0.785, 0, 0.984, 1]],
	LOT_big: ['LOT', [0, 0.19, 1, 1]], LOT_pl: ['LOT', [0, 0, 0.66, 0.16]], WZZ_tx: ['WZZ', [0, 0, 1, 1]], SAS_tx: ['SAS', [0, 0, 1, 1]], CES_em: ['CES', [0, 0, 0.29, 1]], CES_cn: ['CES', [0.31, 0, 1, 0.56]], CES_en: ['CES', [0.31, 0.6, 1, 1]],
	TSC_em: ['TSC', [0, 0, 0.197, 1]], TSC_tx: ['TSC', [0.2, 0, 1, 1]], AUA_tx: ['AUA', [0, 0, 0.73, 1]], AUA_ar: ['AUA', [0.735, 0, 1, 1]], DLA_em: ['DLA', [0, 0, 0.249, 1]], DLA_tx: ['DLA', [0.258, 0, 1, 1]], OAW_tx: ['OAW', [0, 0, 1, 1]],
	LAN_em: ['LAN', [0, 0, 0.16, 1]], LAN_tx: ['LAN', [0.19, 0, 1, 1]], THA_em: ['THA', [0, 0, 0.325, 1]], THA_tx: ['THA', [0.335, 0, 1, 1]], HVN_em: ['HVN', [0, 0, 0.206, 1]], HVN_tx: ['HVN', [0.208, 0, 1, 1]],
	BAW_rb: ['BAW', [0.585, 0, 1, 0.7], 0, { clear: [0, 0.5, 0.825, 1] }], BAW_tx: ['BAW2', [0, 0, 1, 1]], DLH_em: ['DLH', [0, 0, 1, 1]], DLH_tx: ['DLH2', [0.25, 0, 1, 1]], CAL_em: ['CAL', [0.04, 0, 0.197, 1]], CAL_tx: ['CAL', [0.198, 0, 1, 1]], AZG_wave: ['AZG', [0.38, 0, 1, 0.19]], AZG_tx: ['AZG', [0, 0.1, 0.99, 0.74]],
	KLM_all: ['KLM', [0, 0, 1, 1]], 
	CND_em: ['CND', [0, 0, 0.29, 0.97]], CND_tx: ['CND', [0.255, 0.31, 1, 0.82], 0, { clear: [0, 0, 0.29, 0.43] }],
	MPH_em: ['MPH', [0, 0, 0.303, 1]], MPH_tx: ['MPH', [0.308, 0, 1, 1]], FIE_tx: ['FIE', [0.05, 0.35, 0.737, 0.7]], FIE_ar: ['FIE', [0.05, 0.705, 0.4, 0.84]], FIE_em: ['FIE', [0.5, 0, 1, 1], 0, { clear: [0, 0, 0.7365, 0.72], key: (r, g) => (140 - g) / 60 }],
	AAL_tx: ['AAL', [0, 0, 0.455, 1]], AAL_em: ['AAL', [0.827, 0, 0.983, 1]], UAE_tx: ['UAE', [0, 0.7, 1, 1], 0, { clear: [0.455, 0, 0.66, 0.722] }], UAE_ar: ['UAE', [0.3, 0, 0.71, 0.72], 0, { clear: [0.3, 0.7, 0.46, 1] }],
	QTR_tx: ['QTR', [0, 0.1, 0.676, 0.86], 0, { clear: [0.156, 0.74, 1, 1] }], QTR_ar: ['QTR', [0.452, 0.755, 0.69, 1]], QTR_or: ['QTR', [0.68, 0, 1, 1]],
	GTI_gold: ['GTI', [0.715, 0, 1, 1], 0, { key: (r, g, b) => (r - b - 60) / 90 }], UAL_wh: ['UAL', [0.785, 0, 0.984, 1], 0, { key: (r, g) => (Math.min(r, g) - 60) / 150 }],
	EVA_gl: ['EVA', [0.796, 0.145, 0.935, 0.83], 1], LOT_cr: ['LOT', [0.37, 0.415, 0.516, 0.76], 1],
};
fs.mkdirSync(path.join(D, 'parts'), { recursive: true });
const ratio = {}, cache = {};
for (const [name, [src, box, round, o = {}]] of Object.entries(CUTS)) {
	try {
		const im = cache[src] || (cache[src] = (p => { if (src !== 'FIE') p.h -= 120; return p; })(readPng(path.join(D, src + '.png'))));
		const im2 = o.clear || o.key ? { w: im.w, h: im.h, d: Buffer.from(im.d) } : im;
		if (o.clear) for (let y = Math.floor(o.clear[1] * im.h); y < Math.min(im.h, o.clear[3] * im.h); y++) for (let x = Math.floor(o.clear[0] * im.w); x < Math.min(im.w, o.clear[2] * im.w); x++) im2.d[(y * im.w + x) * 4 + 3] = 0;
		if (o.key) for (let i = 0; i < im.w * im.h * 4; i += 4) im2.d[i + 3] *= Math.max(0, Math.min(1, o.key(im2.d[i], im2.d[i + 1], im2.d[i + 2])));
		const c = cutOut(im2, box, round);
		writePng(path.join(D, 'parts', name + '.png'), c);
		ratio[name] = Math.round(c.w / c.h * 1000) / 1000;
	} catch (e) { console.log(name, e.message); }
}
fs.writeFileSync(path.join(D, 'parts.json'), JSON.stringify(ratio, null, 1));
console.log(Object.keys(ratio).length, 'stukken');
