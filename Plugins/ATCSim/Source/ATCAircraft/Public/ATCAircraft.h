#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AircraftCommands.h"
#include "ATCFlightPlan.h"
#include "TaxiControllerComponent.h"
#include "ATCAircraft.generated.h"

class UAircraftIdentityComponent;
class UAircraftLightsComponent;
class UAircraftMovementComponent;
class UAircraftTypeData;
class UATCSoundComponent;
class UPushbackControllerComponent;
class UStaticMeshComponent;
class UTaxiControllerComponent;
struct FTaxiStop;

/** How a pilot puts the aircraft on the runway: greased on after a float, the usual, or flown on firmly. */
enum class ELandingStyle : uint8 { Normal, Butter, Firm };

/**
 * Base aircraft (BP_Aircraft_Base derives from this). The origin is the main gear on the ground, the nose
 * points along +X. All behaviour lives in the components; this class only wires them together.
 */
/** Phase 3 (B6): the rollout of a landing, for ATC.GroundCheck. Times in game seconds; -1: not (yet). */
struct FRolloutStats
{
	float TouchdownAt = -1.f;
	float TouchdownKt = 0.f;
	float At80Kt = -1.f;
	float At60Kt = -1.f;
	float TurnOffAt = -1.f;
	float TurnOffKt = 0.f;
	/** From touchdown to where its exit route begins (m). */
	float ToExitM = 0.f;
	float BrakingFactor = 1.f;
};

UCLASS(Blueprintable)
class ATCAIRCRAFT_API AATCAircraft : public AActor, public IAircraftCommands, public IAircraftInfo
{
	GENERATED_BODY()

public:
	AATCAircraft();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void Tick(float DeltaSeconds) override;

	/** Takeoff roll along the nose direction, rotation at VR and climb-out; removed once out of sight. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	void StartTakeoff();

	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsTakingOff() const { return bTakingOff; }

	/**
	 * Final approach on a 3 degree glide path, flare, touchdown and rollout on the runway behind the start of Route (an
	 * arrival route that starts on the runway). At StartCm it joins the route at RolloutEndSpeedKt and taxis to EndCm.
	 * On final it asks the taxi network for its runway exit; not reserved 1.5 km before touchdown: another exit of the runway (SetOtherExits), or it goes around.
	 * ApproachRoute: first fly the final of that route's runway, then sidestep in a banked turn onto Route's runway short
	 * of its threshold (Schiphol: 27 final -> Oostbaan 22).
	 */
	void StartLanding(ATaxiRoute* Route, float StartCm, float EndCm, float RolloutEndSpeedKt, const ATaxiRoute* ApproachRoute = nullptr);

	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsLanding() const { return bLanding; }

	/**
	 * Stop it from the tower or let it go again (the strip panel, user 30-11-2026): in a pushback the tug stops, taxiing it
	 * brakes at once and stands. Only on the ground and on its own wheels or a tug (CanBeHeldFromTower).
	 */
	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	void SetTowerHold(bool bHold);

	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsTowerHeld() const;

	/** Moving on the ground under its own steam or a tug: in a pushback or taxiing; not landing, not taking off. */
	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool CanBeHeldFromTower() const;

	/** Lined up on the runway at the end of its departure route, waiting for the takeoff clearance (Identity->bWaitForTakeoffClearance). */
	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsLinedUpWaiting() const { return bLinedUpWaiting; }

	/** Takeoff clearance for a lined-up aircraft that waits for it: the roll starts a few seconds later. False = it does not wait for one. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	bool ClearForTakeoff();

	/** Landing clearance (the traffic director wants one before 1 km to touchdown when the trainee gives the clearances). */
	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	bool ClearToLand();

	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsClearedToLand() const { return bClearedToLand; }

	/** Landing: metres to the touchdown point (negative: that far down the runway on the rollout). */
	float GetLandingToGoM() const { return LandingToGoCm / 100.f; }

	/** Landing: its speed now (cm/s), on final and on the rollout; its touchdown point and the way it lands (Phase 2 B5). */
	float GetLandingSpeedCms() const { return LandingSpeedCms; }
	FVector GetTouchdownPoint() const { return TouchdownPoint; }
	FVector GetLandingDirection() const { return LandingDirection; }

	/** The arrival route it lands on (Route.EHAM.D7.Arr27): its runway and stand. */
	const ATaxiRoute* GetLandingRoute() const { return LandingRoute.Get(); }

	/** Missed approach for a reason of its own ("no landing clearance"); only while landing and still in the air. */
	bool GoAround(const FString& Reason);

	/** Down on the runway, rolling out. */
	bool IsOnRunway() const { return bLanding && LandingToGoCm <= 0.f; }

