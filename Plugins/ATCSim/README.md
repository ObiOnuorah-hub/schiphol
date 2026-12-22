# ATC Sim Bouwblokken (Unreal Engine 5.6)

Herbruikbare bouwblokken voor VR-simulatie van luchtverkeer: taxiën, pushback, GMI-camera, weer, dag/nacht en luchthavens.
Het ontwerp staat in `Docs/ATC_VR_Bouwblokken.html` in de projectmap.

## Luchthavens en scenario's
| Luchthaven | Map | Scenario (`ATC.Scenario <naam>`) | Torens |
|---|---|---|---|
| Schiphol | `/Game/EHAM/EHAM` (de echte map) | `EHAM_Dag`: drukke dag, aankomsten, turnarounds en vertrekken, klaringen door een collega<br>`EHAM_DagZelf`: hetzelfde, alle klaringen geef je zelf<br>`EHAM_Verkeer`: rijen voor 36L en 24 via de spawnpunten<br>`EHAM_Ochtendpiek`: KLM1023 (787-9) G7 → 36L, EZY45LK (A320) G4 → 24 | `Tower.EHAM.Centrum`, `.West`, `.Nood` |
| Rotterdam | `/Game/Airports/EHRD/Maps/Map_EHRD_Schematic` | `EHRD_Vertrek`: A1 → 24 | `Tower.EHRD` |
| Lelystad | `/Game/Airports/EHLE/Maps/Map_EHLE_Schematic` | `EHLE_Vertrek`: L6 → 23 | `Tower.EHLE` |
| Groningen | `/Game/Airports/EHGG/Maps/Map_EHGG_Schematic` | `EHGG_Vertrek`: platform A → 23 | `Tower.EHGG` |
| Maastricht | `/Game/Airports/EHBK/Maps/Map_EHBK_Schematic` | `EHBK_Vertrek`: A2 → 21 | `Tower.EHBK` |
| Showcase | `/Game/Airports/Showcase/Maps/Map_Showcase_ATC` | `Showcase` (start vanzelf) | `Tower.Showcase` |

- **Schiphol**: open EHAM en druk op Play. Je staat in Toren Centrum (`PlayTower` van `DA_Airport_EHAM`) en het verkeer loopt meteen:
  landingen, pushbacks, taxiën en starts (`TrafficDirector_EHAM` met `bStartOnBeginPlay`). De map houdt zijn eigen licht; de weer- en
  dag/nacht-rig komt pas met een scenario. Weer rustig: `ATC.TrafficOnPlay 0` (editor). Een scenario met eigen verkeer, zoals
  `ATC.Scenario EHAM_Ochtendpiek`, maakt het vliegveld eerst leeg. Klaring geef je zelf: `ATC.Cmd KLM1023 Continue`.
- **De andere vier** zijn *schematische* maps, gemaakt uit OpenStreetMap-data (banen, taxibanen, platforms, gebouwen, stands).
  Ze staan als "SCHEMATISCHE KAART" bij de toren. Groningen en Maastricht hebben wel een map in het project (`Content/EHGG`,
  `Content/EHBK`), maar daarin zijn de vliegveldobjecten op 1:100 geïmporteerd (de toren is kleiner dan een halve meter).
- Kaartdata © OpenStreetMap-bijdragers, ODbL 1.0. De bestanden staan in `Plugins/ATCSim/Data/OSM`.

### Wat geschat is
- Noodtoren Schiphol: de oude toren op Schiphol-Oost (OSM "Eerste verkeerstoren"); de bronnen zeggen niet duidelijk welk gebouw nu de officiële noodtoren is.
- Toren Rotterdam: niet in OSM; geplaatst op 921 m van het baanmidden richting terminal (eAIP: ARP 921 m van TWR). Hoogte geschat.
- Torenhoogtes Lelystad en Groningen: geschat (25 m werkvloer). Maastricht: 31 m uit OSM.
- Stand Groningen: OSM heeft geen standnummers; met de hand op platform A gezet.
- Routes zijn berekend over de lijnen (A*), niet gecontroleerd tegen de echte taxiprocedures.

## Snel starten (showcase)
1. Open de map **`/Game/Airports/Showcase/Maps/Map_Showcase_ATC`**.
2. Druk op **Play**. Het scenario `DA_Scenario_Showcase` start vanzelf:
   - je staat in de toren;
   - KLM1023 (Boeing 787-9) duwt achteruit, taxiet zelf naar holding point B4 en wacht op klaring;
   - om T+200 s krijgt KLM1023 klaring en rijdt door naar de baan;
   - de GMI-camera wisselt elke 12 s van preset; het beeld staat op de monitor rechtsonder.
3. Open de console (`~`) en probeer de commando's hieronder.

