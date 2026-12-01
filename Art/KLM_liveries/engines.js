// Motoren: de buitenkant van de gondel blijft van het model (vorm, verf, logo's), de rest wordt nieuw gemaakt:
// inlaatrand, inlaat, fan met het echte aantal bladen, spinner met krul, bypass-uitgang, kern met uitlaat en uitlaatkegel.
// Maten in meters in het assenstelsel van build_bodies: x = vanaf de neus naar achter, y = naar bakboord, z = omhoog.
//   node engines.js info <map met .bin> <romp>   meet de motoren van een romp (as, straal, voor- en achterkant)

// Motortypes: bladen, spinner (spits 0..1 = kegel..koepel, lengte in fan-stralen), kern en uitlaatkegel in stralen van de uitgang
const TYPES = {
	// echte motoren: aantal fanbladen, naafstraal en koorde (in fan-stralen), spinner (lengte in fan-stralen, round 0 = kegel .. 1 = koepel,
	// metal = zilveren spinner), kern [straal begin, straal eind, lengte achter de gondel] en uitlaatkegel [straal, lengte] in stralen van de uitgang
	CFM56_7B: { name: 'CFM56-7B (737)', blades: 24, hub: 0.33, chord: 0.42, spin: 0.62, round: 0.12, metal: true, swirl: true, core: [0.64, 0.5, 0.95], plug: [0.3, 0.8] },
	CFM56_5B: { name: 'CFM56-5B (A320)', blades: 36, hub: 0.34, chord: 0.3, spin: 0.62, round: 0.12, metal: true, swirl: true, core: [0.64, 0.5, 0.9], plug: [0.3, 0.75] },
	CF34_10E: { name: 'CF34-10E (E190)', blades: 24, hub: 0.36, chord: 0.38, spin: 0.6, round: 0.2, swirl: true, core: [0.62, 0.5, 0.8], plug: [0.32, 0.7] },
	CF6_80E1: { name: 'CF6-80E1 (A330)', blades: 34, hub: 0.32, chord: 0.28, spin: 0.62, round: 0.15, metal: true, swirl: true, core: [0.64, 0.49, 1.0], plug: [0.31, 0.9] },
	CF6_80C2: { name: 'CF6-80C2 (747-400)', blades: 38, hub: 0.32, chord: 0.26, spin: 0.62, round: 0.15, metal: true, swirl: true, core: [0.65, 0.5, 1.0], plug: [0.31, 0.9] },
	PW4056: { name: 'PW4056 (747-400)', blades: 38, hub: 0.32, chord: 0.26, spin: 0.6, round: 0.2, metal: true, swirl: true, core: [0.64, 0.5, 0.95], plug: [0.3, 0.8] },
	PW4000: { name: 'PW4000 (747-400, A330)', blades: 34, hub: 0.32, chord: 0.28, spin: 0.6, round: 0.2, metal: true, swirl: true, core: [0.63, 0.5, 0.95], plug: [0.3, 0.8] },
	TRENT1000: { name: 'Trent 1000 (787)', blades: 20, hub: 0.3, chord: 0.5, spin: 0.72, round: 0.45, metal: true, core: [0.6, 0.45, 1.0], plug: [0.27, 0.85], chevrons: true },
	TRENTXWB: { name: 'Trent XWB (A350)', blades: 22, hub: 0.29, chord: 0.48, spin: 0.74, round: 0.5, metal: true, core: [0.6, 0.45, 0.95], plug: [0.27, 0.85] },
	GE90: { name: 'GE90-115B (777)', blades: 22, hub: 0.28, chord: 0.52, spin: 0.72, round: 0.08, swirl: true, core: [0.6, 0.45, 1.05], plug: [0.28, 0.9] },
	GENX: { name: 'GEnx (787, 747-8)', blades: 18, hub: 0.28, chord: 0.56, spin: 0.7, round: 0.08, swirl: true, core: [0.6, 0.45, 1.1], plug: [0.27, 0.95], chevrons: true },
	GP7200: { name: 'GP7200 (A380)', blades: 24, hub: 0.3, chord: 0.46, spin: 0.68, round: 0.2, swirl: true, core: [0.62, 0.47, 0.95], plug: [0.29, 0.85] },
};

// de as van een motor opzij: gespiegeld om het midden van de romp (yc: een model dat niet op y = 0 staat)
const axisY = (J, side) => (J.yc || 0) + side * (J.y - (J.yc || 0));
const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
const cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const dot = (a, b) => a[0] * b[0] + a[1] * b[1] + a[2] * b[2];

