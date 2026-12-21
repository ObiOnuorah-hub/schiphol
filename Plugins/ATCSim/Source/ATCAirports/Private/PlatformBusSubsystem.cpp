#include "PlatformBusSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCUnits.h"
#include "GroundVehicle.h"
#include "PlatformBusData.h"
#include "PushbackControllerComponent.h"
#include "RoadNetworkData.h"
#include "RoadTrafficSubsystem.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TrafficSubsystem.h"
#include "Components/ArrowComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"

static TAutoConsoleVariable<int32> CVarPlatformBuses(TEXT("atc.PlatformBuses"), 60,
	TEXT("Platform buses for the stands without a jet bridge: at most this many at once; 0 = none (set it before Play)"));

namespace
{
	constexpr float BusFlowPerSecond = 2.5f;      // passengers through the door per second (the turnaround of the sim is short)
	constexpr float BusDoorsOpenSeconds = 40.f;   // parked: the stairs come and the door opens
	constexpr float BusCleaningSeconds = 45.f;    // empty: cleaned before the new passengers come
	constexpr float BusHoldLimitSeconds = 900.f;  // after this long it leaves anyway
	constexpr float BusUnloadSeconds = 25.f;      // at the terminal: everybody out
	constexpr int32 BusSlots = 3;                 // at most side by side beside an aircraft
	constexpr int32 BusSideSteps = 4;             // places tried from the fuselage out, 4.5 m apart (12 to 25 m out)
	constexpr int32 BusHoldingPerAircraft = 1;    // on the road nearby, for when a place by the door is free
	constexpr float BusDriveCms = 667.f;          // on the roads: 0.8 of 30 km/h
	constexpr int32 BusBays = 8;                  // behind each other at a station
	constexpr int32 BusIdlePerStation = 3;        // more than this waiting at a station: back to the garage
	constexpr float BusBaySpacing = 1700.f;
	constexpr float BusBayRight = 300.f;          // from the right-hand lane to the middle of the bay
	constexpr float BusRoadSpeed = 0.8f;          // of the speed of the road
	constexpr float BusApronKt = 10.f;

	/** How many of the passengers for the aircraft go in the next bus: the same number in every bus (171: 86 and 85). */
	int32 BusLoadFor(int32 ToBoard)
	{
		const int32 Trips = FMath::DivideAndRoundUp(ToBoard, UPlatformBusSubsystem::Capacity);
		return Trips > 0 ? FMath::DivideAndRoundUp(ToBoard, Trips) : 0;
	}

	/** Half the width of the fuselage, as for the ground crew. */
	float BusFuselageHalf(const UAircraftTypeData* Type)
	{
		if (!Type)
		{
			return 205.f;
		}
		return Type->AerodromeCode >= EAerodromeCode::F ? 360.f : Type->AerodromeCode >= EAerodromeCode::E ? 305.f
			: Type->LengthM < 37.f && Type->WingspanM < 30.f ? 155.f : 205.f;
	}

	FVector BusPointOnLine(const TArray<FVector>& Points, float Along, FVector* Direction = nullptr)
	{
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			const float Length = float(FVector::Dist(Points[Index - 1], Points[Index]));
			if (Along <= Length || Index == Points.Num() - 1)
			{
				if (Direction)
				{
					*Direction = (Points[Index] - Points[Index - 1]).GetSafeNormal();
				}
				return FMath::Lerp(Points[Index - 1], Points[Index], FMath::Clamp(Along / FMath::Max(Length, 1.f), 0.f, 1.f));
			}
			Along -= Length;
		}
		return Points.Num() > 0 ? Points[0] : FVector::ZeroVector;
	}

	const TCHAR* BusPhaseName(int32 Phase)
	{
		static const TCHAR* Names[] = { TEXT("arriving"), TEXT("getting off"), TEXT("cleaning"), TEXT("boarding"), TEXT("done") };
		return Names[FMath::Clamp(Phase, 0, 4)];
	}
}

bool UPlatformBusSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UPlatformBusSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UPlatformBusSubsystem, STATGROUP_Tickables);
}

float UPlatformBusSubsystem::Now() const
{
	return GetWorld()->GetTimeSeconds();
}

void UPlatformBusSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Random.Initialize(20261211);
	Data = UPlatformBusData::ForWorld(&InWorld);
	if (!Data || CVarPlatformBuses.GetValueOnGameThread() <= 0)
	{
		return;
	}
	const FString Package = TEXT("/Game/Airports/Vehicles/SM_Veh_Platformbus");
	BusMesh = FPackageName::DoesPackageExist(Package) ? LoadObject<UStaticMesh>(nullptr, *(Package + TEXT(".SM_Veh_Platformbus"))) : nullptr;

	// The bus stops: on the right-hand side of the road nearest to each station (its Yaw, if set, says which way the buses face)
	const URoadNetworkData* Network = URoadNetworkData::ForWorld(&InWorld);
	for (const FBusStation& Station : Data->Stations)
	{
		FStationBay& Bay = StationBays.AddDefaulted_GetRef();
		Bay.Location = Station.Location;
		Bay.Forward = FRotator(0.f, Station.Yaw, 0.f).Vector();
		int32 Edge = INDEX_NONE;
		float Along = 0.f;
		if (!Network || !Network->FindNearest(Station.Location, Edge, Along, [](int32) { return true; }))
		{
			continue;
		}
		const FRoadEdge& Road = Network->Edges[Edge];
		FVector Direction = FVector::ZeroVector;
		BusPointOnLine(Road.Points, Along, &Direction);
		const bool bForward = Road.bOneWay || Station.Yaw == 0.f || (Direction | Bay.Forward) >= 0.0;
		const TArray<FVector> Lane = Network->LanePoints({ Edge, bForward }, URoadTrafficSubsystem::LaneOffsetCm);
		float LaneLength = 0.f;
		for (int32 Index = 1; Index < Lane.Num(); ++Index)
		{
			LaneLength += float(FVector::Dist(Lane[Index - 1], Lane[Index]));
		}
		const float LaneAlong = (bForward ? Along : Road.LengthCm - Along) * LaneLength / FMath::Max(Road.LengthCm, 1.f);
		const FVector Point = BusPointOnLine(Lane, LaneAlong, &Direction);
		Bay.Forward = Direction.GetSafeNormal2D();
		Bay.Location = URoadNetworkData::RightOf(Point, Bay.Forward, BusBayRight);
		Bay.Edge = Edge;
	}
	if (UTrafficSubsystem* Traffic = InWorld.GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->OnAircraftEvent.AddUniqueDynamic(this, &UPlatformBusSubsystem::HandleAircraftEvent);
	}
	UE_LOG(LogATC, Display, TEXT("Platform buses: %d stands without a jet bridge, %d stations%s"), Data->RemoteStands.Num(), StationBays.Num(),
		BusMesh ? TEXT("") : TEXT(" (no SM_Veh_Platformbus: Art/Voertuigen/import_vehicles.py)"));
}

