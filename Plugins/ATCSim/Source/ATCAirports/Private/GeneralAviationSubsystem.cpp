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
#include "GroundVehicle.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "RoadNetworkData.h"
#include "RoadTrafficSubsystem.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TowerStripPanel.h"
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
	TAutoConsoleVariable<float> CVarSmallMinutes(TEXT("atc.GASmallMinutes"), 45.f,
		TEXT("Small props (SR22, PA-28, DA42, Tecnam) fly rarely at Schiphol: at least this many minutes between two of them, departures and arrivals together (ATC.GA by hand always works)"));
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

	/** The VFR reporting points of the Schiphol CTR (eAIP EHAM AD 2.22, AIRAC AMDT 12-2026): ALPHA abeam Nes aan de Amstel,
	 *  BRAVO abeam the church of Bovenkerk, VICTOR. A VICTOR departure climbs to at most 1,000 ft, joins the VFR sector at ALPHA
	 *  (within 4 NM) and leaves the CTR over VICTOR; a VICTOR arrival comes in over VICTOR at or below 1,000 ft. */
	struct FVfrPoint
	{
		const TCHAR* Name;
		double Lat, Lon;
	};
	const FVfrPoint VfrPointDefs[] = {
		{ TEXT("ALPHA"), 52.0 + 16.0 / 60.0 + 12.0 / 3600.0, 4.0 + 53.0 / 60.0 + 1.0 / 3600.0 },
		{ TEXT("BRAVO"), 52.0 + 17.0 / 60.0 + 36.0 / 3600.0, 4.0 + 50.0 / 60.0 },
		{ TEXT("VICTOR"), 52.0 + 13.0 / 60.0 + 24.0 / 3600.0, 4.0 + 59.0 / 60.0 + 1.0 / 3600.0 },
	};
	/** 1,000 ft above Schiphol (the field is 3 m below sea level). */
	constexpr float VfrTopM = 305.f;
	const TCHAR* VfrDestinations[] = { TEXT("Lelystad"), TEXT("Hilversum"), TEXT("Teuge"), TEXT("Budel") };

	/** The map points of these reporting points, in this order. */
	void VfrRoute(const UAirportData& Airport, const TArray<const TCHAR*>& Names, TArray<FVector>& OutPoints, TArray<FName>& OutNames)
	{
		for (const TCHAR* Name : Names)
		{
			for (const FVfrPoint& Point : VfrPointDefs)
			{
				if (FCString::Strcmp(Point.Name, Name) == 0)
				{
					OutPoints.Add(Airport.GeoToMap(Point.Lat, Point.Lon));
					OutNames.Add(FName(Name));
				}
			}
		}
	}
}