// Het profiel van de gondel om een as: per 10 cm de buitenstraal (mediaan over de richtingen, zo telt de pylon niet mee)
function profile(tris, J, side) {
	const cy = axisY(J, side), cz = J.z, bins = new Map();
	for (const t of tris) for (const p of t.m) {
		if (p[0] < J.x0 - 0.6 || p[0] > J.x1 + 4) continue;
		const r = Math.hypot(p[1] - cy, p[2] - cz);
		if (r > J.R * 1.35) continue;
		const b = Math.floor(p[0] / 0.1), a = Math.floor((Math.atan2(p[2] - cz, p[1] - cy) + Math.PI) / (2 * Math.PI) * 24) % 24;
		let q = bins.get(b);
		if (!q) bins.set(b, q = new Array(24).fill(0));
		q[a] = Math.max(q[a], r);
	}
	const out = new Map();
	for (const [b, q] of bins) {
		// mediaan over de richtingen behalve bovenin: daar zitten de pylon en de vleugel
		const low = q.filter((r, a) => r > 0 && !TOP(a)).sort((a, b) => a - b);
		if (low.length >= 8) out.set(b, low[Math.floor(low.length / 2)]);
	}
	return { P: out, Q: bins };
}
// richtingen 0..23 vanaf -y tegen de klok in; 14..22 = bovenkant (pylon)
const TOP = a => a >= 14 && a <= 22;
const angleBin = a => Math.floor((a + Math.PI) / (2 * Math.PI) * 24 + 24) % 24;

// Waar de gondel begint en ophoudt, en zijn stralen: voorkant = eerste plek waar hij > 70 % van zijn grootste straal is
function measure(tris, J, side) {
	const { P, Q } = profile(tris, J, side), keys = [...P.keys()].sort((a, b) => a - b);
	let Rmax = 0;
	for (const k of keys) if (k * 0.1 >= J.x0 - 0.2 && k * 0.1 <= J.x1 + 0.2) Rmax = Math.max(Rmax, P.get(k));
	const shell = keys.filter(k => k * 0.1 >= J.x0 - 0.4 && k * 0.1 <= J.x1 + 0.3 && P.get(k) > 0.7 * Rmax);
	const xIn = J.xIn || shell[0] * 0.1, xOut = J.xOut || (shell[shell.length - 1] + 1) * 0.1;
	const at = x => { let best = null; for (const k of keys) if (Math.abs(k * 0.1 + 0.05 - x) < 0.16 && (!best || P.get(k) > best)) best = P.get(k); return best || Rmax; };
	// buitenstraal in één richting (de gondel van de 737 is onder plat); bovenin de mediaan
	const atA = (x, a) => {
		const m = at(x), q = Q.get(Math.floor(x / 0.1));
		if (TOP(a) || !q || !(q[a] > 0.6 * m)) return m;
		return q[a];
	};
	const Rh = J.Rh || at(xIn + 0.08);
	// vorm van de inlaatrand per richting (1 = rond), wat gladgestreken
	const raw = Array.from({ length: 24 }, (_, a) => Math.min(1.08, Math.max(0.85, atA(xIn + 0.1, a) / Rh)));
	const shape = raw.map((_, a) => (raw[(a + 23) % 24] + 2 * raw[a] + raw[(a + 1) % 24]) / 4);
	return { P, Rmax, xIn, xOut, Rh, Re: J.Re || at(xOut - 0.08), at, atA, shape };
}

