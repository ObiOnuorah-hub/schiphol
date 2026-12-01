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

**Kleurverloop.** `grad(kleur, kleur2, punten, a, b)` in `airlines.js`: een vlak dat van kleur (bij a) naar kleur2 (bij b) loopt (Corendon-staart).
**Motoren zonder vlak in de atlas** (747): `ENGINE_COLOR` in `import_bodies.py` maakt `MI_<naam>_Motor`; die zet je zelf op slot S03 (`ATC.PlaceHotel747` doet dat).

**Vuil.** `weathering.py` geeft de verf een vage vervuiling (parameter `Dirt`): passagiers weinig, vracht meer.

**Ramen en motoren.** In `bodies.js` staat per model welk vlak raam is (`GLASS`, wordt donker glas) en welk vlak fan of spinner (`FANS`). `raw: true` = eigen beschildering houden.
De modellen die hun eigen mesh houden krijgen alleen donkere ramen; het oude materiaal staat in `ramen_oud.json`.

Rompen opnieuw maken: `node build_bodies.js <map met .bin> [type]`. De maten en welke vlakken verf krijgen staan in `bodies.js`.

De logo's komen van Wikimedia Commons / Wikipedia (`logos/files.txt`) en zijn merken van de maatschappijen. Voor de stage is dat prima, niet om te verkopen.
