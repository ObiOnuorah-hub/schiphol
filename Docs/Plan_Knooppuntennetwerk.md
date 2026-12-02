# Stappenplan: taxiën over een knooppuntennetwerk

1 december 2026. Doel: vliegtuigen rekenen hun route zelf uit over knooppunten. Ze rijden over een tijdelijke gladde spline, die na afloop weer
weg is. Dit komt in de plaats van de vaste spline per gate.

![Voorbeeld](Knooppunten_voorbeeld.png)

**Links, nu.** In dit stuk van Schiphol (C-pier tot baan 24) liggen 90 vaste routes. Elke gate heeft zijn eigen splines naar elke baan en
van elke afrit. Ze liggen dubbel over dezelfde taxibanen.

**Rechts, nieuw.** Een netwerk van knooppunten (wit) met verbindingen (grijs) over de gele lijnen. Wil C9 naar baan 24, dan rekent het spel
de weg uit: 20 knooppunten (oranje). Over die knooppunten maakt het een gladde spline (groen) die in de bochten de gele lijn volgt. Is hij
bij de baan, dan gaat de spline weg.

(Het plaatje komt van echte kaartdata. Het netwerk rechts is hier uit de bestaande routes gehaald; sinds stap 1 komt het uit de gele lijnen zelf: `Saved/ATC/Lines/taxigraph.png`.)

## Wat er al is

- Een netwerk van ongeveer 259.000 punten op de gele lijnen (`ATCMapSurvey::FNetwork`), met A* over de middenlijnen. Regels:
  - geen knik groter dan 130 graden;
  - rechts houden op dubbele taxibanen;
  - nooit door een parkeerplek.
- Dat netwerk bestaat nu alleen in de editor. Het spel krijgt alleen de vaste routes die er een keer mee gemaakt zijn (ongeveer 140).
- Het verkeer reserveert stukken taxibaan, met wachtrijen, oversteken, deadlock-oplossing en afritkeuze. Dat werkt op de vaste routes.

## Stappen

