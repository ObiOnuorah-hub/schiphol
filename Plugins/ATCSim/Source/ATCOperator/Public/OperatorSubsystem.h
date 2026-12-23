#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameplayTagContainer.h"
#include "Containers/Ticker.h"
#include "ATCOperatorTypes.h"
#include "OperatorSubsystem.generated.h"

class AATCAircraft;
class APlayerController;
class ATrafficDirector;
class UAircraftTypeData;
class UEnhancedInputComponent;
class UInputAction;
class UInputMappingContext;
class UOperatorPanel;
class USceneCaptureComponent2D;
class UStaticMeshComponent;
class UTextRenderComponent;
class UTextureRenderTarget2D;
class SWindow;
struct FInputActionInstance;

DECLARE_MULTICAST_DELEGATE(FOnOperatorChanged);

/** What the status bar shows (section 16), made every refresh while the panel is visible and on every change. */
struct ATCOPERATOR_API FOperatorStatus
{
	FString Scenario = TEXT("None");
	/** Waiting, Running, Completed, Failed, Stopped. */
	FString ScenarioState;
	/** The step it is at: "Pushing back from D57". */
	FString Procedure;
	/** 0..1 */
	float Progress = 0.f;
	double DurationSeconds = 0.0;
	FString Weather;
	FString Time;
	FString Runways;
	int32 Aircraft = 0;
	int32 Vehicles = 0;
	/** The performance monitor's line (UATCPerfMonitor): for the operator only, never in the headset view. */
	FString Performance;
	EOperatorMode Mode = EOperatorMode::Training;
	bool bPaused = false;
	TArray<FString> Events;
};

class FModifierKeysState;

/**
 * The operator / instructor station (user 22-12-2026). Separate from the trainee in the headset: the panel (UOperatorPanel)
 * is on the monitor only, in its own window on a second monitor when there is one. Everything the panel and the keys do goes
 * through here, and the console command ATC.Op does the same (for tests and scripts).
 *
 * Event-driven: the status is made again every RefreshSeconds while the panel is visible and on every change, never per frame.
 */