void UPlatformBusSubsystem::Deinitialize()
{
	Buses.Reset();
	Turns.Reset();
	Super::Deinitialize();
}

int32 UPlatformBusSubsystem::SeatsOf(const UAircraftTypeData* Type)
{
	if (!Type || Type->IsFreighter())
	{
		return 0;
	}
	static const TMap<FName, int32> Seats = {
		{ TEXT("E175"), 88 }, { TEXT("E190"), 100 }, { TEXT("E195"), 120 }, { TEXT("A319"), 144 }, { TEXT("A320"), 180 }, { TEXT("A20N"), 180 },
		{ TEXT("A321"), 220 }, { TEXT("A21N"), 220 }, { TEXT("B737"), 149 }, { TEXT("B738"), 186 }, { TEXT("B38M"), 186 }, { TEXT("B739"), 189 },
		{ TEXT("A332"), 268 }, { TEXT("A333"), 292 }, { TEXT("A339"), 290 }, { TEXT("A359"), 315 }, { TEXT("A35K"), 350 }, { TEXT("B772"), 314 },
		{ TEXT("B77W"), 408 }, { TEXT("B788"), 248 }, { TEXT("B789"), 294 }, { TEXT("B78X"), 344 }, { TEXT("B744"), 408 }, { TEXT("B748"), 410 },
		{ TEXT("A388"), 516 } };
	if (const int32* Found = Seats.Find(Type->ICAOType))
	{
		return *Found;
	}
	return FMath::RoundToInt(FMath::Clamp(Type->LengthM * Type->WingspanM * 0.12f, 50.f, 520.f));
}

float UPlatformBusSubsystem::DefaultSide(const UAircraftTypeData* Type, int32 Slot)
{
	const bool bWide = Type && Type->AerodromeCode >= EAerodromeCode::E;
	return -(BusFuselageHalf(Type) + (bWide ? 1250.f : 1000.f) + Slot * 450.f);
}

FTransform UPlatformBusSubsystem::BusSpot(const UAircraftTypeData* Type, float Side)
{
	const bool bWide = Type && Type->AerodromeCode >= EAerodromeCode::E;
	const float Nose = Type ? Type->GetNoseOffsetCm() : 1700.f;
	const float Door = Nose - (bWide ? 800.f : 520.f);
	return FTransform(FRotator(0.f, 180.f, 0.f), FVector(Door - 250.f, Side, 0.f));
}

TArray<FVector> UPlatformBusSubsystem::ApproachTo(const UAircraftTypeData* Type, float Side)
{
	const float Nose = Type ? Type->GetNoseOffsetCm() : 1700.f;
	return { FVector(Nose + 1200.f, Side, 0.f), BusSpot(Type, Side).GetLocation() };
}

TArray<FVector> UPlatformBusSubsystem::BackOut(const UAircraftTypeData* Type, float Side)
{
	const float Turn = (Type ? Type->GetNoseOffsetCm() : 1700.f) + 1500.f;   // its front 2 m past the nose before it swings
	return { FVector(Turn, Side, 0.f), FVector(Turn, Side + 900.f, 0.f) };
}

TArray<FVector> UPlatformBusSubsystem::LeaveFrom(const UAircraftTypeData* Type, float Side)
{
	return { BackOut(Type, Side)[0] };
}

const TArray<float>& UPlatformBusSubsystem::SidesFor(const AATCAircraft* Aircraft)
{
	const UAircraftTypeData* Type = Aircraft->AircraftType;
	const AStand* Stand = Aircraft->Identity->Stand.Get();
	const FString Key = FString::Printf(TEXT("%s %s"), Stand ? *Stand->StandTag.ToString() : TEXT("-"), Type ? *Type->ICAOType.ToString() : TEXT("-"));
	if (const TArray<float>* Known = Sides.Find(Key))
	{
		return *Known;
	}
	// The roads near the aircraft (a bus parked there would stop the traffic)
	const FTransform Origin = OriginOf(Aircraft);
	const FVector Here = Origin.GetLocation();
	TArray<TPair<FVector, FVector>> Near;
	if (const URoadNetworkData* Network = URoadNetworkData::ForWorld(GetWorld()))
	{
		for (const FRoadEdge& Edge : Network->Edges)
		{
			for (int32 Point = 1; Point < Edge.Points.Num() && !Edge.bTunnel; ++Point)
			{
				if (FMath::PointDistToSegment(FVector(Here.X, Here.Y, 0.0), FVector(Edge.Points[Point - 1].X, Edge.Points[Point - 1].Y, 0.0),
					FVector(Edge.Points[Point].X, Edge.Points[Point].Y, 0.0)) < 9000.0)
				{
					Near.Add({ Edge.Points[Point - 1], Edge.Points[Point] });
				}
			}
		}
	}
	// From the fuselage out, 4.5 m at a time: a bus there stays 4.2 m from the middle of every road (its half and a car on its lane)
	auto Clear = [&](float Side)
	{
		const FVector Spot = BusSpot(Type, Side).GetLocation();
		for (float Along = -690.f; Along <= 690.f; Along += 115.f)
		{
			const FVector Point = Origin.TransformPosition(FVector(Spot.X + Along, Side, 0.0));
			for (const TPair<FVector, FVector>& Segment : Near)
			{
				if (FMath::PointDistToSegment(FVector(Point.X, Point.Y, 0.0), FVector(Segment.Key.X, Segment.Key.Y, 0.0), FVector(Segment.Value.X, Segment.Value.Y, 0.0)) < 420.0)
				{
					return false;
				}
			}
		}
		return true;
	};
	TArray<float> Found;
	for (int32 Step = 0; Step < BusSideSteps && Found.Num() < BusSlots; ++Step)
	{
		if (Clear(DefaultSide(Type, Step)))
		{
			Found.Add(DefaultSide(Type, Step));
		}
	}
	if (Found.Num() == 0)
	{
		Found.Add(DefaultSide(Type, 0));   // no room off the roads: by the door anyway
	}
	return Sides.Add(Key, Found);
}

