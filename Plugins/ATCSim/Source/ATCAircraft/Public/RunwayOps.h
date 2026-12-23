#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "RunwayOps.generated.h"

/**
 * Phase 3 (22-12-2026): how the runways are chosen and how the weather changes the operation.
 *
 * Two runway modes (C1):
 *  - Training: Schiphol's runway preference table with its wind criteria, the visibility and the time of day; stable, no
 *    changes without a reason.
 *  - Showcase: the demonstration of 08-12-2026, the next combination every few minutes so every runway gets traffic. It is
 *    labelled as a demonstration everywhere and still never uses a runway outside the wind limits.
 *
 * Sources (see UATCRunwayOpsSettings): the preference table and its wind criteria from the Aldersadvies of August 2010 as quoted
 * in the government annex blg-255049 (zoek.officielebekendmakingen.nl); the low visibility phases from Schiphol's own page
 * "Flying safely in reduced visibility" (9-12-2021). Everything else is marked as an assumption: configurable, not verified.
 */
UENUM(BlueprintType)
enum class ERunwayMode : uint8
{
	/** Realistic: the preference table, wind, visibility, time of day. */
	Training,
	/** Demonstration: the rotation every few minutes. Never presented as real operations. */
	Showcase
};

/** The visibility classes of the preference table ("goed zicht", "marginaal zicht", "slecht zicht"). */
UENUM(BlueprintType)
enum class EVisibilityClass : uint8
{
	Good,
	Marginal,
	Poor
};

/** Schiphol's low visibility procedure phases (A..D, D the worst). */
UENUM(BlueprintType)
enum class ELvpPhase : uint8
{
	None,
	A,
	B,
	C,
	D
};

/** The state of the runways' surface. */
UENUM(BlueprintType)
enum class ERunwayCondition : uint8
{
	Dry,
	Wet,
	Snow
};

/** One row of the runway preference table: landing runways L1 (+ L2 in an arrival peak), takeoff runways S1 (+ S2). */
USTRUCT(BlueprintType)
struct ATCAIRCRAFT_API FRunwayPreference
{
	GENERATED_BODY()

	/** As in the table: "1", "5a". */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString Name;