## Console-commando's
| Commando | Doet |
|---|---|
| `ATC.Weather Rain 20` | Weer naar Clear, Overcast, Rain, Mist of Snow in 20 s |
| `ATC.Wind 040 15` | Wind uit 040° met 15 kt (ook zonder weerscenario). Het verkeer wisselt van banen als het moet, zie *Banen per windrichting* |
| `ATC.Time 21:30` | Simulatietijd in UTC (optioneel datum: `ATC.Time 06:00 2026-12-21`) |
| `ATC.TimeScale 60` | Klok 60x sneller (alleen de zon, niet het verkeer) |
| `ATC.Strip KLM1023` | Stop dat vliegtuig vanuit de toren (of laat het weer gaan), net als een tik op zijn strip. `ATC.Strip all` = ALLES STOP, `ATC.Strip auto 0` = AUTO uit, `ATC.Strip 2` = STOP van strip 2, `ATC.Strip list` = wie er op de strips staat en waar hij op wacht |
| `ATC.Clear KLM1023` | Geef de klaring waar hij op wacht (PUSH, TAXI, CROSS, LINE UP, TAKE OFF, LAND), net als de knop op zijn strip. `ATC.Clear all` = alle wachtende klaringen |
| `ATC.Cmd KLM1023 Hold` | Opdracht: `Pushback`, `Taxi`, `Hold` of `Continue` (+ optioneel tag) |
| `ATC.TaxiRules` | Hoeveel geplande taxiroutes de regels van de grondkaart volgen (eenrichting A/B, vaste ingangen), met `atc.CheckTaxiRules 1`; `reset` = opnieuw tellen |
| `ATC.GroundTasks` | De depots van tankwagens en catering: hoeveel er staan, en wat elke rijdende doet (naar welk toestel). `look fuel` of `look catering` = bovenaanzicht van een toestel waar er een werkt |
| `ATC.VehicleView Pushback 2 20 40` | Camera naast het 2e zichtbare voertuig met model `SM_Veh_Pushback`, 20 m eraf, 40 graden opzij (voor plaatjes); `off` = terug |
| `ATC.RightOfWay start` | Telt hoe vaak een voertuig vóór een taxiënd vliegtuig staat of rijdt (zijn volgende 4 s), per model en plek; `ATC.RightOfWay` = de uitslag |
| `ATC.GroundCheck start` | Meet hoe de vliegtuigen stoppen en rijden: neuswiel op de stopstreep van de stand, neus bij de stopstreep van een baan, hard remmen of optrekken (boven 1,5 m/s2, tot 25 kt), trillen als hij stilstaat, twee op één baan terwijl er één snel gaat, hoe lang een landing op de baan blijft en hoe lang ze bij een stopstreep wachten. Bij hard remmen staat erbij waarvoor: het verkeer ervoor en de ruimte ernaartoe, of het einde van zijn reservering en wie het volgende stuk heeft. `ATC.GroundCheck` = de uitslag |
| `ATC.RoadCheck start` | Meet waar de grondvoertuigen rijden: meters op een baan, lángs een taxibaan, op de weg, bij een stand (75 m) of naast de weg, per model en plek; `ATC.RoadCheck` = de uitslag |
| `ATC.OnTaxiways start` | Meet hoeveel meter de grondvoertuigen lángs een taxibaan rijden; `ATC.OnTaxiways` = de uitslag per model en plek |
| `ATC.Camera GMI-TWR Cam.EHAM.Threshold18R` | GMI-camera naar een preset; die camera wordt ook de bestuurde. Of een lens (`ATC.Camera GMI-TWR 3`), `next`, of pan en tilt (`ATC.Camera GMI-DE 10 -15 100`). Zonder camera-ID: alle camera's (`ATC.Camera Cam.Showcase.Runway`). Alleen `ATC.Camera`: lijst van alle camera's |
| `ATC.CameraUI` | Instructeurspaneel aan/uit: alle camerabeelden rechtsboven op het desktopscherm (`save` = als plaatje in `Saved/Screenshots/ATC`) |
| `ATC.CameraStats 10` | Meet 10 s: beelden per seconde per camera en GPU-tijd per frame (vergelijk met `atc.CameraCaptures 0`) |
| `ATC.LookAt KLM1023 30` | Kijk naar een vliegtuig, met beeldhoek 30° (verrekijker), of naar een torenscherm (`ATC.LookAt Screen2`). `ATC.LookAt Strips` / `RadioLog`: naar de console van baan 27 lopen en ernaar kijken (terug met `ATC.Tower`) |
| `ATC.Key PageUp 1.5` | Houdt een toets 1,5 s ingedrukt, via de gewone input-mapping (demo's, tests) |
| `ATC.Watch KLM1023 80` | Volgcamera: kijk van dichtbij (80 m) naar een vliegtuig; terug met `ATC.Tower`. `ATC.Watch landing 300` / `ATC.Watch takeoff 300`: het vliegtuig dat nu landt of opstijgt |
| `ATC.GA list` | Kleine luchtvaart en zakenjets op Schiphol-Oost: standplaatsen, vluchten en wat ze doen. `ATC.GA depart SR22` / `depart K21` / `depart any` = nu een vertrek, `ATC.GA arrive C750` / `arrive any K15` = nu een aankomst, `watch [callsign\|type] [m]` = erbij kijken, `top` = het GA-platform van boven, `exits 22` = de afritten van een baan. Zie *Kleine luchtvaart en zakenjets* |
| `ATC.Tow list` | Slepen naar de hangar: de plekken (en wat er in de weg staat) en de sleepacties. `ATC.Tow KLM1023 C1` / `ATC.Tow any A1` = nu slepen, `ATC.Tow watch 90` = meekijken (ook `StartAircraftTow`). Zie *Slepen naar de hangar* |
| `atc.DualArrivals 0` | Landt 18R, dan landt 18C niet meer mee (standaard `1`: 18R en 18C om en om, starts van 24 en 18L). Geldt vanaf de start van het verkeer |
| `ATC.Lights 0` | Taxibaanlampen uit (`1` = aan, zonder getal: stand per route in de log) |
| `ATC.TrafficDirector start` | Verkeersprogramma van de map: `start`, `stop`, `status`, `auto 0` (klaringen zelf), `rate 50` (aankomsten per uur) |
| `ATC.Traffic` | Alle vliegtuigen met toestand, route, plek en wie ze ophoudt; en wat nog wacht om te spawnen |
| `ATC.Routes` | Hoeveel routes er zijn: vast en gepland, en geplande routes die niemand meer gebruikt (die horen er niet te zijn: een geplande route gaat weg als het vliegtuig op zijn gate staat of weg is) |
| `ATC.Flyby` | Vier F-16's in diamond laag over baan 27, nu meteen. Nummer 3 breekt af, komt op 65 m langs de toren (net boven ooghoogte, cockpit naar de toren), klimt weg en sluit weer aan; de leider wiegt met zijn vleugels, de anderen daarna. Vanzelf 5 minuten na de start op Schiphol (`atc.FlybyMinutes 5`, `0` = niet vanzelf). `atc.FlybyLook 3` = het beeld volgt nummer 3 vanuit de cabine, `-3` = ingezoomd van net buiten het glas (foto's), `0` = uit |
| `ATC.Heli patrol` / `dsi` / `runway` / `pad` / `circle` / `return` / `land` / `stop` / `start` / `list` | De twee politiehelikopters op Schiphol-Oost (voor de operator en straks het VR-paneel): `patrol` = EC135 op patrouille, `dsi` = AW139 DSI-vlucht, `runway ec135` = vertrek via de Oostbaan, `pad ec135` = vertrek recht vanaf de H, `circle ec135` = een observatierondje waar hij nu is, `return ec135` = nu terug naar de basis, `land ec135` = landing laten zien (kort rondje en binnen via de Oostbaan), `stop` = geen vluchten meer vanzelf en wie buiten is komt terug, `start` = weer volgens het schema, `list` = waar ze zijn en wat ze doen. Vanzelf: de EC135 elke 5 tot 10 minuten (eerste na `atc.HeliPatrolMinutes 4`), de AW139 elke 20 tot 40 minuten (`atc.HeliSpecialMinutes 30`), 1 op de 5 sessies helemaal niet. `atc.HeliRunwayDepartures 1` = deel van de vertrekken via de Oostbaan (de rest vanaf de H). `atc.HeliLook 1` / `2` = het beeld volgt de EC135 / AW139 vanuit de toren, `-1` / `-2` = ingezoomd van net buiten het glas, `0` = uit; `atc.HeliLookMeters 40` = hoe ver buiten het glas |
| `ATC.Spawn Route.EHAM.G4.Rwy24 A320 EZY12AB 900` | Vliegtuig op een route (of `Spawn.EHAM.Rwy36L`): type, callsign, start in m, eindstop; `-` = standaard |
| `ATC.Despawn EZY12AB` | Vliegtuig weg (`all` = iedereen) |
| `ATC.Radio 0` | Radioverkeer uit (`1` = aan, zonder getal: de laatste uitzendingen) |
| `ATC.Monitor 4 GMI-DE` | Welke camera scherm 4 in de toren toont (`next` = volgende) |
| `ATC.Turn -36` | Kijkrichting draaien in graden (rondkijken zonder muis); `ATC.Turn 0 -20` kijkt ook 20° omlaag |
| `ATC.Tower Tower.EHAM.West` | Naar een torenpositie (zonder tag: de eerste toren van de luchthaven) |
| `ATC.Status` | Klok, zon, weer en alle vliegtuigen in de log |
| `ATC.Scenario Showcase` | Start een scenario uit `/Game/Scenarios` |
| `ATC.Shot naam` | Screenshot naar `Saved/Screenshots/ATC` (`ATC.Shot naam ui`: met de widgets) |
| `ATC.TopView follow EZY1630 170` | Recht van boven meekijken met een vliegtuig, 170 m hoog; zijn route als witte band (`ATC.TopView x y hoogte` = vaste plek in m, `off` = terug) |
| `ATC.LookAt dir 40 -2 18 14` | Vanuit de toren naar richting 40° (t.o.v. noord) kijken, 2° omlaag, beeldhoek 18°, 14 m naar voren (buiten het glas). Voor de rondom-foto's |
| `ATC.Scenery 0` | De OSM-gebouwen rond Schiphol uit (`1` = aan, alleen = tellen), zie *Gebouwen rond Schiphol* |
| `ATC.Roads 60` | 60 voertuigen op de wegen van Schiphol (`0` = geen). `ATC.Roads` = wat ze doen, `show 20` = het wegennet 20 s tekenen, `watch 3 18` = volgcamera op voertuig 3 van 18 m (`watch tunnel` = de eerste die een tunnel in rijdt), `look x y z yaw pitch` = vaste camera. Zie *Verkeer op de weg* |
| `ATC.Buses` | De platformbussen: wat ze doen. `list` = elke bus apart, `turn KLM123` = bij een vliegtuig op een busplek opnieuw uitstappen en instappen, `watch 2` = volgcamera op bus 2, `top 2 60` = recht van boven op 60 m (zonder nummer of met `-1`: een bus bij een vliegtuig). Zie *Platformbussen* |
| `ATC.Film naam 60 0.125` | 60 s lang elke 0,125 s speltijd een screenshot in `Saved/Screenshots/ATC/naam` (een vaste tijdstap, dus een gelijkmatige video), daarna met ffmpeg een mp4 maken |
| `ATC.After 30 ATC.Weather Mist` | Commando later uitvoeren (demo's, tests) |
| `ATC.PlanTaxi KLM1023` | Dit vertrek (of `next [aantal]`: de volgende) krijgt bij de pushback een route die het spel zelf uitrekent over `DA_TaxiGraph_EHAM`, in plaats van de vaste. Die route is tijdelijk: weg als het vliegtuig weg is. `off` = weer de vaste. Stap 3 van `Docs/Plan_Knooppuntennetwerk.md` |
| `atc.DynamicRoutes 1` | Standaard aan. Alle vertrekken en aankomsten rijden over routes die het spel zelf uitrekent, elk vliegtuig zijn eigen tijdelijke spline over het netwerk: vertrek van de pushback naar de baan, aankomst van de afrit naar de gate (uitrol, afrit en de laatste 30 m blijven van de vaste route). Landen en opstijgen blijven hetzelfde. Sinds stap 7 (8-12-2026) staan er geen vaste vertrek- en aankomstroutes meer in de map, dus dit moet aan blijven (`0` werkt alleen nog met de oude map uit `Saved/Backup_before_Step7Phase3`). Het netwerk leert een nieuwe route in stukjes van hoogstens `atc.NetworkAddMs` (1,5) ms per frame. Stap 4 |
| `atc.FixedDepartureRoutes 0` | Standaard (sinds stap 7, deel 3). Vaste vertrekroutes (`Route.*.Rwy*`) worden bij Play weggelaten: elk vertrek plant zijn eigen weg, de routenaam (bijvoorbeeld `G7.Rwy36L`) is alleen nog een label voor gate en baan. In de EHAM-map staan ze ook niet meer; `1` gebruikt ze weer in een map die ze nog heeft. Een spawnpunt of `ATC.Spawn` met zo'n routenaam plant de weg vanaf het eind van de pushback van die gate. Geldt vanaf de volgende Play. Stap 7, deel 1 |
| `atc.FixedArrivalRoutes 0` | Standaard (sinds stap 7, deel 3). Vaste aankomstroutes (`Route.*.Arr*`) worden bij Play weggelaten en staan ook niet meer in de EHAM-map: elke landing krijgt een route die het spel zelf uitrekent. Uitrol op de middellijn, de afrit komt uit de afritten van het netwerk (kleine toestellen rond 57 % van de baan, grote rond 70 %), daarna plant het vliegtuig zelf naar zijn gate. Er worden ook routes over de volgende, de laatste en een eerdere afrit gepland, voor als de eigen afrit bezet is. Beide bij opstarten op 1 (oude map): `-ini:Engine:[ConsoleVariables]:atc.FixedDepartureRoutes=1,[ConsoleVariables]:atc.FixedArrivalRoutes=1` (één `-ini:`, een tweede wordt niet gelezen). Stap 7, deel 2 |
| `ATC.RemoveFixedRoutes [list]` | Editor, met EHAM open: haalt alle vaste vertrek- en aankomstroutes (en hun Alt-, Late-, Early- en End-banen) uit de map en slaat hem op; de pushbacks blijven. Spawnpunten op zo'n route houden de routenaam (`RouteTag`). Andere verwijzingen worden in de log genoemd. `list` = alleen zeggen wat het zou doen. Gedaan op 8-12-2026: 283 routes weg, 33 pushbacks over, back-up in `Saved/Backup_before_Step7Phase3/EHAM.umap`. Stap 7, deel 3 |
| `ATC.NetworkCheck` | Bouwt het taxinetwerk opnieuw (een paar seconden) en zegt welke routes anders zijn dan wat de toevoegingen tijdens het spel maakten, met de eerste regel die verschilt. Voor het controleren van stap 3. Daarna horen de tijdelijke routes bij de volledige build: weghalen bouwt dan alles opnieuw (6 s) |
| `ATC.CheckPlanned` | Maakt voor elke gate en afrit de geplande route en zegt hoe soepel de overgang is: van pushback naar taxiroute, en bij aankomst van de vaste route naar de geplande en terug (`departures` of `arrivals` = alleen die, `show tag+tag` = die routes meter voor meter). `landings 27` (of `06`, `18C`, `all`) = elke gate de geplande landing naast de vaste: afrit, lengte, krapste bocht, kruisingen, tijd (`show G7+D43` = die routes meter voor meter, `points` = elke route als punten om 10 m). `takeoffs` = elke start vanaf de standplaats, met welke pushback (vast of gepland, met richting); `points` erbij = de laatste 800 m als punten om 5 m en de geplande pushbacks |
| `ATC.Network` | Het taxinetwerk in de log: alle reserveringen, wie op wie wacht, en wat de botsingscontrole zag (`plot` = plaatje in `Saved/ATC`, `plot KLM1023 500` = 500 m rond dat vliegtuig) |
| `ATC.Claims 1` | De gereserveerde stukken taxibaan boven de taxibanen tekenen (één kleur per vliegtuig, rood = wacht erop) |
| `atc.ClaimSeparation 1` | Standaard aan. Een reservering houdt de taxi-afstand (60 m, meer achter een heavy) tot wie over dezelfde lijn rijdt, ook bij invoegen. `0` = alleen de plek zelf telt (zoals voor 21-12-2026) |
| `atc.LogLateStops 1` | Logt elk vliegtuig dat verkeer te laat ziet (minder ruimte dan een normale stop nodig heeft): snelheid, afstand, hoek en wat het daarvoor zag |

Editor-only (Output Log > Cmd, of headless met `-ExecCmds`):
| Commando | Doet |
|---|---|
| `ATC.CreateExampleContent` | Alle voorbeeld-assets en de showcase-map opnieuw (gooi eerst `Map_Showcase_ATC.umap` weg) |
| `ATC.SetupEHAM` | In de open EHAM-map: 26 gates met pushback-, vertrek- en aankomstroute over de gele lijnen, scenario's, en daarna `ATC.SetupEHAMTraffic`. Maakt eerst één keer een kopie in `Saved/Backup_before_ATCSetup` |
| `ATC.SetupTowerPanels [list]` | Radiolog en strip-paneel op de console in de toren die naar baan 27 kijkt (vrije schermen van het torenmodel). Slaat de map op, kopie eerst in `Saved/Backup_before_TowerPanels` |
| `ATC.PlaceHotel747 [list]` | De 747 in de tuin van het Corendon Village Hotel (Badhoevedorp) in Corendon-kleuren, op de plek van de echte uit de luchtfoto. Het NCA-model daar wordt verborgen. Nog een keer = opnieuw. Slaat de map op, kopie eerst in `Saved/Backup_before_Corendon` |
| `ATC.ParkAtHangars [list]` | De geparkeerde modellen uit de map die geen gate zijn (13 bij de pieren) verbergen, en vliegtuigen neerzetten zoals op Google satellite: een 787-9 en een 777 bij Hangar 10, drie Embraers bij gebouw 410, de OrangePride-777 bij Hangar 14, drie 737's bij Hangar 11, 10 zakenjets en 8 propvliegtuigen op het GA-platform van Schiphol-Oost. Nog een keer = opnieuw. Slaat de map op, kopie eerst in `Saved/Backup_before_Hangars` |
| `ATC.SetupEHAMTraffic` | Alleen het verkeer: spawnpunten, traffic mix, traffic director, GMI-camera's op de torenschermen, radiolog, scenario's `EHAM_Dag`, `EHAM_DagZelf`, `EHAM_Verkeer`. Let op: dit bouwt ook de traffic director opnieuw (daarna `ATC.AddParkedGates`) |
| `ATC.SetupGMI` | Alleen de GMI-camera's van Schiphol opnieuw, op de schermen van het torenmodel in Toren Centrum. Andere schermen: `ATC.SetupGMI SketchUp_Model13/TWR_Rechts_Mat SketchUp_Model15/CCIS_Mat ...` (in camera-volgorde). Kopie van de map in `Saved/Backup_before_GMI` |
| `ATC.TowerScreens Tower.EHAM.Centrum 12` | Alle schermen van het torenmodel binnen 12 m van het oog, met naam (`actor/materiaal`), maat, richting en afstand |
| `ATC.CreateCameraInput` | De input-acties en de mapping voor de camera's (`/ATCSim/Input/IA_GMI_*`, `IMC_GMI`) opnieuw |
| `ATC.TrafficOnPlay 1` | Gewoon Play als levend vliegveld: verkeer start en je staat in de eerste toren (`0` = de map zoals hij is). Slaat map en luchthaven op |
| `ATC.SetupFleet` | Alle vliegtuigtypes met de modellen en liveries uit het project, en de Schiphol traffic mix |
| `ATC.CheckRoutes` | Controleert of de taxiroutes van EHAM op het asfalt liggen (log + `Saved/ATC/route_check.png`), waarschuwt als een aankomstroute dwars op zijn stand eindigt, en zet bij elke aankomstroute hoeveel baan erachter ligt (voor de landing) |
| `ATC.AddParallelRoutes` | Geeft elke EHAM-vertrek- en aankomstroute een parallelle variant over de andere taxibaan, waar die er is (`Alternatives`; plaatje `Saved/ATC/parallel_routes.png`). Opnieuw draaien vervangt ze. Kopie van de map in `Saved/Backup_before_ParallelRoutes` |
| `ATC.AddParkedGates` | De vliegtuigen die in de EHAM-map geparkeerd staan (statische en skeletal modellen uit `Datasmith/Vliegtuigen`) doen mee in het verkeer: elk krijgt een gate op zijn stand, of houdt de verkeersgate waar hij al op staat. Nieuwe tags gaan eerst in `ATCSimTags.ini`: dan de editor opnieuw starten en nog een keer draaien. Daarna `ATC.CheckRoutes` en `ATC.AddParallelRoutes`. `list` = alleen laten zien. Kopie van de map in `Saved/Backup_before_ParkedGates` |
| `ATC.AddAllStands [list] [stand...]` | Elke standplaats van het taxinetwerk die nog geen gate is wordt er een (08-12-2026): stand + pushback, de taxiroutes worden live gepland. Een geparkeerd model op de stand hoort bij die gate. Groot (wide-body): vracht en waar de volgende stand 55 m of verder weg is. Vertrek per pier (B, C, H: 24; D t/m G: 36L; de rest de kortste). Alleen een gate als het spel vanaf het eind van de pushback echt een route kan plannen. Nieuwe tags eerst in `ATCSimTags.ini`: editor opnieuw starten en nog een keer draaien. Een tweede run vervangt de eerste. `list` = alleen laten zien. Kopie van de map in `Saved/Backup_before_AllStands` |
| `ATC.AddEndExits [list]` | Elke gate een aankomst op 27 over de laatste afrit aan het einde van de baan (`Route.EHAM.<gate>.End.Arr27`): daar rolt een landing naartoe als zijn andere afritten bezet zijn. Daarna `ATC.CheckRoutes`. Kopie in `Saved/Backup_before_EndExits` |
| `ATC.ReplaceMapModels <map> <mesh> <verf> [list]` | Zet ons model op de plek van de geparkeerde modellen uit die Datasmith-map die geen gate zijn (bijv. de kapotte KLM 100 jaar 787-10: `787-10_KLM /Game/Aircraft/Fleet/Bodies/SM_Body_B789 /Game/Aircraft/Fleet/Liveries/MI_b789_K100`) |
| `ATC.BakeTaxiGraph [list]` | Leest het knooppuntennet (`Data/TaxiGraph/EHAM.txt`, gemaakt door `node Tools/Lines/bake.js`) in als `/Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM` (`UTaxiGraphData`), met de hoogte van de grond. Plaatje in `Saved/ATC/taxigraph_asset.png`. Stap 1 van `Docs/Plan_Knooppuntennetwerk.md` |
| `ATC.BakeStopMarks` | Leest de geverfde stopstrepen van de standplaatsen (`Data/TaxiGraph/EHAM_stopmarks.txt`, gemaakt door `node Tools/Lines/stopmarks.js`) in `DA_TaxiGraph_EHAM`: 1048 strepen bij 154 standplaatsen (16-12-2026; eerst 646 bij 91: een lange rechte lijn die ver weg begint en bij de stand eindigt werd overgeslagen). Kopie van de oude asset in `Saved/Backup_before_StopMarks_2026-12-16` |
| `ATC.BakeLeadOffs` | Leest de geverfde afritlijnen (`Data/TaxiGraph/EHAM_leadoffs.txt`, gemaakt door `node Tools/Lines/leadoffs.js`) in `DA_TaxiGraph_EHAM`: een landing rijdt daar over de gele lijn van de baan af in plaats van een eigen bocht (09-12-2026: 21 van de 71 afritten) |
| `ATC.AimingPoints` | Meet per baankop hoe ver de grote witte blokken (aiming point) achter de drempel liggen, en zet onderaan de regel voor `TouchdownFromEndM` in `TrafficDirector.cpp` |
| `ATC.PlanRoutes [deel van een tag]` | Plant elke vaste route opnieuw over `DA_TaxiGraph_EHAM` (`ATCTaxiPlanner::FindRoute`) en zegt hoe ver ze uit elkaar liggen, hoeveel meter elk tegen rechts houden in rijdt; met een filter ook de taxibanen van de geplande route. Plaatjes van de ergste in `Saved/ATC/planroute_*.png`. Stap 2 |
| `ATC.AddRunwayRoutes Rwy36C:24/36L Rwy18L:36L/24 Arr06:far Arr18C` | Routes voor de andere baancombinaties bij de gates die er zijn: `Rwy36C:24/36L` = wie nu van 24 vertrekt krijgt ook een route naar 36C (lukt dat niet: 36L), vanaf het eind van zijn pushback; `Arr06` = elke gate een aankomst van 06, die op het laatst over zijn eigen aankomstroute gaat (`Arr06:far`: ook de smalle toestellen over de verre afrit). Tags eerst in `ATCSimTags.ini`. Daarna `ATC.CheckRoutes`. `list` = alleen laten zien (+ `Saved/ATC/eham_runway_routes.png`). Kopie van de map in `Saved/Backup_before_RunwayRoutes` |
| `ATC.RemoveRoutes Rwy36C Rwy18L` | Haalt de routes weg waarvan de tag zo eindigt en slaat de map op. Daarna pas de tags uit `ATCSimTags.ini` halen. `list` = alleen laten zien |
| `ATC.ProbeEHAMGates 36L 36C D7 E18` | Probeert routes voor stands zonder iets te plaatsen (log + `Saved/ATC/eham_probe.png`) |
| `ATC.ImportRadioVoice` | Radiofragmenten uit `Plugins/ATCSim/Data/Radio` importeren (eerst `Tools/MakeRadioVoice.ps1`) |
| `ATC.BuildSchematicMap EHRD` | Schematische map + stand + routes + scenario uit OSM (`EHRD`, `EHLE`, `EHGG`, `EHBK`) |
| `ATC.MapSurvey` / `ATC.MapPlot` / `ATC.MapPath` | Bovenaanzicht van de geschilderde lijnen, detailplot, testroute (PNG in `Saved/ATC`) |
| `ATC.MapNear x y r` / `ATC.MapFind naam` | Objecten rond een punt (met hoogteprofiel) / op naam |
| `ATC.GeoFit EHAM RunwayMarkings 52.3075170 4.7624393 -90` | Legt de OSM-banen over de baanverf en meet noordrichting en verschuiving |
| `ATC.PlotOsm EHLE 52.4612 5.5230 150` | OSM-data rond een punt, om stands te kiezen |
| `ATC.CreatePrecipitation` | Regen en sneeuw (Niagara + materialen) opnieuw |
| `ATC.CreateAircraftLights` | Lamp-mesh en -materiaal van de vliegtuiglampen (`/ATCSim/Lights`) opnieuw |
| `ATC.CreateTaxiLights` | Lamp-mesh en -materiaal (`/ATCSim/Lights`), het gele lijnmateriaal en het schermmateriaal opnieuw |

## Wat zit waar
| Module | Belangrijkste klassen |
|---|---|
| `ATCSimCore` | `UATCSimClockSubsystem` (UTC-klok), `ATCUnits`, gameplay tags `Cmd.*` en `Event.*`, `UATCSimSettings` (Project Settings > Plugins > ATC Sim) |
| `ATCAircraft` | `AATCAircraft`, `UAircraftMovementComponent`, `UTaxiControllerComponent`, `UPushbackControllerComponent`, `ATaxiRoute`, `ATaxiStopMarker`, `AStand`, `UTrafficSubsystem`, `UTaxiNetworkSubsystem`, `UAircraftTypeData`, `IAircraftCommands`, `IAircraftInfo`, `UAircraftSpawnSubsystem`, `AAircraftSpawnPoint`, `UTrafficMixData`, `ATrafficDirector` |
| `ATCCamera` | `AGMICamera`, `UPTZControllerComponent`, `AMonitorDisplay`, `ULensSetData`, `ULensLibrary`, `UGMICameraSubsystem` (renderbudget en bediening), `UGMICameraSettings` (Project Settings > Plugins > ATC Sim Camera), `UGMICameraPanel` |
| `ATCEnvironment` | `UWeatherSubsystem`, `UTimeOfDaySubsystem`, `ULightingRigComponent` / `AEnvironmentRig`, `UWeatherPresetData`, `IWeatherListener`, `IDayNightListener` |
| `ATCAirports` | `UAirportData`, `UScenarioData`, `UAirportSubsystem`, `AScenarioStarter`, `URadioSubsystem`, `URadioVoiceData`, `ARadioLogDisplay`, `ATowerStripPanel`, de console-commando's |
| `ATCSimEditor` | Validatie van verwijzingen buiten het project, voorbeeldcontent, Schiphol-setup, radio-import, tests |

Blueprints (laag "samenstelling"): `/ATCSim/Blueprints/BP_Aircraft_Base`, `BP_Stand`, `BP_GMICamera`, `BP_MonitorDisplay`, `BP_EnvironmentRig`,
`BP_AircraftSpawnPoint`, `BP_RadioLogDisplay`.

## Zelf iets toevoegen
- **Vliegtuigtype**: dupliceer `DA_AircraftType_B738`, vul afmetingen en snelheden in. Zonder mesh krijg je een blok-placeholder op ware grootte.
  Een andere maatschappij met een eigen model: voeg een `Livery` toe (`Airline` = ICAO-code, bijv. `DLH`, plus `Mesh` en `MeshOffset`).
  Een vliegtuig met callsign DLH123 krijgt dan dat model. `ATC.SetupFleet` rekent de `MeshOffset` zelf uit.
  Alleen een andere beschildering: `Mesh` = een romp uit `/Game/Aircraft/Fleet/Bodies` en `Paint` = een materiaal uit `Fleet/Liveries` (komt op het vak `PAINT`).
  `OneIn` = 4: maar 1 op de 4 vluchten van die maatschappij heeft hem (de OrangePride van KLM). Zelf maken: zie `Art/README.md`.
- **Vrachtvliegtuigen** (747-400F, 777F) komen alleen op de vrachtstands (`CargoStands` van de `TrafficDirector`), passagiersvliegtuigen nooit.
- **Weerbeeld**: dupliceer een `DA_Weather_*` in `/Game/Environment/Weather`. `ATC.Weather <naam>` werkt meteen.
- **Route**: sleep een `TaxiRoute` in de map, teken de spline over de taxibaan en geef een `RouteTag` (tags staan in `Plugins/ATCSim/Config/Tags/ATCSimTags.ini`). Stops: sleep een `TaxiStopMarker` naast de lijn en zet hem in `Stop Markers`. Snelheidszones en waypoints gaan op afstand (cm).
  - **Uit stukken**: vul `Legs` met losse taxibaanstukken (routes). De spline volgt ze achter elkaar met een ronde bocht op elke aansluiting (`JoinRadiusCm`); stops, waypoints en zones komen mee. Tijdens het spelen: `StartTaxiVia([stukken])` op de TaxiController (Blueprint), of `ATaxiRoute::JoinRoutes`.
  - **Parallelle baan**: zet een tweede route met hetzelfde begin en eind over de andere taxibaan in `Alternatives`. Bij het begin van de taxi kiest het netwerk de baan (zie hieronder).
- **Standplaats**: `BP_Stand` neerzetten (pijl = neus), `Stand Tag` invullen, pushback-optie met een route die bij de standplaats begint.
- **Luchthaven**: `DA_Airport_<ICAO>` met map, torenposities en geo-referentie: `Latitude`/`Longitude` liggen op `MapOrigin`,
  `NorthOffsetDeg` is de yaw van het ware noorden (-90 = noorden langs -Y). `GeoToMap(lat, lon)` rekent een WGS84-positie om naar de map.
- **Scenario**: dupliceer `DA_Scenario_Showcase`. Vliegtuigen krijgen een standplaats en route; events zijn opdrachten op een tijd na de start.

## Taxibaanlampen (follow the greens)
Elke taxiroute heeft groene middenlijnlampen (om de 15 m, in bochten 7,5 m) en een rode stopbar bij elke stop die klaring nodig heeft.
- Taxiet er een vliegtuig, dan gaan de lampen tot 400 m vóór het vliegtuig aan, tot aan de eerstvolgende stopbar. Achter het vliegtuig gaan ze uit.
- De stopbar is rood tot de klaring (`ATC.Cmd <callsign> Continue`). Daarna is hij uit tot het vliegtuig 40 m voorbij is, dan gaat hij weer aan.
- De stopbar ligt op de geschilderde stopstreep (het waypoint met dezelfde naam als de stop), anders 30 m voorbij de stop.
- Pushbackroutes van een standplaats hebben geen lampen.
- Alle lampen van een route zijn één draw call. Een brandende lamp wordt groter met de afstand (en kleiner bij inzoomen),
  zodat hij vanuit de toren een paar pixels groot blijft. Overdag en 's nachts even fel op het scherm.
- Instellen per route: `Taxi|Lights` (aan/uit, afstand, breedte stopbar, hoe ver vooruit).
- De lampen worden pas bij Play gebouwd; in de editor-viewport zie je ze niet. Daar crashte de editor op
  ("Shader compilation failures are Fatal"): de selectie-pass van de editor kan geen pipeline maken voor een materiaal dat vertices verschuift.
  De maps zelf (ook EHAM) zijn er niet voor aangepast.

## Verkeer: spawn manager, afstand houden en een drukke dag
**Spawn manager** (`UAircraftSpawnSubsystem`). Zet vliegtuigen tijdens het spelen op een route.
- Een `FAircraftSpawnRequest` bevat route (of `RouteTag`), plek in m, type of `UTrafficMix`, callsign (leeg = automatisch, bijv. KLM1427),
  eindstop of -afstand, `bStartTaxi`, `bRemoveAtRouteEnd` en `InitialSpeedKt`.
- `RequestSpawn` zet het vliegtuig meteen neer, of zet het in een wachtrij als de plek bezet is. De rij wordt elke 0,5 s opnieuw geprobeerd,
  wie eerst vraagt gaat eerst. Zo staan vliegtuigen nooit in elkaar.
- Gespawnde vliegtuigen zijn gewone `AATCAircraft`: dezelfde taxi-, pushback-, snelheids-, lampen- en afstandslogica.
- Blueprint: `RequestSpawn`, `TrySpawn`, `Despawn`, `MakeCallsign`, event `OnAircraftSpawned (Aircraft, Callsign)`.

**Spawnpunt** (`BP_AircraftSpawnPoint`). Sleep hem naast een route: hij springt op de lijn en wijst langs de route. Instellen: `SpawnPointTag`,
`TrafficMix` of `Type`, `EndStop`, `Count`/`IntervalSeconds` voor een stroom, `bSpawnOnBeginPlay`. Blueprint: `SpawnOne`, `StartStream`, `StopStream`,
`MakeRequest` (aanpassen en zelf aan de spawn manager geven).

**Met de hand op een route.** Zet een `BP_Aircraft_Base` in de map en vul `Placed On Route` in: in de editor springt hij op de lijn, bij Play taxiet hij
(`bTaxiOnBeginPlay`) tot `PlacedEndStop` of het eind van de route.

**Data.** `UAircraftTypeData` (afmetingen, snelheden, model), `UTrafficMixData` (welke types met welke maatschappijen en hoe vaak; `DA_TrafficMix_EHAM`).
Scenario's: `Spawns` (tijd, spawnpunt of route, aantal, interval) en `bStartTrafficDirector`.

**Afstand houden.** Elk taxiënd vliegtuig kijkt vijf keer per seconde zijn route vooruit, tot remafstand + 150 m.
- Staat er een ander vliegtuig op (lichaam + spanwijdte), dan remt het en stopt 60 m achter de staart (`TaxiSeparationM`, Project Settings > ATC Sim > Traffic).
- **Altijd op de lijn.** Het hoofdlandingsgestel staat exact op de spline (getest: 0,00 cm ernaast). Verkeer verandert alleen de snelheid.
- **Reserveringen** (`UTaxiNetworkSubsystem`). Elk vliegtuig rijdt alleen over taxibaan die voor hem gereserveerd is:
  - van net achter de staart tot remafstand + 150 m vooruit;
  - een kruising in één keer tot de staart erdoor is, zodat niemand op een kruising stilstaat;
  - een tweerichtingsstuk (een andere route tegengesteld binnen 90 m) alleen als niemand er tegemoet komt. Dan zit het op slot tot hij er
    doorheen is. Wachten gebeurt 100 m ervoor.
- **Wachtrij.** Wie het langst wacht, gaat eerst, bij kruisingen, tweerichtingsstukken en pushbacks. Een landing telt alsof hij al 2 min
  wacht (`LandingHeadStartSeconds`): hij gaat vóór wie korter wacht, en wie langer wacht houdt hem in de stapel.
- **Pushback** start pas als het pushbackpad en het eerste stuk van de taxiroute erna vrij zijn. Op de eerste 700 m van die taxiroute
  mag dan niemand meer tegen hem in komen (`ReserveAheadM`): een pier-taxibaan is van de vertrekker tot hij erdoor is.
- **Landing** vraagt op final zijn afrit aan: tot 90 m naast de baan plus de eigen lengte, op de aankomstroute of een parallelle baan
  die vrij is (daarna blijft hij op die baan). Is zijn afrit bezet, dan rolt hij door naar de volgende of remt hij voor een eerdere;
  zijn die ook bezet, dan rolt hij door tot het einde van de baan en gaat hij daar eraf (01-12-2026, routes `Route.EHAM.<gate>.End.Arr27`
  van `ATC.AddEndExits`). Pas als ook dat einde bezet is maakt hij een doorstart en verlaat hij het circuit.
- **Wachtstapel.** Een landing verschijnt pas op final als een afrit nu vrij te maken is (niemand erop, niemand die er langer op wacht)
  en de vorige landing op die baan 75 s eerder kwam en al 26 s neer is (na een heavy 45 s; 16-12-2026). Hoogstens 5 min, daarna komt hij toch (`MaxHoldingSeconds`,
  `LandingSpacingSeconds`).
- **Parallelle banen.** Een route met `Alternatives` krijgt de baan zonder tegenliggers, anders de rechter (`bKeepRightOnParallelTaxiways`).
- **Instellen:** `TaxiSeparationM`, `TrafficLookAheadM`, `WingtipClearanceM`, `LandingHeadStartSeconds`, `MaxHoldingSeconds` en
  `LandingSpacingSeconds` in Project Settings > ATC Sim > Traffic.
- **Controle.** Een botsingscontrole kijkt 4× per seconde of twee vliegtuigen overlappen, en een deadlockcontrole of vliegtuigen in een
  kring op elkaar wachten (ook achter elkaar). Na 60 s geeft één uit de kring 30 s zijn stuk vóór de neus en zijn plek in de rij terug.
  Beide staan in de log en in `ATC.Network`.
- In de status staat bijvoorbeeld "Taxiing 0 kt, behind KLM1201". Event: `Event.Taxi.Traffic`.

**Traffic director** (`ATrafficDirector`, in EHAM: `TrafficDirector_EHAM` met 144 gates: 33 van eerder en 111 van `ATC.AddAllStands`,
zie *Alle standplaatsen* hieronder). Laat een gewone dag zien:
1. Aankomsten vliegen de eindnadering (6 km, 3° glijpad), flaren, zetten ongeveer 450 m achter de baandrempel neer en remmen af tot 40 kt
   op 36C of 36R. Daarna nemen ze de afrit en taxiën ze naar een vrije gate, het laatste stuk over de lead-in-lijn: neus naar de terminal.
   Kruisend verkeer wacht zolang de landingsbaan bezet is (`bVisibleLandings`, `LandingRunwaySeconds`).
2. Na de turnaround (4–8 min, ingekort) volgt pushback naar het noorden, oosten, zuiden of westen.
3. Daarna taxiën ze naar 36L of 24, krijgen hun lijn-op-klaring en starten echt: aanloop, rotatie bij VR, klimmen.
- Vrije gates passen bij het type: E, F, G en de hoge D-nummers zijn voor wide-bodies.
- Een collega geeft de klaringen, met één vertrek per baan per 80 s; kruisingen en starts wachten tot de baan echt vrij is en wie het
  langst wacht gaat eerst (zie *Stoppen, parkeren en de baan oversteken*). Met `ATC.TrafficDirector auto 0` of scenario `EHAM_DagZelf` geef je ze zelf.
- Bij de start staat er ook al een vertrekker in de rij voor 36L en voor 24 (`bDeparturesAtStart`): de eerste starts komen na een paar minuten.
- **De geparkeerde vliegtuigen van de map rijden mee.** Een gate met `ParkedModels` krijgt bij de start altijd een vliegtuig van hetzelfde
  type en dezelfde maatschappij (`ParkedType`, `ParkedAirline`); het model zelf wordt verborgen. Ze vertrekken verspreid over het eerste uur
  (`ParkedModelDepartureSeconds`), niet allemaal tegelijk. Wordt zo'n vliegtuig weggehaald vóór zijn pushback (een scenario maakt het
  vliegveld leeg), dan staat het model er weer. 59 van de 61 modellen doen mee; een kopie die precies op een ander model stond verdwijnt
  met dat model, en een NCA 747 ver buiten het platform (geen taxilijn in de buurt) blijft staan.