FTransform UPlatformBusSubsystem::OriginOf(const AATCAircraft* Aircraft)
{
	// Parked: the aircraft itself; still on its way: where it will stand (as UTrafficSubsystem puts it there)
	const AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
	if (!Stand || FVector::DistSquared2D(Aircraft->GetActorLocation(), Stand->GetParkingTransform().GetLocation()) < FMath::Square(2000.f))
	{
		return Aircraft ? FTransform(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation()) : FTransform::Identity;
	}
	const FTransform Parking = Stand->GetParkingTransform();
	const float Shift = Aircraft->AircraftType ? Aircraft->AircraftType->GetParkingShiftCm() : 0.f;
	return FTransform(FRotator(0.f, Stand->NoseDirection->GetComponentRotation().Yaw, 0.f), Parking.GetLocation() + Parking.GetUnitAxis(EAxis::X) * Shift);
}

bool UPlatformBusSubsystem::IsRemote(const AATCAircraft* Aircraft) const
{
	const AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
	return Data && BusMesh && StationBays.Num() > 0 && Stand && Aircraft->AircraftType && SeatsOf(Aircraft->AircraftType) > 0
		&& Data->RemoteStands.Contains(Stand->StandTag.GetTagName());
}

UPlatformBusSubsystem::FTurn* UPlatformBusSubsystem::TurnOf(const AATCAircraft* Aircraft)
{
	return Aircraft ? Turns.FindByPredicate([Aircraft](const FTurn& Turn) { return Turn.Aircraft.Get() == Aircraft; }) : nullptr;
}

int32 UPlatformBusSubsystem::NearestStation(const FVector& Location) const
{
	int32 Best = 0;
	for (int32 Index = 1; Index < StationBays.Num(); ++Index)
	{
		Best = FVector::DistSquared2D(StationBays[Index].Location, Location) < FVector::DistSquared2D(StationBays[Best].Location, Location) ? Index : Best;
	}
	return Best;
}

int32 UPlatformBusSubsystem::StationFor(const AATCAircraft* Aircraft)
{
	const AStand* Stand = Aircraft->Identity->Stand.Get();
	const FName Key = Stand->StandTag.GetTagName();
	if (const int32* Known = StationOf.Find(Key))
	{
		return *Known;
	}
	int32 Best = NearestStation(Stand->GetActorLocation());
	const URoadNetworkData* Network = URoadNetworkData::ForWorld(GetWorld());
	const FVector Ahead = OriginOf(Aircraft).TransformPosition(FVector((Aircraft->AircraftType ? Aircraft->AircraftType->GetNoseOffsetCm() : 1700.f) + 1200.f, 0.0, 0.0));
	int32 Edge = INDEX_NONE;
	float Along = 0.f;
	if (Network && Network->FindNearest(Ahead, Edge, Along, [](int32) { return true; }))
	{
		float Shortest = TNumericLimits<float>::Max();
		StationDistance.Add(Key, FVector::Dist2D(Ahead, StationBays[Best].Location) * 1.4f);
		for (int32 Station = 0; Station < StationBays.Num(); ++Station)
		{
			const int32 From = StationBays[Station].Edge;
			if (From == INDEX_NONE)
			{
				continue;
			}
			const int32 Start = Network->Edges[From].B, End = Network->Edges[Edge].A;
			const TArray<FRoadStep> Route = Network->FindRoute(Start, End);
			if (Route.Num() == 0 && Start != End)
			{
				continue;
			}
			float Length = 0.f;
			for (const FRoadStep& Step : Route)
			{
				Length += Network->Edges[Step.Edge].LengthCm;
			}
			if (Length < Shortest)
			{
				Shortest = Length;
				Best = Station;
				StationDistance.Add(Key, Length);
			}
		}
	}
	StationOf.Add(Key, Best);
	return Best;
}

FTransform UPlatformBusSubsystem::BayOf(int32 Station, int32 Bay) const
{
	const FStationBay& Stop = StationBays[Station];
	return FTransform(Stop.Forward.Rotation(), Stop.Location - Stop.Forward * (FMath::Clamp(Bay, 0, BusBays - 1) * BusBaySpacing));
}

int32 UPlatformBusSubsystem::FreeBay(int32 Station) const
{
	for (int32 Bay = 0; Bay < BusBays; ++Bay)
	{
		const bool bTaken = Buses.ContainsByPredicate([Station, Bay](const FBus& Bus)
		{
			return Bus.Station == Station && Bus.Bay == Bay && (Bus.State == EBus::Idle || Bus.State == EBus::ToStation || Bus.State == EBus::Unloading);
		});
		if (!bTaken)
		{
			return Bay;
		}
	}
	return INDEX_NONE;
}

int32 UPlatformBusSubsystem::FreeSlot(const AATCAircraft* Aircraft)
{
	const int32 SlotCount = Aircraft ? SidesFor(Aircraft).Num() : 0;
	for (int32 Slot = 0; Slot < SlotCount; ++Slot)
	{
		const bool bTaken = Buses.ContainsByPredicate([Aircraft, Slot](const FBus& Bus)
		{
			return Bus.Aircraft.Get() == Aircraft && Bus.Slot == Slot && (Bus.State == EBus::ToAircraft || Bus.State == EBus::AtAircraft || Bus.State == EBus::Turning);
		});
		if (!bTaken)
		{
			return Slot;
		}
	}
	return INDEX_NONE;
}

AGroundVehicle* UPlatformBusSubsystem::GetBus(int32 Index) const
{
	return Buses.IsValidIndex(Index) ? Buses[Index].Vehicle.Get() : nullptr;
}