// De oude binnenkant en uitlaat weg: alles binnen de gondelwand en achter de uitgang binnen de uitgangsstraal
function removeInside(all, J, side, M) {
	const cy = axisY(J, side), cz = J.z, wall = J.wall || 0.92, T = TYPES[J.type];
	// achter de gondel: de oude kern en uitlaatkegel, tot ver achter de nieuwe; vooraan ook een oude schijf vlak voor de rand
	const tail = M.xOut + Math.max(4 * M.Re, (T.core[2] + T.plug[1]) * M.Re + 1.5), front = M.xIn - (J.front || 0.35);
	// in de inlaat (tot net achter de fan) mag de oude binnenwand ook weg: de nieuwe inlaat komt ervoor in de plaats
	const fanX = M.xIn + (J.inlet || 0.95) * M.Rh + 0.25 * M.Rh, inletWall = J.inletWall || 0.97;
	let n = 0;
	for (const t of all) {
		if (t.kind === 'DROP') continue;
		let inside = true;
		for (const p of t.m) {
			const r = Math.hypot(p[1] - cy, p[2] - cz);
			if (p[0] < front || p[0] > tail) { inside = false; break; }
			const R = p[0] < M.xIn ? Math.min(M.Rh * 0.9, M.atA(p[0], angleBin(Math.atan2(p[2] - cz, p[1] - cy))) * wall)
				: p[0] <= M.xOut ? M.atA(p[0], angleBin(Math.atan2(p[2] - cz, p[1] - cy))) * (p[0] < fanX ? Math.max(wall, inletWall) : wall)
				: M.Re * 0.985 * (1 - 0.25 * Math.min(1, (p[0] - M.xOut) / (tail - M.xOut)));
			if (r > R) { inside = false; break; }
		}
		// een platte schijf dwars op de as (oude fan, oude afdekking van de inlaat): weg als hij binnen de buitenkant ligt
		if (!inside) {
			const nn = cross(sub(t.m[1], t.m[0]), sub(t.m[2], t.m[0])), l = Math.hypot(...nn);
			if (l > 1e-9 && Math.abs(nn[0]) / l > 0.95 && t.m.every(p => p[0] >= front && p[0] <= M.xOut && Math.hypot(p[1] - cy, p[2] - cz) < M.atA(p[0], angleBin(Math.atan2(p[2] - cz, p[1] - cy))) * 1.03)) inside = true;
			// een oude kegel of schijf in de inlaat die van de as tot de wand loopt: het midden ligt duidelijk binnen
			const c = [0, 1, 2].map(k => (t.m[0][k] + t.m[1][k] + t.m[2][k]) / 3), rc = Math.hypot(c[1] - cy, c[2] - cz);
			if (c[0] >= M.xIn - 0.05 && c[0] <= fanX && rc < 0.88 * M.atA(c[0], angleBin(Math.atan2(c[2] - cz, c[1] - cy)))) inside = true;
		}
		if (inside) { t.kind = 'DROP'; n++; }
	}
	return n;
}

// Een draaivorm: profiel [[x, r, w], ...] om de as, S stukken rond; normaal naar buiten (out = 1) of naar de as (out = -1).
// shape: straal per richting (w = hoeveel van die vorm, 0 = rond)
function revolve(add, kind, prof, cy, cz, out, S = 64, shape = null) {
	const a0 = 0, a1 = 2 * Math.PI;
	const ks = a => { if (!shape) return 1; const u = ((a + Math.PI) / (2 * Math.PI) * 24 + 24 - 0.5) % 24, i = Math.floor(u), f = u - i; return shape[i] * (1 - f) + shape[(i + 1) % 24] * f; };
	const at = (q, a) => { const rr = q[1] * (1 + (ks(a) - 1) * (q[2] || 0)); return [q[0], cy + rr * Math.cos(a), cz + rr * Math.sin(a)]; };
	for (let i = 0; i + 1 < prof.length; i++) for (let k = 0; k < S; k++) {
		const a = a0 + (a1 - a0) * k / S, c = a0 + (a1 - a0) * (k + 1) / S, am = (a + c) / 2;
		const p = [at(prof[i], a), at(prof[i], c), at(prof[i + 1], c), at(prof[i + 1], a)];
		// richting van de normaal: van de as af (of ernaartoe), plus de helling van het profiel
		const dx = prof[i + 1][0] - prof[i][0], dr = prof[i + 1][1] - prof[i][1];
		const n = [-dr * out, Math.cos(am) * dx * out, Math.sin(am) * dx * out];
		const ref = Math.hypot(...n) > 1e-6 ? n : [-out, 0, 0];
		add(kind, [p[0], p[1], p[2]], ref);
		add(kind, [p[0], p[2], p[3]], ref);
	}
}

