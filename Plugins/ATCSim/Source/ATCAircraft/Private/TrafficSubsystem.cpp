#include "TrafficSubsystem.h"
#include "AircraftCommands.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "PushbackControllerComponent.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCUnits.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TaxiRules.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "GroundObstacles.h"

static TAutoConsoleVariable<int32> CVarBrakingExits(TEXT("atc.BrakingExits"), 1,
	TEXT("Phase 3 (B6): a landing's own exit from its braking: the first one it can make at exit speed from its touchdown speed, braking for its type ")
	TEXT("and the runway's grip (wet, snow), high-speed exits first. 0 = the old choice, a fixed share of the runway (57 % narrow-body, 70 % wide-body)"));

static TAutoConsoleVariable<int32> CVarPushbackStaticCheck(TEXT("atc.PushbackStaticCheck"), 1,
	TEXT("Phase 2 B10: a departure takes a way out whose pushback stays clear of buildings, jet bridges and masts (the static world), when there is one; "
		"else the cheapest, with a warning in the log. 0: off"));

static TAutoConsoleVariable<int32> CVarDynamicRoutes(TEXT("atc.DynamicRoutes"), 1,
	TEXT("1 (default): taxi routes worked out over the taxi network, one temporary spline per aircraft: departures from their pushback to the runway, ")
	TEXT("arrivals from their runway exit to their stand. ")
	TEXT("The fixed routes stay as the fallback (no way found, or no taxi network). 0: the fixed routes (ATC.PlanTaxi for single departures)."));

bool UTrafficSubsystem::UsesDynamicRoutes()
{
	return CVarDynamicRoutes.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarPlannedPushbacks(TEXT("atc.PlannedPushbacks"), 1,
	TEXT("1 (default): a departure is pushed back the way that suits its runway, the stand's own pushback or one the planner makes (step C). 0: always the stand's own."));

bool UTrafficSubsystem::UsesPlannedPushbacks()
{
	return CVarPlannedPushbacks.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarFixedDepartureRoutes(TEXT("atc.FixedDepartureRoutes"), 0,
	TEXT("0 (default): fixed departure routes (Route.*.Rwy*, with their parallel lanes) are left out when play starts: every departure plans ")
	TEXT("its own way (atc.DynamicRoutes). Step 7: they are gone from the EHAM map (ATC.RemoveFixedRoutes); 1 uses them again in a map that ")
	TEXT("still has them (the backup in Saved/Backup_before_Step7Phase3). Takes effect at the next Play."));

bool UTrafficSubsystem::UsesFixedDepartureRoutes()
{
	return CVarFixedDepartureRoutes.GetValueOnGameThread() != 0;
}

static TAutoConsoleVariable<int32> CVarFixedArrivalRoutes(TEXT("atc.FixedArrivalRoutes"), 0,
	TEXT("0 (default): fixed arrival routes (Route.*.Arr*, with their parallel lanes) are left out when play starts: every arrival lands over ")
	TEXT("a route planned over the taxi network, from its runway over an exit of the network to its stand (atc.DynamicRoutes). Step 7: they ")
	TEXT("are gone from the EHAM map (ATC.RemoveFixedRoutes); 1 uses them again in a map that still has them. Takes effect at the next Play."));

bool UTrafficSubsystem::UsesFixedArrivalRoutes()
{
	return CVarFixedArrivalRoutes.GetValueOnGameThread() != 0;
}

bool UTrafficSubsystem::UsesPlannedArrivals()
{
	return UsesDynamicRoutes() && !UsesFixedArrivalRoutes();
}

bool UTrafficSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UTrafficSubsystem::RegisterAircraft(AActor* InAircraft) { Aircraft.AddUnique(InAircraft); }
void UTrafficSubsystem::UnregisterAircraft(AActor* InAircraft) { Aircraft.Remove(InAircraft); }
void UTrafficSubsystem::RegisterStand(AStand* Stand) { Stands.AddUnique(Stand); }
void UTrafficSubsystem::UnregisterStand(AStand* Stand) { Stands.Remove(Stand); }
void UTrafficSubsystem::RegisterRoute(ATaxiRoute* Route)
{
	Routes.AddUnique(Route);
	// A route made during play (a planned route): the network learns it without building everything again
	if (UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>())
	{
		Network->AddRoute(Route);
	}
}

void UTrafficSubsystem::UnregisterRoute(ATaxiRoute* Route)
{
	Routes.Remove(Route);
	if (UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr)
	{
		Network->RemoveRoute(Route);
	}
}

TArray<ATaxiRoute*> UTrafficSubsystem::GetAllRoutes() const
{
	TArray<ATaxiRoute*> Result;
	for (const TWeakObjectPtr<ATaxiRoute>& Entry : Routes)
	{
		if (Entry.IsValid())
		{
			Result.Add(Entry.Get());
		}
	}
	return Result;
}

AActor* UTrafficSubsystem::FindAircraft(FName Callsign) const
{
	for (const TWeakObjectPtr<AActor>& Entry : Aircraft)
	{
		AActor* Actor = Entry.Get();
		if (Actor && Actor->Implements<UAircraftInfo>() && IAircraftInfo::Execute_GetCallsign(Actor) == Callsign)
		{
			return Actor;
		}
	}
	return nullptr;
}

AStand* UTrafficSubsystem::FindStand(FGameplayTag StandTag) const
{
	for (const TWeakObjectPtr<AStand>& Entry : Stands)
	{
		if (Entry.IsValid() && Entry->StandTag == StandTag)
		{
			return Entry.Get();
		}
	}
	return nullptr;
}

ATaxiRoute* UTrafficSubsystem::FindRoute(FGameplayTag RouteTag) const
{
	for (const TWeakObjectPtr<ATaxiRoute>& Entry : Routes)
	{
		if (Entry.IsValid() && Entry->RouteTag == RouteTag && !Entry->bTemporary)
		{
			return Entry.Get();
		}
	}
	return nullptr;
}

TArray<AActor*> UTrafficSubsystem::GetAllAircraft() const
{
	TArray<AActor*> Result;
	for (const TWeakObjectPtr<AActor>& Entry : Aircraft)
	{
		if (Entry.IsValid())
		{
			Result.Add(Entry.Get());
		}
	}
	return Result;
}

AATCAircraft* UTrafficSubsystem::SpawnAircraft(TSubclassOf<AATCAircraft> AircraftClass, UAircraftTypeData* Type, FName Callsign,
	FGameplayTag StandTag, FGameplayTag TaxiRoute, bool bAutoTaxiAfterPushback)
{
	AStand* Stand = FindStand(StandTag);
	if (!Stand)
	{
		UE_LOG(LogATC, Error, TEXT("SpawnAircraft %s: stand %s not found."), *Callsign.ToString(), *StandTag.ToString());
		return nullptr;
	}
	if (Stand->GetOccupant())
	{
		UE_LOG(LogATC, Warning, TEXT("SpawnAircraft %s: stand %s is occupied."), *Callsign.ToString(), *StandTag.ToString());
		return nullptr;
	}

	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.bDeferConstruction = true;
	UClass* Class = AircraftClass ? AircraftClass.Get() : AATCAircraft::StaticClass();
	AATCAircraft* NewAircraft = GetWorld()->SpawnActor<AATCAircraft>(Class, Stand->GetParkingTransform(), Params);
	if (!NewAircraft)
	{
		return nullptr;
	}

	NewAircraft->AircraftType = Type;
	NewAircraft->Identity->Callsign = Callsign;
	NewAircraft->Identity->AssignedTaxiRoute = TaxiRoute;
	NewAircraft->Identity->bAutoTaxiAfterPushback = bAutoTaxiAfterPushback;
	NewAircraft->Identity->Stand = Stand;
	FTransform Parking = Stand->GetParkingTransform();
	if (Type)
	{
		Parking.AddToTranslation(Parking.GetUnitAxis(EAxis::X) * UTaxiControllerComponent::ParkingExtraCm(GetWorld(), Parking.GetLocation(), Parking.GetUnitAxis(EAxis::X), Type));
	}
	NewAircraft->FinishSpawning(Parking);
	Stand->SetOccupant(NewAircraft);

	UE_LOG(LogATC, Display, TEXT("%s spawned at %s (%s)"), *Callsign.ToString(), *StandTag.ToString(), Type ? *Type->GetName() : TEXT("no type"));
	return NewAircraft;
}

namespace
{
	const float PathStepCm = 500.f;

	/** Points every 5 m from the nose along the stretch of route the aircraft is about to cover; empty when not taxiing. */
	TArray<FVector> PathAhead(const AATCAircraft* Aircraft, float LookAheadCm)
	{
		TArray<FVector> Points;
		const ETaxiState State = Aircraft->TaxiController->GetState();
		const USplineComponent* Path = Aircraft->Movement->Path;
		if (!Path || (State != ETaxiState::Taxiing && State != ETaxiState::Braking) || !Aircraft->TaxiController->bKeepSeparation)
		{
			return Points;
		}
		const float Nose = Aircraft->Movement->Distance + Aircraft->GetNoseOffsetCm();
		const float End = FMath::Min(Aircraft->TaxiController->GetEndDistance() + Aircraft->GetNoseOffsetCm(), Nose + LookAheadCm);
		for (float D = Nose; D <= End; D += PathStepCm)
		{
			// Past the end of the spline the nose goes straight on (the line-up on a runway)
			const float OnSpline = FMath::Min(D, Path->GetSplineLength());
			const FVector Direction = Path->GetDirectionAtDistanceAlongSpline(OnSpline, ESplineCoordinateSpace::World);
			Points.Add(Path->GetLocationAtDistanceAlongSpline(OnSpline, ESplineCoordinateSpace::World) + Direction * (D - OnSpline));
		}
		return Points;
	}

	/**
	 * Distance along the path points to the first one inside the body: alongside the fuselage (between tail and nose)
	 * and within Clearance of its axis (the wings). Measured this way a follower keeps its distance to the tail itself.
	 * -1 = clear.
	 */
	float FirstConflict(const TArray<FVector>& Points, const FVector& Tail, const FVector& Nose, float Clearance)
	{
		// The space just in front of the nose counts too, so a crossing aircraft is seen before it is on the path
		const FVector Axis = Nose - Tail;
		const float AxisSquared = FMath::Max(Axis.SizeSquared(), 1.f);
		const float Front = 1.f + Clearance / FMath::Sqrt(AxisSquared);
		auto Inside = [&Tail, &Axis, AxisSquared, Front, Clearance](const FVector& Point)
		{
			const float Along = FVector::DotProduct(Point - Tail, Axis) / AxisSquared;
			return Along >= 0.f && Along <= Front && FVector::Dist(Point, Tail + Axis * Along) < Clearance;
		};
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			if (Inside(Points[Index]))
			{
				if (Index == 0)
				{
					return 0.f;
				}
				// The body starts somewhere between this point and the one before: halved down to 2 cm. Taking the point before
				// made the gap jump by up to 5 m as the points moved along, and a follower creeping up in a queue stopped hard
				// at 3 kt (21-12-2026)
				float Out = 0.f, In = 1.f;
				for (int32 Step = 0; Step < 8; ++Step)
				{
					const float Mid = 0.5f * (Out + In);
					(Inside(FMath::Lerp(Points[Index - 1], Points[Index], Mid)) ? In : Out) = Mid;
				}
				return (Index - 1 + Out) * PathStepCm;
			}
		}
		return -1.f;
	}
}

AActor* UTrafficSubsystem::FindTrafficAhead(const AActor* SelfActor, float LookAheadCm, float& OutGapCm) const
{
	OutGapCm = BIG_NUMBER;
	const AATCAircraft* Self = Cast<AATCAircraft>(SelfActor);
	const TArray<FVector> Ahead = Self ? PathAhead(Self, LookAheadCm) : TArray<FVector>();
	if (Ahead.Num() == 0)
	{
		return nullptr;
	}
	FVector SelfTail, SelfNose;
	float SelfHalfSpan = 0.f;
	Self->GetFootprint(SelfTail, SelfNose, SelfHalfSpan);
	const UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();

	AActor* Blocker = nullptr;
	for (const TWeakObjectPtr<AActor>& Entry : Aircraft)
	{
		AActor* OtherActor = Entry.Get();
		const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
		if (!Other || Other == Self || !Other->Movement->HasPath())
		{
			continue;
		}
		FVector Tail, Nose;
		float HalfSpan = 0.f;
		Other->GetFootprint(Tail, Nose, HalfSpan);
		const float Clearance = FMath::Max(SelfHalfSpan, HalfSpan);
		if (FVector::Dist(SelfNose, (Tail + Nose) * 0.5f) > LookAheadCm + FVector::Dist(Tail, Nose) + Clearance)
		{
			continue;
		}
		const float Gap = FirstConflict(Ahead, Tail, Nose, Clearance);
		if (Gap < 0.f || Gap >= OutGapCm)
		{
			continue;
		}
		// Crossing, beside or head-on traffic with a reservation is kept apart by the reservations; here only what goes
		// the same way is followed (and whatever has no reservation, like a parked aircraft, is stopped for)
		const int32 At = FMath::Clamp(FMath::RoundToInt(Gap / PathStepCm), 0, FMath::Max(Ahead.Num() - 2, 0));
		const FVector Along = Ahead.Num() > 1 ? (Ahead[At + 1] - Ahead[At]).GetSafeNormal2D() : Self->GetActorForwardVector();
		const FVector OtherTravel = Other->GetActorForwardVector() * (Other->Movement->bNoseAlongTravel ? 1.f : -1.f);
		if (Network && Network->HasClaim(Other) && (OtherTravel.GetSafeNormal2D() | Along) < 0.5f)
		{
			continue;
		}
		// Both heading for the same spot (a crossing or a merge): the one closer to it goes first. An aircraft
		// following another never has it on its own path the other way round, so it always waits
		const float OtherGap = FirstConflict(PathAhead(Other, LookAheadCm), SelfTail, SelfNose, Clearance);
		if (OtherGap >= 0.f && (Gap < OtherGap || (Gap == OtherGap && Self->GetName() < Other->GetName())))
		{
			continue;
		}
		OutGapCm = Gap;
		Blocker = OtherActor;
	}
	return Blocker;
}


bool UTrafficSubsystem::IsSpaceClear(const FVector& Tail, const FVector& Nose, float HalfSpanCm, float ClearanceCm, AActor*& OutBlocker) const
{
	OutBlocker = nullptr;
	const FVector Direction = (Nose - Tail).GetSafeNormal();
	const FVector Back = Tail - Direction * ClearanceCm;
	const FVector Front = Nose + Direction * ClearanceCm;
	for (const TWeakObjectPtr<AActor>& Entry : Aircraft)
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(Entry.Get());
		if (!Other)
		{
			continue;
		}
		FVector OtherTail, OtherNose, OnSelf, OnOther;
		float OtherHalfSpan = 0.f;
		Other->GetFootprint(OtherTail, OtherNose, OtherHalfSpan);
		FMath::SegmentDistToSegmentSafe(Back, Front, OtherTail, OtherNose, OnSelf, OnOther);
		if (FVector::Dist(OnSelf, OnOther) < FMath::Max(HalfSpanCm, OtherHalfSpan))
		{
			OutBlocker = Entry.Get();
			return false;
		}
	}
	return true;
}

