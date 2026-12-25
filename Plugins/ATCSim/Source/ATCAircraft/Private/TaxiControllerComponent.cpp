#include "TaxiControllerComponent.h"
#include "AircraftCommands.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "ATCAircraft.h"
#include "AircraftTypeData.h"
#include "ATCSimSettings.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
#include "GroundObstacles.h"
#include "TaxiNetworkSubsystem.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarTaxiLookAhead(TEXT("atc.TaxiLookAhead"), 1,
	TEXT("Phase 2 B10: a taxiing aircraft looks along its swept area (wings, engines, tail at their heights) to its stopping distance and 30 m on for vehicles and "
		"helicopters, and stands before one in its way (a standing vehicle: 30 s, then it is reported and passed). 0: off"));


static TAutoConsoleVariable<int32> CVarLogLateStops(TEXT("atc.LogLateStops"), 0,
	TEXT("1 = log when traffic ahead or the end of the reservation turns up closer than a normal stop needs (what it was before, who, how close)"));

UTaxiControllerComponent::UTaxiControllerComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UTaxiControllerComponent::BeginPlay()
{
	Super::BeginPlay();

	// The controller sets the target speed first, then the movement moves
	Movement = GetOwner()->FindComponentByClass<UAircraftMovementComponent>();
	if (Movement)
	{
		Movement->AddTickPrerequisiteComponent(this);
	}
	else
	{
		UE_LOG(LogATC, Error, TEXT("%s: TaxiController needs an AircraftMovementComponent."), *GetOwner()->GetName());
	}
}

void UTaxiControllerComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (IsValid(Route))
	{
		Route->ClearGuidance(this);
	}
	if (UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr)
	{
		Network->ReleaseClaim(GetOwner());
	}
	if (JoinedRoute.IsValid())
	{
		JoinedRoute->Destroy();
	}
	Super::EndPlay(EndPlayReason);
}

float UTaxiControllerComponent::ParkingExtraCm(const UWorld* World, const FVector& End, const FVector& Direction, const UAircraftTypeData* Type)
{
	if (!Type)
	{
		return 0.f;
	}
	// Without painted stop marks: the main gear on End (ParkingShift further for a short nose)
	const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
	const TArray<float> Marks = Graph ? Graph->FindStopMarks(End, Direction) : TArray<float>();
	if (Marks.Num() == 0)
	{
		return Type->GetParkingShiftCm();
	}
	// With them: the tails in one line at the back of the stand. The shortest type (its tail 32 m behind its nose gear) on
	// the outermost mark, a longer one that much deeper in, at most the deepest; its nose gear exactly on the mark nearest to that
	const float ShortestTailCm = 3200.f;
	const float TailCm = Type->GetLengthCm() - (Type->GetNoseOffsetCm() - Type->GetWheelbaseCm());
	const float Wanted = FMath::Min(Marks[0] + FMath::Max(TailCm - ShortestTailCm, 0.f), Marks.Last());
	float Mark = Marks[0];
	for (const float Each : Marks)
	{
		Mark = FMath::Abs(Each - Wanted) < FMath::Abs(Mark - Wanted) ? Each : Mark;
	}
	return Mark - Type->GetWheelbaseCm();
}

float UTaxiControllerComponent::GetNoseOffsetCm() const
{
	return AircraftType ? AircraftType->GetNoseOffsetCm() : 1560.f + 0.12f * 3950.f;
}

float UTaxiControllerComponent::GetLengthCm() const
{
	return AircraftType ? AircraftType->GetLengthCm() : 3950.f;
}

float UTaxiControllerComponent::GetEndDistance() const
{
	if (!Route)
	{
		return 0.f;
	}
	return EndDistance >= 0.f ? FMath::Min(EndDistance, Route->GetLength()) : Route->GetLength() + (Movement ? Movement->EndExtraCm : 0.f);
}

float UTaxiControllerComponent::GetMaxSpeedCms() const
{
	const float Own = (AircraftType ? AircraftType->GetMaxTaxiSpeedCms() : 25.f * ATCUnits::KnotsToCms) * PilotTaxi;
	// Phase 3 (B11): slower in LVP C and D (UTrafficSubsystem::WeatherTaxiCapKt, placeholders in UATCRunwayOpsSettings)
	const UTrafficSubsystem* Weather = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (!Weather || Weather->WeatherTaxiCapKt <= 0.f)
	{
		return Own;
	}
	// Not while it still leaves its landing runway: off at its exit speed, then slower on the taxiway (22-12-2026: with the
	// limit from the start of the exit an E190 took 75 s more to get off 27 in LVP D)
	if (Route && Route->RunwayBeforeStartCm > 0.f && Movement)
	{
		if (WeatherCapRoute.Get() != Route.Get())
		{
			WeatherCapRoute = Route.Get();
			WeatherCapFromCm = Route->GetRunwayVacatedCm();
		}
		if (Movement->Distance < WeatherCapFromCm)
		{
			return Own;
		}
	}
	return FMath::Min(Own, Weather->WeatherTaxiCapKt * ATCUnits::KnotsToCms);
}

float UTaxiControllerComponent::GetDecelerationCms2() const
{
	return AircraftType ? AircraftType->GetDecelerationCms2() : 100.f;
}

float UTaxiControllerComponent::GetLateralAccelCms2() const
{
	return AircraftType ? AircraftType->GetMaxLateralAccelCms2() : 28.f;
}