- **Geen pushback door een geparkeerd vliegtuig.** Voor de pushback kijkt de director langs de pushbackroute en het platformdeel van de
  taxiroute (elke 5 m) of de romp en vleugels een ander vliegtuig raken, ook een geparkeerd vliegtuig. Zo ja, dan wacht hij 30 s. Een
  aankomst gaat ook alleen naar een gate waarvan het laatste stuk vrij is (een A380 op G9 houdt G7 dicht).
- **Niet kop op kop over het platform.** Een vertrekker wacht ook met zijn pushback als een ander vliegtuig over zijn platformdeel recht
  op hem af zal komen (binnen 30 m, de andere kant op): een vertrekker die al rijdt of een aankomst die eraan komt. Een aankomst kiest om
  dezelfde reden een andere gate. Op het vrachtplatform duwt S63 naar het oosten en S74 naar het westen; zonder deze regel liepen twee
  747's daar vast. Log: `pushback waits, ... comes the other way over the platform`.
- **Vertrekmanagement**: hoogstens 5 vertrekkers tegelijk op weg naar dezelfde baan (`MaxDeparturesTaxiing`); de volgende blijft nog even
  aan de gate, zoals met de opstarttijden van CDM.
- In de editor: `Gates`, `TrafficMix`, `ArrivalsPerHour`, `TurnaroundSeconds`, `InitialOccupancy`, `MaxInitialAircraft`, `ParkedModelDepartureSeconds`,
  `MaxDeparturesTaxiing`, `bAutoClearances`, `bStartOnBeginPlay`.
- Vloot (`DA_TrafficMix_EHAM`): KLM (787-9, 787-10, 777), KLM Cityhopper (E190), Transavia en TUI (737), easyJet, Vueling en Iberia Express (A320),
  Finnair, Lufthansa, Qatar en Singapore (A350), Delta (A330), Korean, American en Air New Zealand (777), Norwegian (787-8), FedEx (777F),
  China Airlines Cargo en NCA (747), Emirates (A380). Maatschappijen zonder stemfragment worden in de radio gespeld (Quebec Tango Romeo ...).

**Alle standplaatsen** (08-12-2026, `ATC.AddAllStands`). Het taxinetwerk heeft 166 standplaatsen. Eerst hadden er 33 een gate, nu 144.
- 111 nieuw: 34 groot, 19 vracht (R en S), 20 met een geparkeerd model erop. Plaatje: `Saved/ATC/alle_standplaatsen_klaar.png`.
- **Diepte.** Een stand moet minstens 55 m diep zijn (neus tot einde van de stand), anders staat de staart op de taxibaan erachter
  (live: een B789 op P10 werd geraakt). Groot (wide-body) pas vanaf 100 m.
- 22 krijgen geen gate: te ondiep (C14 G71 J82 P10 P12 P15 P16), hun pushback komt niet op het netwerk uit of hun kaartdata klopt
  niet met de lijn op de grond (B32 C11 D2 D4 D7 E3 G9 H2 M5 P13 P14 PA PB PC PD).
- Y74 krijgt geen landingen: zijn lijntje ligt los van het netwerk en er is geen taxibaan recht achter de stand.
  Hij krijgt wel een vliegtuig bij de start, dat gewoon vertrekt.
- **Overlappende standplaatsen** (minder dan 30 m uit elkaar, zoals de MARS-standen A33/A34/A43): zolang er op de ene een vliegtuig staat
  of naartoe rijdt, wordt de andere niet gebruikt.
- **Een druk Schiphol** (21-12-2026, gebruiker: "zorg dat schiphol heel druk lijkt"): bij de start 80 vliegtuigen aan de gates
  (`MaxInitialAircraft`, was 40), 85 % van de gates (`InitialOccupancy`), alle geparkeerde modellen van de map komen tot leven
  (`ParkedModelShare` 1), 40 aankomsten per uur (68 met twee landingsbanen) en een turnaround van 20-60 min (`TurnaroundSeconds`, was 4-8 min),
  zodat de gates vol blijven. Plaatjes: `Saved/Screenshots/ATC/busy_D.png`, `busy_FG.png`.
- **Bij de start hoogstens 80 vliegtuigen aan de gates** (`MaxInitialAircraft`): eerst de gates met een geparkeerd model,
  daarna de rest naar verhouding over de pieren (de k-de gate van een pier met n gates op plek (k + 0,5) / n, binnen de pier willekeurig).
  Zo staan ze over het hele veld verspreid. 60 % van 144 zou ongeveer 86 vliegtuigen zijn die allemaal meerekenen.
- **Balans** (deel 3, 08-12-2026). Een aankomst gaat naar de vrije gate die het minst gebruikt is (`GateUses`: bij de start en per aankomst).
  Zijn er meer, dan die op de rustigste pier (het kleinste deel van zijn gates bezet), en dan willekeurig. Komt er iemand tegemoet over
  dat platform, dan probeert hij een andere pier. Live 40 min: 60 gates gebruikt en geen enkele twee keer (was 57, waarvan 3 dubbel);
  pier G kreeg 4 vliegtuigen (was 0). Live 80 min: 81 gates, geen enkele twee keer, 40 landingen en 58 starts, geen botsingen,
  doorstarts of vastlopers, score 98. Plaatje: `Saved/ATC/gates_gebalanceerd.png`.
- **Route tot op de stand.** Bij de nieuwe standplaatsen ligt het punt van de stand in het netwerk bij de neus. De route stopt waar het
  hoofdlandingsgestel moet staan, schuift over de laatste 40 m rustig naar de stand als de lijn een meter ernaast ligt, en rijdt niet
  door en terug. Heeft de stand geen eigen lijn in het netwerk (pier A, Y), dan mag de landing van beide kanten komen en rijdt hij het
  laatste stuk recht de stand op. Ligt het lijntje los (S74 t/m S82, B17, B27), dan rijdt hij naar een taxibaan recht achter de stand.
- Check: `ATC.CheckPlanned landings all` 715 van de 720 landingen gepland (5 banen, alleen Y74 niet), gemiddeld 9,8 ms;
  `ATC.CheckPlanned takeoffs all` 432 van de 432.
- Live 40 min: 19 landingen en 27 starts, geen botsingen, doorstarts of vastlopers, score 98. De 13 aankomsten gingen naar
  13 verschillende gates, 11 daarvan nieuw. Met het vooruit plannen en de kop-op-kop-regel: 20 landingen (27: 7, 18R: 8, 06: 3, 18L: 2)
  en 21 starts (24: 12, 36C: 8, 36L: 1), alle banen gebruikt, geen vastlopers, score 99.

Gemeten in EHAM (26 okt, 40 min speltijd): 10 landingen, 11 doorstarts, 17 pushbacks, 18 starts, 198 radio-uitzendingen, geen overlap
en geen vastlopers. De meeste doorstarts: aankomsten van 36C en vertrekken naar 36L rijden ten noorden van de terminal over dezelfde
taxibaan tegen elkaar in (zie sectie P van het ontwerpdocument). Op 21 okt (25 min, nog zonder reserveringen) waren het 16 aankomsten,
19 pushbacks en 10 starts, maar toen keek nog niets naar overlap.

Gemeten op 27 okt, met de geparkeerde modellen erbij (62 vliegtuigen aan de gates bij de start, 40 min speltijd): 11 landingen,
12 doorstarts, 25 pushbacks, 18 starts, 247 radio-uitzendingen, geen overlap en geen vastlopers. Daarbij bleek dat aankomsten sinds
21 okt dwars op hun stand eindigden (de route ging naar de geschilderde lijn die het dichtst bij het hoofdlandingsgestel lag); nu komen
ze over de lead-in-lijn binnen en zijn alle gates opnieuw gebouwd.

**Verder richting volledige AI-simulatie:**
- vluchtschema's (OAG-achtig) in plaats van een gemiddeld aantal per uur;
- doorstarts die terugkomen in het circuit, en naderingen met radarafstand tussen de vliegtuigen;
- slot- en de-icing-wachtrijen;
- multiplayer met instructeur;
- taxiroutes op aanvraag (A* tijdens het spelen) in plaats van vooraf per gate.

## Banen: elke 5 minuten een andere combinatie
Er is geen weer, dus de director wisselt zelf de banen (08-12-2026): elke 5 minuten de volgende combinatie
(`ATrafficDirector::RunwayCombinations`, echte Schiphol-combinaties). Zo krijgt elke baan verkeer. Op 18L landt niemand
(16-12-2026: de Aalsmeerbaan is daar alleen om te starten).

| Combinatie | Landen | Starten |
|---|---|---|
| 27/24 (begin) | 27 | 24 |
| 18R/24 | 18R en 18C om en om | 24 |
| 18R/18L | 18R en 18C om en om | 18L |
| Mixed | 18R en 18C om en om | 24 en 18L |
| 18R/36C | 18R en 18C om en om | 18L |
| 06/36L | 06 | 36L |
| Piek (alleen in de spits) | 18R en 18C om en om | 24 en 18L |

**Twee landingsbanen** (21-12-2026, `atc.DualArrivals 1`, standaard). Landt de Polderbaan (18R), dan landt 18C er altijd om en om bij,
zoals Schiphol in de spits. Gekozen: 18C en niet 36C (een 36C-nadering komt laag over de starts van 24). Daarom start er niemand meer
van 36C: die gaan van de Aalsmeerbaan 18L. `atc.DualArrivals 0` = de oude tabel (18R alleen, starts van 36C).
- Met twee landingsbanen 1,7 keer zoveel landingen (`PeakArrivalFactor`): 40 per uur wordt 68 per uur.
- **Langere eindnadering**: een landing begint 12 km voor de touchdown (was 6 km), op ~630 m hoogte. Zo zie je er vanuit de toren
  meerdere tegelijk op de nadering, per baan een eigen rij. De laatste 6 km zijn zoals eerst (iets langzamer naar de drempel; de afrit
  wordt pas op 6 km gevraagd, zodat de grond niet langer op hem wacht).
- **Afstand**: per baan een eigen rij (holding stack). Een landing komt pas als die ervoor van de baan af is (85 s, heavy 104 s)
  17 s voordat hij zelf op 500 m van de drempel is, en minstens de wake-afstand erachter (2,5 NM klein, 3 NM, achter een heavy 4-5,
  achter een A380 6-7 NM). Gemeten (live, normale snelheid): 3,3 tot 6,8 NM tussen twee landingen op dezelfde baan, 3 tegelijk op de nadering (2 op 18C, 1 op 18R).
- **Minimaal 5 NM** (22-12-2026): een nieuwe landing komt pas als die ervoor minstens `atc.MinLandingGapNM` (5) + 0,25 NM verder op
  de nadering is (gemeten in afstand, niet in tijd), meer achter een heavy of A380 (de wake-afstand), en nog meer als de nieuwe sneller
  vliegt (die loopt in tot de voorste geland is). In de log bij elke touchdown: `KLM945 touchdown, landing gap: EZY473 5.3 NM behind`.
  Gemeten (live, `slomo 3`, 35 spelminuten, 26 landingen, 0 doorstarts): 25 keer 5,2 tot 5,4 NM, 1 keer 6,3 NM, nooit onder 5.
- **Niet inhalen**: vliegt een snellere minder dan 5,5 NM (`atc.MinLandingGapNM` + 0,5) achter een langzamere op dezelfde nadering,
  dan vliegt hij diens snelheid (rustig, hoogstens 1 m/s², nooit langzamer dan zijn eigen landingssnelheid).
- Een vliegtuig op de nadering of in de start houdt zijn baan als de combinatie wisselt; alleen nieuwe landingen en starts gaan naar de nieuwe banen.
- Live (21-12-2026, 25 spelminuten): 22 landingen, 18R 10, 18C 9, 27 3; 0 doorstarts. Na 14 min: 94 vliegtuigen, 70 aan de gates, 13 taxiënd.
  Beeld: gemiddeld 119 fps (offscreen 1280×720, GTX 1080 Ti), game thread 5,2 ms.

De gates starten in de kaart van 24 of 36L. De combinatie zegt waar ze nu heen gaan (bv. 18R/36C: 24 → 36C en 36L → 36C).
Nooit een start tegen de landingen in: 06 is 24 andersom (Kaagbaan), 18R is 36L andersom (Polderbaan).