	/** Phase 3 (B6): the last landing's rollout. */
	FRolloutStats RolloutStats;

	/** Landings: the arrival routes over the other exits of its runway to the same stand, for when its own is taken. */
	void SetOtherExits(const TArray<ATaxiRoute*>& Routes);

	/**
	 * VFR (small aircraft, eAIP EHAM AD 2.22): over these reporting points (world, cm) at most TopM above the runway.
	 * Before a takeoff: after lift-off it climbs to TopM and flies over them, and is gone over the last one (it left the
	 * CTR). Before StartLanding: it comes in over them, then a base leg onto a short final. Each point passed is reported
	 * (Event.Taxi.Waypoint "VFR <name>"). An empty list: IFR as before.
	 */
	void SetVfrRoute(const TArray<FVector>& Points, const TArray<FName>& Names, float TopM);
	bool IsVfr() const { return VfrPoints.Num() > 0; }

	/** True when it drives, holds or may still take this route (ATC.Routes: planned routes nobody has are left over). */
	bool UsesRoute(const ATaxiRoute* Route) const;

	/** Missed approach: climbing away because its runway exit was not free. */
	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	bool IsGoingAround() const { return bGoingAround; }

	/**
	 * Final approach starts this far before the touchdown point (from about 630 m up). 21-12-2026: 12 km instead of 6 (user:
	 * several aircraft on final seen from the tower); the last 6 km as before
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Aircraft", meta = (Units = "m"))
	float ApproachDistanceM = 12000.f;

	/** Rotation speed. Light twins rotate around 140 kt, heavy long-haul aircraft around 160 kt. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Aircraft")
	float RotateSpeedKt = 145.f;

	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	void SetAircraftType(UAircraftTypeData* NewType);

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UAircraftTypeData> AircraftType;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UStaticMeshComponent> Body;

	/** Only visible with the placeholder (type without a mesh). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UStaticMeshComponent> Wings;

	/** The tug attaches here. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<USceneComponent> NoseGear;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UAircraftMovementComponent> Movement;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UTaxiControllerComponent> TaxiController;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UPushbackControllerComponent> PushbackController;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UAircraftIdentityComponent> Identity;

	/** Engine sound made in code: off at the stand, idle while taxiing, full power on takeoff and go-around. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UATCSoundComponent> EngineSound;

	/** Navigation lights, beacons, strobes, landing and taxi lights. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Aircraft")
	TObjectPtr<UAircraftLightsComponent> AircraftLights;

	/** How this crew flies, from the callsign. */
	const FATCPilot& GetPilot() const { return Pilot; }

	/** Where this flight goes, from the callsign. */
	FATCDestination GetDestination() const;

	/** Engine power for the sound now: 0 off, 0.3 idle, 1 takeoff. */
	float GetEngineThrust() const;

	/**
	 * The loose parts of a model on its sockets tagged "spin <rpm>" (the propellers of the GA aircraft, Art/GA/import_ga.py:
	 * mesh <model>_<socket>, origin on the pivot) as new meshes on Parent, standing still. OutAxes and OutRpm per part: the
	 * axis in the model (the socket's X) and the rpm (sign = direction, the same as the helicopter rotors).
	 */
	static TArray<UStaticMeshComponent*> AddSpinParts(UStaticMeshComponent* Parent, TArray<FVector>* OutAxes = nullptr, TArray<float>* OutRpm = nullptr);

