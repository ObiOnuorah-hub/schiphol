#include "GeneralAviationSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftSpawnSubsystem.h"
#include "AircraftTypeData.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCUnits.h"
#include "GroundServiceSubsystem.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace GeneralAviation
{
	TAutoConsoleVariable<float> CVarMinutes(TEXT("atc.GAMinutes"), 6.f,
		TEXT("General aviation at Schiphol-Oost: about this many minutes between two departures, and between two arrivals (0: none, only ATC.GA)"));
	TAutoConsoleVariable<float> CVarParkedShare(TEXT("atc.GAParkedShare"), 0.65f, TEXT("Share of the GA stands with an aircraft at the start"));
	TAutoConsoleVariable<int32> CVarMaxMoving(TEXT("atc.GAMaxMoving"), 3, TEXT("At most this many GA aircraft under way at once (arrivals and departures); ATC.GA does not count it"));

	/** The K stands of the GA apron (OSM parking positions), the nose away from the taxi line it is entered from (the satellite picture:
	 *  K11-K16 small props along the grass, from KB; K20-K28 from KB; K35-K38 from KA). Max span: the stand spacing less 3 m. */
	struct FPlaceDef
	{
		const TCHAR* Name;
		double Lat, Lon;
		float BearingDeg;
		float MaxSpanM;
		bool bSmallOnly;
	};
	const FPlaceDef PlaceDefs[] = {
		{ TEXT("K11"), 52.310993, 4.802952, 311.f, 25.f, true }, { TEXT("K12"), 52.311190, 4.803238, 311.f, 25.f, true },
		{ TEXT("K13"), 52.311397, 4.803530, 311.f, 25.f, true }, { TEXT("K14"), 52.311592, 4.803819, 311.f, 25.f, true },
		{ TEXT("K15"), 52.311800, 4.804112, 311.f, 25.f, true }, { TEXT("K16"), 52.312004, 4.804401, 311.f, 25.f, true },
		{ TEXT("K20"), 52.310541, 4.803931, 131.f, 20.3f, false }, { TEXT("K21"), 52.310698, 4.804158, 131.f, 20.3f, false },
		{ TEXT("K22"), 52.310855, 4.804381, 131.f, 20.3f, false }, { TEXT("K23"), 52.311012, 4.804617, 131.f, 20.3f, false },
		{ TEXT("K24"), 52.311172, 4.804839, 131.f, 20.3f, false }, { TEXT("K25"), 52.311330, 4.805061, 131.f, 20.3f, false },
		{ TEXT("K26"), 52.311487, 4.805287, 131.f, 20.3f, false }, { TEXT("K27"), 52.311645, 4.805516, 131.f, 20.3f, false },
		{ TEXT("K28"), 52.311804, 4.805742, 131.f, 20.3f, false },
		{ TEXT("K35"), 52.310275, 4.804778, 311.f, 40.f, false }, { TEXT("K36"), 52.310600, 4.805341, 311.f, 40.f, false },
		{ TEXT("K37"), 52.310974, 4.805771, 311.f, 40.f, false }, { TEXT("K38"), 52.311309, 4.806312, 311.f, 40.f, false },
	};
	const TCHAR* SmallProps[] = { TEXT("SR22"), TEXT("P28A"), TEXT("DA42"), TEXT("P06T") };
	const TCHAR* Bigger[] = { TEXT("TBM9"), TEXT("C208"), TEXT("PC12"), TEXT("B350"), TEXT("PC24"), TEXT("FA50"), TEXT("C750") };
	/** A model of ATC.ParkAtHangars this close to a stand is hidden (cm). */
	constexpr double HideWithinCm = 3000.0;
}

bool UGeneralAviationSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UGeneralAviationSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	UTrafficSubsystem* Traffic = InWorld.GetSubsystem<UTrafficSubsystem>();
	if (!Traffic || !MakePlaces())
	{
		return;
	}
	auto Tag = [](const TCHAR* Name) { return FGameplayTag::RequestGameplayTag(FName(Name), false); };
	Rwy22Tag = Tag(TEXT("Route.EHAM.GA.Rwy22"));
	Rwy04Tag = Tag(TEXT("Route.EHAM.GA.Rwy04"));
	PushTag = Tag(TEXT("Route.EHAM.GA.Pushback"));
	Traffic->OnAircraftEvent.AddDynamic(this, &UGeneralAviationSubsystem::HandleAircraftEvent);
	FTimerHandle Handle;
	InWorld.GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]() { FillAtStart(); }), 3.f, false);
	InWorld.GetTimerManager().SetTimer(ScheduleTimer, FTimerDelegate::CreateWeakLambda(this, [this]() { Schedule(); }), 15.f, true);
}

void UGeneralAviationSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(ScheduleTimer);
	}
	Super::Deinitialize();
}

EGAClass UGeneralAviationSubsystem::ClassOf(FName ICAO)
{
	const FString Code = ICAO.ToString();
	for (const TCHAR* Small : GeneralAviation::SmallProps)
	{
		if (Code == Small)
		{
			return EGAClass::SmallProp;
		}
	}
	if (Code == TEXT("TBM9") || Code == TEXT("C208") || Code == TEXT("PC12") || Code == TEXT("B350"))
	{
		return EGAClass::Turboprop;
	}
	if (Code == TEXT("PC24") || Code == TEXT("FA50") || Code == TEXT("C750"))
	{
		return EGAClass::BusinessJet;
	}
	return EGAClass::None;
}

float UGeneralAviationSubsystem::RequiredRunwayM(const UAircraftTypeData* Type, bool bLanding)
{
	if (!Type)
	{
		return 0.f;
	}
	if (!bLanding)
	{
		// Its longest roll to Vr, about 6 s more to lift off (rotation; measured live: an SR22 with Vr after 450 m off at 667 m) and
		// 15 % to spare (the climb to 35 ft)
		return (Type->Handling.TakeoffRollM.Y + 6.f * Type->Handling.RotateSpeedKt.Y * 0.514444f) * 1.15f;
	}
	// The landing distance of its kind at its approach speed (factored, as the flight manuals give it): an SR22 about 550 m,
	// a King Air 1050 m, a Citation X 1375 m
	const float Kt = Type->ApproachSpeedKt > 0.f ? Type->ApproachSpeedKt : 100.f;
	switch (ClassOf(Type->ICAOType))
	{
	case EGAClass::SmallProp:
		return 450.f + FMath::Max(Kt - 70.f, 0.f) * 10.f;
	case EGAClass::Turboprop:
		return 750.f + FMath::Max(Kt - 85.f, 0.f) * 15.f;
	case EGAClass::BusinessJet:
		return 1000.f + FMath::Max(Kt - 115.f, 0.f) * 25.f;
	default:
		return 1800.f;
	}
}