bool UGeneralAviationSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UGeneralAviationSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	// The propellers of the GA models parked in the map (ATC.ParkAtHangars): loose parts since 22-12-2026 (so they can turn on
	// the live aircraft), here standing still on their sockets
	int32 Propellers = 0;
	for (TActorIterator<AStaticMeshActor> It(&InWorld); It; ++It)
	{
		const UStaticMesh* Mesh = It->GetStaticMeshComponent() ? It->GetStaticMeshComponent()->GetStaticMesh() : nullptr;
		if (Mesh && Mesh->GetPathName().Contains(TEXT("/Airports/GA/")))
		{
			Propellers += AATCAircraft::AddSpinParts(It->GetStaticMeshComponent()).Num();
		}
	}
	if (Propellers > 0)
	{
		UE_LOG(LogATC, Display, TEXT("GA: %d propellers on the parked models of the map"), Propellers);
	}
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
	InWorld.GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this]() { FillAtStart(); SetupFuelTrucks(); }), 3.f, false);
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
	const FName Runway = PickRunway(Type, bLanding, Traffic ? Traffic->WindFromDeg : 240.f, OostbaanLengthM(), OutWhy);
	// Closed by the operator (UOperatorSubsystem): not now
	const ATrafficDirector* Director = ATowerStripPanel::FindDirector(GetWorld());
	if (!Runway.IsNone() && Director && Director->IsRunwayClosed(Runway.ToString()))
	{
		if (OutWhy)
		{
			*OutWhy = FString::Printf(TEXT("runway %s is closed"), *Runway.ToString());
		}
		return NAME_None;
	}
	return Runway;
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
	// The first small prop somewhere in the first atc.GASmallMinutes
	LastSmallFlight = Now - Random.FRandRange(0.f, 60.f * GeneralAviation::CVarSmallMinutes.GetValueOnGameThread());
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
	// Small props only now and then (real Schiphol hardly has light aircraft): the turboprops and business jets do the rest
	const bool bSmallToo = Now - LastSmallFlight >= 60.0 * GeneralAviation::CVarSmallMinutes.GetValueOnGameThread();
	if (Now >= NextDeparture)
	{
		FString Why;
		if (bRoom && !DepartNow(TEXT("any"), &Why, bSmallToo))
		{
			UE_LOG(LogATC, Log, TEXT("General aviation: no departure now: %s"), *Why);
		}
		NextDeparture = Now + Minutes * 60.f * Random.FRandRange(0.6f, 1.4f);
	}
	if (Now >= NextArrival)
	{
		FString Why;
		if (bRoom && !ArriveNow(TEXT("any"), TEXT("any"), &Why, Now - LastSmallFlight >= 60.0 * GeneralAviation::CVarSmallMinutes.GetValueOnGameThread(), true))
		{
			UE_LOG(LogATC, Log, TEXT("General aviation: no arrival now: %s"), *Why);
		}
		// Not now because someone waits for a gap: 45 s later, not a whole interval
		NextArrival = Now + (Why.Contains(TEXT("gap requested")) ? 45.f : Minutes * 60.f * Random.FRandRange(0.6f, 1.4f));
		if (Why.Contains(TEXT("gap requested")))
		{
			UE_LOG(LogATC, Display, TEXT("General aviation: arrival 45 s later: %s"), *Why);
		}
	}
}

