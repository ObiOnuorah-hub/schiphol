#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "TaxiRoute.h"
#include "TaxiControllerComponent.generated.h"

class UAircraftMovementComponent;
class UAircraftTypeData;

UENUM(BlueprintType)
enum class ETaxiState : uint8
{
	Idle,
	Taxiing,
	/** Slowing down for a stop, the end of the route or HoldPosition. */
	Braking,
	/** Standing still at a stop or after HoldPosition. */
	Holding,
	Arrived
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnTaxiStateChanged, ETaxiState, OldState, ETaxiState, NewState);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTaxiStopReached, const FTaxiStop&, Stop);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTaxiWaypointPassed, FName, Waypoint);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnSpeedZoneEntered, float, MaxSpeedKt);
DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnRouteFinished);
DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnTrafficAhead, AActor*, Blocker);

/**
 * Drives an aircraft over a taxi route. Every frame it picks the lowest of seven limits (type, zone, turn, stop,
 * command, traffic ahead, end of the reserved stretch) and hands that to the movement component. Contains the taxi
 * state machine. The aircraft stays on the centre of its route; traffic only changes how fast it goes.
 */
UCLASS(ClassGroup = (ATC), meta = (BlueprintSpawnableComponent))
class ATCAIRCRAFT_API UTaxiControllerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UTaxiControllerComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Start at the point of the route closest to the aircraft and taxi to the end of the route. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool StartTaxi(ATaxiRoute* NewRoute);

	/**
	 * Start at StartDistanceCm (< 0: closest to the aircraft) and arrive at EndDistanceCm (< 0: end of the route).
	 * Stops beyond the end are skipped.
	 */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool StartTaxiBetween(ATaxiRoute* NewRoute, float StartDistanceCm, float EndDistanceCm);

	/**
	 * Like StartTaxiBetween, on Lane (NewRoute or one of its Alternatives) without letting the taxi network choose: a
	 * landing keeps the lane its runway exit was reserved on. Start and end are given on NewRoute.
	 */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool StartTaxiOnLane(ATaxiRoute* NewRoute, ATaxiRoute* Lane, float StartDistanceCm, float EndDistanceCm);

	/** Taxi over several routes after each other (for example taxiway pieces): they are joined into one route for this trip. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool StartTaxiVia(const TArray<ATaxiRoute*>& Legs);

	/**
	 * A route made for this aircraft only (a planned route): removed when it is done with it (it starts another route, or
	 * the aircraft goes). A temporary route it had before goes now, unless it still drives it.
	 */
	void SetTemporaryRoute(ATaxiRoute* Temporary);

	/** The route made for this aircraft only (SetTemporaryRoute, StartTaxiVia), if it has one. */
	ATaxiRoute* GetTemporaryRoute() const { return JoinedRoute.Get(); }

	/**
	 * At the end of its route (on its stand): the route made for this aircraft only goes now, so old routes do not pile up.
	 * It stays Arrived, without a route, like an aircraft that starts on its stand. A fixed route of the map stays.
	 */
	void DropFinishedRoute();

	/** Where this taxi ends on the route (cm). */
	UFUNCTION(BlueprintPure, Category = "ATC|Taxi")
	float GetEndDistance() const;

	/** Aircraft that holds this one up right now (ahead of it, or holding the stretch it needs), if any. */
	UFUNCTION(BlueprintPure, Category = "ATC|Taxi")
	AActor* GetTrafficAhead() const { return TrafficAhead.Get(); }

	/** End of the stretch reserved for this aircraft (cm along the route, for its nose); BIG_NUMBER = no limit. */
	UFUNCTION(BlueprintPure, Category = "ATC|Taxi")
	float GetAuthority() const { return Authority; }

	/** For ATC.GroundCheck: what it stopped for last tick: the traffic ahead and the room to it, and the room to the end of its reservation and who holds the next piece (BIG_NUMBER = none). */
	void GetStopReason(AActor*& OutTraffic, float& OutTrafficRoomCm, AActor*& OutClaimHolder, float& OutReservedRoomCm) const
	{
		OutTraffic = CachedBlocker.Get();
		OutTrafficRoomCm = LastTrafficRoomCm;
		OutClaimHolder = ClaimBlocker.Get();
		OutReservedRoomCm = LastReservedRoomCm;
	}

	/** Stop as soon as possible with normal braking. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool HoldPosition();

	/**
	 * Stopped from the tower (the strip panel, user 30-11-2026): it brakes at once, firmly, and stands until it is let go.
	 * Clearances and the end of a timed stop do not let it go; it keeps its place in the taxi network.
	 */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	void SetTowerHold(bool bHold) { bTowerHold = bHold; }

	UFUNCTION(BlueprintPure, Category = "ATC|Taxi")
	bool IsTowerHeld() const { return bTowerHold; }

	/** Holding (or braking for) a HoldPosition, not a stop: ContinueTaxi lets it go on without passing a stop bar. */
	bool IsHoldCommanded() const { return bHoldCommanded; }

	/** Clearance: continue after a stop or after HoldPosition. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	bool ContinueTaxi();

	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	void Abort();

	/** Speed instruction from the controller. 0 = no limit. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Taxi")
	void SetCommandedSpeedKt(float Knots) { CommandedSpeedKt = FMath::Max(Knots, 0.f); }

	UFUNCTION(BlueprintPure, Category = "ATC|Taxi")
	ETaxiState GetState() const { return State; }

	/** The stop it stands at waiting for a clearance ("Holding point 36L", "Runway crossing 18C/36C"); empty = none. */
	FString GetWaitingStopName() const;

	/** Allowed speed in a turn: v = sqrt(a / curvature). */
	static float CurveSpeed(float CurvatureInvCm, float MaxLateralAccelCms2);

	/**
	 * How hard a crew takes a turn of this radius, as a share of the type's MaxLateralAccel (that of a 100 m turn): less in
	 * a tight one (25 m: 3 to 5 kt), more in a wide curve such as a rapid exit.
	 */
	static float LateralShare(float RadiusCm);

	/** Lowest allowed speed within braking distance ahead, so the aircraft slows down before a turn, not in it. */
	float GetCurveSpeedLimit(float AtDistance, float CurrentSpeed) const;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	TObjectPtr<const UAircraftTypeData> AircraftType;

	/** The route it drives: PlannedRoute or the parallel lane the taxi network chose for it. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Taxi")
	TObjectPtr<ATaxiRoute> Route;

	/** The route it was sent on. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Taxi")
	TObjectPtr<ATaxiRoute> PlannedRoute;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	float CommandedSpeedKt = 0.f;

	/** Continue on its own after HoldTime at stops that need no clearance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	bool bAutoContinue = true;

	/** The crew's straight taxi speed and speed in turns against the usual (FATCPilot). */
	float PilotTaxi = 1.f;
	float PilotTurn = 1.f;

	/** The last metres onto a stand: slower and slower, like an aircraft that follows its docking guidance (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	float DockingLengthCm = 4500.f;

	/** Past the holding point of a departure route: lining up, or lined up on the runway. */
	bool IsPastHoldingPoint() const;

	/** Crossing a runway now (its stop bar behind it, not yet 250 m further). */
	bool IsCrossingRunway() const;

	/**
	 * For the stop bars (Phase 5 §4: in step with the clearances): its way comes over Where within AheadCm (or it is on it,
	 * up to about 45 m past), and it may go over: taxiing, no stop there that needs a clearance it has not been given yet.
	 */
	bool IsClearedOver(const FVector& Where, float AheadCm) const;

	/** Step for measuring turns ahead (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	float SampleStepCm = 500.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	float MinLookAheadCm = 2000.f;

	/** Within this distance of a stop the aircraft counts as stopped on it (cm). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	float StopToleranceCm = 10.f;

	/**
	 * Taxiing in after its landing: in the taxi network's queues it counts as a landing (LandingHeadStartSeconds), so it
	 * gets off its runway exit before ground traffic goes; otherwise it holds that exit and the next landings go around.
	 * The aircraft sets it at the end of the rollout and clears it on the stand.
	 */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadWrite, Category = "ATC|Taxi")
	bool bPriority = false;

	/** Keep distance to other aircraft and only drive on reserved taxiway (see Project Settings > ATC Sim > Traffic). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Taxi")
	bool bKeepSeparation = true;

	/** Fired when another aircraft starts or stops holding this one up (nullptr = clear again). */
	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnTrafficAhead OnTrafficAhead;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnTaxiStateChanged OnTaxiStateChanged;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnTaxiStopReached OnStopReached;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnTaxiWaypointPassed OnWaypointPassed;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnSpeedZoneEntered OnSpeedZoneEntered;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Taxi")
	FOnRouteFinished OnRouteFinished;

	/**
	 * Where a type stops on a stand whose lead-in line ends at End going Direction (its main gear, cm past End): its nose
	 * gear on its painted stop mark (UTaxiGraphData::FindStopMarks, the tails in one line), else ParkingShift.
	 */
	static float ParkingExtraCm(const UWorld* World, const FVector& End, const FVector& Direction, const UAircraftTypeData* Type);

