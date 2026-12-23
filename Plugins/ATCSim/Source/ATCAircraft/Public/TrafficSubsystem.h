#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameplayTagContainer.h"
#include "RunwayOps.h"
#include "TrafficSubsystem.generated.h"

class AATCAircraft;
class AStand;
class ATaxiRoute;
class UAircraftTypeData;

DECLARE_DYNAMIC_MULTICAST_DELEGATE_FourParams(FOnAircraftEvent, AActor*, Aircraft, FName, Callsign, FGameplayTag, EventTag, const FString&, Detail);

/**
 * Register of all aircraft, stands and routes in the world. Spawns scenario traffic, forwards commands and
 * bundles every aircraft event into one OnAircraftEvent, so UI and scenario listen in one place.
 * Actors register themselves in BeginPlay: nobody searches the level.
 */
/** A departure planned from its stand (step C): the pushback it takes and its taxi route from where that ends. */
struct ATCAIRCRAFT_API FPlannedDeparture
{
	/** The stand's own pushback, or one the planner made (bOwnPush: new and temporary, the caller's). */
	ATaxiRoute* Push = nullptr;
	bool bOwnPush = false;

	/** New temporary taxi route with the departure's tag, the caller's. Null: no way. */
	ATaxiRoute* Taxi = nullptr;

	/** Where the nose points after the planner's pushback: North, East, South or West (empty for the stand's own). */
	FString Face;

	/** Taxi length (m) after the pushback taken, and after the stand's own (-1: no way from there). */
	float TaxiM = 0.f;
	float FixedTaxiM = -1.f;
};