bool UGeneralAviationSubsystem::DepartNow(const FString& Who, FString* OutWhy, bool bSmallToo)
{
	auto Fail = [OutWhy](const FString& Why) { if (OutWhy) { *OutWhy = Why; } return false; };
	const double Now = GetWorld()->GetTimeSeconds();
	const bool bAny = Who.IsEmpty() || Who.Equals(TEXT("any"), ESearchCase::IgnoreCase);
	TArray<int32> Candidates;
	for (int32 Index = 0; Index < Flights.Num(); ++Index)
	{
		const FFlight& Flight = Flights[Index];
		if (Flight.State != TEXT("Parked") || Flight.bFuelling || !Flight.Aircraft.IsValid() || !Places.IsValidIndex(Flight.Place))
		{
			continue;
		}
		const bool bMatch = bAny ? Now - Flight.Since > 180.0 && (bSmallToo || ClassOf(FName(*Flight.Type)) != EGAClass::SmallProp)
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
	const UAirportData* Airport = UAirportData::FindForWorld(GetWorld());
	if (ClassOf(Aircraft->AircraftType->ICAOType) == EGAClass::SmallProp)
	{
		LastSmallFlight = Now;
	}
	if (ClassOf(Aircraft->AircraftType->ICAOType) == EGAClass::SmallProp && Airport)
	{
		// VFR (eAIP EHAM AD 2.22): the start-up request to Schiphol Delivery with the destination; a VICTOR departure over ALPHA
		TArray<FVector> Points;
		TArray<FName> Names;
		GeneralAviation::VfrRoute(*Airport, { TEXT("ALPHA"), TEXT("VICTOR") }, Points, Names);
		Aircraft->SetVfrRoute(Points, Names, GeneralAviation::VfrTopM);
		const TCHAR* To = GeneralAviation::VfrDestinations[Random.RandHelper(UE_ARRAY_COUNT(GeneralAviation::VfrDestinations))];
		Say(Flight.Callsign, true, FString::Printf(TEXT("Schiphol Delivery, {cs}, %s, stand %s, VFR to %s, request start-up."), *TypeName, *Stand, To));
		Say(Flight.Callsign, false, FString::Printf(TEXT("{cs}, start-up approved, runway %s, VICTOR departure, not above 1000 feet."), *End.ToString()));
		Flight.Note = FString::Printf(TEXT("VFR to %s via ALPHA and VICTOR; %s"), To, *RunwayWhy);
	}
	else
	{
		Aircraft->SetVfrRoute({}, {}, 0.f);
		Say(Flight.Callsign, true, FString::Printf(TEXT("Schiphol Ground, {cs}, %s at stand %s, request start-up."), *TypeName, *Stand));
		Say(Flight.Callsign, false, FString::Printf(TEXT("{cs}, start-up approved, runway %s."), *End.ToString()));
	}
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

bool UGeneralAviationSubsystem::ArriveNow(const FString& What, const FString& Where, FString* OutWhy, bool bSmallToo, bool bHonorGaps)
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
		if (Place.Callsign.IsNone() && !Place.Aircraft.IsValid() && (bAnyPlace || Place.Name.Equals(Where, ESearchCase::IgnoreCase)) && (!Type || Fits(Place, Type))
			&& (bSmallToo || !bAnyType || !Place.bSmallOnly))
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
		// Someone waits long for a gap between the landings there (user 23-12-2026): not now
		FString Waits;
		if (bHonorGaps && Director && Director->IsArrivalGapRequested(Each.ToString(), &Waits))
		{
			Tried += FString::Printf(TEXT("%s%s: gap requested (%s)"), Tried.IsEmpty() ? TEXT("") : TEXT("; "), *Each.ToString(), *Waits);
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
	// A small prop comes in VFR (eAIP EHAM AD 2.22): a VICTOR arrival over VICTOR, ALPHA and BRAVO at 1,000 ft, then a base leg
	const UAirportData* Airport = UAirportData::FindForWorld(World);
	const bool bVfr = Kind == EGAClass::SmallProp && Airport && (End == FName(TEXT("22")) || End == FName(TEXT("04")));
	if (bVfr)
	{
		GeneralAviation::VfrRoute(*Airport, { TEXT("VICTOR"), TEXT("ALPHA"), TEXT("BRAVO") }, Request.VfrPoints, Request.VfrNames);
		Request.VfrTopM = GeneralAviation::VfrTopM;
	}
	if (Spawner->RequestSpawn(Request).IsNone())
	{
		for (ATaxiRoute* Route : Routes)
		{
			Route->Destroy();
		}
		return Fail(TEXT("the spawn manager refused it"));
	}
	if (Kind == EGAClass::SmallProp)
	{
		LastSmallFlight = World->GetTimeSeconds();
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
	Flight.Note = bVfr ? FString::Printf(TEXT("VFR via VICTOR, ALPHA and BRAVO; %s"), *Why) : Why;
	if (bVfr)
	{
		Say(Callsign, true, FString::Printf(TEXT("Schiphol Tower, {cs}, %s, VICTOR, 1000 feet, VFR for landing."), *Type->DisplayName.ToString()));
		Say(Callsign, false, FString::Printf(TEXT("{cs}, Schiphol Tower, proceed via ALPHA to BRAVO, not above 1000 feet, runway %s."), *End.ToString()));
	}
	const FString Text = FString::Printf(TEXT("%s (%s) arrives on %s to %s%s: %s; %s"), *Callsign.ToString(), *Flight.Type, *End.ToString(), *Place.Name,
		bVfr ? TEXT(", VFR via VICTOR") : TEXT(""), *RunwayWhy, *Why);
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
		// The K apron is not under ATC ground control: at its exit the pilot calls Schiphol Ground (eAIP EHAM AD 2.20)
		Say(Callsign, true, FString::Printf(TEXT("Schiphol Ground, {cs}, leaving the K apron, request taxi, runway %s%s."), *Flight->Runway,
			Aircraft && Aircraft->IsVfr() ? TEXT(", VFR") : TEXT("")));
		Say(Callsign, false, FString::Printf(TEXT("{cs}, taxi to holding point runway %s."), *Flight->Runway));
	}
	else if (EventTag == TAG_ATC_Event_Taxi_Waypoint && Detail.StartsWith(TEXT("VFR ")))
	{
		// Over a VFR reporting point (the arrival's VICTOR call is made when it is announced, ArriveNow)
		const FString Point = Detail.Mid(4);
		if (Flight->bArrival && Point == TEXT("ALPHA"))
		{
			Say(Callsign, true, TEXT("{cs}, ALPHA."));
		}
		else if (Flight->bArrival && Point == TEXT("BRAVO"))
		{
			Say(Callsign, true, TEXT("{cs}, BRAVO."));
			Say(Callsign, false, FString::Printf(TEXT("{cs}, join base runway %s, cleared to land."), *Flight->Runway));
		}
		else if (!Flight->bArrival && Point == TEXT("ALPHA"))
		{
			Say(Callsign, true, TEXT("{cs}, ALPHA, 1000 feet."));
			Say(Callsign, false, TEXT("{cs}, report VICTOR."));
		}
		else if (!Flight->bArrival && Point == TEXT("VICTOR"))
		{
			Say(Callsign, true, TEXT("{cs}, VICTOR, leaving the zone."));
			Say(Callsign, false, TEXT("{cs}, frequency change approved, good day."));
		}
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) VFR over %s"), *Callsign.ToString(), *Flight->Type, *Point);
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
		// The engines run down, then it calls its fuel truck
		FTimerHandle Handle;
		GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]()
		{
			FFlight* Parked = FlightOf(Callsign);
			if (Parked && Parked->State == TEXT("Parked") && !Parked->bFuelling)
			{
				RequestFuel(*Parked);
			}
		}), Random.FRandRange(30.f, 70.f), false);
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

