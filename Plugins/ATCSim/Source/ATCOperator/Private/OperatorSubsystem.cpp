#include "OperatorSubsystem.h"
#include "OperatorPanel.h"
#include "OperatorSaveGame.h"
#include "OperatorSettings.h"
#include "PerfMonitor.h"
#include "ATCUnits.h"
#include "ATCSimClockSubsystem.h"
#include "ATCAircraft.h"
#include "AircraftIdentityComponent.h"
#include "AircraftTypeData.h"
#include "AirportData.h"
#include "CameraPigeon.h"
#include "FormationFlyby.h"
#include "GroundServiceSubsystem.h"
#include "PlatformBusSubsystem.h"
#include "RoadTrafficSubsystem.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TowerStripPanel.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "WeatherSubsystem.h"
#include "LightingRigComponent.h"
#include "TimeOfDaySubsystem.h"
#include "EnhancedInputComponent.h"
#include "EnhancedInputSubsystems.h"
#include "InputAction.h"
#include "InputMappingContext.h"
#include "InputTriggers.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Framework/Application/IInputProcessor.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/Paths.h"
#include "Slate/SceneViewport.h"
#include "TimerManager.h"
#include "Widgets/SWindow.h"

static TAutoConsoleVariable<int32> CVarOperatorWindow(TEXT("atc.OperatorWindow"), 1,
	TEXT("The operator panel: 1 (default) in a window of its own on a second monitor when there is one, else over the game view; 0 always over the game view; 2 always in a window of its own (also on one monitor, to test)"));

/**
 * With the panel in a window of its own that has the keyboard (the operator clicked in it), the keys and the controllers go
 * on to the game as if its window had them: the operator's F-keys, and the trainee's VR controllers (their buttons reach
 * Slate as key events of the focused window). Not while text is typed in the panel.
 */
namespace
{
	/**
	 * Simulate in the editor (22-12-2026): there is a player controller, but the editor's viewport shows no game widgets
	 * (SLevelViewport sets no game layer for Simulate) and takes the keys itself.
	 */
	bool IsSimulateInEditor(UWorld* World)
	{
		UGameViewportClient* Client = World && World->IsPlayInEditor() ? World->GetGameViewport() : nullptr;
		const FSceneViewport* Viewport = Client ? Client->GetGameViewport() : nullptr;
		return Viewport && Viewport->GetPlayInEditorIsSimulate();
	}
}

class FOperatorKeyForwarder : public IInputProcessor
{
public:
	TWeakPtr<SWindow> Window;
	TWeakObjectPtr<UOperatorSubsystem> Operator;

	virtual void Tick(const float DeltaTime, FSlateApplication& SlateApp, TSharedRef<ICursor> Cursor) override {}

	virtual bool HandleKeyDownEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		// Simulate in the editor (no player): the operator's keys straight to it, while its window is the active one
		if (UOperatorSubsystem* Sub = Operator.Get(); Sub && Sub->IsWithoutPlayer())
		{
			const TSharedPtr<SWindow> Own = Window.Pin();
			return Own.IsValid() && SlateApp.GetActiveTopLevelWindow() == Own && !ATCOperator::IsTextInputFocused() && !InKeyEvent.IsRepeat()
				&& Sub->HandleKeyWithoutPlayer(InKeyEvent.GetKey(), InKeyEvent.GetModifierKeys());
		}
		if (!ShouldForward(SlateApp))
		{
			return false;
		}
		if (!InKeyEvent.IsRepeat())
		{
			Forward(InKeyEvent.GetKey(), IE_Pressed, 1.f, InKeyEvent.GetInputDeviceId());
		}
		return true;
	}

	virtual bool HandleKeyUpEvent(FSlateApplication& SlateApp, const FKeyEvent& InKeyEvent) override
	{
		if (!ShouldForward(SlateApp))
		{
			return false;
		}
		Forward(InKeyEvent.GetKey(), IE_Released, 0.f, InKeyEvent.GetInputDeviceId());
		return true;
	}

	virtual bool HandleAnalogInputEvent(FSlateApplication& SlateApp, const FAnalogInputEvent& InAnalogInputEvent) override
	{
		if (!ShouldForward(SlateApp))
		{
			return false;
		}
		Forward(InAnalogInputEvent.GetKey(), IE_Axis, InAnalogInputEvent.GetAnalogValue(), InAnalogInputEvent.GetInputDeviceId());
		return true;
	}

	virtual const TCHAR* GetDebugName() const override { return TEXT("ATCOperatorKeyForwarder"); }

private:
	bool ShouldForward(FSlateApplication& SlateApp) const
	{
		const TSharedPtr<SWindow> Own = Window.Pin();
		const UOperatorSubsystem* Sub = Operator.Get();
		return Own.IsValid() && GEngine && GEngine->GameViewport && SlateApp.GetActiveTopLevelWindow() == Own && !ATCOperator::IsTextInputFocused()
			&& !(Sub && Sub->IsWithoutPlayer());
	}

	static void Forward(const FKey& Key, EInputEvent Event, float Amount, FInputDeviceId Device)
	{
		UGameViewportClient* Client = GEngine ? GEngine->GameViewport : nullptr;
		FViewport* Viewport = Client ? Client->Viewport : nullptr;
		if (!Viewport)
		{
			return;
		}
		const FInputKeyEventArgs Args = FInputKeyEventArgs::CreateSimulated(Key, Event, Amount, Event == IE_Axis ? 1 : -1, Device, false, Viewport);
		if (Event == IE_Axis)
		{
			Client->InputAxis(Args);
		}
		else
		{
			Client->InputKey(Args);
		}
	}
};

bool UOperatorSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UOperatorSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UATCOperatorSettings* Settings = GetDefault<UATCOperatorSettings>();
	// Only in a session on an airport (not in the menu map or the tests)
	if (!Settings->bEnabled || !UAirportData::FindForWorld(&InWorld))
	{
		return;
	}
	Random.Initialize(int32(FPlatformTime::Cycles() & 0x7fffffff));
	for (int32 Index = 1; Index <= 8; ++Index)
	{
		Configs.Add(EOperatorScenario(Index), ATCOperator::DefaultScenario(EOperatorScenario(Index)));
	}
	SetMode(Settings->StartMode);
	// The weather and time as the session starts
	if (const UWeatherSubsystem* WeatherSystem = InWorld.GetSubsystem<UWeatherSubsystem>())
	{
		const FWeatherState State = WeatherSystem->GetCurrentWeather();
		Weather.Preset = State.Precipitation == EPrecipitationType::Snow ? EOperatorWeather::Snow : State.Precipitation == EPrecipitationType::Rain ? EOperatorWeather::Rain
			: State.VisibilityM < 1000.f ? EOperatorWeather::Fog : State.CloudCoverage > 0.9f ? EOperatorWeather::Overcast : EOperatorWeather::Clear;
		Weather.VisibilityM = State.VisibilityM;
		Weather.Clouds = State.CloudCoverage;
		Weather.Precipitation = State.PrecipitationRate;
		Weather.WindFromDeg = State.WindDirectionDeg;
		Weather.WindKt = State.WindSpeedKt;
	}
	if (const UATCSimClockSubsystem* Clock = InWorld.GetSubsystem<UATCSimClockSubsystem>())
	{
		const FDateTime UTC = Clock->GetSimTimeUTC();
		const FDateTime Local = UTC + FTimespan::FromHours(ATCOperator::LocalOffsetHours(UTC));
		Weather.LocalHour = Local.GetHour() + Local.GetMinute() / 60.f;
		Weather.Month = Local.GetMonth();
		// The month's mean temperature at De Bilt (the scenery has none; for the status line)
		const float MonthMean[12] = { 3.f, 4.f, 7.f, 10.f, 14.f, 17.f, 19.f, 19.f, 16.f, 12.f, 7.f, 4.f };
		Weather.TemperatureC = MonthMean[FMath::Clamp(Weather.Month, 1, 12) - 1];
	}
	if (UTrafficSubsystem* Traffic = InWorld.GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->OnAircraftEvent.AddUniqueDynamic(this, &UOperatorSubsystem::HandleAircraftEvent);
	}
	// The player controller and the traffic director come a moment after the start
	InWorld.GetTimerManager().SetTimer(SetupTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { SetupPlayer(); }), 0.5f, true, 0.2f);
	InWorld.GetTimerManager().SetTimer(RefreshTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		if (bPanelShown || Active != EOperatorScenario::None)
		{
			Refresh();
		}
	}), FMath::Max(Settings->RefreshSeconds, 0.1f), true);
	UE_LOG(LogATC, Display, TEXT("Operator: ready (F1 panel, mode %s, panel %s)"), Mode == EOperatorMode::Training ? TEXT("Training") : TEXT("Free"),
		CVarOperatorWindow.GetValueOnGameThread() == 0 ? TEXT("over the game view") : TEXT("in its own window on a second monitor when there is one"));
}

