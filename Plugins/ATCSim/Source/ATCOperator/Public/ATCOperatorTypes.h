#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "EnvironmentTypes.h"
#include "ATCOperatorTypes.generated.h"

/**
 * The operator / instructor station (user 22-12-2026, "Schiphol VR simulation - advanced operator control"). The operator sits
 * at the monitor, the trainee wears the headset: everything here is on the monitor only.
 */

/** Training: the exercise as planned, no easter eggs. Free: everything goes, easter eggs too (F9). */
UENUM(BlueprintType)
enum class EOperatorMode : uint8
{
	Training,
	Free
};

/** The exercises of the scenario menu (F2, keys 1-8 while it is open). */
UENUM(BlueprintType)
enum class EOperatorScenario : uint8
{
	None,
	PushbackDemo,
	TaxiDemo,
	RunwayCrossing,
	Towing,
	PeakHour,
	Arrival,
	Departure,
	Emergency
};

/** Weather presets (CTRL+1..5; Overcast only in the panel). Thunderstorm: heavy rain, low cloud, strong gusty wind (no lightning). */
UENUM(BlueprintType)
enum class EOperatorWeather : uint8
{
	Clear,
	Rain,
	Fog,
	Thunderstorm,
	Snow,
	Overcast
};

/** How much other traffic a scenario has around it. Keep: what runs now stays as it is. */
UENUM(BlueprintType)
enum class EOperatorDensity : uint8
{
	Keep,
	Empty,
	Low,
	Normal,
	Busy
};

/** The instructor events (section 20). */
UENUM(BlueprintType)
enum class EOperatorEvent : uint8
{
	TechnicalIssue,
	PushbackDelay,
	RunwayClosure,
	AlternativeTaxiRoute,
	BlockedServiceRoad,
	GoAround,
	CrossingTraffic,
	TaxiStop
};

/** Everything a key can do (UATCOperatorSettings::Bindings). */
UENUM(BlueprintType)
enum class EOperatorAction : uint8
{
	TogglePanel,
	Scenarios,
	WeatherTime,
	Runways,
	Traffic,
	EasterEggs,
	Pause,
	Restart,
	Mode,
	Debug,
	Save,
	WeatherClear,
	WeatherRain,
	WeatherFog,
	WeatherStorm,
	WeatherSnow,
	Randomize,
	Night,
	Day,
	EggFlyby,
	EggPigeon,
	EggRandom,
	Count UMETA(Hidden)
};

/** One key of the operator: the key with Ctrl, Alt or Shift held (all three exactly as given). */
USTRUCT(BlueprintType)
struct ATCOPERATOR_API FOperatorKeyBinding
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Operator")
	EOperatorAction Action = EOperatorAction::TogglePanel;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Operator")
	FKey Key;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Operator")
	bool bCtrl = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Operator")
	bool bAlt = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Operator")
	bool bShift = false;

	/** "CTRL+1", "F7". */
	FString ToText() const;
	/** The same key with the same modifiers: they would both fire. */
	bool SameChord(const FOperatorKeyBinding& Other) const
	{
		return Key == Other.Key && bCtrl == Other.bCtrl && bAlt == Other.bAlt && bShift == Other.bShift;
	}
};

/**
 * One exercise as the operator set it up (scenario menu): what aircraft, where, which runway, how much traffic around it, the
 * weather. Saved in a UOperatorSaveGame. Short names: "D57" for Stand.EHAM.D57, "B738" for the type, "KLM" for the airline.
 */