- De starts wisselen meteen. De landingen pas als er geen start meer de andere kant op gaat op hun nieuwe baan
  (dat is een vangnet: in deze volgorde wisselen ze steeds meteen, daarom komt 06/36L na 18R/36C, waar niemand van 24 start). Log: `runways 18R/36C -> 06/36L ...` en `landings now on 06`.
- Is er toch nog een start voor 24 onderweg (een lange taxi vanaf het vrachtplatform uit Mixed), dan blijven de landingen op 18R.
  Wie dan vertrekt, gaat zoals in de vorige combinatie (36C), niet naar 36L tegen de landingen in. Eerst wachtten ze dan de hele 5 minuten
  aan de gate (live 08-12-2026: 80 keer `waits at the gate`, nu 0).
- **Vooruit plannen.** Van pushback tot start duurt ongeveer 5,3 min + 3,3 min per km (rechte lijn van de stand naar de drempel; gemeten
  over 114 starts). Een start mag landingen die de andere kant op gaan beginnen hoogstens de helft van hun blok laten wachten
  (18R: 15 min, dus 7,5; 06: 5 min, dus 2,5). Anders kiest hij een andere startbaan van de combinatie (in Mixed vlak voor 06/36L: 36C
  in plaats van 24), en is die er niet, dan wacht hij aan de gate op de volgende combinatie (`waits at the gate: on 36L (22 min to its
  takeoff) ...`). Zo houdt een vrachtvliegtuig het 06/36L-blok niet meer vast (06 had 0 landingen), en een start naar 36L van het
  vrachtplatform (26 min) niet meer de 15 minuten van 18R (die bleven daardoor op 27). Gates dicht bij 36L (G, J, H, F) gaan er wel heen.
  Live 80 min (09-12-2026): 18R 11 landingen en 36L 11 starts, score 99. Met een derde: 18R 20 maar 36L 2; zonder regel: 18R 8 tot 10.
- Een start wacht bij de stopstreep ook op een landing die de andere kant op nog uitrolt (24 wacht op de laatste van 06).
- `atc.RunwayRotationMinutes 5` (standaard). `0` = weer op de wind kiezen (7 kt rugwind, 20 kt zijwind, `ATC.Wind`).
- **Piekuur** (09-12-2026). In de spits (lokale tijd 07-10 en 16-19, `PeakHours` op de director) landen ze op 18R en 18C om en om
  en starten ze van 24 en 18L (36L → 18L). Dan 1,7 keer zoveel landingen (`PeakArrivalFactor`). Buiten de spits doet de piek niet mee in
  de rotatie. Het spel begint om 10:30 lokaal, dus zelf aanzetten: `atc.PeakHour 1` (`0` = nooit, `-1` = op de klok, standaard).
  18C komt er pas bij als niemand meer van 36C de andere kant op start (log: `landings on 18C too, in turn with 18R`).
- **Aankomsten:** 40 per uur (was 30, toen 36). Afstand tussen landingen per type: een klein toestel (code C of kleiner, geen heavy, bv. E190
  of A320) achter een niet-heavy 2,5 NM en minstens 0,85 × 90 s. Een heavy minstens 1,1 × 90 s. Achter een heavy of A380 blijft het 4-7 NM.
- **Touchdown.** Een landing zet neer bij de grote witte blokken (`TouchdownFromEndM`, gemeten met `ATC.AimingPoints`), met een
  beetje verschil per vlucht (-25 tot +40 m) en per type (een A380 zweeft langer dan een E190). Nooit meer dan 150 m voorbij de blokken. Zonder blokken (09, 36L): 400 m.
  Log: `on final for 18C, touchdown 512 m past the threshold (aiming point 455 m) ...`.
- **Baan af over de lijn.** Waar de gele afritlijn tot de middenlijn van de baan doorloopt, rijdt de landing precies over die lijn de
  baan af (`ATC.BakeLeadOffs`). Gemeten: gemiddeld 4-6 cm naast de verf. De andere afritten houden de bocht van het netwerk.
- Zelf kiezen: `atc.Runways 18R/36C` (leeg = de rotatie).
- De routes vindt hij op naam: `Route.EHAM.D7.Arr27` → `Route.EHAM.D7.Arr06`. Een gate zonder route voor de baan krijgt geen aankomst
  (vertrek: zijn eigen baan als hij geen route naar de andere heeft).
- Een landing begint pas als de baan vrij is: staat er op 150 m voor de drempel nog iets op het stuk baan dat hij gebruikt, dan een doorstart.
  Wie al geland is, wacht nooit op wat een landing in de lucht vooruit gereserveerd heeft, en landingen krijgen hun afrit in de volgorde
  waarin ze landen (30-11-2026: op 06 delen de B-, C- en H-gates één afrit).
- Op 06 nemen ook de smalle toestellen de verre afrit: de eigen afrit is haaks (bocht van 21 m), daar kropen ze met 3-5 kt over de baan
  en ging de volgende landing door. De verre afrit en die van 18C hebben bochten van ~40 m.
- 18L heeft in de kaart maar één afrit de landingskant op, en die gaat naar het oosten. Een landing daar taxiet ongeveer 6 km om:
  over 04/22 en bij de kop van 18L terug over de baan (stopstreep, wacht op een gat tussen de landingen).
- Een start naar 36L (Polderbaan) taxiet ongeveer 8 km, zo'n 15 minuten. Komt 18R daarna te vroeg terug, dan landen ze nog even op de vorige baan.
- Proefrit van 40 spelminuten (08-12-2026): landen 27: 7, 18R: 8, 18L: 2, 06: 2; starten 24: 11, 36C: 2 (die naar 36L reed nog);
  0 doorstarts, 0 botsingen, 0 vastlopers, score 99. Plaatje: `Saved/ATC/banen_rotatie.png`.

## Hoe de vliegtuigen bewegen
**Vertrekken** (`FATCFlightPlan`). Elke vlucht heeft een echte bestemming van zijn maatschappij (uit de callsign, dus altijd dezelfde).
- De koers is de grootcirkel vanaf Schiphol, binnen de richtingen van dat werelddeel: Noord-Amerika 268–318°, Zuid-Amerika 212–248°,
  Midden-Oosten en India 112–145°, Oost-Azië 55–100°, Zuidoost-Azië 90–135°, Afrika 152–198°, Europa naar de stad zelf.
- 70% vliegt recht naar zijn koers, 30% eerst een andere kant op (later draaien of 25–45° ernaast) en daarna terug. KLM kiest willekeurig.
- Van 24 is de eerste bocht na 0,6–1,9 km, van de Polderbaan na 1,8–3,6 km. Meer dan 100° draaien gaat in twee bochten met een recht stuk ertussen.
- De namen (BERGI, GORLO, VALKO, LEKKO, LOPIK, ARNEM, ANDIK) horen bij de richting. De punten zelf komen **niet** van de LVNL-kaart.

**Start en landing per type** (`UAircraftTypeData::Handling`, gevuld door `ATC.SetupFleet`): VR, pitch, rotatiesnelheid, startlengte, klimhoek,
grondeffect, flare, float, neus omhoog houden, rolsnelheid. Elke vlucht heeft zijn eigen gewicht, dus niemand roteert op dezelfde plek.
Pitch, bank en klimhoek hebben traagheid: geen schokken. Na de landing komen de spoilers (kleine knik van de neus), gaat de neus langzaam
omlaag en komen de remmen geleidelijk in: autobrake tot de uitrolsnelheid (50 tot 60 kt, wide-bodies wat lager), die hij vasthoudt, en
pas vlak voor zijn afrit remt hij (ongeveer 1,4 m/s2) tot afritsnelheid. Wie al langzaam was en nog ver moet (doorgerold naar een
latere afrit of het einde) geeft weer wat gas tot ongeveer 30 kt (01-12-2026: "snelheid op de grond hoog, maar realistisch"). Waait het in het weerbeeld (14 kt of meer), dan landt hij met die zijwind; op een natte baan zet
hij hem vaker stevig neer. Daarna rolt hij zonder sprong de afrit op (`BlendOffset`).

**Taxiën.** De oorsprong is het midden van het hoofdlandingsgestel, gemeten op het model (bij de A380 zat dat 5 m verkeerd). De neus stuurt op
een punt vlak voor het hoofdgestel (`SteerPointShare`, 16% van de wielbasis), dus de achterwielen zijn het draaipunt en de neus zwaait naar buiten.
De snelheid klopt nu ook op lange rechte stukken (de afstand langs een spline liep daar tot 12% verkeerd). Achter een heavy houdt hij 25% meer
afstand, achter een A380 60%. Rechtuit 18–25 kt, bochten 5–10 kt, scherpe bochten 3–5 kt. Gas en remmen komen geleidelijk in (`JerkMs3`), zware toestellen sturen trager.

**De baan op.** Waar de gele verf stopt bij de baan, maakt het netwerk zelf een bocht naar de middenlijn (`Connector`). Die volgt geen verf.
Een vertrek betaalt daar 5 keer de lengte voor (`ConnectorFactor`), dus waar een gele lijn tot op de middenlijn loopt, rijdt hij over die lijn.
Zo'n lijn telt ook niet als oversteek van zijn eigen baan. Voor 09-12-2026 sneden de starts naar 24 en 36C recht over het platform naar de middenlijn,
tot 15 m naast de lijn. Nu lijnt 24 op bij de drempel via S7E (soms tot 300 m meer taxiën) en 36C via W8. 36L heeft geen verf tot de middenlijn.

**Lege platforms.** Een platform zonder standplaatsen (de de-icing platforms ten zuiden van 36C) kost 4 keer de lengte (`atc.EmptyApronFactor`).
Zo rijden ze over de buitenste taxibaan eromheen, niet schuin over het platform. Een lijn telt als "leeg platform" als hij binnen 30 m ligt
van een platformlijn die meer dan 120 m van elke standplaats ligt (`UTaxiGraphData::OnEmptyApron`).
**W achter 36C (16-12-2026).** W tussen Z en de de-icing platforms is alleen voor verkeer naar die platforms. Binnen 250 m ervan kost W
3 keer de lengte (`NearEmptyApron`). Zo rijden de landingen van 18R rechtdoor over Z en door de buitenbocht naar de stopstreep,
zoals op de foto (eerst 74 van de 143 binnendoor over W, nu alle 74 over Z).

**Stoppen, parkeren en de baan oversteken (16-12-2026).** Alles wat er al was blijft; dit komt erbij.
- **Neuswiel op de stopstreep.** `node Tools/Lines/stopmarks.js` haalt de korte gele strepen dwars over de lead-in-lijn uit de verf
  (156 van de 183 standplaatsen, 1044 strepen). `ATC.BakeStopMarks` zet ze in `DA_TaxiGraph_EHAM`. Een vliegtuig stopt met zijn
  neuswiel precies op een streep (`UTaxiControllerComponent::ParkingExtraCm`), het hoofdgestel blijft het draaipunt. Welke streep: de
  staarten op één lijn achter op de stand. Het kortste type (A320) op de buitenste streep, een langer type zoveel dieper, de langste op de
  binnenste. Alleen de rij strepen rond het eind van de lijn telt (hooguit 8 m uit elkaar). Ook de vliegtuigen die bij de start al staan.
  Een standplaats zonder strepen: zoals eerst (`ParkingShift`).
- **Rustig stoppen.** De remcurve plant de stop 1 s eerder (`StopCurve`). Eerst kwam hij met 4 kt bij de streep en stond hij ineens stil,
  nu remt hij rustig af tot 0,4 kt op de streep. Ook achter ander verkeer en voor het eind van zijn reservering.
- **Baan oversteken en opstijgen (AUTO).** Naast de tijden (`RunwayFreeAt`) kijkt de collega nu echt naar de baan
  (`ATrafficDirector::RunwayBusy`): niemand op de baan (romp boven de baan en lager dan 30 m), geen landing dichterbij dan 5 km
  (oversteek, `CrossingFinalM`) of 8 km (start, `DepartureFinalM`), en niemand anders die al toestemming kreeg en nog niet van de baan
  af is. Pas als de hele romp eraf is, is de baan weer vrij.
- **Landingen.** De landingsklaring komt pas als de baan leeg is en de landing ervoor neer is. Is de baan 500 m voor de touchdown nog
  bezet, dan maakt hij een doorstart (`LandingGoAroundM`). Een landing wacht in de stapel tot de vorige op zijn baan 26 s neer is,
  na een heavy 45 s (`LeaderDownSeconds`): een landing staat hier gemiddeld 81 s op de baan, een heavy op een verre afrit tot 115 s.
- **Wie het langst wacht gaat eerst** bij de stopstrepen van een baan (eerst wachtte een 747 8 minuten terwijl vier latere gingen).
- **Meten:** `ATC.GroundCheck start`, na een tijdje `ATC.GroundCheck`. Gemeten 16-12-2026, 40 min speltijd (eerst / nu):
  - neuswiel op de stopstreep: 21 van de 40 geparkeerde vliegtuigen staan op een stand met strepen, alle 21 precies erop (0,00 m);
  - stopstreep van een baan: de neus stopt gemiddeld 0,09 m ervoor, nooit erover;
  - bij de stopstreep: eerst met 4 kt erheen en dan ineens stil, nu rustig tot 0,4 kt;
  - hard optrekken (boven 1,5 m/s2): 0; hard remmen: 34, waarvan 2 keer vanaf 12 kt door verkeer dat laat in beeld komt
    (2,4 tot 2,9 m/s2), de rest het laatste stukje onder 4 kt; trillen als hij stilstaat: 0;
  - twee op één baan terwijl er één snel gaat, of iemand op de baan met een landing op 1 km: 6 / 0; doorstarts: 3 / 0;
  - overlappingen en deadlocks: 0; 23 landingen en 23 starts; langste wachttijd bij een stopstreep 460 s / 218 s (een rij van 4 starts).

**Rustiger remmen en ruimte bij invoegen (21-12-2026).** Drie oorzaken van hard remmen gevonden met `atc.LogLateStops 1`
(logt wie te laat verkeer ziet) en opgelost:
- **Invoegen.** Een reservering houdt nu ook afstand: een vliegtuig reserveert niet tot vlak achter (of vlak voor) iemand die over
  dezelfde lijn rijdt. De afstand is de taxi-afstand van wie erachter rijdt (60 m, 75 m achter een heavy, 96 m achter een A380),
  `FollowGapCm` in `FTaxiClaimRequest`. Wie zo moet wachten, wacht op dat toestel (de deadlock-check ziet het). `atc.ClaimSeparation 0` = uit.
- **Rij die kruipt.** De afstand tot het toestel ervoor sprong per 5 m (punten op de lijn), daardoor remde de achterste steeds even hard.
  Nu wordt de precieze plek gezocht (`FirstConflict`, 8 keer halveren).
- **Laatste stukje.** Een zwaar toestel remt trager in (de "jerk"), daardoor kwam een 777 met 0,9 kt bij de streep en stond dan ineens stil.
  De remcurve houdt nu rekening met die vertraging (`FollowCurve`): 0,4 kt op de streep, voor alle types.
- **Trekker.** De trekker houdt het neuswiel vast en wijst nu de kant op die het neuswiel echt rolt (gemeten per frame), ook bij duwen.
  Eerst werd de hoek geschat uit de draaisnelheid en leunde hij bij de pushback de verkeerde kant op.
- **Test:** `ATCSim.Aircraft.MergeSpacing` (twee toestellen voegen in onder 45 en 90 graden, tien timings): nooit overlap, nooit harder
  dan 1,5 m/s2 remmen, en de afstand blijft boven de taxi-afstand.
- **Meten** (40 min speltijd, eerst / nu): hard remmen 35 / 11, waarvan nog 1 door verkeer dat laat in beeld komt; de rest is het laatste
  stukje onder 1 kt of een bocht. Baanconflicten, overlappingen en deadlocks: 0 / 0.

**Hele route vanaf de gate (stap C).** Zodra een vertrek bij de gate staat (bij de start, of als een aankomst geparkeerd is), plant de director
zijn hele weg: pushback, taxi, stopstreep en opstellen (`PrePlan`, één per kwart seconde). Bij `Depart` wordt alleen opnieuw gepland
als de baan intussen gewisseld is; na de pushback nooit meer. De pushback kiest de planner zelf (`PlanDepartureFromStand`): de vaste pushback
van de standplaats, of een eigen (`ATCTaxiPlanner::Pushbacks`): recht achteruit tot de taxibaan erachter, één bocht van 6-20 m en dan over
de lijn tot het toestel recht staat, met de neus links of rechts. De eigen wint alleen als de route minstens 100 m goedkoper is.
De radio zegt de richting ("push back approved, face east"). Voorbeeld: S90 naar 24 nu 1,3 km in plaats van 3,0 km, zonder baan 24 over te steken.
Check: 52 van de 432 starts duwen nu de andere kant op, samen 23 km minder taxiën. `atc.PlannedPushbacks 0` = altijd de vaste.

**Twee fixes uit de testruns van 09-12-2026.** Als het taxinetwerk opnieuw wordt opgebouwd, houdt elk toestel nu zijn gereserveerde
tweerichtingsstukken vooruit. Eerst vergat het die: na acht builds achter elkaar stonden een vertrek en een aankomst 50 minuten neus aan neus.
En een oversteek over een baan wacht nu tot een landing op die baan echt van de baan af is. Eerst gold alleen 120 s vanaf het verschijnen
op final, en kreeg een oversteek van 06/24 groen terwijl de landing op 06 nog met 28 kt uitrolde.

**Piloten** (`FATCPilot`): 30% rustig, 48% gewoon, 22% vlot. Scheelt iets in taxisnelheid, rotatie, line-up, bank en landing.

**Lampen** (`UAircraftLightsComponent`): navigatielampen altijd, beacon vanaf de pushback, taxilicht bij het rijden, strobes en landingslichten op de
baan en in de lucht. De lamp zelf maak je met `ATC.CreateAircraftLights`.

**Grondvoertuigen** (`UGroundServiceSubsystem`, `AGroundVehicle`): per stand een duwtruck, tankwagen, catering, transportband en bagage, bij grote
toestellen en vracht containerladers. Ze komen als de motoren uit zijn, gaan weg als de deuren dichtgaan en wachten op rijdende vliegtuigen.
**Vliegtuig gaat altijd voor (16-12-2026).** Een voertuig rijdt niet op de weg van een rijdend vliegtuig: zijn romp en de komende
15 m + 12 s van zijn eigen lijn, dus ook door de bocht (`FAircraftWay`, `AGroundVehicle::MustWait`). Staat het er al op, dan rijdt het
door en eruit. `ATC.RightOfWay start` telt hoe vaak er toch een voertuig vóór een taxiënd vliegtuig staat.
Een follow-me-auto brengt elke A380, één op de drie 747's en soms een andere naar de gate. In sneeuw komen de de-icingwagens. Uit: `atc.GroundVehicles 0`.
Modellen: `Art/Voertuigen`.

**De voertuigen zelf (15-12-2026).** Alle grondvoertuigen zijn in Blender nagebouwd naar foto's van Schiphol (`Art/Voertuigen/gse_blender.py`,
gedeelde onderdelen in `blender_parts.py`, één kleurentabel `veh_colors.py` voor Blender en Unreal):
- **KLM-tankwagen** (hydrant-dispenser op een DAF LF, `Tankwagen`, aan het werk `TankwagenWerk`: platform omhoog, slang naar de put),
  **catering** van KLM Catering Services (bak op een schaar, `CateringHoog` = omhoog bij de deur), **platformbus** 212.
