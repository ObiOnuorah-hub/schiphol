# Operatorpaneel en scenario's: testverslag (22-12-2026)

**Eerlijk vooraf:** er hebben **geen echte operators, instructeurs of verkeersleiders** getest. De 10 perspectieven hieronder zijn
rollen die ik (Claude) zelf heb gespeeld bij het testen. Ze vervangen geen test met echte mensen. Ook niet getest: een echte
VR-bril en een echte tweede monitor (deze pc heeft er één; het eigen venster is getest met `atc.OperatorWindow 2`).

Alles draaide in UE 5.6, map `/Game/EHAM/EHAM`, als `-game -RenderOffscreen -nohmd` op 1280x720 (scripts in `Tools/Scripts`).
Screenshots: `Saved/Screenshots/ATC/` (`op_*`, `sc_*`).

## Wat er getest is

| Test | Hoe | Uitkomst |
|---|---|---|
| Automatische tests `ATCSim.Operator.*` (8) | `Tools/Scripts/tests.sh` | 8 van 8 |
| Hele testset `ATCSim.*` | idem | 54 van 54, 0 fatal |
| Run 1 / 1b: paneel, alle 9 tabs, toetsen, CTRL/ALT, pauze, VR-tools | `game_run.sh oprun1(b)` + `ATC.Op shot` | werkt; 4 fouten gevonden (1-3, 12) |
| Run 2: kruisingsscenario met 7 banen/standen | `ATC.Op scenario 3 set runway ...`, `ATC.Op info` | alleen D57 naar 36L kruist een baan (18C/36C) |
| Run 3: alle scenario's achter elkaar, 5x versneld | `game_run.sh oprun3` | 6 fouten/grenzen gevonden (4-11) |
| Run 4: 8 instructeur-events tegelijk, eigen venster, opslaan/laden, "maak het stuk"-tests | `game_run.sh oprun4` | events, opslaan/laden, opdrachten werken; nieuwe fouten 16-22 |
| Run 5: nacht, mist, regen in beeld, eigen venster, hertest van de fixes | `game_run.sh oprun5` | alles hieronder met "run 5" werkt |

## Gevonden fouten (kwaliteitsrapport)

Ernst zoals in de spec: CRITICAL (botsing, kapot scenario, VR kapot), HIGH (fout gedrag, onbruikbare route), MEDIUM (zichtbare
fout, UI), LOW (klein).