FName UGeneralAviationSubsystem::GetFuelServing() const
{
	for (const FFuelTruck& Truck : FuelTrucks)
	{
		if (Truck.State == 1 || Truck.State == 2)
		{
			return Truck.Serving;
		}
	}
	return NAME_None;
}

bool UGeneralAviationSubsystem::UsesAvgas(FName ICAO)
{
	const FString Code = ICAO.ToString();
	return Code == TEXT("SR22") || Code == TEXT("P28A") || Code == TEXT("P06T");
}

void UGeneralAviationSubsystem::SetupFuelTrucks()
{
	UWorld* World = GetWorld();
	UGroundServiceSubsystem* Ground = World ? World->GetSubsystem<UGroundServiceSubsystem>() : nullptr;
	const URoadNetworkData* Roads = World ? URoadNetworkData::ForWorld(World) : nullptr;
	if (!Ground || !Roads || Roads->Edges.Num() == 0 || Places.Num() == 0 || FuelTrucks.Num() > 0)
	{
		return;
	}
	FVector Middle = FVector::ZeroVector;
	for (const FPlace& Place : Places)
	{
		Middle += Place.Gear / Places.Num();
	}
	// The road nearest to the K apron (not one over a taxiway, not in a tunnel): both trucks beside it on the right, 10 m apart
	int32 EdgeIndex = INDEX_NONE;
	float Along = 0.f;
	if (!Roads->FindNearest(Middle, EdgeIndex, Along, [Roads](int32 Edge)
		{ return !Roads->TaxiwayRoad[Edge] && !Roads->Edges[Edge].bTunnel && Roads->Edges[Edge].Kind != FName(TEXT("lvnl")); }))
	{
		UE_LOG(LogATC, Warning, TEXT("General aviation: no road near the K apron, no fuel trucks"));
		return;
	}
	const FRoadEdge& Road = Roads->Edges[EdgeIndex];
	auto PointAt = [&Road](float At, FVector& OutDirection)
	{
		float Walked = 0.f;
		for (int32 Index = 1; Index < Road.Points.Num(); ++Index)
		{
			const float Length = float(FVector::Dist(Road.Points[Index - 1], Road.Points[Index]));
			if (Walked + Length >= At || Index == Road.Points.Num() - 1)
			{
				OutDirection = (Road.Points[Index] - Road.Points[Index - 1]).GetSafeNormal2D();
				return FMath::Lerp(Road.Points[Index - 1], Road.Points[Index], FMath::Clamp((At - Walked) / FMath::Max(Length, 1.f), 0.f, 1.f));
			}
			Walked += Length;
		}
		OutDirection = FVector::ForwardVector;
		return Road.Points.Num() > 0 ? Road.Points[0] : FVector::ZeroVector;
	};
	for (const bool bAvgas : { true, false })
	{
		const float At = FMath::Clamp(Along + (bAvgas ? -500.f : 500.f), 0.f, Road.LengthCm);
		FVector Direction;
		const FVector Point = URoadNetworkData::RightOf(PointAt(At, Direction), Direction, 550.f);
		AGroundVehicle* Vehicle = Ground->SpawnGAFuelTruck(bAvgas, Point, Direction.Rotation().Yaw);
		if (!Vehicle)
		{
			continue;
		}
		FFuelTruck& Truck = FuelTrucks.AddDefaulted_GetRef();
		Truck.Vehicle = Vehicle;
		Truck.bAvgas = bAvgas;
		Truck.Home = FTransform(Direction.Rotation(), Point);
	}
	FVector Way;
	const FVector Nearest = PointAt(Along, Way);
	UE_LOG(LogATC, Display, TEXT("General aviation: %d fuel trucks beside the road at (%.0f, %.0f) m, %.0f m from the middle of the K apron"), FuelTrucks.Num(),
		Nearest.X / 100.f, Nearest.Y / 100.f, FVector::Dist2D(Middle, Nearest) / 100.f);
}