int32 UPlatformBusSubsystem::FindBusy() const
{
	// Best a bus at an aircraft, else one on its way there
	for (const EBus State : { EBus::AtAircraft, EBus::ToAircraft, EBus::Holding, EBus::Turning, EBus::ToStation })
	{
		const int32 Index = Buses.IndexOfByPredicate([State](const FBus& Bus) { return Bus.State == State && Bus.Vehicle.IsValid(); });
		if (Index != INDEX_NONE)
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

int32 UPlatformBusSubsystem::SpawnBus(int32 Station, const FTransform* Place)
{
	if (!BusMesh || !StationBays.IsValidIndex(Station) || Buses.Num() >= CVarPlatformBuses.GetValueOnGameThread())
	{
		return INDEX_NONE;
	}
	const int32 Bay = Place ? INDEX_NONE : FreeBay(Station);
	if (!Place && Bay == INDEX_NONE)
	{
		return INDEX_NONE;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	Params.ObjectFlags |= RF_Transient;
	AGroundVehicle* Vehicle = GetWorld()->SpawnActor<AGroundVehicle>(AGroundVehicle::StaticClass(), Place ? *Place : BayOf(Station, Bay), Params);
	if (!Vehicle)
	{
		return INDEX_NONE;
	}
	Vehicle->SetModels(BusMesh);
	FBus& Bus = Buses.AddDefaulted_GetRef();
	Bus.Vehicle = Vehicle;
	Bus.Station = Station;
	Bus.Bay = Bay;
	return Buses.Num() - 1;
}

void UPlatformBusSubsystem::RemoveBus(int32 Index)
{
	if (AGroundVehicle* Vehicle = Buses[Index].Vehicle.Get())
	{
		if (URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>())
		{
			Road->RemoveErrand(Vehicle);
		}
		Vehicle->Destroy();
	}
	Buses.RemoveAt(Index);
}

bool UPlatformBusSubsystem::Dispatch(FTurn& Turn, bool bBoarding, int32 Passengers)
{
	AATCAircraft* Aircraft = Turn.Aircraft.Get();
	if (!Aircraft)
	{
		return false;
	}
	// No place by the door free: one may come already, and wait on the road nearby
	const int32 Slot = FreeSlot(Aircraft);
	int32 Holding = 0;
	for (const FBus& Bus : Buses)
	{
		Holding += Bus.Aircraft.Get() == Aircraft && Bus.Slot == INDEX_NONE && (Bus.State == EBus::ToAircraft || Bus.State == EBus::Holding) ? 1 : 0;
	}
	if (Slot == INDEX_NONE && Holding >= BusHoldingPerAircraft)
	{
		return false;
	}
	// One that waits at this station, else a new one there, else one that waits at another station
	int32 Pick = Buses.IndexOfByPredicate([&Turn](const FBus& Bus) { return Bus.State == EBus::Idle && Bus.Station == Turn.Station && Bus.Vehicle.IsValid(); });
	if (Pick == INDEX_NONE)
	{
		Pick = SpawnBus(Turn.Station);
	}
	if (Pick == INDEX_NONE)
	{
		Pick = Buses.IndexOfByPredicate([](const FBus& Bus) { return Bus.State == EBus::Idle && Bus.Vehicle.IsValid(); });
	}
	if (Pick == INDEX_NONE)
	{
		return false;
	}
	const float Side = SidesFor(Aircraft)[FMath::Max(Slot, 0)];
	FBus& Bus = Buses[Pick];
	Bus.Aircraft = Aircraft;
	Bus.Slot = Slot;
	Bus.Side = Side;
	Bus.bBoarding = bBoarding;
	Bus.Passengers = Passengers;
	Bus.State = EBus::ToAircraft;
	SendToAircraft(Pick);
	return true;
}

void UPlatformBusSubsystem::SendToAircraft(int32 Index)
{
	FBus& Bus = Buses[Index];
	AGroundVehicle* Vehicle = Bus.Vehicle.Get();
	AATCAircraft* Aircraft = Bus.Aircraft.Get();
	if (!Vehicle || !Aircraft)
	{
		return;
	}
	const FTransform Origin = OriginOf(Aircraft);
	TArray<FVector> Approach;
	for (const FVector& Local : ApproachTo(Aircraft->AircraftType, Bus.Side))
	{
		Approach.Add(Origin.TransformPosition(Local));
	}
	const bool bWait = Bus.Slot == INDEX_NONE;   // no place free yet: it stops on the road nearby
	// Out of the bay: ahead, onto the lane
	TArray<FVector> Depart;
	if (Bus.Bay != INDEX_NONE)
	{
		const FVector Ahead = Vehicle->GetActorForwardVector().GetSafeNormal2D();
		Depart.Add(URoadNetworkData::RightOf(Vehicle->GetActorLocation() + Ahead * 900.f, Ahead, -0.6f * BusBayRight));
	}
	Bus.Bay = INDEX_NONE;
	TWeakObjectPtr<UPlatformBusSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak(Vehicle);
	auto Arrived = [Self, Weak]()
	{
		if (UPlatformBusSubsystem* Subsystem = Self.Get())
		{
			Subsystem->ArrivedAtAircraft(Weak);
		}
	};
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Road || !Road->SendErrand(Vehicle, Depart, Approach, BusRoadSpeed, Arrived, bWait))
	{
		// No way over the roads: it waits where it is, never straight over the apron (21-12-2026 user spec "ground vehicle road network")
		if (!bWait)
		{
			UE_LOG(LogATC, Warning, TEXT("Platform bus: no road to %s: it waits where it is"), *Aircraft->Identity->Callsign.ToString());
		}
		Bus.State = EBus::Holding;
	}
}

void UPlatformBusSubsystem::ArrivedAtAircraft(TWeakObjectPtr<AGroundVehicle> Vehicle)
{
	const int32 Found = Buses.IndexOfByPredicate([&Vehicle](const FBus& Each) { return Each.Vehicle == Vehicle; });
	if (Found != INDEX_NONE && Buses[Found].State == EBus::ToAircraft)
	{
		Buses[Found].State = Buses[Found].Slot == INDEX_NONE ? EBus::Holding : EBus::AtAircraft;
		Buses[Found].Timer = 0.f;
	}
}

void UPlatformBusSubsystem::DriveIntoSlot(int32 Index, int32 Slot)
{
	FBus& Bus = Buses[Index];
	AGroundVehicle* Vehicle = Bus.Vehicle.Get();
	const AATCAircraft* Aircraft = Bus.Aircraft.Get();
	if (!Vehicle || !Aircraft)
	{
		return;
	}
	Bus.Slot = Slot;
	Bus.Side = SidesFor(Aircraft)[Slot];
	Bus.State = EBus::ToAircraft;
	const FTransform Origin = OriginOf(Aircraft);
	TArray<FVector> Approach;
	for (const FVector& Local : ApproachTo(Aircraft->AircraftType, Bus.Side))
	{
		Approach.Add(Origin.TransformPosition(Local));
	}
	TWeakObjectPtr<UPlatformBusSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak(Vehicle);
	Vehicle->Drive(Approach, BusApronKt, false, [Self, Weak]()
	{
		if (UPlatformBusSubsystem* Subsystem = Self.Get())
		{
			Subsystem->ArrivedAtAircraft(Weak);
		}
	});
}

void UPlatformBusSubsystem::LeaveAircraft(int32 Index)
{
	FBus& Bus = Buses[Index];
	AGroundVehicle* Vehicle = Bus.Vehicle.Get();
	const AATCAircraft* Aircraft = Bus.Aircraft.Get();
	if (!Vehicle || !Aircraft)
	{
		SendHome(Index);
		return;
	}
	Bus.State = EBus::Turning;
	TArray<FVector> Back;
	const FTransform Origin = OriginOf(Aircraft);
	for (const FVector& Local : BackOut(Aircraft->AircraftType, Bus.Side))
	{
		Back.Add(Origin.TransformPosition(Local));
	}
	TWeakObjectPtr<UPlatformBusSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak(Vehicle);
	Vehicle->Drive(Back, 5.f, true, [Self, Weak]()
	{
		UPlatformBusSubsystem* Subsystem = Self.Get();
		const int32 Found = Subsystem ? Subsystem->Buses.IndexOfByPredicate([&Weak](const FBus& Each) { return Each.Vehicle == Weak; }) : INDEX_NONE;
		if (Found != INDEX_NONE && Subsystem->Buses[Found].State == EBus::Turning)
		{
			Subsystem->SendHome(Found);
		}
	});
}

void UPlatformBusSubsystem::SendHome(int32 Index)
{
	FBus& Bus = Buses[Index];
	AGroundVehicle* Vehicle = Bus.Vehicle.Get();
	if (!Vehicle)
	{
		return;
	}
	const AATCAircraft* Aircraft = Bus.Aircraft.Get();
	TArray<FVector> Depart;
	if (Aircraft && Bus.State == EBus::Turning)
	{
		const FTransform Origin = OriginOf(Aircraft);
		for (const FVector& Local : LeaveFrom(Aircraft->AircraftType, Bus.Side))
		{
			Depart.Add(Origin.TransformPosition(Local));
		}
	}
	// The station of that stand, else the nearest with room
	int32 Station = Aircraft && Aircraft->Identity->Stand ? StationFor(Aircraft) : Bus.Station, Bay = FreeBay(Station);
	if (Bay == INDEX_NONE)
	{
		Station = NearestStation(Vehicle->GetActorLocation());
		Bay = FreeBay(Station);
	}
	for (int32 Each = 0; Each < StationBays.Num() && Bay == INDEX_NONE; ++Each)
	{
		Station = Each;
		Bay = FreeBay(Each);
	}
	Bus.Aircraft = nullptr;
	Bus.bBoarding = false;
	Bus.State = EBus::ToStation;
	Bus.Station = Station;
	Bus.Bay = Bay == INDEX_NONE ? BusBays - 1 : Bay;   // all full: it goes to the last one and then to the garage
	const FTransform Place = BayOf(Station, Bus.Bay);
	const FVector Forward = Place.GetUnitAxis(EAxis::X);
	const TArray<FVector> Approach = { URoadNetworkData::RightOf(Place.GetLocation() - Forward * 1500.f, Forward, -BusBayRight), Place.GetLocation() };
	TWeakObjectPtr<UPlatformBusSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak(Vehicle);
	auto Arrived = [Self, Weak]()
	{
		if (UPlatformBusSubsystem* Subsystem = Self.Get())
		{
			const int32 Found = Subsystem->Buses.IndexOfByPredicate([&Weak](const FBus& Each) { return Each.Vehicle == Weak; });
			if (Found != INDEX_NONE && Subsystem->Buses[Found].State == EBus::ToStation)
			{
				Subsystem->Buses[Found].State = EBus::Unloading;
				Subsystem->Buses[Found].Timer = Subsystem->Buses[Found].Passengers > 0 ? BusUnloadSeconds : 3.f;
			}
		}
	};
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if (!Road || !Road->SendErrand(Vehicle, Depart, Approach, BusRoadSpeed, Arrived))
	{
		// No way over the roads: only off the aircraft, then it stays parked there (never straight over the apron)
		UE_LOG(LogATC, Warning, TEXT("Platform bus: no road back to the station: it stays parked at (%.0f, %.0f) m"), Vehicle->GetActorLocation().X / 100.f,
			Vehicle->GetActorLocation().Y / 100.f);
		Bus.State = EBus::Idle;
		if (Depart.Num() > 0)
		{
			Vehicle->Drive(Depart, BusApronKt);
		}
	}
}

void UPlatformBusSubsystem::StartTurn(AATCAircraft* Aircraft, bool bParked)
{
	if (!IsRemote(Aircraft) || TurnOf(Aircraft))
	{
		return;
	}
	const int32 Seats = SeatsOf(Aircraft->AircraftType);
	FTurn& Turn = Turns.AddDefaulted_GetRef();
	Turn.Aircraft = Aircraft;
	Turn.Started = Now();
	Turn.Since = Now();
	Turn.Station = StationFor(Aircraft);
	if (!bParked)
	{
		// Landed: buses for its passengers drive to the stand already
		Turn.Phase = ETurn::Arriving;
		Turn.OnBoard = FMath::RoundToInt(Seats * Random.FRandRange(0.75f, 0.95f));
		Turn.ToBoard = FMath::RoundToInt(Seats * Random.FRandRange(0.75f, 0.95f));
		Turn.Total = Turn.OnBoard;
		Turn.DriveSeconds = StationDistance.FindRef(Aircraft->Identity->Stand->StandTag.GetTagName()) / BusDriveCms + 40.f;
		Aircraft->Identity->bBoarding = true;
		UE_LOG(LogATC, Display, TEXT("Platform bus: %s to remote stand %s, %d passengers; buses from station %s"), *Aircraft->Identity->Callsign.ToString(),
			*Aircraft->Identity->Stand->StandTag.ToString(), Turn.OnBoard, *Data->Stations[Turn.Station].Name.ToString());
		return;
	}
	// Parked at the start: the last bus with passengers is at the door already (a third of them; the others boarded already)
	Turn.Phase = ETurn::Done;
	Turn.ParkedAt = Now();
	const uint32 Hash = GetTypeHash(Aircraft->Identity->Stand->StandTag.GetTagName());
	if (Hash % 3 != 0)
	{
		return;
	}
	const float Side = SidesFor(Aircraft)[0];
	const FTransform Place = BusSpot(Aircraft->AircraftType, Side) * OriginOf(Aircraft);
	const int32 Index = SpawnBus(Turn.Station, &Place);
	if (Index == INDEX_NONE)
	{
		return;
	}
	FBus& Bus = Buses[Index];
	Bus.Aircraft = Aircraft;
	Bus.Slot = 0;
	Bus.Side = Side;
	Bus.bBoarding = true;
	Bus.Passengers = Random.RandRange(15, FMath::Min(Capacity, Seats));
	Bus.State = EBus::AtAircraft;
	Turn.Phase = ETurn::Boarding;
	Turn.Total = Bus.Passengers;
	Aircraft->Identity->bBoarding = true;
}

bool UPlatformBusSubsystem::RestartTurn(AATCAircraft* Aircraft)
{
	if (!IsRemote(Aircraft))
	{
		return false;
	}
	const int32 Old = Turns.IndexOfByPredicate([Aircraft](const FTurn& Turn) { return Turn.Aircraft.Get() == Aircraft; });
	if (Old != INDEX_NONE)
	{
		EndTurn(Old, TEXT("started again"));
	}
	StartTurn(Aircraft, false);
	FTurn* Turn = TurnOf(Aircraft);
	if (Turn)
	{
		Turn->ParkedAt = Now();
	}
	return Turn != nullptr;
}

void UPlatformBusSubsystem::EndTurn(int32 Index, const TCHAR* Why)
{
	FTurn Turn = Turns[Index];
	Turns.RemoveAt(Index);
	AATCAircraft* Aircraft = Turn.Aircraft.Get();
	if (Aircraft)
	{
		Aircraft->Identity->bBoarding = false;
	}
	// Its buses go home
	for (int32 Each = 0; Each < Buses.Num(); ++Each)
	{
		FBus& Bus = Buses[Each];
		if (Bus.Aircraft != Turn.Aircraft || !Bus.Vehicle.IsValid())
		{
			continue;
		}
		if (Bus.State == EBus::AtAircraft && Aircraft)
		{
			LeaveAircraft(Each);
		}
		else if (Bus.State == EBus::ToAircraft || Bus.State == EBus::AtAircraft || Bus.State == EBus::Holding)
		{
			SendHome(Each);
		}
	}
	if (Turn.Phase != ETurn::Done)
	{
		UE_LOG(LogATC, Display, TEXT("Platform bus: %s %s while %s"), Aircraft ? *Aircraft->Identity->Callsign.ToString() : TEXT("aircraft"), Why,
			BusPhaseName(int32(Turn.Phase)));
	}
}

void UPlatformBusSubsystem::UpdateTurn(int32 Index, float DeltaTime)
{
	FTurn& Turn = Turns[Index];
	AATCAircraft* Aircraft = Turn.Aircraft.Get();
	if (!Aircraft)
	{
		EndTurn(Index, TEXT("gone"));
		return;
	}
	// Away from the stand (pushed back, or towed): finished
	if (Turn.ParkedAt >= 0.f && Aircraft->PushbackController->GetState() != EPushbackState::Parked)
	{
		EndTurn(Index, TEXT("left"));
		return;
	}
	const float Time = Now();
	if (Turn.Phase != ETurn::Done && Turn.ParkedAt >= 0.f && Time - Turn.ParkedAt > BusHoldLimitSeconds)
	{
		UE_LOG(LogATC, Warning, TEXT("Platform bus: %s waited %.0f s at the stand for buses; it goes now"), *Aircraft->Identity->Callsign.ToString(), Time - Turn.ParkedAt);
		Turn.Phase = ETurn::Done;
		Aircraft->Identity->bBoarding = false;
		for (int32 Each = 0; Each < Buses.Num(); ++Each)
		{
			if (Buses[Each].Aircraft == Turn.Aircraft && Buses[Each].State == EBus::AtAircraft)
			{
				LeaveAircraft(Each);
			}
			else if (Buses[Each].Aircraft == Turn.Aircraft && (Buses[Each].State == EBus::ToAircraft || Buses[Each].State == EBus::Holding))
			{
				SendHome(Each);
			}
		}
		return;
	}
	auto Mine = [&Turn](const FBus& Bus, bool bBoarding)
	{
		return Bus.Aircraft == Turn.Aircraft && Bus.bBoarding == bBoarding && Bus.Vehicle.IsValid();
	};
	// The flow through the door: whole passengers per tick
	Turn.Flow = FMath::Min(Turn.Flow + DeltaTime * BusFlowPerSecond, 3.f);

	// A bus that waits nearby, or is on its way to wait, gets a place by the door when one is free, before a new bus is sent
	// (first the ones for the passengers getting off)
	const bool bForBoarding = Turn.Phase == ETurn::Cleaning || Turn.Phase == ETurn::Boarding;
	for (int32 Each = 0; Each < Buses.Num(); ++Each)
	{
		FBus& Bus = Buses[Each];
		if (!Mine(Bus, bForBoarding) || Bus.Slot != INDEX_NONE || (Bus.State != EBus::Holding && Bus.State != EBus::ToAircraft))
		{
			continue;
		}
		const int32 Slot = FreeSlot(Aircraft);
		if (Slot == INDEX_NONE)
		{
			break;
		}
		if (Bus.State == EBus::Holding)
		{
			DriveIntoSlot(Each, Slot);
		}
		else
		{
			Bus.Slot = Slot;   // still on the road: on to the door instead
			Bus.Side = SidesFor(Aircraft)[Slot];
			SendToAircraft(Each);
		}
	}
	// Towed to a hangar after this (UHangarTowSubsystem): nobody boards
	if (Aircraft->Identity->bTowToHangar)
	{
		Turn.ToBoard = 0;
	}

	switch (Turn.Phase)
	{
	case ETurn::Arriving:
	case ETurn::Deboarding:
	{
		if (Turn.Phase == ETurn::Arriving)
		{
			Turn.Flow = 0.f;
			if (Turn.ParkedAt >= 0.f && Time - Turn.ParkedAt > BusDoorsOpenSeconds)
			{
				Turn.Phase = ETurn::Deboarding;
				Turn.Since = Time;
			}
		}
		// Into the buses at the door, the first slot first; a full one drives off
		while (Turn.Phase == ETurn::Deboarding && Turn.Flow >= 1.f && Turn.OnBoard > 0)
		{
			int32 Into = INDEX_NONE;
			for (int32 Each = 0; Each < Buses.Num(); ++Each)
			{
				const FBus& Bus = Buses[Each];
				if (Mine(Bus, false) && Bus.State == EBus::AtAircraft && Bus.Passengers < Capacity && (Into == INDEX_NONE || Bus.Slot < Buses[Into].Slot))
				{
					Into = Each;
				}
			}
			if (Into == INDEX_NONE)
			{
				break;
			}
			++Buses[Into].Passengers;
			--Turn.OnBoard;
			Turn.Flow -= 1.f;
		}
		for (int32 Each = 0; Each < Buses.Num(); ++Each)
		{
			const FBus& Bus = Buses[Each];
			if (Mine(Bus, false) && Bus.State == EBus::AtAircraft && (Bus.Passengers >= Capacity || (Turn.OnBoard == 0 && Turn.Phase == ETurn::Deboarding)))
			{
				LeaveAircraft(Each);
			}
		}
		// Enough room coming for the ones still on board (three buses at a time)
		int32 Room = 0;
		for (const FBus& Bus : Buses)
		{
			Room += Mine(Bus, false) && (Bus.State == EBus::ToAircraft || Bus.State == EBus::AtAircraft || Bus.State == EBus::Holding) ? Capacity - Bus.Passengers : 0;
		}
		while (Room < Turn.OnBoard && Dispatch(Turn, false, 0))
		{
			Room += Capacity;
		}
		if (Turn.Phase == ETurn::Deboarding && Turn.OnBoard == 0)
		{
			// Everybody off: cleaning, and the new passengers come (the buses drive meanwhile)
			Turn.Phase = ETurn::Cleaning;
			Turn.Since = Time;
			Turn.Boarded = 0;
		}
		// The buses with the new passengers leave the station in time to be there when the cleaning is done (all who get off have a bus)
		const float UntilBoarding = Turn.Phase == ETurn::Cleaning ? BusCleaningSeconds : Turn.Phase == ETurn::Deboarding ? Turn.OnBoard / BusFlowPerSecond + BusCleaningSeconds
			: Turn.ParkedAt >= 0.f ? BusDoorsOpenSeconds - (Time - Turn.ParkedAt) + Turn.OnBoard / BusFlowPerSecond + BusCleaningSeconds : TNumericLimits<float>::Max();
		while (Room >= Turn.OnBoard && Turn.ToBoard > 0 && UntilBoarding <= Turn.DriveSeconds)
		{
			const int32 Load = BusLoadFor(Turn.ToBoard);
			if (!Dispatch(Turn, true, Load))
			{
				break;
			}
			Turn.ToBoard -= Load;
		}
		break;
	}
	case ETurn::Cleaning:
	case ETurn::Boarding:
	{
		if (Turn.Phase == ETurn::Cleaning)
		{
			Turn.Flow = 0.f;
			if (Time - Turn.Since > BusCleaningSeconds)
			{
				Turn.Phase = ETurn::Boarding;
				Turn.Since = Time;
			}
		}
		// Out of the buses at the door, up the stairs
		while (Turn.Phase == ETurn::Boarding && Turn.Flow >= 1.f)
		{
			const int32 From = Buses.IndexOfByPredicate([&Mine](const FBus& Bus) { return Mine(Bus, true) && Bus.State == EBus::AtAircraft && Bus.Passengers > 0; });
			if (From == INDEX_NONE)
			{
				break;
			}
			--Buses[From].Passengers;
			++Turn.Boarded;
			Turn.Flow -= 1.f;
		}
		bool bComing = false;
		for (int32 Each = 0; Each < Buses.Num(); ++Each)
		{
			const FBus& Bus = Buses[Each];
			// A bus for the ones getting off that came too late: everybody is off, back empty
			if (Mine(Bus, false) && Bus.State == EBus::AtAircraft)
			{
				LeaveAircraft(Each);
				continue;
			}
			if (Mine(Bus, false) && (Bus.State == EBus::ToAircraft || Bus.State == EBus::Holding))
			{
				SendHome(Each);
				continue;
			}
			if (Mine(Bus, true) && Bus.State == EBus::AtAircraft && Bus.Passengers == 0 && Turn.Phase == ETurn::Boarding)
			{
				LeaveAircraft(Each);
			}
			bComing |= Mine(Bus, true) && (Bus.State == EBus::ToAircraft || Bus.State == EBus::AtAircraft || Bus.State == EBus::Holding) && Bus.Passengers > 0;
		}
		// The passengers from the terminal, a bus full at a time
		while (Turn.ToBoard > 0)
		{
			const int32 Load = BusLoadFor(Turn.ToBoard);
			if (!Dispatch(Turn, true, Load))
			{
				break;
			}
			Turn.ToBoard -= Load;
			bComing = true;
		}
		if (Turn.Phase == ETurn::Boarding && Turn.ToBoard == 0 && !bComing)
		{
			Turn.Phase = ETurn::Done;
			Aircraft->Identity->bBoarding = false;
			UE_LOG(LogATC, Display, TEXT("Platform bus: %s boarded by bus (%d passengers, %.0f s at the stand)"), *Aircraft->Identity->Callsign.ToString(), Turn.Boarded,
				Time - FMath::Max(Turn.ParkedAt, Turn.Started));
		}
		break;
	}
	default:
		break;
	}
}

void UPlatformBusSubsystem::HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
	if (!Aircraft || !Data)
	{
		return;
	}
	if (EventTag == TAG_ATC_Event_Traffic_Landed)
	{
		StartTurn(Aircraft, false);
	}
	else if (EventTag == TAG_ATC_Event_Taxi_Arrived && !Aircraft->Identity->bRemoveAtRouteEnd
		&& !(Aircraft->Identity->bTowToHangar && Aircraft->PushbackController->GetState() == EPushbackState::Completed))   // (not at the end of a tow)
	{
		StartTurn(Aircraft, false);
		FTurn* Turn = TurnOf(Aircraft);
		if (Turn && Turn->ParkedAt < 0.f)
		{
			Turn->ParkedAt = Now();
		}
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed)
	{
		const int32 Index = Turns.IndexOfByPredicate([Aircraft](const FTurn& Turn) { return Turn.Aircraft.Get() == Aircraft; });
		if (Index != INDEX_NONE)
		{
			EndTurn(Index, TEXT("removed"));
		}
	}
}

void UPlatformBusSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Data || !BusMesh || StationBays.Num() == 0)
	{
		return;
	}
	Buses.RemoveAll([](const FBus& Bus) { return !Bus.Vehicle.IsValid(); });
	for (int32 Index = Turns.Num() - 1; Index >= 0; --Index)
	{
		UpdateTurn(Index, DeltaTime);
	}
	// At the terminal: everybody out, then it waits for the next; too many waiting there: back to the garage
	for (int32 Index = Buses.Num() - 1; Index >= 0; --Index)
	{
		FBus& Bus = Buses[Index];
		if (Bus.State != EBus::Unloading)
		{
			continue;
		}
		Bus.Timer -= DeltaTime;
		if (Bus.Timer > 0.f)
		{
			continue;
		}
		Bus.Passengers = 0;
		Bus.State = EBus::Idle;
		const int32 Station = Bus.Station;
		int32 Waiting = 0;
		for (const FBus& Other : Buses)
		{
			Waiting += Other.State == EBus::Idle && Other.Station == Station ? 1 : 0;
		}
		if (Waiting > BusIdlePerStation || Bus.Bay == BusBays - 1)
		{
			RemoveBus(Index);
		}
	}
	// Aircraft on a remote stand at the start (or put there by a scenario): boarding is going on
	CheckTimer -= DeltaTime;
	if (CheckTimer > 0.f)
	{
		return;
	}
	CheckTimer = 2.f;
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		const AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
		if (Stand && Stand->GetOccupant() == Aircraft && Aircraft->PushbackController->GetState() == EPushbackState::Parked && Aircraft->TaxiController->GetState() == ETaxiState::Idle
			&& !Aircraft->IsLanding() && !TurnOf(Aircraft) && FVector::DistSquared2D(Aircraft->GetActorLocation(), Stand->GetParkingTransform().GetLocation()) < FMath::Square(2000.f)
			&& IsRemote(Aircraft))
		{
			StartTurn(Aircraft, true);
		}
	}
}