float UTaxiControllerComponent::StopCurve(float DecelCms2, float RoomCm, float SpeedCms)
{
	// The speed that still stops in RoomCm at DecelCms2, the stop planned a second early: the brakes lag a little behind
	// (UAircraftMovementComponent::UpdateSpeed), so without that it reached the line at 4 kt and stood still at once. Now
	// the braking eases off over the last metre and it rolls onto the line at a walking pace (16-12-2026, "smooth stopping")
	const float LeadSeconds = 1.f;
	return FMath::Sqrt(2.f * DecelCms2 * FMath::Max(RoomCm - SpeedCms * LeadSeconds, 0.f));
}

float UTaxiControllerComponent::FollowCurve(float CurveCms) const
{
	// Below its speed the brakes lag behind the target (UAircraftMovementComponent::UpdateSpeed brakes at sqrt(1.4 j dv)), so
	// it aims that much lower and really slows down along the curve. Without this a 777 or an A380 reached its stop bar at
	// 1 kt and stopped at once, 2 m/s2 (21-12-2026); now every type rolls onto the line at under half a knot
	const float Speed = Movement ? Movement->Speed : 0.f;
	if (CurveCms >= Speed)
	{
		return CurveCms;
	}
	const float Planned = GetPlannedDecelCms2();
	const float Lag = Planned * Planned / (1.4f * FMath::Max(Movement->JerkCms3, 1.f));
	return FMath::Max(CurveCms - Lag, 0.f);
}

float UTaxiControllerComponent::GetPlannedDecelCms2() const
{
	return 0.7f * GetDecelerationCms2();
}

bool UTaxiControllerComponent::IsPastHoldingPoint() const
{
	if (!Route || !PlannedRoute || !Route->RouteTag.ToString().Contains(TEXT(".Rwy")))
	{
		return false;
	}
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	for (int32 Index = NextStopIndex; Index < Stops.Num(); ++Index)
	{
		if (Stops[Index].bRequiresClearance)
		{
			return false;
		}
	}
	return Stops.Num() > 0;
}

bool UTaxiControllerComponent::IsCrossingRunway() const
{
	const TArray<FTaxiStop>* Stops = Route ? &Route->GetAllStops() : nullptr;
	if (!Stops || !Movement || !Stops->IsValidIndex(NextStopIndex - 1))
	{
		return false;
	}
	const FTaxiStop& Last = (*Stops)[NextStopIndex - 1];
	return Last.bRequiresClearance && Last.Name.ToString().StartsWith(TEXT("Runway crossing")) && Movement->Distance - Last.Distance < 25000.f
		&& (State == ETaxiState::Taxiing || State == ETaxiState::Braking);
}

bool UTaxiControllerComponent::IsClearedOver(const FVector& Where, float AheadCm) const
{
	if (!Route || !Route->Spline || !Movement || bTowerHold || bHoldCommanded || (State != ETaxiState::Taxiing && State != ETaxiState::Braking))
	{
		return false;
	}
	// Where its way comes over the bar (within 15 m of it)
	const float To = FMath::Min(Movement->Distance + AheadCm, Route->Spline->GetSplineLength());
	float Over = -1.f;
	for (float At = FMath::Max(Movement->Distance - 3000.f, 0.f); At <= To; At += 500.f)
	{
		if (FVector::DistSquared2D(Route->Spline->GetLocationAtDistanceAlongSpline(At, ESplineCoordinateSpace::World), Where) < 1500.f * 1500.f)
		{
			Over = At;
			break;
		}
	}
	if (Over < 0.f)
	{
		return false;
	}
	// A stop just short of the bar (or on it) that still waits for its clearance
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	for (int32 Index = NextStopIndex; Index < Stops.Num(); ++Index)
	{
		if (Stops[Index].bRequiresClearance && Stops[Index].Distance > Over - 8000.f && Stops[Index].Distance < Over + 2000.f)
		{
			return false;
		}
	}
	return true;
}

bool UTaxiControllerComponent::CanTransition(ETaxiState From, ETaxiState To)
{
	switch (From)
	{
	case ETaxiState::Idle:    return To == ETaxiState::Taxiing;
	case ETaxiState::Taxiing: return To == ETaxiState::Braking || To == ETaxiState::Holding || To == ETaxiState::Arrived || To == ETaxiState::Idle;
	case ETaxiState::Braking: return To == ETaxiState::Holding || To == ETaxiState::Arrived || To == ETaxiState::Taxiing || To == ETaxiState::Idle;
	case ETaxiState::Holding: return To == ETaxiState::Taxiing || To == ETaxiState::Idle;
	case ETaxiState::Arrived: return To == ETaxiState::Idle;
	}
	return false;
}

bool UTaxiControllerComponent::TryTransition(ETaxiState NewState)
{
	if (NewState == State)
	{
		return true;
	}
	if (!CanTransition(State, NewState))
	{
		UE_LOG(LogATC, Warning, TEXT("%s: taxi state %s -> %s not allowed, ignored."), *GetOwner()->GetName(),
			*UEnum::GetValueAsString(State), *UEnum::GetValueAsString(NewState));
		return false;
	}

	const ETaxiState OldState = State;
	State = NewState;
	if (Route && (NewState == ETaxiState::Idle || NewState == ETaxiState::Arrived))
	{
		Route->ClearGuidance(this);
	}
	OnTaxiStateChanged.Broadcast(OldState, NewState);
	return true;
}

