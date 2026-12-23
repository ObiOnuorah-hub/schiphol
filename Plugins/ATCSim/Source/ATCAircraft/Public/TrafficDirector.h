#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GameplayTagContainer.h"
#include "AircraftTypeData.h"
#include "RunwayOps.h"
#include "TrafficDirector.generated.h"

class AATCAircraft;
class ATaxiRoute;
class UAircraftTypeData;
class UTrafficMixData;
class UStaticMeshComponent;
struct FStreamableHandle;
struct FTaxiGraphRunway;
class UTaxiGraphData;

/** A gate in the traffic program: its stand, how arrivals get there and where departures go. */
USTRUCT(BlueprintType)
struct ATCAIRCRAFT_API FTrafficGate
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag Stand;

	/** From the landing runway exit to the stand. Empty = no arrivals here, only aircraft parked at the start. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag ArrivalRoute;

	/**
	 * From another runway's exit to the stand, for a late sidestep: the aircraft flies the final of ArrivalRoute's runway
	 * and turns onto this one's runway short of the threshold (Schiphol: from the 27 final to the Oostbaan, 22). Empty = never.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag SidestepArrivalRoute;

	/**
	 * Wide-body gates: the arrival over the narrow-bodies' early runway exit, for wide-body types that brake as short
	 * (UAircraftTypeData::EarlyRunwayExitShare: the 787 always, the A350 now and then). Empty = every type takes ArrivalRoute.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag EarlyExitArrivalRoute;

	/**
	 * Narrow-body gates: the arrival over the far (wide-body) exit. When its own exit is taken a landing rolls on to this one
	 * (made by ATC.AddLateExits). Empty = its own exit only.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag LateExitArrivalRoute;

	/**
	 * Every gate: the arrival over the last exit, at the end of the runway (made by ATC.AddEndExits). When its own exit and
	 * the others are taken a landing rolls on to the end instead of going around (user 01-12-2026). Empty = none.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag EndExitArrivalRoute;

	/** From the end of the pushback to the departure runway. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag DepartureRoute;

	/** Empty = the stand's first pushback option. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FGameplayTag PushbackOption;

	/** Wide-body gate (code E): 787, 777, A350. Otherwise code C: A320, 737. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bWideBody = false;

	/**
	 * The parked aircraft of the map itself (static or skeletal meshes) that stand on this gate, normally one. When the
	 * traffic starts, an aircraft of ParkedType with a callsign of ParkedAirline takes their place (they are hidden), and departs.
	 * That is ParkedModelShare of the gates; at the others the models are only hidden.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Parked model")
	TArray<TObjectPtr<AActor>> ParkedModels;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Parked model")
	TSoftObjectPtr<UAircraftTypeData> ParkedType;

	/** ICAO airline of the parked model (KLM, DAL, ...): the callsign, and with it the livery. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Parked model")
	FString ParkedAirline;
};

/**
 * A runway combination of the airport (Schiphol: "27 landing, 24 and 36L departing"): the landing runway, and for the
 * gates that depart from one runway in the map's own plan, the runway they take in this combination. The routes are
 * found by name: Route.EHAM.D7.Arr27 -> Route.EHAM.D7.Arr06 (made by ATC.AddRunwayRoutes).
 */
USTRUCT(BlueprintType)
struct ATCAIRCRAFT_API FRunwayCombination
{
	GENERATED_BODY()

	/** For the log and atc.Runways: "27/24". */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString Name;

	/** The landing runway: "27". */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString Arrival;

	/** Departure runway by the gate's own one (its DepartureRoute): "24" -> "36L". A runway that is not in here stays; a gate without a route to the new one keeps its own. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	TMap<FString, FString> Departures;

	/** A second landing runway at the same time (the peak hour: 18R and 18C), the landings in turn. Empty: one. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	FString SecondArrival;

	/** Only in the peak hours (PeakHours), not in the rotation or by the wind. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Runways")
	bool bPeak = false;

	/** Phase 3 (Training): a row of the preference table (index into UATCRunwayOpsSettings::Preferences); INDEX_NONE: the showcase list. */
	int32 Preference = INDEX_NONE;
	/** With the row's second landing / takeoff runway (a peak). */
	bool bSecondDeparture = false;
	/** Phase 3: the user-requested dual-arrival demonstration (18R + 36C, departures 24 + 18L): only by hand, with a warning. */
	bool bDemo = false;
};

/** Something the operator should know (UOperatorSubsystem): who, and what. */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnDirectorNote, FName /*Callsign*/, const FString& /*Text*/);

/** The clearance an aircraft waits for: the button on its strip (ATowerStripPanel). */
UENUM(BlueprintType)
enum class EATCClearance : uint8
{
	None,
	/** At the gate, the pushback asked for. */
	Pushback,
	/** Pushed back, ready for taxi. */
	Taxi,
	/** Holding short of a runway it crosses. */
	Cross,
	/** At the holding point of its departure runway: line up and wait. */
	LineUp,
	/** Lined up and waiting, or at the holding point when it lines up and goes in one (with AUTO). */
	Takeoff,
	/** On final. */
	Land
};

/**
 * Runs an airport's traffic on its own, the way a real day looks from the tower: arrivals roll out on the landing
 * runway, take the exit and taxi to a free gate; after the turnaround they push back, taxi to the departure runway,
 * line up and take off. With bAutoClearances a simulated colleague gives the runway crossing and line-up
 * clearances (one departure per runway at a time); without it the trainee gives every clearance (ATC.Cmd ... Continue).
 */
UCLASS(Blueprintable)
class ATCAIRCRAFT_API ATrafficDirector : public AActor
{
	GENERATED_BODY()

public:
	ATrafficDirector();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	TArray<FTrafficGate> Gates;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	TObjectPtr<UTrafficMixData> TrafficMix;