bool UGeneralAviationSubsystem::FuelNow(const FString& Who, FString* OutWhy)
{
	const bool bAny = Who.IsEmpty() || Who.Equals(TEXT("any"), ESearchCase::IgnoreCase);
	for (FFlight& Flight : Flights)
	{
		const bool bMatch = bAny || Flight.Callsign.ToString().Equals(Who, ESearchCase::IgnoreCase) || Flight.Type.Equals(Who, ESearchCase::IgnoreCase)
			|| (Places.IsValidIndex(Flight.Place) && Places[Flight.Place].Name.Equals(Who, ESearchCase::IgnoreCase));
		if (bMatch && Flight.State == TEXT("Parked") && !Flight.bFuelling && Flight.Aircraft.IsValid())
		{
			return RequestFuel(Flight, OutWhy);
		}
	}
	if (OutWhy)
	{
		*OutWhy = FString::Printf(TEXT("no parked GA aircraft for \"%s\" that is not being fuelled"), *Who);
	}
	return false;
}

bool UGeneralAviationSubsystem::RequestFuel(FFlight& Flight, FString* OutWhy)
{
	const AATCAircraft* Aircraft = Flight.Aircraft.Get();
	const bool bAvgas = Aircraft && Aircraft->AircraftType && UsesAvgas(Aircraft->AircraftType->ICAOType);
	const int32 Truck = FuelTrucks.IndexOfByPredicate([bAvgas](const FFuelTruck& Each) { return Each.bAvgas == bAvgas && Each.Vehicle.IsValid(); });
	if (!Aircraft || Truck == INDEX_NONE)
	{
		if (OutWhy)
		{
			*OutWhy = FString::Printf(TEXT("no %s truck (atc.GroundVehicles 0, or the models are not in the project)"), bAvgas ? TEXT("Avgas") : TEXT("Jet A-1"));
		}
		return false;
	}
	Flight.bFuelling = true;
	const bool bFree = FuelTrucks[Truck].State == 0;
	if (bFree)
	{
		SendFuel(Truck, Flight.Callsign);
	}
	else
	{
		FuelWaiting.AddUnique(Flight.Callsign);
	}
	const FString Text = FString::Printf(TEXT("%s (%s) on %s: the %s truck %s"), *Flight.Callsign.ToString(), *Flight.Type,
		Places.IsValidIndex(Flight.Place) ? *Places[Flight.Place].Name : TEXT("?"), bAvgas ? TEXT("Avgas 100LL") : TEXT("Jet A-1"),
		bFree ? TEXT("comes") : *FString::Printf(TEXT("is busy (%s), it waits"), *FuelTrucks[Truck].Serving.ToString()));
	UE_LOG(LogATC, Display, TEXT("General aviation: %s"), *Text);
	if (OutWhy)
	{
		*OutWhy = Text;
	}
	return true;
}