bool UTrafficSubsystem::SendCommand(FName Callsign, FGameplayTag Command, FGameplayTag Parameter)
{
	AActor* Target = FindAircraft(Callsign);
	if (!Target || !Target->Implements<UAircraftCommands>())
	{
		UE_LOG(LogATC, Warning, TEXT("Command %s: aircraft %s not found."), *Command.ToString(), *Callsign.ToString());
		return false;
	}

	const UAircraftIdentityComponent* Identity = Target->FindComponentByClass<UAircraftIdentityComponent>();
	ATaxiRoute* AssignedRoute = Identity ? FindRoute(Identity->AssignedTaxiRoute) : nullptr;

	bool bAccepted = false;
	if (Command == TAG_ATC_Cmd_Pushback)
	{
		FPushbackRequest Request;
		Request.OptionTag = Parameter;
		Request.TaxiRouteAfter = AssignedRoute;
		Request.bAutoTaxi = Identity ? Identity->bAutoTaxiAfterPushback : true;
		Request.bRequiresApproval = Identity && Identity->bPushbackNeedsApproval;
		// A taxi route worked out over the network instead of the fixed one (atc.DynamicRoutes, ATC.PlanTaxi)
		const bool bListed = PlanTaxiFor.Contains(Callsign);
		ATaxiRoute* Planned = nullptr;
		if (bListed || PlanTaxiNext > 0 || UsesDynamicRoutes())
		{
			Planned = Identity ? PrepareDepartureRoute(Target, Identity->Stand ? Identity->Stand->FindPushbackRoute(Parameter) : nullptr, Identity->AssignedTaxiRoute) : nullptr;
			Request.TaxiRouteAfter = Planned ? Planned : AssignedRoute;
		}
		bAccepted = IAircraftCommands::Execute_RequestPushback(Target, Request);
		if (Planned && bAccepted)
		{
			if (bListed)
			{
				PlanTaxiFor.Remove(Callsign);
			}
			else if (PlanTaxiNext > 0)
			{
				--PlanTaxiNext;
			}
		}
	}
	else if (Command == TAG_ATC_Cmd_Taxi)
	{
		const FGameplayTag Wanted = Parameter.IsValid() ? Parameter : Identity ? Identity->AssignedTaxiRoute : FGameplayTag();
		ATaxiRoute* Route = Parameter.IsValid() ? FindRoute(Parameter) : AssignedRoute;
		// Its planned route stands in for the route with that tag, fixed or not in the map (atc.DynamicRoutes, ATC.PlanTaxi)
		const UTaxiControllerComponent* Taxi = Target->FindComponentByClass<UTaxiControllerComponent>();
		ATaxiRoute* Planned = Taxi ? Taxi->GetTemporaryRoute() : nullptr;
		if (Planned && Planned->bTemporary && Wanted.IsValid() && Planned->RouteTag == Wanted)
		{
			Route = Planned;
		}
		bAccepted = IAircraftCommands::Execute_StartTaxi(Target, Route);
	}
	else if (Command == TAG_ATC_Cmd_HoldPosition)
	{
		bAccepted = IAircraftCommands::Execute_HoldPosition(Target);
	}
	else if (Command == TAG_ATC_Cmd_Continue)
	{
		bAccepted = IAircraftCommands::Execute_ContinueTaxi(Target);
	}

	UE_LOG(LogATC, Display, TEXT("%s %s %s: %s"), *Callsign.ToString(), *Command.ToString(), *Parameter.ToString(), bAccepted ? TEXT("accepted") : TEXT("rejected"));
	return bAccepted;
}

