# Operator-systeem: wat te checken bij de overstap naar UE 5.9

Gebouwd en getest op **UE 5.6** (22-12-2026). UE 5.9 is hier niet getest. Dit is een lijst van de plekken die het meest
kans hebben om te breken, met waar ze zitten. Geen beloftes over wat Epic verandert: na de overstap gewoon bouwen,
`ATCSim.Operator` draaien en de live-test hieronder doen.

## Eerst
- **Include order.** De build zegt nu al: `[Upgrade] ... set this to 'EngineIncludeOrderVersion.Latest'`. Oude include-orders
  verdwijnen na een paar versies. Zet in `Source/*.Target.cs` `IncludeOrderVersion = EngineIncludeOrderVersion.Latest;` en bouw.
- **Module.** `ATCOperator` staat in `ATCSim.uplugin` (Runtime, vóór `ATCSimEditor`). Afhankelijkheden in
  `Source/ATCOperator/ATCOperator.Build.cs`: EnhancedInput, UMG, Slate, SlateCore, ApplicationCore, HeadMountedDisplay.

## Enhanced Input (toetsen)
| Wat | Waar | Waarom gevoelig |
|---|---|---|
| CTRL/ALT-combinaties met `UInputTriggerChordAction` | `OperatorSubsystem.cpp` `SetupInput` | De engine zet zelf "chord blockers" op lagere mappings met dezelfde toets (`InjectChordBlockers`). Dat blokkeert maar één frame. Daarom hebben de camera-cijfers (GMI) een `Pressed`-trigger (`GMICameraSubsystem.cpp` `SetupInput`). Verandert dat gedrag, test dan CTRL+4: mag **geen** "GMI: preset 4" in de log geven. |
| `Instance.GetSourceAction()` geeft `TObjectPtr<const UInputAction>` | `HandleInput`, `HandleScenarioDigit` | Het type kan weer veranderen (nu `.Get()` + `const_cast`). |
| `bTriggerWhenPaused` op elke actie | `SetupInput` | Nodig om F7 (pauze) ook tijdens pauze te laten werken. |
| `FInputKeyEventArgs::CreateSimulated(Key, Event, Amount, NumSamples, DeviceId, bIsTouch, Viewport)` | `FOperatorKeyForwarder` (eigen venster) en `ATC.Key` | Deze handtekening is in 5.x al eens veranderd. |
| `UGameViewportClient::InputKey/InputAxis(const FInputKeyEventArgs&)` | idem | idem |

## Paneel en tweede scherm
- **UMG met Slate erin.** `UOperatorPanel::Initialize` maakt de WidgetTree-root zelf (een native widget zonder Blueprint).
  Werkt dat niet meer, dan is het paneel leeg: maak dan een Blueprint-subclass met de host als root.
- **Eigen venster.** `SWindow` + `FSlateApplication::AddWindow`, scherm-keuze met `FDisplayMetrics::MonitorInfo`
  (`ShowPanel`). Toetsen uit dat venster gaan via een `IInputProcessor` naar het spel. Test met `atc.OperatorWindow 2`.
- **Geluid als het paneelvenster de focus heeft:** `[Audio] UnfocusedVolumeMultiplier=1.0` in `DefaultEngine.ini`.
- **F-toetsen vrij:** de engine-debugtoetsen (F1 wireframe, F2 unlit ...) staan uit in `DefaultInput.ini`
  (`-DebugExecBindings=...`). Komen er in 5.9 nieuwe debugtoetsen bij in `BaseInput.ini`, haal die er ook uit.
- `FSlateApplication::TakeScreenshot` (voor `ATC.Op shot`) en `FImageUtils::PNGCompressImageArray` (`TArray64`).

## Overig
- **Pauze:** `UGameplayStatics::SetGamePaused` + `UATCSimClockSubsystem::SetPaused`. Wereld-timers staan dan stil.
  Daarom gebruikt `ATC.Op later` de `FTSTicker` (echte tijd).
- **VR-hulpmiddelen:** `USceneCaptureComponent2D` (verrekijker, `bCaptureEveryFrame`), `UTextRenderComponent` (labels),
  `GEngine->XRSystem->ResetOrientationAndPosition` (reset). OpenXR kan dat laatste anders gaan doen: test "Reset view" met een headset.
- **Opslaan:** `UOperatorSaveGame` heeft `Version` (nu 1). Verander je een veld van betekenis: `CurrentVersion` +1 en oude
  bestanden bijwerken in `Upgrade`. Nieuwere bestanden worden geweigerd (test `ATCSim.Operator.SaveVersion`).
- **Instellingen:** `UATCOperatorSettings` (Project Settings > Plugins > ATC Operator, `DefaultGame.ini`). Lege toetslijst = de
  standaardtoetsen.

## Na de overstap testen
1. `Tools/Scripts/build.sh` en `Tools/Scripts/tests.sh na59 ATCSim` (alles groen).
2. `Tools/Scripts/game_run.sh` met de stappen uit `Docs/Operator_QA.md` (paneel, CTRL+4 zonder camera-preset, F2 + cijfer,
   pauze/hervat, verrekijker-plaatje rechtop, opslaan/laden).
3. Met headset: verrekijker, labels, hoogte, reset. Paneel op het tweede scherm, VR op het eerste.