- **Duwtruck** (towbarless, groot en klein), **bagagetrekker** met drie karren, **transportband**, **containerlader** (`ContainerladerHoog` = beide
  platforms omhoog met een LD3 erop).
- **Follow-me** (Amarok met geel-zwarte blokken), **havendienst** (gele Touareg met AUTHORITY en P3), **marechaussee** (donkerblauw met
  rood-witte strepen), **onderhoudsbus** (KLM Engineering & Maintenance), **de-icing** (lichtgeel, `DeicingWerk` = arm omhoog boven de vleugel),
  **LVNL** (gele elektrische SUV), grondstroomkar en pion.
- **Per afhandelaar** (`LiveryOf`): KLM, Transavia en SkyTeam krijgen KLM-voertuigen (blauw, één op de drie wit met het blauwe logo), Emirates
  dnata, de andere maatschappijen vast Swissport, Menzies, Aviapartner of dnata. Duwtruck, bagage, transportband en containerlader hebben
  daarom een versie per afhandelaar (`Pushback`, `PushbackWit`, `PushbackSwissport`, ... ). Tanken en catering zijn voor iedereen hetzelfde.
- **Lak:** `M_Veh_Paint` (kleur, ruwheid, metaal) met wat vuil onderaan de wagen. Het KLM-logo is hetzelfde als op de vliegtuigen.
- Opnieuw maken: `D:\blender.exe -b --factory-startup --python Art/Voertuigen/gse_blender.py -- Pushback Bagage` (zonder namen: allemaal),
  plaatjes in `Saved/ATC/gse_<model>_<kant>.png`; daarna `import_vehicles.py` (met `VEH_ONLY=Pushback,Bagage` alleen die).

**Tankwagens en catering uit hun depot (15-12-2026).** Ze staan niet meer bij elke stand, maar geparkeerd naast de weg bij hun depot
(`GroundDepots.h`, plekken uit OpenStreetMap): AFS Tankdienst (8 tankwagens), het GSE-terrein noord (6) en KLM Catering (10). Is een
toestel dat binnenkomt 1,5 km van zijn stand, dan rijdt de dichtstbijzijnde vrije al over de wegen rond het gebouw naar de weg bij die stand
en wacht daar. Staat het toestel stil, dan rijdt hij naar zijn plek, werkt 3 tot 5 minuten (catering 4 tot 6; een omdraai duurt hier 4 tot
12 minuten) en rijdt terug, of meteen door naar het volgende toestel dat er op wacht. Is er geen vrije, dan wacht de klus. Gaan de deuren dicht, dan gaat hij hoe dan ook.
Bij de start staat bij een kwart van de geparkeerde toestellen er nog een te werken. `ATC.GroundTasks`: per depot hoeveel er zijn en
hoeveel er staan, en wat elke rijdende doet (naar of bij welk toestel, op welke stand). Code: `GroundServiceDepots.cpp`.

**Verkeersleiding.** Zogturbulentie bij vertrek: 2 min achter een heavy, 3 min achter een A380. Maatschappijen gaan meestal naar hun eigen pieren
(`PiersOf`). Is de klok gezet (scenario of `ATC.Time`), dan verandert het verkeer over de dag: 's ochtends Europa en KLM, 's avonds langeafstand,
's nachts weinig passagiers en meer vracht.

De 747-400F is voor zogturbulentie een *heavy* (ICAO), niet *super*; in gewicht en besturing telt hij wel als superzwaar.

## Taxiregels van Schiphol (grondkaart)
De geplande taxiroutes volgen de standaardroutes van de grondkaart van LVNL (AIP Nederland, EHAM AD 2.20 en de Aerodrome Ground
Movement Chart, AIRAC 03/2026):
- **A en B zijn eenrichting:** A rond de terminal met de klok mee, B andersom. In het netwerk (`Tools/Lines/bake.js`) is dat `2` / `-2`;
  alleen rechts houden op een dubbele taxibaan blijft `1` / `-1`. Tegen de eenrichting in telt een meter 20 keer, tegen rechts houden 2 keer.
- **Vaste ingangen (noot 7):** B15-B35 via A4W, C6-C14 via A4E, E24 (meer dan 65 m) via A12, G3-G9 en H1-H7 via A19E (G boven 36 m:
  A19C), G71-G79 via A19W (boven 36 m: A19C). De andere ingangen van dat platform tellen 20 keer.
- **Controle:** `atc.CheckTaxiRules 1` zet elke geplande route met wat er niet klopt in de log, `ATC.TaxiRules [reset]` geeft de telling.
  Het kijkt ook naar: niet de baan op bij E1, G3, N9 en W6; S7W alleen om 06/24 over te steken; niet wisselen tussen A en B bij A28.
- **Uitslag (15-12-2026, 1 uur verkeer):** vertrek 143 van 144 volgens de regels (die ene: 106 m tegen A in van F7 naar 24), aankomst
  160 van 174 (eerst 168 van 214). Nog niet goed: G4 niet via A19E (7 keer), G76 niet via A19W (4), C7 niet via A4E (3); daar komt de
  route over A17, A5 of A19C het platform op omdat de ingang van de kaart vanaf die kant een te scherpe bocht is.

## GMI-camera's op de torenschermen
Een GMI-camera kan pannen, kantelen en optisch zoomen, met presets en vloeiende overgangen. Het beeld gaat naar een render target en staat
real-time op een scherm van het torenmodel.

**Schiphol (Toren Centrum).** Acht camera's, op zes echte schermen van de consoles (`ATC.SetupGMI`):
| Scherm | Camera | Wat |
|---|---|---|
| 1: je eigen console, het rechterscherm | `GMI-TWR` | Koepelcamera op het dak van de toren (108 m) die helemaal rond draait. Begint op `Cam.EHAM.Polderbaan`: de hele taxiroute naar de Polderbaan. Daarna een preset per baankop: `Cam.EHAM.Threshold36L`, `24`, `36C`, `36R`, `18R`, `06`, `18C`, `18L`, `27`, `09`, `22`, `04` |
| 2: het scherm daarnaast (middelste) | `GMI-27` | Baan 27 vanaf de kop van de E-pier. Presets: de hele landing (`Runway27`), de final dichtbij (`Final27`), de afritten (`Exits27`) |
| 3 t/m 6: de console rechts (cameradesk) | `GMI-GH`, `FG`, `EF`, `DE`, `CD`, `BC` | Elk een hele baai tussen twee pieren, 45 tot 50 m hoog. Presets: de hele baai, de linker- en de rechterkant |

**Wisselen.** De vier schermen van de cameradesk gaan elke 20 s naar de volgende baai (`AMonitorDisplay::CycleCameras`, `CycleSeconds`), altijd
vier verschillende; onder het beeld staat dan AUTO. Zelf kiezen kan met de knoppen op het scherm (`<CAM`, `CAM>`, `<PRE`, `PRE>`), door te pannen of
te zoomen, of met `ATC.Monitor 4 GMI-DE`. Dan blijft dat scherm een minuut op jouw keuze (`CycleHoldSeconds`) en gaat het daarna weer verder.

De strips en het informatiescherm van je eigen console blijven. Het scherm wordt zwart, het beeld (16:9) staat bovenaan en eronder camera-ID, UTC-tijd,
brandpuntsafstand en preset, zoals op echte camerabeelden. Geel = de camera die je bestuurt.

**Bediening** (Enhanced Input, `/ATCSim/Input/IMC_GMI`). De invoer gaat alleen naar de PTZ-controller, nooit naar de capture zelf.
| | Toetsen | Gamepad | VR (linkerhand) |
|---|---|---|---|
| Pannen / kantelen | pijltjes | rechterstick | thumbstick |
| Zoomen | PageUp / PageDown, + / - | triggers | Y / X (Index: B / A) |
| Volgende camera | Tab | schouderknoppen | thumbstick-klik |
| Preset | 1 t/m 9, komma / punt | d-pad links / rechts | |
| Volgende lens | L | Y | |
- Kijk naar een camerascherm en gebruik de bediening: dan bestuur je die camera. Kijk je naar buiten, dan blijft het de laatst gekozen camera.
- Pannen gaat langzamer naarmate je verder inzoomt: 40°/s bij 24 mm, 2,8°/s bij 400 mm.
- Andere toetsen: pas `IMC_GMI` aan, of kies een eigen mapping in Project Settings > Plugins > ATC Sim Camera.

**Lenzen** (`DA_LensSet_GMI`): Wide 24 mm (73,7°), Normal 50 mm (39,6°), Tele 100 mm (20,4°) en Custom 400 mm (5,2°), sensor 36 mm. Een extra
lens is een extra regel. Het bereik staat op de camera: `FocalLimitsMm` (24 tot 400 mm), `PanLimitsDeg` (±170°, een kabelstop; 360° of meer
= helemaal rond) en `TiltLimitsDeg` (-45° tot 15°). Zoomen gaat logaritmisch: 24 → 50 mm duurt even lang als 50 → 100 mm.

**Renderbudget.** Elke camera rendert de scène opnieuw, dus:
- alleen een camera waarvan een scherm in beeld is (of als het instructeurspaneel open is) tekent;
- hoogstens twee tegelijk live, op 20 beelden/s (in VR 15): eerst de camera die je bestuurt, dan de schermen die het grootst in beeld zijn.
  De rest tekent 3 beelden/s (`MaxLiveCameras`, `BackgroundRateHz`);
- hoogstens één beeld per frame (`MaxCapturesPerFrame`);
- 1280×720 en FXAA (temporele AA heeft de frames ervoor nodig), zonder motion blur, volumetrische mist, SSR, SSAO en contact shadows;
- niets verder dan de luchthavengrens vanaf die camera (de verste baankop + 500 m);
- de belichting past zich snel aan, zoals bij een camera: een scherm dat net in beeld komt is niet eerst donker.