void UOperatorSubsystem::Deinitialize()
{
	bShuttingDown = true;
	FTSTicker::GetCoreTicker().RemoveTicker(MenuCloseTicker);
	MenuCloseTicker.Reset();
	CloseOwnWindow();
	if (Panel)
	{
		Panel->RemoveFromParent();
		Panel = nullptr;
	}
	if (ATrafficDirector* Director = FindDirector())
	{
		Director->OnNote.Remove(NoteHandle);
	}
	ResetEvents();
	if (UWorld* World = GetWorld())
	{
		if (bPaused)
		{
			UGameplayStatics::SetGamePaused(World, false);
		}
		World->GetTimerManager().ClearAllTimersForObject(this);
	}
	// Leave the console variable as the next session expects it
	if (IConsoleVariable* Eggs = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.EasterEggs")))
	{
		Eggs->Set(1, ECVF_SetByCode);
	}
	ATCTaxiPlanner::AvoidedTaxiways().Reset();
	Super::Deinitialize();
}

void UOperatorSubsystem::SetupPlayer()
{
	UWorld* World = GetWorld();
	APlayerController* PC = World ? World->GetFirstPlayerController() : nullptr;
	if (!PC || !PC->GetLocalPlayer())
	{
		// Simulate in the editor: a play-in-editor world without a player. After 2 s the panel in a window of its own
		// without one; the check goes on (every 0.5 s), for a player that comes later (possessed)
		if (World && World->WorldType == EWorldType::PIE && !Panel && ++SetupTries >= 4)
		{
			SetupWithoutPlayer();
		}
		return;
	}
	World->GetTimerManager().ClearTimer(SetupTimer);
	Controller = PC;
	if (bWithoutPlayer)
	{
		// A player came after all: its keys too, the panel stays where it is
		bWithoutPlayer = false;
		SetupInput(PC);
		UpdateInputMode();
		Message(TEXT("A player came: the operator keys work through it now"));
		return;
	}
	// Where the trainee stands once the session has settled (the tower placement is done a few seconds after the start)
	World->GetTimerManager().SetTimer(HomeTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
	{
		if (const APawn* Pawn = Controller.IsValid() ? Controller->GetPawn() : nullptr)
		{
			HomeTransform = Pawn->GetActorTransform();
			bHomeSet = true;
		}
	}), 8.f, false);
	SetupInput(PC);
	SetupPanel(PC);
	if (ATrafficDirector* Director = FindDirector())
	{
		NoteHandle = Director->OnNote.AddUObject(this, &UOperatorSubsystem::HandleDirectorNote);
	}
	const TArray<FString> Conflicts = GetKeyConflicts();
	for (const FString& Line : Conflicts)
	{
		Message(TEXT("Key conflict: ") + Line, true);
	}
	Message(FString::Printf(TEXT("Operator ready, %s mode. F1: panel"), Mode == EOperatorMode::Training ? TEXT("Training") : TEXT("Free")));
	// Simulate in the editor: no game widgets in its viewport and no keys for the player there. The panel at once in a window
	// of its own, the operator keys in that window
	if (IsSimulateInEditor(World))
	{
		bWithoutPlayer = true;
		UE_LOG(LogATC, Display, TEXT("Operator: Simulate in the editor: the panel in a window of its own, its keys work while that window is active"));
		Message(TEXT("Simulate: the operator panel in its own window. The keys work while that window is active (ATC.Op panel opens it again)"));
		ShowPanel(true, 0);
	}
}

void UOperatorSubsystem::SetupWithoutPlayer()
{
	UWorld* World = GetWorld();
	if (!World || Panel || !FSlateApplication::IsInitialized())
	{
		return;
	}
	Panel = CreateWidget<UOperatorPanel>(World, UOperatorPanel::StaticClass(), TEXT("OperatorPanel"));
	if (!Panel)
	{
		return;
	}
	bWithoutPlayer = true;
	Panel->SetOperator(this);
	if (ATrafficDirector* Director = FindDirector())
	{
		NoteHandle = Director->OnNote.AddUObject(this, &UOperatorSubsystem::HandleDirectorNote);
	}
	UE_LOG(LogATC, Display, TEXT("Operator: no player in this world (Simulate in the editor): the panel in a window of its own, its keys work while that window is active"));
	Message(TEXT("Simulate: the operator panel in its own window. The keys work while that window is active (ATC.Op panel opens it again)"));
	ShowPanel(true, 0);
}

bool UOperatorSubsystem::HandleKeyWithoutPlayer(const FKey& Key, const FModifierKeysState& Modifiers)
{
	if (bScenarioMenu)
	{
		const FKey Digits[8] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight };
		const FKey Pad[8] = { EKeys::NumPadOne, EKeys::NumPadTwo, EKeys::NumPadThree, EKeys::NumPadFour, EKeys::NumPadFive, EKeys::NumPadSix, EKeys::NumPadSeven, EKeys::NumPadEight };
		for (int32 Index = 0; Index < 8; ++Index)
		{
			if (Key == Digits[Index] || Key == Pad[Index])
			{
				SetScenarioMenu(false);
				FString Why;
				if (!StartScenario(EOperatorScenario(Index + 1), &Why))
				{
					Message(FString::Printf(TEXT("%s: not started, %s"), ATCOperator::ScenarioName(EOperatorScenario(Index + 1)), *Why), true);
				}
				return true;
			}
		}
	}
	for (const FOperatorKeyBinding& Binding : GetBindings())
	{
		if (Binding.Key == Key && Binding.Action != EOperatorAction::Count && Binding.bCtrl == Modifiers.IsControlDown() && Binding.bAlt == Modifiers.IsAltDown()
			&& Binding.bShift == Modifiers.IsShiftDown())
		{
			HandleAction(Binding.Action);
			return true;
		}
	}
	return false;
}

void UOperatorSubsystem::SetupInput(APlayerController* PC)
{
	const ULocalPlayer* LocalPlayer = PC ? PC->GetLocalPlayer() : nullptr;
	UEnhancedInputLocalPlayerSubsystem* Input = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (!Input)
	{
		UE_LOG(LogATC, Warning, TEXT("Operator: no Enhanced Input on the local player, the operator keys do not work (the panel does)"));
		return;
	}
	auto MakeAction = [this](const FString& Name, bool bConsume)
	{
		UInputAction* Action = NewObject<UInputAction>(this, *Name);
		Action->ValueType = EInputActionValueType::Boolean;
		Action->bConsumeInput = bConsume;
		// Pause and the panel keys also while the game stands still
		Action->bTriggerWhenPaused = true;
		return Action;
	};
	UInputAction* Ctrl = MakeAction(TEXT("IA_Op_Ctrl"), false);
	UInputAction* Alt = MakeAction(TEXT("IA_Op_Alt"), false);
	UInputAction* Shift = MakeAction(TEXT("IA_Op_Shift"), false);
	KeyContext = NewObject<UInputMappingContext>(this, TEXT("IMC_Operator"));
	MenuContext = NewObject<UInputMappingContext>(this, TEXT("IMC_OperatorScenarioMenu"));
	// The modifiers first in each context: a chord's action has to be evaluated before the mappings it blocks
	for (UInputMappingContext* Context : { MenuContext.Get(), KeyContext.Get() })
	{
		Context->MapKey(Ctrl, EKeys::LeftControl);
		Context->MapKey(Ctrl, EKeys::RightControl);
		Context->MapKey(Alt, EKeys::LeftAlt);
		Context->MapKey(Alt, EKeys::RightAlt);
		Context->MapKey(Shift, EKeys::LeftShift);
		Context->MapKey(Shift, EKeys::RightShift);
	}
	auto Map = [Ctrl, Alt, Shift](UInputMappingContext* Context, UInputAction* Action, const FOperatorKeyBinding& Binding)
	{
		FEnhancedActionKeyMapping& Mapping = Context->MapKey(Action, Binding.Key);
		Mapping.Triggers.Add(NewObject<UInputTriggerPressed>(Context));
		for (const TPair<bool, UInputAction*>& Modifier : { TPair<bool, UInputAction*>(Binding.bCtrl, Ctrl), TPair<bool, UInputAction*>(Binding.bAlt, Alt), TPair<bool, UInputAction*>(Binding.bShift, Shift) })
		{
			if (Modifier.Key)
			{
				UInputTriggerChordAction* Chord = NewObject<UInputTriggerChordAction>(Context);
				Chord->ChordAction = Modifier.Value;
				Mapping.Triggers.Add(Chord);
			}
		}
	};
	KeyActions.Reset();
	for (const FOperatorKeyBinding& Binding : GetBindings())
	{
		if (!Binding.Key.IsValid() || Binding.Action == EOperatorAction::Count)
		{
			continue;
		}
		const bool bChord = Binding.bCtrl || Binding.bAlt || Binding.bShift;
		UInputAction* Action = MakeAction(FString::Printf(TEXT("IA_Op_%s"), *StaticEnum<EOperatorAction>()->GetNameStringByValue(int64(Binding.Action))), !bChord);
		KeyActions.Add(Action, Binding.Action);
		Map(KeyContext, Action, Binding);
		// The chorded ones also in the scenario menu: it takes the digits (CTRL+1 stays the weather there), and coming before
		// the menu's digits they get the engine's chord blockers (1 with CTRL held is not scenario 1)
		if (bChord)
		{
			Map(MenuContext, Action, Binding);
		}
	}
	// 1 to 8 in the scenario menu (also on the numeric keypad); they take the digits from the GMI camera presets meanwhile
	const FKey Digits[8] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight };
	const FKey Pad[8] = { EKeys::NumPadOne, EKeys::NumPadTwo, EKeys::NumPadThree, EKeys::NumPadFour, EKeys::NumPadFive, EKeys::NumPadSix, EKeys::NumPadSeven, EKeys::NumPadEight };
	DigitActions.Reset();
	for (int32 Index = 0; Index < 8; ++Index)
	{
		UInputAction* Action = MakeAction(FString::Printf(TEXT("IA_Op_Scenario%d"), Index + 1), true);
		DigitActions.Add(Action);
		for (const FKey& Key : { Digits[Index], Pad[Index] })
		{
			FEnhancedActionKeyMapping& Mapping = MenuContext->MapKey(Action, Key);
			Mapping.Triggers.Add(NewObject<UInputTriggerPressed>(MenuContext));
		}
	}
	// Above the project's and the GMI's mappings (1)
	Input->AddMappingContext(KeyContext, 10);
	InputComponent = NewObject<UEnhancedInputComponent>(PC, TEXT("OperatorInput"));
	for (const TPair<TObjectPtr<UInputAction>, EOperatorAction>& Pair : KeyActions)
	{
		InputComponent->BindAction(Pair.Key.Get(), ETriggerEvent::Triggered, this, &UOperatorSubsystem::HandleInput);
	}
	for (UInputAction* Action : DigitActions)
	{
		InputComponent->BindAction(Action, ETriggerEvent::Triggered, this, &UOperatorSubsystem::HandleScenarioDigit);
	}
	PC->PushInputComponent(InputComponent);
	UE_LOG(LogATC, Display, TEXT("Operator: %d keys mapped (Enhanced Input, priority 10; the scenario menu's 1-8 at 20)"), KeyActions.Num());
}