void UTrafficSubsystem::BroadcastAircraftEvent(AActor* InAircraft, const FGameplayTag& EventTag, const FString& Detail)
{
	const FName Callsign = InAircraft && InAircraft->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(InAircraft) : NAME_None;
	OnAircraftEvent.Broadcast(InAircraft, Callsign, EventTag, Detail);
}

ATaxiRoute* UTrafficSubsystem::PrepareDepartureRoute(AActor* InAircraft, ATaxiRoute* Push, FGameplayTag RouteTag)
{
	UTaxiControllerComponent* Taxi = InAircraft ? InAircraft->FindComponentByClass<UTaxiControllerComponent>() : nullptr;
	ATaxiRoute* Had = Taxi ? Taxi->GetTemporaryRoute() : nullptr;
	if (Had && Had->bTemporary && Had->RouteTag == RouteTag)
	{
		return Had;
	}
	// Step C: planned from its stand, with the pushback that suits its runway; only while it still stands there (never again
	// after the pushback)
	UPushbackControllerComponent* Pushback = InAircraft ? InAircraft->FindComponentByClass<UPushbackControllerComponent>() : nullptr;
	const UAircraftIdentityComponent* Identity = InAircraft ? InAircraft->FindComponentByClass<UAircraftIdentityComponent>() : nullptr;
	const AStand* Stand = Identity ? Identity->Stand.Get() : nullptr;
	const bool bAtStand = Pushback && (Pushback->GetState() == EPushbackState::Parked || Pushback->GetState() == EPushbackState::Requested);
	if (Taxi && Stand && bAtStand && UTaxiGraphData::ForWorld(GetWorld()))
	{
		const double StartSeconds = FPlatformTime::Seconds();
		const FPlannedDeparture Planned = PlanDepartureFromStand(Stand, Push, RouteTag, Taxi->AircraftType.Get());
		if (Planned.Taxi)
		{
			Taxi->SetTemporaryRoute(Planned.Taxi);
			Pushback->SetPlannedPushback(Planned.bOwnPush ? Planned.Push : nullptr, Planned.Face);
			const FName Callsign = InAircraft->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(InAircraft) : NAME_None;
			UE_LOG(LogATC, Display, TEXT("%s: taxi route planned over the network to %s: %.0f m, made in %.1f ms; pushback %s"), *Callsign.ToString(),
				*RouteTag.ToString().RightChop(RouteTag.ToString().Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4), Planned.TaxiM,
				(FPlatformTime::Seconds() - StartSeconds) * 1000.0, Planned.bOwnPush
				? *FString::Printf(TEXT("planned, facing %s (the stand's own: %s)"), *Planned.Face, Planned.FixedTaxiM < 0.f ? TEXT("no way") : *FString::Printf(TEXT("%.0f m"), Planned.FixedTaxiM))
				: TEXT("the stand's own"));
			return Planned.Taxi;
		}
	}
	ATaxiRoute* Route = Taxi ? PlanDepartureRoute(InAircraft, Push, RouteTag) : nullptr;
	if (Route)
	{
		Taxi->SetTemporaryRoute(Route);
		if (bAtStand)
		{
			Pushback->SetPlannedPushback(nullptr, FString());
		}
	}
	return Route;
}

ATaxiRoute* UTrafficSubsystem::PlanDepartureRoute(AActor* InAircraft, ATaxiRoute* Push, FGameplayTag RouteTag)
{
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FString Tag = RouteTag.ToString();
	const int32 RunwayAt = Tag.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const FName Callsign = InAircraft && InAircraft->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(InAircraft) : NAME_None;
	if (!Graph || !InAircraft || !Push || RunwayAt == INDEX_NONE)
	{
		UE_LOG(LogATC, Warning, TEXT("%s: no planned taxi route, %s"), *Callsign.ToString(),
			!Graph ? TEXT("this map has no taxi network (ATC.BakeTaxiGraph)") : TEXT("no pushback, or no runway in its route name"));
		return nullptr;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	const FName End(*Tag.Mid(RunwayAt + 4));
	const UTaxiControllerComponent* Taxi = InAircraft->FindComponentByClass<UTaxiControllerComponent>();
	const UAircraftTypeData* Type = Taxi ? Taxi->AircraftType.Get() : nullptr;
	const UAircraftIdentityComponent* Identity = InAircraft->FindComponentByClass<UAircraftIdentityComponent>();
	ATaxiRoute* Route = PlanDepartureRoute(Push, RouteTag, Type, Identity && Identity->Stand ? Identity->Stand->StandTag.GetTagName() : NAME_None);
	const ATaxiRoute* Fixed = FindRoute(RouteTag);
	if (!Route)
	{
		UE_LOG(LogATC, Warning, TEXT("%s: no way over the taxi network from its pushback to %s%s"), *Callsign.ToString(), *End.ToString(),
			Fixed ? TEXT(", it takes the fixed route") : TEXT(""));
		return nullptr;
	}
	FString Stops;
	for (const FTaxiStop& Stop : Route->GetAllStops())
	{
		Stops += FString::Printf(TEXT("%s%s at %.0f m"), Stops.IsEmpty() ? TEXT("") : TEXT(", "), *Stop.Name.ToString(), Stop.Distance / 100.f);
	}
	UE_LOG(LogATC, Display, TEXT("%s: taxi route planned over the network to %s: %.0f m%s, made in %.1f ms; %s"), *Callsign.ToString(), *End.ToString(),
		Route->GetLength() / 100.f, Fixed ? *FString::Printf(TEXT(" (fixed %.0f m)"), Fixed->GetLength() / 100.f) : TEXT(""),
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0, Stops.IsEmpty() ? TEXT("no stops") : *Stops);
	return Route;
}

ATaxiRoute* UTrafficSubsystem::PlanDepartureRoute(ATaxiRoute* Push, FGameplayTag RouteTag, const UAircraftTypeData* Type, FName OwnStand)
{
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FString Tag = RouteTag.ToString();
	const int32 RunwayAt = Tag.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	if (!Graph || !Push || RunwayAt == INDEX_NONE)
	{
		return nullptr;
	}
	const FName End(*Tag.Mid(RunwayAt + 4));
	FTaxiPlanRequest Request;
	Request.OwnStand = OwnStand;
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	// Not across the landing runway unless there is no other way within 5 km: there it waits for a gap between the landings
	// (08-12-2026: D12 to 36L across 27 waited 9 minutes; the fixed routes went round its end)
	const FTaxiGraphRunway* Landing = LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, LandingRunwayEnd);
	Request.LandingRunway = Landing ? Landing->Ref : NAME_None;
	// Where the pushback ends; the nose points against the way the tug pushed it (over its last 2 m: a clamped end has no direction)
	const FVector From = Push->GetLocationAt(Push->GetLength());
	const FVector2D Heading = -FVector2D(From - Push->GetLocationAt(Push->GetLength() - 200.f)).GetSafeNormal();
	// Lined up in the first 400 m from the threshold, where the way there is the shortest
	const FTaxiPlan Plan = ATCTaxiPlanner::PlanDeparture(*Graph, Request, From, Heading, End);
	FTaxiRouteSpec Spec;
	Spec.Tag = RouteTag;
	Spec.Type = Type;
	Spec.From = From;
	Spec.FromHeading = Heading;
	Spec.TakeoffEnd = End;
	return Plan.IsValid() ? ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Plan, Spec) : nullptr;
}