Gemeten op 28 okt (GTX 1080 Ti, desktop 1280×720, drukke dag; camera's aan tegen `atc.CameraCaptures 0` in hetzelfde beeld):
| In beeld | Camera's die tekenen | GPU per frame extra | Per camera, gemiddeld over de frames |
|---|---|---|---|
| Eigen console (`GMI-TWR` live) | 1 | 1,17 ms (90 fps) | 1,17 ms |
| Cameradesk (2 live, 2 op 5 Hz) | 4 | 3,55 ms (66 fps) | 0,89 ms |
| Instructeurspaneel (2 live, 3 op 5 Hz) | 5 | 4,71 ms (67 fps) | 0,94 ms |

Dat is binnen het budget van 1,5 ms per actieve camera. Eén beeld kost ongeveer 5 ms GPU: dat de camera's 20 keer per seconde tekenen en
niet elk frame, maakt het verschil.

**Instructeur.** `ATC.CameraUI` zet alle camerabeelden rechtsboven op het desktopscherm (UMG, dezelfde render targets). In de headset zie je
het niet. Wisselen wat een torenscherm toont: `ATC.Monitor 3 next` of `ATC.Monitor 4 GMI-DE`.

**De duif** (09-12-2026). Eén keer per sessie, 30 s tot 3 min nadat het GMI-TWR-beeld in beeld is, loopt er een duif van opzij voor de
lens. Hij blijft even verdwaald staan (rondkijken, kop scheef, half omdraaien, stapje opzij, pikken naar de lens) en loopt weer weg.
Soms twee, soms drie, soms één die stokstijf blijft staan. `ATC.Pigeon [one|two|frozen|three] [seconden]` laat hem meteen komen,
`ATC.Pigeon shot <naam>` maakt een foto van het camerabeeld. Uitzetten: `atc.PigeonEvent 0`. Model: `Art/Duif` (`import_pigeon.py`).

## Radioverkeer
Alles wat de vliegtuigen doen wordt radioverkeer in ICAO-fraseologie, met readbacks, op één frequentie (één uitzending tegelijk):
- pushback-aanvraag en goedkeuring ("face north");
- taxiklaring naar het holding point;
- "holding point, runway tree six left, ready for departure", en de startklaring met de wind uit het weer;
- kruisen van een baan;
- aankomst ("vacated runway tree six center", "taxi to stand Golf seven");
- na de start: "contact departure, good day".

Cijfers en letters worden uitgesproken zoals ICAO het wil (tree, fife, niner, Golf, Echo). Maatschappijen gebruiken hun roepnaam (Easy, Finnair, Speedbird).

**Hoe het klinkt.** De stemmen zijn de Windows-stem, met een VHF-radiogeluid (band 400–2800 Hz, wat vervorming, ruis, squelch). Piloten klinken lager dan de controller.
Opnieuw maken: `powershell -File Plugins\ATCSim\Tools\MakeRadioVoice.ps1`, daarna `ATC.ImportRadioVoice`.

**Tekst.** Elke uitzending is ook een regel:
- op het radiologscherm in de toren (de console die naar baan 27 kijkt, zie *Strip-paneel*);
- in de log;
- als event `URadioSubsystem::OnRadioMessage`.

**Bediening.** Volume met `atc.RadioVolume 0.8`, uit met `ATC.Radio 0`.

Er is maar één Windows-stem op deze pc (Zira). Met meer stemmen (Windows Instellingen > Spraak) kan het script piloten een eigen stem geven.

## Productie
- **De game-build compileert.** `Build.bat Import_testing_obi Win64 Development` lukt. Er zaten editor-functies in de game-modules (ook in de eigen
  airport-tools: `GetActorLabel`, `IsNaniteEnabled`, `bIsSpatiallyLoaded`), waardoor het project niet te packagen was. Die zijn vervangen of afgeschermd.
- **Cookinstellingen** (`Config/DefaultGame.ini`): alle zes maps, plus `/ATCSim`, `/Game/Scenarios`, `/Game/Aircraft`, `/Game/Environment`
  en `/Game/Camera` worden altijd gecookt. Die laden scenario's, lampen, radio en types tijdens het spelen op naam. `TrafficMix` en `RadioVoice` zijn primary asset types.
- **Geen crash als de wereld al weg is.** Elke `EndPlay` controleert dat (een test crashte hier eerst).
- **Lampen** worden pas gebouwd als een route gebruikt wordt (78 routes in EHAM) en niet in de editor.
- **Logs.** Geen per-route of per-frame meldingen. Alleen gebeurtenissen (`LogATC`) en waarschuwingen.
- **Prestatie EHAM drukke dag** (GTX 1080 Ti, desktop): 55 fps, game thread 10,7 ms, render thread 18 ms, GPU 16,9 ms, met ~20 vliegtuigen en 4 camera's.
  Zonder verkeer was het 82 fps. Voor 90 Hz VR is meer nodig, zie VR hieronder.
- **Taxibaanlampen statisch** (2-11-2026). De lampen-ISM van elke `ATaxiRoute` stond op Movable: ~99.000 dynamische instanties die elk frame opnieuw door de visibility gingen.
  Ze schakelen via custom data, dus Static is genoeg. Meting EHAM vanuit de toren, 1280×720, 60 s `csvprofile`:
  frame 29,1 → 10,6 ms gemiddeld (34 → ~95 fps), p99 39 → 15 ms, render thread 29 → 10,6 ms, GPU 26,8 → 9,9 ms, wachten op visibility 18,7 → 4,0 ms.
- **Vloeiend op 1440p** (30-11-2026, GTX 1080 Ti, i7-7800X, scherm 2560×1440 60 Hz). De render thread was de grens: 4,5 ms per frame wachten op
  de occlusion queries van ~30.000 objecten. Op een open vliegveld verbergen die weinig. Het desktopprofiel zet ze uit (`r.AllowOcclusionQueries 0`)
  en zet VSync aan (`r.VSync`, `r.VSyncEditor`). Het beeld blijft hetzelfde. Losse game, 2 min `csvprofile`:

  | | Gemiddeld | 1% traagste | Frames > 16,7 ms |
  |---|---|---|---|
  | Eerst | 12,0 ms | 17,7 ms | 2,8% |
  | Nu | 10,8 ms | 14,5 ms | 0,02% |

  In Play in de editor kost de editor zelf (vensters, outliner, details) nog ~6 ms per frame op de game thread: daar 10,0 ms gemiddeld,
  1% traagste 12,2 ms (eerst 27 haperingen > 25 ms in 2 min, nu 0). Het vloeiendst: Standalone Game of de package.
- **Hardware.** Voor 1440p op 60 Hz is deze pc genoeg. Het project en de engine staan op een harde schijf (D:, 5900 rpm); dat merk je bij laden
  en het eerste keer zien van textures, niet tijdens het spelen. VR op 90 Hz haalt de 1080 Ti niet (zie VR).
- **Losse versie (package, 30-11-2026, opnieuw gebouwd 8-12-2026 zonder vaste routes: 10 min, getest 20 min verkeer, 0 botsingen).** Development, Win64, in `D:/ATCSim_Package/Windows` (2,4 GB): start met `Import_testing_obi.exe`.
  Met SteamVR aan start hij meteen in VR (`bStartInVR`); `-nohmd` = op het scherm. De console (`~`) werkt, dus alle `ATC.*`-commando's ook.
  Gebouwd met `RunUAT BuildCookRun -platform=Win64 -clientconfig=Development -build -cook -stage -pak -iostore -archive
  -archivedirectory=D:/ATCSim_Package` (1 u 17 min, 5954 packages). Daarvoor moest er nog een include in `AirportTools.cpp`
  (stond alleen in een editor-blok) en worden `/Game/Airports`, `/Game/VRTemplate` en `/Game/Characters/MannequinsXR` altijd gecookt.
  Getest: EHAM laadt in 1,5 s, verkeer, strips en radiolog werken, 0 overlaps. Bij het starten staan ~174 "Failed to create pipeline state"
  meldingen in de log (PSO-precache vóór de map); het beeld klopt en hij crasht niet.
- **Niet gedaan:** een Shipping-build. Daarin werkt de console niet: instructeursbediening moet dan via UI of Blueprint.

## Strip-paneel in de toren
Op het bureau van de console die naar baan 27 kijkt ligt het strip-scherm (`ATowerStripPanel`), met de radiolog erboven
(30-11-2026). Daarmee bestuurt de trainee het verkeer met de hand.

**Strips.** Elk vliegtuig waar de toren mee werkt krijgt een strip: in de nadering, aan de gate met een pushback-vraag, in de pushback,
taxiënd en op de baan. Op de strip staan callsign, type, van > naar en de toestand (km tot de landing, AT GATE, PUSH, kt, LINED UP,
HOLD). Blauw = vertrek, oranje = aankomst. Er zijn 8 strips. Een strip blijft op zijn plek, zodat er niets onder je vinger verschuift;
wie op een klaring wacht gaat voor.

**Knoppen per strip:**
- **Klaring** (blauwgroen): de klaring waar hij op wacht. Aanraken = de controller geeft hem, met het radiogesprek erbij:

  | Knop | Wanneer | Radio |
  |---|---|---|
  | PUSH | aan de gate, pushback gevraagd | "push back approved, face east" |
  | TAXI | klaar met de pushback | "taxi to holding point, runway 36L" |
  | CROSS | voor een baan die hij oversteekt | "cross runway 18C" |
  | LINE UP | bij het holding point | "runway 36L, line up and wait" |
  | TAKE OFF | opgesteld op de baan | "wind ..., runway 36L, cleared for takeoff" |
  | LAND | in de nadering | "wind ..., runway 06, cleared to land" |

- **STOP** (rood) zolang hij op de grond rijdt: "hold position", hij remt meteen en blijft staan, ook als er een klaring komt.
  **GO** (groen) laat hem weer rijden.

**Bovenaan:**
- **AUTO AAN / UIT.** Aan: een gesimuleerde collega geeft alle klaringen (zoals altijd); jij kunt eerder drukken.
  Uit: alles wacht op jou. Nieuwe vertrekkers wachten op PUSH, TAXI, LINE UP en TAKE OFF. Een landing zonder LAND maakt op 1 km voor
  de landing een doorstart ("no landing clearance"). Zet je AUTO weer aan, dan krijgt alles wat wacht zijn klaring.
- **ALLES STOP** stopt iedereen die rijdt ("All stations, hold position"). Nog een keer = iedereen weer rijden.

**Drukken met je vinger.** Je drukt met de top van je wijsvinger: de VR-hand (MannyXR) heeft een vingerbot, en de top ligt 2 cm voorbij
het laatste kootje. Met de Valve Index haal je je vinger van de trekker, dan wijst de hand. De vingertop moet tot 1,5 cm bij de knop komen;
binnen 6 cm licht de knop op en bij het drukken voel je een tik. Blijven drukken of naar de volgende knop schuiven doet niets, eerst
loslaten. Zonder hand-model telt de punt van de controller (8 cm voor de grip).

**Op de pc:** `ATC.Clear <callsign>` (of `all`), `ATC.Strip <callsign>` (STOP/GO), `ATC.Strip auto 0`, `ATC.LookAt Strips`.
De console staat ongeveer 3 m achter de standaardplek, achter de pilaar. **In VR begin je er meteen** (01-12-2026): Play zet je
55 cm voor het strip-scherm, met je gezicht naar de console en baan 27 (`atc.StartAtStrips`: 0 = nooit, 1 = in VR, standaard, 2 = altijd).
`ATC.Tower` brengt je terug naar de standaardplek.

## Tests
Session Frontend > Automation > `ATCSim` (43 tests), of zonder editor:
`UnrealEditor-Cmd.exe Import_testing_obi.uproject -ExecCmds="Automation RunTests ATCSim" -TestExit="Automation Test Queue Empty" -nullrhi -FORCELOGFLUSH`
(`-TestExit` stopt het proces hard; zonder `-FORCELOGFLUSH` mist het eind van de log soms, en lijkt het alsof er tests ontbreken.)

De camera heeft twee tests: `Camera.PTZ` (een preset komt met pan, tilt en zoom tegelijk aan, de zoom logaritmisch; limieten; om de
kabelstop heen; de koepel draait door; langzamer pannen bij inzoomen; lens wisselen) en `Camera.CaptureBudget` (twee live op 20 Hz, de rest
op 5 Hz, een camera die niemand ziet tekent niets, nooit meer dan twee beelden per frame).

De taxi-discipline heeft eigen tests: `HeadOnOneTaxiway` (tegenliggers op één baan), `CrossingQueue` (één tegelijk op een kruising,
niemand stopt erin), `ParallelLanes` (rechts houden, of de andere baan bij tegenverkeer), `RouteFromLegs`, `LandingPriority` (een
landing gaat vóór wie op de grond wacht), `DeadlockBreaker` (een kring wordt gezien en opgelost) en `ParkedModelStandIn` (een gate met
een geparkeerd model krijgt een vliegtuig van dat type en die maatschappij; het model komt terug als dat vliegtuig weggaat zonder te
vertrekken). De tests waarin gereden wordt,
controleren ook dat niemand overlapt en dat het hoofdgestel binnen 1 cm op de lijn blijft.

Het knooppuntennetwerk: `PlannedRoute` (een vertrek over een route die er net nog niet was), `NetworkAddRoute` (een route erbij of eraf
tijdens het spel geeft hetzelfde netwerk als een volledige build) en `PlannedArrival` (een aankomst houdt uitrol, afrit en de laatste
30 m van de vaste route, en rijdt daartussen de kortere weg over het netwerk; is die weg gelijk aan de vaste, dan blijft de vaste). En
`TaxiRules` (tegen de eenrichting van A in neemt de planner een vier keer zo lange weg, tegen rechts houden niet; de controle vindt het;
naar H3 via A19E en niet via A17).

Op de weg: `Roads.Network` (de snelste route over een klein net met een eenrichtingsweg en langzame dienstwegen) en `Roads.PlatformBus` (de busplek links bij de voordeur, verder naar buiten per bus en bij
een groot toestel, achteruit wegrijden, de dichtstbijzijnde weg) en `Roads.ParkedCars` (de gebakken parkeerplaatsen: meer dan 20.000 auto's,
op de grond, geen auto op een andere).

Vliegen en rijden (`ATCFlightTests.cpp`): `Departures` (elke maatschappij in de goede richting, 70/30, KLM overal heen), `TakeoffByType` (hele vloot, E190 eerst los:
VR, pitch, geen schokken, zwaar later los dan licht, eindigt op de koers), `MainGearPivot` (hoofdwielen op de lijn, snelheden, traagheid),
`LandingRollout` (eerst de hoofdwielen, neus rustig omlaag, geen sprongen),
`SchipholOperations` (zogturbulentie, pieren, piloten), `Lights`, `GroundVehicles`, `PoliceHelicopter` (zie Politiehelikopters), `GeneralAviation` (zie Kleine luchtvaart en zakenjets) en `RunwayCombination` (welke banen bij welke wind, en dat de
banen blijven tot de rugwind te groot wordt). `StripPanel` (in `ATCSimTests.cpp`): een vinger op STOP stopt het vliegtuig binnen 60 m, een
klaring laat het niet gaan, GO wel, ALLES STOP stopt beide. `Clearances`: zonder AUTO wacht een vertrekker op LINE UP en TAKE OFF,
een landing zonder LAND maakt een doorstart; met AUTO krijgt hij LAND op 4 km en landt hij.

## Weer: hoeveelheid neerslag
`PrecipitationRate` (0..1) gaat via `MPC_Environment.PrecipitationRate` naar de materialen `M_RainStreak` en `M_SnowFlake`:
die tekenen dat deel van de deeltjes (elk deeltje heeft een vaste willekeurige grootte; die dient als willekeurig getal).
Het effect zelf draait altijd op 3000 deeltjes, dus de kosten zijn bij lichte en zware regen gelijk. Windrichting gaat nog niet naar de deeltjes.

## Weer: nevel in de verte
Op een gewone Hollandse dag zie je de verte niet scherp. `atc.Haze` zet de nevel van de lucht (SkyAtmosphere) bij de start van het spel:
- `2` (standaard): een normale dag. Gebouwen ver weg worden lichter en blauwer, er is geen harde rand bij de horizon.
- `1`: heldere lucht. `0`: de lucht van de map zelf (heel scherp, de horizon is een streep).
- Werkt ook tijdens het spel (`atc.Haze 3` is al te grijs). Kost niets: het is alleen de afstand van de nevel en de Mie-verstrooiing.

## VR
- Het VR-renderprofiel (Project Settings > Plugins > ATC Sim) gaat aan zodra er stereo actief is, al vóór het eerste frame van de map (ook zonder scenario). Om het op een monitor te meten:
  `atc.RenderProfile 2` vóór `ATC.Scenario` (0 = automatisch, 1 = altijd desktop).
- Meting met `-emulatestereo` (GTX 1080 Ti, 2 × 1720×1440): Rotterdam schematisch 19 ms GPU, showcase 21,5 ms, Schiphol mono
  3440×1440 15 ms. Volumetrische wolken kostten ~20 ms in stereo; het profiel zet ze nu goedkoper. 90 Hz (11,1 ms) wordt nog niet gehaald.
- **Crash Schiphol in stereo opgelost** (2-11-2026). De post process volume van EHAM zet screen space GI aan; dat pad kan maar één view aan
  (engine-ensure "one AO texture per view"), daarna crashte soms een render-taak. Het profiel ging pas uit bij een scenario; nu al bij de start van de map.
- **Meting EHAM Ochtendpiek in stereo** (`-emulatestereo`, 2 × 1720×1440, GTX 1080 Ti, 2-11-2026):
  | | Frame | GPU |
  |---|---|---|
  | Profiel van 13-10 (TSR, SSAO) | 30,1 ms | 29,2 ms (TSR alleen 8,8 ms) |
  | + TAA, geen SSAO | 19,3 ms | 18,5 ms |
  | + wolken 64 samples (nu het profiel) | 18,0 ms | 17,2 ms |
  | + `r.ScreenPercentage 75` (niet in het profiel) | 14,4 ms | 13,7 ms |
  90 Hz (11,1 ms) haalt de 1080 Ti hier niet; 45 Hz met reprojectie (SteamVR motion smoothing, 22,2 ms) wel. Vaste ~2,6 ms GPU
  hangt niet af van de resolutie (vermoedelijk de GMI-camerabeelden). Wolkenmodus 3 kost juist 13 ms. De resolutie tijdens het spelen
  veranderen (`r.ScreenPercentage`) crasht in geëmuleerde stereo: zet hem vóór het laden.

## Vliegtuigmodellen
Elk model wordt apart op lengte en spanwijdte geschaald (787-9: 62,8 × 60,1 m). A320, 777-300ER en A350-900 gebruiken de modellen uit
`Content/staticmeshplane`; de neus wordt automatisch gevonden (de staart is het hoogste punt). De 737-800 heeft nog geen model (blokken).
**Echte motoren (01-12-2026).** Alle vliegtuigen hebben motoren naar het echte type (CFM56, CF34, CF6, PW4000, Trent, GEnx, GE90, GP7200): het echte aantal
fanbladen, spinner, uitlaat met kern en uitlaatkegel (`Art/KLM_liveries/engines.js`). De modellen die direct in het verkeer stonden (777's van KLM,
Korean, Air New Zealand, American en FedEx, de KLM 787, de A380, Vueling en KLM Cityhopper) hebben daarvoor een gerepareerde kopie
(`/Game/Aircraft/Fleet/Bodies/SM_Fleet_*`). De geschilderde 747's zijn het NCA-model (747-8F, `SM_Body_B748F`) met zijn eigen GEnx-motoren.

**Corendon-747 bij het hotel** (01-12-2026). In de map stond een NCA-747 alleen, 2,8 km van het platform: bij het Corendon Village Hotel
in Badhoevedorp, waar echt een 747 in de tuin staat (PH-BFB). `ATC.PlaceHotel747` zet daar onze 747-romp met de Corendon-beschildering
(`MI_b744_CND`, rode motoren `MI_b744_CND_Motor`; de beschildering staat in `Art/KLM_liveries/airlines.js`) en verbergt het NCA-model.
De plek en richting komen van de luchtfoto van de map, waarop de echte 747 te zien is (het NCA-model stond 6 graden en 4 m ernaast).
Het is geen verkeer: Corendon vliegt geen 747.

## Gebouwen rond Schiphol (OpenStreetMap)
Rond de toren staan tot 13,5 km (ook Amsterdam en Haarlem) de echte gebouwen uit OpenStreetMap (OSM): huizen, flats, kantoren, hallen, kassen. Alleen waar de map
zelf nog niets heeft; de gemodelleerde gebouwen van de map (terminal, `Residencial`, `HoogGebouw`, Zuidas, ...) blijven. De nep-woonwijken
van de map (`ResidentialCluster`: losse blokjes die niet op echte straten staan) zijn verborgen, niet weg.

- **Vorm:** de omtrek uit OSM, de hoogte uit OSM (`height`, uit 3DBAG) of het aantal verdiepingen, anders een gok per soort.
  Rechthoekige huizen tot 260 m² krijgen een puntdak.
- **Gevels:** in Blender gemodelleerd en gebakken (`facades_blender.py`): baksteen met ramen en deuren, flat, kantoorglas, golfplaat,
  kas, dakpannen en plat dak. In Unreal één texture-array (`T_Facades`, `T_Facades_N`); `M_Scenery` kiest per muur of dak de goede
  laag en kleurt de muur in de kleur van het gebouw.
- **Per km² één mesh** (Nanite, geen botsing): `/Game/EHAM/Scenery/SM_Scn_*`, actors met tag `ATCScenery` in map-map *Scenery/OSM*.

**Opnieuw maken** (de editor dicht; maak eerst een backup van `Content/EHAM/EHAM.umap`):
1. `hide_filler.py` (Unreal Python, zie bovenaan het bestand): de nep-wijken uit. `FILLER=show` zet ze terug.
2. In de editor: `ATC.MapGrids 14 5`: hoogtekaarten van de map (grond en wat er al staat) in `Saved/ATC`.
3. `node Tools/Scenery/buildings.js <osm.json> [meer.json ...]` → `Data/OSM/EHAM_gebouwen.txt` (OSM-download via Overpass:
   `way["building"]` en `relation["building"]` met `out geom`). Slaat over: schuurtjes en garages, kleiner dan 25 m², waar de map al iets
   heeft, op het taxi-netwerk.
4. `node --max-old-space-size=12000 Tools/Scenery/meshes.js` → glb per km² in `Saved/ATC/Scenery`.
5. `D:lender.exe -b --factory-startup --python Tools/Scenery/facades_blender.py` → `Saved/ATC/Scenery/Facades` (eenmalig, ~10 min).
6. `UnrealEditor-Cmd.exe <uproject> -EnablePlugins=PythonScriptPlugin -nullrhi -unattended -ExecutePythonScript=Tools/Scenery/import_scenery.py`:
   textures, array, materiaal, meshes en de actors (de oude `ATCScenery`-actors gaan eerst weg). `SCENERY_ONLY=material` = alleen het materiaal.

**Let op:** Unreal leest glTF als (X, Z, Y) (`GLTFCore/.../ConversionUtilities.h`), daarom schrijft `meshes.js` (x, z, y).
Met (x, z, -y) stond elk vak van 1 km gespiegeld. Controle: `ATC.TopView x y hoogte` + `ATC.Shot` en de OSM-omtrekken erover tekenen.
`ATC.MapBoxes` (editor) schrijft de boxen van alle meshes naar `Saved/ATC/map_boxes.txt` (UTF-16), handig om te zien wat waar staat.

**Kosten (09-12-2026):** 356.000 gebouwen, 745 meshes, 7,1 miljoen driehoeken. Op 1440p vanuit de toren richting Amsterdam 11,5 ms per
beeld met en 11,3 ms zonder (`ATC.Scenery 0`): ongeveer 0,2 ms, dankzij Nanite.

Gebouwdata: © OpenStreetMap-bijdragers, ODbL.

## Verkeer op de weg (OpenStreetMap)
Op de eigen wegen van Schiphol (binnen het hek, uit OpenStreetMap) rijden bestelbussen, auto's, marechaussee, havendienst,
onderhoud, follow-me en vrachtwagens (`atc.RoadVehicles`, standaard 30). Niet op de snelweg of buiten het vliegveld.

- **Rechts houden:** elk voertuig rijdt 1,7 m rechts van het midden (op een smalle dienstweg 1,1 m), op eenrichtingswegen in het midden.
- **Afstand houden:** remt voor wie voor hem rijdt (ook vliegtuigen en andere grondvoertuigen), 3 m tussenruimte.
- **Kruisingen:** één voertuig tegelijk op een kruising. Wie van een kleinere weg komt, stopt eerst even.
- **Alleen fel over een taxibaan (16-12-2026):** een weg over een taxibaan of baan met een naam is alleen voor havendienst, follow-me en
  LVNL (geel, zwaailicht). De rest blijft aan zijn kant (`URoadNetworkData::TaxiwayRoad`, `atc.BrightOnTaxiways 0` = iedereen). Een bus,
  tankwagen of catering naar een verre opstelplaats zonder weg aan deze kant (binnen 100 m) neemt die weg toch, liever dan dwars over het platform.
- **Taxibanen:** waar een weg een taxibaan kruist, wacht het voertuig 12 m ervoor zolang er een vliegtuig binnen 120 m is.
- **Tunnels (21-12-2026: "geen tunnel, laat ze maar door rijden"):** een voertuig wordt nergens meer onzichtbaar. Een overdekte weg op
  maaiveldhoogte (langs of onder een pier) is een gewone weg, ook om op en af te gaan. Diep onder een taxibaan rijdt het eronder door; ligt
  de weg daar op dezelfde hoogte, dan wacht het voor vliegtuigen zoals bij elke oversteek. Alleen een tunnel die minder dan 2,5 m onder een
  landingsbaan ligt, blijft een tunnel (onzichtbaar): over een baan rijdt nooit een voertuig. De hellingen (tot -6 m) volgen de map.
- **Rond het gebouw (15-12-2026):** een weg over een taxibaan kost in de routeplanner extra tijd: over een hoofdtaxibaan (alleen letters:
  A, B, V, Z ...) of een baan 5 minuten, over een verbinding (A19, N4) 1 minuut, over een lijn zonder naam 20 s; platformlijnen niets, een
  tunnel ook niet. Ritten beginnen en eindigen op de wegen rond de terminal, de pieren en de platforms (te bereiken zonder een
  hoofdtaxibaan over te steken; via de tunnels ook het zuiden met het tankdepot). De ring over het gras tussen de taxibanen alleen als het moet.
  `ATC.OnTaxiways start` en daarna `ATC.OnTaxiways`: hoeveel meter welk voertuig lángs een taxibaan rijdt, en waar.
- **Ritten (15-12-2026):** elk voertuig heeft een thuis: havendienst en follow-me bij de brandweer, de marechaussee bij haar post, onderhoud
  richting hangar 11, vrachtwagens en bestelbussen bij Swissport vracht (`GroundDepots.h`); een auto heeft zijn eigen parkeerplaats. Van huis
  naar een doodlopend eind rond het gebouw (een loods, een perron, een hek), daar 15 tot 70 s, dan terug naar huis en daar 1 tot 4 minuten.
  Havendienst, follow-me en marechaussee rijden een ronde langs drie plekken. De **LVNL**-auto woont bij LVNL (Stationsplein-ZW) en rijdt
  langs twee radars (Radarterrein Oost, radar noord, TAR West, de zendmasten noordoost) en dan naar de toren bij de Polderbaan (Toren West),
  werkt bij elk 2 tot 5 minuten en gaat dan naar huis (`LvnlRadars` in `GroundDepots.h`). Tankwagens en catering rijden hier niet meer mee (zie de
  grondvoertuigen hierboven).
  Staat er een 25 s vast, dan rijdt hij 8 s door de anderen heen.
- **Voertuigen:** in Blender gemodelleerd (`Art/Voertuigen/vehicles_blender.py`: personenauto, kleine auto, SUV, bestelbus, bakwagen; met
  wielkasten en deurnaden), daarna `import_vehicles.py`. Auto's krijgen per stuk een kleur (materiaal-slot `Lak`).

**Alleen waar de map een weg laat zien.** OSM en de luchtfoto van de map liggen op sommige plekken 3 tot 10 m uit elkaar, en een deel van de
OSM-wegen is in de map gras. Daarom worden de wegen op het beeld van de map gelegd: elk punt schuift naar het midden van de grijze
strook ernaast, en een weg die meer dan de helft (of meer dan 30 m achter elkaar) over gras loopt, gaat eruit. Loopt een weg over of vlak
langs een baan, dan gaat alleen dat stuk eruit (zo blijft de Ceintuurbaan naar het J-platform). Wat overblijft (10-12-2026):
57,5 km: 50 km rond de terminal, de pieren, het J-platform en de vrachtkant, en twee stukken van bijna 4 km in Schiphol-Oost.
84 tunnelstukken, 112 kruisingen met een taxibaan.

**Opnieuw maken:**
1. `node Tools/Roads/roads.js <wegen.json> <grens.json>` → `Data/OSM/EHAM_wegen.txt` (OSM-download via Overpass: `way["highway"]` en
   de grens `aeroway=aerodrome` van EHAM, met `out geom`). Hoogtes uit `ATC.MapGrids 14 5`.
2. `node Tools/Roads/shots.js` print de `-ExecCmds` voor de game (EHAM, `-ResX=1280 -ResY=720`): bovenaanzichten van 0,5 m per pixel
   (`rt_*.png`, nu 145), en `Saved/ATC/road_tiles.txt`. Alleen vakken die er nog niet zijn; `shots.js alles` = alles opnieuw.
3. `node Tools/Roads/snap.js` legt de wegen op die plaatjes (past `EHAM_wegen.txt` aan; nog een keer draaien mag) en tekent
   `Saved/ATC/roads_snap.png`: rood = OSM, blauw = verschoven, geel = over gras.
4. In de editor met `/Game/EHAM/EHAM` open: `ATC.BakeRoads` → `/Game/Airports/EHAM/Data/DA_Roads_EHAM`. Elk punt op het oppervlak van de map
   (de map heeft geen botsing, dus via de driehoeken van de meshes), onder bruggen door en niet eroverheen. `list` = alleen het bestand
   lezen, `all` = ook de wegen over gras. Wat erin ging staat in `Saved/ATC/roads_baked.txt`.
   De wegen over gras op de kortste weg van LVNL naar de radars en de toren bij de Polderbaan blijven wel (soort `lvnl`, 15-12-2026: 17 stukken,
   67,6 km in totaal). Alleen de LVNL-auto rijdt daar; voor de anderen kost zo'n weg 10 uur, en ze tellen niet mee voor de delen van het net.

**Let op:** kleuren uit de texture van de terreinfoto kloppen niet met wat je ziet (de map rendert via een virtuele texture), daarom het gerenderde beeld.

**Kosten (10-12-2026, 1440p):** 30 voertuigen ongeveer 0,4 ms per beeld (game thread +0,55 ms). Met 150 voertuigen is de game thread 5,4 ms,
nog onder de render thread.

Wegdata: © OpenStreetMap-bijdragers, ODbL.

## Platformbussen
Op een opstelplaats zonder slurf gaan de passagiers met de bus (62 plekken op Schiphol: J, Y, S, D88-95, E72-77, G7x, A, P en B95).
Niet bij de H- en M-pier: daar lopen de passagiers naar het vliegtuig, zoals op Schiphol.

- **Haltes:** bij de D-, H- en B-pier, aan de rechterkant van de weg, tot 8 bussen achter elkaar. Een plek hoort bij de halte die
  over de weg het dichtst bij is.
- **Landing:** bij de landing rijden er al bussen naar de plek, zoveel als nodig (tot 110 passagiers per bus, zoals een Cobus 3000; max 3 tegelijk). Ze staan links
  naast de neus, bij de voordeur (rechts staat de grondafhandeling), 4,5 m naast elkaar en nooit op een weg.
  Is er geen plek meer vrij (vaak maar één, door de dienstwegen), dan wacht er één bus op de weg vlakbij; die rijdt naar de deur zodra
  de vorige weg is.
- **Uitstappen:** 40 s na het parkeren gaat de deur open, 2,5 passagiers per seconde. Een volle bus rijdt weg: achteruit tot voorbij de
  neus en dan vooruit weg (een keerbocht, niet onder de vleugel door), over de weg terug naar de halte.
- **Instappen:** als iedereen eruit is, 45 s schoonmaken. Ondertussen komen de bussen met de nieuwe passagiers (75-95% van de stoelen).
  Ze vertrekken zo dat ze er zijn als het schoonmaken klaar is, en de passagiers worden gelijk verdeeld (171 = 86 + 85).
  De deuren gaan pas dicht als de laatste binnen is. Wacht het vliegtuig langer dan 15 minuten, dan gaat het toch.
- **Bij de start:** een derde van de vliegtuigen op een busplek heeft al een bus aan de deur met de laatste passagiers.
- **Op de weg:** de bussen rijden mee in het wegverkeer (rechts houden, kruisingen, wachten voor vliegtuigen), maar met een eigen doel.
  J en Y liggen aan de andere kant van de A4. De bussen voor J komen van halte H, om het J-platform heen over de Ceintuurbaan en de
  Bypass (1,9 tot 2,2 km); die voor Y van halte B (2 km).
- Vrachtvliegtuigen krijgen geen bus. `atc.PlatformBuses` = hoeveel bussen er max zijn (standaard 60, `0` = geen).

**Opnieuw maken:** in de editor met `/Game/EHAM/EHAM` open: `ATC.BakeBuses` → `/Game/Airports/EHAM/Data/DA_Buses_EHAM`. Een plek zonder
slurf = geen hoek van een slurf (actors met `Jetway` in de naam) 4 tot 60 m vóór het hoofdlandingsgestel, en niets boven de busplek
(2,5 tot 20 m hoog, 2 tot 20 m vóór en 10 tot 28 m links van het hoofdlandingsgestel). Bij B16, B24, B28 en B36 zitten de slurven in het
mesh van de pier, die tellen zo ook als slurf. `list` = alleen
`Saved/ATC/stands_jetbridge.txt` schrijven. De haltes staan in `ATCBuses.cpp`.

## Parkeerplaatsen (OpenStreetMap)
Op de parkeerplaatsen rond Schiphol (de P-terreinen, hotels, kantoren, Schiphol-Oost, tot Hoofddorp en Badhoevedorp) staan nu
31.000 geparkeerde auto's: gewone auto, kleine auto en SUV, in 9 kleuren (vooral wit, zwart, grijs en zilver). Elk terrein is 60 tot 95% vol.

- **Vakken:** waar OSM de vakken heeft (`amenity=parking_space`, 14.562), staat de auto precies in het vak, met de neus van het rijpad af
  (85% vooruit erin). Een terrein zonder vakken krijgt rijen: vakken van 2,5 × 5 m, twee rijen en een rijpad van 6 m (16 m).
  Smalle stroken (minder dan 7 m, of `parking=street_side`/`lane`) krijgen auto's achter elkaar, om de 6 m.
- **Niet:** in parkeergarages (`multi-storey`, `underground`, `rooftop`, overdekt), op een weg of rijpad, in een gebouw, waar de map
  al iets heeft, en niet half op een andere auto.
- **P3 en nog twee terreinen** hebben al auto's in de map zelf (`car2_4_Car2_*`, `vehicles_2_cars_*`). Daar komt niets bij (12 m eromheen).
- **Op het oppervlak:** de hoogte uit de driehoeken van de map, het midden en de vier hoeken. Liggen de hoeken meer dan 35 cm hoger of
  lager dan het midden (een stoeprand, een helling), of zit er iets boven (een dak), dan valt de auto weg.
- **In het spel:** één instanced mesh per model en kleur (27), geen botsing. `atc.ParkedCars 0` = geen (vóór de start van de map).
  De modellen: `SM_Veh_Auto`, `SM_Veh_AutoKlein`, `SM_Veh_AutoSUV` (Blender, `Art/Voertuigen/vehicles_blender.py`).

**Opnieuw maken:**
1. OSM-download via Overpass (bbox rond Schiphol, 52.2757,4.6911,52.3779,4.8245): `way["amenity"="parking"]`, `relation["amenity"="parking"]`
   en `way["amenity"="parking_space"]` met `out geom`, en de wegen (`way["highway"]`, dezelfde als bij *Verkeer op de weg*).
2. `node Tools/Parking/parking.js <parkeren.json> <wegen.json>` → `Data/OSM/EHAM_parkeren.txt` (39.274 auto's, altijd dezelfde: vaste
   willekeur per terrein). Gebruikt ook `ATC.MapGrids 14 5` (`Saved/ATC`) en `Data/OSM/EHAM_gebouwen.txt`.
3. In de editor met `/Game/EHAM/EHAM` open: `ATC.BakeParking` → `/Game/Airports/EHAM/Data/DA_Parking_EHAM` (30.986 auto's; de rest
   bij een auto van de map of niet vlak). `list` = alleen tellen.

**Let op:** het materiaal van de auto's (`M_KLM_Paint`, ouder van `MI_Veh_*`) moet *Used with Instanced Static Meshes* aan hebben.
Anders tekent het spel de auto's grijs (standaardmateriaal), zonder foutmelding op het scherm (alleen in de log).

**Kleine vliegtuigen (16-12-2026).** Zakenjets (Pilatus PC-24, Falcon 50, Citation X), propvliegtuigen (Cessna 208B Caravan,
Pilatus PC-12, King Air 350, Diamond DA42, Cirrus SR22, TBM 930, Piper PA-28, Tecnam P2006T) en de politiehelikopters
komen uit FlightGear (GPL v2, makers in `Art/GA/LICENSE.txt`). `Art/GA/ga_flightgear.py` zet ze in Blender om (alleen de buitenkant,
lakken van FlightGear plus kleurvarianten, losse rotors en wielen met hun draaipunt), `Art/GA/import_ga.py` zet ze in
`/Game/Airports/GA/<type>_<lak>` (69 lakken). `ATC.ParkAtHangars` zet 10 zakenjets en 8 propvliegtuigen op het GA-platform:
de kleine op de vakken langs het gras, de grotere op het open platform, overal minstens 8 m van een ander toestel en 26 m van een taxilijn.

**Geen ATR 72 (21-12-2026).** De gebruiker: "just remove the atr plane i dont want it". De ATR 72-500 (`AT75`) is helemaal weg:
niet meer in het verkeer, niet in de vloot (`ATC.SetupFleet`), niet in de tests en niet meer in `Art/GA` (`atr_wit.py` weg, `AT75` uit
`ga.json` en `ga_flightgear.py`). De oude assets staan in `Saved/Backup_before_RemoveATR`. Net als Air Canada: niet terugzetten.

**Kosten (10-12-2026, 1440p, vanuit de toren richting P3):** GPU 5,12 → 5,19 ms, game thread 3,73 → 3,77 ms. Bijna niets, dankzij Nanite.

Parkeerdata: © OpenStreetMap-bijdragers, ODbL.

## Kleine luchtvaart en zakenjets (22-12-2026)
GA-spec van de gebruiker ("Alles doen"), zonder ATR 72. `UGeneralAviationSubsystem` laat kleine vliegtuigen en zakenjets echt
vliegen vanaf het GA-platform van Schiphol-Oost, naast het airlineverkeer van de director.
- **Types** (`ATC.SetupFleet`): kleine props Cirrus SR22, Piper PA-28, Diamond DA42, Tecnam P2006T; turboprops TBM 930, Cessna 208B,
  Pilatus PC-12, King Air 350; zakenjets Pilatus PC-24, Falcon 50, Citation X. Elk eigen lengte, spanwijdte, wake (props Light, jets
  Medium), code A/B, taxi- en naderingssnelheid, start (Vr, startrol: SR22 260-330 m zoals in het handboek) en lakken met een
  registratie als callsign (PH-CRS, OO-SRB, N750CX ...). Ze zitten niet in de airline-mix.
- **Standplaatsen**: de K-vakken uit OpenStreetMap. K11-K16 langs het gras alleen kleine props; K20-K28 en K35-K38 de rest
  (span tot 20,3 m tussen de buren, 3 m vrij). Neus van de taxilijn af. Bij de start staat op ongeveer 2 van de 3 vakken een toestel;
  de vaste modellen van `ATC.ParkAtHangars` daar worden verborgen (10), de andere blijven staan (8).
- **Vertrek** (elke `atc.GAMinutes` (6) ongeveer): radio "request start-up", motoren een minuut, een kleine trekker duwt hem de
  taxilijn op, taxiën over het netwerk naar het holding point, wachten op de klaring (de director: één tegelijk, ook de helikopters),
  starten met zijn eigen startrol, weg buiten de map. Staat er iemand in de weg (romp of vleugel binnen eigen halve span + 3 m), dan
  30 s wachten en opnieuw.
- **Baan**: de Oostbaan tegen de wind in (22 bij wind uit het zuidwesten, anders 04), alleen als hij lang genoeg is (loskomen met
  15 % marge). Bij 04 komen ze nu binnen bij een eigen ingang 174 m na de drempel (22-12-2026, `Tools/Lines/bake.js` sluit de
  taxibaan bij de kop van 04 aan op de baan, alleen voor 04/22; knoop 7373 in `Data/TaxiGraph/EHAM.txt`). Over de eigen baan naar de
  kop taxiën (backtrack) telt in de planner 4 keer zo zwaar, dus ze nemen G naar G5 en niet 1 km over de Oostbaan.
- **Aankomst**: een vrij vak wordt vastgehouden (kleine props naar K11-K16), het toestel komt binnen in de wachtrij van de spawn manager
  (5 NM), landt met eigen snelheid en eigen landingspunt (klein 120-220 m, turboprop 200-300 m), neemt de eerste afrit die het haalt
  (ook haakse afritten), taxiet naar de lijn achter zijn vak en rijdt er neus eerst op. **Zakenjets en turboprops die op de Oostbaan
  niet voor een afrit stil kunnen staan** (vanaf 22 ligt de laatste afrit op 728 m) landen op de baan van de airliners (bijvoorbeeld 27)
  en taxiën naar Oost, zoals echt. Kleine props alleen op de Oostbaan.
- **Live gemeten** (22-12-2026, 6 runs): elke aankomst 0,1 m van het vak en 0° scheef (PC-12, SR22, DA42, TBM, Citation X, PC-24,
  Falcon 50). Vertrekken SR22, Tecnam, Caravan van 22 en 04; Citation X tot het holding point. Plaatjes in `Saved/Screenshots/ATC`:
  `ga6_sr22_85.png` (pushback met trekker), `ga6_sr22_175.png` (taxi over het platform), `ga6_fa50_290.png` (Falcon na landing op 27),
  `ga_top_start.png` (platform van boven).
- **Commando** `ATC.GA`: `list`, `depart <callsign|vak|type|any>`, `arrive <type|any> [vak|any]`, `watch [callsign|type] [m]`,
  `top [m]`, `exits <baan>`, `fuel [wie]` (tankwagen nu sturen), `fuelwatch [m]` (kijken bij het toestel dat getankt wordt). Dat zijn de haakjes voor het VR-paneel van de operator (vertrek klein toestel, aankomst zakenjet,
  landing Oostbaan, GA-taxi). Cvars: `atc.GAMinutes` (6, 0 = alleen met de hand), `atc.GAParkedShare` (0,65), `atc.GAMaxMoving` (3),
  `atc.GASmallMinutes` (45): kleine props (SR22, PA-28, DA42, Tecnam) vliegen zelden, minstens zoveel minuten tussen twee van hen
  (vertrek en aankomst samen; met de hand via `ATC.GA` kan altijd). De rest doen de turboprops en zakenjets. Getest met 10 min en een
  vlucht per minuut: in 30 min 2 kleine props, 18 min uit elkaar.
- Test: `ATCSim.Airports.GeneralAviation` (types in de vloot met wake/code/lakken, baan bij wind en lengte, kleine props alleen
  Oostbaan, vakken overlappen niet bij de breedste, K11 alleen props, elke prop heeft een draaiende prop, Avgas of Jet A-1).
- **Draaiende propellers** (22-12-2026): in `Art/GA/ga_flightgear.py` zijn bladen en spinner een los deel (`spin`, `prop=True`) bij
  C208, PC-12, King Air, DA42, SR22, TBM, PA-28 en Tecnam. Unreal hangt ze aan de romp (`AATCAircraft::SetupPropellers`) en laat ze
  draaien zodra de motor loopt: stationair 40 %, meer met gas, op toeren in een paar seconden, langzamer uitlopen. Op het scherm max
  20° per frame, anders lijkt een prop stil te staan of achteruit te draaien. Ook de geparkeerde modellen hebben een prop (stil).
- **VFR** (22-12-2026, punten uit de eAIP van LVNL, EH-AD 2 EHAM, AIRAC AMDT 12-2026): kleine props vliegen VFR via de meldpunten
  ALPHA (52°16'12"N 4°53'01"E), BRAVO (52°17'36"N 4°50'00"E) en VICTOR (52°13'24"N 4°59'01"E), niet hoger dan 1000 ft (305 m).
  - **Vertrek**: "Schiphol Delivery ... VFR to Lelystad, request start-up", klaring "VICTOR departure, not above 1000 feet". Na de start
    klimt hij naar 1000 ft, stuurt vanaf 120 m hoogte naar ALPHA en dan VICTOR (meldt elk punt), en verlaat daar de zone.
  - **Aankomst**: binnen bij VICTOR op 1000 ft, via ALPHA naar BRAVO, dan een base leg (links of rechts, aan de kant van BRAVO) en een
    korte final van 1,6 km. Het pad heeft ronde bochten (max 800 m straal), max 120 kt. Radio: "proceed via ALPHA to BRAVO", bij BRAVO
    "join base runway 22, cleared to land".
  - Van het K-platform melden ze zich bij Ground ("leaving the K apron, request taxi"), want het K-platform zelf is niet van ATC.
  - Zakenjets en turboprops blijven IFR (gewone SID).
- **Tankwagen voor GA** (22-12-2026): twee kleine tankwagens (DAF LF, Blender `Art/Voertuigen/gse_blender.py`): Avgas 100LL (rode
  band, voor SR22, PA-28 en Tecnam) en Jet A-1 (zwarte band, de rest). Ze staan naast de weg midden op het K-platform. 30-70 s na het
  parkeren van een aankomst rijdt de juiste wagen erheen, naast een vleugeltip (de kant waar het buurvak vrij is), zet de slang uit en
  tankt 2-4 minuten. Dan door naar de volgende die wacht, of terug. Een toestel dat getankt wordt vertrekt niet. Het merk is verzonnen
  (onbekend wie bij Schiphol-Oost tankt).
- **Live getest** (22-12-2026, runs vfr1-vfr6): SR22 VFR van 22 en van 04 (vanaf de nieuwe ingang, los op 549 m) via ALPHA en VICTOR, TBM nu ook van 04 (los op 949 m), PA-28 VFR naar 04 en 22 zonder doorstart (de SR22
  wacht bij de baankruising tot hij geland is), Citation X los op 1332 m van 22, tankwagen bij K15. Plaatjes in
  `Saved/Screenshots/ATC`: `v4_c750_384.png` en `v4_c750_396.png` (Citation X stijgt op van 22), `v5_sr22_440.png` (SR22 in de bocht
  na de start), `v3_p28a_440.png` (PA-28 op base), `v3_fuel_880.png` (tankwagen met slang bij de PA-28), `v5_sr22_350.png` en
  `v5_sr22_365.png` (prop draait bij het taxiën).

## Politiehelikopters
Twee echte types van de Dienst Luchtvaart van de politie, op Schiphol-Oost (16-12-2026): de EC135 P2+ (`Police PXD`, patrouille,
FLIR-camera en zoeklicht) en de AW139 (`Police PXZ`, helemaal blauw, DSI-inzet, wielen klappen in). Modellen uit FlightGear (zie
`Art/GA/LICENSE.txt`), de lak naar foto's: de EC135 geschilderd in Blender (`Art/GA/politie_ec135.py`: fel politieblauw boven,
wit onder, de blauw-rode politiestriping op de neus, POLITIE op de deur), bij de AW139 het donkere navy van FlightGear vervangen
door hetzelfde politieblauw (`Art/GA/politie_aw139.py`).
- **Op de grond:** elk een eigen plek naast de H van Schiphol-Oost, motoren uit. Opstarten zoals echt (22-12-2026): eerst de
  lichten (anti-collision en navigatielichten), na 3 s de turbines (fluiten), na 9 s gaat de rotor langzaam draaien en is na 38 s op
  toeren; de staartrotor draait mee (zit aan de hoofdrotor vast). Pas dan vraagt hij om te vertrekken.