void UOperatorSubsystem::HandleInput(const FInputActionInstance& Instance)
{
	const EOperatorAction* Action = KeyActions.Find(const_cast<UInputAction*>(Instance.GetSourceAction().Get()));
	if (Action)
	{
		HandleAction(*Action);
	}
}

void UOperatorSubsystem::HandleScenarioDigit(const FInputActionInstance& Instance)
{
	const int32 Index = DigitActions.IndexOfByKey(const_cast<UInputAction*>(Instance.GetSourceAction().Get()));
	if (Index == INDEX_NONE || !bScenarioMenu || ATCOperator::IsTextInputFocused())
	{
		return;
	}
	SetScenarioMenu(false);
	FString Why;
	if (!StartScenario(EOperatorScenario(Index + 1), &Why))
	{
		Message(FString::Printf(TEXT("%s: not started, %s"), ATCOperator::ScenarioName(EOperatorScenario(Index + 1)), *Why), true);
	}
}

void UOperatorSubsystem::SetScenarioMenu(bool bOpen)
{
	if (bScenarioMenu == bOpen)
	{
		return;
	}
	bScenarioMenu = bOpen;
	const ULocalPlayer* LocalPlayer = Controller.IsValid() ? Controller->GetLocalPlayer() : nullptr;
	UEnhancedInputLocalPlayerSubsystem* Input = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (bOpen && Input && MenuContext)
	{
		FTSTicker::GetCoreTicker().RemoveTicker(MenuCloseTicker);
		MenuCloseTicker.Reset();
		Input->AddMappingContext(MenuContext, 20);
	}
	else if (!bOpen)
	{
		RemoveMenuWhenReleased();
	}
	Refresh();
}

void UOperatorSubsystem::RemoveMenuWhenReleased()
{
	// The menu's digits stay mapped (doing nothing) while a digit is still held: taken away under a held key, the camera preset
	// under it sees that key pressed (22-12-2026: F2 and 3 started the scenario, and a frame later camera preset 3)
	FTSTicker::GetCoreTicker().RemoveTicker(MenuCloseTicker);
	MenuCloseTicker.Reset();
	APlayerController* PC = Controller.Get();
	const ULocalPlayer* LocalPlayer = PC ? PC->GetLocalPlayer() : nullptr;
	UEnhancedInputLocalPlayerSubsystem* Input = LocalPlayer ? LocalPlayer->GetSubsystem<UEnhancedInputLocalPlayerSubsystem>() : nullptr;
	if (!Input || !MenuContext || bScenarioMenu)
	{
		return;
	}
	static const FKey Digits[16] = { EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four, EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight,
		EKeys::NumPadOne, EKeys::NumPadTwo, EKeys::NumPadThree, EKeys::NumPadFour, EKeys::NumPadFive, EKeys::NumPadSix, EKeys::NumPadSeven, EKeys::NumPadEight };
	for (const FKey& Digit : Digits)
	{
		if (PC->IsInputKeyDown(Digit))
		{
			MenuCloseTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateWeakLambda(this, [this](float)
			{
				MenuCloseTicker.Reset();
				RemoveMenuWhenReleased();
				return false;
			}), 0.05f);
			return;
		}
	}
	Input->RemoveMappingContext(MenuContext);
}

void UOperatorSubsystem::HandleAction(EOperatorAction Action)
{
	// Typing in a field of the panel: no shortcuts
	if (ATCOperator::IsTextInputFocused())
	{
		return;
	}
	FString Why;
	auto ToggleSection = [this](int32 Wanted)
	{
		if (bPanelShown && Section == Wanted)
		{
			ShowPanel(false);
		}
		else
		{
			ShowPanel(true, Wanted);
		}
	};
	switch (Action)
	{
	case EOperatorAction::TogglePanel:
		ShowPanel(!bPanelShown);
		break;
	case EOperatorAction::Scenarios:
		if (bPanelShown && Section == 0 && bScenarioMenu)
		{
			SetScenarioMenu(false);
			ShowPanel(false);
		}
		else
		{
			ShowPanel(true, 0);
			SetScenarioMenu(true);
			Message(TEXT("Scenario menu: 1 Pushback demo, 2 Taxi demo, 3 Runway crossing, 4 Towing, 5 Peak hour, 6 Arrival, 7 Departure, 8 Emergency"));
		}
		break;
	case EOperatorAction::WeatherTime:
		ToggleSection(1);
		break;
	case EOperatorAction::Runways:
		ToggleSection(2);
		break;
	case EOperatorAction::Traffic:
		ToggleSection(3);
		break;
	case EOperatorAction::EasterEggs:
		ToggleSection(6);
		break;
	case EOperatorAction::Pause:
		SetPaused(!bPaused);
		break;
	case EOperatorAction::Restart:
		if (!RestartScenario(&Why))
		{
			Message(TEXT("Restart: ") + Why, true);
		}
		break;
	case EOperatorAction::Mode:
		SetMode(Mode == EOperatorMode::Training ? EOperatorMode::Free : EOperatorMode::Training);
		break;
	case EOperatorAction::Debug:
		SetDebug(!bDebug);
		break;
	case EOperatorAction::Save:
		if (!SaveScenario(TEXT("Quick"), &Why))
		{
			Message(TEXT("Save: ") + Why, true);
		}
		break;
	case EOperatorAction::WeatherClear:
		ApplyWeatherPreset(EOperatorWeather::Clear);
		break;
	case EOperatorAction::WeatherRain:
		ApplyWeatherPreset(EOperatorWeather::Rain);
		break;
	case EOperatorAction::WeatherFog:
		ApplyWeatherPreset(EOperatorWeather::Fog);
		break;
	case EOperatorAction::WeatherStorm:
		ApplyWeatherPreset(EOperatorWeather::Thunderstorm);
		break;
	case EOperatorAction::WeatherSnow:
		ApplyWeatherPreset(EOperatorWeather::Snow);
		break;
	case EOperatorAction::Randomize:
		RandomizeWeatherAndTime();
		break;
	case EOperatorAction::Night:
		SetNight();
		Message(TEXT("Night: the clock runs on to 22:30 local"));
		break;
	case EOperatorAction::Day:
		SetDay();
		Message(TEXT("Day: the clock runs on to 12:00 local"));
		break;
	case EOperatorAction::EggFlyby:
	case EOperatorAction::EggPigeon:
	case EOperatorAction::EggRandom:
		if (!TriggerEasterEgg(Action == EOperatorAction::EggFlyby ? 0 : Action == EOperatorAction::EggPigeon ? 1 : 2, &Why))
		{
			Message(TEXT("Easter egg: ") + Why, true);
		}
		break;
	default:
		break;
	}
}

// --- Mode, pause, debug ---