FPlannedDeparture UTrafficSubsystem::PlanDepartureFromStand(const AStand* Stand, ATaxiRoute* Fixed, FGameplayTag RouteTag, const UAircraftTypeData* Type)
{
	FPlannedDeparture Result;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FString Tag = RouteTag.ToString();
	const int32 RunwayAt = Tag.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	if (!Graph || !Stand || RunwayAt == INDEX_NONE)
	{
		return Result;
	}
	const FName End(*Tag.Mid(RunwayAt + 4));
	FTaxiPlanRequest Request;
	Request.OwnStand = Stand->StandTag.GetTagName();
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	const FTaxiGraphRunway* Landing = LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, LandingRunwayEnd);
	Request.LandingRunway = Landing ? Landing->Ref : NAME_None;

	// The stand's own pushback: the taxi starts where it ends, the nose against the way the tug pushed it
	// Every way out that has a plan, cheapest first: when the cheapest has a bend the type cannot steer (Phase 2 B9), the next
	struct FWayOut
	{
		FTaxiPlan Plan;
		FVector From = FVector::ZeroVector;
		FVector2D Heading = FVector2D::ZeroVector;
		float Score = 0.f;
		int32 Push = INDEX_NONE;   // index in Pushes, INDEX_NONE = the stand's own (Fixed)
		FString Blocked;           // what the pushback would hit (a building, a jet bridge, a mast): only when nothing else is clear
	};
	TArray<FWayOut> WaysOut;
	if (Fixed)
	{
		FWayOut Way;
		Way.From = Fixed->GetLocationAt(Fixed->GetLength());
		Way.Heading = -FVector2D(Way.From - Fixed->GetLocationAt(Fixed->GetLength() - 200.f)).GetSafeNormal();
		Way.Plan = ATCTaxiPlanner::PlanDeparture(*Graph, Request, Way.From, Way.Heading, End);
		if (Way.Plan.IsValid())
		{
			// The planner's own must be 100 m cheaper: the stand's pushback was built for it, round the parked models too
			Way.Score = Way.Plan.Cost + Fixed->GetLength() - 10000.f;
			Result.FixedTaxiM = Way.Plan.LengthCm / 100.f;
			WaysOut.Add(Way);
		}
	}
	// The planner's: the nose either way along the taxilane behind the stand
	TArray<FTaxiPushback> Pushes;
	if (UsesPlannedPushbacks())
	{
		TArray<FVector> Others;
		const FVector Here = Stand->GetParkingTransform().GetLocation();
		for (const TWeakObjectPtr<AStand>& Other : Stands)
		{
			if (Other.IsValid() && Other.Get() != Stand && FVector::DistSquared2D(Other->GetParkingTransform().GetLocation(), Here) < FMath::Square(30000.0))
			{
				Others.Add(Other->GetParkingTransform().GetLocation());
			}
		}
		Pushes = ATCTaxiPlanner::Pushbacks(*Graph, Stand->GetParkingTransform(), Type ? Type->GetWheelbaseCm() : 1560.f, Others);
	}
	for (int32 PushIndex = 0; PushIndex < Pushes.Num(); ++PushIndex)
	{
		const FTaxiPushback& Push = Pushes[PushIndex];
		FWayOut Way;
		Way.Plan = ATCTaxiPlanner::PlanDeparture(*Graph, Request, Push.Points.Last(), Push.TaxiHeading, End);
		float PushLength = 0.f;
		for (int32 Index = 1; Index < Push.Points.Num(); ++Index)
		{
			PushLength += FVector::Dist2D(Push.Points[Index - 1], Push.Points[Index]);
		}
		if (Way.Plan.IsValid())
		{
			Way.Score = Way.Plan.Cost + PushLength;
			Way.From = Push.Points.Last();
			Way.Heading = Push.TaxiHeading;
			Way.Push = PushIndex;
			WaysOut.Add(Way);
		}
	}
	// No pushback into a building, a jet bridge or a mast (Phase 2 B10): the ways whose pushback is clear of the static world first
	if (CVarPushbackStaticCheck.GetValueOnGameThread() > 0)
	{
		const float Wheelbase = Type ? Type->GetWheelbaseCm() : 1560.f;
		for (FWayOut& Way : WaysOut)
		{
			TArray<FVector> Points;
			if (Way.Push != INDEX_NONE)
			{
				Points = Pushes[Way.Push].Points;
			}
			else if (Fixed)
			{
				for (float Distance = 0.f; Distance < Fixed->GetLength() + 199.f; Distance += 200.f)
				{
					Points.Add(Fixed->GetLocationAt(FMath::Min(Distance, Fixed->GetLength())));
				}
			}
			TArray<FTransform> Poses;
			UGroundObstacleSubsystem::PushbackPoses(Points, Wheelbase, 200.f, Poses);
			FGroundObstacleHit Hit;
			if (UGroundObstacleSubsystem::FindStaticInSweep(GetWorld(), Type, Poses, 100.f, nullptr, Hit))
			{
				Way.Blocked = FString::Printf(TEXT("its %s would touch %s %.0f m into the pushback"), *Hit.Part, *Hit.What, Hit.Pose * 2.f);
			}
		}
	}
	WaysOut.StableSort([](const FWayOut& A, const FWayOut& B) { return A.Blocked.IsEmpty() != B.Blocked.IsEmpty() ? A.Blocked.IsEmpty() : A.Score < B.Score; });
	if (WaysOut.Num() > 0 && !WaysOut[0].Blocked.IsEmpty())
	{
		UE_LOG(LogATC, Warning, TEXT("Pushback from %s for %s: every way out touches something; the cheapest: %s"), *Stand->StandTag.ToString(),
			Type ? *Type->ICAOType.ToString() : TEXT("?"), *WaysOut[0].Blocked);
	}
	const FTaxiPushback* BestPush = nullptr;
	FVector2D BestHeading = FVector2D::ZeroVector;
	for (const FWayOut& Way : WaysOut)
	{
		FTaxiRouteSpec Spec;
		Spec.Tag = RouteTag;
		Spec.Type = Type;
		Spec.From = Way.From;
		Spec.FromHeading = Way.Heading;
		Spec.TakeoffEnd = End;
		Result.Taxi = ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Way.Plan, Spec);
		if (Result.Taxi)
		{
			Result.TaxiM = Way.Plan.LengthCm / 100.f;
			BestPush = Way.Push != INDEX_NONE ? &Pushes[Way.Push] : nullptr;
			BestHeading = Way.Heading;
			break;
		}
	}
	if (!Result.Taxi)
	{
		return Result;
	}
	Result.Push = Fixed;
	if (Result.Taxi && BestPush)
	{
		const FGameplayTag PushTag = FGameplayTag::RequestGameplayTag(FName(*FString::Printf(TEXT("Route.%s.Pushback"),
			*Stand->StandTag.ToString().RightChop(6))), false);
		ATaxiRoute* Own = ATCTaxiPlanner::SpawnPushbackRoute(GetWorld(), *BestPush, PushTag.IsValid() ? PushTag : Fixed ? Fixed->RouteTag : FGameplayTag());
		if (Own)
		{
			Result.Push = Own;
			Result.bOwnPush = true;
			// Facing: the compass word of the nose (true north from the airport, else from the runway's number)
			FVector2D Way;
			const FTaxiGraphRunway* Runway = ATCTaxiPlanner::FindRunwayEnd(*Graph, End, &Way);
			const float NorthYaw = NorthYawDeg.IsSet() ? NorthYawDeg.GetValue()
				: Runway ? FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)) - 10.f * FCString::Atof(*End.ToString()) : -90.f;
			const float Bearing = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(BestHeading.Y, BestHeading.X)) - NorthYaw + 720.f, 360.f);
			static const TCHAR* Words[] = { TEXT("North"), TEXT("East"), TEXT("South"), TEXT("West") };
			Result.Face = Words[FMath::RoundToInt(Bearing / 90.f) % 4];
		}
		else
		{
			// No route for its pushback: the stand's own after all
			Result.Taxi->Destroy();
			Result.Taxi = Fixed ? PlanDepartureRoute(Fixed, RouteTag, Type, Stand->StandTag.GetTagName()) : nullptr;
			Result.TaxiM = Result.Taxi ? Result.Taxi->GetLength() / 100.f : 0.f;
		}
	}
	return Result;
}