	/**
	 * The runway combinations, in the order of the rotation. There is no weather (user 08-12-2026): every
	 * atc.RunwayRotationMinutes (5) the next one takes over, so every runway gets traffic. With atc.RunwayRotationMinutes 0
	 * they change with the wind (user 30-11-2026): a combination stays as long as no runway of it has more than MaxTailwindKt
	 * tailwind or MaxCrosswindKt crosswind, then the one with the most headwind takes over (the first one in light wind).
	 * Only combinations whose landing runway is in the taxi network count. atc.Runways <name> chooses one by hand.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Runways")
	TArray<FRunwayCombination> RunwayCombinations;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Runways", meta = (ClampMin = "0"))
	float MaxTailwindKt = 7.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Runways", meta = (ClampMin = "0"))
	float MaxCrosswindKt = 20.f;

	/**
	 * Start on plain Play (EHAM: on, set with ATC.TrafficOnPlay). Off: only a scenario, ATC.TrafficDirector start or
	 * Blueprint starts it. A scenario with its own traffic stops it and clears the airport first.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bStartOnBeginPlay = false;

	/**
	 * At the start one departure at every spawn point of the map (EHAM: the queues for 36L and 24), just before the
	 * holding point: the first takeoffs come within minutes instead of after the first turnarounds.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bDeparturesAtStart = true;

	/** How far before the holding point those first departures start. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "m", EditCondition = "bDeparturesAtStart"))
	float StartDepartureBeforeHoldM = 400.f;

	/** Share of the gates with an aircraft on it when the traffic starts (21-12-2026: 0.85, user: "make Schiphol look very busy"). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0", ClampMax = "1"))
	float InitialOccupancy = 0.85f;

	/**
	 * At most this many aircraft at the gates when the traffic starts, the parked models that come to life included. Each one
	 * ticks: with every stand of Schiphol a gate (183), InitialOccupancy alone would give about 110 (user 08-12-2026: max 40;
	 * 21-12-2026: "make sure there are aircraft, make Schiphol look very busy": 80).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0"))
	int32 MaxInitialAircraft = 80;

	/**
	 * Schiphol handles up to about 70 an hour on two landing runways; 30 on the one here keeps the game smooth and still
	 * busy (user 23-11-2026: "keep it at 30"; 21-12-2026: busy, 40, and with 18R and 18C both landing 68 an hour).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0"))
	float ArrivalsPerHour = 40.f;

	/**
	 * The peak hours by the clock (local hours, from-to; user 09-12-2026): the peak combination (land 18R and 18C, depart
	 * 24 and 18L) and PeakArrivalFactor times the landings. atc.PeakHour forces it on or off.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	TArray<FVector2D> PeakHours = { FVector2D(7.f, 10.f), FVector2D(16.f, 19.f) };

	/** In the peak hours this many times ArrivalsPerHour (over two landing runways). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "1"))
	float PeakArrivalFactor = 1.7f;

	/** Whether it is a peak hour now, or this many seconds from now (PeakHours, atc.PeakHour). */
	bool IsPeakHour(float Later = 0.f) const;

	/** The runway combination at this game time: the peak in the peak hours, else the rotation (RotationAt). */
	int32 CombinationAt(float Time) const;

	/**
	 * The stands of the cargo platforms, by how their tag starts (Schiphol: R and S). Freighters only go there and passenger
	 * aircraft never do (user 25-11-2026: a cargo 747 stood at passenger gate D10).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	TArray<FString> CargoStands = { TEXT("Stand.EHAM.R"), TEXT("Stand.EHAM.S") };

	/**
	 * Share of the small arrivals (code C) to a gate with a SidestepArrivalRoute that sidestep there late. Off: all
	 * landings stay on their own runway (user 23-11-2026: "remove the approach to runway 22").
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0", ClampMax = "1"))
	float SidestepShare = 0.f;

	/**
	 * Share of the map's parked models that come to life when the traffic starts (EHAM has 59). Each one is an aircraft
	 * that ticks, claims taxiways and pushes back later, so fewer is smoother. The others are taken away (hidden) and
	 * their gates are free for arrivals; StopTraffic puts them back. Spread evenly: 0.5 is every other one. 21-12-2026: all
	 * of them (busy; within MaxInitialAircraft)
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0", ClampMax = "1"))
	float ParkedModelShare = 1.f;

	/**
	 * Time at the gate before pushback, min and max. Real turnarounds take 45-90 minutes; compressed for training. 21-12-2026:
	 * 20 to 60 minutes instead of 4 to 8, so the gates stay full (busy): at 40-68 landings an hour some 35 stand at the gates
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FVector2D TurnaroundSeconds = FVector2D(1200.f, 3600.f);

	/**
	 * The aircraft that took the place of the map's parked models push back somewhere in this time after the start:
	 * a few at a time, not all of them at once.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FVector2D ParkedModelDepartureSeconds = FVector2D(30.f, 3600.f);

	/** A simulated colleague gives crossing and line-up clearances. Off = the trainee does it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bAutoClearances = true;

	/** Reaction time of that colleague, min and max. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FVector2D ClearanceDelaySeconds = FVector2D(6.f, 20.f);

	/** One departure per runway in this time (line-up, roll, out of the way). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "s"))
	float DepartureIntervalSeconds = 80.f;

	/**
	 * Departure management, like the start-up times of a CDM system: no more than this many departures push back and taxi
	 * to one runway at a time; the next one stays at its gate a little longer. 0 = no limit.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "0"))
	int32 MaxDeparturesTaxiing = 5;

	/**
	 * The traffic changes over the day with the simulation clock (when a scenario or ATC.Time set it; else it is an ordinary
	 * afternoon): mornings European and KLM, evenings long-haul, at night few passenger flights and more cargo.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bTimeOfDayTraffic = true;

	/** How much more often an airline goes to the piers it uses at Schiphol than to another one that fits. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (ClampMin = "1"))
	float OwnPierPreference = 8.f;

	/** Boarding completed, then the doors close and the vehicles leave: this long before the pushback, min and max. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	FVector2D DoorsClosedSeconds = FVector2D(25.f, 50.f);

	/** Seconds lined up before the takeoff roll. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "s"))
	float LineUpSeconds = 12.f;

	/**
	 * Speed of an arrival when it turns off the runway onto its arrival route, at the end of the rollout. The landing
	 * reserves room to brake from it, so a lower speed lets landings follow each other closer.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	float ArrivalSpeedKt = 30.f;

	/** Arrivals fly the final approach and land. Off: they appear on the runway at the end of the rollout. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	bool bVisibleLandings = true;

	/**
	 * Where landings touch down, from the threshold, by runway end (m): on the aiming point markings of the map (measured by
	 * ATC.CheckRoutes in the paint). For landings over planned routes (atc.FixedArrivalRoutes 0); a runway end that is not
	 * in here: the ICAO aiming point (400 m, 300 m on a runway under 2.4 km).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic")
	TMap<FString, float> TouchdownFromEndM;

	/** A landing keeps its runway closed for crossings this long: final approach and rollout. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "s"))
	float LandingRunwaySeconds = 120.f;

	/** No crossing clearance while a landing on that runway is closer than this on final (and nothing on the runway itself). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "m"))
	float CrossingFinalM = 5000.f;

	/** No takeoff or line-up clearance while a landing on that runway is closer than this on final. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "m"))
	float DepartureFinalM = 8000.f;

	/** AUTO: a landing whose runway is still taken this close to touchdown goes around. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "m"))
	float LandingGoAroundM = 500.f;

	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	void StartTraffic();

	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	void StopTraffic();

	UFUNCTION(BlueprintPure, Category = "ATC|Traffic")
	bool IsRunning() const { return bRunning; }

	/** The runway of the taxi graph with this end (36L); null when it has none. */
	static const FTaxiGraphRunway* FindGraphRunway(const UTaxiGraphData* Graph, const FString& End);