void UOperatorSubsystem::SetMode(EOperatorMode NewMode)
{
	const bool bChanged = Mode != NewMode;
	Mode = NewMode;
	// Training: nothing unexpected comes by itself (the flyby and the pigeon of the session wait)
	if (IConsoleVariable* Eggs = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.EasterEggs")))
	{
		Eggs->Set(Mode == EOperatorMode::Training ? 0 : 1, ECVF_SetByCode);
	}
	if (bChanged)
	{
		Message(Mode == EOperatorMode::Training ? TEXT("Training mode: easter eggs off") : TEXT("Free mode: easter eggs on (ALT+1/2/3)"));
	}
}

void UOperatorSubsystem::SetPaused(bool bPause)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (!Controller.IsValid() && World->IsPlayInEditor())
	{
		// A play-in-editor world without a player: none to pause through; the flag of the editor's own pause button
		World->bDebugPauseExecution = bPause;
	}
	else
	{
		UGameplayStatics::SetGamePaused(World, bPause);
	}
	if (UATCSimClockSubsystem* Clock = World->GetSubsystem<UATCSimClockSubsystem>())
	{
		Clock->SetPaused(bPause);
	}
	bPaused = UGameplayStatics::IsGamePaused(World);
	Message(bPaused ? TEXT("PAUSED: the simulation stands still (F7 resumes)") : bPause ? TEXT("Pause refused by the game mode") : TEXT("Resumed"), bPause && !bPaused);
}

void UOperatorSubsystem::SetDebug(bool bShow)
{
	bDebug = bShow;
	Message(bDebug ? TEXT("Debug info on (panel)") : TEXT("Debug info off"));
}

// --- The panel ---

const TCHAR* UOperatorSubsystem::SectionName(int32 InSection)
{
	static const TCHAR* Names[NumSections] = { TEXT("Scenarios"), TEXT("Weather & time"), TEXT("Runways"), TEXT("Aircraft & traffic"), TEXT("Aircraft info"),
		TEXT("Instructor events"), TEXT("Easter eggs"), TEXT("VR tools"), TEXT("Save & settings") };
	return InSection >= 0 && InSection < NumSections ? Names[InSection] : TEXT("?");
}

void UOperatorSubsystem::SetupPanel(APlayerController* PC)
{
	Panel = CreateWidget<UOperatorPanel>(PC, UOperatorPanel::StaticClass(), TEXT("OperatorPanel"));
	if (Panel)
	{
		Panel->SetOperator(this);
	}
}

void UOperatorSubsystem::ShowPanel(bool bShow, int32 NewSection)
{
	if (!Panel)
	{
		return;
	}
	if (NewSection >= 0 && NewSection < NumSections)
	{
		Section = NewSection;
		Panel->ShowSection(Section);
	}
	if (!bShow && bScenarioMenu)
	{
		SetScenarioMenu(false);
	}
	bPanelShown = bShow;
	// Where: a window of its own on the operator's monitor, or over the game view
	const int32 WindowMode = CVarOperatorWindow.GetValueOnGameThread();
	bool bOwn = false;
	FVector2D Position(80.f, 80.f), Size(1280.f, 900.f);
	if (bShow && WindowMode != 0 && FSlateApplication::IsInitialized() && GEngine && GEngine->GameViewport)
	{
		FDisplayMetrics Metrics;
		FSlateApplication::Get().GetDisplayMetrics(Metrics);
		const TSharedPtr<SWindow> GameWindow = GEngine->GameViewport->GetWindow();
		const FVector2D GameCentre = GameWindow.IsValid() ? GameWindow->GetPositionInScreen() + GameWindow->GetSizeInScreen() * 0.5f : FVector2D::ZeroVector;
		for (const FMonitorInfo& Monitor : Metrics.MonitorInfo)
		{
			const FPlatformRect& Area = Monitor.WorkArea;
			const bool bHasGame = GameCentre.X >= Area.Left && GameCentre.X < Area.Right && GameCentre.Y >= Area.Top && GameCentre.Y < Area.Bottom;
			if (!bHasGame || (WindowMode == 2 && Metrics.MonitorInfo.Num() == 1))
			{
				bOwn = true;
				const float Width = float(Area.Right - Area.Left), Height = float(Area.Bottom - Area.Top);
				Size = FVector2D(FMath::Min(Width - 80.f, 1600.f), FMath::Min(Height - 80.f, 1000.f));
				Position = FVector2D(Area.Left + 40.f, Area.Top + 40.f);
				break;
			}
		}
		// 2: always a window of its own, also when no monitor is known (22-12-2026: under -RenderOffscreen the list is empty)
		bOwn = bOwn || WindowMode == 2;
	}
	// No player (Simulate in the editor): no game view to lay it over, always a window of its own
	bOwn = bOwn || (bShow && bWithoutPlayer && FSlateApplication::IsInitialized());
	if (bShow && bOwn)
	{
		Panel->RemoveFromParent();
		if (!OwnWindow.IsValid())
		{
			const TSharedRef<SWindow> Window = SNew(SWindow)
				.Title(FText::FromString(TEXT("Schiphol VR - Operator")))
				.ClientSize(Size)
				.ScreenPosition(Position)
				.AutoCenter(EAutoCenter::None)
				.SizingRule(ESizingRule::UserSized)
				.SupportsMaximize(true)
				.SupportsMinimize(true)
				.FocusWhenFirstShown(false)
				.ActivationPolicy(EWindowActivationPolicy::Always);
			Window->SetContent(Panel->TakeWidget());
			Window->SetOnWindowClosed(FOnWindowClosed::CreateWeakLambda(this, [this](const TSharedRef<SWindow>&)
			{
				OwnWindow.Reset();
				bPanelShown = false;
				UpdateInputMode();
			}));
			FSlateApplication::Get().AddWindow(Window, true);
			OwnWindow = Window;
			KeyForwarder = MakeShared<FOperatorKeyForwarder>();
			KeyForwarder->Window = Window;
			KeyForwarder->Operator = this;
			FSlateApplication::Get().RegisterInputPreProcessor(KeyForwarder);
		}
		else
		{
			OwnWindow->ShowWindow();
			OwnWindow->BringToFront();
		}
	}
	else if (bShow)
	{
		CloseOwnWindow();
		if (!Panel->IsInViewport())
		{
			Panel->AddToViewport(1000);
		}
	}
	else if (OwnWindow.IsValid())
	{
		OwnWindow->HideWindow();
	}
	else
	{
		Panel->RemoveFromParent();
	}
	UpdateInputMode();
	Refresh();
}

void UOperatorSubsystem::CloseOwnWindow()
{
	if (KeyForwarder.IsValid() && FSlateApplication::IsInitialized())
	{
		FSlateApplication::Get().UnregisterInputPreProcessor(KeyForwarder);
	}
	KeyForwarder.Reset();
	if (OwnWindow.IsValid())
	{
		const TSharedPtr<SWindow> Window = OwnWindow;
		OwnWindow.Reset();
		Window->SetOnWindowClosed(FOnWindowClosed());
		Window->RequestDestroyWindow();
	}
}

void UOperatorSubsystem::UpdateInputMode()
{
	APlayerController* PC = Controller.Get();
	if (!PC)
	{
		return;
	}
	// The operator needs the mouse for the panel (and to reach the second monitor); the game keeps the keyboard. Without the
	// panel: the game's own mode again (the mouse captured by the view)
	if (bPanelShown || OwnWindow.IsValid())
	{
		FInputModeGameAndUI InputMode;
		InputMode.SetLockMouseToViewportBehavior(EMouseLockMode::DoNotLock);
		InputMode.SetHideCursorDuringCapture(false);
		PC->SetInputMode(InputMode);
		PC->SetShowMouseCursor(true);
	}
	else
	{
		PC->SetInputMode(FInputModeGameOnly());
		PC->SetShowMouseCursor(false);
	}
}

// --- Weather and time ---

void UOperatorSubsystem::ApplyWeatherPreset(EOperatorWeather Preset)
{
	FOperatorWeatherSettings Settings = Weather;
	Settings.Preset = Preset;
	const FWeatherState Shape = ATCOperator::MakeWeather(Preset, FWeatherState());
	Settings.VisibilityM = Shape.VisibilityM;
	Settings.Clouds = Shape.CloudCoverage;
	Settings.Precipitation = Shape.PrecipitationRate;
	Settings.WindKt = Preset == EOperatorWeather::Thunderstorm ? FMath::Max(Settings.WindKt, 25.f) : Preset == EOperatorWeather::Fog ? FMath::Min(Settings.WindKt, 4.f) : Settings.WindKt;
	Settings.TemperatureC = Preset == EOperatorWeather::Snow ? FMath::Min(Settings.TemperatureC, 0.f) : Settings.TemperatureC;
	ApplyWeather(Settings, false);
}

void UOperatorSubsystem::EnsureEnvironmentRig()
{
	UWorld* World = GetWorld();
	UWeatherSubsystem* WeatherSystem = World ? World->GetSubsystem<UWeatherSubsystem>() : nullptr;
	if (!WeatherSystem || WeatherSystem->HasRig())
	{
		return;
	}
	// 22-12-2026: night and fog were in the status bar but not on screen (no rig on the plain map)
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	World->SpawnActor<AEnvironmentRig>(AEnvironmentRig::StaticClass(), FTransform::Identity, Params);
	const UAirportData* Airport = UAirportData::FindForWorld(World);
	if (UTimeOfDaySubsystem* TimeOfDay = World->GetSubsystem<UTimeOfDaySubsystem>(); TimeOfDay && Airport)
	{
		TimeOfDay->SetLocation(Airport->Latitude, Airport->Longitude, Airport->NorthOffsetDeg);
	}
	UE_LOG(LogATC, Display, TEXT("Operator: environment rig added, weather and time now change the look of the map"));
}

