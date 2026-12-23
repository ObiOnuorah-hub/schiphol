#include "AircraftSpawnSubsystem.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftSpawnPoint.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCSimSettings.h"
#include "ATCUnits.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "TimerManager.h"
#include "HAL/IConsoleManager.h"

namespace
{
	/** Landing direction: along the first 20 m of the arrival route, which starts on the runway (like AATCAircraft::StartLanding). */
	FVector RunwayDirection(const ATaxiRoute* Route, float StartCm)
	{
		return (Route->GetLocationAt(FMath::Min(StartCm + 2000.f, Route->GetLength())) - Route->GetLocationAt(StartCm)).GetSafeNormal2D();
	}
}

bool UAircraftSpawnSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UAircraftSpawnSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(QueueTimer);
	}
	Super::Deinitialize();
}

void UAircraftSpawnSubsystem::RegisterSpawnPoint(AAircraftSpawnPoint* SpawnPoint) { SpawnPoints.AddUnique(SpawnPoint); }
void UAircraftSpawnSubsystem::UnregisterSpawnPoint(AAircraftSpawnPoint* SpawnPoint) { SpawnPoints.Remove(SpawnPoint); }

AAircraftSpawnPoint* UAircraftSpawnSubsystem::FindSpawnPoint(FGameplayTag SpawnPointTag) const
{
	for (const TWeakObjectPtr<AAircraftSpawnPoint>& Entry : SpawnPoints)
	{
		if (Entry.IsValid() && Entry->SpawnPointTag == SpawnPointTag)
		{
			return Entry.Get();
		}
	}
	return nullptr;
}

bool UAircraftSpawnSubsystem::IsCallsignInUse(FName Callsign) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (Traffic && Traffic->FindAircraft(Callsign))
	{
		return true;
	}
	return Queue.ContainsByPredicate([Callsign](const FAircraftSpawnRequest& Waiting) { return Waiting.Callsign == Callsign; });
}

FName UAircraftSpawnSubsystem::MakeCallsign(const TArray<FString>& Airlines)
{
	for (int32 Attempt = 0; Attempt < 100; ++Attempt)
	{
		const FString Airline = Airlines.Num() > 0 ? Airlines[Random.RandHelper(Airlines.Num())] : FString(TEXT("ATC"));
		const FName Callsign(*FString::Printf(TEXT("%s%d"), *Airline, Random.RandRange(100, 1999)));
		if (!IsCallsignInUse(Callsign))
		{
			return Callsign;
		}
	}
	return NAME_None;
}