private:
	bool TryTransition(ETaxiState NewState);
	static bool CanTransition(ETaxiState From, ETaxiState To);
	void TickDriving(float DeltaTime);

	/**
	 * Phase 2 B10 (atc.TaxiLookAhead): its swept area from here to its stopping distance and 30 m on (wings, engines, tail at
	 * their heights) against the vehicles and helicopters (UGroundObstacleSubsystem), every half second. Sets ObstacleStopCm.
	 */
	void CheckObstaclesAhead(class UGroundObstacleSubsystem* Obstacles, float AtDistance);
	float ObstacleCheckIn = 0.f;
	/** Where on the route it must stand before what is in its way; below zero: nothing. */
	float ObstacleStopCm = -1.f;
	TWeakObjectPtr<AActor> ObstacleActor;
	float ObstacleSince = 0.f;
	/**
	 * The standing vehicles it waited 30 s for on this route: passed (reported), not waited for again. All of them, not
	 * only the last (23-12-2026: with two vehicles in its way it waited for each in turn, 30 s at a time, again and again:
	 * KLC1124, DLH391 and KLC1964 in the 60-minute runs). Cleared when it starts a new route.
	 */
	TArray<TWeakObjectPtr<AActor>> ObstaclesPassed;
	void TickHolding(float DeltaTime);

	float GetMaxSpeedCms() const;
	float GetDecelerationCms2() const;
	float GetLateralAccelCms2() const;

	/** Braking it plans with: a little under what it can do, so it never needs a hard stop. */
	float GetPlannedDecelCms2() const;

	/** The highest speed that still stops smoothly within RoomCm braking at DecelCms2 (planned a second early). */
	static float StopCurve(float DecelCms2, float RoomCm, float SpeedCms);

	/** The target speed that makes the aircraft really slow down along a braking curve: below its speed, the brakes' lag lower. */
	float FollowCurve(float CurveCms) const;

	/**
	 * Speed that still stops the nose the separation distance short of the aircraft ahead, and before the end of the
	 * reserved stretch; BIG_NUMBER when the path is clear. OutStopRoomCm: how much room that leaves to stop in.
	 */
	float GetTrafficSpeedLimit(float DeltaTime, float& OutStopRoomCm);

	/** Asks the taxi network to keep the reservation up to date, LookAheadCm past the nose. */
	void UpdateClaim(float LookAheadCm, float SeparationCm);

	float GetNoseOffsetCm() const;

	float GetLengthCm() const;

	UPROPERTY(Transient)
	TObjectPtr<UAircraftMovementComponent> Movement;

	TWeakObjectPtr<AActor> TrafficAhead;
	float EndDistance = -1.f;

	/** The traffic picture is refreshed five times a second; in between the gap shrinks by the distance covered. */
	float TrafficRefresh = 0.f;
	TWeakObjectPtr<AActor> CachedBlocker;
	float CachedGap = BIG_NUMBER;
	float CachedAtDistance = 0.f;

	/** Reserved stretch: the nose may go up to Authority; ClaimBlocker holds (or queued earlier for) the next piece. */
	float Authority = BIG_NUMBER;
	TWeakObjectPtr<AActor> ClaimBlocker;
	float LastTrafficRoomCm = BIG_NUMBER;
	float LastReservedRoomCm = BIG_NUMBER;

	/** How long nobody has held this aircraft up: "clear" is only reported after 2 s, not at every short gap. */
	float ClearSeconds = 0.f;

	/** Route made by StartTaxiVia or for it alone (SetTemporaryRoute); removed when the aircraft is done with it. */
	TWeakObjectPtr<ATaxiRoute> JoinedRoute;

	ETaxiState State = ETaxiState::Idle;
	int32 NextStopIndex = 0;
	int32 NextWaypointIndex = 0;
	int32 CurrentZoneIndex = INDEX_NONE;
	bool bHoldCommanded = false;
	bool bTowerHold = false;
	bool bWaitingForClearance = false;
	/** Phase 3 (B11): where its landing route is off the runway (the weather's taxi limit counts from there), for this route. */
	mutable TWeakObjectPtr<const ATaxiRoute> WeatherCapRoute;
	mutable float WeatherCapFromCm = 0.f;
	float HoldTimer = 0.f;
};