- **Naar de baan:** de EC135 hover-taxiet (7 m hoog) naar de H, de AW139 rijdt op zijn wielen naar de H (niet hetzelfde als de EC135).
  Bij de H wacht hij tot de Oostbaan (04/22) vrij is: geen vliegtuig op de baan, niemand binnen 8 km op final, geen ander die de baan
  heeft. Dan "runway 22, cleared for takeoff", hij **reserveert de baan** (`TrafficDirector: runway 22 claimed by helicopter`),
  vliegt over naar de baan (hoog genoeg over wat er tussen staat: een bol-check langs de weg), hangt even stil boven de baan met de
  neus langs de baan en vertrekt: eerst langzaam vooruit, klimmen gaat sneller naarmate hij harder gaat. Baan vrijgegeven zodra hij
  er af is. Welke kant: tegen de wind in. Echt Schiphol vertrekt ook vaak recht vanaf de H: dat kan met `ATC.Heli pad` of
  `atc.HeliRunwayDepartures` lager dan 1.
- **Patrouille (EC135):** 3 of 4 plekken rond Schiphol, rondom het vliegveld: de rand van het vliegveld, rond de Polderbaan en de
  Kaagbaan, het vrachtgebied, de A4, de A9 bij Badhoevedorp, Hoofddorp, Badhoevedorp en Amstelveen. Per plek: erover heen, een
  observatierondje (450-900 m, 1 tot 2 keer, de straal schommelt een beetje) of even stil hangen met de neus langzaam rond. Soms
  even buiten de kaart (richting Haarlem, Amsterdam-Zuidoost of Leiden) en later terug. Elke vlucht is anders.