| # | Fout | Systeem | Ernst | Hoe na te doen | Oorzaak | Fix | Getest |
|---|---|---|---|---|---|---|---|
| 1 | CTRL+4 (onweer) en ALT+2 zetten ook camera-preset 4/2 op het torenscherm | Toetsen / GMI | MEDIUM | CTRL+4, log: "GMI: preset 4" | Enhanced Input blokkeert een lagere mapping met dezelfde toets maar 1 frame (chord blocker) | GMI-cijfers kregen een `Pressed`-trigger (`GMICameraSubsystem.cpp`) | run 1b: geen preset meer; gewoon 3 geeft nog preset 3 |
| 2 | F2 en dan 3: scenario 3 start én camera-preset 3 | Scenario-menu | MEDIUM | F2, 3 | menu-mapping werd weggehaald terwijl de 3 nog ingedrukt was | menu blijft tot de toets los is (`RemoveMenuWhenReleased`, FTSTicker, werkt ook in pauze) | run 2: F2+1 start scenario 1, geen preset |
| 3 | F8 (opnieuw) meldde "FAILED, the aircraft was taken away" | Scenario's | MEDIUM | scenario starten, F8 | eigen toestel weggehaald vóór "klaar" gezet | `bDone` eerst | run 2: "Stopped ... (its aircraft removed)", geen FAILED |
| 4 | Kruisingsscenario kruiste geen baan (D57 naar 18L) | Scenario 3 | HIGH | scenario 3 met de oude standaard | de route van D57 naar 18L, 24 en 36C kruist niks | scenario kiest zelf een baan die nu mag en een baan kruist (`PickCrossingRunway`); `ATC.Op info` en het Info-paneel tonen welke banen een route kruist | run 4: koos 36L ("24 no, 36L yes"), kruist 18C/36C |
| 5 | Kruisingsscenario stond 15 min bij de gate zonder melding | Scenario 3 / verkeer | HIGH | 36L kiezen terwijl op 18R geland wordt | 36L is dezelfde baan als 18R (andere kant op): terecht wachten. Plus de vertrekplanning hield het toestel stil vast | (a) auto-keuze slaat banen tegen de landingen over, (b) een operator-vertrek wacht niet meer op de planning (wel op echte conflicten), (c) na 2 min bij de gate komt een melding, na 6 min "mislukt" | run 4: pushback na 12 s |
| 6 | MAYDAY verscheen pas na ~8 min | Scenario 8 | HIGH | scenario 8 bij druk verkeer | spawn-rij is "wie eerst komt": achter de gewone landingen | noodgeval vooraan in de rij (`bPriority`); de afstand tot het vorige toestel blijft | run 5: in beeld na 0,5 s, geland na ~3 min |
| 7 | Te groot toestel op een stand: eerst het geparkeerde toestel weg, dan pas "past niet" | Scenario's | MEDIUM | scenario 1 met type A388 op D57 | spanwijdte pas na het leegmaken gecheckt | eerst checken (`GetLargestSpanOnStand`) | run 4: "A388 (80 m wing) does not fit on D57 (42 m)" |
| 8 | Sleep toonde "Taxi in" | Info-paneel | LOW | scenario 4 | fase-volgorde | eerst "Tow" | gebouwd, niet opnieuw in beeld gezien |
| 9 | Editor bleef op scenario 1 terwijl 4 liep | Paneel | LOW | F2, 4 | editor volgde alleen klikken | editor springt naar het lopende scenario | gebouwd, niet opnieuw in beeld gezien |
| 10 | "Peak: land 27" terwijl Peak 18R+18C is | Paneel | MEDIUM | Peak kiezen terwijl er nog naar 24/36L vertrokken wordt | landingen wisselen pas als de laatste vertrekker de andere kant op weg is (zo hoort het) | tekst zegt nu "landings move to 18R+18C once the departures the other way are off" | run 4: tekst te zien in de statusbalk |
| 11 | "Runway 18R open again" twee keer | Scenario 8 | LOW | noodlanding | twee meldingen voor één actie | één melding | gebouwd (run 5 stopte voor de baan weer open ging) |
| 12 | Verrekijkerbeeld kwartslag gedraaid en gespiegeld | VR-tools | MEDIUM | VR-tab, binoculars | draaiing van het beeldvlak | zelfde draaiing als de torenschermen | run 1b, `op_binoculars2.png`: tekst leesbaar |
| 13 | Maand-schuif toonde "b (Winter)" | Paneel | LOW | Weather-tab | `%b` werkt niet in `FDateTime::ToString` | eigen lijst met maandnamen | run 1b |
| 14 | Debug-tab liet elke gate zien | Paneel | LOW | F10 | hele `Describe()` getoond | alleen de eerste regel | run 1b |
| 15 | Baan zonder vertrekroute vanaf die stand: stil naar 24 | Scenario's | MEDIUM | scenario 7 met baan 18C | geen route-tag D57.Rwy18C | melding "no departure route from D57 to 18C, it goes by D57.Rwy24" | build |
| 16 | Weer en tijd veranderden alleen de cijfers, niet het beeld (status "22:30, Fog", beeld zonnig) | Weer / tijd | HIGH | map zonder scenario starten, CTRL+N of CTRL+3 | de map heeft eigen zon en lucht maar geen `EnvironmentRig`; die kwam alleen met een scenario | de eerste weer- of tijdwijziging van de operator zet een rig neer (`EnsureEnvironmentRig`) | run 5: `r5_night.png` donker met lampen, `r5_fog.png` wit |
| 17 | `atc.OperatorWindow 2` gaf geen eigen venster | Paneel / 2e monitor | MEDIUM | `-RenderOffscreen`, F1 | geen monitoren bekend, dus de lus vond niks | modus 2 opent altijd een eigen venster | run 5: "active window is the operator window", F3 uit dat venster kwam aan |
| 18 | Een scenario dat niet kan starten stopte eerst het lopende | Scenario's | MEDIUM | scenario loopt, dan A380 op D57 starten | stoppen kwam vóór de controle | stand en spanwijdte eerst checken | run 5: Taxi demo liep door |
| 19 | Noodgeval geweigerd: "no way to D57 from 18R" | Scenario 8 | HIGH | scenario 8 terwijl een vertrekker over het platform tegemoet komt | de gewone regel "dan een andere gate" gold ook voor de MAYDAY | lukt de stand niet, dan landt hij voor een vrije gate (met melding) | gebouwd; niet opnieuw nagespeeld (de situatie kwam niet terug) |
| 20 | Technical issue en taxi stop pakten hetzelfde toestel | Events | LOW | twee events snel na elkaar zonder doel | de keuze keek niet naar andere events | een toestel dat al door een event vastgehouden wordt telt niet mee | gebouwd; in run 5 taxiede er geen toestel voor de tweede |
| 21 | Meldingenbalk vol met "pushback waits" van gewoon verkeer | Paneel | MEDIUM | drukte Busy | elke notitie van de verkeersleider werd een waarschuwing | alleen voor scenario-toestellen en het geselecteerde toestel, dezelfde hooguit 1x per minuut | run 5: 13 in de log, 0 in het paneel |
| 22 | Wachten op tegemoetkomend verkeer stond niet in het paneel | Paneel | LOW | pushback die wacht op een toestel dat over het platform komt | alleen in de log | ook als notitie naar de operator | gebouwd |