	/** The night table (23-06 h local), else the day table (06-23 h). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	bool bNight = false;

	/** The worst visibility it is in the table for (Good: only in good visibility). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	EVisibilityClass WorstVisibility = EVisibilityClass::Good;

	/** Only within the uniform daylight period (preferences 1-4: "goed zicht en binnen UDP"). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	bool bDaylightOnly = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString L1;

	/** Empty: none. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString L2;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString S1;

	/** Empty: none. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString S2;
};

/** The wind on one runway (knots): a negative tailwind is a headwind. */
struct ATCAIRCRAFT_API FRunwayWind
{
	float HeadKt = 0.f;
	float TailKt = 0.f;
	float CrossKt = 0.f;
};

/** Project Settings > Plugins > ATC Runway Operations (Config/DefaultGame.ini). */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "ATC Runway Operations"))
class ATCAIRCRAFT_API UATCRunwayOpsSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UATCRunwayOpsSettings();

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	/** The mode at the start (atc.RunwayMode overrides it). */
	UPROPERTY(Config, EditAnywhere, Category = "Mode")
	ERunwayMode StartMode = ERunwayMode::Training;

	/** The preference table (day 1..6b, night 1..4). Default: the Aldersadvies 2010 table (see PreferenceSource). */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	TArray<FRunwayPreference> Preferences;

	UPROPERTY(Config, EditAnywhere, Category = "Training")
	FString PreferenceSource;

	/** Wind criteria of the table (source: Aldersadvies 2010): a less preferred combination may be used above these on L1 / S1 ... */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float FirstMaxCrosswindKt = 15.f;
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float FirstMaxTailwindKt = 0.f;

	/** ... and on L2 / S2. */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float SecondMaxCrosswindKt = 20.f;
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float SecondMaxTailwindKt = 0.f;

	/**
	 * Hard limits: a runway is never chosen above these (both modes). ASSUMPTIONS, not verified Schiphol or certified limits:
	 * the dry values are the director's limits of 30-11-2026 (7 / 20 kt), wet and snow lower. The instructor can change them.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float DryMaxTailwindKt = 7.f;
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float DryMaxCrosswindKt = 20.f;
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float WetMaxTailwindKt = 5.f;
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float WetMaxCrosswindKt = 15.f;
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float SnowMaxTailwindKt = 0.f;
	UPROPERTY(Config, EditAnywhere, Category = "Limits (assumptions)")
	float SnowMaxCrosswindKt = 10.f;

	/** Training stays on a combination at least this long before a better preference takes over (assumption). */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float KeepMinutes = 30.f;

	/** A better preference must have been possible this long before it takes over (assumption). */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float BetterForMinutes = 15.f;

	/** A combination outside the table's wind criteria (not the hard limits) is left after this long (assumption). */
	UPROPERTY(Config, EditAnywhere, Category = "Training")
	float OutsideForMinutes = 5.f;

	/**
	 * Visibility (source: Schiphol "Flying safely in reduced visibility", 2021): reduced below 5 km or a cloud base below
	 * 1000 ft; LVP below 1500 m or 300 ft (phase A), B below 550 m or 200 ft, C below 350 m, D below 200 m. Schiphol calls these
	 * approximate; the real procedure uses RVR, here the weather's visibility stands in for it.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float GoodVisibilityM = 5000.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float GoodCloudBaseFt = 1000.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpVisibilityM = 1500.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpCloudBaseFt = 300.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpBVisibilityM = 550.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpBCloudBaseFt = 200.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpCVisibilityM = 350.f;
	UPROPERTY(Config, EditAnywhere, Category = "Visibility")
	float LvpDVisibilityM = 200.f;

	/**
	 * What LVP and a contaminated runway change. PLACEHOLDERS, not verified minima (Schiphol only says "larger spacing,
	 * fewer landings per hour"): least landing gap (NM) for LVP A, B, C, D and snow; the departure interval multiplied by;
	 * taxi speed at most (kt) in LVP C and D; crossings not with a landing nearer than (m) in LVP.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	TArray<float> LvpLandingGapNM = { 5.f, 6.f, 7.f, 8.f };
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	float SnowLandingGapNM = 6.f;
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	float LvpDepartureIntervalFactor = 1.5f;
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	float LvpCTaxiKt = 15.f;
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	float LvpDTaxiKt = 10.f;
	UPROPERTY(Config, EditAnywhere, Category = "LVP (placeholders)")
	float LvpCrossingMinFinalM = 8000.f;

	/** Braking on the rollout multiplied by, wet and snow (assumptions; the dry profile is the type's). */
	UPROPERTY(Config, EditAnywhere, Category = "Braking (assumptions)")
	float WetBrakingFactor = 0.8f;
	UPROPERTY(Config, EditAnywhere, Category = "Braking (assumptions)")
	float SnowBrakingFactor = 0.55f;

	/** Rain this heavy (the weather's rate, 0..1) or wetness above this makes the runways wet. */
	UPROPERTY(Config, EditAnywhere, Category = "Braking (assumptions)")
	float WetRainRate = 0.3f;
	UPROPERTY(Config, EditAnywhere, Category = "Braking (assumptions)")
	float WetWetness = 0.25f;

	/** Snow cover above this: contaminated. */
	UPROPERTY(Config, EditAnywhere, Category = "Braking (assumptions)")
	float SnowCover = 0.1f;
};

/** The inputs of a runway choice (Training). */
struct ATCAIRCRAFT_API FRunwayChoiceInput
{
	/** True heading of every runway end ("27" -> 267.2), from the map's runways. A missing end: number x 10. */
	TMap<FString, float> HeadingDeg;
	float WindFromDeg = 240.f;
	float WindKt = 0.f;
	EVisibilityClass Visibility = EVisibilityClass::Good;
	ELvpPhase Lvp = ELvpPhase::None;
	ERunwayCondition Condition = ERunwayCondition::Dry;
	/** 23-06 h local. */
	bool bNight = false;
	/** Within the uniform daylight period (the sun not more than about 3 degrees under the horizon). */
	bool bDaylight = true;
	/** Arrival / departure peak: L2 / S2 wanted. */
	bool bArrivalPeak = false;
	bool bDeparturePeak = false;
	/** Runways that cannot be used (closed by the operator, not in the map). */
	TSet<FString> Unavailable;
};

/** A runway choice. */
struct ATCAIRCRAFT_API FRunwayChoice
{
	/** Index into the preference list; INDEX_NONE: none. */
	int32 Preference = INDEX_NONE;
	bool bSecondArrival = false;
	bool bSecondDeparture = false;
	/** Within the table's wind criteria and visibility (a normal choice). */
	bool bInTable = false;
	/** Within the hard limits (false: RESTRICTED, the least bad one). */
	bool bWithinLimits = false;
	FString Why;
};

/** Training's waiting times between the preference in use and a better one (ATCRunwayOps::Stabilize). */
struct ATCAIRCRAFT_API FRunwayHold
{
	/** The preference in use, and since when (game seconds). */
	int32 Current = INDEX_NONE;
	float Since = 0.f;
	/** A better one seen, since when; and since when the one in use is outside the table's criteria (-1: not). */
	int32 Better = INDEX_NONE;
	float BetterSince = -1.f;
	float OutsideSince = -1.f;
};