FName UGeneralAviationSubsystem::PickRunway(const UAircraftTypeData* Type, bool bLanding, float WindFromDeg, float OostbaanM, FString* OutWhy)
{
	auto Why = [OutWhy](const FString& What) { if (OutWhy) { *OutWhy = What; } };
	const EGAClass Kind = Type ? ClassOf(Type->ICAOType) : EGAClass::None;
	if (Kind == EGAClass::None)
	{
		Why(TEXT("not a general aviation type"));
		return NAME_None;
	}
	// Into the wind: the Oostbaan lies 041/221 (true)
	const bool b22 = FMath::Cos(FMath::DegreesToRadians(WindFromDeg - 221.f)) >= 0.f;
	const FName End = b22 ? FName(TEXT("22")) : FName(TEXT("04"));
	const float Needed = RequiredRunwayM(Type, bLanding);
	if (Needed > OostbaanM)
	{
		Why(FString::Printf(TEXT("the Oostbaan is too short for a %s %s (needs %.0f m, has %.0f m)%s"), *Type->ICAOType.ToString(), bLanding ? TEXT("landing") : TEXT("takeoff"),
			Needed, OostbaanM, Kind == EGAClass::SmallProp ? TEXT("; a small prop only uses the Oostbaan") : TEXT("")));
		return NAME_None;
	}
	Why(FString::Printf(TEXT("Oostbaan %s into the wind from %.0f (needs %.0f m of %.0f m)"), *End.ToString(), WindFromDeg, Needed, OostbaanM));
	return End;
}

bool UGeneralAviationSubsystem::Fits(const FPlace& Place, const UAircraftTypeData* Type)
{
	const EGAClass Kind = Type ? ClassOf(Type->ICAOType) : EGAClass::None;
	return Kind != EGAClass::None && (!Place.bSmallOnly || Kind == EGAClass::SmallProp) && Type->WingspanM <= Place.MaxSpanM;
}

bool UGeneralAviationSubsystem::MakePlaces()
{
	UWorld* World = GetWorld();
	const UAirportData* Airport = World ? UAirportData::FindForWorld(World) : nullptr;
	bSchiphol = Airport && Airport->ICAO == FName(TEXT("EHAM"));
	Places.Reset();
	if (!bSchiphol)
	{
		return false;
	}
	// The ground under each stand: the highest static thing that is not a parked model
	FCollisionQueryParams Query(TEXT("GeneralAviation"), true);
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		if (It->ActorHasTag(FName(TEXT("Hangars.Parked"))))
		{
			Query.AddIgnoredActor(*It);
		}
	}
	Places = PlacesAt(*Airport);
	for (FPlace& Place : Places)
	{
		FHitResult Hit;
		if (World->LineTraceSingleByObjectType(Hit, Place.Gear + FVector(0.0, 0.0, 10000.0), Place.Gear - FVector(0.0, 0.0, 10000.0), FCollisionObjectQueryParams(ECC_WorldStatic), Query))
		{
			Place.Gear.Z = Hit.ImpactPoint.Z;
		}
	}
	return true;
}

TArray<UGeneralAviationSubsystem::FPlace> UGeneralAviationSubsystem::PlacesAt(const UAirportData& Airport)
{
	TArray<FPlace> Out;
	for (const GeneralAviation::FPlaceDef& Def : GeneralAviation::PlaceDefs)
	{
		FPlace& Place = Out.AddDefaulted_GetRef();
		Place.Name = Def.Name;
		Place.Gear = Airport.GeoToMap(Def.Lat, Def.Lon);
		Place.Yaw = FRotator::NormalizeAxis(Airport.NorthOffsetDeg + Def.BearingDeg);
		Place.MaxSpanM = Def.MaxSpanM;
		Place.bSmallOnly = Def.bSmallOnly;
	}
	return Out;
}

ATrafficDirector* UGeneralAviationSubsystem::FindDirector() const
{
	for (TActorIterator<ATrafficDirector> It(GetWorld()); It; ++It)
	{
		return *It;
	}
	return nullptr;
}

UAircraftTypeData* UGeneralAviationSubsystem::LoadType(const FString& ICAO) const
{
	const FString Code = ICAO.ToUpper();
	return LoadObject<UAircraftTypeData>(nullptr, *FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), *Code, *Code, *Code), nullptr, LOAD_NoWarn | LOAD_Quiet);
}

FName UGeneralAviationSubsystem::FreeRegistration(const UAircraftTypeData* Type)
{
	if (!Type)
	{
		return NAME_None;
	}
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UAircraftSpawnSubsystem* Spawner = GetWorld()->GetSubsystem<UAircraftSpawnSubsystem>();
	TArray<FName> Free;
	for (const FAircraftLivery& Livery : Type->Liveries)
	{
		const FName Registration(*Livery.Airline);
		if (!Livery.Airline.IsEmpty() && !FlightOf(Registration) && PlaceOf(Registration) == INDEX_NONE && (!Traffic || !Traffic->FindAircraft(Registration))
			&& (!Spawner || !Spawner->IsCallsignInUse(Registration)))
		{
			Free.Add(Registration);
		}
	}
	return Free.Num() > 0 ? Free[Random.RandHelper(Free.Num())] : NAME_None;
}