## Grenzen die blijven (niet opgelost)

| Grens | Ernst | Waarom niet |
|---|---|---|
| Baanwissel (ook Peak) duurt tot de laatste vertrekker de andere kant op weg is: tot ~10 min (SIA791 taxiede 4,8 km naar 36L) | MEDIUM | zo werkt het echt; het paneel zegt het nu |
| Bij drukte "Busy" (110 geparkeerd, 60 landingen/uur) wachten pushbacks bij de pieren soms 20 spelminuten op elkaar | MEDIUM | bestaand grondverkeer, geen vastloper (lost vanzelf op); een betere platform-planning is een eigen project |
| Arrival, Emergency en Towing van/naar 18R en D57 duren 10+ minuten (lange taxi) | LOW | echte afstanden; Arrival kan op 27 of een stand dichterbij |
| Niet getest met een echte VR-bril, echte tweede monitor of echte gebruikers | - | niet beschikbaar hier |
| Framerate in VR bij Peak niet gemeten | - | alleen offscreen 1280x720; in het oude VR-rapport alleen `-emulatestereo` |
| Na de eerste weer- of tijdwijziging neemt de rig het licht over: "Clear" overdag ziet er grijzer uit dan de eigen lucht van de map (minder wolken) | LOW | zelfde rig als bij de scenario's; de lucht van de rig mooier maken is een eigen klus |
| Weer-screenshots in run 4 waren te vroeg (de overgang duurt 20 s) | - | in run 5 opnieuw gemaakt na 30+ s |

## 10 perspectieven (gespeelde rollen, geen echte mensen)

**Operator 1, beginner.** Tabs hebben duidelijke namen, de statusbalk zegt altijd welk scenario loopt en hoe ver. Verwarrend
was: editor op scenario 1 terwijl 4 liep (fix 9), "land 27" bij Peak (fix 10). Fouten herstellen: Stop, Stop+remove, Restart,
Defaults en "Reset all" bij de events. Sneltoetsen staan op de Save-tab, met dubbele toetsen erbij.

