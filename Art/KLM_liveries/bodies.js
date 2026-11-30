// De kale rompen: per type welk deel van het model verf krijgt, en de maten waar de beschilderingen zich aan houden.
// x = meters van de neus, y = naar bakboord, z = hoogte. Verfvlak = materiaal PAINT, met alles in één textuur (ATLAS).
const ATLAS = {
	w: 4096, h: 2048,
	SKIN_LEFT: [0, 0, 4096, 640], SKIN_RIGHT: [0, 640, 4096, 640], FIN_LEFT: [0, 1280, 768, 768], FIN_RIGHT: [768, 1280, 768, 768],
	ENGINE_LEFT: [1536, 1280, 768, 768], ENGINE_RIGHT: [2304, 1280, 768, 768], TIP: [3072, 1280, 512, 512],
};
const inside = (v, a, b) => v > a && v < b;
// band van een wiel: ring tussen r0 en r1 om een van de assen
const wheel = (x, z, axles, r0, r1) => axles.some(a => inside(Math.hypot(x - a[0], z - a[1]), r0, r1));
// De hoogte langs de ronding van de romp gemeten in plaats van recht van opzij: letters en logo's rekken dan niet uit richting het dak.
// Tot 60 graden precies de booglengte, daarboven een vaste helling. wrap: false = de 747, die heeft platte zijkanten
function around(B) {
	if (B.wrap === false) return z => z;
	return z => { const t = (z - B.zc) / B.r, a = Math.abs(t); return B.zc + B.r * Math.sign(t) * (a <= 0.866 ? Math.asin(a) : Math.asin(0.866) + (a - 0.866) * 2); };
}
// zc/r = midden en straal van de romp, win = hoogte van de ramen, d1/d2 = achterkant deur 1 en voorkant deur 2, rear = plek voor tekst achterop
const BODIES = {
	b738: {
		tz: 4.36, th: 1, yc: 0.25,
		bin: 'b738', source: '/Game/Datasmith/Vliegtuigen/737-8_Transavia/737-8_Transavia/Geometries/Group_219', mesh: 'SM_Body_B738',
		L: 40.2, zTop: 5.75, zBot: 1.0, zc: 3.41, r: 2.03, win: 3.95, nose: 2.87, d1: 5.25, d2: 32.0, rear: 25.6, tailX: 28.8, tailZ: 4.2, tailBot: [[27, 1.4], [30, 1.9], [33, 2.55], [36, 3.2], [38.7, 3.7]],
		doors: [[4.4, 5.18, 2.92, 4.63], [32.1, 32.85, 2.92, 4.63]],
		fin: { x0: 28.6, x1: 40.3, z0: 5.0, z1: 12.8, cx: 36.35, cz: 8.4, w: 3.3 }, engine: { x0: 12.8, x1: 19.0, z0: 0.3, z1: 3.2, yMin: 3.4, yMax: 6.8, cx: 15.6, cz: 1.75 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y - 0.25);
			if ([0, 3, 5].includes(s) && z > 5.4 && x > 28.4 && ay < 0.9) return 'FIN';
			if (ay > 16.4 && (s === 3 || s === 5)) return 'TIP';
			if (s === 3 && inside(x, 36.3, 38.3) && z > 5.15 && ay < 0.4) return 'FIN';
			if ([3, 5, 0].includes(s) && inside(ay, 3.4, 6.9) && inside(x, 12.9, 18.6) && z < 3.1) return 'ENGINE';
			if (s === 13 && ay > 4.5) return 'DECAL';
			if (s === 23) return 'TYRE';
			if (s === 3 && inside(x, 4.1, 5.0) && inside(z, 2.8, 4.7)) return 'SKIN';                       // deur rechtsvoor
			if (s === 13 && inside(x, 17.1, 17.8) && inside(z, 3.2, 4.3)) return 'SKIN';                     // nooduitgang rechts
			if (s === 0 && x < 4.7 && z < 1.9 && ay < 1.0) return 'SKIN';
			if (s === 0 && x < 1.0 && ay < 0.6) return 'SKIN';                                              // neus
			if (ay > 2.1 || z > 5.6) return null;
			if ([7, 5, 10, 19, 6, 8].includes(s)) return 'SKIN';
			if (s === 3) return z < 5.3 && x > 6 ? 'SKIN' : null;
			if (s === 0) return inside(x, 6, 27.5) && inside(z, 2.8, 4.9) && ay > 1.2 ? 'SKIN' : null;
			return null;
		},
	},
	a320: {
		tz: 4.98, th: 1,
		bin: 'a320ib', source: '/Game/staticmeshplane/A320IBERIA', mesh: 'SM_Body_A320',
		L: 37.45, zTop: 6.35, zBot: 1.3, zc: 3.92, r: 2.1, win: 4.55, nose: 3.26, d1: 5.6, d2: 29.1, rear: 23.4, tailX: 28.2, tailZ: 5.0, tailBot: [[25, 1.85], [28, 2.35], [31, 3.0], [34, 3.8], [37.4, 4.7]],
		doors: [[4.55, 5.53, 3.55, 5.68], [29.2, 30.1, 3.55, 5.68]],
		fin: { x0: 28.0, x1: 37.6, z0: 5.7, z1: 12.1, cx: 34.1, cz: 8.5, w: 2.9 }, engine: { x0: 11.8, x1: 17.4, z0: 0.4, z1: 3.1, yMin: 4.3, yMax: 7.3, cx: 14.2, cz: 1.75 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if ([0, 3, 4, 5, 6].includes(s) && z > 6.02 && x > 27.8 && ay < 0.8) return 'FIN';
			if (ay > 15.5 && [3, 4, 5, 21].includes(s)) return 'TIP';
			if (s === 4 && inside(ay, 4.2, 7.6) && x < 18 && z < 3.2) return 'ENGINE';
			if ((s === 3 || s === 6) && inside(ay, 4.2, 7.6) && x < 18 && z < 3.2) return 'DECAL';              // IBERIA EXPRESS op de motor
			if (s === 5 && inside(x, 26.5, 29.0) && z > 5.85 && ay < 0.7) return 'SKIN';                        // voor het kielvlak
			if (s === 3 && inside(x, 12.3, 20.6) && inside(z, 1.9, 3.5) && inside(ay, 2.0, 2.3)) return 'SKIN';  // bij de vleugel
			if (s === 13 && x < 5.5 && z < 2.4 && ay < 1.2) return 'SKIN';                                      // neuswielklep
			if (ay > 2.15 || z > 6.3) return null;
			if ([3, 4, 6, 7, 8].includes(s)) return 'SKIN';
			if (s === 5) return x < 4.4 && z > 3.6 ? 'SKIN' : null;
			return null;
		},
	},
	b744: {
		tz: 6.0, th: 1, wrap: false,
		fans: [12.04, 21.495].map((y, i) => ({ x: 24.27 + i * 9, y, z: i ? 3.09 : 2.285, R: 1.165, hub: 0.36, n: 34, depth: 0.2, spin: 0.5 })),
		bin: 'b744cal', source: '/Game/staticmeshplane/747chinaairlinescargo', mesh: 'SM_Body_B744F',
		L: 70.9, zTop: 10.7, zBot: 1.4, zc: 5.75, r: 3.35, win: 6.6, nose: 5.55, d1: 9.2, d2: 53.0, rear: 46.5, tailX: 53.0, tailZ: 8.2, tailBot: [[46, 2.6], [52, 3.6], [58, 4.9], [64, 6.6], [69, 7.9]],
		doors: [[7.9, 8.95, 5.1, 7.1], [53.2, 54.2, 5.1, 7.1]],
		fin: { x0: 52.5, x1: 71.2, z0: 9.2, z1: 19.9, cx: 63.9, cz: 13.2, w: 6.2 }, engine: null,
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if (z > 9.5 && x > 52.4 && ay < 0.9 && s !== 5 && s !== 4) return 'FIN';
			if (ay > 32.1 && [1, 2, 8, 9].includes(s)) return 'TIP';
			if ((s === 0 || s === 9) && inside(x, 20, 36) && inside(z, 2.7, 5.1) && ay < 3.68) return 'SKIN';
			if (ay > 3.45) return null;
			if ([0, 1, 2, 8, 9, 26, 51].includes(s)) return 'SKIN';
			return null;
		},
	},
	b77w: {
		ducts: [{ y: 9.40, z: 2.96, p: [[26.62, 1.535], [26.97, 1.525]] }],
		tz: 6.72, th: 1, top: [[57, 8.88], [59.5, 8.78], [61, 8.67], [62.5, 8.55], [64, 8.4], [65.5, 8.22], [67, 8.0], [68.5, 7.8], [70, 7.7], [71.5, 7.5], [74, 7.2]],
		bin: 'b77w', source: '/Game/Aircraft/Fleet/SM_KLM_B77W_HQ', mesh: 'SM_Body_B77W',
		L: 73.9, zTop: 9.2, zBot: 2.0, zc: 5.78, r: 3.14, win: 6.23, nose: 4.98, d1: 7.25, d2: 16.2, rear: 53.0, tailX: 59.0, tailZ: 7.4, tailBot: [[52, 2.65], [57, 3.0], [62, 3.75], [67, 4.9], [73.5, 6.2]],
		doors: [[5.86, 7.1, 5.1, 7.2], [16.25, 17.5, 5.1, 7.2], [32.1, 33.3, 5.1, 7.2], [45.6, 46.8, 5.1, 7.2], [58.8, 60.1, 5.1, 7.2]],
		fin: { x0: 59.0, x1: 74.2, z0: 8.2, z1: 18.4, cx: 67.4, cz: 11.6, w: 5.2 }, engine: { x0: 25.2, x1: 32.4, z0: 0.6, z1: 5.5, yMin: 7.2, yMax: 12.0, cx: 28.0, cz: 3.0 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if ([1, 3, 4].includes(s) && z > 8.98 && x > 58 && ay < 1.0) return 'FIN';
			if ((s === 1 || s === 4) && inside(ay, 7.0, 12.2) && inside(x, 25.0, 31.2) && z < 5.4) return 'ENGINE';
			if (s === 2 && ay > 20) return 'S00';                                                             // PH-BV. onder de vleugel
			if (s === 3 && inside(x, 60.5, 70) && z > 7.6 && ay < 0.6) return 'SKIN';                            // voet van het kielvlak
			if (ay > 3.35 || z > 9.0) return null;
			if ([4, 14, 15, 21].includes(s)) return 'SKIN';
			if (s === 1) return z > 8.95 ? null : 'SKIN';
			return null;
		},
	},
	b789: {
		tz: 6.34, th: 1, top: [[47.6, 7.95], [49.1, 7.9], [50.6, 7.77], [52.1, 7.6], [53.6, 7.36], [55.1, 7.12], [56.6, 6.83], [58.1, 6.58], [60.5, 6.2]],
		bin: 'b789', source: '/Game/Aircraft/Fleet/SM_KLM_B789_HQ', mesh: 'SM_Body_B789',
		L: 60.55, zTop: 8.35, zBot: 1.7, zc: 5.06, r: 3.02, win: 5.86, nose: 3.8, d1: 6.75, d2: 17.4, rear: 42.8, tailX: 48.6, tailZ: 6.0, tailBot: [[40, 2.1], [45, 2.5], [50, 3.4], [55, 4.5], [60, 5.4]],
		doors: [[5.42, 6.66, 4.78, 6.78], [17.5, 18.8, 4.78, 6.78], [34.5, 35.7, 4.78, 6.78], [48.5, 49.7, 4.78, 6.78]],
		fin: { x0: 48.4, x1: 60.8, z0: 7.4, z1: 16.6, cx: 55.4, cz: 10.4, w: 4.4 }, engine: { x0: 22.4, x1: 28.6, z0: 0.5, z1: 4.6, yMin: 7.2, yMax: 12.2, cx: 25.4, cz: 2.5 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if (s === 6 && z < 1.15) return 'TYRE';
			if (s === 23 && z < 1.36 && ay > 3.5) return 'TYRE';
			if (s === 12 && ay > 15) return 'S20';                                                            // PH-BH. onder de vleugel
			if (s === 6 && ((inside(x, 40, 43.1) && inside(z, 4.2, 4.6)) || (inside(x, 46.5, 48.7) && inside(z, 4.0, 4.8))) && ay > 2.2) return 'SKIN';
			if ([0, 2, 36].includes(s) && z > 8.12 && x > 48.2 && ay < 1.0) return 'FIN';
			if ((s === 0 || s === 2) && inside(ay, 6.8, 12.4) && inside(x, 22.0, 28.4) && z < 4.6) return 'ENGINE';
			if (ay > 3.05 || z > 8.2) return null;
			if ([0, 2, 3, 4, 5].includes(s)) return s === 0 && z > 7.97 && inside(x, 19.7, 22) ? null : 'SKIN';
			if (s === 36) return 'SKIN';
			return null;
		},
	},
	a333: {
		tz: 6.22, th: 1,
		fans: [{ x: 22.16, y: 9.215, z: 2.42, R: 1.37, hub: 0.42, n: 26, depth: 0.2, spin: 0.5 }],
		lips: [{ y: 9.215, z: 2.43, p: [[22.02, 1.592], [21.86, 1.585], [21.70, 1.568], [21.56, 1.530], [21.46, 1.492], [21.42, 1.462], [21.43, 1.436], [21.50, 1.414], [21.62, 1.402], [21.80, 1.394], [22.26, 1.388]] }],
		bin: 'a333', source: '/Game/staticmeshplane/a330airdelta', mesh: 'SM_Body_A333',
		L: 63.45, zTop: 8.2, zBot: 1.6, zc: 4.9, r: 2.82, win: 5.76, nose: 4.51, d1: 6.7, d2: 16.9, rear: 45.2, tailX: 49.8, tailZ: 7.0, tailBot: [[45, 2.2], [50, 3.15], [55, 4.65], [59, 5.95], [63, 6.95]],
		doors: [], white: true,
		fin: { x0: 49.5, x1: 63.8, z0: 7.6, z1: 16.4, cx: 57.85, cz: 10.7, w: 4.3 }, engine: { x0: 21.3, x1: 26.2, z0: 0.8, z1: 4.1, yMin: 7.2, yMax: 11.2, cx: 24.0, cz: 2.5 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if (s === 3 && z < 1.5) return 'TYRE';
			if (s === 15 && ay > 4 && wheel(x, z, [[30.58, 0.7], [32.325, 0.7]], 0.48, 0.73)) return 'TYRE';
			if ([0, 1, 2, 3, 4, 11].includes(s) && inside(x, 5.2, 8.3) && z < 2.5 && ay < 1.15) return s === 4 && z > 2.2 ? 'SKIN' : 'WIT';   // neuswielkleppen (3322 van Delta)
			if (s === 3 && inside(x, 20.9, 23.9) && z < 2.0 && ay < 1.2) return 'SKIN';                                             // Delta-logo onder de buik
			if (ay > 7.0) {
				if (s === 24) return 'LIP';
				if (s === 4 && x < 26.2 && z < 4.2) return 'ENGINE';
				return [0, 1, 2].includes(s) ? 'TIP' : null;
			}
			if ([0, 1, 2, 3].includes(s) && z > 7.75 && x > 49.4 && ay < 0.9) return 'FIN';
			if (ay > 3.1) return null;
			if (s === 4 || s === 14) return z > 7.98 && inside(x, 35, 45) ? null : 'SKIN';
			if (s === 0 && z > 1.6 && x > 1) return inside(x, 5.4, 7.4) && z < 2.6 && ay < 1.2 ? null : 'SKIN';
			if (s === 1 || s === 2) return 'SKIN';
			if (s === 3 && z > 2.0 && (x < 1.6 || inside(z, 5.4, 7.3) || (inside(x, 3, 6.4) && z < 2.9))) return 'SKIN';
			return null;
		},
	},
	a359: {
		ducts: [{ y: 10.15, z: 3.43, p: [[23.95, 1.665], [24.5, 1.66], [25.38, 1.65], [25.4, 0.02]] }],
		tz: 6.98, th: 1, top: [[52, 8.58], [54.1, 8.45], [55.6, 8.32], [57.1, 8.2], [58.6, 8.05], [60.1, 7.93], [61.6, 7.79], [63.1, 7.6], [64.6, 7.25], [66.5, 7.0]],
		bin: 'a359', source: '/Game/staticmeshplane/a350finnair', mesh: 'SM_Body_A359',
		L: 66.48, zTop: 9.3, zBot: 2.2, zc: 5.9, r: 3.02, win: 6.49, nose: 4.5, d1: 7.4, d2: 18.0, rear: 46.6, tailX: 53.6, tailZ: 7.4, tailBot: [[46, 2.9], [51, 3.3], [56, 4.4], [61, 5.6], [66, 6.6]],
		doors: [[6.07, 7.26, 5.37, 7.46], [18.1, 19.3, 5.37, 7.46]],
		fin: { x0: 53.0, x1: 66.9, z0: 8.2, z1: 17.8, cx: 60.3, cz: 11.6, w: 4.5 }, engine: { x0: 23.4, x1: 29.4, z0: 1.3, z1: 5.5, yMin: 8.0, yMax: 12.4, cx: 26.4, cz: 3.4 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y);
			if (s === 3) return 'WIT';                                                                          // rode puntjes
			if (s === 14 && ay > 8) return 'S02';                                                                // OH-LWA onder de vleugel
			if ((s === 14 || s === 27) && inside(x, 2.4, 2.75) && z > 6.95 && ay < 0.4) return 'SKIN';            // WA op de neus
			if (ay > 29.8 && (s === 1 || s === 5) && z > 7.7) return 'TIP';
			if (ay > 7.0) return s === 12 && x < 29.4 ? 'ENGINE' : null;
			if (s === 1 && inside(x, 51.8, 62.5) && inside(z, 7.2, 8.5) && ay < 0.6) return 'SKIN';               // voet van het kielvlak
			if ([1, 5].includes(s) && z > 8.35 && x > 52.8 && ay < 0.9) return 'FIN';
			if (ay > 3.2) return null;
			if (s === 27) return z > 8.98 && inside(x, 40, 50) ? null : 'SKIN';
			if ([5, 28, 29, 30].includes(s)) return 'SKIN';
			if (s === 14 && inside(x, 46, 53) && inside(z, 5.3, 7.4)) return 'SKIN';
			if (s === 1 && inside(z, 5.3, 7.55) && ay > 1.9) return 'SKIN';
			return null;
		},
	},
	e190: {
		tz: 4.13, th: 0.62, yc: 0.05,
		fans: [{ x: 11.29, y: 4.82, z: 1.28, R: 0.64, hub: 0.2, n: 24, depth: 0.07, spin: 0.24 }],
		bin: 'e190', mirror: true, source: '/Game/Datasmith/Vliegtuigen/KLM_Cityhopper/KLM_Cityhopper/Geometries/Group_281', mesh: 'SM_Body_E190',
		L: 32.6, zTop: 5.3, zBot: 1.2, zc: 3.32, r: 1.61, win: 3.89, nose: 2.47, d1: 4.5, d2: 25.2, rear: 20.4, tailX: 24.6, tailZ: 4.2, tailBot: [[20, 1.8], [23, 1.95], [26, 2.3], [29, 2.9], [32.4, 3.6]],
		doors: [[3.62, 4.36, 2.72, 4.32], [25.35, 26.0, 2.95, 4.32]],
		fin: { x0: 24.2, x1: 32.9, z0: 4.8, z1: 9.9, cx: 29.5, cz: 6.8, w: 2.4 }, engine: { x0: 11.0, x1: 13.6, z0: 0.1, z1: 2.4, yMin: 3.6, yMax: 6.0, cx: 12.35, cz: 1.4 },
		classify(s, [x, y, z]) {
			const ay = Math.abs(y - 0.05);
			if (s === 0 && inside(x, 11.1, 13.6) && ay > 3.6 && z < 2.4) return 'ENGINE';
			if (s === 2 && ay > 3.1 && inside(x, 10.8, 11.5) && Math.hypot(ay - 4.82, z - 1.28) < 0.45) return 'SPIN';
			if (ay > 3.1) return s === 2 || (s === 9 && inside(x, 11.1, 13.6) && z < 2.4) ? 'ENGINE' : ay > 12.2 && s === 9 ? 'TIP' : null;
			if ([0, 2, 7, 11, 12, 13, 14].includes(s) && z > 4.95 && x > 24 && ay < 0.5) return 'FIN';
			if ([11, 12, 13, 14].includes(s)) return 'FIN';
			if (ay > 1.85) return null;
			if (s === 2 || s === 3) return 'SKIN';
			if (s === 1) return 'SKIN';
			if (s === 9 && ay > 0.4 && inside(z, 3.5, 4.9) && inside(x, 4, 9)) return 'SKIN';
			if (s === 5 && z > 1.3) return 'SKIN';
			if (s === 0 && inside(z, 1.7, 4.9) && x < 30) return 'SKIN';
			return null;
		},
	},
	// ---------------------------------------------------------------- modellen die hun eigen beschildering houden, alleen gerepareerd
	b738tra: { raw: true, bin: 'b738', source: '/Game/Datasmith/Vliegtuigen/737-8_Transavia/737-8_Transavia/Geometries/Group_219', mesh: 'SM_Fleet_B738_Transavia', classify: s => s === 23 ? 'TYRE' : null },
	b788nax: { raw: true, bin: 'b788nax', source: '/Game/staticmeshplane/787norwegian', mesh: 'SM_Fleet_B788_Norwegian', classify(s, [x, y, z]) {
		if (s === 14 && inside(x, 4.8, 5.9) && z < 1.0) return 'TYRE';
		return s === 24 && Math.abs(y) > 3.4 && wheel(x, z, [[27.245, 0.635], [28.825, 0.635]], 0.4, 0.68) ? 'TYRE' : null;
	} },
	a333dal: { raw: true, bin: 'a333', source: '/Game/staticmeshplane/a330airdelta', mesh: 'SM_Fleet_A333_Delta', classify(s, [x, y, z]) {
		const ay = Math.abs(y);
		if (s === 3 && z < 1.5) return 'TYRE';
		if (s === 15 && ay > 4 && wheel(x, z, [[30.58, 0.7], [32.325, 0.7]], 0.48, 0.73)) return 'TYRE';
		return s === 24 ? 'LIP' : null;
	} },
	a359sia: { raw: true, bin: 'a359sia', source: '/Game/staticmeshplane/a350singaporeairlines', mesh: 'SM_Fleet_A359_Singapore', classify: (s, [x, y, z]) => s === 3 || (s === 22 && inside(x, 18, 44) && z < 5.2 && Math.abs(y) < 4.3) ? 'WIT' : null },   // zwarte buik bij de vleugel
	a359qtr: { raw: true, bin: 'qtr350', source: '/Game/staticmeshplane/a350qatar', mesh: 'SM_Fleet_A359_Qatar', classify: s => s === 11 ? 'WIT' : null },   // rode puntjes
	a320ezy: { raw: true, yc: 17.05, bin: 'a320ez', source: '/Game/Datasmith/Vliegtuigen/A320_Easyjet/A320_Easyjet/Geometries/Group_294', mesh: 'SM_Fleet_A320_easyJet', classify: () => null,
		fans: [{ x: 10.36, y: 5.79, z: 1.59, R: 0.835, hub: 0.3, n: 36, depth: 0.1, spin: 0.36 }] },
	a320ibs: { raw: true, bin: 'a320ib', source: '/Game/staticmeshplane/A320IBERIA', mesh: 'SM_Fleet_A320_Iberia', classify: () => null },
	b738tui: { raw: true, yc: 0.25, bin: 'b738tui', source: '/Game/Datasmith/Vliegtuigen/737_TUI/737_TUI/Geometries/Group_281', mesh: 'SM_Fleet_B738_TUI', classify: () => null },
	a359fin: { raw: true, bin: 'a359', source: '/Game/staticmeshplane/a350finnair', mesh: 'SM_Fleet_A359_Finnair', classify: s => s === 3 ? 'WIT' : null },
	b744cal: { raw: true, bin: 'b744cal', source: '/Game/staticmeshplane/747chinaairlinescargo', mesh: 'SM_Fleet_B744_ChinaAirlines', classify: () => null },
};
// Ramen (donker glas) en fans/spinners per model: slot, of [slot, x0, x1, y, z, r] als het slot ook ergens anders zit
const GLASS = { a320ib: [1], a320ez: [10], a320vlg: [5], b738: [14, 17], b738tui: [10, 16], e190: [4], b789: [7], b788nax: [10], b77w: [19], a359: [24], a359sia: [40], qtr350: [24], a333: [12], b744cal: [47] };
const FANS = {
	a359: { FAN: [8], SPIN: [9, [1, 24.1, 25.1, 10.15, 3.43, 0.66]] }, a359sia: { FAN: [17], SPIN: [18, [12, 24.1, 25.1, 10.15, 3.43, 0.66]] }, qtr350: { FAN: [15], SPIN: [16, [0, 24.1, 25.1, 10.15, 3.43, 0.66]] },
	a320ib: { FAN: [16], SPIN: [17, [5, 12.25, 12.95, 5.8, 1.75, 0.45]] }, b738: { FAN: [30], SPIN: [32, 33] }, b738tui: { FAN: [46] },
	b789: { FAN: [14] }, b788nax: { FAN: [[32, 20.4, 20.8, 9.7, 2.3, 1.7]] }, b77w: { FAN: [10], SPIN: [[6, 26.1, 26.85, 9.4, 2.96, 0.62]] },
};
for (const B of Object.values(BODIES)) {
	const own = B.classify.bind(B), fans = Object.entries(FANS[B.bin] || {});
	B.classify = (s, c) => {
		if ((GLASS[B.bin] || []).includes(s)) return 'GLASS';
		for (const [kind, rules] of fans) for (const q of rules) if (q === s || (q[0] === s && inside(c[0], q[1], q[2]) && Math.hypot(Math.abs(c[1] - (B.yc || 0)) - q[3], c[2] - q[4]) < q[5])) return kind;
		return own(s, c);
	};
}
for (const [k, v] of [['a333dal', 'a333'], ['b744cal', 'b744']]) { BODIES[k].fans = BODIES[v].fans; BODIES[k].lips = BODIES[v].lips; }
module.exports = { ATLAS, BODIES, around };