void UGeneralAviationSubsystem::SendFuel(int32 TruckIndex, FName Callsign)
{
	FFuelTruck& Truck = FuelTrucks[TruckIndex];
	FFlight* Flight = FlightOf(Callsign);
	AATCAircraft* Aircraft = Flight ? Flight->Aircraft.Get() : nullptr;
	AGroundVehicle* Vehicle = Truck.Vehicle.Get();
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Vehicle)
	{
		return;
	}
	if (!Flight || !Aircraft || !Aircraft->AircraftType || !Road)
	{
		if (Flight)
		{
			Flight->bFuelling = false;
		}
		return;
	}
	// Beside a wing tip, 3 m clear of it, its hose side (left) to the wing, the hose end half a metre before the main gear:
	// on the right facing forward, on the left facing back; the side where the next stand is free (else the right)
	const FTransform Origin(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation());
	const float Out = Aircraft->AircraftType->GetHalfSpanCm() + 300.f;
	float Side = 1.f;
	for (const float Each : { 1.f, -1.f })
	{
		const FVector Spot = Origin.TransformPosition(FVector(0.f, Each * Out, 0.f));
		bool bTaken = false;
		for (const FPlace& Place : Places)
		{
			const AATCAircraft* Other = Place.Aircraft.Get();
			bTaken |= Other && Other != Aircraft && FVector::Dist2D(Place.Gear, Spot) < (Other->AircraftType ? Other->AircraftType->GetHalfSpanCm() : 1000.f) + 250.f;
		}
		if (!bTaken)
		{
			Side = Each;
			break;
		}
	}
	const float Yaw = Origin.Rotator().Yaw + (Side > 0.f ? 0.f : 180.f);
	const FVector Forward = FRotator(0.f, Yaw, 0.f).Vector();
	FVector Work = Origin.TransformPosition(FVector(Side > 0.f ? 260.f : -160.f, Side * Out, 0.f));
	Work.Z = Aircraft->GetActorLocation().Z;
	const TArray<FVector> Approach = { Work - Forward * 1500.f, Work };
	TArray<FVector> Depart;
	if (Truck.State == 0)
	{
		Depart.Add(Truck.Home.GetLocation() + Truck.Home.GetRotation().Vector() * 1200.f);
	}
	const int32 JobId = ++Truck.JobId;
	Truck.Serving = Callsign;
	Truck.State = 1;
	Vehicle->SetWorking(false);
	TWeakObjectPtr<UGeneralAviationSubsystem> Self(this);
	if (!Road->SendErrand(Vehicle, Depart, Approach, 0.7f, [Self, TruckIndex, JobId]() { if (Self.IsValid()) { Self->FuelArrived(TruckIndex, JobId); } }))
	{
		// No way over the roads: it stays where it is (21-12-2026 road spec), the aircraft goes without
		UE_LOG(LogATC, Warning, TEXT("General aviation: no road for the fuel truck to %s, it stays parked"), *Callsign.ToString());
		Truck.State = 0;
		Truck.Serving = NAME_None;
		Flight->bFuelling = false;
		return;
	}
	UE_LOG(LogATC, Display, TEXT("General aviation: the %s truck drives to %s (%s) on %s, to its %s wing"), Truck.bAvgas ? TEXT("Avgas 100LL") : TEXT("Jet A-1"),
		*Callsign.ToString(), *Flight->Type, Places.IsValidIndex(Flight->Place) ? *Places[Flight->Place].Name : TEXT("?"), Side > 0.f ? TEXT("right") : TEXT("left"));
}