	/** Its body (nose, middle, tail) over the runway strip (half width + 10 m, 30 m past the ends) and below 30 m. */
	static bool IsOverRunway(const AATCAircraft* Aircraft, const FTaxiGraphRunway& Runway);

	/**
	 * Police helicopters on a runway (user 21-12-2026, "check runway occupancy ... after leaving the runway, release its
	 * occupancy reservation"): why Runway (both ways) is not free for Helicopter now (empty: free), its claim while it
	 * hovers over it or takes off from it, and the release once it is off it again. Airliners see a claimed runway as busy.
	 */
	FString RunwayBusyForHelicopter(FName Helicopter, const FString& Runway, float FinalM);
	void ClaimRunwayForHelicopter(FName Helicopter, const FString& Runway);
	void ReleaseRunwayForHelicopter(FName Helicopter);

	/** One line per gate and the runway queue, for ATC.TrafficDirector status. */
	FString Describe() const;

	/** The runway combination in use now (nullptr: the map's own routes, no combinations). */
	const FRunwayCombination* GetRunwayCombination() const;

	/** The runway the landings use now: the combination's, or the one before while departures still go the other way on it. */
	const FString& GetArrivalRunway() const { return ArrivalRunway; }
	const FString& GetSecondArrivalRunway() const { return SecondArrivalRunway; }

	/** The runway ends in use now (for the runway lights): landing on, and taking off from (the combination and every departure on its way). */
	void GetRunwaysInUse(TSet<FString>& OutLanding, TSet<FString>& OutTakeoff) const;

	/** The same runway the other way: "24" -> "06", "36L" -> "18R", "18C" -> "36C". */
	static FString OtherWay(const FString& Runway);

	/**
	 * Which combination to use for this wind (true direction it comes from). Current stays while it is within the limits;
	 * else the usable one with the most headwind on its landing runway; none usable: the least tailwind. Available: per
	 * combination, whether its routes are there. INDEX_NONE when none is available.
	 */
	static int32 ChooseRunwayCombination(const TArray<FRunwayCombination>& Combinations, const TArray<bool>& Available, int32 Current,
		float WindKt, float WindFromDeg, float MaxTailwindKt, float MaxCrosswindKt, const TArray<FString>& OwnDepartureRunways);

	/** The same route for another runway: Route.EHAM.D7.Arr27 + "06" -> Route.EHAM.D7.Arr06 (none: an empty tag). */
	static FGameplayTag ForRunway(const FGameplayTag& Route, const FString& Runway);

	/** The same strip of asphalt the other way round: "24" and "06", "36L" and "18R"; not "36L" and "18C". */
	static bool IsSameRunwayOtherWay(const FString& A, const FString& B);

	/** The clearance this aircraft waits for now (user 30-11-2026: the trainee gives them on the strip panel). */
	static EATCClearance PendingClearance(const AATCAircraft* Aircraft);

	/** On the button: PUSH, TAXI, CROSS, LINE UP, TAKE OFF, LAND (empty for none). */
	static FString ClearanceLabel(EATCClearance Clearance);

	/** Gives the clearance it waits for, with the radio call. False: it waits for none. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	bool GiveClearance(AATCAircraft* Aircraft);

	/**
	 * AUTO on: a simulated colleague gives every clearance (what waits now gets its clearance too). Off: the trainee
	 * gives them; new departures wait for PUSH, TAXI, LINE UP and TAKE OFF, landings need LAND before 1 km to touchdown.
	 */
	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	void SetAutoClearances(bool bAuto);

