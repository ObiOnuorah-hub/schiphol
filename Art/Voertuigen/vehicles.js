// node vehicles.js  ->  <naam>.glb : de grondvoertuigen van het platform, zelf gemaakt op ware grootte.
// x = vooruit, y = links, z = omhoog, in meters; oorsprong = midden van het voertuig op de grond. Daarna import_vehicles.py.
const fs = require('fs'), path = require('path');
const sub = (a, b) => [a[0] - b[0], a[1] - b[1], a[2] - b[2]], cross = (a, b) => [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]];
const unit = a => { const l = Math.hypot(...a) || 1; return a.map(v => v / l); };

class Mesh {
	constructor() { this.tris = {}; }
	tri(mat, a, b, c) { (this.tris[mat] = this.tris[mat] || []).push([a, b, c]); }
	quad(mat, a, b, c, d) { this.tri(mat, a, b, c); this.tri(mat, a, c, d); }
	// blok: x0..x1, y0..y1, z0..z1; top = [x0, x1, y0, y1] van de bovenkant (voor schuine cabines)
	box(mat, x0, x1, y0, y1, z0, z1, top) {
		const t = top || [x0, x1, y0, y1];
		const A = [[x0, y0, z0], [x1, y0, z0], [x1, y1, z0], [x0, y1, z0]], B = [[t[0], t[2], z1], [t[1], t[2], z1], [t[1], t[3], z1], [t[0], t[3], z1]];
		this.quad(mat, A[3], A[2], A[1], A[0]);
		this.quad(mat, B[0], B[1], B[2], B[3]);
		for (let i = 0; i < 4; i++) { const j = (i + 1) % 4; this.quad(mat, A[i], A[j], B[j], B[i]); }
	}
	// zelfde blok, gedraaid om de y-as rond (px, pz): voor hellende banden en ladders
	tilted(mat, x0, x1, y0, y1, z0, z1, px, pz, deg) {
		const m = new Mesh(); m.box(mat, x0, x1, y0, y1, z0, z1);
		const c = Math.cos(deg * Math.PI / 180), s = Math.sin(deg * Math.PI / 180);
		for (const t of m.tris[mat]) this.tri(mat, ...t.map(p => [px + (p[0] - px) * c - (p[2] - pz) * s, p[1], pz + (p[0] - px) * s + (p[2] - pz) * c]));
	}
	// liggende cilinder langs x of y
	cyl(mat, axis, cx, cy, cz, r, len, n = 24) {
		const P = (k, e) => { const a = 2 * Math.PI * k / n, u = r * Math.cos(a), v = r * Math.sin(a), h = e * len / 2; return axis === 'x' ? [cx + h, cy + u, cz + v] : axis === 'y' ? [cx + u, cy + h, cz + v] : [cx + u, cy + v, cz + h]; };
		for (let k = 0; k < n; k++) {
			this.quad(mat, P(k, -1), P(k + 1, -1), P(k + 1, 1), P(k, 1));
			const c = e => axis === 'x' ? [cx + e * len / 2, cy, cz] : axis === 'y' ? [cx, cy + e * len / 2, cz] : [cx, cy, cz + e * len / 2];
			this.tri(mat, c(1), P(k, 1), P(k + 1, 1)); this.tri(mat, c(-1), P(k + 1, -1), P(k, -1));
		}
	}
	wheel(x, y, r, w = 0.28) { this.cyl('Band', 'y', x, y, r, r, w); this.cyl('Grijs', 'y', x, y, r, r * 0.5, w + 0.02, 16); }
	axle(x, half, r, w) { this.wheel(x, half + 0.025, r, w); this.wheel(x, -half - 0.025, r, w); }
	// zwaailamp
	beacon(x, y, z) { this.cyl('Zwart', 'z', x, y, z + 0.03, 0.09, 0.06, 12); this.cyl('Oranje', 'z', x, y, z + 0.13, 0.075, 0.16, 12); }
	lights(x, half, z, back) { const d = back ? -0.02 : 0.02, m = back ? 'Rood' : 'Lamp'; for (const s of [1, -1]) this.box(m, Math.min(x, x + d), Math.max(x, x + d), s * half - 0.14, s * half + 0.14, z - 0.09, z + 0.09); }
	// vrachtwagencabine: neus op x1
	cab(mat, x0, x1, half, z0, z1) {
		const zw = z0 + (z1 - z0) * 0.48;
		this.box(mat, x0, x1, -half, half, z0, zw);
		this.box(mat, x0, x1 - 0.02, -half, half, zw, z1, [x0, x1 - 0.22, -half + 0.06, half - 0.06]);
		// ramen
		const e = 0.015, g = (a, b, c, d) => this.quad('Glas', a, b, c, d);
		g([x1 + e - 0.04, -half + 0.12, zw + 0.1], [x1 + e - 0.04, half - 0.12, zw + 0.1], [x1 - 0.2 + e, half - 0.18, z1 - 0.12], [x1 - 0.2 + e, -half + 0.18, z1 - 0.12]);
		for (const s of [1, -1]) g([x0 + 0.3, s * (half + e), zw + 0.08], [x1 - 0.25, s * (half + e), zw + 0.08], [x1 - 0.42, s * (half - 0.04 + e), z1 - 0.14], [x0 + 0.3, s * (half - 0.04 + e), z1 - 0.14]);
		this.lights(x1, half - 0.3, z0 + 0.28, false);
		this.box('Zwart', x1 - 0.05, x1 + 0.08, -half, half, z0 - 0.1, z0 + 0.12);
		this.beacon((x0 + x1) / 2, 0, z1);
	}
	shift(dx, dy = 0, dz = 0) { for (const l of Object.values(this.tris)) for (const t of l) for (const p of t) { if (!p.done) { p[0] += dx; p[1] += dy; p[2] += dz; p.done = true; } } for (const l of Object.values(this.tris)) for (const t of l) for (const p of t) delete p.done; return this; }
	add(other, dx = 0, dy = 0, dz = 0) { for (const [m, l] of Object.entries(other.tris)) for (const t of l) this.tri(m, ...t.map(p => [p[0] + dx, p[1] + dy, p[2] + dz])); return this; }
}