bool UTaxiControllerComponent::StartTaxi(ATaxiRoute* NewRoute)
{
	return StartTaxiBetween(NewRoute, -1.f, -1.f);
}

bool UTaxiControllerComponent::StartTaxiBetween(ATaxiRoute* NewRoute, float StartDistanceCm, float EndDistanceCm)
{
	// A route with parallel lanes: the taxi network picks the lane
	ATaxiRoute* Lane = NewRoute;
	UTaxiNetworkSubsystem* Network = bKeepSeparation && GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
	if (Network && NewRoute && Movement && NewRoute->Alternatives.Num() > 0)
	{
		const FVector Start = StartDistanceCm >= 0.f ? NewRoute->GetLocationAt(StartDistanceCm) : GetOwner()->GetActorLocation();
		FString Reason;
		Lane = Network->ChooseLane(GetOwner(), NewRoute, Start, &Reason);
		UE_LOG(LogATC, Display, TEXT("%s takes %s"), GetOwner()->Implements<UAircraftInfo>()
			? *IAircraftInfo::Execute_GetCallsign(GetOwner()).ToString() : *GetOwner()->GetName(), *Reason);
	}
	return StartTaxiOnLane(NewRoute, Lane, StartDistanceCm, EndDistanceCm);
}

bool UTaxiControllerComponent::StartTaxiOnLane(ATaxiRoute* NewRoute, ATaxiRoute* Lane, float StartDistanceCm, float EndDistanceCm)
{
	if (!NewRoute || !Lane || !Movement)
	{
		return false;
	}
	if (State == ETaxiState::Arrived || State == ETaxiState::Holding || State == ETaxiState::Taxiing || State == ETaxiState::Braking)
	{
		TryTransition(ETaxiState::Idle);
	}
	if (State != ETaxiState::Idle)
	{
		return false;
	}

	// On a parallel lane start and end stay at the same places
	PlannedRoute = NewRoute;
	if (Lane != NewRoute)
	{
		const FVector Start = StartDistanceCm >= 0.f ? NewRoute->GetLocationAt(StartDistanceCm) : GetOwner()->GetActorLocation();
		StartDistanceCm = StartDistanceCm >= 0.f ? UAircraftMovementComponent::GetDistanceClosestTo(Lane->Spline, Start) : StartDistanceCm;
		EndDistanceCm = EndDistanceCm >= 0.f ? UAircraftMovementComponent::GetDistanceClosestTo(Lane->Spline, NewRoute->GetLocationAt(EndDistanceCm)) : EndDistanceCm;
	}
	if (JoinedRoute.IsValid() && JoinedRoute.Get() != Lane)
	{
		JoinedRoute->Destroy();
		JoinedRoute = nullptr;
	}

	Route = Lane;
	EndDistance = EndDistanceCm;
	const float StartDistance = StartDistanceCm >= 0.f ? FMath::Min(StartDistanceCm, Route->GetLength())
		: UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, GetOwner()->GetActorLocation());
	Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, StartDistance);
	// Onto a stand: up to where its nose belongs, the nose gear on its painted stop mark (user 16-12-2026)
	Movement->EndExtraCm = EndDistance < 0.f && AircraftType && Route->RouteTag.ToString().Contains(TEXT(".Arr"))
		? UTaxiControllerComponent::ParkingExtraCm(GetWorld(), Route->GetLocationAt(Route->GetLength()), Route->Spline->GetDirectionAtDistanceAlongSpline(Route->GetLength(), ESplineCoordinateSpace::World), AircraftType)
		: 0.f;
	TrafficAhead = nullptr;
	CachedBlocker = nullptr;
	CachedGap = BIG_NUMBER;
	ObstaclesPassed.Reset();
	TrafficRefresh = 0.f;
	Authority = BIG_NUMBER;
	ClaimBlocker = nullptr;

	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	NextStopIndex = 0;
	while (NextStopIndex < Stops.Num() && Stops[NextStopIndex].Distance <= StartDistance + StopToleranceCm)
	{
		++NextStopIndex;
	}
	NextWaypointIndex = 0;
	while (NextWaypointIndex < Route->Waypoints.Num() && Route->Waypoints[NextWaypointIndex].Distance <= StartDistance)
	{
		++NextWaypointIndex;
	}
	CurrentZoneIndex = INDEX_NONE;
	bHoldCommanded = false;
	bWaitingForClearance = false;

	return TryTransition(ETaxiState::Taxiing);
}

void UTaxiControllerComponent::SetTemporaryRoute(ATaxiRoute* Temporary)
{
	ATaxiRoute* Old = JoinedRoute.Get();
	JoinedRoute = Temporary;
	if (Old && Old != Temporary && Old != Route)
	{
		Old->Destroy();
	}
}

void UTaxiControllerComponent::DropFinishedRoute()
{
	ATaxiRoute* Own = JoinedRoute.Get();
	if (!Own || (Own != Route && Own != PlannedRoute))
	{
		return;
	}
	if (Movement)
	{
		Movement->ClearPath();
	}
	Route = nullptr;
	PlannedRoute = nullptr;
	JoinedRoute = nullptr;
	Own->Destroy();
}

bool UTaxiControllerComponent::StartTaxiVia(const TArray<ATaxiRoute*>& InLegs)
{
	ATaxiRoute* Joined = ATaxiRoute::JoinRoutes(this, InLegs);
	if (!Joined)
	{
		return false;
	}
	ATaxiRoute* Old = JoinedRoute.Get();
	JoinedRoute = Joined;
	const bool bStarted = StartTaxi(Joined);
	if (Old && Old != Route)
	{
		Old->Destroy();
	}
	return bStarted;
}