UAircraftTypeData* UGeneralAviationSubsystem::PickType(const FPlace& Place)
{
	TArray<UAircraftTypeData*> Candidates;
	auto Consider = [this, &Place, &Candidates](const TCHAR* ICAO)
	{
		UAircraftTypeData* Type = LoadType(ICAO);
		if (Type && Fits(Place, Type) && !FreeRegistration(Type).IsNone())
		{
			Candidates.Add(Type);
		}
	};
	if (Place.bSmallOnly)
	{
		for (const TCHAR* ICAO : GeneralAviation::SmallProps)
		{
			Consider(ICAO);
		}
	}
	else
	{
		for (const TCHAR* ICAO : GeneralAviation::Bigger)
		{
			Consider(ICAO);
		}
	}
	return Candidates.Num() > 0 ? Candidates[Random.RandHelper(Candidates.Num())] : nullptr;
}

UGeneralAviationSubsystem::FFlight* UGeneralAviationSubsystem::FlightOf(FName Callsign)
{
	return Callsign.IsNone() ? nullptr : Flights.FindByPredicate([Callsign](const FFlight& Flight) { return Flight.Callsign == Callsign; });
}

int32 UGeneralAviationSubsystem::PlaceOf(FName Callsign) const
{
	return Callsign.IsNone() ? INDEX_NONE : Places.IndexOfByPredicate([Callsign](const FPlace& Place) { return Place.Callsign == Callsign; });
}

float UGeneralAviationSubsystem::OostbaanLengthM() const
{
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FTaxiGraphRunway* Runway = Graph ? ATCTaxiPlanner::FindRunwayEnd(*Graph, FName(TEXT("22"))) : nullptr;
	return Runway ? float(FVector::Dist2D(Runway->A, Runway->B) / 100.0) : 2014.f;
}

FName UGeneralAviationSubsystem::RunwayFor(const UAircraftTypeData* Type, bool bLanding, FString* OutWhy) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	return PickRunway(Type, bLanding, Traffic ? Traffic->WindFromDeg : 240.f, OostbaanLengthM(), OutWhy);
}

void UGeneralAviationSubsystem::Say(FName Callsign, bool bPilot, const FString& Text)
{
	URadioSubsystem* Radio = GetWorld()->GetSubsystem<URadioSubsystem>();
	if (!Radio)
	{
		return;
	}
	FString Spoken;
	const TArray<FName> Tokens = Radio->SpellCallsign(Callsign, Spoken);
	Radio->Say(bPilot, Tokens, Text.Replace(TEXT("{cs}"), *Spoken));
}

AATCAircraft* UGeneralAviationSubsystem::SpawnParked(int32 PlaceIndex, UAircraftTypeData* Type, FName Callsign)
{
	ATrafficDirector* Director = FindDirector();
	if (!Places.IsValidIndex(PlaceIndex) || !Type || Callsign.IsNone())
	{
		return nullptr;
	}
	FPlace& Place = Places[PlaceIndex];
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.bDeferConstruction = true;
	const TSubclassOf<AATCAircraft> Class = Director ? Director->GetAircraftClass() : nullptr;
	AATCAircraft* Aircraft = GetWorld()->SpawnActor<AATCAircraft>(Class ? Class.Get() : AATCAircraft::StaticClass(), Place.Transform(), Params);
	if (!Aircraft)
	{
		return nullptr;
	}
	Aircraft->AircraftType = Type;
	Aircraft->Identity->Callsign = Callsign;
	Aircraft->Identity->bRemoveAtRouteEnd = false;
	Aircraft->FinishSpawning(Place.Transform());
	Place.Callsign = Callsign;
	Place.Aircraft = Aircraft;
	return Aircraft;
}

void UGeneralAviationSubsystem::FillAtStart()
{
	UWorld* World = GetWorld();
	// The models of ATC.ParkAtHangars on and round the stands: live aircraft come there now. The others stay (the GA terminal apron)
	int32 Kept = 0;
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
	{
		const UStaticMesh* Mesh = It->GetStaticMeshComponent() ? It->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
		if (!It->ActorHasTag(FName(TEXT("Hangars.Parked"))) || !Mesh || !Mesh->GetPathName().Contains(TEXT("/Airports/GA/")))
		{
			continue;
		}
		const FVector Here = It->GetActorLocation();
		if (Places.ContainsByPredicate([&Here](const FPlace& Place) { return FVector::Dist2D(Place.Gear, Here) < GeneralAviation::HideWithinCm; }))
		{
			It->SetActorHiddenInGame(true);
			It->SetActorEnableCollision(false);
			Hidden.Add(*It);
		}
		else
		{
			++Kept;
		}
	}
	// About two of three stands with an aircraft, parked some time ago (the first ones may leave soon)
	const double Now = World->GetTimeSeconds();
	const float Share = GeneralAviation::CVarParkedShare.GetValueOnGameThread();
	int32 Parked = 0;
	for (int32 Index = 0; Index < Places.Num(); ++Index)
	{
		if (Random.FRand() >= Share)
		{
			continue;
		}
		UAircraftTypeData* Type = PickType(Places[Index]);
		const FName Callsign = FreeRegistration(Type);
		if (AATCAircraft* Aircraft = SpawnParked(Index, Type, Callsign))
		{
			FFlight& Flight = Flights.AddDefaulted_GetRef();
			Flight.Callsign = Callsign;
			Flight.Aircraft = Aircraft;
			Flight.Type = Type->ICAOType.ToString();
			Flight.Place = Index;
			Flight.State = TEXT("Parked");
			Flight.Since = Now - Random.FRandRange(0.f, 1800.f);
			++Parked;
		}
	}
	const float Minutes = GeneralAviation::CVarMinutes.GetValueOnGameThread();
	NextDeparture = Now + Random.FRandRange(60.f, 120.f);
	NextArrival = Now + Random.FRandRange(30.f, 90.f);
	UE_LOG(LogATC, Display, TEXT("General aviation: %d stands at Schiphol-Oost, %d with an aircraft; %d models of the map hidden there, %d stay; Oostbaan %.0f m; a departure and an arrival every %.0f min or so"),
		Places.Num(), Parked, Hidden.Num(), Kept, OostbaanLengthM(), Minutes);
}

