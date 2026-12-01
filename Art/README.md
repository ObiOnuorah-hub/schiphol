# Art

Alles om de vliegtuigen een beschildering te geven. De modellen zelf zijn de modellen die al in het project stonden.

| Map | Wat |
|---|---|
| `KLM_777_OrangePride` | De OrangePride: texturen, het SketchUp-bestand (`KLM_777_OrangePride.skp`) en een plaatje. `_v1` = de eerste versie, helemaal zelf gemodelleerd in SketchUp |
| `KLM_liveries` | De andere maatschappijen: 8 rompen en 38 beschilderingen (ook de Corendon-747 bij het hotel, `b744_CND`), en 10 bestaande modellen die alleen gerepareerd zijn (motoren, banden, ramen) |
| `Voertuigen` | De grondvoertuigen (`vehicles.js` maakt ze, `import_vehicles.py` zet ze in `/Game/Airports/Vehicles`) |
| `PlaneGallary` | Maakt het losse project `D:\PlaneGallary` met alle vliegtuigen op een rij |

## Een maatschappij toevoegen of aanpassen

1. Modellen uitlezen (1x): `dump_models.py` in Unreal, met de lijst in `dump.txt`. Geeft `<naam>.bin`.
2. Logo (SVG als PNG van 1600 breed) in `logos/`, uitsnede in `parts.js` zetten, dan `node parts.js`.
3. Ontwerp in `airlines.js` (meters op de romp) en een regel in `LIST`. Dan `node airlines.js <map met .bin>` en `atlas.ps1 -Only <type>_<code>`.
4. `import_bodies.py` in Unreal zet alles in `/Game/Aircraft/Fleet/Bodies` en `/Game/Aircraft/Fleet/Liveries`.
5. Code toevoegen bij `AddPaints` en `FillEHAMTrafficMix` (`ATCExampleContent.cpp`), bouwen, `ATC.SetupFleet`.

**Motoren (01-12-2026).** `engines.js` geeft elk model een echte motor. De buitenkant van de gondel blijft van het model (vorm, verf, logo's);
de binnenkant en de achterkant worden nieuw gemaakt naar de echte motor: inlaatrand en inlaat, fan met het echte aantal bladen, spinner (met krul),
uitlaatvanen in de bypass, kern met uitlaat en uitlaatkegel, en chevrons bij de GEnx en Trent 1000.

| Motor | Bladen | Op |
|---|---|---|
| CFM56-7B | 24 | 737 (KLM, THY, Pegasus, Transavia, TUI) |
| CFM56-5B | 36 | A320 (Iberia, easyJet, Vueling, geschilderd) |
| CF34-10E | 24 | E190 |
| CF6-80E1 / PW4000 | 34 | A330 (geschilderd / Delta) |
| PW4056 | 38 | 747-400F China Airlines |
| Trent XWB | 22 | A350 |
| Trent 1000 | 20 | 787-8 Norwegian |
| GEnx | 18 | 787-9/-10 |
| GE90-115B | 22 | 777 (alle) |
| GP7200 | 24 | A380 |

Per model in `bodies.js`: `jets: [{ type, y, z, R, x0, x1 }]` (as en ruwe lengte van de gondel; voorkant, achterkant en stralen worden gemeten).
Meten: `node engines.js info <map met .bin> <romp>`. De NCA 747-8F houdt zijn eigen GEnx-motoren: die waren al goed.
**747 = NCA-model.** De geschilderde 747's (Cargolux, Atlas, UPS, Cathay, Martinair, Silk Way, Corendon) gebruiken nu het NCA-model (747-8F) als romp
(`SM_Body_B748F`): de NCA-letters en strepen krijgen de verf, de registratie op de vleugel is weg, de buitenkant van de motoren is een eigen vlak
`NACELLE` (Corendon: rood).

**Kleurverloop.** `grad(kleur, kleur2, punten, a, b)` in `airlines.js`: een vlak dat van kleur (bij a) naar kleur2 (bij b) loopt (Corendon-staart).
**Motoren zonder vlak in de atlas** (747): `ENGINE_COLOR` in `import_bodies.py` maakt `MI_<naam>_Motor`; die zet je zelf op slot S03 (`ATC.PlaceHotel747` doet dat).

**Vuil.** `weathering.py` geeft de verf een vage vervuiling (parameter `Dirt`): passagiers weinig, vracht meer.

**Ramen en motoren.** In `bodies.js` staat per model welk vlak raam is (`GLASS`, wordt donker glas) en welk vlak fan of spinner (`FANS`). `raw: true` = eigen beschildering houden.
De modellen die hun eigen mesh houden krijgen alleen donkere ramen; het oude materiaal staat in `ramen_oud.json`.

Rompen opnieuw maken: `node build_bodies.js <map met .bin> [type]`. De maten en welke vlakken verf krijgen staan in `bodies.js`.

De logo's komen van Wikimedia Commons / Wikipedia (`logos/files.txt`) en zijn merken van de maatschappijen. Voor de stage is dat prima, niet om te verkopen.