FString UTaxiControllerComponent::GetWaitingStopName() const
{
	if (State != ETaxiState::Holding || !bWaitingForClearance || !Route)
	{
		return FString();
	}
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	return Stops.IsValidIndex(NextStopIndex) ? Stops[NextStopIndex].Name.ToString() : FString();
}

bool UTaxiControllerComponent::HoldPosition()
{
	if (State != ETaxiState::Taxiing && State != ETaxiState::Braking)
	{
		return false;
	}
	bHoldCommanded = true;
	return TryTransition(ETaxiState::Braking);
}

bool UTaxiControllerComponent::ContinueTaxi()
{
	if (State == ETaxiState::Braking && bHoldCommanded)
	{
		// Hold cancelled before standing still
		bHoldCommanded = false;
		return TryTransition(ETaxiState::Taxiing);
	}
	if (State == ETaxiState::Taxiing || State == ETaxiState::Braking)
	{
		// Clearance before reaching the stop ("cleared to line up" while still taxiing): drive through it
		const TArray<FTaxiStop>& Stops = Route->GetAllStops();
		if (Stops.IsValidIndex(NextStopIndex) && Stops[NextStopIndex].bRequiresClearance)
		{
			++NextStopIndex;
			return TryTransition(ETaxiState::Taxiing);
		}
		return false;
	}
	if (State != ETaxiState::Holding)
	{
		return false;
	}

	if (bHoldCommanded)
	{
		bHoldCommanded = false;
	}
	else
	{
		++NextStopIndex;
	}
	bWaitingForClearance = false;
	return TryTransition(ETaxiState::Taxiing);
}

void UTaxiControllerComponent::Abort()
{
	if (Movement)
	{
		Movement->StopImmediately();
	}
	TryTransition(ETaxiState::Idle);
}

void UTaxiControllerComponent::CheckObstaclesAhead(UGroundObstacleSubsystem* Obstacles, float AtDistance)
{
	ObstacleStopCm = -1.f;
	if (!Route || !Route->Spline || !Movement || !Obstacles || Obstacles->Num() == 0)
	{
		return;
	}
	// From where it is to its stopping distance and 30 m on (and a wheelbase more: the nose gear leads)
	const float Length = Route->GetLength();
	const bool bTrack = Movement->bNoseAlongTravel && UAircraftMovementComponent::TracksNoseGear();
	const float To = FMath::Min(AtDistance + Movement->GetBrakingDistance() + 3000.f, Length);
	TArray<FTransform> Poses = { GetOwner()->GetActorTransform() };
	if (bTrack)
	{
		UAircraftMovementComponent::TrackPoses(Route->Spline, AtDistance, To, 300.f, Movement->WheelbaseCm, Poses);
	}
	else
	{
		for (float Distance = AtDistance; Distance <= To; Distance += 300.f)
		{
			const FVector Heading = UAircraftMovementComponent::HeadingOn(Route->Spline, Distance, Movement->WheelbaseCm, true, Movement->bNoseAlongTravel);
			if (!Heading.IsNearlyZero())
			{
				Poses.Add(FTransform(Heading.Rotation(), UAircraftMovementComponent::PointOn(Route->Spline, Distance)));
			}
		}
	}
	// Left out: one it already passed after waiting, and what touches it where it stands now behind its main gear (it drives
	// on) or standing ahead without it having come up to it (it was there first: reported once, by the look-ahead of others)
	TSet<const AActor*> Ignore;
	for (const TWeakObjectPtr<AActor>& Passed : ObstaclesPassed)
	{
		if (Passed.IsValid())
		{
			Ignore.Add(Passed.Get());
		}
	}
	const FVector Gear = GetOwner()->GetActorLocation();
	FGroundObstacleHit Hit;
	AActor* Obstacle = nullptr;
	for (int32 Try = 0; Try < 4 && !Obstacle; ++Try)
	{
		Hit = FGroundObstacleHit();
		if (!Obstacles->FindInSweep(AircraftType, Poses, 100.f, GetOwner(), Hit, &Ignore) || !Hit.Actor.IsValid())
		{
			ObstacleActor = nullptr;
			return;
		}
		AActor* Found = Hit.Actor.Get();
		const bool bAhead = FVector::DotProduct(Found->GetActorLocation() - Gear, GetOwner()->GetActorForwardVector()) > 0.f;
		if (Hit.Pose == 0 && (!bAhead || (!Hit.bMoving && ObstacleActor != Found)))
		{
			Ignore.Add(Found);
			continue;
		}
		Obstacle = Found;
	}
	if (!Obstacle)
	{
		ObstacleActor = nullptr;
		return;
	}
	const float Now = GetWorld()->GetTimeSeconds();
	if (ObstacleActor != Obstacle)
	{
		ObstacleActor = Obstacle;
		ObstacleSince = Now;
		UGroundObstacleSubsystem::FStats& Stats = Obstacles->Stats;
		++(Hit.Kind == EGroundObstacleKind::Helicopter ? Stats.TaxiStopsHelicopter : Stats.TaxiStopsVehicle);
		UE_LOG(LogATC, Display, TEXT("Taxi look-ahead: %s stops for %s in its way (its %s, %.0f m ahead, %s)"), GetOwner()->Implements<UAircraftInfo>() ? *IAircraftInfo::Execute_GetCallsign(GetOwner()).ToString() : *GetOwner()->GetName(), *Hit.What, *Hit.Part,
			FMath::Max(Hit.Pose - 1, 0) * 3.f, Hit.bMoving ? TEXT("moving") : TEXT("standing"));
	}
	// A vehicle that stands in its way for 30 s does not go away by itself: reported, and passed (no deadlock)
	if (!Hit.bMoving && Hit.Kind == EGroundObstacleKind::Vehicle && Now - ObstacleSince > 30.f)
	{
		++Obstacles->Stats.StandingInTheWay;
		UE_LOG(LogATC, Warning, TEXT("Taxi look-ahead: %s waited 30 s for %s standing in its way (its %s): passes it"), GetOwner()->Implements<UAircraftInfo>() ? *IAircraftInfo::Execute_GetCallsign(GetOwner()).ToString() : *GetOwner()->GetName(), *Hit.What, *Hit.Part);
		ObstaclesPassed.AddUnique(Obstacle);
		ObstacleActor = nullptr;
		return;
	}
	// Its nose 5 m before the first pose that touches it
	const float Along = bTrack ? AtDistance + FMath::Max(Hit.Pose - 1, 0) * 300.f : AtDistance + FMath::Max(Hit.Pose - 1, 0) * 300.f;
	ObstacleStopCm = FMath::Max(Along - 500.f, AtDistance);
}