UCLASS()
class ATCOPERATOR_API UOperatorSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	// --- Mode, pause, debug ---

	EOperatorMode GetMode() const { return Mode; }
	void SetMode(EOperatorMode NewMode);
	bool IsPaused() const { return bPaused; }
	/** The whole simulation stands still (traffic, vehicles, clock); the trainee can still look around. Nothing is lost. */
	void SetPaused(bool bPause);
	bool IsDebugShown() const { return bDebug; }
	void SetDebug(bool bShow);

	/** One key or button: what it does (F1 ... ALT+3). Ignored while text is typed. */
	void HandleAction(EOperatorAction Action);

	/**
	 * Simulate in the editor (user 22-12-2026: "wnr ik simulate dat ik ook die paneel krijg"): the editor's viewport shows no
	 * game widgets and the player gets no keys (or there is no player at all). The panel comes in a window of its own and the
	 * operator keys are taken there, while that window is the active one.
	 */
	bool IsWithoutPlayer() const { return bWithoutPlayer; }
	/** A key in the panel's own window while there is no player: its operator action, or a scenario digit (true: it was one). */
	bool HandleKeyWithoutPlayer(const FKey& Key, const FModifierKeysState& Modifiers);

	// --- The panel ---

	/** Section: 0 Scenarios, 1 Weather & time, 2 Runways, 3 Aircraft & traffic, 4 Aircraft info, 5 Instructor events, 6 Easter eggs, 7 VR tools, 8 Save & settings. */
	void ShowPanel(bool bShow, int32 Section = -1);
	bool IsPanelShown() const { return bPanelShown; }
	int32 GetSection() const { return Section; }
	bool IsInOwnWindow() const { return OwnWindow.IsValid(); }
	TSharedPtr<SWindow> GetOwnWindow() const { return OwnWindow; }
	UOperatorPanel* GetPanel() const { return Panel; }
	static constexpr int32 NumSections = 9;
	static const TCHAR* SectionName(int32 Section);

	// --- Weather and time (section 8) ---

	void ApplyWeatherPreset(EOperatorWeather Preset);
	void ApplyWeather(const FOperatorWeatherSettings& Settings, bool bTime);
	FOperatorWeatherSettings GetWeatherSettings() const { return Weather; }
	/** Local time at Schiphol; smooth: the clock runs fast to it (the sun moves), else at once. Month 0: keeps the date. */
	void SetLocalTime(float LocalHour, bool bSmooth, int32 Month = 0);
	void SetWind(float FromDeg, float Kt);
	/** Phase 3: the visibility (m), the rest of the weather as it is (LVP from it: UTrafficSubsystem::UpdateWeatherOps). */
	void SetVisibility(float Meters);
	void RandomizeWeatherAndTime();
	void SetNight() { SetLocalTime(22.5f, true); }
	void SetDay() { SetLocalTime(12.f, true); }
	FString DescribeWeather() const;
	FString DescribeTime() const;

	// --- Runways (section 9) ---

	/**
	 * Training and Training peak (Phase 3: Schiphol's preference table by wind, visibility and time of day), the showcase ones
	 * Rotation, By wind, Peak (land 18R+18C, depart 24+18L), and the combinations of the traffic by hand: 27/24, 18R/24, ...,
	 * Demo 18R+36C (the user's dual-arrival demonstration, with a warning)
	 */
	TArray<FString> GetRunwayPresets() const;
	FString GetRunwayPreset() const;
	/** Empty: fine; else why it cannot be used now (a closed runway, a combination without routes). */
	FString CheckRunwayPreset(const FString& Name) const;
	bool ApplyRunwayPreset(const FString& Name, FString* OutWhy = nullptr);
	/** The six runways: 06/24, 09/27, 18L/36R, 18C/36C, 18R/36L, 04/22. */
	static TArray<FString> GetRunwayStrips();
	bool SetRunwayClosed(const FString& Runway, bool bClosed, bool bSay = true);
	bool IsRunwayClosed(const FString& Runway) const;
	/** "landing KLM1234 (3.2 km), departures 24", "free", "closed". */
	FString DescribeRunway(const FString& Strip) const;
	FString DescribeRunways() const;
	/**
	 * Phase 3: the runway status for the panel, one item a line: mode, why these runways, wind per runway, visibility and
	 * weather operations, peak, transition, queues, and a restriction warning.
	 */
	FString DescribeRunwayStatus(bool* OutWarning = nullptr) const;

	// --- Easter eggs (section 11): 0 flyby, 1 pigeon, 2 random. Not in Training mode, never two at a time ---

	bool TriggerEasterEgg(int32 Which, FString* OutWhy = nullptr);
	bool IsEasterEggBusy() const;

	// --- Scenarios (section 5, OperatorScenarios.cpp) ---

	FOperatorScenarioConfig& EditScenario(EOperatorScenario Scenario);
	/** Starts it (another one running is stopped first, its aircraft removed). False and OutWhy when it cannot. */
	bool StartScenario(EOperatorScenario Scenario, FString* OutWhy = nullptr);
	/** Stops it; bRemove: its aircraft go too. */
	void StopScenario(bool bRemove);
	/** Only the scenario again: its aircraft removed and made again, weather/time if it sets them; the rest of the airport stays. */
	bool RestartScenario(FString* OutWhy = nullptr);
	EOperatorScenario GetActiveScenario() const { return Active; }
	const FOperatorScenarioConfig& GetActiveConfig() const { return ActiveConfig; }
	bool IsScenarioMenuOpen() const { return bScenarioMenu; }
	void SetScenarioMenu(bool bOpen);
	/** The callsigns of the scenario's aircraft. */
	TArray<FName> GetScenarioAircraft() const;

	// --- Save / load (F11) ---

	bool SaveScenario(const FString& Name, FString* OutWhy = nullptr);
	bool LoadScenario(const FString& Name, bool bStart, FString* OutWhy = nullptr);
	TArray<FString> GetSavedScenarios() const;

	// --- Aircraft and traffic (sections 10 and 19, OperatorTraffic.cpp) ---

	/** All aircraft as of the last refresh, sorted by callsign. */
	const TArray<FOperatorAircraftInfo>& GetAircraft() const { return AircraftInfos; }
	bool FindAircraftInfo(FName Callsign, FOperatorAircraftInfo& Out) const;
	/** Selected aircraft: highlighted (in VR too when highlight is on) and the one the controls act on. */
	void Select(FName Callsign);
	FName GetSelected() const { return Selected; }
	/** pushback, taxi, hold, continue, clear, takeoff, land, goaround, tow, remove, runway <24>, depart, follow. Never a teleport. */
	bool Command(FName Callsign, const FString& Verb, const FString& Arg, FString* OutWhy = nullptr);
	/** Empty, Low, Normal, Busy: landings an hour and parked aircraft (only parked ones standing still are removed). */
	bool SetDensity(EOperatorDensity Density, FString* OutWhy = nullptr);
	/** Landings an hour of the traffic (from the next one). */
	void SetArrivalsPerHour(float PerHour);
	float GetArrivalsPerHour() const;
	/** One landing now: stand ("D57" or empty for a free one), runway (empty: in use), type (B738), airline (KLM). */
	bool GenerateArrival(const FString& Stand, const FString& Runway, const FString& Type, const FString& Airline, FString* OutWhy = nullptr);
	/** One departure: parked at Stand (empty: a free gate), pushes back after a short while and departs from Runway. */
	bool GenerateDeparture(const FString& Stand, const FString& Runway, const FString& Type, const FString& Airline, FString* OutWhy = nullptr);
	/** ICAO types there are (from the traffic mix and the GA), for the panel's lists. */
	TArray<FString> GetAircraftTypes() const;

	// --- Instructor events (section 20, OperatorEvents.cpp) ---

	/** Target: callsign, runway or taxiway (empty: the selected aircraft or a fitting one); Arg: seconds (0 = until stopped). */
	bool StartEvent(EOperatorEvent Event, const FString& Target = FString(), float Seconds = -1.f, FString* OutWhy = nullptr);
	void StopEvent(EOperatorEvent Event);
	/** Stops every event and forgets them. */
	void ResetEvents();
	/** The same event again, on the same target. */
	bool RepeatEvent(EOperatorEvent Event, FString* OutWhy = nullptr);
	bool IsEventActive(EOperatorEvent Event) const;
	FString DescribeEvent(EOperatorEvent Event) const;
	static constexpr int32 NumEvents = 8;

	// --- VR observation tools (section 21, OperatorVR.cpp): for the trainee, set by the operator ---

	/** A pair of binoculars in front of the trainee's eyes: Zoom times (4..20). */
	void SetBinoculars(bool bOn, float Zoom = 8.f);
	bool AreBinocularsOn() const { return Binoculars != nullptr; }
	float GetBinocularZoom() const { return BinocularZoom; }
	/** Eye height up or down (m), from where the tower put the trainee. */
	void AdjustViewHeight(float DeltaM);
	float GetViewHeightOffsetM() const { return ViewHeightOffsetM; }
	/** A marker over the selected aircraft, seen in the headset. */
	void SetHighlight(bool bOn);
	bool IsHighlightOn() const { return bHighlight; }
	/** Callsign labels over every aircraft, seen in the headset. */
	void SetLabels(bool bOn);
	bool AreLabelsOn() const { return bLabels; }
	/** Back to the tower position, the headset recentred, the height and binoculars reset. */
	void ResetView();

	// --- Status and messages ---

	const FOperatorStatus& GetStatus() const { return Status; }

	/** The traffic density last set (Normal until the operator sets one). */
	EOperatorDensity GetDensity() const { return CurrentDensity; }
	/** The last messages, newest last: what a key did, or why it could not. */
	const TArray<FString>& GetMessages() const { return Messages; }
	void Message(const FString& Text, bool bWarning = false);
	/** Something changed: the panel refreshes. */
	FOnOperatorChanged OnChanged;
	/** Makes the status again and tells the panel. */
	void Refresh();
	/** Lines for the debug section (F10): frame time, counts, input. */
	TArray<FString> GetDebugLines() const;

	TArray<FOperatorKeyBinding> GetBindings() const;
	TArray<FString> GetKeyConflicts() const;

	ATrafficDirector* FindDirector() const;
	AATCAircraft* FindAircraft(FName Callsign) const;