void UGeneralAviationSubsystem::FuelArrived(int32 TruckIndex, int32 JobId)
{
	if (!FuelTrucks.IsValidIndex(TruckIndex) || FuelTrucks[TruckIndex].JobId != JobId || FuelTrucks[TruckIndex].State != 1)
	{
		return;
	}
	FFuelTruck& Truck = FuelTrucks[TruckIndex];
	FFlight* Flight = FlightOf(Truck.Serving);
	if (!Flight || !Flight->Aircraft.IsValid())
	{
		FuelDone(TruckIndex, JobId);
		return;
	}
	Truck.State = 2;
	if (AGroundVehicle* Vehicle = Truck.Vehicle.Get())
	{
		Vehicle->SetWorking(true);
	}
	const float Minutes = Random.FRandRange(2.f, 4.f);
	UE_LOG(LogATC, Display, TEXT("General aviation: the %s truck fuels %s (%s), %.1f minutes"), Truck.bAvgas ? TEXT("Avgas 100LL") : TEXT("Jet A-1"),
		*Truck.Serving.ToString(), *Flight->Type, Minutes);
	FTimerHandle Handle;
	GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, TruckIndex, JobId]() { FuelDone(TruckIndex, JobId); }), Minutes * 60.f, false);
}

void UGeneralAviationSubsystem::FuelDone(int32 TruckIndex, int32 JobId)
{
	if (!FuelTrucks.IsValidIndex(TruckIndex) || FuelTrucks[TruckIndex].JobId != JobId)
	{
		return;
	}
	FFuelTruck& Truck = FuelTrucks[TruckIndex];
	if (FFlight* Flight = FlightOf(Truck.Serving))
	{
		Flight->bFuelling = false;
		UE_LOG(LogATC, Display, TEXT("General aviation: %s (%s) fuelled"), *Truck.Serving.ToString(), *Flight->Type);
	}
	AGroundVehicle* Vehicle = Truck.Vehicle.Get();
	if (!Vehicle)
	{
		return;
	}
	Vehicle->SetWorking(false);
	// The next one that waits for this fuel, straight on; else home
	for (int32 Index = 0; Index < FuelWaiting.Num(); ++Index)
	{
		FFlight* Next = FlightOf(FuelWaiting[Index]);
		const bool bThisFuel = Next && Next->Aircraft.IsValid() && Next->Aircraft->AircraftType && UsesAvgas(Next->Aircraft->AircraftType->ICAOType) == Truck.bAvgas;
		if (!Next || !Next->Aircraft.IsValid())
		{
			FuelWaiting.RemoveAt(Index--);
		}
		else if (bThisFuel)
		{
			const FName Callsign = FuelWaiting[Index];
			FuelWaiting.RemoveAt(Index);
			Truck.State = 2;   // it leaves from the aircraft
			SendFuel(TruckIndex, Callsign);
			return;
		}
	}
	const FVector Forward = Vehicle->GetActorForwardVector();
	const FVector HomeAt = Truck.Home.GetLocation();
	const FVector HomeWay = Truck.Home.GetRotation().Vector();
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	const int32 Job = ++Truck.JobId;
	Truck.State = 3;
	TWeakObjectPtr<UGeneralAviationSubsystem> Self(this);
	if (!Road || !Road->SendErrand(Vehicle, { Vehicle->GetActorLocation() + Forward * 1200.f }, { HomeAt - HomeWay * 1500.f, HomeAt }, 0.7f,
		[Self, TruckIndex, Job]() { if (Self.IsValid()) { Self->FuelHome(TruckIndex, Job); } }))
	{
		UE_LOG(LogATC, Warning, TEXT("General aviation: no road home for the fuel truck, it stays where it is"));
		FuelHome(TruckIndex, Job);
	}
}