**Operator 2, ervaren.** Een scenario starten kan met F2 + cijfer zonder het paneel. Instellingen blijven per scenario bewaard
(en in de save). Veel toestellen: Info-tab met zoeken en 7 filters, opdrachten op het geselecteerde toestel. Wat mist: meerdere
toestellen tegelijk een opdracht geven.

**Operator 3, procedures.** Pushback gebruikt de eigen lijn van de stand en wacht op verkeer erachter (gezien: CAL690, NCA1302,
KLM226). Kruisen gebeurt bij een stopbalk met klaring (gezien: KLM996 bij 18L/36R). Sleep D57 naar KLM-hangar 14 kruist de
Aalsmeerbaan: klopt, die ligt tussen de terminal en Schiphol-Oost. Noodgeval: na de landing gaat de baan 3 min dicht voor
inspectie, toestellen op final gaan door (3 go-arounds gezien). Fout gevonden: kruisingsscenario zonder kruising (4).

**Operator 4, techniek.** Geen crash, geen C++-fouten in de logs. Paneel ververst 2x per seconde, niet elke frame. Opslaan en
laden: zie run 4. Scenario wisselen tijdens een lopend scenario stopt het oude netjes (run 3: 7 wissels).

**Operator 5, "maak het stuk".** Gedaan: herstart tijdens pushback (fout 3), A380 op een kleine stand (fout 7), baan dicht tijdens
verkeer (event RunwayClosure op 27), 8 events tegelijk, weer veranderen tijdens een landing (onweer), twee scenario's snel na
elkaar (7 dan 2). Uitkomsten: zie "Resultaten".

**Trainee 1, eerste keer VR.** Het paneel staat nooit in de VR-wereld (alleen op de monitor of het eigen venster). Verrekijker
6x zonder schudden (vast beeld, geen eigen beweging). Niet te beoordelen zonder bril: misselijkheid, echte ooghoogte.

**Trainee 2, leerling-verkeersleider.** Labels (callsign + type) en markeren helpen om toestellen te volgen. Scenario's tonen de
stappen ("Pushback requested", "Tug connecting", "Holding point 24"). Radio-log geeft de MAYDAY-oproep.

**Trainee 3, ervaren verkeersleider.** Wat opvalt: baanwissels duren lang (grens 1), en bij Busy staat het platform soms vol
(grens 2). Geen landingen op een bezette baan gezien; landingen op een dichte baan gaan door.

**Trainee 4, details.** Neuswiel op de stopstreep (eerder gebouwd), sleepwagen op het neuswiel. Niet nieuw gecontroleerd in deze
ronde: gebouwen, wegmarkeringen.

**Trainee 5, VR-prestaties.** Niet echt te meten zonder bril. Bij Busy: 150 vliegtuigen en ~585 voertuigen in de wereld; de
offscreen run liep ~4,6x versneld zonder problemen. Weer wisselen gaat geleidelijk (20 s), zonder toestellen te resetten.

## Resultaten
- Automatische tests: `ATCSim.Operator.*` 8 van 8, hele set `ATCSim.*` **54 van 54**, 0 fatal (na alle fixes).
- Live: 5 runs, geen crash, geen `Fatal` of `Ensure` in de logs. 22 fouten gevonden; 15 met een live hertest bevestigd, 7 alleen gebouwd (zie de tabel).
- Scenario's 1-8 elk gestart; 7 wissels achter elkaar zonder rommel (oude toestellen weg, geen dubbele).
- 8 events tegelijk aan, daarna "Reset all": baan 27 weer open, 0 wegblokkades, taxibaan A weer vrij.
- Opslaan "T1", lijst "Quick, T1", laden + starten: weer, tijd en scenario terug.
- Pushback-veiligheid: AAL1076 geweigerd omdat een A359 in het veegbereik stond ("3 m to spare").
- Niet getest: echte VR-bril, echte tweede monitor, echte gebruikers, framerate in VR.