private:
	// Setup
	void SetupPlayer();
	void SetupWithoutPlayer();
	void SetupInput(APlayerController* Controller);
	void SetupPanel(APlayerController* Controller);
	void CloseOwnWindow();
	void UpdateInputMode();
	void HandleInput(const FInputActionInstance& Instance);
	void HandleScenarioDigit(const FInputActionInstance& Instance);
	void RebuildInfos();
	void UpdateStatus();
	void ScheduleRefresh();

	UPROPERTY(Transient)
	TObjectPtr<UOperatorPanel> Panel;
	TSharedPtr<SWindow> OwnWindow;
	TSharedPtr<class FOperatorKeyForwarder> KeyForwarder;

	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> KeyContext;
	UPROPERTY(Transient)
	TObjectPtr<UInputMappingContext> MenuContext;
	UPROPERTY(Transient)
	TMap<TObjectPtr<UInputAction>, EOperatorAction> KeyActions;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UInputAction>> DigitActions;
	UPROPERTY(Transient)
	TObjectPtr<UEnhancedInputComponent> InputComponent;
	TWeakObjectPtr<APlayerController> Controller;

	EOperatorMode Mode = EOperatorMode::Training;
	bool bPaused = false;
	bool bDebug = false;
	bool bPanelShown = false;
	bool bScenarioMenu = false;
	bool bWithoutPlayer = false;
	int32 SetupTries = 0;
	int32 Section = 0;
	FOperatorStatus Status;
	TArray<FString> Messages;
	TArray<FOperatorAircraftInfo> AircraftInfos;
	FName Selected;
	FTimerHandle RefreshTimer;
	FTimerHandle SetupTimer;
	FTimerHandle TimeTimer;
	/** A smooth time change under way: where it goes (UTC) and the clock's speed before. */
	FDateTime TimeTarget;
	bool bTimeMoving = false;
	/** In Deinitialize: no messages, no refresh (the world is going). */
	bool bShuttingDown = false;
	/** The clock's speed before a smooth time change, and the time it goes to. */
	float TimeScaleBefore = 1.f;
	FOperatorWeatherSettings Weather;
	FRandomStream Random = FRandomStream(2212);
	double LastEggAt = -1000.0;
	FTimerHandle EggTimer;
	/** Takes the scenario menu's digits away once no digit is held any more (FTSTicker: also while paused). */
	FTSTicker::FDelegateHandle MenuCloseTicker;
	/** The director's notes said last (real seconds): the same one at most once a minute. */
	TMap<FString, double> NotesSaid;
	void RemoveMenuWhenReleased();
	/**
	 * Weather and time change the look only through an environment rig. The airport map played without a scenario has none
	 * (its own sun and sky): the operator's first weather or time change adds one, as a scenario does (UAirportSubsystem).
	 */
	void EnsureEnvironmentRig();
	/**
	 * The runway-crossing scenario without a runway of its own: the first runway that may be used now (not against the
	 * landings, not closed; the departure runways in use first) whose planned way from the aircraft's stand crosses a runway.
	 * That way stays planned for it. Empty: none; OutTried lists what was tried.
	 */
	FString PickCrossingRunway(class AATCAircraft* Aircraft, FString& OutTried);
	/** "09/27 18C/36C": the runways a route crosses (its "Runway crossing" stops); empty: none. */
	static FString RouteCrossings(const class ATaxiRoute* Route);

	// --- Scenarios (OperatorScenarios.cpp) ---

	/** One aircraft of a scenario or generated by the operator, followed through its steps by its events. */
	struct FFlight
	{
		FName Callsign;
		/** Pushback, Taxi, Depart, Tow, Arrive, Peak. */
		FString Plan;
		FGameplayTag Stand;
		FString Runway;
		FString Step;
		int32 StepIndex = 0;
		int32 Steps = 1;
		bool bDone = false;
		bool bFailed = false;
		bool bScenario = true;
		bool bEmergency = false;
		int32 Tries = 0;
		FTimerHandle Timer;
		/** Says it when the traffic keeps it at its gate (a pushback that does not start). */
		FTimerHandle GateTimer;
		int32 GateLooks = 0;
	};
	TArray<FFlight> Flights;
	TMap<EOperatorScenario, FOperatorScenarioConfig> Configs;
	EOperatorScenario Active = EOperatorScenario::None;
	FOperatorScenarioConfig ActiveConfig;
	FString ActiveState;
	double ActiveSince = 0.0;
	int32 PeakLandings = 0;
	int32 PeakTakeoffs = 0;
	/** The traffic director's settings before a scenario changed them, put back at its end. */
	bool bDirectorChanged = false;
	/** Phase 3: the runway preset before the peak hour scenario, back after it. */
	FString PresetBeforePeak;
	bool bAutoBefore = true;

	bool SetupScenario(const FOperatorScenarioConfig& Config, bool bRestart, FString& OutWhy);
	bool ApplyDensity(EOperatorDensity Density, FString& OutWhy);
	EOperatorDensity CurrentDensity = EOperatorDensity::Normal;
	/** A parked aircraft on a stand (the one there now taken away when it is parked too). */
	AATCAircraft* SpawnParked(const FOperatorScenarioConfig& Config, FString& OutWhy);
	/** The pushback (and with Plan Taxi/Depart the way to the runway) of a parked aircraft, after the clearance check. */
	void StartDepartureFlight(FName Callsign);
	void FlightStep(FFlight& Flight, int32 Index, const FString& Step);
	FFlight* FindFlight(FName Callsign);
	void FinishFlight(FFlight& Flight, bool bFailed, const FString& Why);
	UAircraftTypeData* LoadType(const FString& ICAO) const;
	FName MakeCallsign(const FString& Airline, const FString& Wanted) const;
	void SayRadio(FName Callsign, bool bPilot, const FString& Text);

	UFUNCTION()
	void HandleAircraftEvent(AActor* Aircraft, FName Callsign, FGameplayTag EventTag, const FString& Detail);
	void HandleDirectorNote(FName Callsign, const FString& Text);
	FDelegateHandle NoteHandle;

	// --- Instructor events (OperatorEvents.cpp) ---

	struct FEventRun
	{
		bool bActive = false;
		/** Armed: waits for its moment (the next pushback, a crossing, a safe point). */
		bool bArmed = false;
		FString Target;
		float Seconds = 0.f;
		FString Detail;
		double StartedAt = 0.0;
		TArray<FName> Held;
		FTimerHandle Timer;
		FTimerHandle Poll;
		TArray<TWeakObjectPtr<AActor>> Props;
		int32 Count = 0;
	};
	FEventRun Events[NumEvents];
	void EndEvent(EOperatorEvent Event, const FString& Why);
	void HoldForEvent(EOperatorEvent Event, AATCAircraft* Aircraft, const FString& Radio);
	void EventAircraftEvent(AActor* Aircraft, FName Callsign, FGameplayTag EventTag, const FString& Detail);
	AATCAircraft* PickEventAircraft(const FString& Target, TFunctionRef<bool(const AATCAircraft*)> Fits) const;

	// --- VR tools (OperatorVR.cpp) ---

	UPROPERTY(Transient)
	TObjectPtr<AActor> Binoculars;
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> BinocularTarget;
	UPROPERTY(Transient)
	TObjectPtr<AActor> Marker;
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextRenderComponent>> Labels;
	UPROPERTY(Transient)
	TObjectPtr<AActor> LabelHolder;
	/** Where the trainee stood when the session had settled (8 s after the start): ResetView goes back there. */
	FTransform HomeTransform;
	bool bHomeSet = false;
	FTimerHandle HomeTimer;
	float BinocularZoom = 8.f;
	float ViewHeightOffsetM = 0.f;
	bool bHighlight = true;
	bool bLabels = false;
	FTimerHandle VRTimer;
	void UpdateVRTools();
	class UCameraComponent* FindViewCamera() const;
};