void UGeneralAviationSubsystem::Schedule()
{
	const float Minutes = GeneralAviation::CVarMinutes.GetValueOnGameThread();
	const double Now = GetWorld()->GetTimeSeconds();
	if (Minutes <= 0.f || Places.Num() == 0)
	{
		return;
	}
	int32 Moving = 0;
	for (const FFlight& Flight : Flights)
	{
		Moving += Flight.State != TEXT("Parked") ? 1 : 0;
	}
	const bool bRoom = Moving < GeneralAviation::CVarMaxMoving.GetValueOnGameThread();
	if (Now >= NextDeparture)
	{
		FString Why;
		if (bRoom && !DepartNow(TEXT("any"), &Why))
		{
			UE_LOG(LogATC, Log, TEXT("General aviation: no departure now: %s"), *Why);
		}
		NextDeparture = Now + Minutes * 60.f * Random.FRandRange(0.6f, 1.4f);
	}
	if (Now >= NextArrival)
	{
		FString Why;
		if (bRoom && !ArriveNow(TEXT("any"), TEXT("any"), &Why))
		{
			UE_LOG(LogATC, Log, TEXT("General aviation: no arrival now: %s"), *Why);
		}
		NextArrival = Now + Minutes * 60.f * Random.FRandRange(0.6f, 1.4f);
	}
}

bool UGeneralAviationSubsystem::DepartNow(const FString& Who, FString* OutWhy)
{
	auto Fail = [OutWhy](const FString& Why) { if (OutWhy) { *OutWhy = Why; } return false; };
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bAny = Who.IsEmpty() || Who.Equals(TEXT("any"), ESearchCase::IgnoreCase);
	TArray<int32> Candidates;
	for (int32 Index = 0; Index < Flights.Num(); ++Index)
	{
		const FFlight& Flight = Flights[Index];
		if (Flight.State != TEXT("Parked") || !Flight.Aircraft.IsValid() || !Places.IsValidIndex(Flight.Place))
		{
			continue;
		}
		const bool bMatch = bAny ? Now - Flight.Since > 180.0
			: Flight.Callsign.ToString().Equals(Who, ESearchCase::IgnoreCase) || Places[Flight.Place].Name.Equals(Who, ESearchCase::IgnoreCase)
			|| Flight.Type.Equals(Who, ESearchCase::IgnoreCase);
		if (bMatch)
		{
			Candidates.Add(Index);
		}
	}
	if (Candidates.Num() == 0)
	{
		return Fail(FString::Printf(TEXT("no parked GA aircraft %s"), bAny ? TEXT("that has stood 3 minutes") : *FString::Printf(TEXT("for \"%s\""), *Who)));
	}
	FFlight& Flight = Flights[Candidates[Random.RandHelper(Candidates.Num())]];
	AATCAircraft* Aircraft = Flight.Aircraft.Get();
	FString RunwayWhy;
	const FName End = RunwayFor(Aircraft->AircraftType, false, &RunwayWhy);
	if (End.IsNone())
	{
		Flight.Note = RunwayWhy;
		return Fail(FString::Printf(TEXT("%s stays parked: %s"), *Flight.Callsign.ToString(), *RunwayWhy));
	}
	// Startup first (the engines a minute or so), then the tug
	Flight.State = TEXT("Starting");
	Flight.Runway = End.ToString();
	Flight.Since = Now;
	Flight.Note = RunwayWhy;
	const FString TypeName = Aircraft->AircraftType->DisplayName.ToString();
	const FString& Stand = Places[Flight.Place].Name;
	Say(Flight.Callsign, true, FString::Printf(TEXT("Schiphol Ground, {cs}, %s at stand %s, request start-up."), *TypeName, *Stand));
	Say(Flight.Callsign, false, FString::Printf(TEXT("{cs}, start-up approved, runway %s."), *End.ToString()));
	const FName Callsign = Flight.Callsign;
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Push(Callsign); }), Random.FRandRange(40.f, 80.f), false);
	const FString Text = FString::Printf(TEXT("%s (%s) on %s starts up for runway %s: %s"), *Callsign.ToString(), *Flight.Type, *Stand, *End.ToString(), *RunwayWhy);
	UE_LOG(LogATC, Display, TEXT("General aviation: %s"), *Text);
	if (OutWhy)
	{
		*OutWhy = Text;
	}
	return true;
}