USTRUCT(BlueprintType)
struct ATCOPERATOR_API FOperatorScenarioConfig
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	EOperatorScenario Scenario = EOperatorScenario::None;

	/** ICAO type: B738, B77W, A320, E190. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString AircraftType = TEXT("B738");

	/** ICAO airline: KLM, TRA, EZY; its livery and callsign. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString Airline = TEXT("KLM");

	/** Empty: one is made (KLM1234). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString Callsign;

	/** Empty: one is made from the airline and type (PH-BX.). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString Registration;

	/** Gate / stand, for example D57. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString Stand = TEXT("D57");

	/** Departure or landing runway (24, 36L, 18R); empty: the one in use. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString Runway;

	/** Taxiways the taxi route should not use (comma separated, "A,B"), for the taxi and crossing demos. Empty: the planner's own. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	FString AvoidTaxiways;

	/** Seconds after the start before the aircraft acts (the pushback request, the landing on final). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario", meta = (ClampMin = "0"))
	float StartDelaySeconds = 10.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	EOperatorDensity Density = EOperatorDensity::Keep;

	/** The trainee gives every clearance (PUSH, TAXI, LINE UP, TAKE OFF, LAND on the strip panel). Off: a simulated colleague does. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	bool bTraineeClearances = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	bool bSetWeather = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	EOperatorWeather Weather = EOperatorWeather::Clear;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario")
	bool bSetTime = false;

	/** Local time at Schiphol (CET/CEST). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Scenario", meta = (ClampMin = "0", ClampMax = "24"))
	float LocalHour = 12.f;
};

/** The weather and time panel (F3) in one piece: also what Randomize makes. */
USTRUCT(BlueprintType)
struct ATCOPERATOR_API FOperatorWeatherSettings
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	EOperatorWeather Preset = EOperatorWeather::Clear;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float LocalHour = 12.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	int32 Month = 6;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float WindFromDeg = 240.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float WindKt = 8.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float VisibilityM = 10000.f;

	/** 0..1 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float Clouds = 0.2f;

	/** 0..1 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float Precipitation = 0.f;

	/** For the ATIS-like status line only (the scenery has no temperature). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Weather")
	float TemperatureC = 15.f;
};

/** What the aircraft information panel (section 19) shows of one aircraft. */
struct ATCOPERATOR_API FOperatorAircraftInfo
{
	FName Callsign;
	FString Registration;
	FString Type;
	FString TypeName;
	FString Airline;
	/** Where it flies to or comes from. */
	FString Flight;
	/** Its status text: "taxiing to 36L", "parked at D57". */
	FString State;
	/** For the filters: Parked, Pushback, Taxi, Runway, Airborne, Towed. */
	FString Phase;
	FString Stand;
	FString Route;
	/** The runways its route crosses ("09/27"); empty: none. */
	FString Crossings;
	FString Runway;
	/** The clearance it waits for (PUSH, TAXI, ...), empty: none. */
	FString Clearance;
	float SpeedKt = 0.f;
	float AltitudeFt = 0.f;
	float HeadingDeg = 0.f;
	FVector Location = FVector::ZeroVector;
	bool bHeld = false;
	bool bScenario = false;
	bool bArrival = false;
	TWeakObjectPtr<AActor> Actor;
};

/** Everything of the operator that has no world: names, defaults, the weather maths. Tested in ATCSim.Operator.* */
namespace ATCOperator
{
	ATCOPERATOR_API const TCHAR* ScenarioName(EOperatorScenario Scenario);
	ATCOPERATOR_API const TCHAR* WeatherName(EOperatorWeather Weather);
	ATCOPERATOR_API const TCHAR* EventName(EOperatorEvent Event);
	ATCOPERATOR_API const TCHAR* ActionName(EOperatorAction Action);
	ATCOPERATOR_API const TCHAR* DensityName(EOperatorDensity Density);

	/** The scenario menu's defaults: the places used are real Schiphol ones (KLM 737-800 pushback at D57, ...). */
	ATCOPERATOR_API FOperatorScenarioConfig DefaultScenario(EOperatorScenario Scenario);

	/** F1-F11, CTRL+1..5/R/N/D, ALT+1..3 (spec section 3). */
	ATCOPERATOR_API TArray<FOperatorKeyBinding> DefaultBindings();

	/** Bindings that fire on the same chord, or an action with no key: one line each; empty = fine. */
	ATCOPERATOR_API TArray<FString> FindConflicts(const TArray<FOperatorKeyBinding>& Bindings);

	/** Hours Schiphol is ahead of UTC at this moment: 1 (CET), 2 (CEST, last Sunday of March to last Sunday of October, 01:00 UTC). */
	ATCOPERATOR_API int32 LocalOffsetHours(const FDateTime& UTC);

	/** The weather of a preset; the wind stays as Base has it except for the thunderstorm (gusty, at least 25 kt). */
	ATCOPERATOR_API FWeatherState MakeWeather(EOperatorWeather Preset, const FWeatherState& Base);

	/** The panel's sliders into a weather state. */
	ATCOPERATOR_API FWeatherState MakeWeather(const FOperatorWeatherSettings& Settings);

	/** Random weather and time that fit together: snow only in winter, fog mostly in the morning in autumn and winter, Dutch winds. */
	ATCOPERATOR_API FOperatorWeatherSettings RandomWeather(FRandomStream& Random);

	/** Winter, Spring, Summer, Autumn. */
	ATCOPERATOR_API FString SeasonOf(int32 Month);

	/** A believable registration for the airline of the callsign (KLM1234 B738 -> PH-BX.); the same one every time. */
	ATCOPERATOR_API FString RegistrationFor(FName Callsign, FName ICAOType);

	/** The keyboard goes to a text field now (search, callsign): no shortcuts (spec: no shortcuts while typing). */
	ATCOPERATOR_API bool IsTextInputFocused();

	/** "Stand.EHAM.D57" from "D57" (a full tag stays as it is). */
	ATCOPERATOR_API FString StandTagName(const FString& Short);
}