float UTaxiControllerComponent::CurveSpeed(float CurvatureInvCm, float MaxLateralAccelCms2)
{
	return CurvatureInvCm > KINDA_SMALL_NUMBER ? FMath::Sqrt(MaxLateralAccelCms2 / CurvatureInvCm) : BIG_NUMBER;
}

float UTaxiControllerComponent::LateralShare(float RadiusCm)
{
	// 25 m 0.62, 100 m 1, 300 m 1.9, from 550 m (a rapid exit) 2.8
	const FVector2D Points[] = { FVector2D(2500.f, 0.62f), FVector2D(10000.f, 1.f), FVector2D(30000.f, 1.9f), FVector2D(55000.f, 2.8f) };
	if (RadiusCm <= Points[0].X)
	{
		return Points[0].Y;
	}
	for (int32 Index = 1; Index < UE_ARRAY_COUNT(Points); ++Index)
	{
		if (RadiusCm < Points[Index].X)
		{
			return FMath::GetMappedRangeValueClamped(FVector2D(Points[Index - 1].X, Points[Index].X), FVector2D(Points[Index - 1].Y, Points[Index].Y), double(RadiusCm));
		}
	}
	return Points[UE_ARRAY_COUNT(Points) - 1].Y;
}

float UTaxiControllerComponent::GetCurveSpeedLimit(float AtDistance, float CurrentSpeed) const
{
	const float Decel = GetPlannedDecelCms2();
	// The bend over the aircraft's own length, not every kink in the line
	const float Window = FMath::Max(SampleStepCm, 2500.f);
	const float BrakeDistance = CurrentSpeed * CurrentSpeed / (2.f * Decel) + MinLookAheadCm;
	const float Length = Route->GetLength();
	float Limit = GetMaxSpeedCms();
	// With the nose gear on the line (atc.NoseGearTracking) the nose wheel is in a bend a wheelbase before the main gear: it
	// is slow by then (Phase 2 B9)
	const float NoseLead = Movement && Movement->bNoseAlongTravel && UAircraftMovementComponent::TracksNoseGear() ? Movement->WheelbaseCm : 0.f;

	// At fixed places on the route, so the limit changes smoothly as the aircraft comes closer
	for (float Place = FMath::FloorToFloat(AtDistance / SampleStepCm) * SampleStepCm; Place < AtDistance + NoseLead + BrakeDistance && Place < Length; Place += SampleStepCm)
	{
		const float Ahead = FMath::Max(Place - AtDistance - NoseLead, 0.f);
		const FVector T0 = Route->GetDirectionAt(Place);
		const FVector T1 = Route->GetDirectionAt(FMath::Min(Place + Window, Length));
		const float Curvature = FMath::Acos(FMath::Clamp(FVector::DotProduct(T0, T1), -1.f, 1.f)) / Window;
		const float Radius = Curvature > KINDA_SMALL_NUMBER * 0.01f ? 1.f / Curvature : BIG_NUMBER;
		// 3 kt at the least: slower than a walk nobody goes through a turn
		const float TurnSpeed = FMath::Max(CurveSpeed(Curvature, GetLateralAccelCms2() * LateralShare(Radius)) * PilotTurn, 3.f * ATCUnits::KnotsToCms);
		if (TurnSpeed < Limit)
		{
			// Speed allowed now = turn speed plus what can still be braked away before that point: v^2 = v_turn^2 + 2*a*d
			Limit = FMath::Min(Limit, FMath::Sqrt(TurnSpeed * TurnSpeed + 2.f * Decel * Ahead));
		}
	}
	return Limit;
}

void UTaxiControllerComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Route || !Movement)
	{
		return;
	}
	if (State == ETaxiState::Taxiing || State == ETaxiState::Braking)
	{
		TickDriving(DeltaTime);
	}
	else if (State == ETaxiState::Holding)
	{
		TickHolding(DeltaTime);
	}
	if (State == ETaxiState::Taxiing || State == ETaxiState::Braking || State == ETaxiState::Holding)
	{
		Route->ShowGuidance(this, Movement->Distance, NextStopIndex);
	}
}