void UGeneralAviationSubsystem::Push(FName Callsign)
{
	FFlight* Flight = FlightOf(Callsign);
	AATCAircraft* Aircraft = Flight ? Flight->Aircraft.Get() : nullptr;
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Flight || !Aircraft || !Traffic || Flight->State != TEXT("Starting") || !Places.IsValidIndex(Flight->Place))
	{
		return;
	}
	const UAircraftTypeData* Type = Aircraft->AircraftType;
	const FName End(*Flight->Runway);
	const FGameplayTag Tag = End == FName(TEXT("04")) ? Rwy04Tag : Rwy22Tag;
	FString Why;
	const FTransform Here(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation());
	FPlannedDeparture Plan = Traffic->PlanDepartureFromPlace(Here, End, Tag, PushTag, Type, &Why);
	// No way to the threshold (the network has none to the south-west end of the Oostbaan, for 04): from an entry further on,
	// when the runway left from there is long enough for this type (an intersection departure, as small aircraft do)
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	FVector2D TakeoffWay(1.0, 0.0);
	const FTaxiGraphRunway* Runway = Graph && !Plan.Taxi ? ATCTaxiPlanner::FindRunwayEnd(*Graph, End, &TakeoffWay) : nullptr;
	if (Runway)
	{
		const FVector Threshold = Runway->EndA == End ? Runway->A : Runway->B;
		const float RunwayCm = FVector::Dist2D(Runway->A, Runway->B);
		const float NeededCm = RequiredRunwayM(Type, false) * 100.f;
		TArray<float> Tried;
		FString Shortest;
		for (const FTaxiRunwayExit& Entry : ATCTaxiPlanner::RunwayExits(*Graph, End, -1.0))
		{
			// An exit of this end that points back: driven the other way it joins the centre line going the takeoff way
			const FVector At = Graph->Nodes[Graph->FromNode(Entry.Edge, Entry.bReverse)].Location;
			const float AlongCm = float(FVector2D::DotProduct(FVector2D(At - Threshold), TakeoffWay));
			if (FVector2D::DotProduct(Graph->StartTangent(Entry.Edge, Entry.bReverse), TakeoffWay) > -0.5 || Tried.ContainsByPredicate([AlongCm](float Each) { return FMath::Abs(Each - AlongCm) < 5000.f; }))
			{
				continue;
			}
			Tried.Add(AlongCm);
			if (RunwayCm - AlongCm < NeededCm)
			{
				Shortest = FString::Printf(TEXT("from the entry %.0f m down only %.0f m of runway is left, it needs %.0f m"), AlongCm / 100.f, (RunwayCm - AlongCm) / 100.f, NeededCm / 100.f);
				continue;
			}
			FString IntersectionWhy;
			Plan = Traffic->PlanDepartureFromPlace(Here, End, Tag, PushTag, Type, &IntersectionWhy, At);
			if (Plan.Taxi && Plan.Push)
			{
				Why = FString::Printf(TEXT("%s, from the intersection %.0f m down (%.0f m of runway left)"), *IntersectionWhy, AlongCm / 100.f, (RunwayCm - AlongCm) / 100.f);
				break;
			}
		}
		if (!Plan.Taxi && !Shortest.IsEmpty())
		{
			Why += TEXT("; ") + Shortest;
		}
	}
	auto Drop = [&Plan]()
	{
		if (Plan.Taxi)
		{
			Plan.Taxi->Destroy();
		}
		if (Plan.Push && Plan.bOwnPush)
		{
			Plan.Push->Destroy();
		}
	};
	if (!Plan.Taxi || !Plan.Push)
	{
		Drop();
		Flight->State = TEXT("Parked");
		Flight->Note = Why;
		UE_LOG(LogATC, Warning, TEXT("General aviation: %s stays on %s: %s"), *Callsign.ToString(), *Places[Flight->Place].Name, *Why);
		return;
	}
	// Nobody in the way of the pushback and the first 300 m (else again in half a minute): its wing tips 3 m clear of every other
	// one's fuselage (tail to nose) and wings (across at its main gear). Not the span all along the other: a tail is narrow
	FVector OwnTail, OwnNose;
	float OwnHalfSpan = 0.f;
	Aircraft->GetFootprint(OwnTail, OwnNose, OwnHalfSpan);
	TArray<FVector> Way;
	TArray<FString> WayAt;
	for (float Distance = 0.f; Distance <= Plan.Push->GetLength(); Distance += 300.f)
	{
		Way.Add(Plan.Push->GetLocationAt(Distance));
		WayAt.Add(FString::Printf(TEXT("%.0f m into the pushback"), Distance / 100.f));
	}
	for (float Distance = 0.f; Distance <= FMath::Min(Plan.Taxi->GetLength(), 30000.f); Distance += 400.f)
	{
		Way.Add(Plan.Taxi->GetLocationAt(Distance));
		WayAt.Add(FString::Printf(TEXT("%.0f m into the taxi route"), Distance / 100.f));
	}
	FName InTheWay;
	FString Where;
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
		if (!Other || Other == Aircraft || FVector::DistSquared2D(Other->GetActorLocation(), Aircraft->GetActorLocation()) > FMath::Square(80000.0) || Other->IsLanding() || Other->IsTakingOff())
		{
			continue;
		}
		FVector Tail, Nose;
		float HalfSpan = 0.f;
		Other->GetFootprint(Tail, Nose, HalfSpan);
		const FVector Flat(1, 1, 0);
		const FVector Gear = Other->GetActorLocation() * Flat;
		const FVector Across = FVector::CrossProduct(Other->GetActorForwardVector() * Flat, FVector::UpVector).GetSafeNormal() * HalfSpan;
		const float Needed = OwnHalfSpan + 300.f;
		for (int32 Index = 0; Index < Way.Num(); ++Index)
		{
			const FVector Point = Way[Index] * Flat;
			const float Gap = FMath::Min(FMath::PointDistToSegment(Point, Tail * Flat, Nose * Flat), FMath::PointDistToSegment(Point, Gear - Across, Gear + Across));
			if (Gap < Needed)
			{
				InTheWay = Other->Identity->Callsign;
				Where = FString::Printf(TEXT("%.1f m from its fuselage or wings %s, %.1f m needed"), Gap / 100.f, *WayAt[Index], Needed / 100.f);
				break;
			}
		}
		if (!InTheWay.IsNone())
		{
			break;
		}
	}
	if (!InTheWay.IsNone())
	{
		Drop();
		Flight->Note = FString::Printf(TEXT("pushback waits, %s is in the way (%s)"), *InTheWay.ToString(), *Where);
		UE_LOG(LogATC, Display, TEXT("General aviation: %s: %s"), *Callsign.ToString(), *Flight->Note);
		FTimerHandle Handle;
		GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Push(Callsign); }), 30.f, false);
		return;
	}
	Aircraft->Identity->AssignedTaxiRoute = Plan.Taxi->RouteTag;
	Aircraft->Identity->bRemoveAtRouteEnd = true;
	Aircraft->Identity->RemoveDelaySeconds = Random.FRandRange(8.f, 20.f);
	Aircraft->Identity->bAutoTaxiAfterPushback = true;
	Aircraft->Identity->bPushbackNeedsApproval = false;
	Aircraft->Identity->bWaitForTakeoffClearance = false;
	Aircraft->TaxiController->SetTemporaryRoute(Plan.Taxi);
	Aircraft->PushbackController->SetPlannedPushback(Plan.Push, Plan.Face);
	UGroundServiceSubsystem* Ground = GetWorld()->GetSubsystem<UGroundServiceSubsystem>();
	const bool bTug = Ground && Ground->BringHangarTug(Aircraft);
	FPushbackRequest Request;
	Request.TaxiRouteAfter = Plan.Taxi;
	Request.bAutoTaxi = true;
	Request.bRequiresApproval = false;
	Request.bTow = false;
	if (!Aircraft->PushbackController->RequestPushback(Request, nullptr))
	{
		Drop();
		Flight->State = TEXT("Parked");
		Flight->Note = TEXT("the pushback was refused");
		UE_LOG(LogATC, Warning, TEXT("General aviation: %s: the pushback was refused"), *Callsign.ToString());
		return;
	}
	Flight->State = TEXT("Pushing");
	Flight->Since = GetWorld()->GetTimeSeconds();
	Flight->Note = Why;
	UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) leaves %s: %s, %s"), *Callsign.ToString(), *Flight->Type, *Places[Flight->Place].Name, *Why,
		bTug ? TEXT("a small tug comes") : TEXT("no tug (no ground vehicles)"));
}