	/**
	 * Every half second while the traffic runs: landings get their clearance at 4 km with AUTO, without AUTO they go
	 * around at 1 km when they have none; with AUTO also the pushbacks, taxis and takeoffs that wait from before.
	 */
	void UpdateClearances();
	/** Those cleared onto a runway (RunwayUsers): seen on it, and out again once they left it (or after 3 minutes). */
	void UpdateRunwayUsers();

	/**
	 * A tow from a hangar back to a gate (UHangarTowSubsystem, 22-12-2026): a free gate for Type (a wide-body gate for code E
	 * and up, else a narrow-body one; cargo stands for freighters only), the airline's own pier first. Kept for Callsign from
	 * now on. Invalid: none free (OutWhy).
	 */
	FGameplayTag KeepGateForTow(FName Callsign, const UAircraftTypeData* Type, FString* OutWhy = nullptr);
	/** The aircraft of that tow stands at the hangar now: its gate's stand is its own from now on (as for an arrival). */
	void StartTowIn(AATCAircraft* Aircraft);
	/** Towed onto its gate: the turnaround starts, and it departs later like every other aircraft there. */
	void TowedOntoGate(AATCAircraft* Aircraft);
	/** The tow did not come after all: its gate is free again. */
	void DropTowGate(FName Callsign);
	/** The class the traffic's aircraft are made of (the traffic mix's). */
	TSubclassOf<AATCAircraft> GetAircraftClass() const;

	// --- The operator (UOperatorSubsystem, 22-12-2026) ---

	/**
	 * Closes a runway (both ways: "24" closes 06/24) or opens it again. Closed: no line-up, takeoff or landing on it. A landing
	 * still more than ClosedRunwayCommittedM out goes around, a closer one lands (committed), one lined up takes off. Departures
	 * that taxi there wait at the holding point; the combinations that use it are not chosen. Crossings stay possible.
	 */
	void SetRunwayClosed(const FString& Runway, bool bClosed);
	bool IsRunwayClosed(const FString& Runway) const;
	const TSet<FString>& GetClosedRunways() const { return ClosedRunways; }

	/** A landing this close (or closer) when its runway closes lands anyway. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Runways", meta = (Units = "m"))
	float ClosedRunwayCommittedM = 2000.f;

	/** Whether this combination lands or departs on a closed runway. */
	bool UsesClosedRunway(int32 Combination) const;

	/** This departure takes Runway ("18L") instead of its combination's from its next planning on; empty: none any more. */
	void SetDepartureRunway(FName Callsign, const FString& Runway);
	FString GetDepartureRunway(FName Callsign) const { return DepartureRunwayFor.FindRef(Callsign); }

	/**
	 * The simulated colleague leaves this aircraft at its holding point (the taxi demo stops there): no automatic line-up
	 * clearance; the trainee or the operator gives it (GiveClearance). Crossings on its way are cleared as usual.
	 */
	void SetHoldAtHoldingPoint(FName Callsign, bool bHold);

	/**
	 * A departure parked on this gate now (the operator's scenarios): Type and Airline (nullptr / empty: as the traffic picks),
	 * Callsign (none or in use: a new one). It departs by itself after DepartAfterSeconds (below 0: only with DepartNow).
	 * False and OutWhy when the gate is not free or the type does not fit.
	 */
	bool SpawnParkedNow(FGameplayTag Stand, UAircraftTypeData* Type, const FString& Airline, FName Callsign, float DepartAfterSeconds,
		FName* OutCallsign = nullptr, FString* OutWhy = nullptr);

	/** Landings an hour from now on (the operator's density); from 0 to more the next one is planned at once. */
	void SetArrivalsPerHour(float PerHour);

	/** The runway combination chosen again now (after atc.Runways, atc.PeakHour or a closure changed), not at the next 10 s. */
	void RefreshRunways() { UpdateRunwayCombination(); }

	/** Phase 3 (C1): Training (Schiphol's preference table) or Showcase (the rotation, a demonstration): atc.RunwayMode, else the settings. */
	static ERunwayMode GetRunwayMode();

	/** Why the runways in use were chosen ("preference 2", "showcase ...", "outside the table: ...", "RESTRICTED: ..."). */
	const FString& GetRunwayChoiceWhy() const { return RunwayChoiceWhy; }

	/** The combination in use is outside the wind limits (none better) or a demonstration: shown as restricted. */
	bool IsRunwayChoiceRestricted() const { return bRunwaysRestricted; }

	/** Runway changes still going on: landings held, aircraft finishing on the runways of the combination before. "stable": none. */
	FString GetTransitionStatus() const;
	bool IsInTransition() const;

	/** Aircraft on final (not yet down) and departures on their way (not yet off), by runway: "18R 3, 18C 2". */
	FString GetQueues(int32* OutArrivals = nullptr, int32* OutDepartures = nullptr) const;

	/** A warning for a hand-chosen combination (the dual-arrival demo); empty: none. */
	FString CombinationWarning(const FString& Name) const;

	/** The runways' true headings from the map ("27" -> 267.x), for the wind. */
	const TMap<FString, float>& GetRunwayHeadings() const { return RunwayHeadings; }

	/** The input of a Training choice now: wind, visibility, time of day, peak, runways that cannot be used. */
	FRunwayChoiceInput MakeChoiceInput() const;

	/** The runways a combination uses: its landing runways and the departure runways of the gates. */
	TArray<FString> RunwaysOf(int32 Combination) const;

	/** Within the hard wind limits of the runway condition (UATCRunwayOpsSettings) on all its runways; else the worst one. */
	bool IsWithinWindLimits(int32 Combination, FString* OutWorst = nullptr) const;