float UTaxiControllerComponent::GetTrafficSpeedLimit(float DeltaTime, float& OutStopRoomCm)
{
	OutStopRoomCm = BIG_NUMBER;
	UTrafficSubsystem* Traffic = bKeepSeparation && GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (!Traffic)
	{
		return BIG_NUMBER;
	}
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	// More room behind a big one: 25 % behind a heavy, 60 % behind an A380
	const IAircraftInfo* Ahead = Cast<IAircraftInfo>(CachedBlocker.Get());
	const UAircraftTypeData* AheadType = Ahead ? IAircraftInfo::Execute_GetAircraftType(CachedBlocker.Get()) : nullptr;
	const EWakeCategory AheadWake = AheadType ? AheadType->WakeCategory : EWakeCategory::Medium;
	const float Separation = Settings->TaxiSeparationM * ATCUnits::MetersToCm * (AheadWake == EWakeCategory::Super ? 1.6f : AheadWake == EWakeCategory::Heavy ? 1.25f : 1.f);
	const float Decel = GetPlannedDecelCms2();

	TrafficRefresh -= DeltaTime;
	if (TrafficRefresh <= 0.f)
	{
		TrafficRefresh = 0.2f;
		const float LookAhead = Separation + Movement->Speed * Movement->Speed / (2.f * Decel) + Settings->TrafficLookAheadM * ATCUnits::MetersToCm;
		const AActor* BlockerBefore = CachedBlocker.Get();
		const float RoomBefore = Authority < BIG_NUMBER ? Authority - (Movement->Distance + GetNoseOffsetCm()) - 200.f : BIG_NUMBER;
		CachedBlocker = Traffic->FindTrafficAhead(GetOwner(), LookAhead, CachedGap);
		CachedAtDistance = Movement->Distance;
		// The reserved stretch reaches as far as the look for traffic: nobody else drives into it
		UpdateClaim(LookAhead, Separation);
		if (CVarLogLateStops.GetValueOnGameThread() && Movement->Speed > 2.f * ATCUnits::KnotsToCms)
		{
			// A normal stop from here: the planned braking curve with its second of lead
			const float Needs = Movement->Speed * Movement->Speed / (2.f * Decel) + Movement->Speed;
			auto Name = [](const AActor* Actor)
			{
				const UAircraftIdentityComponent* Identity = Actor ? Actor->FindComponentByClass<UAircraftIdentityComponent>() : nullptr;
				return Identity ? Identity->Callsign.ToString() : GetNameSafe(Actor);
			};
			const AActor* Now = CachedBlocker.Get();
			if (Now && Now != BlockerBefore && CachedGap - Separation < Needs)
			{
				const AATCAircraft* Other = Cast<AATCAircraft>(Now);
				const float Along = Other ? float(Other->GetActorForwardVector() | GetOwner()->GetActorForwardVector()) : 0.f;
				UE_LOG(LogATC, Display, TEXT("LateStop: %s at %.0f kt sees %s ahead %.1f m away (room %.1f m, a normal stop needs %.1f m), heading dot %.2f, before: %s"),
					*Name(GetOwner()), Movement->Speed / ATCUnits::KnotsToCms, *Name(Now), CachedGap / 100.f, (CachedGap - Separation) / 100.f, Needs / 100.f, Along, *Name(BlockerBefore));
			}
			const float RoomNow = Authority < BIG_NUMBER ? Authority - (Movement->Distance + GetNoseOffsetCm()) - 200.f : BIG_NUMBER;
			if (RoomNow < Needs && RoomBefore >= Needs + Movement->Speed * 0.2f)
			{
				UE_LOG(LogATC, Display, TEXT("LateStop: %s at %.0f kt: reservation room %s -> %.1f m (a normal stop needs %.1f m), next piece %s, at %.0f m of %s"),
					*Name(GetOwner()), Movement->Speed / ATCUnits::KnotsToCms, RoomBefore < BIG_NUMBER ? *FString::Printf(TEXT("%.1f m"), RoomBefore / 100.f) : TEXT("open"),
					RoomNow / 100.f, Needs / 100.f, *Name(ClaimBlocker.Get()), Movement->Distance / 100.f, *GetNameSafe(Route));
			}
		}
	}
	AActor* Blocker = CachedBlocker.Get();
	const float Gap = CachedGap - (Movement->Distance - CachedAtDistance);
	const float Speed = Movement->Speed;
	float Limit = BIG_NUMBER;
	if (Blocker)
	{
		const float Curve = StopCurve(Decel, Gap - Separation, Speed);
		Limit = FollowCurve(Curve);
		OutStopRoomCm = Gap - Separation;
		// Seen late, well above its braking curve (traffic that joined the line ahead): no emergency while half the separation
		// still leaves room for a normal stop. It slows down at about its planned braking until the distance is back, and
		// otherwise brakes only as hard as that half needs (21-12-2026: "te weinig afstand is geen noodgeval zolang er nog
		// ruimte is")
		const float HardRoom = Gap - 0.5f * Separation;
		if (Curve < Speed - 1.5f * Decel)
		{
			OutStopRoomCm = HardRoom;
			if (HardRoom > Speed * Speed / (2.f * Decel) + Speed)
			{
				Limit = Speed - Decel;
			}
		}
	}

	// Never past the end of the reserved stretch: the nose stops 2 m before it
	const float Reserved = Authority - (Movement->Distance + GetNoseOffsetCm());
	if (Authority < BIG_NUMBER)
	{
		Limit = FMath::Min(Limit, FollowCurve(StopCurve(Decel, Reserved - 200.f, Speed)));
		OutStopRoomCm = FMath::Min(OutStopRoomCm, Reserved - 200.f);
	}
	LastTrafficRoomCm = Blocker ? Gap - Separation : BIG_NUMBER;
	LastReservedRoomCm = Authority < BIG_NUMBER ? Reserved - 200.f : BIG_NUMBER;

	// Report only traffic that is close enough to matter, not everything within look-ahead
	AActor* Relevant = Blocker && Gap < Separation + 10000.f ? Blocker : nullptr;
	if (!Relevant && ClaimBlocker.IsValid() && Reserved < 10000.f)
	{
		Relevant = ClaimBlocker.Get();
	}
	ClearSeconds = Relevant ? 0.f : ClearSeconds + DeltaTime;
	if (Relevant ? Relevant != TrafficAhead.Get() : (TrafficAhead.IsValid() && ClearSeconds > 2.f))
	{
		TrafficAhead = Relevant;
		OnTrafficAhead.Broadcast(Relevant);
	}
	return Limit;
}