FPlannedDeparture UTrafficSubsystem::PlanTowFromStand(const AStand* Stand, const TArray<ATaxiRoute*>& Fixed, FGameplayTag Tag, const UAircraftTypeData* Type,
	const FVector& Place, TFunctionRef<bool(const TArray<FVector>&, int32)> Accept, FString* OutWhy)
{
	FPlannedDeparture Result;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph || !Stand)
	{
		if (OutWhy)
		{
			*OutWhy = !Graph ? TEXT("no taxi network") : TEXT("no stand");
		}
		return Result;
	}
	FTaxiPlanRequest Request;
	Request.OwnStand = Stand->StandTag.GetTagName();
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	const FTaxiGraphRunway* Landing = LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, LandingRunwayEnd);
	Request.LandingRunway = Landing ? Landing->Ref : NAME_None;

	// Where the tow can start: the end of each pushback of the stand (its own ones and the planner's), the nose against the
	// way the tug pushed it. Each with the main gear's way over the push (for the check)
	struct FStart
	{
		ATaxiRoute* Fixed = nullptr;
		int32 Planned = INDEX_NONE;
		TArray<FVector> Push;
		FVector2D Heading = FVector2D::ZeroVector;
	};
	TArray<FStart> Starts;
	for (ATaxiRoute* Push : Fixed)
	{
		if (!Push || Push->GetLength() < 300.f)
		{
			continue;
		}
		FStart& Start = Starts.AddDefaulted_GetRef();
		Start.Fixed = Push;
		for (float Distance = 0.f; Distance < Push->GetLength(); Distance += 200.f)
		{
			Start.Push.Add(Push->GetLocationAt(Distance));
		}
		Start.Push.Add(Push->GetLocationAt(Push->GetLength()));
		Start.Heading = -FVector2D(Start.Push.Last() - Push->GetLocationAt(Push->GetLength() - 200.f)).GetSafeNormal();
	}
	TArray<FTaxiPushback> Pushes;
	if (UsesPlannedPushbacks())
	{
		TArray<FVector> Others;
		const FVector Here = Stand->GetParkingTransform().GetLocation();
		for (const TWeakObjectPtr<AStand>& Other : Stands)
		{
			if (Other.IsValid() && Other.Get() != Stand && FVector::DistSquared2D(Other->GetParkingTransform().GetLocation(), Here) < FMath::Square(30000.0))
			{
				Others.Add(Other->GetParkingTransform().GetLocation());
			}
		}
		Pushes = ATCTaxiPlanner::Pushbacks(*Graph, Stand->GetParkingTransform(), Type ? Type->GetWheelbaseCm() : 1560.f, Others);
	}
	for (int32 Index = 0; Index < Pushes.Num(); ++Index)
	{
		FStart& Start = Starts.AddDefaulted_GetRef();
		Start.Planned = Index;
		Start.Push = Pushes[Index].Points;
		Start.Heading = Pushes[Index].TaxiHeading;
	}

	// Every way from there, the cheapest first; the cheapest one Accept takes wins
	float BestScore = TNumericLimits<float>::Max();
	FTaxiPlan Best;
	const FStart* BestStart = nullptr;
	int32 Planned = 0, Refused = 0;
	for (const FStart& Start : Starts)
	{
		if (Start.Push.Num() < 2)
		{
			continue;
		}
		float PushLength = 0.f;
		for (int32 Index = 1; Index < Start.Push.Num(); ++Index)
		{
			PushLength += FVector::Dist2D(Start.Push[Index - 1], Start.Push[Index]);
		}
		TArray<FVector> Joins;
		const TArray<FTaxiPlan> Plans = ATCTaxiPlanner::PlansToPlace(*Graph, Request, Start.Push.Last(), Start.Heading, Place, Joins);
		for (const FTaxiPlan& Plan : Plans)
		{
			++Planned;
			const float Score = Plan.Cost + PushLength;
			if (Score >= BestScore)
			{
				continue;
			}
			TArray<FVector> Way = Start.Push;
			Way.Append(Plan.Points(*Graph));
			Way.Add(Place);
			if (!Accept(Way, Start.Push.Num()))
			{
				++Refused;
				continue;
			}
			BestScore = Score;
			Best = Plan;
			BestStart = &Start;
		}
	}
	if (!BestStart)
	{
		if (OutWhy)
		{
			*OutWhy = Planned == 0 ? FString::Printf(TEXT("no way over the network from its %d pushbacks"), Starts.Num())
				: FString::Printf(TEXT("all %d ways refused (too close to something)"), Refused);
		}
		return Result;
	}
	FTaxiRouteSpec Spec;
	Spec.Tag = Tag;
	Spec.Type = Type;
	Spec.From = BestStart->Push.Last();
	Spec.FromHeading = BestStart->Heading;
	Spec.Then = { Place };
	Result.Taxi = ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Best, Spec);
	Result.TaxiM = Best.LengthCm / 100.f;
	Result.Push = BestStart->Fixed;
	if (Result.Taxi && BestStart->Planned != INDEX_NONE)
	{
		const FGameplayTag PushTag = FGameplayTag::RequestGameplayTag(FName(*FString::Printf(TEXT("Route.%s.Pushback"),
			*Stand->StandTag.ToString().RightChop(6))), false);
		Result.Push = ATCTaxiPlanner::SpawnPushbackRoute(GetWorld(), Pushes[BestStart->Planned], PushTag.IsValid() ? PushTag : Tag);
		Result.bOwnPush = Result.Push != nullptr;
		if (Result.bOwnPush && NorthYawDeg.IsSet())
		{
			const FVector2D Way = BestStart->Heading;
			const float Bearing = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)) - NorthYawDeg.GetValue() + 720.f, 360.f);
			static const TCHAR* Words[] = { TEXT("North"), TEXT("East"), TEXT("South"), TEXT("West") };
			Result.Face = Words[FMath::RoundToInt(Bearing / 90.f) % 4];
		}
		if (!Result.Push)
		{
			Result.Taxi->Destroy();
			Result.Taxi = nullptr;
		}
	}
	if (OutWhy)
	{
		*OutWhy = Result.Taxi ? FString::Printf(TEXT("%.0f m from %s pushback (%d ways planned, %d refused)"), Result.TaxiM,
			BestStart->Planned != INDEX_NONE ? TEXT("a planned") : TEXT("the stand's own"), Planned, Refused) : TEXT("the route could not be made");
	}
	return Result;
}

ATaxiRoute* UTrafficSubsystem::PlanDepartureRouteFromGate(FGameplayTag RouteTag, const UAircraftTypeData* Type)
{
	// Route.EHAM.G4.Rwy24 (or .Alt.Rwy24) -> Stand.EHAM.G4 and its pushback
	TArray<FString> Parts;
	RouteTag.ToString().ParseIntoArray(Parts, TEXT("."));
	if (Parts.Num() < 4)
	{
		return nullptr;
	}
	const FGameplayTag StandTag = FGameplayTag::RequestGameplayTag(FName(*FString::Printf(TEXT("Stand.%s.%s"), *Parts[1], *Parts[2])), false);
	const AStand* Stand = StandTag.IsValid() ? FindStand(StandTag) : nullptr;
	ATaxiRoute* Push = Stand ? Stand->FindPushbackRoute(FGameplayTag()) : nullptr;
	return Push ? PlanDepartureRoute(Push, RouteTag, Type, StandTag.GetTagName()) : nullptr;
}

namespace
{
	/**
	 * The node of the taxi network where an aircraft for OwnStand ends, the main gear on Park, and the way it comes there: nose
	 * first along the stand's lead-in line; when that line is not joined to the network, a node behind the stand in its line
	 * (the last piece straight in along it, no heading). False: none (OutWhy).
	 */
	bool FindStandGoalNode(const UTaxiGraphData* Graph, const FTransform& Park, FName OwnStand, int32& OutGoal, FVector2D& OutHeading, FString& OutWhy)
	{
		int32 Goal = INDEX_NONE;
		for (int32 Node = 0; Node < Graph->Nodes.Num(); ++Node)
		{
			if (Graph->Nodes[Node].Stand == OwnStand
				&& (Goal == INDEX_NONE || FVector::Dist2D(Graph->Nodes[Node].Location, Park.GetLocation()) < FVector::Dist2D(Graph->Nodes[Goal].Location, Park.GetLocation())))
			{
				Goal = Node;
			}
		}
		if (Goal == INDEX_NONE)
		{
			OutWhy = TEXT("its stand is not in the taxi network");
			return false;
		}
		// Nose first along its lead-in line; a stand whose lead-in line is not in the network (its node on the taxilane where
		// that line starts, ATC.AddAllStands) any way, the last piece straight onto the stand
		bool bLeadIn = Graph->Nodes[Goal].Edges.ContainsByPredicate([Graph](int32 Edge) { return Graph->Edges[Edge].Kind == ETaxiEdgeKind::LeadIn; });
		// A lead-in line that is an island (the bake did not join it to its taxilane, S74 for example): a node of the network
		// behind the stand in its line instead (15 to 120 m behind the main gear, within 15 m of that line; the nearest), not on
		// a runway or another stand's line: the last piece straight in along it
		TSet<int32> Island = { Goal };
		TArray<int32> Open = { Goal };
		while (Open.Num() > 0 && Island.Num() <= 12)
		{
			const int32 Node = Open.Pop();
			for (const int32 Edge : Graph->Nodes[Node].Edges)
			{
				const int32 Other = Graph->Edges[Edge].A == Node ? Graph->Edges[Edge].B : Graph->Edges[Edge].A;
				if (!Island.Contains(Other))
				{
					Island.Add(Other);
					Open.Add(Other);
				}
			}
		}
		if (Island.Num() <= 12)
		{
			const FVector2D Forward(Park.GetRotation().GetForwardVector());
			int32 Nearest = INDEX_NONE;
			double NearestBehind = 0.0;
			for (int32 Node = 0; Node < Graph->Nodes.Num(); ++Node)
			{
				const FVector2D ToNode = FVector2D(Graph->Nodes[Node].Location - Park.GetLocation());
				const double Behind = -FVector2D::DotProduct(ToNode, Forward);
				const double Beside = FMath::Abs(FVector2D::CrossProduct(Forward, ToNode));
				if (!Island.Contains(Node) && !Graph->Nodes[Node].bOnRunway && Graph->Nodes[Node].Stand.IsNone() && Behind > 1500.0 && Behind < 12000.0 && Beside < 1500.0
					&& (Nearest == INDEX_NONE || Behind < NearestBehind))
				{
					Nearest = Node;
					NearestBehind = Behind;
				}
			}
			if (Nearest == INDEX_NONE)
			{
				OutWhy = TEXT("its stand's lead-in line is not joined to the taxi network");
				return false;
			}
			Goal = Nearest;
			bLeadIn = false;
		}
		OutGoal = Goal;
		OutHeading = bLeadIn ? FVector2D(Park.GetRotation().GetForwardVector()) : FVector2D::ZeroVector;
		return true;
	}

	/**
	 * Further goals for a stand whose node lies at the taxilane end of its lead-in line, behind the place where the turn
	 * from the taxilane joins that line (Phase 2 B7, 22-12-2026: Y74's node is reached facing the stand only from A25N
	 * westbound, a dead end at Y71, so no landing had a way there). The nodes of its own lead-in line between its node and
	 * the parking place (at least 15 m behind where the main gear parks), nearer to it than its node. Only asked when no way
	 * to its node was found, so other stands keep their routes.
	 */
	TArray<int32> LeadInGoals(const UTaxiGraphData* Graph, int32 Goal, const FTransform& Park)
	{
		return Graph ? ATCTaxiPlanner::LeadInGoals(*Graph, Goal, Park) : TArray<int32>();
	}
}

int32 UTrafficSubsystem::LeadInGoalsUsed = 0;