UCLASS()
class ATCAIRCRAFT_API UTrafficSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

	/** How often a way to a stand was only found onto its own lead-in line further on (Phase 2 B7, ATC.CheckAllGates). */
	static int32 LeadInGoalsUsed;

	void RegisterAircraft(AActor* Aircraft);
	void UnregisterAircraft(AActor* Aircraft);
	void RegisterStand(AStand* Stand);
	void UnregisterStand(AStand* Stand);
	void RegisterRoute(ATaxiRoute* Route);
	void UnregisterRoute(ATaxiRoute* Route);

	UFUNCTION(BlueprintPure, Category = "ATC|Traffic")
	AActor* FindAircraft(FName Callsign) const;

	UFUNCTION(BlueprintPure, Category = "ATC|Traffic")
	AStand* FindStand(FGameplayTag StandTag) const;

	UFUNCTION(BlueprintPure, Category = "ATC|Traffic")
	ATaxiRoute* FindRoute(FGameplayTag RouteTag) const;

	UFUNCTION(BlueprintPure, Category = "ATC|Traffic")
	TArray<AActor*> GetAllAircraft() const;

	/** Every taxi route in play: the taxi network is built from these. */
	TArray<ATaxiRoute*> GetAllRoutes() const;

	/** Spawns an aircraft parked on a stand. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	AATCAircraft* SpawnAircraft(TSubclassOf<AATCAircraft> AircraftClass, UAircraftTypeData* Type, FName Callsign, FGameplayTag StandTag,
		FGameplayTag TaxiRoute, bool bAutoTaxiAfterPushback = true);

	/**
	 * First aircraft on Self's taxi path within LookAheadCm of its nose: the one to keep the separation to. Only aircraft
	 * on a path count (pushing, taxiing, holding, waiting on a route): parked aircraft stand clear of the routes. When two
	 * taxiing aircraft head for the same spot, the one further from it gives way (the reservations of the taxi network
	 * normally keep that from happening). OutGapCm = from Self's nose to that aircraft, along the path.
	 */
	AActor* FindTrafficAhead(const AActor* Self, float LookAheadCm, float& OutGapCm) const;

	/**
	 * No aircraft within reach of a footprint from Tail to Nose, stretched ClearanceCm forward and backward, with
	 * HalfSpanCm to the side. OutBlocker = the aircraft in the way.
	 */
	bool IsSpaceClear(const FVector& Tail, const FVector& Nose, float HalfSpanCm, float ClearanceCm, AActor*& OutBlocker) const;

	/**
	 * A departure's way from the end of its pushback (Push) to the runway in RouteTag (Route.EHAM.G7.Rwy36L: 36L), worked
	 * out over the map's taxi network (UTaxiGraphData, step 3 of Docs/Plan_Knooppuntennetwerk.md): a new temporary route
	 * with that tag. No fixed route needed. Null (and a warning) when the map has no network or there is no way.
	 */
	ATaxiRoute* PlanDepartureRoute(AActor* Aircraft, ATaxiRoute* Push, FGameplayTag RouteTag);

	/** The same for an aircraft of this type from this stand, without logging (ATC.CheckPlanned, the queue at the start). */
	ATaxiRoute* PlanDepartureRoute(ATaxiRoute* Push, FGameplayTag RouteTag, const UAircraftTypeData* Type, FName OwnStand);

	/** The same from the end of the pushback of the gate in RouteTag (Route.EHAM.G4.Rwy24: stand G4), for a spawn by route name. */
	ATaxiRoute* PlanDepartureRouteFromGate(FGameplayTag RouteTag, const UAircraftTypeData* Type);

	/**
	 * The aircraft's planned route to RouteTag's runway: the one it has already (made for it alone, with that tag), else a
	 * new one (PlanDepartureRoute) that it keeps from now on, also while it still waits at its gate. Null: no way.
	 */
	ATaxiRoute* PrepareDepartureRoute(AActor* Aircraft, ATaxiRoute* Push, FGameplayTag RouteTag);

	/**
	 * Step C (09-12-2026): a departure from Stand to RouteTag's runway with the pushback that suits it. The stand's own (Fixed)
	 * or one the planner makes (ATCTaxiPlanner::Pushbacks: the nose either way along the taxilane behind the stand), whichever
	 * leaves the cheapest taxi route; the planner's only when that is at least 100 m cheaper. atc.PlannedPushbacks 0: always
	 * the stand's own.
	 */
	FPlannedDeparture PlanDepartureFromStand(const AStand* Stand, ATaxiRoute* Fixed, FGameplayTag RouteTag, const UAircraftTypeData* Type);

	/**
	 * A tow from Stand to Place, a parking place beside the taxi network (UHangarTowSubsystem, 21-12-2026): from the end of
	 * each pushback of the stand (its own ones, Fixed, and the planner's) over the network and straight onto Place
	 * (ATCTaxiPlanner::PlansToPlace). Accept checks each way: the main gear's points from the stand on, the first PushPoints of
	 * them the pushback. The cheapest accepted way becomes a new temporary route with Tag (Taxi), with its pushback (Push: one
	 * of Fixed, or the planner's when bOwnPush). OutWhy: what was made, or why nothing.
	 */
	FPlannedDeparture PlanTowFromStand(const AStand* Stand, const TArray<ATaxiRoute*>& Fixed, FGameplayTag Tag, const UAircraftTypeData* Type,
		const FVector& Place, TFunctionRef<bool(const TArray<FVector>& Way, int32 PushPoints)> Accept, FString* OutWhy = nullptr);

	/**
	 * The other way (22-12-2026): a tow from Place, a parking place beside the network (a hangar apron: the main gear, X = the
	 * nose), to Stand: one of the planner's pushbacks from Place (tail first onto the taxiway behind it, as from a stand), over
	 * the network and nose first along the stand's lead-in line onto it, the main gear on its parking point. Taxi: a new
	 * temporary route with Tag; Push: the pushback (bOwnPush, the caller's too). OutWhy: what was made, or why nothing.
	 */
	FPlannedDeparture PlanTowToStand(const FTransform& Place, FGameplayTag Stand, FGameplayTag Tag, const UAircraftTypeData* Type, FString* OutWhy = nullptr);

	/**
	 * General aviation (22-12-2026, UGeneralAviationSubsystem): a departure from Place, a parking place beside the network (the
	 * main gear, X = the nose; a K stand of Schiphol-Oost): one of the planner's pushbacks from it (tail first onto the taxi line
	 * behind it) and over the network to runway end End, lined up on its centre line. Taxi: a new temporary route with Tag; Push:
	 * the pushback with PushTag (bOwnPush, the caller's too). OutWhy: what was made, or why nothing.
	 */
	FPlannedDeparture PlanDepartureFromPlace(const FTransform& Place, FName End, FGameplayTag Tag, FGameplayTag PushTag, const UAircraftTypeData* Type, FString* OutWhy = nullptr,
		const FVector& LineupNear = FVector::ZeroVector);

	/**
	 * General aviation: a landing on runway end End to Place (as above): off the runway over the first exit at least RolloutM past the
	 * touchdown (TouchdownFromEndM from the threshold), over the network to the taxi line straight behind the place and from there
	 * nose first onto it, the main gear on its point. Up to three routes over the next exits down (the first is its own). New temporary
	 * routes with tag RouteTag, the caller's to destroy. Empty when there is no way. OutWhat: what was planned, or why nothing.
	 */
	TArray<ATaxiRoute*> PlanLandingToPlace(FGameplayTag RouteTag, const UAircraftTypeData* Type, const FTransform& Place, FName End, float TouchdownFromEndM, float RolloutM,
		FString* OutWhat = nullptr);

	/**
	 * Set by UHangarTowSubsystem: called by the traffic director when an aircraft it picked for a tow to a hangar
	 * (UAircraftIdentityComponent::bTowToHangar) is due to leave its stand. True: the tow has started (or is on its way);
	 * false: no tow after all, it departs as usual.
	 */
	TFunction<bool(class AATCAircraft*)> TowHandler;

	/** atc.PlannedPushbacks 1 (default): PlanDepartureFromStand may push a departure the other way than its stand's own pushback. */
	static bool UsesPlannedPushbacks();

	/** These departures (callsigns), and the next PlanTaxiNext ones, get a planned taxi route at their pushback (ATC.PlanTaxi). */
	TSet<FName> PlanTaxiFor;
	int32 PlanTaxiNext = 0;

	/** atc.DynamicRoutes 1 (default): every departure and arrival taxis a route worked out over the taxi network (step 4); the fixed routes are the fallback. */
	static bool UsesDynamicRoutes();

	/** The runway end in use for landings (for example 27), kept up to date by the traffic director: planned routes cross it only when there is no other way. */
	FName LandingRunwayEnd;

	/** Phase 3 (transition safety): the runway ends in use now, landings and departures (traffic director); a queued landing for the other way of one of them is dropped (UAircraftSpawnSubsystem). */
	TArray<FName> ActiveRunwayEnds;

	/** Phase 3 (wind safety): runway ends outside the hard wind limits that the combination in use does not use (traffic director); a queued landing for one is dropped. */
	TArray<FName> WindBlockedRunwayEnds;

	/** atc.FixedDepartureRoutes 0: the map's fixed departure routes are left out at Play (ATaxiRoute::BeginPlay). */
	static bool UsesFixedDepartureRoutes();

	/** atc.FixedArrivalRoutes 0: the map's fixed arrival routes are left out at Play (ATaxiRoute::BeginPlay), arrivals land over planned routes. */
	static bool UsesFixedArrivalRoutes();

	/** Arrivals land over routes planned over the network (PlanLandingRoutes): atc.DynamicRoutes 1 and atc.FixedArrivalRoutes 0 (step 7, part 2). */
	static bool UsesPlannedArrivals();

	/**
	 * A landing on runway end End (27) to Stand, planned over the taxi network: first the route over the exit for its type
	 * (a narrow-body vacates the runway about 57 % down it, a wide-body 70 %; bEarlyExit: like a narrow-body, the 787), then
	 * the same over the next exit down, over the last one and over an earlier one (the other exits of AATCAircraft::TryOtherExit).
	 * New temporary routes with tag RouteTag, the caller's to destroy. Empty when there is no way. TouchdownFromEndM: where
	 * landings touch down there (0: the ICAO aiming point). OutWhat: what was planned, or why nothing.
	 */
	TArray<ATaxiRoute*> PlanLandingRoutes(FGameplayTag RouteTag, const UAircraftTypeData* Type, FGameplayTag Stand, FName End, float TouchdownFromEndM, bool bEarlyExit,
		FString* OutWhat = nullptr);

	/** Cmd.Pushback (parameter: Pushback.*), Cmd.Taxi (parameter: Route.*, empty = assigned), Cmd.HoldPosition, Cmd.Continue. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Traffic")
	bool SendCommand(FName Callsign, FGameplayTag Command, FGameplayTag Parameter);

	void BroadcastAircraftEvent(AActor* Aircraft, const FGameplayTag& EventTag, const FString& Detail);

	UPROPERTY(BlueprintAssignable, Category = "ATC|Traffic")
	FOnAircraftEvent OnAircraftEvent;

	/** Yaw of true north in this map (the airport's NorthOffsetDeg), for the directions of the departures. Unset: not known. */
	TOptional<float> NorthYawDeg;

	/** The weather's surface wind (from, true) and whether the runways are wet, for the landings (UGroundServiceSubsystem keeps it up to date). */
	float WindSpeedKt = 0.f;
	float WindFromDeg = 240.f;
	bool bWetRunway = false;

	/** Phase 3 (B11): the rest of the weather, kept up to date the same way. Defaults: a clear day. */
	float VisibilityM = 10000.f;
	float CloudBaseFt = 3000.f;
	float RainRate = 0.f;
	bool bSnowing = false;
	float SnowCover = 0.f;
	float Wetness = 0.f;
	/** The sun's elevation (degrees); unset: day. */
	TOptional<float> SunElevationDeg;

	/** What the weather means for the operation (UpdateWeatherOps): read by the runways, landings, taxiing. */
	ELvpPhase Lvp = ELvpPhase::None;
	EVisibilityClass Visibility = EVisibilityClass::Good;
	ERunwayCondition RunwayCondition = ERunwayCondition::Dry;
	/** Rollout braking multiplied by (wet, snow). */
	float BrakingFactor = 1.f;
	/** Least landing gap for the weather (NM); 0: the normal one. */
	float WeatherLandingGapNM = 0.f;
	/** Most taxi speed for the weather (kt); 0: none. */
	float WeatherTaxiCapKt = 0.f;

	/** From the weather fields above: LVP phase, visibility class, runway condition and what they change. Logs a change. */
	void UpdateWeatherOps();

private:
	TArray<TWeakObjectPtr<AActor>> Aircraft;
	TArray<TWeakObjectPtr<AStand>> Stands;
	TArray<TWeakObjectPtr<ATaxiRoute>> Routes;
};