bool UAircraftSpawnSubsystem::Resolve(FAircraftSpawnRequest& Request)
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Request.Route && Traffic && Request.RouteTag.IsValid())
	{
		Request.Route = Traffic->FindRoute(Request.RouteTag);
	}
	// A departure route by name only (the fixed routes are gone from the map, step 7): planned once the type is known
	const bool bPlan = !Request.Route && !Request.StandTag.IsValid() && Traffic && Request.RouteTag.IsValid() && UTrafficSubsystem::UsesDynamicRoutes()
		&& Request.RouteTag.ToString().Contains(TEXT(".Rwy"));
	if (!Request.Route && !Request.StandTag.IsValid() && !bPlan)
	{
		UE_LOG(LogATC, Warning, TEXT("Spawn %s: no route %s and no stand."), *Request.Callsign.ToString(), *Request.RouteTag.ToString());
		return false;
	}

	// Type and airline from the mix when the request does not name them
	TArray<FString> Airlines;
	if (Request.TrafficMix)
	{
		if (const FTrafficMixEntry* Entry = Request.TrafficMix->Pick(Random))
		{
			Airlines = Entry->Airlines;
			if (!Request.Type)
			{
				Request.Type = Entry->Type.LoadSynchronous();
			}
		}
		if (!Request.AircraftClass)
		{
			Request.AircraftClass = Request.TrafficMix->AircraftClass.LoadSynchronous();
		}
	}
	if (!Request.Type)
	{
		UE_LOG(LogATC, Warning, TEXT("Spawn %s: no aircraft type and no traffic mix."), *Request.Callsign.ToString());
		return false;
	}
	if (!Request.AircraftClass)
	{
		Request.AircraftClass = LoadClass<AATCAircraft>(nullptr, TEXT("/ATCSim/Blueprints/BP_Aircraft_Base.BP_Aircraft_Base_C"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	if (!Request.AircraftClass)
	{
		Request.AircraftClass = AATCAircraft::StaticClass();
	}
	if (Request.Callsign.IsNone())
	{
		Request.Callsign = MakeCallsign(Airlines);
	}
	if (Request.Callsign.IsNone())
	{
		return false;
	}
	if (bPlan)
	{
		// From the end of its gate's pushback over the taxi network; the route goes with the aircraft (TrySpawn)
		Request.Route = Traffic->PlanDepartureRouteFromGate(Request.RouteTag, Request.Type);
		if (!Request.Route)
		{
			UE_LOG(LogATC, Warning, TEXT("Spawn %s: no route %s in the map and no way over the taxi network from its gate."), *Request.Callsign.ToString(),
				*Request.RouteTag.ToString());
			return false;
		}
	}
	return true;
}

FName UAircraftSpawnSubsystem::RequestSpawn(const FAircraftSpawnRequest& InRequest)
{
	// Resolved once, so a queued aircraft keeps its callsign and type while it waits
	FAircraftSpawnRequest Request = InRequest;
	if (!Resolve(Request))
	{
		return NAME_None;
	}
	if (IsCallsignInUse(Request.Callsign))
	{
		UE_LOG(LogATC, Warning, TEXT("Spawn %s: callsign already in use."), *Request.Callsign.ToString());
		if (Request.Route && Request.Route->bTemporary && Request.Route != InRequest.Route)
		{
			Request.Route->Destroy();   // planned for this request alone
		}
		return NAME_None;
	}

	AActor* Blocker = nullptr;
	if (TrySpawn(Request, Blocker))
	{
		return Request.Callsign;
	}
	if (!Request.Route && !Blocker)
	{
		return NAME_None;   // stand not found: waiting does not help
	}

	if (Request.bPriority)
	{
		Queue.Insert(Request, 0);
	}
	else
	{
		Queue.Add(Request);
	}
	UE_LOG(LogATC, Display, TEXT("%s %s %s"), *Request.Callsign.ToString(), *TAG_ATC_Event_Traffic_Queued.GetTag().ToString(),
		Blocker ? *FString::Printf(TEXT("(behind %s)"), *Blocker->GetName()) : TEXT(""));
	if (UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->BroadcastAircraftEvent(nullptr, TAG_ATC_Event_Traffic_Queued, Request.Callsign.ToString());
	}
	if (!GetWorld()->GetTimerManager().IsTimerActive(QueueTimer))
	{
		GetWorld()->GetTimerManager().SetTimer(QueueTimer, this, &UAircraftSpawnSubsystem::ProcessQueue, 0.5f, true);
	}
	return Request.Callsign;
}

AATCAircraft* UAircraftSpawnSubsystem::TrySpawn(const FAircraftSpawnRequest& InRequest, AActor*& OutBlocker)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_TrySpawn);
	OutBlocker = nullptr;
	FAircraftSpawnRequest Request = InRequest;
	if ((!Request.Route && !Request.StandTag.IsValid()) || !Request.Type || !Request.AircraftClass || Request.Callsign.IsNone())
	{
		if (!Resolve(Request))
		{
			return nullptr;
		}
	}
	// A route planned just now for this request alone: gone again when the aircraft does not come now
	ATaxiRoute* PlannedHere = Request.Route && Request.Route != InRequest.Route && Request.Route->bTemporary ? Request.Route.Get() : nullptr;
	bool bSpawned = false;
	ON_SCOPE_EXIT
	{
		if (PlannedHere && !bSpawned)
		{
			PlannedHere->Destroy();
		}
	};
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic)
	{
		return nullptr;
	}

	// On a stand: the ordinary scenario spawn, with the route as taxi route after pushback
	if (Request.StandTag.IsValid())
	{
		AStand* Stand = Traffic->FindStand(Request.StandTag);
		if (Stand && Stand->GetOccupant())
		{
			OutBlocker = Stand->GetOccupant();
			return nullptr;
		}
		AATCAircraft* Parked = Traffic->SpawnAircraft(Request.AircraftClass, Request.Type, Request.Callsign, Request.StandTag,
			Request.Route ? Request.Route->RouteTag : Request.RouteTag, true);
		if (Parked)
		{
			Parked->Identity->bRemoveAtRouteEnd = Request.bRemoveAtRouteEnd;
			Parked->Identity->RemoveDelaySeconds = Request.RemoveDelaySeconds;
			OnAircraftSpawned.Broadcast(Parked, Request.Callsign);
		}
		return Parked;
	}

	// The footprint the new aircraft would take, checked against every other aircraft
	ATaxiRoute* Route = Request.Route;
	const float Length = Route->GetLength();
	const float Start = FMath::Clamp(Request.StartDistanceM * ATCUnits::MetersToCm, 0.f, Length);
	const float Wheelbase = Request.Type->GetWheelbaseCm();
	const FVector MainGear = Route->Spline->GetLocationAtDistanceAlongSpline(Start, ESplineCoordinateSpace::World);
	FVector Heading = (Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(Start + Wheelbase, Length), ESplineCoordinateSpace::World) - MainGear).GetSafeNormal();
	if (Heading.IsNearlyZero())
	{
		Heading = Route->GetDirectionAt(Start);
	}
	const float NoseOffset = Request.Type->GetNoseOffsetCm();
	const FVector Nose = MainGear + Heading * NoseOffset;
	const FVector Tail = Nose - Heading * Request.Type->GetLengthCm();
	// On the ground: room around the place and nobody's reservation on it. A landing holds in the stack until it can
	// come; on final it asks for its runway exit itself, and goes around when it does not get it
	const float Clearance = GetDefault<UATCSimSettings>()->SpawnClearanceM * ATCUnits::MetersToCm;
	UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();
	if (!Request.bLand && (!Traffic->IsSpaceClear(Tail, Nose, Request.Type->GetHalfSpanCm(), Clearance, OutBlocker)
		|| (Network && !Network->IsStretchFree(Route, Start + NoseOffset - Request.Type->GetLengthCm() - Clearance, Start + NoseOffset + Clearance,
			Request.Type->GetHalfSpanCm(), OutBlocker))))
	{
		return nullptr;
	}
	// A sidestep flies another runway's final first: it is spaced with the landings on that final
	ATaxiRoute* Approach = Request.bLand && Request.ApproachRouteTag.IsValid() ? Traffic->FindRoute(Request.ApproachRouteTag) : nullptr;
	bool bHold = false;
	{
		CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_HoldLanding);
		bHold = Request.bLand && HoldLanding(Request, Route, Start, OutBlocker, Approach);
	}
	if (bHold)
	{
		return nullptr;
	}

	const FTransform Transform(Heading.Rotation(), MainGear);
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.bDeferConstruction = true;
	AATCAircraft* Aircraft = nullptr;
	{
		CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_SpawnActor);
		Aircraft = GetWorld()->SpawnActor<AATCAircraft>(Request.AircraftClass, Transform, Params);
	}
	if (!Aircraft)
	{
		return nullptr;
	}
	Aircraft->AircraftType = Request.Type;
	Aircraft->Identity->Callsign = Request.Callsign;
	Aircraft->Identity->AssignedTaxiRoute = Route->RouteTag;
	Aircraft->Identity->bRemoveAtRouteEnd = Request.bRemoveAtRouteEnd;
	Aircraft->Identity->RemoveDelaySeconds = Request.RemoveDelaySeconds;
	{
		CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_FinishSpawning);
		Aircraft->FinishSpawning(Transform);
	}
	// A route made for this aircraft alone (planned over the network) goes with it
	if (Route->bTemporary)
	{
		Aircraft->TaxiController->SetTemporaryRoute(Route);
	}

	// On the route from the first frame, also when it waits for Cmd.Taxi: other traffic then sees it there
	Aircraft->Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, Start, true);
	if (Network && !Request.bLand)
	{
		FTaxiClaimRequest Body;
		Body.Route = Route;
		Body.RearCm = Start + NoseOffset - Request.Type->GetLengthCm();
		Body.FrontCm = Start + NoseOffset;
		Body.HalfSpanCm = Request.Type->GetHalfSpanCm();
		Body.LengthCm = Request.Type->GetLengthCm();
		Body.NoseOffsetCm = NoseOffset;
		Network->ClaimBody(Aircraft, Body);
	}
	float End = Request.EndDistanceM >= 0.f ? Request.EndDistanceM * ATCUnits::MetersToCm : -1.f;
	if (!Request.EndStop.IsNone())
	{
		End = Route->FindNamedDistance(Request.EndStop);
		if (End < 0.f)
		{
			UE_LOG(LogATC, Warning, TEXT("Spawn %s: no stop or waypoint \"%s\" on %s, taxiing to the end."), *Request.Callsign.ToString(),
				*Request.EndStop.ToString(), *Route->RouteTag.ToString());
		}
	}
	if (Request.bLand)
	{
		CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_StartLanding);
		TArray<ATaxiRoute*> Others;
		for (const FGameplayTag& Tag : Request.OtherExitRouteTags)
		{
			if (ATaxiRoute* Other = Traffic->FindRoute(Tag))
			{
				Others.Add(Other);
			}
		}
		for (ATaxiRoute* Other : Request.OtherExitRoutes)
		{
			if (IsValid(Other))
			{
				Others.Add(Other);
			}
		}
		Aircraft->SetOtherExits(Others);
		Aircraft->SetVfrRoute(Request.VfrPoints, Request.VfrNames, Request.VfrTopM);
		Aircraft->StartLanding(Route, Start, End, Request.InitialSpeedKt, Approach);
		const ATaxiRoute* Final = Approach ? Approach : Route;
		const float FinalStart = Approach ? 0.f : Start;
		RecentLandings.Add({ Final->GetLocationAt(FinalStart), RunwayDirection(Final, FinalStart), static_cast<float>(GetWorld()->GetTimeSeconds()), Aircraft });
	}
	else if (Request.bStartTaxi)
	{
		Aircraft->TaxiController->StartTaxiBetween(Route, Start, End);
		Aircraft->Movement->Speed = FMath::Max(Request.InitialSpeedKt, 0.f) * ATCUnits::KnotsToCms;
	}
	ReportSpawned(Aircraft, Route, Start);
	OnAircraftSpawned.Broadcast(Aircraft, Request.Callsign);
	bSpawned = true;
	return Aircraft;
}