bool UGeneralAviationSubsystem::ArriveNow(const FString& What, const FString& Where, FString* OutWhy)
{
	auto Fail = [OutWhy](const FString& Why) { if (OutWhy) { *OutWhy = Why; } return false; };
	UWorld* World = GetWorld();
	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	UAircraftSpawnSubsystem* Spawner = World->GetSubsystem<UAircraftSpawnSubsystem>();
	if (!Traffic || !Spawner || Places.Num() == 0)
	{
		return Fail(TEXT("no traffic here"));
	}
	const bool bAnyType = What.IsEmpty() || What.Equals(TEXT("any"), ESearchCase::IgnoreCase);
	const bool bAnyPlace = Where.IsEmpty() || Where.Equals(TEXT("any"), ESearchCase::IgnoreCase);
	UAircraftTypeData* Type = bAnyType ? nullptr : LoadType(What);
	if (!bAnyType && (!Type || ClassOf(Type->ICAOType) == EGAClass::None))
	{
		return Fail(FString::Printf(TEXT("%s is no general aviation type (SR22 P28A DA42 P06T TBM9 C208 PC12 B350 PC24 FA50 C750)"), *What));
	}
	// A free stand where it fits
	TArray<int32> Free;
	for (int32 Index = 0; Index < Places.Num(); ++Index)
	{
		const FPlace& Place = Places[Index];
		if (Place.Callsign.IsNone() && !Place.Aircraft.IsValid() && (bAnyPlace || Place.Name.Equals(Where, ESearchCase::IgnoreCase)) && (!Type || Fits(Place, Type)))
		{
			Free.Add(Index);
		}
	}
	if (Free.Num() == 0)
	{
		return Fail(bAnyPlace ? FString::Printf(TEXT("no free stand%s"), Type ? *FString::Printf(TEXT(" for a %s"), *Type->ICAOType.ToString()) : TEXT(""))
			: FString::Printf(TEXT("stand %s is taken, unknown or too small"), *Where));
	}
	if (Type && bAnyPlace)
	{
		const bool bSmall = ClassOf(Type->ICAOType) == EGAClass::SmallProp;
		TArray<int32> Own = Free.FilterByPredicate([this, bSmall](int32 Index) { return Places[Index].bSmallOnly == bSmall; });
		if (Own.Num() > 0)
		{
			Free = Own;
		}
	}
	const int32 PlaceIndex = Free[Random.RandHelper(Free.Num())];
	FPlace& Place = Places[PlaceIndex];
	Type = Type ? Type : PickType(Place);
	const FName Callsign = FreeRegistration(Type);
	if (!Type || Callsign.IsNone())
	{
		return Fail(FString::Printf(TEXT("no aircraft for %s (every registration flies)"), *Place.Name));
	}
	// The Oostbaan into the wind first. A turboprop or business jet that cannot stop before one of its exits (from 22 the last
	// one is 728 m down, then only crossings) lands where the airliners land and taxies over to Schiphol-Oost, as at the real
	// Schiphol; a small prop only ever uses the Oostbaan
	ATrafficDirector* Director = FindDirector();
	const EGAClass Kind = ClassOf(Type->ICAOType);
	FString RunwayWhy;
	TArray<FName> Ends;
	const FName Oostbaan = RunwayFor(Type, true, &RunwayWhy);
	if (!Oostbaan.IsNone())
	{
		Ends.Add(Oostbaan);
	}
	if (Kind != EGAClass::SmallProp && Director)
	{
		for (const FString& Main : { Director->GetArrivalRunway(), Director->GetSecondArrivalRunway() })
		{
			if (!Main.IsEmpty() && !Ends.Contains(FName(*Main)))
			{
				Ends.Add(FName(*Main));
			}
		}
	}
	if (Ends.Num() == 0)
	{
		return Fail(RunwayWhy);
	}
	// Each its own touchdown point and rollout (GA spec: not every aircraft at the same point, the small ones less runway)
	const float RolloutM = Kind == EGAClass::SmallProp ? 250.f : Kind == EGAClass::Turboprop ? 400.f : 550.f;
	TArray<ATaxiRoute*> Routes;
	FName End;
	FString Why, Tried;
	for (const FName& Each : Ends)
	{
		const bool bOostbaan = Each == FName(TEXT("22")) || Each == FName(TEXT("04"));
		const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(FName(*(TEXT("Route.EHAM.GA.Arr") + Each.ToString())), false);
		if (!Tag.IsValid())
		{
			continue;
		}
		const float TouchdownM = !bOostbaan ? Random.FRandRange(300.f, 420.f) : Kind == EGAClass::SmallProp ? Random.FRandRange(120.f, 220.f)
			: Kind == EGAClass::Turboprop ? Random.FRandRange(200.f, 300.f) : Random.FRandRange(280.f, 380.f);
		Routes = Traffic->PlanLandingToPlace(Tag, Type, Place.Transform(), Each, TouchdownM, RolloutM, &Why);
		if (Routes.Num() > 0)
		{
			End = Each;
			if (!bOostbaan)
			{
				RunwayWhy = FString::Printf(TEXT("runway %s of the airliners%s"), *Each.ToString(), Tried.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" (%s)"), *Tried));
			}
			break;
		}
		Tried += FString::Printf(TEXT("%s%s: %s"), Tried.IsEmpty() ? TEXT("") : TEXT("; "), *Each.ToString(), *Why);
	}
	if (Routes.Num() == 0)
	{
		return Fail(FString::Printf(TEXT("no landing route to %s: %s"), *Place.Name, *Tried));
	}
	FAircraftSpawnRequest Request;
	Request.Type = Type;
	Request.Callsign = Callsign;
	Request.AircraftClass = Director ? Director->GetAircraftClass() : nullptr;
	Request.Route = Routes[0];
	for (int32 Index = 1; Index < Routes.Num(); ++Index)
	{
		Request.OtherExitRoutes.Add(Routes[Index]);
	}
	Request.StartDistanceM = 0.f;
	Request.InitialSpeedKt = 30.f;
	Request.bLand = true;
	Request.bRemoveAtRouteEnd = false;
	if (Spawner->RequestSpawn(Request).IsNone())
	{
		for (ATaxiRoute* Route : Routes)
		{
			Route->Destroy();
		}
		return Fail(TEXT("the spawn manager refused it"));
	}
	Place.Callsign = Callsign;
	FFlight& Flight = Flights.AddDefaulted_GetRef();
	Flight.Callsign = Callsign;
	Flight.Type = Type->ICAOType.ToString();
	Flight.Place = PlaceIndex;
	Flight.State = TEXT("Arriving");
	Flight.Runway = End.ToString();
	Flight.bArrival = true;
	Flight.Since = World->GetTimeSeconds();
	Flight.Note = Why;
	const FString Text = FString::Printf(TEXT("%s (%s) arrives on %s to %s: %s; %s"), *Callsign.ToString(), *Flight.Type, *End.ToString(), *Place.Name, *RunwayWhy, *Why);
	UE_LOG(LogATC, Display, TEXT("General aviation: %s"), *Text);
	if (OutWhy)
	{
		*OutWhy = Text;
	}
	return true;
}