void UTaxiControllerComponent::UpdateClaim(float LookAheadCm, float SeparationCm)
{
	UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();
	if (!Network)
	{
		Authority = BIG_NUMBER;
		return;
	}
	const float Nose = Movement->Distance + GetNoseOffsetCm();
	FTaxiClaimRequest Request;
	Request.Route = Route;
	Request.FrontCm = Nose;
	Request.RearCm = Nose - GetLengthCm();
	Request.WantedCm = Nose + LookAheadCm;
	// Not past a stop where it will wait for a clearance, nor past the end of this taxi
	Request.LimitCm = GetEndDistance() + GetNoseOffsetCm();
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	for (int32 Index = NextStopIndex; Index < Stops.Num(); ++Index)
	{
		if (Stops[Index].bRequiresClearance)
		{
			Request.LimitCm = FMath::Min(Request.LimitCm, Stops[Index].Distance + GetNoseOffsetCm());
			break;
		}
	}
	Request.LimitCm += 100.f;
	Request.HalfSpanCm = AircraftType ? AircraftType->GetHalfSpanCm() : 1790.f;
	Request.LengthCm = GetLengthCm();
	Request.NoseOffsetCm = GetNoseOffsetCm();
	Request.RoomAheadCm = CachedBlocker.IsValid() ? FMath::Max(CachedGap - SeparationCm, 0.f) : BIG_NUMBER;
	Request.bPriority = bPriority;
	// The separation the others keep behind this one: 25 % more behind a heavy, 60 % behind an A380
	const EWakeCategory OwnWake = AircraftType ? AircraftType->WakeCategory : EWakeCategory::Medium;
	Request.FollowGapCm = GetDefault<UATCSimSettings>()->TaxiSeparationM * ATCUnits::MetersToCm
		* (OwnWake == EWakeCategory::Super ? 1.6f : OwnWake == EWakeCategory::Heavy ? 1.25f : 1.f);
	// Standing at its distance behind the aircraft ahead: it waits for that one
	Request.HeldBy = CachedBlocker.IsValid() && Movement->Speed < 100.f && CachedGap - SeparationCm < 1000.f ? CachedBlocker.Get() : nullptr;
	AActor* Blocker = nullptr;
	Authority = Network->UpdateClaim(GetOwner(), Request, Blocker);
	ClaimBlocker = Blocker;
}