namespace
{
	/**
	 * A landing waits in the stack until the one ahead of it on its runway will be off it (a landing is this long on the runway,
	 * a heavy or super the second) LeaderMarginSeconds before this one is 500 m from touchdown. Before 21-12-2026: down 26 s
	 * (a heavy 45 s), the same on a 6 km final
	 */
	const float RunwaySeconds = 85.f;
	const float RunwayHeavySeconds = 104.f;
	const float LeaderMarginSeconds = 17.f;

	TAutoConsoleVariable<float> CVarMinLandingGapNM(TEXT("atc.MinLandingGapNM"), 5.f,
		TEXT("Least distance between two landings on one final (NM), measured when the one behind appears; more behind a heavy or super (wake), and more when the one behind is faster (user 21-12-2026: at least 5 NM)"));
}

bool UAircraftSpawnSubsystem::HoldLanding(const FAircraftSpawnRequest& Request, ATaxiRoute* Route, float StartCm, AActor*& OutBlocker, const ATaxiRoute* Approach)
{
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	const float Now = GetWorld()->GetTimeSeconds();
	const FVector Start = Approach ? Approach->GetLocationAt(0.f) : Route->GetLocationAt(StartCm);
	const FVector Direction = Approach ? RunwayDirection(Approach, 0.f) : RunwayDirection(Route, StartCm);

	// Landings on the same runway (the same direction, joining it on one centre line) come at least the spacing apart, and
	// more behind a heavy or super: ICAO wake turbulence separation on final, seconds at about 140 kt (3 NM = 77 s).
	// 17-11-2026: an A380 came 92 s behind a 787 to the same exit and had to go around
	auto WakeSeconds = [Settings](const AATCAircraft* Leader, const UAircraftTypeData* Follower)
	{
		const EWakeCategory Lead = Leader && Leader->AircraftType ? Leader->AircraftType->WakeCategory : EWakeCategory::Medium;
		const EWakeCategory Follow = Follower ? Follower->WakeCategory : EWakeCategory::Medium;
		float Miles = 3.f;
		// By type (user 09-12-2026: "heavy more, E190 less"): a small one (code C and smaller: E190, A320) behind one that is
		// not heavy 2.5 NM (Schiphol's reduced separation) and off the runway sooner; a heavy rolls longer itself
		const bool bSmall = Follower && Follower->AerodromeCode <= EAerodromeCode::C && Follow <= EWakeCategory::Medium;
		float Floor = Settings->LandingSpacingSeconds * (bSmall && Lead <= EWakeCategory::Medium ? 0.85f : Follow >= EWakeCategory::Heavy ? 1.1f : 1.f);
		if (Lead == EWakeCategory::Super)
		{
			Miles = Follow == EWakeCategory::Super ? 3.f : Follow == EWakeCategory::Heavy ? 6.f : 7.f;
		}
		else if (Lead == EWakeCategory::Heavy)
		{
			Miles = Follow >= EWakeCategory::Heavy ? 4.f : 5.f;
		}
		else if (bSmall)
		{
			Miles = 2.5f;
		}
		return FMath::Max(Floor, Miles * 25.7f);
	};
	RecentLandings.RemoveAll([Now](const FRecentLanding& Recent) { return Now - Recent.Time >= 400.f || !Recent.Aircraft.IsValid(); });   // (a 12 km final: up to 200 s in the air)
	// And not before the one ahead has been down a while (16-12-2026): it is off the runway before this one is 500 m from
	// touchdown (70 s after it appears), instead of this one going around. Here a landing is 85 s on the runway on average,
	// a heavy up to 106 s (its exit is further on and slower)
	for (FRecentLanding& Recent : RecentLandings)
	{
		const AATCAircraft* Leader = Cast<AATCAircraft>(Recent.Aircraft.Get());
		if (Leader && Recent.DownAt < 0.f && (Leader->IsOnRunway() || !Leader->IsLanding()))
		{
			Recent.DownAt = Leader->IsOnRunway() ? Now : Now - 30.f;   // not seen before it rolled off its rollout: about 30 s ago
		}
		const bool bHeavy = Leader && Leader->AircraftType && Leader->AircraftType->WakeCategory >= EWakeCategory::Heavy;
		// In time (21-12-2026, a final twice as long so more are seen on it): the one ahead is off the runway (85 s down, a heavy
		// 104 s) LeaderMarginSeconds before this one is 500 m from touchdown. On a 6 km final at 140 kt that is the old rule
		// (down 26 s, a heavy 45 s); on a longer one the next one comes while the one ahead is still on final
		const float Occupancy = bHeavy ? RunwayHeavySeconds : RunwaySeconds;
		const float FollowKt = Request.Type && Request.Type->ApproachSpeedKt > 0.f ? Request.Type->ApproachSpeedKt : 140.f;
		const float FollowSeconds = Leader ? (Leader->ApproachDistanceM - 500.f) / (FollowKt * ATCUnits::KnotsToCms / 100.f) : 0.f;
		const float LeaderKt = Leader && Leader->AircraftType && Leader->AircraftType->ApproachSpeedKt > 0.f ? Leader->AircraftType->ApproachSpeedKt : 140.f;
		const float LeaderLeft = !Leader ? 0.f : Recent.DownAt < 0.f ? (Leader->IsLanding() ? FMath::Max(Leader->GetLandingToGoM(), 0.f) / (LeaderKt * ATCUnits::KnotsToCms / 100.f) + Occupancy : 0.f)
			: FMath::Max(Occupancy - (Now - Recent.DownAt), 0.f);
		const bool bNotDownLongEnough = Leader && !Leader->IsGoingAround() && LeaderLeft > FollowSeconds - LeaderMarginSeconds;
		// At least atc.MinLandingGapNM (5 NM) between the two on the final, by distance (user 21-12-2026: the time rule gave 3.3
		// to 6.8 NM), more behind a heavy or super (its wake miles), and more when this one flies faster: it closes up on the
		// one ahead until that one is down
		bool bTooClose = false;
		if (Leader && Leader->IsLanding() && !Leader->IsOnRunway() && !Leader->IsGoingAround() && Recent.DownAt < 0.f)
		{
			const float LeaderToGo = FMath::Max(Leader->GetLandingToGoM(), 0.f);
			// A quarter mile more: the one ahead slows down to its touchdown speed on the last 6 km (live run 22-12-2026: 4.9 NM at touchdown)
			// Phase 3 (B11): in LVP and on snow at least the weather's gap (UTrafficSubsystem::WeatherLandingGapNM, placeholders)
			const UTrafficSubsystem* Weather = GetWorld()->GetSubsystem<UTrafficSubsystem>();
			const float GapM = (FMath::Max3(CVarMinLandingGapNM.GetValueOnGameThread(), WakeSeconds(Leader, Request.Type) / 25.7f, Weather ? Weather->WeatherLandingGapNM : 0.f) + 0.25f) * 1852.f;
			const float ClosingM = FMath::Max(FollowKt / LeaderKt - 1.f, 0.f) * LeaderToGo;
			bTooClose = Leader->ApproachDistanceM - LeaderToGo < GapM + ClosingM;
		}
		if ((Direction | Recent.Direction) > 0.98f && FMath::Abs(FVector::CrossProduct(Direction, Recent.Start - Start).Z) < 10000.f
			&& (Now - Recent.Time < WakeSeconds(Leader, Request.Type) || bNotDownLongEnough || bTooClose))
		{
			OutBlocker = Recent.Aircraft.Get();
			return true;
		}
	}

	// One of its runway exits free: nobody on it, and nobody who has waited for it longer than a landing's head start
	UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();
	// On one of its lanes (the arrival route or a parallel one) both:
	//  - the runway exit: nobody on it. Or the landing before it holds it, still on the runway or rolling off it: that one
	//    is gone long before this one gets there (a minute and a half of final), like a controller who clears the next one
	//    to land behind it; on final it asks again and decides late (AATCAircraft::TickLanding). 23-11-2026: landings
	//    waited in the stack for exactly that, 22 an hour came instead of 30;
	//  - the way in: nobody coming the other way in its first part (UTaxiNetworkSubsystem::TaxiInRequest). Otherwise it
	//    stops on its exit for that one, and the landing behind it has to go around (23-11-2026: arrivals to the H and C
	//    piers met departures that had just pushed back towards them)
	// The exits it may take: that of its own route, or another one of its runway (AATCAircraft::TryOtherExit)
	TArray<FTaxiClaimRequest> Exits = UTaxiNetworkSubsystem::RunwayExitRequests(Route, StartCm, Request.Type);
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (const FGameplayTag& Tag : Request.OtherExitRouteTags)
	{
		if (ATaxiRoute* Other = Traffic ? Traffic->FindRoute(Tag) : nullptr)
		{
			Exits.Append(UTaxiNetworkSubsystem::RunwayExitRequests(Other, 0.f, Request.Type));
		}
	}
	for (ATaxiRoute* Other : Request.OtherExitRoutes)
	{
		if (IsValid(Other))
		{
			Exits.Append(UTaxiNetworkSubsystem::RunwayExitRequests(Other, 0.f, Request.Type));
		}
	}
	// Routes planned for it alone: in the stack until the taxi network knows them (asked now, it would learn them all in this frame)
	for (const FTaxiClaimRequest& Exit : Exits)
	{
		if (Network && Exit.Route && Network->IsPending(Exit.Route))
		{
			OutBlocker = nullptr;
			return true;
		}
	}
	bool bExitFree = !Network || Exits.Num() == 0;
	bool bWayInFree = bExitFree;
	AActor* WayBlocker = nullptr;
	for (int32 Index = 0; Index < Exits.Num() && !bWayInFree; ++Index)
	{
		AActor* Blocker = nullptr;
		const AATCAircraft* Before = nullptr;
		if (!Network->ClaimStretch(nullptr, Exits[Index], Blocker, true))
		{
			OutBlocker = Blocker;
			Before = Cast<AATCAircraft>(Blocker);
			if (!Before || !(Before->IsLanding() || (Before->TaxiController->bPriority && Before->Movement->Speed > 100.f)))
			{
				continue;
			}
		}
		bExitFree = true;
		const float LaneStartCm = Exits[Index].RearCm + Exits[Index].LengthCm + 1000.f;
		bWayInFree = Network->ReserveTwoWay(nullptr, UTaxiNetworkSubsystem::TaxiInRequest(Exits[Index].Route, LaneStartCm, Request.Type), WayBlocker, true);
	}
	const float Waited = Now - HoldingSince.FindOrAdd(Request.Callsign, Now);
	if ((!bExitFree || !bWayInFree) && Waited < Settings->MaxHoldingSeconds)
	{
		// Who keeps it in the stack, once per change
		OutBlocker = bExitFree ? WayBlocker : OutBlocker;
		const AATCAircraft* Holder = Cast<AATCAircraft>(OutBlocker);
		const FString Reason = FString::Printf(TEXT("%s taken by %s"), bExitFree ? TEXT("way in") : TEXT("exit"), Holder ? *FString::Printf(TEXT("%s (%s)"),
			*Holder->Identity->Callsign.ToString(), Holder->TaxiController->bPriority ? TEXT("taxiing in") : *UEnum::GetValueAsString(Holder->TaxiController->GetState()))
			: TEXT("(unknown)"));
		if (HoldReason.FindRef(Request.Callsign) != Reason)
		{
			UE_LOG(LogATC, Display, TEXT("%s holds in the stack (%.0f s): %s, %s"), *Request.Callsign.ToString(), Waited, *Route->RouteTag.ToString(), *Reason);
			HoldReason.Add(Request.Callsign, Reason);
		}
		return true;
	}
	HoldReason.Remove(Request.Callsign);
	if (!bExitFree || !bWayInFree)
	{
		UE_LOG(LogATC, Display, TEXT("%s leaves the holding stack after %.0f s, its runway exit or way in still taken"), *Request.Callsign.ToString(), Waited);
	}
	HoldingSince.Remove(Request.Callsign);
	OutBlocker = nullptr;
	return false;
}