void UGeneralAviationSubsystem::FuelHome(int32 TruckIndex, int32 JobId)
{
	if (!FuelTrucks.IsValidIndex(TruckIndex) || FuelTrucks[TruckIndex].JobId != JobId)
	{
		return;
	}
	FFuelTruck& Truck = FuelTrucks[TruckIndex];
	Truck.State = 0;
	Truck.Serving = NAME_None;
	// One that called it while it drove back
	for (int32 Index = 0; Index < FuelWaiting.Num(); ++Index)
	{
		FFlight* Next = FlightOf(FuelWaiting[Index]);
		if (Next && Next->Aircraft.IsValid() && Next->Aircraft->AircraftType && UsesAvgas(Next->Aircraft->AircraftType->ICAOType) == Truck.bAvgas)
		{
			const FName Callsign = FuelWaiting[Index];
			FuelWaiting.RemoveAt(Index);
			SendFuel(TruckIndex, Callsign);
			return;
		}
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
	FString Text = FString::Printf(TEXT("General aviation: %d stands (%d taken), %d flights, Oostbaan %.0f m; next departure in %.0f s, next arrival in %.0f s (atc.GAMinutes %.1f), a small prop again in %.0f s (atc.GASmallMinutes %.0f)"),
		Places.Num(), Taken, Flights.Num(), OostbaanLengthM(), FMath::Max(NextDeparture - Now, 0.0), FMath::Max(NextArrival - Now, 0.0), GeneralAviation::CVarMinutes.GetValueOnGameThread(),
		FMath::Max(LastSmallFlight + 60.0 * GeneralAviation::CVarSmallMinutes.GetValueOnGameThread() - Now, 0.0), GeneralAviation::CVarSmallMinutes.GetValueOnGameThread());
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
	for (const FFuelTruck& Truck : FuelTrucks)
	{
		static const TCHAR* States[] = { TEXT("at home"), TEXT("on its way to"), TEXT("fuelling"), TEXT("on its way back from") };
		Text += FString::Printf(TEXT("\n  fuel truck %s: %s %s"), Truck.bAvgas ? TEXT("Avgas 100LL") : TEXT("Jet A-1"), States[FMath::Min<int32>(Truck.State, 3)],
			Truck.State == 0 ? TEXT("") : *Truck.Serving.ToString());
	}
	if (FuelWaiting.Num() > 0)
	{
		Text += FString::Printf(TEXT("\n  waiting for fuel: %d"), FuelWaiting.Num());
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
		else if (Verb == TEXT("fuel"))
		{
			const bool bDone = GA->FuelNow(Args.Num() > 1 ? Args[1] : FString(TEXT("any")), &Why);
			UE_LOG(LogATC, Display, TEXT("ATC.GA fuel: %s%s"), bDone ? TEXT("") : TEXT("not: "), *Why);
		}
		else if (Verb == TEXT("fuelwatch") && GEngine)
		{
			// From close by: the aircraft a fuel truck drives to or fuels
			const FName Serving = GA->GetFuelServing();
			if (!Serving.IsNone())
			{
				GEngine->Exec(World, *FString::Printf(TEXT("ATC.Watch %s %s"), *Serving.ToString(), Args.Num() > 1 ? *Args[1] : TEXT("40")));
			}
			UE_LOG(LogATC, Display, TEXT("ATC.GA fuelwatch: %s"), Serving.IsNone() ? TEXT("no fuel truck under way") : *Serving.ToString());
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
		TEXT("ATC.GA [list] | depart [callsign|stand|type|any] | arrive [type|any] [stand|any] | fuel [callsign|stand|type|any] | fuelwatch [m] | watch [callsign|type] [m] | look [callsign|type] [fov] | top [m] | exits [end]: general aviation at Schiphol-Oost (Oostbaan), a departure or an arrival now, the latest one from close by or through the tower's binoculars, the GA apron from above, the exits of a runway end"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Command));
}
