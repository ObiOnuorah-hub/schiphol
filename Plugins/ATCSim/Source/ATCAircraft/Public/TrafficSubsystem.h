#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameplayTagContainer.h"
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
UCLASS()
class ATCAIRCRAFT_API UTrafficSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;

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
	 * A departure's way from the end of its pushback (Push) to its runway, worked out over the map's taxi network
	 * (UTaxiGraphData, step 3 of Docs/Plan_Knooppuntennetwerk.md) to where Fixed lines up: a new temporary route with
	 * Fixed's tag. Null (and a warning) when the map has no network or there is no way.
	 */
	ATaxiRoute* PlanDepartureRoute(AActor* Aircraft, ATaxiRoute* Push, ATaxiRoute* Fixed);

	/** The same for an aircraft of this type from this stand, without logging (ATC.CheckPlanned). */
	ATaxiRoute* PlanDepartureRoute(ATaxiRoute* Push, ATaxiRoute* Fixed, const UAircraftTypeData* Type, FName OwnStand);

	/** These departures (callsigns), and the next PlanTaxiNext ones, get a planned taxi route at their pushback (ATC.PlanTaxi). */
	TSet<FName> PlanTaxiFor;
	int32 PlanTaxiNext = 0;

	/** atc.DynamicRoutes 1 (default): every departure and arrival taxis a route worked out over the taxi network (step 4); the fixed routes are the fallback. */
	static bool UsesDynamicRoutes();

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

private:
	TArray<TWeakObjectPtr<AActor>> Aircraft;
	TArray<TWeakObjectPtr<AStand>> Stands;
	TArray<TWeakObjectPtr<ATaxiRoute>> Routes;
};