FPlannedDeparture UTrafficSubsystem::PlanTowToStand(const FTransform& Place, FGameplayTag StandTag, FGameplayTag Tag, const UAircraftTypeData* Type, FString* OutWhy)
{
	FPlannedDeparture Result;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const AStand* Parking = FindStand(StandTag);
	auto Why = [OutWhy](const FString& What) { if (OutWhy) { *OutWhy = What; } };
	if (!Graph || !Parking)
	{
		Why(!Graph ? TEXT("no taxi network") : TEXT("its stand is not in the map"));
		return Result;
	}
	const FTransform Park = Parking->GetParkingTransform();
	FTaxiPlanRequest Request;
	Request.OwnStand = StandTag.GetTagName();
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	{
		FString Ref;
		StandTag.ToString().Split(TEXT("."), nullptr, &Ref, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		Request.WayIn = ATCTaxiRules::WayInTo(Ref, Request.WingspanM);
	}
	const FTaxiGraphRunway* Landing = LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, LandingRunwayEnd);
	Request.LandingRunway = Landing ? Landing->Ref : NAME_None;
	int32 Goal = INDEX_NONE;
	FString GoalWhy;
	if (!FindStandGoalNode(Graph, Park, Request.OwnStand, Goal, Request.GoalHeading, GoalWhy))
	{
		Why(GoalWhy);
		return Result;
	}
	Request.GoalNodes = { Goal };

	// Out of the place tail first onto the taxiway behind it, then the cheapest way from where the tug lets go of the push
	const TArray<FTaxiPushback> Pushes = ATCTaxiPlanner::Pushbacks(*Graph, Place, Type ? Type->GetWheelbaseCm() : 1560.f, TArray<FVector>(), true);
	float BestScore = TNumericLimits<float>::Max();
	FTaxiPlan Best;
	int32 BestPush = INDEX_NONE;
	for (int32 Index = 0; Index < Pushes.Num(); ++Index)
	{
		const FTaxiPushback& Push = Pushes[Index];
		if (Push.Points.Num() < 2)
		{
			continue;
		}
		float PushLength = 0.f;
		for (int32 Point = 1; Point < Push.Points.Num(); ++Point)
		{
			PushLength += FVector::Dist2D(Push.Points[Point - 1], Push.Points[Point]);
		}
		// From the first place straight ahead with a way (as PlanDeparture)
		const FVector2D Ahead = Push.TaxiHeading.GetSafeNormal();
		for (float Metres = 0.f; Metres <= 60.f; Metres += 5.f)
		{
			Request.Start = Graph->Locate(Push.Points.Last() + FVector(Ahead, 0.0) * Metres * 100.f, Ahead, 400.f);
			const FTaxiPlan Plan = Request.Start.IsValid() ? ATCTaxiPlanner::FindRoute(*Graph, Request) : FTaxiPlan();
			if (Plan.IsValid())
			{
				if (Plan.Cost + PushLength < BestScore)
				{
					BestScore = Plan.Cost + PushLength;
					Best = Plan;
					BestPush = Index;
				}
				break;
			}
		}
	}
	// None to its node: also onto its own lead-in line further on (B7)
	const TArray<int32> MoreGoals = BestPush == INDEX_NONE && Pushes.Num() > 0 ? LeadInGoals(Graph, Goal, Park) : TArray<int32>();
	for (int32 Index = 0; Index < Pushes.Num() && MoreGoals.Num() > 0; ++Index)
	{
		const FTaxiPushback& Push = Pushes[Index];
		if (Push.Points.Num() < 2)
		{
			continue;
		}
		Request.GoalNodes = { Goal };
		Request.GoalNodes.Append(MoreGoals);
		const FVector2D Ahead = Push.TaxiHeading.GetSafeNormal();
		for (float Metres = 0.f; Metres <= 60.f; Metres += 5.f)
		{
			Request.Start = Graph->Locate(Push.Points.Last() + FVector(Ahead, 0.0) * Metres * 100.f, Ahead, 400.f);
			const FTaxiPlan Plan = Request.Start.IsValid() ? ATCTaxiPlanner::FindRoute(*Graph, Request) : FTaxiPlan();
			if (Plan.IsValid())
			{
				if (Plan.Cost < BestScore)
				{
					BestScore = Plan.Cost;
					Best = Plan;
					BestPush = Index;
				}
				break;
			}
		}
	}
	if (BestPush != INDEX_NONE && MoreGoals.Num() > 0)
	{
		++LeadInGoalsUsed;
	}
	if (BestPush == INDEX_NONE)
	{
		Why(Pushes.Num() == 0 ? FString(TEXT("no pushback from the place onto a taxiway behind it"))
			: FString::Printf(TEXT("no way over the taxi network to %s from its %d pushbacks"), *StandTag.ToString(), Pushes.Num()));
		return Result;
	}
	FTaxiRouteSpec Spec;
	Spec.Tag = Tag;
	Spec.Type = Type;
	Spec.From = Pushes[BestPush].Points.Last();
	Spec.FromHeading = Pushes[BestPush].TaxiHeading;
	Spec.Then = { Park.GetLocation() };
	Result.Taxi = ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Best, Spec);
	Result.Push = Result.Taxi ? ATCTaxiPlanner::SpawnPushbackRoute(GetWorld(), Pushes[BestPush], Tag) : nullptr;
	if (Result.Taxi && !Result.Push)
	{
		Result.Taxi->Destroy();
		Result.Taxi = nullptr;
	}
	Result.bOwnPush = Result.Push != nullptr;
	Result.TaxiM = Best.LengthCm / 100.f;
	if (Result.Taxi && NorthYawDeg.IsSet())
	{
		const FVector2D Way = Pushes[BestPush].TaxiHeading;
		const float Bearing = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)) - NorthYawDeg.GetValue() + 720.f, 360.f);
		static const TCHAR* Words[] = { TEXT("North"), TEXT("East"), TEXT("South"), TEXT("West") };
		Result.Face = Words[FMath::RoundToInt(Bearing / 90.f) % 4];
	}
	Why(Result.Taxi ? FString::Printf(TEXT("%.0f m to %s after a pushback (%d planned)"), Result.TaxiM, *StandTag.ToString(), Pushes.Num())
		: FString(TEXT("the route could not be made")));
	return Result;
}

namespace
{
	/**
	 * Where the axis straight behind a parking place (main gear, X = the nose) meets the first taxi line, 10 to 150 m back and at
	 * more than 30 degrees (as ATCTaxiPlanner::Pushbacks): that edge and how far along it (cm, the way the edge goes). False: none.
	 */
	bool FindLineBehind(const UTaxiGraphData* Graph, const FTransform& Place, int32& OutEdge, float& OutAlongCm, float& OutBackCm)
	{
		const FVector2D Gear(Place.GetLocation());
		const FVector2D Axis = -FVector2D(Place.GetRotation().GetForwardVector()).GetSafeNormal();
		OutEdge = INDEX_NONE;
		double Best = 15000.0;
		for (int32 EdgeIndex = 0; EdgeIndex < Graph->Edges.Num(); ++EdgeIndex)
		{
			const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
			if ((Edge.Kind != ETaxiEdgeKind::Taxiway && Edge.Kind != ETaxiEdgeKind::Apron) || (Edge.Shape != ETaxiEdgeShape::Line && Edge.Shape != ETaxiEdgeShape::Osm))
			{
				continue;
			}
			double Along = 0.0;
			for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
			{
				const FVector2D A(Edge.Points[Index - 1]), B(Edge.Points[Index]);
				const double Flat = FVector2D::Distance(A, B);
				const double Length = FVector::Dist(Edge.Points[Index - 1], Edge.Points[Index]);
				if (Flat >= 1.0)
				{
					const FVector2D Direction = (B - A) / Flat;
					const double Across = Axis ^ Direction;
					if (FMath::Abs(Across) >= 0.5)
					{
						// Gear + Axis * T = A + Direction * U
						const FVector2D Offset = A - Gear;
						const double T = (Offset ^ Direction) / Across;
						const double U = (Offset ^ Axis) / Across;
						if (T > 1000.0 && T < Best && U >= 0.0 && U <= Flat)
						{
							Best = T;
							OutEdge = EdgeIndex;
							OutAlongCm = float(Along + U * Length / Flat);
							OutBackCm = float(T);
						}
					}
				}
				Along += Length;
			}
		}
		return OutEdge != INDEX_NONE;
	}
}