namespace ATCRunwayOps
{
	/** Head-, tail- and crosswind on a runway of this true heading. */
	ATCAIRCRAFT_API FRunwayWind WindOn(float RunwayHeadingDeg, float WindFromDeg, float WindKt);

	/** A runway end's heading from the input, or its number x 10. */
	ATCAIRCRAFT_API float HeadingOf(const FRunwayChoiceInput& In, const FString& Runway);

	ATCAIRCRAFT_API EVisibilityClass VisibilityClass(float VisibilityM, float CloudBaseFt, const UATCRunwayOpsSettings& Settings);
	ATCAIRCRAFT_API ELvpPhase LvpPhase(float VisibilityM, float CloudBaseFt, const UATCRunwayOpsSettings& Settings);
	ATCAIRCRAFT_API ERunwayCondition Condition(bool bSnowing, float SnowCover, float Wetness, float RainRate, const UATCRunwayOpsSettings& Settings);

	/** The hard limits for this surface. */
	ATCAIRCRAFT_API void Limits(ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings, float& OutMaxTailKt, float& OutMaxCrossKt);

	/** Braking multiplied by on this surface. */
	ATCAIRCRAFT_API float BrakingFactor(ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings);

	/** Least landing gap (NM) for the weather; 0: no extra (the normal atc.MinLandingGapNM). */
	ATCAIRCRAFT_API float LandingGapNM(ELvpPhase Lvp, ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings);

	/** Most taxi speed (kt) for the weather; 0: no cap. */
	ATCAIRCRAFT_API float TaxiCapKt(ELvpPhase Lvp, const UATCRunwayOpsSettings& Settings);

	/** Two runway ends parallel (within 10 degrees, the same way). */
	ATCAIRCRAFT_API bool IsParallel(const FRunwayChoiceInput& In, const FString& A, const FString& B);

	/**
	 * Training: the first preference of the table that fits the time of day and visibility and whose wind is within the
	 * table's criteria (L1/S1 and, in a peak, L2/S2), none of its runways unavailable. In poor visibility the table may be set
	 * aside: the best by wind, LVP D one landing and one takeoff runway, two landing runways only parallel. None within the
	 * criteria: the best one within the hard limits (outside the table); none within those either: the one with the least
	 * tailwind, marked RESTRICTED. In a peak the second runways only where the wind allows them.
	 */
	ATCAIRCRAFT_API FRunwayChoice ChooseTraining(const TArray<FRunwayPreference>& Table, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings);

	/**
	 * Training's stability: Best (ChooseTraining now) or the one in use (Still: Check of Hold.Current now). Away at once when the
	 * one in use is outside the hard limits or a runway of it is gone; outside the table's criteria for OutsideForMinutes: the
	 * best one of the table; a better preference only once it has been better for BetterForMinutes and the one in use has had
	 * KeepMinutes. Updates Hold (a new Current from Now).
	 */
	ATCAIRCRAFT_API FRunwayChoice Stabilize(const TArray<FRunwayPreference>& Table, const FRunwayChoice& Best, const FRunwayChoice& Still, float Now, FRunwayHold& Hold,
		const UATCRunwayOpsSettings& Settings);

	/** The same check for one preference: in the table, within the hard limits, and why not. */
	ATCAIRCRAFT_API FRunwayChoice Check(const TArray<FRunwayPreference>& Table, int32 Index, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings);

	/** Within the hard limits on all of these runways, and the worst of them for the log. */
	ATCAIRCRAFT_API bool WithinLimits(const TArray<FString>& Runways, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings, FString* OutWorst = nullptr);

	/** Local hour at Schiphol (CET / CEST, the EU's last-Sunday rule) for a UTC time. */
	ATCAIRCRAFT_API float LocalHour(const FDateTime& UTC);

	/**
	 * B6: how far a landing rolls from touchdown until it can turn off at ExitKt: a few seconds of spoilers and nose-down at
	 * touchdown speed, then braking at DecelMs2 (cm).
	 */
	ATCAIRCRAFT_API float StoppingDistanceCm(float TouchdownKt, float ExitKt, float DecelMs2, float DelaySeconds = 4.f);

	/** The planned braking of a type (m/s2) before the surface: about a medium autobrake, heavier ones a little gentler (assumption, not a certified figure). */
	ATCAIRCRAFT_API float PlannedDecelMs2(bool bHeavy);

	ATCAIRCRAFT_API const TCHAR* Name(ERunwayMode Mode);
	ATCAIRCRAFT_API const TCHAR* Name(ELvpPhase Phase);
	ATCAIRCRAFT_API const TCHAR* Name(EVisibilityClass Visibility);
	ATCAIRCRAFT_API const TCHAR* Name(ERunwayCondition Condition);
}