void UOperatorSubsystem::ApplyWeather(const FOperatorWeatherSettings& Settings, bool bTime)
{
	EnsureEnvironmentRig();
	UWorld* World = GetWorld();
	const float Seconds = GetDefault<UATCOperatorSettings>()->TransitionSeconds;
	Weather = Settings;
	Weather.WindFromDeg = FMath::Fmod(FMath::Fmod(Settings.WindFromDeg, 360.f) + 360.f, 360.f);
	UWeatherSubsystem* WeatherSystem = World ? World->GetSubsystem<UWeatherSubsystem>() : nullptr;
	if (WeatherSystem)
	{
		WeatherSystem->SetWeatherState(ATCOperator::MakeWeather(Weather), Seconds);
	}
	// The traffic reads the wind for its runways (as ATC.Wind). With the environment rig the ground services hand it the rig's
	// wind every 2 s, as it changes over the transition; set here too, it jumped to the new wind and 2 s later back to the
	// old one (Phase 3, 22-12-2026: the runway choice went T4 -> T5b -> T4 within 8 s)
	UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (Traffic && (!WeatherSystem || !WeatherSystem->HasRig()))
	{
		Traffic->WindFromDeg = Weather.WindFromDeg;
		Traffic->WindSpeedKt = Weather.WindKt;
	}
	if (bTime)
	{
		SetLocalTime(Weather.LocalHour, true, Weather.Month);
	}
	Message(FString::Printf(TEXT("Weather: %s over %.0f s%s"), *DescribeWeather(), Seconds, bTime ? *FString::Printf(TEXT(", time %s"), *DescribeTime()) : TEXT("")));
}

void UOperatorSubsystem::SetLocalTime(float LocalHour, bool bSmooth, int32 Month)
{
	EnsureEnvironmentRig();
	UWorld* World = GetWorld();
	UATCSimClockSubsystem* Clock = World ? World->GetSubsystem<UATCSimClockSubsystem>() : nullptr;
	if (!Clock)
	{
		return;
	}
	const FDateTime NowUTC = Clock->GetSimTimeUTC();
	const FDateTime NowLocal = NowUTC + FTimespan::FromHours(ATCOperator::LocalOffsetHours(NowUTC));
	const int32 Year = NowLocal.GetYear();
	const int32 TargetMonth = Month >= 1 && Month <= 12 ? Month : NowLocal.GetMonth();
	const int32 Day = FMath::Min(NowLocal.GetDay(), FDateTime::DaysInMonth(Year, TargetMonth));
	const float Hour = FMath::Fmod(FMath::Fmod(LocalHour, 24.f) + 24.f, 24.f);
	const FDateTime LocalTarget = FDateTime(Year, TargetMonth, Day) + FTimespan::FromHours(Hour);
	FDateTime Target = LocalTarget - FTimespan::FromHours(ATCOperator::LocalOffsetHours(LocalTarget - FTimespan::FromHours(1.0)));
	Weather.LocalHour = Hour;
	Weather.Month = TargetMonth;
	World->GetTimerManager().ClearTimer(TimeTimer);
	if (bTimeMoving)
	{
		Clock->SetTimeScale(TimeScaleBefore);
		bTimeMoving = false;
	}
	// Smooth on the same date: the clock runs fast to it (the sun moves over the sky); never back. Over 16 hours, another
	// month or no transition time: at once
	const float Seconds = GetDefault<UATCOperatorSettings>()->TransitionSeconds;
	const bool bSameDate = TargetMonth == NowLocal.GetMonth();
	if (Target < NowUTC && bSameDate)
	{
		Target += FTimespan::FromDays(1.0);
	}
	const double AheadSeconds = (Target - NowUTC).GetTotalSeconds();
	if (bSmooth && bSameDate && Seconds > 0.5f && AheadSeconds > 60.0 && AheadSeconds <= 16.0 * 3600.0)
	{
		TimeScaleBefore = Clock->GetTimeScale();
		TimeTarget = Target;
		bTimeMoving = true;
		Clock->SetTimeScale(float(AheadSeconds / Seconds));
		World->GetTimerManager().SetTimer(TimeTimer, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			if (UATCSimClockSubsystem* LaterClock = GetWorld() ? GetWorld()->GetSubsystem<UATCSimClockSubsystem>() : nullptr)
			{
				LaterClock->SetSimTimeUTC(TimeTarget);
				LaterClock->SetTimeScale(TimeScaleBefore);
			}
			bTimeMoving = false;
			Refresh();
		}), Seconds, false);
	}
	else
	{
		Clock->SetSimTimeUTC(Target);
	}
	Refresh();
}

void UOperatorSubsystem::SetWind(float FromDeg, float Kt)
{
	FOperatorWeatherSettings Settings = Weather;
	Settings.WindFromDeg = FromDeg;
	Settings.WindKt = FMath::Max(Kt, 0.f);
	ApplyWeather(Settings, false);
}

void UOperatorSubsystem::SetVisibility(float Meters)
{
	FOperatorWeatherSettings Settings = Weather;
	Settings.VisibilityM = FMath::Clamp(Meters, 50.f, 50000.f);
	ApplyWeather(Settings, false);
}

void UOperatorSubsystem::RandomizeWeatherAndTime()
{
	const FOperatorWeatherSettings Settings = ATCOperator::RandomWeather(Random);
	ApplyWeather(Settings, true);
}

FString UOperatorSubsystem::DescribeWeather() const
{
	return FString::Printf(TEXT("%s, wind %03.0f/%.0f kt, vis %s, clouds %.0f%%, %.0f C, %s"), ATCOperator::WeatherName(Weather.Preset), Weather.WindFromDeg, Weather.WindKt,
		Weather.VisibilityM >= 9999.f ? TEXT("10 km+") : *FString::Printf(TEXT("%.0f m"), Weather.VisibilityM), Weather.Clouds * 100.f, Weather.TemperatureC,
		*ATCOperator::SeasonOf(Weather.Month));
}

FString UOperatorSubsystem::DescribeTime() const
{
	const UWorld* World = GetWorld();
	const UATCSimClockSubsystem* Clock = World ? World->GetSubsystem<UATCSimClockSubsystem>() : nullptr;
	if (!Clock)
	{
		return TEXT("-");
	}
	const FDateTime UTC = Clock->GetSimTimeUTC();
	const int32 Offset = ATCOperator::LocalOffsetHours(UTC);
	const FDateTime Local = UTC + FTimespan::FromHours(Offset);
	return FString::Printf(TEXT("%s %s (%sZ)%s"), *Local.ToString(TEXT("%H:%M")), Offset == 2 ? TEXT("CEST") : TEXT("CET"), *UTC.ToString(TEXT("%H:%M")),
		bTimeMoving ? TEXT(" changing") : TEXT(""));
}

// --- Runways ---

TArray<FString> UOperatorSubsystem::GetRunwayStrips()
{
	return { TEXT("06/24"), TEXT("09/27"), TEXT("18L/36R"), TEXT("18C/36C"), TEXT("18R/36L"), TEXT("04/22") };
}

TArray<FString> UOperatorSubsystem::GetRunwayPresets() const
{
	TArray<FString> Presets = { TEXT("Training"), TEXT("Training peak"), TEXT("Rotation"), TEXT("By wind"), TEXT("Peak") };
	if (const ATrafficDirector* Director = FindDirector())
	{
		for (const FRunwayCombination& Combination : Director->RunwayCombinations)
		{
			// Phase 3: the Training combinations are chosen by the table, not by hand; the showcase list and the demo are
			if (!Combination.bPeak && Combination.Preference == INDEX_NONE)
			{
				Presets.AddUnique(Combination.Name);
			}
		}
	}
	return Presets;
}

FString UOperatorSubsystem::GetRunwayPreset() const
{
	const IConsoleManager& Console = IConsoleManager::Get();
	const IConsoleVariable* Runways = Console.FindConsoleVariable(TEXT("atc.Runways"));
	const IConsoleVariable* Peak = Console.FindConsoleVariable(TEXT("atc.PeakHour"));
	const IConsoleVariable* Rotation = Console.FindConsoleVariable(TEXT("atc.RunwayRotationMinutes"));
	if (Runways && !Runways->GetString().IsEmpty())
	{
		return Runways->GetString();
	}
	// Phase 3: Training (the preference table) or the showcase ones
	if (ATrafficDirector::GetRunwayMode() == ERunwayMode::Training)
	{
		return Peak && Peak->GetInt() == 1 ? TEXT("Training peak") : TEXT("Training");
	}
	if (Peak && Peak->GetInt() == 1)
	{
		return TEXT("Peak");
	}
	return Rotation && Rotation->GetFloat() <= 0.f ? TEXT("By wind") : TEXT("Rotation");
}