void UTaxiControllerComponent::TickDriving(float DeltaTime)
{
	const float D = Movement->Distance;
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();

	// Events along the way
	while (NextWaypointIndex < Route->Waypoints.Num() && Route->Waypoints[NextWaypointIndex].Distance <= D)
	{
		OnWaypointPassed.Broadcast(Route->Waypoints[NextWaypointIndex].Name);
		++NextWaypointIndex;
	}
	const int32 ZoneIndex = Route->GetZoneIndexAt(D);
	if (ZoneIndex != CurrentZoneIndex)
	{
		CurrentZoneIndex = ZoneIndex;
		if (ZoneIndex != INDEX_NONE)
		{
			OnSpeedZoneEntered.Broadcast(Route->SpeedZones[ZoneIndex].MaxSpeedKt);
		}
	}

	// HoldPosition: just brake to zero, then hold where we are
	if (bHoldCommanded)
	{
		Movement->SetTargetSpeed(0.f);
		if (Movement->Speed <= KINDA_SMALL_NUMBER)
		{
			TryTransition(ETaxiState::Holding);
		}
		return;
	}

	// The lowest of the six limits
	float Target = FMath::Min(GetMaxSpeedCms(), Route->GetZoneLimitKt(D) * ATCUnits::KnotsToCms);
	if (CommandedSpeedKt > 0.f)
	{
		Target = FMath::Min(Target, CommandedSpeedKt * ATCUnits::KnotsToCms);
	}
	Target = FMath::Min(Target, GetCurveSpeedLimit(D, Movement->Speed));
	// The nose wheel turned far: walking pace (6 kt over 45 degrees, 3 kt over 60), whatever the bend ahead says (Phase 2 B9)
	const float Steering = FMath::Abs(Movement->GetSteeringDeg());
	if (Steering > 45.f)
	{
		Target = FMath::Min(Target, (Steering > 60.f ? 3.f : 6.f) * ATCUnits::KnotsToCms);
	}
	if (AircraftType && Steering > 1.f)
	{
		UAircraftMovementComponent::FSteerStats& Stats = UAircraftMovementComponent::SteerStats();
		const float Share = Steering / AircraftType->GetMaxNoseSteeringDeg();
		if (Share > Stats.MaxShare)
		{
			Stats.MaxShare = Share;
			Stats.MaxDeg = Steering;
			Stats.Worst = FString::Printf(TEXT("%s (%s) on %s at %.0f m"), GetOwner()->Implements<UAircraftInfo>() ? *IAircraftInfo::Execute_GetCallsign(GetOwner()).ToString() : *GetOwner()->GetName(), *AircraftType->ICAOType.ToString(), *Route->RouteTag.ToString(), D / 100.f);
		}
		if (Share > 1.f && Movement->Speed > 1.f)
		{
			Stats.SecondsOver += DeltaTime;
		}
	}

	// A stop beyond the end of this taxi does not count: the aircraft arrives at the end
	const float End = GetEndDistance();
	const bool bHasStop = Stops.IsValidIndex(NextStopIndex) && Stops[NextStopIndex].Distance < End - StopToleranceCm;
	const float StopDistance = bHasStop ? Stops[NextStopIndex].Distance : End;
	const float Remaining = FMath::Max(StopDistance - D, 0.f);
	Target = FMath::Min(Target, FollowCurve(StopCurve(GetPlannedDecelCms2(), Remaining, Movement->Speed)));
	// Onto the stand: 5 kt over the last part, a walking pace at the end
	if (!bHasStop && Remaining < DockingLengthCm && Route->RouteTag.ToString().Contains(TEXT(".Arr")))
	{
		Target = FMath::Min(Target, FMath::Lerp(45.f, 5.f * ATCUnits::KnotsToCms, FMath::Clamp(Remaining / DockingLengthCm, 0.f, 1.f)));
	}
	if (Remaining > StopToleranceCm)
	{
		// Creep the last centimetres, otherwise sqrt(2ad) never quite reaches the line
		Target = FMath::Max(Target, FMath::Min(20.f, Remaining / FMath::Max(DeltaTime, 0.001f)));
	}
	// A vehicle or helicopter in its swept area ahead (Phase 2 B10): it stands before it
	float ObstacleRoom = BIG_NUMBER;
	if (UGroundObstacleSubsystem* Obstacles = CVarTaxiLookAhead.GetValueOnGameThread() > 0 && GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		ObstacleCheckIn -= DeltaTime;
		if (ObstacleCheckIn <= 0.f)
		{
			ObstacleCheckIn = 0.5f;
			CheckObstaclesAhead(Obstacles, D);
		}
		if (ObstacleStopCm >= 0.f)
		{
			ObstacleRoom = FMath::Max(ObstacleStopCm - D, 0.f);
			Target = FMath::Min(Target, FollowCurve(StopCurve(GetPlannedDecelCms2(), ObstacleRoom, Movement->Speed)));
		}
	}
	float StopRoom = BIG_NUMBER;
	Target = FMath::Min(Target, GetTrafficSpeedLimit(DeltaTime, StopRoom));
	StopRoom = FMath::Min(StopRoom, ObstacleRoom);
	Movement->SetTargetSpeed(bTowerHold ? 0.f : Target);

	// Normally the planned braking of the type; when traffic or the end of the reservation needs more (just after a
	// landing, or traffic seen late) it brakes harder, up to three times that, like a real aircraft can
	const float Planned = GetDecelerationCms2();
	const float Needed = StopRoom < BIG_NUMBER ? FMath::Square(Movement->Speed) / (2.f * FMath::Max(StopRoom, 50.f)) : 0.f;
	Movement->DecelerationCms2 = FMath::Clamp(Needed * 1.2f, Planned, 3.f * Planned);
	Movement->bUrgent = Needed > 0.95f * Planned;
	if (bTowerHold)
	{
		// Stopped from the tower: the brakes come in at once, twice the planned braking
		Movement->DecelerationCms2 = FMath::Max(Movement->DecelerationCms2, 2.f * Planned);
		Movement->bUrgent = true;
		if (Remaining > StopToleranceCm || Movement->Speed > KINDA_SMALL_NUMBER)
		{
			return;
		}
	}

	if (State == ETaxiState::Taxiing && Remaining <= Movement->GetBrakingDistance() + 500.f)
	{
		TryTransition(ETaxiState::Braking);
	}
	else if (State == ETaxiState::Braking && Remaining > Movement->GetBrakingDistance() + 1500.f)
	{
		TryTransition(ETaxiState::Taxiing);
	}

	if (Remaining > StopToleranceCm)
	{
		return;
	}

	Movement->StopImmediately();
	if (bHasStop)
	{
		const FTaxiStop& Stop = Stops[NextStopIndex];
		bWaitingForClearance = Stop.bRequiresClearance || !bAutoContinue;
		HoldTimer = Stop.HoldTime;
		TryTransition(ETaxiState::Holding);
		OnStopReached.Broadcast(Stop);
	}
	else
	{
		TryTransition(ETaxiState::Arrived);
		OnRouteFinished.Broadcast();
	}
}

void UTaxiControllerComponent::TickHolding(float DeltaTime)
{
	Movement->SetTargetSpeed(0.f);
	if (bHoldCommanded || bWaitingForClearance || bTowerHold)
	{
		return;
	}

	HoldTimer -= DeltaTime;
	if (HoldTimer <= 0.f)
	{
		ContinueTaxi();
	}
}
