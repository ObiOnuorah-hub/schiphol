# Hulpscripts (Git Bash)

Scripts om te bouwen, te testen en live runs te doen zonder de editor open te hebben. Ze werken vanuit elke map: het projectpad
komt uit waar het script staat. Unreal staat standaard in `D:/UE_5.6`; staat hij ergens anders, zet dan eerst `UE_ROOT`:

    export UE_ROOT="E:/UE_5.6"

**Let op:** sluit de Unreal-editor voor `build.sh`. Draai een run die assets schrijft (`editor_run.sh`, de imports) alleen, niet naast
een andere Unreal. De scripts stoppen alleen hun eigen Unreal (op de `-log`-naam), nooit een ander venster.

| Script | Wat het doet | Voorbeeld |
|---|---|---|
| `build.sh` | Bouwt de editor (Development) | `bash Tools/Scripts/build.sh` |
| `tests.sh <log> [tests]` | Draait de tests zonder scherm, print "success X of Y" | `bash Tools/Scripts/tests.sh tests ATCSim` |
| `game_run.sh <log> "<cmds>" <klaar> [max s]` | Speelt EHAM offscreen (1280x720) met console-commando's, komma's ertussen | `bash Tools/Scripts/game_run.sh run1 "slomo 4,ATC.After 60 ATC.Shot test,ATC.After 70 quit" LogExit` |
| `editor_run.sh <log> "<cmds>" <klaar> [max s]` | De editor met EHAM open, voor commando's die assets aanpassen | `bash Tools/Scripts/editor_run.sh fleet "ATC.SetupFleet" "assets saved"` |
| `ga_import.sh <log> "<types>"` | Importeert GA-modellen uit `Art/GA` | `bash Tools/Scripts/ga_import.sh ga "SR22 P28A"` |
| `veh_import.sh <log> "<namen>"` | Importeert voertuigen uit `Art/Voertuigen` | `bash Tools/Scripts/veh_import.sh veh "TankwagenGAJet"` |

Logs: `Saved/Logs/<log>.log`. Screenshots van `ATC.Shot <naam>`: `Saved/Screenshots/ATC/<naam>.png`. Handig in een run:
`ATC.After <s> <commando>` (na zoveel game-seconden), `slomo 4` (4x sneller), `r.MotionBlurQuality 0` (scherpe plaatjes).