	/**
	 * How close (m) a climb-out from DepartureRunway (10 km on from its far end) comes to the final of ArrivalRunway (15 km
	 * before its threshold). Under DeparturePathFinalSpacingM the departure waits while a landing is on that final.
	 */
	static float DeparturePathToFinalM(const UTaxiGraphData* Graph, const FString& DepartureRunway, const FString& ArrivalRunway);

	/** See DeparturePathToFinalM: 2 km (an assumption, not a verified Schiphol figure). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic|Runways")
	float DeparturePathFinalSpacingM = 2000.f;

	/** Whether this combination (atc.Runways name, or "Peak") can be used now; else OutWhy (no routes, a closed runway). */
	bool CanUseCombination(const FString& Name, FString* OutWhy = nullptr) const;

	/** A departure of this director, still parked at its gate: it pushes back now (boarding done; the path checks as usual). */
	bool DepartNow(FName Callsign, FString* OutWhy = nullptr);

	/**
	 * One landing now: to Stand (invalid: a free gate) on Runway (empty: the one in use), of Type with Callsign or one of Airline
	 * (null or empty: the traffic mix). False and OutWhy when the gate is taken, the runway closed or no way could be planned.
	 */
	bool SpawnArrivalNow(FGameplayTag Stand, const FString& Runway, UAircraftTypeData* Type, const FString& Airline, FName Callsign = NAME_None,
		FName* OutCallsign = nullptr, FString* OutWhy = nullptr, bool bPriority = false);

	/**
	 * The swept area of a pushback: Aircraft (wingspan, length and tail of its type) along Push, tail first, every 2 m, against
	 * every other aircraft on the ground, MarginCm to spare. Empty: clear; else who is in the way and where.
	 */
	FString CheckPushbackClearance(const AATCAircraft* Aircraft, const ATaxiRoute* Push, float MarginCm = 300.f) const;

	/**
	 * The same for an aircraft of Type that is not there yet (Self: one to leave out, may be null); ATC.CheckAllGates.
	 * bStaticOnly: only what stays there (buildings, jet bridges, masts), not the vehicles, helicopters and aircraft of the moment.
	 */
	FString CheckPushbackClearanceFor(const UAircraftTypeData* Type, const ATaxiRoute* Push, const AActor* Self, float MarginCm = 300.f, bool bStaticOnly = false) const;

	/**
	 * Whether a landing this far out (m to its threshold, at this approach speed) leaves room for a crossing that takes
	 * CrossingSeconds: not inside MinFinalM, and its time to the threshold at least the crossing plus MarginSeconds (Phase 2 B5).
	 */
	static bool LeavesCrossingSlot(float ToGoM, float LandingSpeedCms, float CrossingSeconds, float MinFinalM, float MarginSeconds, float* OutEtaSeconds = nullptr);

	/** The types of the traffic mix that may come to this gate, as PickType chooses among them (Phase 2, ATC.CheckAllGates). */
	TArray<UAircraftTypeData*> GetGateTypes(int32 Gate) const;

	/** The gate of a stand (Stand.EHAM.D57); INDEX_NONE when it is none. */
	int32 FindGate(FGameplayTag Stand) const;
	/** The widest wing (m) that fits on this gate's stand (GetLargestSpanM); 0: not a gate. */
	float GetLargestSpanOnStand(const FGameplayTag& StandTag) const { const int32 Gate = FindGate(StandTag); return Gate == INDEX_NONE ? 0.f : GetLargestSpanM(Gate); }

	/** Whether a gate has an aircraft or one on its way to it. */
	bool IsGateTaken(int32 Gate) const;

	/** What the operator should know: a pushback that waits for an aircraft in its way, a landing sent around for a closed runway. */
	FOnDirectorNote OnNote;

private:
	TSet<FString> ClosedRunways;
	TSet<FName> HoldAtHoldingPoint;
	TMap<FName, FString> DepartureRunwayFor;
	/** RunwayCombinations index that is available and not closed. */
	bool IsUsableCombination(int32 Index) const;
	/** The departure route of this aircraft from its gate: its own runway (SetDepartureRunway) or DepartureRouteOf. */
	FGameplayTag DepartureRouteFor(FName Callsign, int32 Gate) const;
	/** SpawnArrival without the schedule: one landing, the gate, type and airline given or chosen. */
	bool SpawnOneArrival(int32 ForcedGate, UAircraftTypeData* ForcedType, const FString& ForcedAirline, FName ForcedCallsign, FName* OutCallsign, FString* OutWhy);

	void ScheduleArrival();
	void SpawnArrival();

	/** Looks at the wind and changes the runway combination when it has to. */
	void UpdateRunwayCombination();

	/** The departure route of a gate in the combination in use (its own when there is none for it). */
	FGameplayTag DepartureRouteOf(int32 Gate) const;

	/** An arrival route of a gate (ArrivalRoute, the early or late exit one) for the landing runway in use; empty if there is none. */
	FGameplayTag ArrivalRouteOf(const FGameplayTag& OwnRoute) const;

	/** The routes of the gate's arrivals, any runway: Route.EHAM.D7.* with .Arr in it. */
	bool IsArrivalOf(int32 Gate, const FGameplayTag& Route) const;

	/** Index in RunwayCombinations, INDEX_NONE = the map's own routes. */
	int32 RunwayCombination = INDEX_NONE;

	/** Per combination: its routes are in the map. */
	TArray<bool> CombinationAvailable;