// Alles wat nieuw komt voor één motor
function buildJet(J, side, M, add) {
	const T = TYPES[J.type], cy = axisY(J, side), cz = J.z, Rh = M.Rh, Re = M.Re;
	const at = (x, r, a) => [x, cy + r * Math.cos(a), cz + r * Math.sin(a)];
	const xIn = M.xIn, Rf = Rh * (J.fanR || 0.91), xF = xIn + (J.inlet || 0.95) * Rh;
	// inlaatrand: van de voorste rand naar binnen, dan de inlaat tot aan de fan
	const lip = [[0.014, 0.999], [0.004, 0.988], [0, 0.972], [0.006, 0.953], [0.02, 0.937], [0.045, 0.924], [0.09, 0.914], [0.15, 0.908]].map(([dx, r]) => [xIn + dx * Rh, r * Rh, 1]);
	revolve(add, 'LIP', lip, cy, cz, -1, 72, M.shape);
	// inlaat: van de vorm van de rand naar een ronde fan
	const throatX = xIn + 0.15 * Rh, throat = 0.908 * Rh;
	revolve(add, 'LIP', [[throatX, throat, 1], [throatX + (xF - throatX) * 0.5, (throat + Rf) / 2 + 0.004 * Rh, 0.4], [xF + 0.02, Rf, 0], [xF + 0.12 * Rf, Rf * 0.99, 0]], cy, cz, -1, 72, M.shape);
	// fan: gedraaide, brede bladen met een beetje pijlstand
	const hub = T.hub * Rf, N = T.blades, NR = 9, NC = 4;
	for (let k = 0; k < N; k++) {
		const A = 2 * Math.PI * k / N, rows = [];
		for (let i = 0; i <= NR; i++) {
			const u = i / NR, r = hub * 0.96 + (Rf * 0.985 - hub * 0.96) * u;
			const chord = Rf * T.chord * (0.75 + 0.5 * u - 0.25 * u * u), stagger = (32 + 30 * u) * Math.PI / 180, sweep = -0.06 * Rf * u * u;
			const row = [];
			for (let j = 0; j <= NC; j++) {
				const v = j / NC - 0.5, s = v * chord, camber = 0.05 * chord * (1 - 4 * v * v);
				const x = xF + 0.02 * Rf + sweep + s * Math.cos(stagger) - camber * Math.sin(stagger);
				const a = A + (s * Math.sin(stagger) + camber * Math.cos(stagger)) / r;
				row.push(at(x, r, a));
			}
			rows.push(row);
		}
		for (let i = 0; i < NR; i++) for (let j = 0; j < NC; j++) {
			const p = [rows[i][j], rows[i][j + 1], rows[i + 1][j + 1], rows[i + 1][j]];
			add('FAN', [p[0], p[1], p[2]], [-1, 0, 0]);
			add('FAN', [p[0], p[2], p[3]], [-1, 0, 0]);
		}
	}
	// donkere schijf achter de fan (de kern en de vanen daarachter)
	const backX = xF + 0.02 * Rf + T.chord * Rf * 0.6;
	revolve(add, 'SPIN', [[backX, Rf * 0.995], [backX, hub * 0.9]], cy, cz, 1, 72);
	// spinner: van kegel (round 0) tot koepel (round 1), met een witte krul
	const spinL = T.spin * Rf * (J.spinScale || 1), base = xF + 0.12 * Rf;
	const sp = Array.from({ length: 13 }, (_, i) => { const u = i / 12, r = hub * Math.pow(u, 1 - 0.5 * T.round) * (1 - 0.06 * (1 - u) * T.round); return [base - spinL * (1 - u), r]; });
	revolve(add, T.metal ? 'CORE' : 'SPIN', sp, cy, cz, 1, 48);
	if (T.swirl && J.swirl !== false) {
		const on = u => { const i = Math.min(11, Math.floor(u * 12)), f = u * 12 - i; return [sp[i][0] + (sp[i + 1][0] - sp[i][0]) * f - 0.004, (sp[i][1] + (sp[i + 1][1] - sp[i][1]) * f) * 1.012 + 0.002]; };
		const W = 0.09;
		for (let i = 0; i < 24; i++) {
			const u0 = 0.1 + 0.8 * i / 24, u1 = 0.1 + 0.8 * (i + 1) / 24, A0 = 4.4 * i / 24 + side, A1 = 4.4 * (i + 1) / 24 + side;
			const w0 = W * (0.3 + 0.7 * i / 24), w1 = W * (0.3 + 0.7 * (i + 1) / 24);
			const p = [at(...on(u0), A0), at(...on(Math.min(1, u0 + w0)), A0), at(...on(Math.min(1, u1 + w1)), A1), at(...on(u1), A1)];
			add('SWIRL', [p[0], p[1], p[2]], [-1, 0, 0]);
			add('SWIRL', [p[0], p[2], p[3]], [-1, 0, 0]);
		}
	}
	// achterkant: binnenwand van de gondel, de donkere bypass, de kern met zijn uitlaat en de uitlaatkegel
	const xOut = M.xOut, [c0, c1, cl] = T.core, [p0, pl] = T.plug;
	const inner = Re * 0.965, deep = xOut - 0.55 * Re;
	revolve(add, 'DUCT', [[xOut - 0.01, inner], [deep, inner * 1.01]], cy, cz, -1, 72);
	revolve(add, 'DUCT', [[deep, inner * 1.01], [deep, c0 * Re * 1.03]], cy, cz, -1, 72);
	// uitlaatvanen in de bypass, vlak voor de donkere wand
	for (let k = 0; k < 48; k++) {
		const a = 2 * Math.PI * k / 48, x0 = deep + 0.02, x1 = deep + 0.22 * Re, r0 = c0 * Re * 1.02, r1 = inner * 1.0;
		add('DUCT', [at(x0, r0, a), at(x1, r0, a + 0.05), at(x1, r1, a + 0.05)], [0, -Math.sin(a), Math.cos(a)]);
		add('DUCT', [at(x0, r0, a), at(x1, r1, a + 0.05), at(x0, r1, a)], [0, -Math.sin(a), Math.cos(a)]);
	}
	const coreEnd = xOut + cl * Re;
	const core = Array.from({ length: 9 }, (_, i) => { const u = i / 8; return [deep + (coreEnd - deep) * u, Re * (c0 + (c1 - c0) * Math.pow(u, 1.4))]; });
	revolve(add, 'CORE', core, cy, cz, 1, 64);
	// chevrons (zaagtand) op de kernuitlaat van de 787- en 747-8-motoren
	if (T.chevrons) for (let k = 0; k < 14; k++) {
		const a = 2 * Math.PI * k / 14, c = 2 * Math.PI * (k + 1) / 14, r = c1 * Re;
		add('CORE', [at(coreEnd, r, a), at(coreEnd, r, c), at(coreEnd + 0.1 * Re, r * 0.97, (a + c) / 2)], [0, Math.cos((a + c) / 2), Math.sin((a + c) / 2)]);
	}
	// rand van de kernuitlaat (binnenkant, donker) en de uitlaatkegel
	revolve(add, 'PLUG', [[coreEnd, c1 * Re], [coreEnd - 0.08 * Re, c1 * Re * 0.94], [coreEnd - 0.12 * Re, p0 * Re * 1.05]], cy, cz, -1, 64);
	const plugTip = coreEnd + pl * Re;
	const plug = Array.from({ length: 9 }, (_, i) => { const u = i / 8; return [coreEnd - 0.12 * Re + (plugTip - coreEnd + 0.12 * Re) * u, p0 * Re * Math.sqrt(Math.max(0, 1 - Math.pow(u, 1.6))) * (1 - 0.15 * u)]; });
	revolve(add, 'PLUG', plug, cy, cz, 1, 48);
}

