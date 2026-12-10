// Bovenaanzichten van alle wegen uit Data/OSM/EHAM_wegen.txt, voor snap.js.
//   node shots.js   ->  print de -ExecCmds voor de game (EHAM, 1280 x 720) en schrijft Saved/ATC/road_tiles.txt
// Elk plaatje: ATC.TopView op 320 m hoogte = 640 x 360 m, 0,5 m per pixel, naam rt_<n> in Saved/Screenshots/ATC.
const fs = require('fs'), path = require('path');
const ROOT = path.join(__dirname, '..', '..', '..', '..');
const HEIGHT = 320, STEP_X = 600, STEP_Y = 330, SECONDS = 3;

const cells = new Map();
for (const line of fs.readFileSync(path.join(ROOT, 'Plugins', 'ATCSim', 'Data', 'OSM', 'EHAM_wegen.txt'), 'utf8').split('\n')) {
	const p = line.trim().split(' ');
	if (p[0] !== 'edge') continue;
	const n = +p[8];
	for (let k = 0; k < n; k++) {
		const x = +p[9 + 3 * k] / 10, y = +p[10 + 3 * k] / 10;
		const key = Math.floor(x / STEP_X) + ',' + Math.floor(y / STEP_Y);
		cells.set(key, [(Math.floor(x / STEP_X) + 0.5) * STEP_X, (Math.floor(y / STEP_Y) + 0.5) * STEP_Y]);
	}
}
const tiles = [...cells.values()].sort((a, b) => a[1] - b[1] || a[0] - b[0]);
const commands = ['atc.RoadVehicles 0', 'ATC.Roads 0'];
let text = '';
tiles.forEach(([x, y], i) => {
	const t = 10 + i * SECONDS;
	commands.push(`ATC.After ${t} ATC.TopView ${x} ${y} ${HEIGHT}`, `ATC.After ${t + SECONDS - 1} ATC.Shot rt_${i}`);
	text += `rt_${i} ${x} ${y} ${HEIGHT}\n`;
});
commands.push(`ATC.After ${10 + tiles.length * SECONDS + 2} quit`);
fs.writeFileSync(path.join(ROOT, 'Saved', 'ATC', 'road_tiles.txt'), text);
console.error(`${tiles.length} plaatjes, ${Math.round(tiles.length * SECONDS / 60)} minuten`);
console.log(commands.join(', '));