	/**
	 * Placed by hand on a taxi route: in the editor the aircraft snaps onto the spline (main gear on the line, nose
	 * along the route); at Play it starts there. Empty = an ordinary aircraft (stand or spawn manager).
	 */
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "ATC|Placement")
	TObjectPtr<ATaxiRoute> PlacedOnRoute;

	/** Start taxiing at Play; otherwise it waits on the route for Cmd.Taxi. */
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "ATC|Placement", meta = (EditCondition = "PlacedOnRoute != nullptr"))
	bool bTaxiOnBeginPlay = true;

	/** Stop or waypoint name where the taxi ends. Empty = end of the route. */
	UPROPERTY(EditInstanceOnly, BlueprintReadOnly, Category = "ATC|Placement", meta = (EditCondition = "PlacedOnRoute != nullptr"))
	FName PlacedEndStop;

	/** Ground footprint: tail and nose on the centreline (world) and half the wingspan (cm). */
	void GetFootprint(FVector& OutTail, FVector& OutNose, float& OutHalfSpan) const;

	/** Out of the traffic (Traffic_Removed) and destroyed: gone from the map, or parked at a hangar as a model (UHangarTowSubsystem). */
	void Remove();

	/** Main gear (actor origin) to the nose tip, cm. */
	UFUNCTION(BlueprintPure, Category = "ATC|Aircraft")
	float GetNoseOffsetCm() const;

	/** Puts the main gear on the route at Distance with the nose along the route (no movement yet). */
	UFUNCTION(BlueprintCallable, Category = "ATC|Aircraft")
	void PlaceOnRoute(ATaxiRoute* Route, float DistanceCm);

	/**
	 * Takes the place of the parked aircraft models of the map on its stand (static meshes): they are hidden while this
	 * aircraft is around, and shown again when this one is removed before it left the stand.
	 */
	void StandInFor(const TArray<TObjectPtr<AActor>>& Models);

	// IAircraftCommands
	virtual bool RequestPushback_Implementation(const FPushbackRequest& Request) override;
	virtual bool StartTaxi_Implementation(ATaxiRoute* Route) override;
	virtual bool HoldPosition_Implementation() override;
	virtual bool ContinueTaxi_Implementation() override;
	virtual void SetSpeedLimit_Implementation(float Knots) override;

	// IAircraftInfo
	virtual FName GetCallsign_Implementation() const override;
	virtual UAircraftTypeData* GetAircraftType_Implementation() const override;
	virtual FText GetStatusText_Implementation() const override;