void UAircraftSpawnSubsystem::ReportSpawned(AATCAircraft* Aircraft, ATaxiRoute* Route, float StartCm)
{
	const FString Detail = FString::Printf(TEXT("%s at %.0f m (%s)"), *Route->RouteTag.ToString(), StartCm / 100.f,
		Aircraft->AircraftType ? *Aircraft->AircraftType->GetName() : TEXT("no type"));
	UE_LOG(LogATC, Display, TEXT("%s %s %s"), *Aircraft->Identity->Callsign.ToString(), *TAG_ATC_Event_Traffic_Spawned.GetTag().ToString(), *Detail);
	if (UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->BroadcastAircraftEvent(Aircraft, TAG_ATC_Event_Traffic_Spawned, Detail);
	}
}

void UAircraftSpawnSubsystem::ProcessQueue()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_SpawnQueue);
	// First come, first served per place: a later request for the same place waits for the earlier one
	TArray<FString> Blocked;
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (int32 Index = 0; Index < Queue.Num();)
	{
		const FAircraftSpawnRequest& Request = Queue[Index];
		// Phase 3 (transition safety): a landing queued before a change of runways, for a runway now in use the other way
		// (landings or departures), is dropped: it would come head-on (22-12-2026, Demo 18R+36C: two queued for 18C came
		// after the change and met landings on 36C)
		if (Request.bLand && Request.Route && Traffic && Traffic->ActiveRunwayEnds.Num() > 0)
		{
			const FString Tag = Request.Route->RouteTag.ToString();
			const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			const FString End = Arr == INDEX_NONE ? FString() : Tag.Mid(Arr + 4);
			const bool bAgainst = !End.IsEmpty() && Traffic->ActiveRunwayEnds.Contains(FName(*ATrafficDirector::OtherWay(End)));
			const bool bWind = !End.IsEmpty() && Traffic->WindBlockedRunwayEnds.Contains(FName(*End));
			if (bAgainst || bWind)
			{
				UE_LOG(LogATC, Display, TEXT("%s: queued landing on %s dropped, %s"), *Request.Callsign.ToString(), *End,
					bAgainst ? *FString::Printf(TEXT("%s is in use the other way now"), *ATrafficDirector::OtherWay(End)) : TEXT("it is outside the wind limits and not in use"));
				for (ATaxiRoute* Route : Request.OtherExitRoutes)
				{
					if (IsValid(Route) && Route->bTemporary)
					{
						Route->Destroy();
					}
				}
				if (IsValid(Request.Route) && Request.Route->bTemporary)
				{
					Request.Route->Destroy();
				}
				Queue.RemoveAt(Index);
				continue;
			}
		}
		const FString Place = Request.Route ? FString::Printf(TEXT("%s@%d"), *Request.Route->GetName(), FMath::RoundToInt(Request.StartDistanceM))
			: Request.StandTag.ToString();
		AActor* Blocker = nullptr;
		if (!Blocked.Contains(Place) && TrySpawn(Request, Blocker))
		{
			Queue.RemoveAt(Index);
			continue;
		}
		Blocked.AddUnique(Place);
		++Index;
	}
	if (Queue.Num() == 0)
	{
		GetWorld()->GetTimerManager().ClearTimer(QueueTimer);
	}
}