FString UOperatorSubsystem::CheckRunwayPreset(const FString& Name) const
{
	const ATrafficDirector* Director = FindDirector();
	if (!Director)
	{
		return TEXT("no traffic in this map");
	}
	if (Name == TEXT("Rotation") || Name == TEXT("By wind") || Name == TEXT("Training") || Name == TEXT("Training peak"))
	{
		return FString();
	}
	FString Why;
	Director->CanUseCombination(Name, &Why);
	return Why;
}

bool UOperatorSubsystem::ApplyRunwayPreset(const FString& Name, FString* OutWhy)
{
	const FString Why = CheckRunwayPreset(Name);
	if (!Why.IsEmpty())
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(FString::Printf(TEXT("Runways %s: %s"), *Name, *Why), true);
		return false;
	}
	IConsoleManager& Console = IConsoleManager::Get();
	IConsoleVariable* Runways = Console.FindConsoleVariable(TEXT("atc.Runways"));
	IConsoleVariable* Peak = Console.FindConsoleVariable(TEXT("atc.PeakHour"));
	IConsoleVariable* Rotation = Console.FindConsoleVariable(TEXT("atc.RunwayRotationMinutes"));
	if (!Runways || !Peak || !Rotation)
	{
		return false;
	}
	// Phase 3 (C1): Training (Schiphol's preference table) or Showcase (Rotation, By wind, Peak: a demonstration)
	IConsoleVariable* RunwayMode = Console.FindConsoleVariable(TEXT("atc.RunwayMode"));
	if (Name == TEXT("Training") || Name == TEXT("Training peak"))
	{
		Runways->Set(TEXT(""), ECVF_SetByConsole);
		Peak->Set(Name == TEXT("Training peak") ? 1 : -1, ECVF_SetByConsole);
		if (RunwayMode)
		{
			RunwayMode->Set(TEXT("Training"), ECVF_SetByConsole);
		}
	}
	else if (Name == TEXT("Rotation") || Name == TEXT("By wind"))
	{
		Runways->Set(TEXT(""), ECVF_SetByConsole);
		Peak->Set(-1, ECVF_SetByConsole);
		Rotation->Set(Name == TEXT("By wind") ? 0.f : (Rotation->GetFloat() > 0.f ? Rotation->GetFloat() : 5.f), ECVF_SetByConsole);
		if (RunwayMode)
		{
			RunwayMode->Set(TEXT("Showcase"), ECVF_SetByConsole);
		}
	}
	else if (Name == TEXT("Peak"))
	{
		Runways->Set(TEXT(""), ECVF_SetByConsole);
		Peak->Set(1, ECVF_SetByConsole);
		if (RunwayMode)
		{
			RunwayMode->Set(TEXT("Showcase"), ECVF_SetByConsole);
		}
	}
	else
	{
		Runways->Set(*Name, ECVF_SetByConsole);
		Peak->Set(0, ECVF_SetByConsole);
		// The dual-arrival demonstration and a hand choice with tailwind: the operator is told (not a standard configuration)
		if (const ATrafficDirector* Director = FindDirector())
		{
			const FString Warning = Director->CombinationWarning(Name);
			if (!Warning.IsEmpty())
			{
				Message(FString::Printf(TEXT("Runways %s: %s"), *Name, *Warning), true);
			}
		}
	}
	// At once, not at the director's next 10 s look. Landings on final and departures lined up finish on their runway
	if (ATrafficDirector* Director = FindDirector())
	{
		Director->RefreshRunways();
	}
	Message(FString::Printf(TEXT("Runways: %s -> %s (aircraft already committed finish on their runway)"), *Name, *DescribeRunways()));
	return true;
}

bool UOperatorSubsystem::SetRunwayClosed(const FString& Runway, bool bClosed, bool bSay)
{
	ATrafficDirector* Director = FindDirector();
	if (!Director)
	{
		return false;
	}
	const FString End = Runway.Contains(TEXT("/")) ? Runway.Left(Runway.Find(TEXT("/"))) : Runway;
	Director->SetRunwayClosed(End, bClosed);
	if (bSay)
	{
		Message(FString::Printf(TEXT("Runway %s %s"), *Runway, bClosed ? TEXT("CLOSED (committed landings land, lined-up departures go; the rest waits or goes elsewhere)") : TEXT("open again")),
			bClosed);
	}
	return true;
}

bool UOperatorSubsystem::IsRunwayClosed(const FString& Runway) const
{
	const ATrafficDirector* Director = FindDirector();
	const FString End = Runway.Contains(TEXT("/")) ? Runway.Left(Runway.Find(TEXT("/"))) : Runway;
	return Director && Director->IsRunwayClosed(End);
}

FString UOperatorSubsystem::DescribeRunway(const FString& Strip) const
{
	const ATrafficDirector* Director = FindDirector();
	const UWorld* World = GetWorld();
	if (!Director || !World)
	{
		return TEXT("-");
	}
	FString A, B;
	Strip.Split(TEXT("/"), &A, &B);
	TArray<FString> Uses;
	if (IsRunwayClosed(Strip))
	{
		Uses.Add(TEXT("CLOSED"));
	}
	for (const FString& End : { A, B })
	{
		if (Director->GetArrivalRunway() == End || Director->GetSecondArrivalRunway() == End)
		{
			Uses.Add(TEXT("landing ") + End);
		}
		// The map's gates depart from 24 or 36L; the combination says where they go instead
		const FRunwayCombination* Combination = Director->GetRunwayCombination();
		for (const TCHAR* Own : { TEXT("24"), TEXT("36L") })
		{
			const FString* Swap = Combination ? Combination->Departures.Find(Own) : nullptr;
			if ((Swap ? *Swap : FString(Own)) == End)
			{
				Uses.AddUnique(TEXT("departures ") + End);
			}
		}
	}
	// Who is on it, and who is on final for it
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(const_cast<UWorld*>(World));
	const FTaxiGraphRunway* Runway = Graph ? ATrafficDirector::FindGraphRunway(Graph, A) : nullptr;
	TArray<FString> On, Final;
	if (Runway)
	{
		const FVector2D EndA(Runway->A), EndB(Runway->B);
		const FVector2D Along = (EndB - EndA).GetSafeNormal();
		const float Length = FVector2D::Distance(EndA, EndB);
		for (const AATCAircraft* Aircraft : TActorRange<AATCAircraft>(World))
		{
			if (!Aircraft->Identity)
			{
				continue;
			}
			if (ATrafficDirector::IsOverRunway(Aircraft, *Runway))
			{
				On.Add(Aircraft->Identity->Callsign.ToString());
				continue;
			}
			if (Aircraft->IsLanding() && Aircraft->GetLandingToGoM() > 0.f)
			{
				const FVector2D At(Aircraft->GetActorLocation());
				const float S = FVector2D::DotProduct(At - EndA, Along);
				const float Side = FMath::Abs(FVector2D::CrossProduct(Along, At - EndA));
				const float Beyond = S < 0.f ? -S : S - Length;
				if (Side < 60000.f && Beyond > 0.f && Beyond < 2500000.f)
				{
					Final.Add(FString::Printf(TEXT("%s %.1f km"), *Aircraft->Identity->Callsign.ToString(), Aircraft->GetLandingToGoM() / 1000.f));
				}
			}
		}
	}
	return FString::Printf(TEXT("%s%s%s"), Uses.Num() > 0 ? *FString::Join(Uses, TEXT(", ")) : TEXT("not in use"),
		On.Num() > 0 ? *(TEXT(" | on it: ") + FString::Join(On, TEXT(" "))) : TEXT(" | free"),
		Final.Num() > 0 ? *(TEXT(" | final: ") + FString::Join(Final, TEXT(", "))) : TEXT(""));
}