FString UPlatformBusSubsystem::Describe() const
{
	int32 States[7] = {};
	int32 Passengers = 0;
	for (const FBus& Bus : Buses)
	{
		++States[FMath::Clamp(int32(Bus.State), 0, 6)];
		Passengers += Bus.Passengers;
	}
	FString Text = FString::Printf(TEXT("%d buses (%d waiting at a station, %d to an aircraft, %d waiting near one, %d at an aircraft, %d turning, %d back, %d unloading), %d passengers in them; %d aircraft"),
		Buses.Num(), States[0], States[1], States[6], States[2], States[3], States[4], States[5], Passengers, Turns.Num());
	for (const FTurn& Turn : Turns)
	{
		const AATCAircraft* Aircraft = Turn.Aircraft.Get();
		if (Aircraft && Turn.Phase != ETurn::Done)
		{
			Text += FString::Printf(TEXT("; %s %s %s (on board %d, to board %d, boarded %d)"), *Aircraft->Identity->Callsign.ToString(),
				Aircraft->Identity->Stand ? *Aircraft->Identity->Stand->StandTag.ToString() : TEXT("-"), BusPhaseName(int32(Turn.Phase)), Turn.OnBoard, Turn.ToBoard, Turn.Boarded);
		}
	}
	return Text;
}