bool UAircraftSpawnSubsystem::Despawn(FName Callsign)
{
	int32 Removed = 0;
	for (int32 Index = Queue.Num() - 1; Index >= 0; --Index)
	{
		if (Queue[Index].Callsign == Callsign)
		{
			// Routes planned for it alone go with it
			for (ATaxiRoute* Route : Queue[Index].OtherExitRoutes)
			{
				if (IsValid(Route) && Route->bTemporary)
				{
					Route->Destroy();
				}
			}
			if (IsValid(Queue[Index].Route) && Queue[Index].Route->bTemporary)
			{
				Queue[Index].Route->Destroy();
			}
			Queue.RemoveAt(Index);
			++Removed;
		}
	}
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	AActor* Aircraft = Traffic ? Traffic->FindAircraft(Callsign) : nullptr;
	if (!Aircraft)
	{
		return Removed > 0;
	}
	if (const UAircraftIdentityComponent* Identity = Aircraft->FindComponentByClass<UAircraftIdentityComponent>())
	{
		if (Identity->Stand && Identity->Stand->GetOccupant() == Aircraft)
		{
			Identity->Stand->Vacate();
		}
	}
	Traffic->BroadcastAircraftEvent(Aircraft, TAG_ATC_Event_Traffic_Removed, TEXT("despawned"));
	UE_LOG(LogATC, Display, TEXT("%s %s despawned"), *Callsign.ToString(), *TAG_ATC_Event_Traffic_Removed.GetTag().ToString());
	Aircraft->Destroy();
	return true;
}

TArray<FName> UAircraftSpawnSubsystem::GetQueuedCallsigns() const
{
	TArray<FName> Result;
	for (const FAircraftSpawnRequest& Request : Queue)
	{
		Result.Add(Request.Callsign);
	}
	return Result;
}

bool UAircraftSpawnSubsystem::UsesRoute(const ATaxiRoute* Route) const
{
	for (const FAircraftSpawnRequest& Request : Queue)
	{
		if (Request.Route == Route || Request.OtherExitRoutes.Contains(Route))
		{
			return true;
		}
	}
	return false;
}