void UGeneralAviationSubsystem::HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	FFlight* Flight = FlightOf(Callsign);
	if (!Flight)
	{
		return;
	}
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
	const double Now = GetWorld()->GetTimeSeconds();
	FPlace* Place = Places.IsValidIndex(Flight->Place) ? &Places[Flight->Place] : nullptr;
	if (EventTag == TAG_ATC_Event_Traffic_Spawned && Aircraft)
	{
		Flight->Aircraft = Aircraft;
		if (Place)
		{
			Place->Aircraft = Aircraft;
		}
	}
	else if (EventTag == TAG_ATC_Event_Pushback_Completed && !Flight->bArrival)
	{
		// Off its stand and on its own: the stand is free for the next arrival
		Flight->State = TEXT("Taxiing");
		Flight->Since = Now;
		if (Place && Place->Callsign == Callsign)
		{
			Place->Callsign = NAME_None;
			Place->Aircraft = nullptr;
		}
		UE_LOG(LogATC, Display, TEXT("General aviation: %s pushed back, taxies to %s"), *Callsign.ToString(), *Flight->Runway);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Takeoff)
	{
		Flight->State = TEXT("Airborne");
		Flight->Since = Now;
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) takes off from %s"), *Callsign.ToString(), *Flight->Type, *Flight->Runway);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Landed)
	{
		Flight->State = TEXT("Landed");
		Flight->Since = Now;
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) landed on %s, taxies to %s"), *Callsign.ToString(), *Flight->Type, *Flight->Runway, Place ? *Place->Name : TEXT("?"));
	}
	else if (EventTag == TAG_ATC_Event_Taxi_Arrived && Flight->bArrival && Aircraft && Place)
	{
		// On its stand: engines off, parked until its departure
		const float Off = FVector::Dist2D(Aircraft->GetActorLocation(), Place->Gear) / 100.f;
		const float Turn = FMath::Abs(FRotator::NormalizeAxis(Aircraft->GetActorRotation().Yaw - Place->Yaw));
		Flight->State = TEXT("Parked");
		Flight->bArrival = false;
		Flight->Since = Now;
		Flight->Note = FString::Printf(TEXT("parked %.1f m from the stand point, nose %.0f deg off"), Off, Turn);
		Place->Aircraft = Aircraft;
		Aircraft->Identity->bRemoveAtRouteEnd = false;
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) on %s, %.1f m from the stand point, nose %.0f deg off"), *Callsign.ToString(), *Flight->Type, *Place->Name, Off, Turn);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed)
	{
		if (Place && Place->Callsign == Callsign)
		{
			Place->Callsign = NAME_None;
			Place->Aircraft = nullptr;
		}
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) gone (%s)"), *Callsign.ToString(), *Flight->Type, *Flight->State);
		Flights.RemoveAll([Callsign](const FFlight& Each) { return Each.Callsign == Callsign; });
	}
}

FString UGeneralAviationSubsystem::Describe() const
{
	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	int32 Taken = 0;
	for (const FPlace& Place : Places)
	{
		Taken += Place.Callsign.IsNone() ? 0 : 1;
	}
	FString Text = FString::Printf(TEXT("General aviation: %d stands (%d taken), %d flights, Oostbaan %.0f m; next departure in %.0f s, next arrival in %.0f s (atc.GAMinutes %.1f)"),
		Places.Num(), Taken, Flights.Num(), OostbaanLengthM(), FMath::Max(NextDeparture - Now, 0.0), FMath::Max(NextArrival - Now, 0.0), GeneralAviation::CVarMinutes.GetValueOnGameThread());
	for (const FPlace& Place : Places)
	{
		Text += FString::Printf(TEXT("\n  %s%s (max %.1f m): %s"), *Place.Name, Place.bSmallOnly ? TEXT(" small props") : TEXT(""), Place.MaxSpanM,
			Place.Callsign.IsNone() ? TEXT("free") : *Place.Callsign.ToString());
	}
	for (const FFlight& Flight : Flights)
	{
		const AATCAircraft* Aircraft = Flight.Aircraft.Get();
		Text += FString::Printf(TEXT("\n  %s %s %s%s, %s, %s, %.0f s: %s"), *Flight.Callsign.ToString(), *Flight.Type, Flight.bArrival ? TEXT("to ") : TEXT("from "),
			Places.IsValidIndex(Flight.Place) ? *Places[Flight.Place].Name : TEXT("?"), *Flight.State, Flight.Runway.IsEmpty() ? TEXT("-") : *Flight.Runway,
			Now - Flight.Since, *Flight.Note);
		if (Aircraft && Aircraft->Movement)
		{
			Text += FString::Printf(TEXT(" (%.0f kt)"), FMath::Abs(Aircraft->Movement->Speed) / ATCUnits::KnotsToCms);
		}
	}
	return Text;
}