FString UPlatformBusSubsystem::DescribeBus(int32 Index) const
{
	if (!Buses.IsValidIndex(Index))
	{
		return TEXT("no bus");
	}
	static const TCHAR* States[] = { TEXT("waiting at station"), TEXT("to"), TEXT("at"), TEXT("turning away from"), TEXT("back to station"), TEXT("unloading at station"), TEXT("waiting near") };
	const FBus& Bus = Buses[Index];
	const AATCAircraft* Aircraft = Bus.Aircraft.Get();
	const AGroundVehicle* Vehicle = Bus.Vehicle.Get();
	const URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	const FString Traffic = Road && Vehicle ? Road->DescribeVehicle(Vehicle) : FString();
	return FString::Printf(TEXT("bus %d %s %s%s, %d passengers%s at %.0f %.0f m, %.0f km/h%s%s"), Index, States[FMath::Clamp(int32(Bus.State), 0, 6)],
		Aircraft ? *Aircraft->Identity->Callsign.ToString() : Data && Data->Stations.IsValidIndex(Bus.Station) ? *Data->Stations[Bus.Station].Name.ToString() : TEXT("-"),
		!Aircraft ? TEXT("") : Bus.Slot == INDEX_NONE ? TEXT(" (no place by the door yet)") : *FString::Printf(TEXT(" (slot %d, %.1f m left)"), Bus.Slot, -Bus.Side / 100.f), Bus.Passengers, Bus.bBoarding ? TEXT(" boarding") : TEXT(""),
		Vehicle ? Vehicle->GetActorLocation().X / 100.0 : 0.0, Vehicle ? Vehicle->GetActorLocation().Y / 100.0 : 0.0, Vehicle ? Vehicle->GetSpeed() * 0.036f : 0.f,
		Traffic.IsEmpty() ? TEXT("") : TEXT(": "), *Traffic);
}