FPlannedDeparture UTrafficSubsystem::PlanDepartureFromPlace(const FTransform& Place, FName End, FGameplayTag Tag, FGameplayTag PushTag, const UAircraftTypeData* Type, FString* OutWhy,
	const FVector& LineupNear)
{
	FPlannedDeparture Result;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	auto Why = [OutWhy](const FString& What) { if (OutWhy) { *OutWhy = What; } };
	FVector2D Way(1.0, 0.0);
	const FTaxiGraphRunway* Runway = Graph ? ATCTaxiPlanner::FindRunwayEnd(*Graph, End, &Way) : nullptr;
	if (!Graph || !Runway)
	{
		Why(!Graph ? TEXT("no taxi network") : FString::Printf(TEXT("runway %s is not in the taxi network"), *End.ToString()));
		return Result;
	}
	FTaxiPlanRequest Request;
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	const FTaxiGraphRunway* Landing = LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, LandingRunwayEnd);
	Request.LandingRunway = Landing ? Landing->Ref : NAME_None;
	// Tail first onto the taxi line behind the place (no lead-in line there: an open apron), then the cheapest way to the runway
	const TArray<FTaxiPushback> Pushes = ATCTaxiPlanner::Pushbacks(*Graph, Place, Type ? Type->GetWheelbaseCm() : 300.f, TArray<FVector>(), true);
	FTaxiPlan Best;
	int32 BestPush = INDEX_NONE;
	float BestScore = TNumericLimits<float>::Max();
	for (int32 Index = 0; Index < Pushes.Num(); ++Index)
	{
		const FTaxiPushback& Push = Pushes[Index];
		float PushLength = 0.f;
		for (int32 Point = 1; Point < Push.Points.Num(); ++Point)
		{
			PushLength += FVector::Dist2D(Push.Points[Point - 1], Push.Points[Point]);
		}
		const FTaxiPlan Plan = ATCTaxiPlanner::PlanDeparture(*Graph, Request, Push.Points.Last(), Push.TaxiHeading, End, LineupNear);
		if (Plan.IsValid() && Plan.Cost + PushLength < BestScore)
		{
			Best = Plan;
			BestScore = Plan.Cost + PushLength;
			BestPush = Index;
		}
	}
	if (BestPush == INDEX_NONE)
	{
		Why(Pushes.Num() == 0 ? FString(TEXT("no pushback from the place onto a taxi line behind it"))
			: FString::Printf(TEXT("no way over the taxi network to %s after %d pushbacks"), *End.ToString(), Pushes.Num()));
		return Result;
	}
	const FTaxiPushback& Push = Pushes[BestPush];
	FTaxiRouteSpec Spec;
	Spec.Tag = Tag;
	Spec.Type = Type;
	Spec.From = Push.Points.Last();
	Spec.FromHeading = Push.TaxiHeading;
	Spec.TakeoffEnd = End;
	Result.Taxi = ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Best, Spec);
	Result.Push = Result.Taxi ? ATCTaxiPlanner::SpawnPushbackRoute(GetWorld(), Push, PushTag) : nullptr;
	if (!Result.Taxi || !Result.Push)
	{
		if (Result.Taxi)
		{
			Result.Taxi->Destroy();
			Result.Taxi = nullptr;
		}
		Why(TEXT("the planned way could not be made into a route"));
		return Result;
	}
	Result.bOwnPush = true;
	Result.TaxiM = Best.LengthCm / 100.f;
	const float NorthYaw = NorthYawDeg.IsSet() ? NorthYawDeg.GetValue() : FMath::RadiansToDegrees(FMath::Atan2(Way.Y, Way.X)) - 10.f * FCString::Atof(*End.ToString());
	const float Bearing = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Push.TaxiHeading.Y, Push.TaxiHeading.X)) - NorthYaw + 720.f, 360.f);
	static const TCHAR* Words[] = { TEXT("North"), TEXT("East"), TEXT("South"), TEXT("West") };
	Result.Face = Words[FMath::RoundToInt(Bearing / 90.f) % 4];
	Why(FString::Printf(TEXT("pushed out facing %s, %.0f m to runway %s (%d pushbacks planned)"), *Result.Face, Result.TaxiM, *End.ToString(), Pushes.Num()));
	return Result;
}

TArray<ATaxiRoute*> UTrafficSubsystem::PlanLandingToPlace(FGameplayTag RouteTag, const UAircraftTypeData* Type, const FTransform& Place, FName End, float TouchdownFromEndM, float RolloutM,
	FString* OutWhat)
{
	TArray<ATaxiRoute*> Landing;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FTaxiGraphRunway* Runway = Graph ? ATCTaxiPlanner::FindRunwayEnd(*Graph, End) : nullptr;
	auto Why = [OutWhat](const FString& What) { if (OutWhat) { *OutWhat = What; } };
	if (!Graph || !Runway)
	{
		Why(!Graph ? TEXT("no taxi network") : FString::Printf(TEXT("runway %s is not in the taxi network"), *End.ToString()));
		return Landing;
	}
	int32 JoinEdge = INDEX_NONE;
	float JoinAlong = 0.f, BackCm = 0.f;
	if (!FindLineBehind(Graph, Place, JoinEdge, JoinAlong, BackCm))
	{
		Why(TEXT("no taxi line straight behind the place"));
		return Landing;
	}
	const FTaxiGraphEdge& Join = Graph->Edges[JoinEdge];
	FTaxiPlanRequest Request;
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	const float Touchdown = ATCTaxiPlanner::TouchdownFromEnd(*Graph, End, TouchdownFromEndM * ATCUnits::MetersToCm);
	// Its exits, the right-angle ones too (general aviation: a small aircraft that has slowed down; the Oostbaan has few others)
	TArray<FTaxiRunwayExit> Exits = ATCTaxiPlanner::RunwayExits(*Graph, End, -0.2);
	Exits.RemoveAll([Touchdown, RolloutM](const FTaxiRunwayExit& Exit) { return Exit.TurnOffCm < Touchdown + RolloutM * ATCUnits::MetersToCm; });
	Exits.Sort([](const FTaxiRunwayExit& A, const FTaxiRunwayExit& B) { return A.TurnOffCm < B.TurnOffCm; });
	TArray<float> Vacated;
	for (const FTaxiRunwayExit& Exit : Exits)
	{
		// Along the line behind the place either way, up to the point behind it (the rest of the line is not driven)
		FTaxiPlan Best;
		for (const bool bReverse : { false, true })
		{
			const float EndCm = bReverse ? Join.LengthCm - JoinAlong : JoinAlong;
			if (EndCm < 100.f || (Join.IsOneWay() && Join.IsAgainst(bReverse)))
			{
				continue;
			}
			FTaxiPlanRequest Each = Request;
			Each.GoalNodes = { Graph->ToNode(JoinEdge, bReverse) };
			Each.GoalEdge = JoinEdge;
			FTaxiPlan Plan = ATCTaxiPlanner::PlanArrival(*Graph, Each, End, Exit);
			if (!Plan.IsValid() || Plan.Edges.Last() != JoinEdge || Plan.Reverse.Last() != bReverse || (Plan.Edges.Num() == 1 && Plan.StartCm >= EndCm - 100.f))
			{
				continue;
			}
			const float Beyond = Join.LengthCm - EndCm;
			Plan.EndCm = EndCm;
			Plan.LengthCm -= Beyond;
			Plan.Cost -= Beyond;
			if (!Best.IsValid() || Plan.Cost < Best.Cost)
			{
				Best = Plan;
			}
		}
		FTaxiRouteSpec Spec;
		Spec.Tag = RouteTag;
		Spec.Type = Type;
		Spec.TouchdownFromEndCm = Touchdown;
		Spec.To = Place.GetLocation();
		if (ATaxiRoute* Route = Best.IsValid() ? ATCTaxiPlanner::SpawnLandingRoute(GetWorld(), *Graph, Best, End, Spec) : nullptr)
		{
			Landing.Add(Route);
			Vacated.Add(Exit.VacatedCm / 100.f);
			if (Landing.Num() >= 3)
			{
				break;
			}
		}
	}
	if (Landing.Num() == 0)
	{
		Why(FString::Printf(TEXT("no way from any of the %d exits of %s past %.0f m to the place"), Exits.Num(), *End.ToString(), Touchdown / 100.f + RolloutM));
		return Landing;
	}
	Why(FString::Printf(TEXT("touchdown %.0f m past the threshold of %s, off it %.0f m down (%.0f m to taxi), %d other exits"), Touchdown / 100.f, *End.ToString(), Vacated[0],
		Landing[0]->GetLength() / 100.f, Landing.Num() - 1));
	return Landing;
}