// Voor build_bodies: per motor meten, oude binnenkant weg, nieuwe onderdelen erbij (via own: meters -> Unreal)
function jets(all, B, own) {
	const report = [];
	for (const J0 of B.jets || []) for (const side of J0.single ? [J0.single] : [1, -1]) {
		const J = { yc: B.yc || 0, ...J0 };
		const M = measure(all, J, side);
		const gone = removeInside(all, J, side, M);
		if (process.env.ENGDEBUG) {
			const cy = axisY(J, side), st = {};
			for (const t of all) {
				if (t.kind === 'DROP') continue;
				const c = t.c || [0, 1, 2].map(k => (t.m[0][k] + t.m[1][k] + t.m[2][k]) / 3), r = Math.hypot(c[1] - cy, c[2] - J.z);
				if (c[0] > M.xIn - 0.4 && c[0] < M.xIn + 1.4 * M.Rh && r < 0.9 * M.Rh) { const k = t.slot + '/' + (t.kind || '-'); const q = st[k] = st[k] || { n: 0, x: [99, 0], r: 0 }; q.n++; q.x = [Math.min(q.x[0], c[0]), Math.max(q.x[1], c[0])]; q.r = Math.max(q.r, ...t.m.map(p => Math.hypot(p[1] - cy, p[2] - J.z) / M.atA(p[0], angleBin(Math.atan2(p[2] - J.z, p[1] - cy))))); }
			}
			console.log('   over', side, JSON.stringify(st));
		}
		// own() telt het midden van de romp (yc) er zelf bij op: de meting is in de echte plek van het model, dus eerst eraf
		const yc = B.yc || 0;
		buildJet(J, side, M, (kind, m, ref) => {
			const n = cross(sub(m[2], m[0]), sub(m[1], m[0]));
			own(kind, (dot(n, ref) < 0 ? [m[0], m[2], m[1]] : m).map(p => [p[0], p[1] - yc, p[2]]), true);
		});
		report.push(`${J.type} ${side > 0 ? 'L' : 'R'} x ${M.xIn.toFixed(2)}-${M.xOut.toFixed(2)} R ${M.Rh.toFixed(2)}/${M.Rmax.toFixed(2)}/${M.Re.toFixed(2)} weg ${gone}`);
	}
	return report;
}