const V = {};
// Pushbacktruck zonder trekstang: laag, met een bek achterin voor het neuswiel
function tug(len, half, color) {
	const m = new Mesh(), b = -len / 2, f = len / 2;
	m.box(color, b + 2.6, f, -half, half, 0.45, 1.25);
	for (const s of [1, -1]) m.box(color, b, b + 2.7, s > 0 ? half - 1.1 : -half, s > 0 ? half : -half + 1.1, 0.4, 1.15);      // armen om het neuswiel
	m.box('Grijs', b + 1.6, b + 2.7, -half + 1.1, half - 1.1, 0.3, 0.7);
	m.box('Zwart', b + 2.6, f + 0.02, -half - 0.01, half + 0.01, 0.42, 0.56);
	m.box(color, f - 2.3, f - 0.2, -half + 0.15, 0.1, 1.25, 1.95, [f - 2.2, f - 0.45, -half + 0.25, 0.02]);
	m.box('Glas', f - 2.28, f - 0.23, -half + 0.16, 0.09, 1.42, 1.86, [f - 2.2, f - 0.4, -half + 0.24, 0.03]);
	m.box('Grijs', f - 2.0, f - 0.5, 0.35, half - 0.25, 1.25, 1.5);
	for (let i = 0; i < 6; i++) m.box(i % 2 ? 'Zwart' : 'Geel', f, f + 0.04, -half + i * half / 3, -half + (i + 1) * half / 3, 0.6, 0.85);
	m.axle(b + 1.1, half - 0.5, 0.55, 0.5); m.axle(f - 1.2, half - 0.35, 0.62, 0.55);
	m.lights(f, half - 0.4, 1.0, false); m.lights(b, half - 0.5, 0.9, true);
	m.beacon(f - 1.3, -half / 2, 1.95); m.beacon(b + 2.9, half - 0.4, 1.25);
	return m;
}
V.Pushback = tug(8.2, 2.1, 'Wit');
V.PushbackKlein = tug(6.6, 1.75, 'Geel');
// Tankwagen (dispenser met tank)
{
	const m = new Mesh();
	m.cab('Wit', 3.0, 5.0, 1.22, 0.55, 2.75);
	m.box('Zwart', -5, 3.0, -0.5, 0.5, 0.6, 0.95);
	m.cyl('Wit', 'x', -1.2, 0, 1.95, 1.12, 7.4, 32);
	m.cyl('Grijs', 'x', -1.2, 0, 1.95, 1.14, 0.5, 32);
	m.box('Groen', -4.7, 2.3, -1.135, 1.135, 1.86, 2.04);
	m.box('Grijs', -5.1, -4.8, -1.15, 1.15, 0.8, 2.6); m.box('Wit', -2.6, 0.6, -1.25, -0.85, 0.7, 1.35); m.box('Wit', -2.6, 0.6, 0.85, 1.25, 0.7, 1.35);
	m.axle(4.0, 1.0, 0.5); m.axle(-2.4, 1.0, 0.5, 0.5); m.axle(-3.7, 1.0, 0.5, 0.5); m.lights(-5.1, 0.9, 1.0, true);
	V.Tankwagen = m;
}
// Cateringwagen: laag (rijden) en hoog (bij de deur)
function catering(lift, color) {
	const m = new Mesh();
	m.cab('Wit', 2.2, 4.0, 1.2, 0.55, 2.35);
	m.box('Zwart', -4, 2.2, -0.5, 0.5, 0.6, 0.95);
	m.box(color, -4.1, 2.0, -1.22, 1.22, 1.05 + lift, 3.45 + lift);
	m.box('Wit', -4.12, 2.02, -1.23, 1.23, 1.05 + lift, 1.5 + lift);
	m.box('Grijs', 2.0, 4.6, -1.15, 1.15, 1.28 + lift + (lift ? 0 : 1.2), 1.36 + lift + (lift ? 0 : 1.2));                     // platform boven de cabine
	if (lift) for (const s of [1, -1]) { m.tilted('Grijs', -3.6, 1.6, s * 0.85 - 0.06, s * 0.85 + 0.06, 1.0, 1.16, -3.6, 1.0, Math.atan2(lift, 5.2) * 180 / Math.PI); const t = new Mesh(); t.tilted('Grijs', -3.6, 1.6, s * 0.7 - 0.06, s * 0.7 + 0.06, 1.0, 1.16, 1.6, 1.0, -Math.atan2(lift, 5.2) * 180 / Math.PI); m.add(t); }
	m.axle(3.1, 0.98, 0.46); m.axle(-2.6, 0.95, 0.46, 0.5); m.lights(-4.1, 0.9, 0.85, true);
	return m;
}
V.Catering = catering(0, 'Blauw');
V.CateringHoog = catering(2.6, 'Blauw');
// Bagagetrekker met drie karren
{
	const m = new Mesh();
	m.box('Wit', 4.4, 7.2, -0.75, 0.75, 0.4, 1.15); m.box('Grijs', 4.5, 5.6, -0.7, 0.7, 1.15, 1.3); m.box('Zwart', 5.6, 6.1, -0.35, 0.35, 1.15, 1.75);
	for (const [x, y] of [[4.6, 0.65], [4.6, -0.65], [6.3, 0.65], [6.3, -0.65]]) m.cyl('Zwart', 'z', x, y, 1.65, 0.035, 1.0, 8);
	m.box('Wit', 4.4, 6.4, -0.78, 0.78, 2.12, 2.2); m.axle(4.9, 0.62, 0.36); m.axle(6.6, 0.62, 0.36); m.beacon(5.4, 0, 2.2); m.lights(7.2, 0.5, 0.85, false);
	for (let k = 0; k < 3; k++) {
		const x = 2.4 - k * 3.6;
		m.box('Grijs', x - 1.5, x + 1.5, -0.8, 0.8, 0.48, 0.6); m.box('Zwart', x + 1.5, x + 2.1, -0.05, 0.05, 0.45, 0.55);
		for (const [dx, y] of [[-1.45, 0.75], [-1.45, -0.75], [1.45, 0.75], [1.45, -0.75]]) m.cyl('Grijs', 'z', x + dx, y, 1.15, 0.03, 1.15, 8);
		m.box('Wit', x - 1.55, x + 1.55, -0.85, 0.85, 1.7, 1.76); m.box(['Blauw', 'Grijs', 'Blauw'][k], x - 1.5, x + 1.5, -0.8, -0.76, 0.6, 1.7);
		const bags = ['Zwart', 'Rood', 'Blauw', 'Grijs', 'Bruin', 'Groen'];
		for (let i = 0; i < 10; i++) { const bx = x - 1.35 + (i % 5) * 0.55, bz = 0.6 + (i >= 5 ? 0.42 : 0); m.box(bags[(i * 7 + k * 3) % 6], bx, bx + 0.48, -0.55 + (i % 2) * 0.12, 0.35 + (i % 3) * 0.12, bz, bz + 0.38); }
		m.axle(x - 1.0, 0.68, 0.24, 0.18); m.axle(x + 1.0, 0.68, 0.24, 0.18);
	}
	V.Bagage = m;
}
// Transportband
{
	const m = new Mesh();
	m.box('Wit', -3.6, 3.4, -0.95, 0.95, 0.4, 0.8); m.box('Zwart', 1.6, 2.3, 0.35, 0.95, 0.8, 1.5); m.box('Grijs', 2.3, 3.3, 0.2, 0.95, 0.8, 1.05);
	m.tilted('Zwart', -3.9, 4.6, -0.45, 0.25, 0.95, 1.05, -3.9, 0.95, 15); m.tilted('Wit', -3.9, 4.6, -0.58, -0.45, 0.9, 1.25, -3.9, 0.95, 15); m.tilted('Wit', -3.9, 4.6, 0.25, 0.38, 0.9, 1.25, -3.9, 0.95, 15);
	m.box('Grijs', 1.6, 1.8, -0.5, 0.3, 0.8, 2.3);
	m.axle(-2.4, 0.8, 0.38); m.axle(2.4, 0.8, 0.38); m.beacon(3.0, 0.6, 1.05);
	V.Transportband = m;
}
// Containerlader (hoog bij de vrachtdeur), voor de grote toestellen en de vracht
function loader(lift) {
	const m = new Mesh();
	m.box('Wit', -4.4, 4.4, -1.9, 1.9, 0.35, 0.75);
	m.box('Grijs', -4.4, 1.2, -1.55, 1.55, 0.95 + lift, 1.2 + lift); m.box('Geel', -4.4, 1.2, -1.75, -1.55, 0.9 + lift, 1.3 + lift); m.box('Geel', -4.4, 1.2, 1.55, 1.75, 0.9 + lift, 1.3 + lift);
	m.box('Grijs', 1.5, 4.4, -1.55, 1.55, 1.0 + lift, 1.2 + lift); m.box('Wit', 2.0, 3.4, -2.2, -1.6, 1.2 + lift, 3.0 + lift); m.box('Glas', 2.02, 3.42, -2.22, -1.62, 2.0 + lift, 2.75 + lift);
	for (const s of [1, -1]) { m.box('Grijs', -4.2, -3.9, s * 1.2 - 0.1, s * 1.2 + 0.1, 0.7, 1.0 + lift); m.box('Grijs', 0.7, 1.0, s * 1.2 - 0.1, s * 1.2 + 0.1, 0.7, 1.0 + lift); m.box('Grijs', 3.9, 4.2, s * 1.2 - 0.1, s * 1.2 + 0.1, 0.7, 1.05 + lift); }
	if (lift) { m.box('Aluminium', -3.4, -0.6, -1.1, 1.1, 1.2 + lift, 2.8 + lift, [-3.4, -0.6, -1.1, 0.7]); }
	m.axle(-3.2, 1.6, 0.42, 0.35); m.axle(3.0, 1.6, 0.42, 0.35); m.axle(-2.1, 1.6, 0.42, 0.35); m.beacon(2.7, -1.9, 3.0 + lift); m.lights(4.4, 1.4, 0.6, false);
	return m;
}
V.Containerlader = loader(0);
V.ContainerladerHoog = loader(1.9);
// Auto's: follow-me, havendienst, marechaussee, onderhoudsbus
function car(color, kind) {
	const m = new Mesh(), van = kind === 'van', L = van ? 5.4 : 4.7, h = van ? 2.15 : 1.5, w = 0.92, b = -L / 2, f = L / 2;
	m.box(color, b, f, -w, w, 0.32, van ? 1.05 : 0.85, [b, f - 0.1, -w, w]);
	const r0 = van ? b + 0.05 : b + 0.75, r1 = van ? f - 1.0 : f - 1.35, g0 = van ? b : b + 0.35, g1 = van ? f - 0.35 : f - 0.75, z = van ? 1.05 : 0.85;
	m.box(color, g0, g1, -w + 0.02, w - 0.02, z, h, [r0, r1, -w + 0.16, w - 0.16]);
	const e = 0.015; m.quad('Glas', [g1 + e - 0.04, -w + 0.1, z + 0.05], [g1 + e - 0.04, w - 0.1, z + 0.05], [r1 + e, w - 0.22, h - 0.06], [r1 + e, -w + 0.22, h - 0.06]);
	for (const s of [1, -1]) { const x0 = van ? f - 2.2 : g0 + 0.25; m.quad('Glas', [x0, s * (w - 0.01), z + 0.05], [g1 - 0.2, s * (w - 0.01), z + 0.05], [r1 - 0.08, s * (w - 0.14), h - 0.1], [van ? x0 : r0 + 0.08, s * (w - 0.14), h - 0.1]); }
	m.axle(b + 0.9, w - 0.12, 0.34, 0.24); m.axle(f - 0.95, w - 0.12, 0.34, 0.24); m.lights(f - 0.02, 0.65, 0.66, false); m.lights(b, 0.7, 0.72, true);
	if (kind === 'follow') {
		m.box('Zwart', -0.75, -0.6, -0.8, 0.8, h + 0.05, h + 0.55); m.box('Geel', -0.77, -0.75, -0.72, 0.72, h + 0.12, h + 0.48);
		for (let i = 0; i < 8; i++) for (const s of [1, -1]) m.box(i % 2 ? 'Zwart' : 'Geel', b + 0.2 + i * 0.53, b + 0.73 + i * 0.53, s > 0 ? w : -w - 0.012, s > 0 ? w + 0.012 : -w, 0.5, 0.78);
		m.beacon(0.2, 0.4, h); m.beacon(0.2, -0.4, h);
	} else if (kind === 'police') {
		for (const s of [1, -1]) { m.box('Blauw', b + 0.3, f - 0.6, s > 0 ? w : -w - 0.012, s > 0 ? w + 0.012 : -w, 0.55, 0.7); m.box('Rood', b + 0.3, f - 0.6, s > 0 ? w : -w - 0.012, s > 0 ? w + 0.012 : -w, 0.44, 0.52); }
		m.box('Blauwlicht', -0.15, 0.15, -0.6, 0.6, h, h + 0.13);
	} else m.beacon(van ? f - 1.6 : -0.1, 0, h);
	return m;
}
V.FollowMe = car('Geel', 'follow');
V.Havendienst = car('Geel', 'car');
V.Marechaussee = car('Wit', 'police');
V.Onderhoud = car('Wit', 'van');
// De-icing: hoogwerker met bak
{
	const m = new Mesh();
	m.cab('Wit', 2.6, 4.6, 1.2, 0.55, 2.6); m.box('Zwart', -4.6, 2.6, -0.5, 0.5, 0.6, 0.95); m.box('Wit', -4.4, 1.6, -1.2, 1.2, 1.0, 2.5); m.box('Oranje', -4.42, 1.62, -1.21, 1.21, 1.6, 1.85);
	m.cyl('Grijs', 'z', -1.2, 0, 2.8, 0.5, 0.7, 20); m.tilted('Geel', -1.2, 6.2, -0.22, 0.22, 3.0, 3.35, -1.2, 3.1, 38); m.box('Wit', 4.4, 5.8, -0.7, 0.7, 7.6, 9.2); m.box('Glas', 4.38, 5.82, -0.72, 0.72, 8.3, 9.0);
	m.axle(3.6, 1.0, 0.5); m.axle(-2.6, 1.0, 0.5, 0.5); m.beacon(0.5, 0, 2.5); m.lights(-4.6, 0.9, 0.9, true);
	V.Deicing = m;
}
// Vliegtuigtrap en grondstroomkar
{
	const m = new Mesh();
	m.box('Wit', -1.2, 1.2, -0.7, 0.7, 0.45, 1.5); m.box('Grijs', -1.22, -0.2, -0.72, 0.72, 0.8, 1.2); m.axle(-0.8, 0.6, 0.28, 0.2); m.axle(0.8, 0.6, 0.28, 0.2); m.box('Zwart', 1.2, 2.2, -0.05, 0.05, 0.35, 0.45);
	V.Grondstroom = m;
}
{
	const m = new Mesh(); m.cyl('Oranjerood', 'z', 0, 0, 0.35, 0.16, 0.6, 16); m.cyl('Wit', 'z', 0, 0, 0.4, 0.165, 0.14, 16); m.box('Zwart', -0.24, 0.24, -0.24, 0.24, 0, 0.06);
	V.Pion = m;
}