| Stap | Wat | Klaar als |
|---|---|---|
| 0 | Lopend werk afmaken: snel uitrollen, afrit aan het einde van de baan, KLM 100 jaar | Proefrit van 40 min zonder extra doorstarts. **Klaar** (1-12): 16 landingen, 1 doorstart, 2 keer doorgerold naar het baaneinde, 0 botsingen |
| 1 | **Netwerk bakken.** In de editor wordt het lijnennetwerk één klein netwerk voor het spel: knooppunten op kruisingen, bochten en stoplijnen, verbindingen als lijnstukken over de gele lijn. Per knooppunt of verbinding: plek, buren, naam van de taxibaan (OSM), breedte en grootste toestel, soort (taxibaan, platform, afrit, holding point, baan, lead-in), eenrichting, welke baan of gate. Opslaan als data-asset (`UTaxiGraphData`), commando `ATC.BakeTaxiGraph` met een plaatje | Netwerk van enkele duizenden knooppunten; plaatje klopt met de gele lijnen. **Klaar** (1-12): 7347 knooppunten, 11470 verbindingen (263 km), 102 holding points, 183 opstelplaatsen (alle 33 gates), 6 banen met 71 afritbochten; 99,7 % van de vaste routes ligt binnen 2 m van het net. `node Tools/Lines/bake.js png` + `ATC.BakeTaxiGraph` -> `DA_TaxiGraph_EHAM` |
| 2 | **Routeplanner in het spel.** A* over het gebakken netwerk, met de regels van nu (knik, rechts houden, parkeerplekken, grootte van het toestel, actieve banen). Uitkomst: lijst knooppunten | Voor alle gates dezelfde routes als de vaste, binnen een paar meter. **Werkt** (1-12): alle 283 routes gepland (`ATC.PlanRoutes`); 134 liggen voor 80-100 % binnen 3 m van de vaste. Van de andere 149 rijdt de vaste route in 123 gevallen tegen rechts houden in (op de ring A/B); samen 108 km tegen de richting in tegen 16 km bij de planner. De overige 26 nemen een kortere weg (bijv. via N9 of A8). Totaal 813 km gepland tegen 842 km vast |
| 3 | **Tijdelijke spline.** Uit de knooppunten een gladde spline op de middenlijn (bochten met hun echte straal), gemaakt bij de klaring en weg na afloop. De reserveringen leren nieuwe routes kennen terwijl het spel loopt | Een vliegtuig rijdt van gate naar baan over een spline die er net nog niet was. **Werkt** (2-12): met `ATC.PlanTaxi next 6` kregen 6 vertrekken bij de pushback een nieuwe route (1,2 tot 7,5 km, gemaakt in 4-15 ms), met het holding point en baanoversteken als stop. EZY1630, VLG928 en KLM413 reden ermee naar baan 24 en stegen op. 0 botsingen, 0 deadlocks; de ene doorstart komt ook zonder geplande routes. Het netwerk leert een route in 13-80 ms en vergeet hem in 7-15 ms. Dat komt door de 316 vaste routes die over elkaar liggen (in de tests 1-3 ms). Lange routes geven dus nog een kleine hapering, die weg is als het netwerk alleen routes in gebruik kent (stap 4) of de vaste routes weg zijn (stap 7). `ATC.NetworkCheck`: gelijk aan een volledige build, op 1 punt na waar de build grover kijkt |
| 4 | **In het verkeer.** Vertrek (gate naar baan) en aankomst (afrit naar gate) via de planner. De vaste routes blijven als reserve (`atc.DynamicRoutes 0/1`) | Proefritten gelijk aan nu: 0 botsingen, 0 deadlocks, niet meer doorstarts. **Werkt** (2-12): met `atc.DynamicRoutes 1` krijgt elk vertrek bij de pushback een geplande route. Een aankomst houdt uitrol, afrit en het laatste stuk naar de gate van de vaste route, en rijdt daartussen over het netwerk. Is die weg gelijk aan de vaste, dan blijft de vaste. Rit van 40 min: 17 landingen, 11 starts, 0 doorstarts, 0 botsingen, 0 deadlocks; 19 vertrekken en 8 aankomsten over een geplande route (GTI1103 naar S90: 4,1 km in plaats van 5,5 km). Dezelfde rit met de vaste routes: 16 landingen, 14 starts, 2 doorstarts, 0 botsingen, 0 deadlocks. Minder starts naar 36L (3 tegen 6): die rij wachtte op een aankomst. Het netwerk leert een route in stukjes van hoogstens 1,5 ms per frame (`atc.NetworkAddMs`). Een route plannen kost 3-20 ms, bij B36 en P5 89 ms (een bocht die te krap blijft). Standaard nog 0 |
| 5 | **Omrijden.** Taxibaan bezet, oversteek dicht, pushback in de weg: een nieuwe route vanaf het volgende knooppunt. Naadloos: plek, richting, snelheid en stuur lopen door | Je ziet niet dat er een nieuw stuk route komt |
| 6 | **Kruispuntkeuze.** Bij elk knooppunt kijkt het vliegtuig of de rest van zijn route nog de beste is (verkeer, drukte, grootte) | Minder wachten bij drukte |
| 7 | **Opruimen.** Vaste routes weg uit de map (kleiner en sneller laden), tests aangepast, losse versie (.exe) opnieuw | Alle tests slagen; map kleiner |

## Wat het oplevert

- Elke gate kan naar elke baan, ook bij een andere windrichting, zonder dat er routes gemaakt moeten worden (nu: `ATC.AddRunwayRoutes`).
- Omrijden als er iets in de weg staat in plaats van wachten.
- De map wordt kleiner (een routepunt kost nu ongeveer 3 KB). Veel sneller wordt het spel niet: de splines kosten nu bijna geen frametijd.

## Risico

Het hele verkeer (reserveringen, tests, de 0 deadlocks) hangt nu aan de vaste routes. Daarom per stap testen. De vaste routes blijven
bestaan tot stap 7, zodat terug kan.