	/** The landing runway in use (GetArrivalRunway). */
	FString ArrivalRunway;
	/** The second one at the same time (peak hour), else empty; and which of the two the next landing gets. */
	FString SecondArrivalRunway;
	bool bNextOnSecond = false;
	/** The runway of the landing being spawned now (ArrivalRouteOf); empty: ArrivalRunway. */
	FString SpawnRunway;
	/** SpawnArrivalNow for an emergency: first in the spawn queue. */
	bool bSpawnPriority = false;

	/** The last combination with those landings: its departures go on while the landings wait to change (DepartureRouteOf). */
	int32 LandingCombination = INDEX_NONE;

	/** When the traffic started: the rotation counts from here. */
	float RotationStart = 0.f;

	/** The combination of the rotation at this time (INDEX_NONE without the rotation). */
	int32 RotationAt(float Time) const;

	/**
	 * Minutes from pushback to takeoff from this gate's stand to this runway (end, "36L"): 5.3 + 3.33 per km in a straight
	 * line to its threshold (fit over 114 departures of the live runs, 08-12-2026).
	 */
	float ExpectedTaxiMinutes(int32 Gate, const FString& Runway) const;

	/**
	 * The rotation planned ahead: a departure from this gate to this runway would keep coming landings the other way waiting
	 * (they change only once it is off) longer than half of their block (a 36L departure from the cargo platform in 06/36L
	 * kept 18R's 15 minutes on 27, live run 08-12-2026).
	 */
	bool HoldsComingLandings(int32 Gate, const FString& Runway) const;

	/** A departure for the other way of this runway that is on its way there, or took off less than 90 s ago (a landing would meet it). */
	FName DepartsAgainst(const FString& Arrival) const;
	/** Phase 3: an aircraft landing (on final or rolling out) on this runway the other way; NAME_None if none. */
	FName LandsAgainst(const FString& Arrival) const;
	/** Phase 3: runway ends outside the hard wind limits that the combination in use does not use (refreshed in UpdateRunwayCombination). */
	TSet<FString> WindBlockedEnds;

	/**
	 * Phase 3 (user 23-12-2026): a departure still on its way to a runway in WindBlockedEnds holds position, gets a route planned
	 * from where it stops to a departure runway of the combination in use and taxis on over it once the taxi network knows it.
	 * Not one waiting at a stop bar, crossing a runway or past its holding point, nor one with a stop bar within its braking
	 * distance (it would pass it without a clearance): it waits until it can. Each departure is planned once; without a way it
	 * taxis on and is held at its holding point as before. Called every 0.5 s (UpdateClearances).
	 */
	void RerouteWindBlocked();
	struct FReroute
	{
		TWeakObjectPtr<ATaxiRoute> Route;
		FString Runway;
		float Since = 0.f;
		bool bWaitLogged = false;
	};
	TMap<FName, FReroute> Reroutes;
	TSet<FName> RerouteTried;

	/** Training peak chosen by the operator (atc.PeakHour 1) at night: the day table instead of the night table (user 23-12-2026). */
	bool NightTableSetAside() const;

	/** The last one DepartsAgainst named in the log (once per aircraft). */
	FName HeldBy;

	/** Departures on their way (pushed back, or in the queue at the start) -> their runway ("24"); out once they take off. */
	TMap<FName, FString> DepartingTo;

	/** Phase 3: the Training choice (with its waiting times), the index of the combination. */
	int32 ChooseTrainingCombination();

	/**
	 * Phase 2 open point 4 (user 23-12-2026): a gate whose parking heading (the map's stand data) is 5 to 30 degrees off its
	 * painted lead-in line is turned onto that line at the start of the traffic, the main gear on the line as far along as it
	 * was (C16: the paint and the neighbours point 25 degrees off the data). The map itself is not changed (atc.AlignStands 0:
	 * as the map has it).
	 */
	void AlignStandsToLeadIns();
	int32 FindTrainingCombination(int32 Preference, bool bSecondArrival, bool bSecondDeparture) const;

	/** Phase 3: a departure from this runway flies towards an arrival on final for a parallel runway the other way; who. */
	FString OppositeApproachConflict(const FString& DepartureRunway) const;

	TMap<FString, float> RunwayHeadings;
	/** MakeChoiceInput at the last look (UpdateRunwayCombination, every 10 s): the wind checks between two looks use it. */
	FRunwayChoiceInput ChoiceInput;
	TArray<FString> OwnDepartureRunways;
	FString RunwayChoiceWhy;
	bool bRunwaysRestricted = false;
	FRunwayHold Hold;
	FString ShowcaseSkipLogged;

	/** Runway ("24") -> the last takeoff from it: who, and when it began. */
	TMap<FString, TPair<FName, float>> LastTakeoff;
	void Depart(FName Callsign);
	void TryClear(FName Callsign, FString StopName);