FString UOperatorSubsystem::DescribeRunwayStatus(bool* OutWarning) const
{
	const ATrafficDirector* Director = FindDirector();
	const UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (!Director || !Traffic)
	{
		return TEXT("no traffic in this map");
	}
	TArray<FString> Lines;
	const ERunwayMode RunMode = ATrafficDirector::GetRunwayMode();
	Lines.Add(RunMode == ERunwayMode::Training ? FString(TEXT("Mode: TRAINING (Schiphol's runway preference table: wind, visibility, time of day)"))
		: FString(TEXT("Mode: SHOWCASE (demonstration: not real Schiphol runway use)")));
	Lines.Add(TEXT("Why: ") + (Director->GetRunwayChoiceWhy().IsEmpty() ? FString(TEXT("-")) : Director->GetRunwayChoiceWhy()));
	// The wind on the runways in use (true headings from the map)
	const FRunwayChoiceInput In = Director->MakeChoiceInput();
	TArray<FString> Winds;
	const FRunwayCombination* Combination = Director->GetRunwayCombination();
	TArray<FString> InUse = { Director->GetArrivalRunway() };
	if (!Director->GetSecondArrivalRunway().IsEmpty())
	{
		InUse.Add(Director->GetSecondArrivalRunway());
	}
	for (const TCHAR* Own : { TEXT("24"), TEXT("36L") })
	{
		const FString* Swap = Combination ? Combination->Departures.Find(Own) : nullptr;
		InUse.AddUnique(Swap ? *Swap : FString(Own));
	}
	for (const FString& Runway : InUse)
	{
		if (Runway.IsEmpty())
		{
			continue;
		}
		const FRunwayWind Wind = ATCRunwayOps::WindOn(ATCRunwayOps::HeadingOf(In, Runway), In.WindFromDeg, In.WindKt);
		Winds.Add(FString::Printf(TEXT("%s %s %.0f, cross %.0f"), *Runway, Wind.TailKt > 0.5f ? TEXT("TAIL") : TEXT("head"), FMath::Abs(Wind.HeadKt), Wind.CrossKt));
	}
	Lines.Add(FString::Printf(TEXT("Wind %03.0f/%.0f kt: %s"), Traffic->WindFromDeg, Traffic->WindSpeedKt, *FString::Join(Winds, TEXT("; "))));
	Lines.Add(FString::Printf(TEXT("Visibility %.0f m (%s), cloud base %.0f ft, %s; runways %s (braking x%.2f)%s%s"), Traffic->VisibilityM, ATCRunwayOps::Name(Traffic->Visibility),
		Traffic->CloudBaseFt, ATCRunwayOps::Name(Traffic->Lvp), ATCRunwayOps::Name(Traffic->RunwayCondition), Traffic->BrakingFactor,
		Traffic->WeatherLandingGapNM > 0.f ? *FString::Printf(TEXT(", landings at least %.0f NM apart"), Traffic->WeatherLandingGapNM) : TEXT(""),
		Traffic->WeatherTaxiCapKt > 0.f ? *FString::Printf(TEXT(", taxi at most %.0f kt"), Traffic->WeatherTaxiCapKt) : TEXT("")));
	Lines.Add(FString::Printf(TEXT("Peak: %s"), Director->IsPeakHour() ? TEXT("yes (second runways where the wind allows)") : TEXT("no")));
	Lines.Add(TEXT("Transition: ") + Director->GetTransitionStatus());
	Lines.Add(TEXT("Queues: ") + Director->GetQueues());
	const bool bWarning = Director->IsRunwayChoiceRestricted() || Director->GetRunwayChoiceWhy().Contains(TEXT("RESTRICTED"));
	if (bWarning)
	{
		Lines.Add(Combination && Combination->bDemo ? Director->CombinationWarning(Combination->Name) : FString(TEXT("RESTRICTED: these runways are outside the wind limits; none better can be used")));
	}
	if (OutWarning)
	{
		*OutWarning = bWarning;
	}
	return FString::Join(Lines, TEXT("\n"));
}

FString UOperatorSubsystem::DescribeRunways() const
{
	const ATrafficDirector* Director = FindDirector();
	if (!Director)
	{
		return TEXT("no traffic");
	}
	const FRunwayCombination* Combination = Director->GetRunwayCombination();
	TArray<FString> Departures;
	for (const TCHAR* Own : { TEXT("24"), TEXT("36L") })
	{
		const FString* Swap = Combination ? Combination->Departures.Find(Own) : nullptr;
		Departures.AddUnique(Swap ? *Swap : FString(Own));
	}
	FString Text = FString::Printf(TEXT("%s: land %s%s, depart %s"), Combination ? *Combination->Name : TEXT("-"), *Director->GetArrivalRunway(),
		Director->GetSecondArrivalRunway().IsEmpty() ? TEXT("") : *(TEXT("+") + Director->GetSecondArrivalRunway()), *FString::Join(Departures, TEXT("+")));
	// Changing over: the landings move once nothing departs the other way on the new runway any more (22-12-2026: "Peak: land
	// 27" looked as if the peak hour did not work)
	if (Combination && !Combination->Arrival.IsEmpty() && Combination->Arrival != Director->GetArrivalRunway())
	{
		Text += FString::Printf(TEXT(" (landings move to %s%s once the departures the other way are off)"), *Combination->Arrival,
			Combination->SecondArrival.IsEmpty() ? TEXT("") : *(TEXT("+") + Combination->SecondArrival));
	}
	if (Director->GetClosedRunways().Num() > 0)
	{
		Text += TEXT(", closed ") + FString::Join(Director->GetClosedRunways().Array(), TEXT(" "));
	}
	return Text;
}

// --- Easter eggs ---

bool UOperatorSubsystem::IsEasterEggBusy() const
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	const UFlybySubsystem* Flyby = World->GetSubsystem<UFlybySubsystem>();
	if (Flyby && Flyby->GetFlyby())
	{
		return true;
	}
	for (TActorIterator<ACameraPigeon> It(const_cast<UWorld*>(World)); It; ++It)
	{
		return true;
	}
	return false;
}

bool UOperatorSubsystem::TriggerEasterEgg(int32 Which, FString* OutWhy)
{
	auto Fail = [this, OutWhy](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	};
	UWorld* World = GetWorld();
	if (!World)
	{
		return Fail(TEXT("no world"));
	}
	if (Mode == EOperatorMode::Training)
	{
		return Fail(TEXT("off in Training mode (F9: Free mode)"));
	}
	if (IsEasterEggBusy())
	{
		return Fail(TEXT("one is still going on"));
	}
	if (World->GetTimeSeconds() - LastEggAt < 3.0)
	{
		return Fail(TEXT("just started one"));
	}
	const int32 Egg = Which == 2 ? Random.RandRange(0, 1) : Which;
	if (Egg == 0)
	{
		UFlybySubsystem* Flyby = World->GetSubsystem<UFlybySubsystem>();
		if (!Flyby || !Flyby->StartFlyby())
		{
			return Fail(TEXT("the F-16 flyby could not start (no model or no runway 27)"));
		}
		Message(TEXT("Easter egg: F-16 diamond flyby over runway 27"));
	}
	else
	{
		AGMICamera* Camera = ACameraPigeon::SessionCamera(World);
		if (!Camera)
		{
			return Fail(TEXT("no tower camera for the pigeon"));
		}
		const ACameraPigeon::EVariant Variant = ACameraPigeon::RollVariant();
		ACameraPigeon::Visit(Camera, Variant, 0.f);
		Message(FString::Printf(TEXT("Easter egg: pigeon on the tower camera (%s)"), ACameraPigeon::VariantName(Variant)));
	}
	LastEggAt = World->GetTimeSeconds();
	return true;
}

// --- Save / load ---

static FString SlotOf(const FString& Name)
{
	FString Clean = Name.TrimStartAndEnd();
	for (TCHAR& Character : Clean)
	{
		Character = FChar::IsAlnum(Character) || Character == TEXT('-') || Character == TEXT('_') ? Character : TEXT('_');
	}
	return TEXT("ATCOperator_") + (Clean.IsEmpty() ? FString(TEXT("Quick")) : Clean);
}

bool UOperatorSubsystem::SaveScenario(const FString& Name, FString* OutWhy)
{
	UOperatorSaveGame* Save = Cast<UOperatorSaveGame>(UGameplayStatics::CreateSaveGameObject(UOperatorSaveGame::StaticClass()));
	if (!Save)
	{
		return false;
	}
	Save->Name = Name;
	Save->SavedAt = FDateTime::Now();
	Save->Scenario = Active != EOperatorScenario::None ? ActiveConfig : Configs.FindRef(EOperatorScenario::PushbackDemo);
	Save->Weather = Weather;
	const IConsoleManager& Console = IConsoleManager::Get();
	const IConsoleVariable* Runways = Console.FindConsoleVariable(TEXT("atc.Runways"));
	const IConsoleVariable* Peak = Console.FindConsoleVariable(TEXT("atc.PeakHour"));
	const IConsoleVariable* Rotation = Console.FindConsoleVariable(TEXT("atc.RunwayRotationMinutes"));
	Save->RunwayPreset = Runways ? Runways->GetString() : FString();
	Save->PeakHour = Peak ? Peak->GetInt() : -1;
	Save->RotationMinutes = Rotation ? Rotation->GetFloat() : 5.f;
	if (const ATrafficDirector* Director = FindDirector())
	{
		Save->ClosedRunways = Director->GetClosedRunways().Array();
	}
	Save->Mode = Mode;
	if (!UGameplayStatics::SaveGameToSlot(Save, SlotOf(Name), 0))
	{
		if (OutWhy)
		{
			*OutWhy = TEXT("could not write the file");
		}
		return false;
	}
	Message(FString::Printf(TEXT("Saved \"%s\" (%s%s)"), *Name, ATCOperator::ScenarioName(Save->Scenario.Scenario),
		Active == EOperatorScenario::None ? TEXT(", no scenario running: the Pushback demo's setup") : TEXT("")));
	return true;
}