private:
	void ApplyType();
	void Report(const FGameplayTag& EventTag, const FString& Detail);
	/** Sets the engine sound to GetEngineThrust (on every event and at touchdown). */
	void UpdateEngineSound();
	void UpdateEngineNow();
	/** Switches the lights for what it is doing now (once a second and on every event). */
	void UpdateLights();
	FTimerHandle LightsTimer;
	float ArrivedAt = -1.f;

	FATCPilot Pilot;

	UFUNCTION()
	void HandleTaxiState(ETaxiState OldState, ETaxiState NewState);

	UFUNCTION()
	void HandleStopReached(const FTaxiStop& Stop);

	UFUNCTION()
	void HandleWaypoint(FName Waypoint);

	UFUNCTION()
	void HandleSpeedZone(float MaxSpeedKt);

	UFUNCTION()
	void HandleRouteFinished();

	UFUNCTION()
	void HandlePushbackState(EPushbackState OldState, EPushbackState NewState);

	UFUNCTION()
	void HandleTrafficAhead(AActor* Blocker);

	void StartPlacedTaxi();
	/** Gives back the taxiway it reserved: parked, airborne or gone. */
	void LeaveTaxiNetwork();
	void TickTakeoff(float DeltaSeconds);
	void TickLanding(float DeltaSeconds);

	/**
	 * The airliners' gear and fans (Phase 5, 23-12-2026): the models of ATC.AnimateFleet have the gear on M_FleetGear and the
	 * fans on M_FleetSpin, moved in the material by the body's Custom Primitive Data: 0 = gear up (0..1, 3 s after liftoff, in
	 * 8 s; down again for a landing), 1 = fan turns a second, 2 = fan phase. World position offset only while something moves.
	 */
	void TickAnimation(float DeltaSeconds);
	float GearUp = 0.f;
	float GearSent = 0.f;
	float AirborneSeconds = 0.f;
	float FanRate = 0.f;
	float FanRateSent = 0.f;
	double FanPhase = 0.0;
	bool bOffsetOn = true;

	/** The propellers of this model (none for jets): made in ApplyType once play has begun, turned in TickPropellers. */
	void SetupPropellers(UStaticMesh* Model);
	void TickPropellers(float DeltaSeconds);
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Propellers;
	TArray<FVector> PropellerAxes;
	TArray<float> PropellerRpm;
	TArray<double> PropellerAngles;
	/** 0 = still, 0.4 = idle, 1 = takeoff power: follows the engine with a spin-up and a run-down. */
	float PropellerSpool = 0.f;

	/**
	 * Claims the runway behind the landing route's start and the exit up to where the tail is clear of the runway, on the
	 * landing route or one of its parallel lanes, whichever is free (ExitLane).
	 */
	bool ReserveRunwayExit();

	/**
	 * Reserves the two-way stretches of the first 1.5 km of the taxi-in on Lane (past the runway): nobody enters
	 * them the other way before it has passed, like a ground controller who holds a departure for the traffic vacating.
	 * Otherwise an arrival stopped on its exit for a departure, and the landing behind it had to go around.
	 */
	bool ReserveTaxiIn(ATaxiRoute* Lane, bool bCheckOnly = false);

	/**
	 * Its exit is taken: the next exit down the runway that is free (the rollout gets longer, and braking softer) or an
	 * earlier one it can still make. Reserves it; false when none is free: then it goes around.
	 */
	bool TryOtherExit();
	/**
	 * atc.DynamicRoutes: its way in planned over the taxi network for ExitLane (ATCTaxiPlanner::SpawnArrivalRoute), made
	 * while it is still on final so the network knows it by the time it turns off. A planned way for another lane goes.
	 */
	void PlanTaxiIn();
	/** The planned way in it did not take (a go-around, another exit, gone). */
	void DropPlannedTaxiIn();
	/** Its other exits that were planned for it alone (atc.FixedArrivalRoutes 0) and that it does not take: gone, except Keep and the one its taxi controller drives. */
	void DropOtherExits(const ATaxiRoute* Keep);
	void StartGoAround();

	bool bTakingOff = false;
	float TakeoffSpeedCms = 0.f;
	float TakeoffSeconds = 0.f;
	float PitchDeg = 0.f;
	/** Climb angle of the flight path (not the nose): 0 until the main gear leaves the runway, then up towards pitch - 6. */
	float FlightPathDeg = 0.f;
	bool bLiftedOff = false;
	/** Seconds since the main gear touched down (-1: in the air): the nose stays up a moment before it comes down. */
	float SinceTouchdown = -1.f;

	bool bLanding = false;
	bool bExitReserved = false;
	/** The first part of the taxi-in is reserved too (ReserveTaxiIn); until then it tries again every half second. */
	bool bTaxiInReserved = false;
	float TaxiInRetrySeconds = 0.f;
	bool bGoingAround = false;
	/** Why it goes around when it is not its exit (GoAround). */
	FString GoAroundReason;
	bool bClearedToLand = false;
	bool bLinedUpWaiting = false;
	TWeakObjectPtr<AActor> ExitBlocker;
	TArray<TWeakObjectPtr<AActor>> StoodInFor;
	TWeakObjectPtr<ATaxiRoute> LandingRoute;
	TArray<TWeakObjectPtr<ATaxiRoute>> OtherExits;
	/** The lane its exit is reserved on: it taxis in on that one. */
	TWeakObjectPtr<ATaxiRoute> ExitLane;
	/** Its planned way in (PlanTaxiIn) and the lane it was made for (also when none could be made: not tried again). */
	TWeakObjectPtr<ATaxiRoute> PlannedTaxiIn;
	TWeakObjectPtr<ATaxiRoute> PlannedTaxiInFor;
	float LandingStartCm = 0.f;
	float LandingEndCm = -1.f;
	FVector TouchdownPoint = FVector::ZeroVector;
	FVector LandingDirection = FVector::ForwardVector;
	/** Distance to the touchdown point; negative = that far down the runway on the rollout. */
	float LandingToGoCm = 0.f;
	float LandingSpeedCms = 0.f;
	float TouchdownSpeedCms = 0.f;
	float ApproachSpeedCms = 0.f;
	float RolloutCm = 0.f;
	float RolloutDecelCms2 = 0.f;
	float RolloutEndSpeedCms = 0.f;
	/** Speed it rolls on at after the first braking, until the last braking to its exit (50 to 60 kt). */
	float RollSpeedCms = 0.f;
	/** Bank angle (roll), right wing down positive: follows the turn (tan = v^2 / (g R)) at a few degrees a second. */
	float RollDeg = 0.f;

	/**
	 * Hand flying and wind on the final, set per flight in StartLanding (from the callsign, so a run repeats): a slow
	 * wander around the centre line and glide path that dies out towards touchdown, and a crosswind (+ from the right)
	 * that rocks the wings and makes the wander bigger (no crab: the nose stays along the way it flies).
	 */
	float FinalSeconds = 0.f;
	/** Takeoff roll and climb-out along the runway centre line (from the route's lineup straight), not the nose direction. */
	bool bTakeoffOnLine = false;
	/** Takeoff roll acceleration (cm/s2), from the type's roll length and this flight's weight. */
	float TakeoffAccelCms2 = 200.f;
	/** Rotation and climb of this flight: the attitude it rotates to, how fast, and the angle it climbs out at. */
	float RotateGoalDeg = 11.f;
	float RotateRateDeg = 2.5f;
	float ClimbGoalDeg = 7.f;
	float RollRateMaxDeg = 5.f;
	float GroundEffect = 0.3f;
	/** Rates now: attitude, flight path and roll change with inertia, never at once. */
	float PitchRateDeg = 0.f;
	float PathRateDeg = 0.f;
	float RollRateDeg = 0.f;
	/** Its departure (FATCFlightPlan): the leg it is on, the turn still to fly (+ right) and the way flown since lift-off. */
	FATCDeparture Departure;
	int32 DepartureLeg = 0;
	bool bInLeg = false;
	float LegTurnLeftDeg = 0.f;
	float FlownCm = 0.f;
	float HoldYawDeg = 0.f;
	FVector TakeoffLineStart = FVector::ZeroVector;
	FVector TakeoffLineDir = FVector::ForwardVector;
	float WanderLateralCm = 0.f;
	float WanderVerticalCm = 0.f;
	float WanderPhase[6] = {};
	float CrosswindKt = 0.f;

	/**
	 * The pilot on the final (user 23-11-2026: "like a pilot is actually trying to land it, small movements to adjust"):
	 * gusts push the aircraft off the centre line and the glide path, the pilot answers every second or two with a small
	 * bank or pitch input and levels the wings again once it is back. Offsets from the final, + to the right / up.
	 */
	FRandomStream PilotRandom;
	float LatCm = 0.f;
	float LatVelCms = 0.f;
	float BankCmdDeg = 0.f;
	float BankDeg = 0.f;
	float LatGustCms2 = 0.f;
	float LatInputTimer = 0.f;
	float VertCm = 0.f;
	float VertVelCms = 0.f;
	float PitchCmdDeg = 0.f;
	float PitchAdjDeg = 0.f;
	float VertGustCms2 = 0.f;
	float VertInputTimer = 0.f;
	/** How hard this pilot corrects (0.7 .. 1.3) and how quick (seconds between inputs, 0.7 .. 1.8). */
	float PilotGain = 1.f;
	float PilotDelay = 1.f;
	void FlyPilot(float DeltaSeconds, float Far);

	/**
	 * The flare and touchdown of this landing (StartLanding picks the style by operator, type and wind): flare height,
	 * sink rate at touchdown as a share of the glide path's, nose attitude in the flare, how long the nose is held up and
	 * how fast it comes down, and how far the gear compresses at touchdown (the thump of a firm landing).
	 */
	ELandingStyle LandingStyle = ELandingStyle::Normal;
	float FlareHeightCm = 1200.f;
	float TouchdownSinkShare = 0.3f;
	float FlarePitchDeg = 6.f;
	float NoseHoldSeconds = 1.5f;
	float NoseDownRate = 1.5f;
	float ThumpCm = 8.f;
	/** The nose on its way down (degrees a second) and the braking now (cm/s2): both come in gradually. */
	float NoseRateDeg = 0.f;
	float BrakeCms2 = 0.f;

	/**
	 * A sidestep in the air, measured back from the touchdown point: straight on the landing runway's final (BackStraight),
	 * an arc of SidestepRadius (BackArc long, turning TurnSign: +1 right), then the other runway's final outwards.
	 */
	bool bSidestep = false;
	FVector2D SidestepArcStart = FVector2D::ZeroVector;
	FVector2D SidestepCenter = FVector2D::ZeroVector;
	FVector2D FirstFinal = FVector2D::UnitX();
	float SidestepRadius = 0.f;
	float SidestepTurnRad = 0.f;
	float SidestepTurnSign = 1.f;
	float BackStraight = 0.f;
	float BackArc = 0.f;
	/** Ground point, heading and signed curvature (1/cm, + right) of the sidestep approach this far before touchdown. */
	void SidestepAt(float ToGoCm, FVector2D& OutPoint, FVector2D& OutHeading, float& OutCurvature) const;
	/** Builds the sidestep from the approach route's final to the landing direction; false: no sensible turn. */
	bool PlanSidestep(const ATaxiRoute* ApproachRoute);

	/** VFR (SetVfrRoute): the reporting points, their names, the height it keeps (cm above the runway), the next one. */
	TArray<FVector2D> VfrPoints;
	TArray<FName> VfrNames;
	float VfrTopCm = 0.f;
	int32 VfrNext = 0;
	/** A VFR arrival: its way in sampled every 20 m from the first point to touchdown (ground point, heading, curvature 1/cm + right, distance from the start). */
	bool bVfrApproach = false;
	TArray<FVector2D> VfrPathPoint;
	TArray<FVector2D> VfrPathHeading;
	TArray<float> VfrPathCurvature;
	TArray<float> VfrPathDist;
	float VfrPathLength = 0.f;
	/** To go at each reporting point (from the first). */
	TArray<float> VfrPointToGo;
	/** Builds the way in over VfrPoints and a base leg (on the side they are) onto a short final; the length, or 0. */
	float PlanVfrApproach();
	void VfrApproachAt(float ToGoCm, FVector2D& OutPoint, FVector2D& OutHeading, float& OutCurvature) const;
};