	UFUNCTION()
	void HandleAircraftEvent(AActor* Aircraft, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	UFUNCTION()
	void HandleSpawned(AATCAircraft* Aircraft, FName Callsign);

	/**
	 * Step C: a departure's whole way (pushback, taxi, holding point, line-up) is planned as soon as it stands at its gate:
	 * PrePlan holds them, PrePlanNext plans one every quarter second (no hitch with 40 parked at the start). Depart plans
	 * again only when the runway changed by then; after the pushback never.
	 */
	void PrePlanNext();
	TArray<FName> PrePlan;
	FTimerHandle PrePlanTimer;

	/** A free gate (no aircraft, nothing on the way to it), optionally one that has an arrival route. INDEX_NONE = all taken. */
	int32 PickFreeGate(bool bNeedArrivalRoute, const TSet<int32>& Skip = TSet<int32>());

	/**
	 * Where an aircraft of Type stands every 2 m along Route from FromCm to ToCm (negative: that far before the end), and
	 * along the route's parallel lanes too: like the movement, main gear on the line and nose gear a wheelbase further
	 * (on a pushback a wheelbase back towards the stand).
	 */
	static void AddPoses(const ATaxiRoute* Route, float FromCm, float ToCm, const UAircraftTypeData* Type, bool bTailFirst, TArray<FTransform>& OutPoses);

	/** The aircraft on a stand that an aircraft of Type would touch somewhere in these poses; nullptr = the way is free. */
	const AATCAircraft* FindInTheWay(const AActor* Self, const UAircraftTypeData* Type, const TArray<FTransform>& Poses) const;

	/**
	 * Where the traffic on its way will taxi on the platforms, in order: a departure from its pushback (out once it takes off),
	 * an arrival from its gate choice (out once it is on the stand).
	 */
	TMap<FName, TArray<FTransform>> TaxiWays;

	/** One of TaxiWays that will come the other way over these taxi poses (head on, nobody can pass); None = none. */
	FName FindOncoming(const AActor* Self, const TArray<FTransform>& Way) const;

public:
	/** A stand of a cargo platform (CargoStands): freighters only. */
	bool IsCargoGate(int32 Gate) const;

private:

	/**
	 * Another gate whose stand overlaps this one's (closer than 30 m, Schiphol's MARS stands: one wide-body or two
	 * narrow-bodies on the same place) has an aircraft or one on its way to it: this one is not used meanwhile.
	 */
	bool IsSharedStandTaken(int32 Gate);

	/** Per gate the gates whose stands overlap its own (IsSharedStandTaken); made when it is first needed. */
	TArray<TArray<int32>> SharedStands;

	/**
	 * Phase 2 open point 3 (user 23-12-2026, "Doe alles"): room beside the aircraft on the neighbouring stands now. False when
	 * this type parked on Gate would touch (wing, tail, fuselage) an aircraft parked on or coming to a stand within 120 m, both
	 * on their stop marks (as ATC.CheckAllGates measures it). PickType leaves such types out.
	 */
	bool WingRoomFor(int32 Gate, const UAircraftTypeData* Type, FString* OutWhy = nullptr);
	TArray<TArray<int32>> NearGates;
	int32 NeighbourTypesLeftOut = 0;
	/** The type of each aircraft given a gate, also while its spawn still waits in the queue (WingRoomFor). */
	TMap<FName, TWeakObjectPtr<const UAircraftTypeData>> ComingType;

	/** Per gate how often it got an aircraft (at the start or an arrival): PickFreeGate takes the least used first. */
	TArray<int32> GateUses;

	/** The pier of a gate: the letters of its stand name ("D" for Stand.EHAM.D7). */
	FString PierOf(int32 Gate) const;

	/** Hour of the day at Schiphol (UTC + 1), 13 when nobody set the clock. */
	float LocalHour() const;

	/** How much of this kind of flight there is at this time of the day (1 = the usual). */
	float TimeOfDayShare(const FString& Airline, const UAircraftTypeData* Type) const;

	/** Share of the hour's arrivals that come now (at night a third). */
	float TimeOfDayRate() const;

public:
	/** The piers (first letters of the stands) an airline uses at Schiphol, with this kind of aircraft. Empty = no preference. */
	static FString PiersOf(const FString& Airline, bool bWideBody);

	/**
	 * Seconds between two departures on one runway for the wake of the first: ICAO, 2 minutes behind a heavy for a smaller
	 * one, 3 behind a super; two heavies at least 100 s. BaseSeconds between two small ones.
	 */
	static float WakeDepartureSeconds(EWakeCategory Lead, EWakeCategory Follow, float BaseSeconds);

private:

	/** Type and airlines from the mix that fit the gate. */
	bool PickType(int32 Gate, UAircraftTypeData*& OutType, TArray<FString>& OutAirlines);

	/**
	 * The widest wing (m) that fits on a gate: 3 m clear of the usual aircraft on the gate next to it (code C 36 m, wide-bodies
	 * 65 m). An A380 on D10 reached over an arrival on D12 (24-11-2026).
	 */
	float GetLargestSpanM(int32 Gate) const;

	float Now() const;

	/** Callsign -> gate it is going to or standing on. */
	TMap<FName, int32> GateOf;

	/** Towed from a hangar to their gate (KeepGateForTow) until they are on it: their pushback out of the hangar keeps the gate. */
	TSet<FName> TowingIn;

	/** Aircraft that take the place of a parked model, until they are spawned. */
	TSet<FName> ParkedModelStandIns;

	/** Gates whose parked models were taken away at the start (ParkedModelShare). */
	TArray<int32> EmptiedGates;

	/** Runway designator ("36L") -> time from which the next departure or crossing may use it. */
	TMap<FString, float> RunwayFreeAt;

	/**
	 * Why its runway (designators, both ways) is not free for Self now (user 16-12-2026, "realistic runway crossing"): an
	 * aircraft on it (its body over the strip, on the ground or below 30 m), a landing on final for it within FinalM, or one
	 * that was cleared onto it and has not left it again (RunwayUsers). Empty: free.
	 */
	FString RunwayBusy(const TArray<FString>& Runways, const AATCAircraft* Self, float FinalM, bool bCrossing = false);

	/** Cleared to cross a runway or to take off from it: its runways, since when, and whether it has been on them. Out once it has left them again. */
	struct FRunwayUser
	{
		TArray<FString> Runways;
		float Since = 0.f;
		bool bEntered = false;
		/** A crossing (not a takeoff), and where it crosses (its stop bar): crossings far enough apart may cross at once (Phase 2 B5). */
		bool bCrossing = false;
		FVector At = FVector::ZeroVector;
	};
	TMap<FName, FRunwayUser> RunwayUsers;

	/**
	 * Predictive runway crossings (atc.PredictiveCrossings, Phase 2 B5). How long a crossing takes this aircraft from its stop
	 * bar until its tail is clear of the far side of the strip (s): its way over the runway on its route, its acceleration
	 * and crossing speed, and a reaction time. 0 when it cannot be worked out (then the old fixed window counts).
	 */
	float CrossingSeconds(const AATCAircraft* Aircraft, const TArray<FString>& Runways) const;

	/** Has Other passed the place where Self crosses and does it move away from it along the runway (a rollout or a takeoff roll)? */
	static bool IsPastCrossing(const AATCAircraft* Self, const AATCAircraft* Other, const FTaxiGraphRunway& Strip);

	/** Why a landing on final blocks this crossing now (empty: there is time). The slot: ETA to the threshold against the crossing time. */
	FString LandingBlocksCrossing(const AATCAircraft* Self, const AATCAircraft* Landing, const TArray<FString>& Runways) const;

	/** Runway -> until when a landing that just appeared keeps it closed (LandingRunwaySeconds): departures; crossings look at the ETA. */
	TMap<FString, float> LandingClosedUntil;

	/**
	 * Runway -> since when a crossing waits for a gap between the landings on it (over GapRequestSeconds): the next arrival
	 * for that runway goes to the other landing runway (peak hour) or comes a little later, until the crossings are across.
	 * Landings already on final are never touched.
	 */
	TMap<FString, float> CrossingGapRequest;

	/** Who waits long for a general aviation landing -> that landing's runway and since when (IsArrivalGapRequested). */
	TMap<FName, TPair<FString, float>> GAGapRequests;

	/** The runway of a general aviation landing that keeps these runways busy for a departure or crossing; empty: none. */
	FString GALandingInTheWay(const TArray<FString>& Runways, bool bDeparture) const;

public:
	/** Runway crossings since the start (ATC.Crossings): clearances, waits, how long, why. */
	struct FCrossingStats
	{
		int32 Cleared = 0;
		int32 Waited = 0;
		double WaitSum = 0.0;
		float WaitMax = 0.f;
		FString WaitMaxWho;
		int32 Over4Min = 0;
		int32 AtOnce = 0;
		int32 BehindTraffic = 0;
		int32 SlotsBeforeLanding = 0;
		int32 GapRequests = 0;
		int32 ArrivalsMoved = 0;
		int32 ArrivalsDelayed = 0;
		/** Departures and crossings that waited long for a general aviation landing: the next GA arrivals for that runway waited. */
		int32 GAGapRequests = 0;
		TMap<FString, int32> Reasons;
	};
	const FCrossingStats& GetCrossingStats() const { return CrossingStats; }

	/**
	 * Does a departure or crossing wait long (GapRequestSeconds) for a gap between the landings on this runway (either way)?
	 * Then a new general aviation arrival does not come to it now (UGeneralAviationSubsystem; user 23-12-2026: GA on 04/22
	 * made airliners wait up to 11 minutes). OutWho: who waits.
	 */
	bool IsArrivalGapRequested(const FString& Runway, FString* OutWho = nullptr) const;

	/** A crossing waits this long for a gap between landings before the next arrivals for that runway make room. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "s"))
	float GapRequestSeconds = 90.f;

	/**
	 * A crossing clearance needs the next landing at least this many seconds after the crossing is clear. An assumption of
	 * this simulation, not a verified Schiphol minimum. 15 s: for a crossing of about 45 s the same 5 km as the old fixed
	 * window (CrossingFinalM), longer for a slow crossing (22-12-2026, 60-minute runs: 30 s gave crossings 101 s on average,
	 * 15 s 62 s, both 0 runway conflicts).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "s"))
	float CrossingMarginSeconds = 15.f;

	/** And that landing at least this far out (m, 2 NM). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Traffic", meta = (Units = "m"))
	float CrossingMinFinalM = 3704.f;

private:
	FCrossingStats CrossingStats;

	/** Police helicopter callsign -> the runway it has claimed (ClaimRunwayForHelicopter). */
	TMap<FName, FString> HelicopterRunways;

	/** Since when it waits at a stop bar for its runway clearance (AUTO): the one that waits longest goes first. */
	TMap<FName, float> HoldingSince;

	/** The last runway conflict reason logged per aircraft (once per reason, not every retry). */
	TMap<FName, FString> RunwayWaitLogged;

	/** The last departure cleared on a runway: when, and how heavy. */
	struct FLastDeparture
	{
		float Time = -1000.f;
		EWakeCategory Wake = EWakeCategory::Medium;
	};
	TMap<FString, FLastDeparture> LastDepartures;

	/** Aircraft whose boarding is completed: the doors are closing, the next call of Depart pushes them back. */
	TSet<FName> BoardingDone;
	/** Sent by the operator (DepartNow): no waiting at the gate for the departure planning, only for real conflicts. */
	TSet<FName> OperatorDepartures;

	/** The fleet's models, loaded in the background at the start and kept: a spawn never waits for its model. */
	TSharedPtr<FStreamableHandle> FleetModels;

	/**
	 * One copy of every fleet model and a pushback tug, 2 km under the ground for as long as the traffic runs: the renderer
	 * sets up a model's materials once (an HQ model has up to 41), and an aircraft or tug appearing for the first time
	 * made a 36 ms hitch (18-11-2026). With these registered the real ones appear smoothly.
	 */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> WarmModels;

	UPROPERTY(Transient)
	TObjectPtr<AActor> WarmTug;

	void WarmUpModels();

	FTimerHandle ArrivalTimer;
	FTimerHandle ClearanceTimer;
	FTimerHandle RunwayTimer;
	FRandomStream Random = FRandomStream(2026);
	bool bRunning = false;
};