bool UOperatorSubsystem::LoadScenario(const FString& Name, bool bStart, FString* OutWhy)
{
	auto Fail = [this, OutWhy, &Name](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(FString::Printf(TEXT("Load \"%s\": %s"), *Name, *Why), true);
		return false;
	};
	if (!UGameplayStatics::DoesSaveGameExist(SlotOf(Name), 0))
	{
		return Fail(TEXT("no such save"));
	}
	UOperatorSaveGame* Save = Cast<UOperatorSaveGame>(UGameplayStatics::LoadGameFromSlot(SlotOf(Name), 0));
	if (!Save)
	{
		return Fail(TEXT("the file could not be read"));
	}
	FString Why;
	if (!Save->Upgrade(Why))
	{
		return Fail(Why);
	}
	SetMode(Save->Mode);
	if (Save->bWithWeather)
	{
		ApplyWeather(Save->Weather, true);
	}
	IConsoleManager& Console = IConsoleManager::Get();
	if (IConsoleVariable* Runways = Console.FindConsoleVariable(TEXT("atc.Runways")))
	{
		Runways->Set(*Save->RunwayPreset, ECVF_SetByConsole);
	}
	if (IConsoleVariable* Peak = Console.FindConsoleVariable(TEXT("atc.PeakHour")))
	{
		Peak->Set(Save->PeakHour, ECVF_SetByConsole);
	}
	if (IConsoleVariable* Rotation = Console.FindConsoleVariable(TEXT("atc.RunwayRotationMinutes")))
	{
		Rotation->Set(Save->RotationMinutes, ECVF_SetByConsole);
	}
	if (ATrafficDirector* Director = FindDirector())
	{
		for (const FString& Strip : GetRunwayStrips())
		{
			FString A;
			Strip.Split(TEXT("/"), &A, nullptr);
			const bool bClosed = Save->ClosedRunways.ContainsByPredicate([&Strip](const FString& End) { return Strip.Contains(End); });
			if (bClosed != Director->IsRunwayClosed(A))
			{
				Director->SetRunwayClosed(A, bClosed);
			}
		}
		Director->RefreshRunways();
	}
	if (Save->Scenario.Scenario != EOperatorScenario::None)
	{
		Configs.Add(Save->Scenario.Scenario, Save->Scenario);
	}
	Message(FString::Printf(TEXT("Loaded \"%s\" (version %d, saved %s)"), *Name, Save->Version, *Save->SavedAt.ToString(TEXT("%d-%m-%Y %H:%M"))));
	if (bStart && Save->Scenario.Scenario != EOperatorScenario::None)
	{
		return StartScenario(Save->Scenario.Scenario, OutWhy);
	}
	return true;
}

TArray<FString> UOperatorSubsystem::GetSavedScenarios() const
{
	TArray<FString> Files;
	IFileManager::Get().FindFiles(Files, *(FPaths::ProjectSavedDir() / TEXT("SaveGames") / TEXT("ATCOperator_*.sav")), true, false);
	TArray<FString> Names;
	for (const FString& File : Files)
	{
		Names.Add(FPaths::GetBaseFilename(File).RightChop(12));
	}
	Names.Sort();
	return Names;
}

// --- Status and messages ---

void UOperatorSubsystem::Message(const FString& Text, bool bWarning)
{
	const UWorld* World = GetWorld();
	const double Now = World ? World->GetTimeSeconds() : 0.0;
	if (bShuttingDown)
	{
		UE_LOG(LogATC, Display, TEXT("Operator: %s"), *Text);
		return;
	}
	Messages.Add(FString::Printf(TEXT("[%02d:%02d] %s%s"), int32(Now / 60.0) % 100, int32(Now) % 60, bWarning ? TEXT("! ") : TEXT(""), *Text));
	if (Messages.Num() > 40)
	{
		Messages.RemoveAt(0, Messages.Num() - 40);
	}
	if (bWarning)
	{
		UE_LOG(LogATC, Warning, TEXT("Operator: %s"), *Text);
	}
	else
	{
		UE_LOG(LogATC, Display, TEXT("Operator: %s"), *Text);
	}
	Refresh();
}

void UOperatorSubsystem::Refresh()
{
	if (bShuttingDown)
	{
		return;
	}
	RebuildInfos();
	UpdateStatus();
	OnChanged.Broadcast();
	if (Panel)
	{
		Panel->Refresh();
	}
}

void UOperatorSubsystem::UpdateStatus()
{
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	Status.Scenario = ATCOperator::ScenarioName(Active);
	Status.ScenarioState = Active == EOperatorScenario::None ? FString(TEXT("-")) : ActiveState;
	Status.DurationSeconds = Active == EOperatorScenario::None ? 0.0 : World->GetTimeSeconds() - ActiveSince;
	// The procedure: the step of the scenario's first aircraft not done yet
	Status.Procedure.Reset();
	Status.Progress = Active == EOperatorScenario::None ? 0.f : ActiveState == TEXT("Completed") ? 1.f : 0.f;
	int32 Steps = 0, Done = 0;
	for (const FFlight& Flight : Flights)
	{
		if (!Flight.bScenario)
		{
			continue;
		}
		Steps += Flight.Steps;
		Done += Flight.bDone ? Flight.Steps : FMath::Min(Flight.StepIndex, Flight.Steps);
		if (Status.Procedure.IsEmpty() && !Flight.bDone)
		{
			Status.Procedure = FString::Printf(TEXT("%s: %s"), *Flight.Callsign.ToString(), *Flight.Step);
		}
	}
	if (Active == EOperatorScenario::PeakHour)
	{
		Status.Progress = FMath::Clamp(float(Status.DurationSeconds / 3600.0), 0.f, 1.f);
		Status.Procedure = FString::Printf(TEXT("Peak hour: %d landings, %d takeoffs"), PeakLandings, PeakTakeoffs);
	}
	else if (Steps > 0)
	{
		Status.Progress = FMath::Max(Status.Progress, float(Done) / Steps);
	}
	Status.Weather = DescribeWeather();
	Status.Time = DescribeTime();
	Status.Runways = DescribeRunways();
	Status.Aircraft = AircraftInfos.Num();
	int32 Vehicles = 0;
	if (const URoadTrafficSubsystem* Roads = World->GetSubsystem<URoadTrafficSubsystem>())
	{
		Vehicles += Roads->GetNumVehicles();
	}
	if (const UPlatformBusSubsystem* Buses = World->GetSubsystem<UPlatformBusSubsystem>())
	{
		Vehicles += Buses->GetNumBuses();
	}
	if (const UGroundServiceSubsystem* Service = World->GetSubsystem<UGroundServiceSubsystem>())
	{
		Vehicles += Service->GetNumVehicles();
	}
	Status.Vehicles = Vehicles;
	const UATCPerfMonitor* Perf = World->GetSubsystem<UATCPerfMonitor>();
	Status.Performance = Perf ? Perf->Describe() : FString();
	Status.Mode = Mode;
	Status.bPaused = bPaused;
	Status.Events.Reset();
	for (int32 Index = 0; Index < NumEvents; ++Index)
	{
		if (Events[Index].bActive)
		{
			Status.Events.Add(DescribeEvent(EOperatorEvent(Index)));
		}
	}
}

TArray<FString> UOperatorSubsystem::GetDebugLines() const
{
	TArray<FString> Lines;
	extern ENGINE_API float GAverageFPS;
	extern ENGINE_API float GAverageMS;
	Lines.Add(FString::Printf(TEXT("Frame %.1f ms (%.0f fps)"), GAverageMS, GAverageFPS));
	Lines.Add(FString::Printf(TEXT("Panel: %s, section %s, scenario menu %s"), OwnWindow.IsValid() ? TEXT("own window") : bPanelShown ? TEXT("over the game view") : TEXT("hidden"),
		SectionName(Section), bScenarioMenu ? TEXT("open (1-8)") : TEXT("closed")));
	Lines.Add(FString::Printf(TEXT("Keys: %d actions, conflicts %d, text focus %s"), KeyActions.Num(), GetKeyConflicts().Num(), ATCOperator::IsTextInputFocused() ? TEXT("yes") : TEXT("no")));
	if (const ATrafficDirector* Director = FindDirector())
	{
		// Its first line only (the rest lists every gate)
		FString First = Director->Describe();
		First.Split(TEXT("\n"), &First, nullptr);
		Lines.Add(First);
	}
	if (const UATCSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UATCSimClockSubsystem>() : nullptr)
	{
		Lines.Add(FString::Printf(TEXT("Clock x%.1f%s, %s"), Clock->GetTimeScale(), bTimeMoving ? TEXT(" (running on to the time set)") : TEXT(""), bPaused ? TEXT("paused") : TEXT("running")));
	}
	Lines.Add(FString::Printf(TEXT("Flights followed: %d, events active: %d"), Flights.Num(), Status.Events.Num()));
	return Lines;
}

TArray<FOperatorKeyBinding> UOperatorSubsystem::GetBindings() const
{
	return GetDefault<UATCOperatorSettings>()->GetBindings();
}

TArray<FString> UOperatorSubsystem::GetKeyConflicts() const
{
	return ATCOperator::FindConflicts(GetBindings());
}

ATrafficDirector* UOperatorSubsystem::FindDirector() const
{
	return ATowerStripPanel::FindDirector(GetWorld());
}

AATCAircraft* UOperatorSubsystem::FindAircraft(FName Callsign) const
{
	const UWorld* World = GetWorld();
	const UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
	return Traffic ? Cast<AATCAircraft>(Traffic->FindAircraft(Callsign)) : nullptr;
}