- **DSI-vlucht (AW139):** soms eerst een groot rondje (1,2-1,8 km) boven een plaats, dan ver weg (Amsterdam, richting Den Haag,
  Utrecht of IJmuiden), een tijd uit beeld, en terug. Wielen in na het opstijgen, weer uit ruim voor de landing.
- **Luchtruim:** geen rondjes boven een baan of in de aanvliegroute of vertrekroute van een baan die in gebruik is (dan een kleiner
  rondje of er alleen overheen). Komt een landend, startend of doorstartend vliegtuig onder 3000 ft binnen 1,5 km en 1000 ft van zijn
  weg, dan draait hij een rustig rondje waar hij is tot het weg is ("orbit present position, traffic KLM945 on approach"); na 90 s
  wachten gaat hij naar een andere plek. De EC135 blijft uit de buurt van de AW139.
- **Terug via de baan:** naar een instappunt 1,6 km voor de Oostbaan op 500 ft, wachten op de landingsklaring (baan vrij, verkeer
  weg), baan reserveren, aanvliegen langs de baan (7 graden), hangen boven de baan, "leave the runway, hover taxi to the H", over naar
  de H (baan vrij zodra hij er af is), draaien, naar zijn plek, nog een pedaalbocht en zacht neer (onder 1 m/s, binnen 0,5 m). De
  AW139 zakt dan een paar cm in op zijn veren. Rotor uit (50 s), lichten uit.
- **Als een mens:** de piloot ziet zijn eigen plek en snelheid met wat vertraging, stuurt met kleine correcties bij en heeft last van
  windvlagen; in de bochten helt hij over in plaats van te remmen. Elke piloot is een beetje anders (reactie, hoe stevig hij stuurt).
  De rotor kantelt mee (neus omlaag bij versnellen). Rotors en wielen draaien echt. Geluid: eerst de turbines, dan het geklapper.
  Landingslicht aan dicht bij de grond; zoeklicht ('s nachts) alleen op patrouille.
- **Zuinig:** geparkeerd denkt hij maar 4 keer per seconde na; nooit meer dan deze twee.
- Code: `Source/ATCAirports/.../PoliceHelicopter.*` (`UHelicopterSubsystem` zet ze op EHAM neer en plant de vluchten), de
  baanreservering in `TrafficDirector` (`RunwayBusyForHelicopter`, `ClaimRunwayForHelicopter`, `ReleaseRunwayForHelicopter`).
  Test: `ATCSim.Airports.PoliceHelicopter` (lichten voor de rotor, rotor langzaam op toeren, vasthouden voor verkeer, EC135
  hover-taxi, AW139 op wielen, opstijgen boven de baan, terug via de baan, landing op de plek binnen 0,5 m en 3 graden, wielen uit
  voor de landing, geen plotselinge draaien).
- Live getest (22-12-2026, `ATC.Heli land ec135`): hele cyclus zonder teleporteren, 0,23 m naast de plek, 114 s gewacht in de lucht
  voor landend en startend verkeer. Plaatjes in `Saved/Screenshots/ATC`: `heli_out_75.png` (EC135 boven de baan, AW139 wacht),
  `heli_in_640.png` (aanvliegen), `heliland_625.png` (hangen boven de baan), `heliland_700.png` (hover-taxi naar de H).
  Niet gedaan: een rotor-blur (de bladen zijn gewone modellen).

## Slepen naar de hangar (21-12-2026)
Af en toe wordt een vliegtuig na zijn turnaround niet weggestuurd, maar door een trekker van de gate naar een onderhoudshangar
van KLM E&M (Schiphol-Oost) gesleept, zoals echt gebeurt bij lang stilstaan of onderhoud (`UHangarTowSubsystem`).
- **Plekken**: C1 en C2 op het platform van Hangar 10, A1 en A2 op het platform bij gebouw 410 / Hangar 14 (gemeten op de luchtfoto).
  Neus 131° (naar de hangar). Een plek wordt alleen gebruikt als het type er past: romp, vleugels en staart minstens 7,5 m van elk
  geparkeerd vliegtuig (ook de 787 bij Hangar 10 die over taxibaan G steekt) en 40 m van de middellijn van elke taxibaan.
- **Wie**: bijna elke airliner van elke maatschappij (A320, 737, E190, 787, 777, A330, A350, 747), nooit een propvliegtuig (ATR, Dash 8 ...),
  geen A380. Alleen een vliegtuig dat echt stil op zijn stand staat (niet een aankomst die nog landt of taxiet), dat nog niet gesleept
  wordt, en alleen als er een vrije plek is waar hij past. Kans per aankomst `atc.TowChance` (0,06).
- **Volgorde**: plek kiezen en vasthouden → hele route plannen over het taxinetwerk (eerst de pushback van de stand, dan het netwerk,
  dan de taxibaan langs de plek en de plek op; elke 4 m gecontroleerd dat romp en vleugels vrij blijven van geparkeerde vliegtuigen)
  → trekker rijdt naar de neus en koppelt → pushback → **de trekker blijft vast** en de bestuurder draait om → slepen met
  `atc.TowSpeedKt` (10 kt), de laatste 60 m 4 kt, rustig optrekken en remmen → stop precies op de plek → trekker koppelt af (5-8 s)
  → trekker rijdt rechts om de vleugel heen terug over de dienstwegen. Daarna staat het vliegtuig er als stilstaand model.
- Motoren uit (geen stuwkracht), alleen het rode zwaailicht aan. Geen radio-oproep voor pushback of taxi.
- Staat er iets op de pushback-weg, dan wacht hij 30 s en probeert het opnieuw (`Waiting`). Geen geldige route: hij vertrekt gewoon.
- **Commando**: `ATC.Tow` (of `StartAircraftTow`): `list` = plekken (en wat er in de weg staat), sleepacties met status, route, trekker,
  snelheid; `ATC.Tow KLM1234 C1` = die nu naar C1; `ATC.Tow any A1` = een willekeurige die past; `ATC.Tow watch 90` = meekijken.
- Live (21-12-2026, `slomo 4`): KLM 777 van E4 naar C1 (2,3 km), SAS A320 naar C2 (2,7 km), easyJet A320 van H6 naar A1 (4,8 km).
  Alle drie 0,0 m van de plek en 0° scheef, trekkers terug over de weg. Plaatjes: `Saved/Screenshots/ATC/tow3_c.png`, `tow3_a.png`.
- Test: `ATCSim.Aircraft.TowToPlace` (route tot op de plek, eindrichting, geen te scherpe bocht, op de lijn, vorm-afstanden, wie mag).
- **Terugslepen** (22-12-2026, gedaan onder "Alles doen" van de gebruiker; punt 12 van de spec zei eerst vragen): na
  `atc.TowBackMinutes` (30) op de plek wordt hij teruggesleept naar een vrije gate (liefst een pier van zijn eigen maatschappij).
  Een trekker zonder bemanning komt, duwt hem van de plek de taxibaan op (open platform, geen geleidelijn nodig), sleept hem over het
  netwerk naar de gate (ook over banen, met stopstreep en klaring) en zet hem op de parkeerplek. Daar krijgt hij een **nieuw vluchtnummer**
  (een oud vertrek-timer van zijn eerste vlucht kan hem dan niet meer wegsturen) en vertrekt hij na een gewone turnaround (25 min).
  `ATC.Tow back` = nu terugslepen (de eerste die klaar staat), `ATC.Tow back C1` / `ATC.Tow back KLM108` = die.
  Live (22-12-2026, `slomo 5`): KLC389 (E190) van C1 naar B17, 2,3 km, over 04/22 en 18L, 0,1 m van de parkeerplek (neus 5° scheef),
  daarna "departs in 25 min". WZZ568 (A320) van A2 naar F6, 4 km. Trekkers terug naar de hangar.

## Wegennet voor grondvoertuigen (21-12-2026)
Spec van de gebruiker ("ground vehicle road network") en "geen tunnel, laat ze maar door rijden". Alle grondvoertuigen (bussen,
tankwagens, catering, pushback-trekkers, havendienst, auto's) rijden over de dienstwegen uit OpenStreetMap (zie Verkeer op de weg).
De wegen zijn vergeleken met Google Maps (satelliet): ze liggen goed op de pieren, de vrachtkant en de hangars van KLM E&M.

- **Nooit op een baan.** Een weg over een landingsbaan is er niet (weggeknipt). De Kaagbaan-tunnel (544 m, onder 06/24, van de
  rotonde bij de Lampenistenstraat naar de vracht in Zuidoost) ligt 6 m diep: daar rijden ze gewoon onderdoor, zichtbaar in de tunnelbak.
  Alleen een tunnel die minder dan 2,5 m onder een baan zou liggen, blijft een tunnel (onzichtbaar); die is er nu niet.
- **Niet langs taxibanen.** Over een taxibaan alleen dwars (en alleen felle voertuigen over een taxibaan met naam, zie hierboven).
- **Van de weg af alleen bij de stand.** Overdekte wegen op maaiveld (langs de D-pier) zijn gewone wegen, ook om op en af te gaan:
  catering en tankwagens naar D2/D3 rijden niet meer over het platform.
- **Geen weg = blijven staan.** Vindt een tankwagen, catering, bus of sleeptrekker geen weg, dan blijft hij staan waar hij is (een
  waarschuwing in de log: "no road for ...", "stays parked"). Eerder reed hij dan rechtdoor over het platform.
- **Meten:** `ATC.RoadCheck start 0.5`, later `ATC.RoadCheck`: meters per model op een baan, langs een taxibaan, op de weg, bij een
  stand (75 m) of naast de weg, met de plekken. Rijden onder een baan of taxibaan (in de tunnel) telt als weg en staat apart in de uitslag.
  Naast de weg logt hij ook waar, hoe hoog en van waar naar waar die rit ging.

| 40 spelminuten (`slomo 4`) | baan | langs taxibaan | weg | bij stand | naast de weg |
|---|---|---|---|---|---|
| voor (oude code) | 0 m (tunnel onzichtbaar) | 361 m | 402 km | 9,4 km | 347 m (132 m catering/tank bij D2/D3) |
| na | 0 m (3,0 km door de tunnel, 6 m diep) | 440 m | 476 km | 10,5 km | 246 m (alleen pushback-trekkers; niets meer bij D2/D3) |

Wat nog langs een taxibaan telt, zijn vooral pushback-trekkers die na de push wegrijden (bewust zo gelaten).
Ook de bus (24 m) en een kruising schuin over een taxibaan (11 m) tellen mee. Naast de weg rijden alleen nog pushback-trekkers, van de
stand terug naar de weg bij de grote vrachtstands. Gevonden en opgelost: een tankwagen die een nieuwe rit kreeg terwijl hij door de
Kaagbaan-tunnel reed, begon die rit bij de dichtstbijzijnde weg buiten de tunnel en reed dwars door de grond (130 m). Nu begint
hij op de tunnelweg zelf (`URoadNetworkData::FindNearest`: een tunnel alleen voor wie erin zit, binnen 1,5 m van zijn hoogte; test
`ATCSim.Roads.Network`).
Geen enkele "stays parked"-waarschuwing: elk voertuig vond een weg. Plaatjes: `Saved/Screenshots/ATC/road3_kaag_c.png`
(vrachtwagen de Kaagbaan-tunnel in), `road4_south.png` (bovenaanzicht met de weglijn). De weglijn ligt in de tunnelbak ongeveer 2,4 m
uit het midden: naar binnen rijden ze krap langs de muur.

## Operatorpaneel en scenario's (22-12-2026)

Module `ATCOperator`. Een instructeur bedient de sim vanaf de monitor; de trainee zit in de VR-bril en ziet het paneel niet (het paneel staat nooit in de VR-wereld).

**Twee monitoren:** met 2 of meer monitoren opent het paneel in een eigen venster op monitor 2, de game blijft op monitor 1 (`atc.OperatorWindow 1`, standaard). Eén monitor: het paneel ligt over het beeld (F1 aan/uit). `atc.OperatorWindow 2` = altijd een eigen venster (ook op 1 monitor, om te testen), `0` = altijd over het beeld. Klik je in het paneelvenster, dan gaan de F-toetsen en de VR-controllers gewoon door naar de game (niet tijdens typen in een tekstveld).

**Toetsen** (aan te passen in Project Settings > Plugins > ATC Operator; dubbele toetsen ziet de Save-tab):

| Toets | Wat |
|---|---|
| F1 | paneel aan/uit |
| F2 | scenario-menu, daarna 1-8 (alleen dan zijn 1-8 scenario's, anders GMI-camera-presets) |
| F3 / F4 / F5 / F6 | weer en tijd / banen / vliegtuigen en verkeer / easter eggs |
| F7 | pauze (het paneel blijft werken) |
| F8 | scenario opnieuw |
| F9 | Training / Free |
| F10 | debug-info |
| F11 | snel opslaan ("Quick") |
| CTRL+1..5 | weer: helder, regen, mist, onweer, sneeuw |
| CTRL+R / N / D | willekeurig weer (past bij maand en uur) / nacht / dag |
| ALT+1 / 2 / 3 | F-16 flyby, duif, willekeurige easter egg (alleen in Free) |

De engine gebruikte F1-F5, F9 en F11 zelf (wireframe, unlit, screenshot, immersive). Die staan in `Config/DefaultInput.ini` uit (`-DebugExecBindings`).

**Scenario's** (allemaal met eigen stand, baan, maatschappij, callsign, registratie, type, vertraging, drukte, weer en tijd in de Scenarios-tab):

| # | Scenario | Standaard |
|---|---|---|
| 1 | Pushback demo | KLM 737-800 op D57 |
| 2 | Taxi demo | D57 naar de holding point van 24 |
| 3 | Runway crossing | D57, de baan kiest het scenario zelf: een die nu mag en waarvan de route een baan kruist (D57 naar 36L kruist 18C/36C; naar 24, 36C of 18L niks) |
| 4 | Towing | D57 naar een KLM-hangarplek |
| 5 | Peak hour | 18R + 18C landen, 24 + 18L starten, druk |
| 6 | Arrival | landing op 18R, naar D57 |
| 7 | Departure | D57 naar 24 |
| 8 | Emergency | MAYDAY op 18R, baan dicht voor inspectie, daarna weer open |

Kiest de operator een baan zonder vertrekroute vanaf die stand, dan zegt het paneel dat meteen ("no departure route ... it goes by ..."). Voor een kruising zonder baan op de route ook. Blijft een scenariotoestel 2 minuten bij de gate staan, dan meldt het paneel dat (na 6 minuten: scenario mislukt).

**Instructeur-events** (Events-tab, of `ATC.Op event <naam> start [doel] [s]`): technical issue, taxi stop, runway closure, alternative taxi route, blocked service road, go-around, crossing traffic, pushback delay. Elk met start / stop / repeat, en "Reset all".

**Weer en tijd:** de map zonder scenario heeft zijn eigen zon en lucht. De eerste weer- of tijdwijziging van de operator zet een environment rig neer (zoals een scenario), vanaf dan zie je nacht, mist, regen en sneeuw echt in beeld. Overgangen duren 20 s.

**VR-hulpmiddelen** (VR-tab): verrekijker (6x), ooghoogte hoger/lager, vliegtuig markeren, labels (callsign + type), beeld resetten.

**Opslaan:** F11 of de Save-tab. Bestanden in `Saved/SaveGames/ATCOperator_<naam>.sav`, met versienummer (oude versies worden bijgewerkt, nieuwere geweigerd).

**Console** (`ATC.Op`, ook voor tests): `status`, `panel [0-8|off]`, `key <actie>`, `slatekey [ctrl+|alt+]<toets>`, `later <s> <cmd>` (echte tijd, werkt ook in pauze), `shot <naam>` (screenshot van het paneel naar `Saved/Screenshots/ATC/`), `scenario <n> [start|stop|remove|restart|set <veld> <waarde>]`, `weather`, `time`, `wind`, `runways [list|preset <naam>]`, `runway close|open <baan>`, `egg`, `mode`, `pause`, `save`/`load [start]`/`saves`, `select`, `cmd <callsign|taxiing|held|parked|final> <opdracht>`, `density`, `rate`, `gen arrival|departure`, `event ...`, `events reset`, `vr ...`, `info [callsign]` (met de banen die de route kruist), `conflicts`, `roadblocks`, `window`.

Tests: `ATCSim.Operator.*` (8). Testverslag en bekende grenzen: [Docs/Operator_QA.md](../../Docs/Operator_QA.md). UE 5.9-notities: [Docs/Operator_UE59.md](../../Docs/Operator_UE59.md).

## Nog niet gedaan
- VR op een echte headset meten (zie `Docs/ATC_VR_Bouwblokken.html`, VR-benchmark: alleen met `-emulatestereo` gemeten).
- Multiplayer (instructeur + VR).
- Het operatorpaneel op een echte tweede monitor en met een echte VR-bril testen (hier alleen met 1 monitor, `atc.OperatorWindow 2` en `-nohmd`).
- De EHGG- en EHBK-modellen ×100 schalen, zodat de echte modellen gebruikt kunnen worden.