module.exports = { TYPES, jets, measure };

// ---------------------------------------------------------------- meten vanaf de opdrachtregel
if (require.main === module && process.argv[2] === 'info') {
	const fs = require('fs'), path = require('path');
	const { BODIES } = require('./bodies.js');
	const B = BODIES[process.argv[4]];
	const b = fs.readFileSync(path.join(process.argv[3], B.bin + '.bin'));
	let o = 4;
	const S = [];
	for (let i = 0, n = b.readInt32LE(0); i < n; i++) {
		const ln = b.readInt32LE(o), nv = b.readInt32LE(o + 4), nt = b.readInt32LE(o + 8);
		o += 12 + ln;
		const V = [];
		for (let k = 0; k < nv; k++) { V.push([b.readFloatLE(o), b.readFloatLE(o + 4), b.readFloatLE(o + 8)]); o += 32; }
		const T = [];
		for (let k = 0; k < nt; k += 3) { T.push([b.readInt32LE(o), b.readInt32LE(o + 4), b.readInt32LE(o + 8)]); o += 12; }
		S.push({ i, V, T });
	}
	let nose = -1e9;
	for (const s of S) for (const v of s.V) nose = Math.max(nose, v[1]);
	const tris = [];
	for (const s of S) for (const t of s.T) tris.push({ slot: s.i, m: t.map(k => { const v = s.V[k]; return [(nose - v[1]) / 100, (B.mirror ? -v[0] : v[0]) / 100, v[2] / 100]; }) });
	// zonder jets: zoek motoren onder de vleugel (per strook van 0,5 m in y: laagste punten tussen 2 en 30 m opzij)
	for (const J of B.jets || [{ x0: B.engine ? B.engine.x0 : 0, x1: B.engine ? B.engine.x1 : 99, y: B.engine ? (B.engine.yMin + B.engine.yMax) / 2 : 6, z: B.engine ? B.engine.cz : 2, R: B.engine ? (B.engine.yMax - B.engine.yMin) / 2 : 1.2 }]) {
		// as zoeken: per plak de breedte en de onderkant
		const rows = [];
		for (let x = J.x0 - 0.5; x < J.x1 + 0.5; x += 0.25) {
			let y0 = 1e9, y1 = -1e9, z0 = 1e9;
			for (const t of tris) for (const p of t.m) if (p[0] >= x && p[0] < x + 0.25 && p[1] > J.y - J.R * 1.4 && p[1] < J.y + J.R * 1.4 && p[2] < J.z + J.R * 0.3 && p[2] > J.z - J.R * 1.5) { y0 = Math.min(y0, p[1]); y1 = Math.max(y1, p[1]); z0 = Math.min(z0, p[2]); }
			if (y1 > y0) rows.push(`x ${x.toFixed(2)}: y ${y0.toFixed(2)}..${y1.toFixed(2)} (mid ${((y0 + y1) / 2).toFixed(2)}, R ${((y1 - y0) / 2).toFixed(2)}) zmin ${z0.toFixed(2)} -> z ${(z0 + (y1 - y0) / 2).toFixed(2)}`);
		}
		console.log(rows.join('\n'));
		if (B.jets) {
			const M = measure(tris, J, 1);
			console.log('meting', J.type, 'xIn', M.xIn.toFixed(2), 'xOut', M.xOut.toFixed(2), 'Rh', M.Rh.toFixed(3), 'Rmax', M.Rmax.toFixed(3), 'Re', M.Re.toFixed(3));
			console.log([...M.P.keys()].sort((a, b) => a - b).map(k => (k * 0.1).toFixed(1) + ':' + M.P.get(k).toFixed(2)).join(' '));
		}
	}
}