namespace GeneralAviation
{
	void Command(const TArray<FString>& Args, UWorld* World)
	{
		UGeneralAviationSubsystem* GA = World ? World->GetSubsystem<UGeneralAviationSubsystem>() : nullptr;
		if (!GA)
		{
			return;
		}
		const FString Verb = Args.Num() > 0 ? Args[0].ToLower() : FString(TEXT("list"));
		FString Why;
		if (Verb == TEXT("depart"))
		{
			const bool bDone = GA->DepartNow(Args.Num() > 1 ? Args[1] : FString(TEXT("any")), &Why);
			UE_LOG(LogATC, Display, TEXT("ATC.GA depart: %s%s"), bDone ? TEXT("") : TEXT("not: "), *Why);
		}
		else if (Verb == TEXT("arrive"))
		{
			const bool bDone = GA->ArriveNow(Args.Num() > 1 ? Args[1] : FString(TEXT("any")), Args.Num() > 2 ? Args[2] : FString(TEXT("any")), &Why);
			UE_LOG(LogATC, Display, TEXT("ATC.GA arrive: %s%s"), bDone ? TEXT("") : TEXT("not: "), *Why);
		}
		else if (Verb == TEXT("exits"))
		{
			const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
			const FName End(Args.Num() > 1 ? *Args[1] : TEXT("22"));
			FVector2D Way(1.0, 0.0);
			if (Graph && ATCTaxiPlanner::FindRunwayEnd(*Graph, End, &Way))
			{
				for (const FTaxiRunwayExit& Exit : ATCTaxiPlanner::RunwayExits(*Graph, End, -1.0))
				{
					const FTaxiGraphEdge& Edge = Graph->Edges[Exit.Edge];
					UE_LOG(LogATC, Display, TEXT("ATC.GA exits %s: edge %d %s (%s), turn off %.0f m, off the runway %.0f m, %.0f deg off the landing way"), *End.ToString(), Exit.Edge,
						*Edge.Taxiway.ToString(), Exit.bReverse ? TEXT("reversed") : TEXT("as drawn"), Exit.TurnOffCm / 100.f, Exit.VacatedCm / 100.f,
						FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(Graph->StartTangent(Exit.Edge, Exit.bReverse), Way), -1.0, 1.0))));
				}
				int32 Crossings = 0;
				const FName Ref = ATCTaxiPlanner::FindRunwayEnd(*Graph, End)->Ref;
				for (int32 Index = 0; Index < Graph->Edges.Num(); ++Index)
				{
					Crossings += Graph->Edges[Index].Kind == ETaxiEdgeKind::Crossing && Graph->RunwayUnder(Index) == Ref ? 1 : 0;
				}
				UE_LOG(LogATC, Display, TEXT("ATC.GA exits %s: %d crossings over the runway"), *End.ToString(), Crossings);
			}
		}
		else if (Verb == TEXT("watch") || Verb == TEXT("look"))
		{
			// The latest one under way (else the latest parked one), or the one named (callsign or type): ATC.GA watch [who] [m]
			const bool bNamed = Args.Num() > 1 && !Args[1].IsNumeric();
			const FString Who = bNamed ? Args[1] : FString();
			const FString Size = Args.Num() > (bNamed ? 2 : 1) ? Args[bNamed ? 2 : 1] : FString();
			const TArray<UGeneralAviationSubsystem::FFlight>& Flights = GA->GetFlights();
			const UGeneralAviationSubsystem::FFlight* Pick = nullptr;
			for (const UGeneralAviationSubsystem::FFlight& Flight : Flights)
			{
				const bool bThis = !bNamed || Flight.Callsign.ToString().Equals(Who, ESearchCase::IgnoreCase) || Flight.Type.Equals(Who, ESearchCase::IgnoreCase);
				if (bThis && Flight.Aircraft.IsValid() && (!Pick || Flight.State != TEXT("Parked") || Pick->State == TEXT("Parked")))
				{
					Pick = &Flight;
				}
			}
			if (Pick && GEngine)
			{
				// watch: from close by; look: the binoculars from the tower
				const bool bLook = Verb == TEXT("look");
				GEngine->Exec(World, *FString::Printf(TEXT("%s %s %s"), bLook ? TEXT("ATC.LookAt") : TEXT("ATC.Watch"), *Pick->Callsign.ToString(), !Size.IsEmpty() ? *Size : bLook ? TEXT("4") : TEXT("45")));
				UE_LOG(LogATC, Display, TEXT("ATC.GA %s: %s (%s, %s)"), *Verb, *Pick->Callsign.ToString(), *Pick->Type, *Pick->State);
			}
		}
		else if (Verb == TEXT("top") && GA->GetPlaces().Num() > 0 && GEngine)
		{
			// Straight down over the GA apron
			FVector Middle = FVector::ZeroVector;
			for (const UGeneralAviationSubsystem::FPlace& Place : GA->GetPlaces())
			{
				Middle += Place.Gear / GA->GetPlaces().Num();
			}
			GEngine->Exec(World, *FString::Printf(TEXT("ATC.TopView %.0f %.0f %s"), Middle.X / 100.0, Middle.Y / 100.0, Args.Num() > 1 ? *Args[1] : TEXT("260")));
		}
		else
		{
			UE_LOG(LogATC, Display, TEXT("%s"), *GA->Describe());
		}
	}

	FAutoConsoleCommandWithWorldAndArgs GACommand(TEXT("ATC.GA"),
		TEXT("ATC.GA [list] | depart [callsign|stand|type|any] | arrive [type|any] [stand|any] | watch [callsign|type] [m] | look [callsign|type] [fov] | top [m] | exits [end]: general aviation at Schiphol-Oost (Oostbaan), a departure or an arrival now, the latest one from close by or through the tower's binoculars, the GA apron from above, the exits of a runway end"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Command));
}