function write(name, m) {
	const chunks = [], views = [], accessors = [], prims = [], materials = []; let size = 0;
	const add = (buf, target) => { while (size % 4) { chunks.push(Buffer.from([0])); size++; } views.push({ buffer: 0, byteOffset: size, byteLength: buf.length, target }); chunks.push(buf); size += buf.length; return views.length - 1; };
	for (const mat of Object.keys(m.tris).sort()) {
		const pos = [], nor = [], idx = [];
		for (const t of m.tris[mat]) { const n = unit(cross(sub(t[1], t[0]), sub(t[2], t[0]))); for (const p of t) { idx.push(pos.length / 3); pos.push(p[0], p[2], -p[1]); nor.push(n[0], n[2], -n[1]); } }
		const mn = [1e9, 1e9, 1e9], mx = [-1e9, -1e9, -1e9]; for (let k = 0; k < pos.length; k++) { mn[k % 3] = Math.min(mn[k % 3], pos[k]); mx[k % 3] = Math.max(mx[k % 3], pos[k]); }
		const f = a => Buffer.from(new Float32Array(a).buffer), n = pos.length / 3;
		accessors.push({ bufferView: add(f(pos), 34962), componentType: 5126, count: n, type: 'VEC3', min: mn, max: mx }, { bufferView: add(f(nor), 34962), componentType: 5126, count: n, type: 'VEC3' }, { bufferView: add(f(new Array(n * 2).fill(0)), 34962), componentType: 5126, count: n, type: 'VEC2' }, { bufferView: add(Buffer.from(new Uint32Array(idx).buffer), 34963), componentType: 5125, count: idx.length, type: 'SCALAR' });
		materials.push({ name: mat, pbrMetallicRoughness: { baseColorFactor: [0.8, 0.8, 0.8, 1], metallicFactor: 0, roughnessFactor: 0.5 }, doubleSided: true });
		const a = accessors.length; prims.push({ attributes: { POSITION: a - 4, NORMAL: a - 3, TEXCOORD_0: a - 2 }, indices: a - 1, material: materials.length - 1 });
	}
	let j = Buffer.from(JSON.stringify({ asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [0] }], nodes: [{ mesh: 0, name }], meshes: [{ name, primitives: prims }], materials, accessors, bufferViews: views, buffers: [{ byteLength: size }] }));
	while (j.length % 4) j = Buffer.concat([j, Buffer.from(' ')]);
	const bin = Buffer.concat(chunks), head = Buffer.alloc(12), h1 = Buffer.alloc(8), h2 = Buffer.alloc(8);
	head.write('glTF', 0); head.writeUInt32LE(2, 4); head.writeUInt32LE(28 + j.length + bin.length, 8); h1.writeUInt32LE(j.length, 0); h1.write('JSON', 4); h2.writeUInt32LE(bin.length, 0); h2.writeUInt32LE(0x004E4942, 4);
	fs.writeFileSync(path.join(__dirname, name + '.glb'), Buffer.concat([head, h1, j, h2, bin]));
	console.log(name, Object.values(m.tris).reduce((a, l) => a + l.length, 0), 'driehoeken', Object.keys(m.tris).length, 'materialen');
}
for (const [name, m] of Object.entries(V)) write(name, m);