TArray<ATaxiRoute*> UTrafficSubsystem::PlanLandingRoutes(FGameplayTag RouteTag, const UAircraftTypeData* Type, FGameplayTag Stand, FName End, float TouchdownFromEndM,
	bool bEarlyExit, FString* OutWhat)
{
	TArray<ATaxiRoute*> Landing;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const AStand* Parking = FindStand(Stand);
	const FTaxiGraphRunway* Runway = Graph ? ATCTaxiPlanner::FindRunwayEnd(*Graph, End) : nullptr;
	auto Why = [OutWhat](const FString& What) { if (OutWhat) { *OutWhat = What; } };
	if (!Graph || !Parking || !Runway)
	{
		Why(!Graph ? TEXT("this map has no taxi network") : !Parking ? TEXT("its stand is not in the map") : TEXT("its runway is not in the taxi network"));
		return Landing;
	}
	const double StartSeconds = FPlatformTime::Seconds();

	// To the node of its stand where the main gear parks, nose first
	const FTransform Park = Parking->GetParkingTransform();
	FTaxiPlanRequest Request;
	Request.OwnStand = Stand.GetTagName();
	Request.WingspanM = Type ? Type->WingspanM : 0.f;
	{
		FString Ref;
		Stand.ToString().Split(TEXT("."), nullptr, &Ref, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		Request.WayIn = ATCTaxiRules::WayInTo(Ref, Request.WingspanM);
	}
	int32 Goal = INDEX_NONE;
	FString GoalWhy;
	if (!FindStandGoalNode(Graph, Park, Request.OwnStand, Goal, Request.GoalHeading, GoalWhy))
	{
		Why(GoalWhy);
		return Landing;
	}
	Request.GoalNodes = { Goal };

	// The exits it can make: at least 450 m of rollout from the touchdown to where it turns off. Exits within 60 m of each
	// other are one choice (both sides of the runway, two curves onto one line): the one that leads nearer its stand first
	const float Touchdown = ATCTaxiPlanner::TouchdownFromEnd(*Graph, End, TouchdownFromEndM * ATCUnits::MetersToCm);
	TArray<FTaxiRunwayExit> Exits = ATCTaxiPlanner::RunwayExits(*Graph, End);
	Exits.RemoveAll([Touchdown](const FTaxiRunwayExit& Exit) { return Exit.TurnOffCm < Touchdown + 45000.f; });
	TArray<TArray<FTaxiRunwayExit>> Choices;
	for (const FTaxiRunwayExit& Exit : Exits)
	{
		if (Choices.Num() == 0 || Exit.VacatedCm > Choices.Last()[0].VacatedCm + 6000.f)
		{
			Choices.AddDefaulted();
		}
		Choices.Last().Add(Exit);
	}
	for (TArray<FTaxiRunwayExit>& Choice : Choices)
	{
		auto Away = [Graph, &Park](const FTaxiRunwayExit& Exit) { return FVector::Dist2D(Graph->Nodes[Graph->ToNode(Exit.Edge, Exit.bReverse)].Location, Park.GetLocation()); };
		Choice.Sort([&Away](const FTaxiRunwayExit& A, const FTaxiRunwayExit& B) { return Away(A) < Away(B); });
	}
	int32 Plans = 0;
	double SearchSeconds = 0.0;
	auto PlanChoice = [&](int32 Index) -> ATaxiRoute*
	{
		for (const FTaxiRunwayExit& Exit : Choices[Index])
		{
			++Plans;
			const double SearchStart = FPlatformTime::Seconds();
			const FTaxiPlan Plan = ATCTaxiPlanner::PlanArrival(*Graph, Request, End, Exit);
			SearchSeconds += FPlatformTime::Seconds() - SearchStart;
			FTaxiRouteSpec Spec;
			Spec.Tag = RouteTag;
			Spec.Type = Type;
			Spec.TouchdownFromEndCm = Touchdown;
			Spec.To = Park.GetLocation();
			Spec.ToHeading = FVector2D(Park.GetRotation().GetForwardVector());
			if (ATaxiRoute* Route = Plan.IsValid() ? ATCTaxiPlanner::SpawnLandingRoute(GetWorld(), *Graph, Plan, End, Spec) : nullptr)
			{
				return Route;
			}
		}
		return nullptr;
	};

	// Its own exit: as the fixed routes were made (ATC.SetupEHAM, user 18-11-2026), the runway vacated about 57 % down it by a
	// narrow-body, 70 % by a wide-body, within 52 (62) to 78 %; the nearest of those first, then the nearest of the others
	const double Length = FVector::Dist2D(Runway->A, Runway->B);
	const bool bWide = Type && Type->AerodromeCode >= EAerodromeCode::E && !bEarlyExit;
	const double Best = (bWide ? 0.70 : 0.575) * Length;
	const double From = (bWide ? 0.62 : 0.52) * Length;
	const double To = Length < 250000.0 ? Length + 15000.0 : FMath::Min(0.78 * Length, Length - 30000.0);
	TArray<int32> Order;
	for (int32 Index = 0; Index < Choices.Num(); ++Index)
	{
		Order.Add(Index);
	}
	auto Score = [&](int32 Index)
	{
		const double Vacated = Choices[Index][0].VacatedCm;
		return FMath::Abs(Vacated - Best) + (Vacated >= From && Vacated <= To ? 0.0 : 1e7);
	};
	// Phase 3 (B6): by its braking instead. Touchdown speed from its type (about 5 kt under the approach speed), braking for its
	// type (ATCRunwayOps::PlannedDecelMs2, an assumption) times the runway's grip, 2.5 s before the brakes work (their ramp-up); a
	// high-speed exit (angled: 120 m or more from the turn-off to clear of the runway) at the rollout's exit speed (30 kt), a
	// right-angle one at 15 kt. The first one it makes; a high-speed one up to 300 m further on before a right-angle one
	TMap<int32, double> BrakingScore;
	if (CVarBrakingExits.GetValueOnGameThread() != 0)
	{
		const float TouchdownKt = (Type && Type->ApproachSpeedKt > 0.f ? Type->ApproachSpeedKt : 140.f) - 5.f;
		const bool bHeavy = Type && Type->WakeCategory >= EWakeCategory::Heavy;
		const float Decel = ATCRunwayOps::PlannedDecelMs2(bHeavy) * BrakingFactor;
		for (int32 Index = 0; Index < Choices.Num(); ++Index)
		{
			const FTaxiRunwayExit& Exit = Choices[Index][0];
			const bool bRapid = Exit.VacatedCm - Exit.TurnOffCm >= 12000.f;
			const float Needed = ATCRunwayOps::StoppingDistanceCm(TouchdownKt, bRapid ? 30.f : 15.f, Decel, 2.5f);
			const double Spare = Exit.TurnOffCm - (Touchdown + Needed);
			BrakingScore.Add(Index, Spare >= 0.0 ? Exit.TurnOffCm + (bRapid ? 0.0 : 30000.0) : 1e8 - Spare);
		}
	}
	if (BrakingScore.Num() > 0)
	{
		Order.Sort([&BrakingScore](int32 A, int32 B) { return BrakingScore[A] < BrakingScore[B]; });
	}
	else
	{
		Order.Sort([&Score](int32 A, int32 B) { return Score(A) < Score(B); });
	}
	int32 Own = INDEX_NONE;
	for (const int32 Index : Order)
	{
		if (ATaxiRoute* Route = PlanChoice(Index))
		{
			Landing.Add(Route);
			Own = Index;
			break;
		}
	}
	if (Own == INDEX_NONE)
	{
		// None to its node: also onto its own lead-in line further on (B7: Y74)
		const TArray<int32> MoreGoals = LeadInGoals(Graph, Goal, Park);
		if (MoreGoals.Num() > 0)
		{
			Request.GoalNodes.Append(MoreGoals);
			for (const int32 Index : Order)
			{
				if (ATaxiRoute* Route = PlanChoice(Index))
				{
					Landing.Add(Route);
					Own = Index;
					++LeadInGoalsUsed;
					break;
				}
			}
		}
	}
	if (Own == INDEX_NONE)
	{
		Why(FString::Printf(TEXT("no way over the taxi network from any of the %d exits of %s to its stand"), Exits.Num(), *End.ToString()));
		return Landing;
	}
	// The others: the next one down the runway, the last one, an earlier one
	TArray<float> Vacated = { Choices[Own][0].VacatedCm };
	int32 Later = INDEX_NONE;
	for (int32 Index = Own + 1; Index < Choices.Num() && Later == INDEX_NONE; ++Index)
	{
		if (ATaxiRoute* Route = PlanChoice(Index))
		{
			Landing.Add(Route);
			Vacated.Add(Choices[Index][0].VacatedCm);
			Later = Index;
		}
	}
	for (int32 Index = Choices.Num() - 1; Index > FMath::Max(Own, Later); --Index)
	{
		if (ATaxiRoute* Route = PlanChoice(Index))
		{
			Landing.Add(Route);
			Vacated.Add(Choices[Index][0].VacatedCm);
			break;
		}
	}
	for (int32 Index = Own - 1; Index >= 0; --Index)
	{
		if (ATaxiRoute* Route = PlanChoice(Index))
		{
			Landing.Add(Route);
			Vacated.Add(Choices[Index][0].VacatedCm);
			break;
		}
	}
	FString Others;
	for (int32 Index = 1; Index < Vacated.Num(); ++Index)
	{
		Others += FString::Printf(TEXT("%s%.0f m"), Others.IsEmpty() ? TEXT("") : TEXT(", "), Vacated[Index] / 100.f);
	}
	Why(FString::Printf(TEXT("off %s %.0f m down it (%s, %.0f m to taxi), other exits at %s; %d plans in %.1f ms (%.1f ms searching)"), *End.ToString(), Vacated[0] / 100.f,
		bWide ? TEXT("wide-body") : TEXT("narrow-body"), Landing[0]->GetLength() / 100.f, Others.IsEmpty() ? TEXT("none") : *Others, Plans,
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0, SearchSeconds * 1000.0));
	return Landing;
}

void UTrafficSubsystem::UpdateWeatherOps()
{
	// Phase 3 (B11): the weather turned into what it means for the operation; the runways (ATrafficDirector), the landings
	// (braking, the landing gap) and taxiing read it. Called when the weather is copied in (every 2 s), never per frame
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	const ELvpPhase OldLvp = Lvp;
	const ERunwayCondition OldCondition = RunwayCondition;
	Lvp = ATCRunwayOps::LvpPhase(VisibilityM, CloudBaseFt, Settings);
	Visibility = ATCRunwayOps::VisibilityClass(VisibilityM, CloudBaseFt, Settings);
	RunwayCondition = ATCRunwayOps::Condition(bSnowing, SnowCover, Wetness, RainRate, Settings);
	bWetRunway = RunwayCondition != ERunwayCondition::Dry;
	BrakingFactor = ATCRunwayOps::BrakingFactor(RunwayCondition, Settings);
	WeatherLandingGapNM = ATCRunwayOps::LandingGapNM(Lvp, RunwayCondition, Settings);
	WeatherTaxiCapKt = ATCRunwayOps::TaxiCapKt(Lvp, Settings);
	if (Lvp != OldLvp || RunwayCondition != OldCondition)
	{
		UE_LOG(LogATC, Display, TEXT("Weather operations: %s, visibility %.0f m (%s), cloud base %.0f ft, runways %s: braking x%.2f, landing gap at least %s, taxi %s"),
			ATCRunwayOps::Name(Lvp), VisibilityM, ATCRunwayOps::Name(Visibility), CloudBaseFt, ATCRunwayOps::Name(RunwayCondition), BrakingFactor,
			WeatherLandingGapNM > 0.f ? *FString::Printf(TEXT("%.0f NM"), WeatherLandingGapNM) : TEXT("normal"),
			WeatherTaxiCapKt > 0.f ? *FString::Printf(TEXT("at most %.0f kt"), WeatherTaxiCapKt) : TEXT("normal"));
	}
}
