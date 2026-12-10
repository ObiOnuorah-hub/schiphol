#include "RoadTrafficSubsystem.h"
#include "RoadNetworkData.h"
#include "GroundVehicle.h"
#include "ATCAircraft.h"
#include "AircraftMovementComponent.h"
#include "ATCUnits.h"
#include "TrafficSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"

static TAutoConsoleVariable<int32> CVarRoadVehicles(TEXT("atc.RoadVehicles"), 30,
	TEXT("Vehicles on the roads of the airport (only inside the fence); 0 = none. Set it before Play, or ATC.Roads <number> while playing"));

namespace
{
	constexpr float RoadLaneOffset = 170.f;   // the right-hand side of a two-way road: 1.7 m from the middle
	constexpr float RoadGap = 300.f;          // standing still: 3 m between bumpers
	constexpr float RoadDecel = 150.f;        // the brakes of AGroundVehicle::SetStopAt
	constexpr float RoadCellCm = 2000.f;

	struct FKind
	{
		const TCHAR* Model;
		float Weight;
		float Speed;
	};
	// What drives around inside the fence (Art/Voertuigen; Bestelbus, Auto and Vrachtwagen from vehicles_blender.py)
	const FKind Kinds[] = {
		{ TEXT("Bestelbus"), 24.f, 1.f }, { TEXT("Auto"), 16.f, 1.f }, { TEXT("Havendienst"), 10.f, 1.f }, { TEXT("Marechaussee"), 7.f, 1.f },
		{ TEXT("Onderhoud"), 9.f, 0.95f }, { TEXT("FollowMe"), 5.f, 1.f }, { TEXT("Tankwagen"), 8.f, 0.8f }, { TEXT("Vrachtwagen"), 10.f, 0.8f },
		{ TEXT("Catering"), 6.f, 0.85f } };
	const FLinearColor CarColours[] = { { 0.75f, 0.76f, 0.76f }, { 0.02f, 0.02f, 0.022f }, { 0.2f, 0.21f, 0.22f }, { 0.45f, 0.46f, 0.48f },
		{ 0.02f, 0.06f, 0.2f }, { 0.4f, 0.02f, 0.02f }, { 0.6f, 0.6f, 0.58f } };

	FIntPoint CellOf(const FVector& Location)
	{
		return FIntPoint(FMath::FloorToInt(Location.X / RoadCellCm), FMath::FloorToInt(Location.Y / RoadCellCm));
	}

	/** The point Along cm over a line, and the direction there. */
	FVector PointOnLine(const TArray<FVector>& Points, float Along, FVector* Direction = nullptr)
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

	float LineLength(const TArray<FVector>& Points)
	{
		float Length = 0.f;
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			Length += float(FVector::Dist(Points[Index - 1], Points[Index]));
		}
		return Length;
	}

	/** The part of a line from From to To cm along it. */
	TArray<FVector> ClipLine(const TArray<FVector>& Points, float From, float To)
	{
		TArray<FVector> Part = { PointOnLine(Points, From) };
		float Walked = 0.f;
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			Walked += float(FVector::Dist(Points[Index - 1], Points[Index]));
			if (Walked > From && Walked < To)
			{
				Part.Add(Points[Index]);
			}
		}
		Part.Add(PointOnLine(Points, To));
		return Part;
	}
}

bool URoadTrafficSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId URoadTrafficSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(URoadTrafficSubsystem, STATGROUP_Tickables);
}

void URoadTrafficSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Random.Initialize(20261210);
	Setup();
	if (Roads)
	{
		Respawn(CVarRoadVehicles.GetValueOnGameThread());
	}
}

void URoadTrafficSubsystem::Deinitialize()
{
	Cars.Reset();
	Others.Reset();
	Super::Deinitialize();
}

void URoadTrafficSubsystem::Setup()
{
	Roads = const_cast<URoadNetworkData*>(URoadNetworkData::ForWorld(GetWorld()));
	if (!Roads)
	{
		return;
	}
	// Junctions: nodes where three or more roads meet; ones closer than 25 m together are one junction
	const int32 NumNodes = Roads->Nodes.Num();
	ClusterOf.Init(INDEX_NONE, NumNodes);
	ClusterMiddle.Reset();
	ClusterRadius.Reset();
	TArray<TArray<int32>> Members;
	for (int32 Node = 0; Node < NumNodes; ++Node)
	{
		if (Roads->Nodes[Node].Edges.Num() < 3 || ClusterOf[Node] != INDEX_NONE)
		{
			continue;
		}
		const int32 Cluster = Members.Num();
		TArray<int32>& List = Members.AddDefaulted_GetRef();
		TArray<int32> Open = { Node };
		ClusterOf[Node] = Cluster;
		while (Open.Num() > 0)
		{
			const int32 Here = Open.Pop();
			List.Add(Here);
			for (int32 Other = 0; Other < NumNodes; ++Other)
			{
				if (ClusterOf[Other] == INDEX_NONE && Roads->Nodes[Other].Edges.Num() >= 3
					&& FVector::DistSquared2D(Roads->Nodes[Other].Location, Roads->Nodes[Here].Location) < FMath::Square(2500.f))
				{
					ClusterOf[Other] = Cluster;
					Open.Add(Other);
				}
			}
		}
	}
	for (const TArray<int32>& List : Members)
	{
		FVector Middle = FVector::ZeroVector;
		for (const int32 Node : List)
		{
			Middle += Roads->Nodes[Node].Location / List.Num();
		}
		float Radius = 0.f;
		for (const int32 Node : List)
		{
			Radius = FMath::Max(Radius, float(FVector::Dist2D(Middle, Roads->Nodes[Node].Location)));
		}
		ClusterMiddle.Add(Middle);
		ClusterRadius.Add(Radius + 900.f);
	}
	ClusterHolder.Init(INDEX_NONE, Members.Num());
	// The parts of the network, with their nodes and dead ends (a trip stays in its part)
	PartOf.Init(INDEX_NONE, NumNodes);
	PartNodes.Reset();
	PartDeadEnds.Reset();
	int32 Ends = 0;
	for (int32 Start = 0; Start < NumNodes; ++Start)
	{
		if (PartOf[Start] != INDEX_NONE)
		{
			continue;
		}
		const int32 Part = PartNodes.AddDefaulted();
		PartDeadEnds.AddDefaulted();
		TArray<int32> Open = { Start };
		PartOf[Start] = Part;
		while (Open.Num() > 0)
		{
			const int32 Here = Open.Pop();
			PartNodes[Part].Add(Here);
			const TArray<int32>& Edges = Roads->Nodes[Here].Edges;
			if (Edges.Num() == 1 && !Roads->Edges[Edges[0]].bTunnel && Roads->Edges[Edges[0]].LengthCm > 2000.f)
			{
				PartDeadEnds[Part].Add(Here);
				++Ends;
			}
			for (const int32 EdgeIndex : Edges)
			{
				const int32 Next = Roads->Edges[EdgeIndex].A == Here ? Roads->Edges[EdgeIndex].B : Roads->Edges[EdgeIndex].A;
				if (PartOf[Next] == INDEX_NONE)
				{
					PartOf[Next] = Part;
					Open.Add(Next);
				}
			}
		}
	}
	UE_LOG(LogATC, Display, TEXT("Road traffic: %s; %d junctions, %d dead ends"), *Roads->Summary, Members.Num(), Ends);
}

UStaticMesh* URoadTrafficSubsystem::Model(FName Name)
{
	if (const TObjectPtr<UStaticMesh>* Known = Models.Find(Name))
	{
		return *Known;
	}
	const FString Package = FString::Printf(TEXT("/Game/Airports/Vehicles/SM_Veh_%s"), *Name.ToString());
	UStaticMesh* Mesh = FPackageName::DoesPackageExist(Package) ? LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s.SM_Veh_%s"), *Package, *Name.ToString())) : nullptr;
	Models.Add(Name, Mesh);
	return Mesh;
}

void URoadTrafficSubsystem::Clear()
{
	for (FCar& Car : Cars)
	{
		AGroundVehicle* Vehicle = Car.Vehicle.Get();
		if (Vehicle && !Car.bErrand)
		{
			Vehicle->Destroy();
		}
	}
	Cars.RemoveAll([](const FCar& Car) { return !Car.bErrand; });   // the ones on an errand stay
	for (int32& Holder : ClusterHolder)
	{
		Holder = INDEX_NONE;
	}
}

void URoadTrafficSubsystem::Respawn(int32 Count)
{
	Clear();
	if (!Roads)
	{
		Setup();
	}
	if (!Roads || Roads->Edges.Num() == 0)
	{
		return;
	}
	for (int32 Index = 0, Tries = 0; Index < Count && Tries < Count * 30; ++Tries)
	{
		Index += SpawnOne(Random.RandHelper(1 << 30)) ? 1 : 0;
	}
	OthersTimer = 0.f;
	UE_LOG(LogATC, Display, TEXT("Road traffic: %d vehicles on the road"), Cars.Num());
}

bool URoadTrafficSubsystem::SpawnOne(int32 Seed)
{
	FRandomStream Stream(Seed);
	const int32 EdgeIndex = Stream.RandHelper(Roads->Edges.Num());
	const FRoadEdge& Edge = Roads->Edges[EdgeIndex];
	if (Edge.bTunnel || Edge.LengthCm < 4000.f)
	{
		return false;
	}
	FRoadStep Step;
	Step.Edge = EdgeIndex;
	Step.bForward = Edge.bOneWay || Stream.FRand() < 0.5f;
	const TArray<FVector> Lane = Roads->LanePoints(Step, RoadLaneOffset);
	const float Along = Stream.FRandRange(0.2f, 0.8f) * LineLength(Lane);
	FVector Direction;
	const FVector Place = PointOnLine(Lane, Along, &Direction);
	for (const FCar& Other : Cars)
	{
		const AGroundVehicle* Vehicle = Other.Vehicle.Get();
		if (Vehicle && FVector::DistSquared2D(Vehicle->GetActorLocation(), Place) < FMath::Square(3000.f))
		{
			return false;
		}
	}
	// Which vehicle
	float Total = 0.f;
	for (const FKind& Kind : Kinds)
	{
		Total += Kind.Weight;
	}
	float Pick = Stream.FRand() * Total;
	const FKind* Kind = &Kinds[0];
	for (const FKind& Each : Kinds)
	{
		Kind = &Each;
		Pick -= Each.Weight;
		if (Pick <= 0.f)
		{
			break;
		}
	}
	UStaticMesh* Mesh = Model(Kind->Model);
	if (!Mesh)
	{
		return false;   // Art/Voertuigen/import_vehicles.py puts them in the project
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AGroundVehicle* Vehicle = GetWorld()->SpawnActor<AGroundVehicle>(AGroundVehicle::StaticClass(), FTransform(Direction.Rotation(), Place), Params);
	if (!Vehicle)
	{
		return false;
	}
	Vehicle->SetModels(Mesh);
	Vehicle->Tags.Add(TEXT("ATC.RoadVehicle"));
	const int32 Paint = Vehicle->Body->GetMaterialIndex(TEXT("Lak"));
	if (Paint != INDEX_NONE)
	{
		if (UMaterialInstanceDynamic* Colour = Vehicle->Body->CreateDynamicMaterialInstance(Paint))
		{
			Colour->SetVectorParameterValue(TEXT("Color"), CarColours[Stream.RandHelper(UE_ARRAY_COUNT(CarColours))]);
		}
	}

	FCar& Car = Cars.AddDefaulted_GetRef();
	Car.Vehicle = Vehicle;
	Car.Model = Kind->Model;
	Car.LengthCm = float(Mesh->GetBoundingBox().GetSize().X);
	Car.SpeedFactor = Kind->Speed * Stream.FRandRange(0.9f, 1.05f);
	Car.Node = Roads->EndOf(Step);
	Car.LastEdge = EdgeIndex;
	Car.Pause = -1.f;
	// The rest of its road first, then a trip
	TArray<FVector> Lead;
	float Walked = 0.f;
	for (int32 Index = 1; Index < Lane.Num(); ++Index)
	{
		Walked += float(FVector::Dist(Lane[Index - 1], Lane[Index]));
		if (Walked > Along + 100.f)
		{
			Lead.Add(Lane[Index]);
		}
	}
	if (!StartTrip(Car, Lead))
	{
		Vehicle->Destroy();
		Cars.Pop();
		return false;
	}
	return true;
}

bool URoadTrafficSubsystem::StartTrip(FCar& Car, const TArray<FVector>& Lead)
{
	if (!Roads->Nodes.IsValidIndex(Car.Node))
	{
		return false;
	}
	// On a junction it may not turn back; at a dead end it has to
	const int32 NotFirst = Roads->Nodes[Car.Node].Edges.Num() > 1 ? Car.LastEdge : INDEX_NONE;
	for (int32 Try = 0; Try < 10; ++Try)
	{
		const TArray<int32>& Ends = PartDeadEnds[PartOf[Car.Node]];
		const TArray<int32>& Anywhere = PartNodes[PartOf[Car.Node]];
		const int32 Target = Ends.Num() > 0 && Random.FRand() < 0.85f ? Ends[Random.RandHelper(Ends.Num())] : Anywhere[Random.RandHelper(Anywhere.Num())];
		if (Target == Car.Node)
		{
			continue;
		}
		const TArray<FRoadStep> Route = Roads->FindRoute(Car.Node, Target, NotFirst);
		float Length = 0.f;
		for (const FRoadStep& Step : Route)
		{
			Length += Roads->Edges[Step.Edge].LengthCm;
		}
		if (Route.Num() > 0 && Length > 30000.f && DriveRoute(Car, Lead, Route))
		{
			return true;
		}
	}
	return false;
}

bool URoadTrafficSubsystem::DriveRoute(FCar& Car, const TArray<FVector>& Lead, const TArray<FRoadStep>& Route, float FirstFrom, float LastTo, const TArray<FVector>& Tail)
{
	AGroundVehicle* Vehicle = Car.Vehicle.Get();
	if (!Vehicle || Route.Num() == 0)
	{
		return false;
	}
	struct FFeature
	{
		int32 Kind;         // 0 junction, 1 crossing, 2 tunnel start, 3 tunnel end
		float Estimate;     // cm along the points before rounding
		FVector Location;
		int32 Cluster = INDEX_NONE;
		bool bStop = false;
	};
	TArray<FFeature> Features;
	TArray<FVector> Points;
	FVector Last = Vehicle->GetActorLocation();
	float Length = 0.f;
	auto Add = [&](const FVector& Point)
	{
		if (FVector::DistSquared2D(Point, Last) < FMath::Square(150.f))
		{
			return;
		}
		Length += float(FVector::Dist(Point, Last));
		Points.Add(Point);
		Last = Point;
	};
	for (const FVector& Point : Lead)
	{
		Add(Point);
	}
	// Standing at a dead end and going back: a loop to the other side of the road
	if (Lead.Num() == 0 && Route[0].Edge == Car.LastEdge)
	{
		const FVector Ahead = Vehicle->GetActorForwardVector().GetSafeNormal2D(), Here = Vehicle->GetActorLocation();
		const FVector Right = URoadNetworkData::RightOf(FVector::ZeroVector, Ahead, 1.f);
		Add(Here + Ahead * 350.f + Right * 80.f);
		Add(Here + Ahead * 700.f - Right * 170.f);
		Add(Here + Ahead * 350.f - Right * 420.f);
	}
	float SpeedSum = 0.f, SpeedLength = 0.f;
	int32 Incoming = Car.LastEdge;
	for (int32 Index = 0; Index < Route.Num(); ++Index)
	{
		const FRoadStep& Step = Route[Index];
		const FRoadEdge& Edge = Roads->Edges[Step.Edge];
		const int32 Start = Roads->StartOf(Step);
		const float StepStart = Length;
		// Only a part of the first and the last step (an errand joins and leaves the road between two nodes)
		const float StepFrom = Index == 0 ? FMath::Clamp(FirstFrom, 0.f, Edge.LengthCm) : 0.f;
		const float StepTo = Index == Route.Num() - 1 ? FMath::Clamp(LastTo, StepFrom, Edge.LengthCm) : Edge.LengthCm;
		const bool bWhole = StepFrom <= 0.f && StepTo >= Edge.LengthCm;
		// The junction at its start: who gives way. Coming from a smaller road than one of the others: stop first.
		if (ClusterOf.IsValidIndex(Start) && ClusterOf[Start] != INDEX_NONE && (Index > 0 || Lead.Num() > 0) && StepFrom <= 0.f)
		{
			FFeature Junction;
			Junction.Kind = 0;
			Junction.Estimate = StepStart;
			Junction.Location = Roads->Nodes[Start].Location;
			Junction.Cluster = ClusterOf[Start];
			const int32 From = Roads->Edges.IsValidIndex(Incoming) ? URoadNetworkData::Rank(Roads->Edges[Incoming].Kind) : 0;
			for (int32 Node = 0; Node < ClusterOf.Num(); ++Node)
			{
				if (ClusterOf[Node] != Junction.Cluster)
				{
					continue;
				}
				for (const int32 Other : Roads->Nodes[Node].Edges)
				{
					Junction.bStop |= Other != Incoming && URoadNetworkData::Rank(Roads->Edges[Other].Kind) > From;
				}
			}
			Features.Add(Junction);
		}
		TArray<FVector> Lane = Roads->LanePoints(Step, RoadLaneOffset);
		const float Scale = LineLength(Lane) / FMath::Max(Edge.LengthCm, 1.f);
		if (!bWhole)
		{
			Lane = ClipLine(Lane, StepFrom * Scale, StepTo * Scale);
		}
		if (Edge.bTunnel && bWhole)
		{
			Features.Add({ 2, StepStart, Lane[0] });
		}
		for (const FVector& Point : Lane)
		{
			Add(Point);
		}
		for (const float Crossing : Edge.Crossings)
		{
			const float At = (Step.bForward ? Crossing : Edge.LengthCm - Crossing) - StepFrom;
			if (At >= 0.f && At <= StepTo - StepFrom)
			{
				Features.Add({ 1, StepStart + At, PointOnLine(Lane, At * Scale) });
			}
		}
		if (Edge.bTunnel && bWhole)
		{
			Features.Add({ 3, Length, Lane.Last() });
		}
		SpeedSum += Edge.SpeedKmh * Edge.LengthCm;
		SpeedLength += Edge.LengthCm;
		Incoming = Step.Edge;
	}
	for (const FVector& Point : Tail)
	{
		Add(Point);
	}
	Features.StableSort([](const FFeature& A, const FFeature& B) { return A.Estimate < B.Estimate; });

	const float Kmh = FMath::Min(SpeedLength > 0.f ? SpeedSum / SpeedLength : 30.f, 50.f) * Car.SpeedFactor;
	Vehicle->Drive(Points, Kmh / 1.852f);
	if (!Vehicle->IsDriving())
	{
		return false;
	}
	// The same places on its own (rounded) line
	Car.Passes.Reset();
	Car.Crossings.Reset();
	Car.Tunnels.Reset();
	float Previous = 0.f, PreviousEstimate = 0.f, TunnelStart = 0.f;
	for (const FFeature& Feature : Features)
	{
		const float Guess = Previous + (Feature.Estimate - PreviousEstimate);
		const float Along = Vehicle->FindAlong(Feature.Location, FMath::Max(Previous, Guess - 3000.f), Guess + 3000.f);
		Previous = Along;
		PreviousEstimate = Feature.Estimate;
		switch (Feature.Kind)
		{
		case 0:
		{
			const float Radius = ClusterRadius[Feature.Cluster];
			if (Car.Passes.Num() > 0 && Car.Passes.Last().Cluster == Feature.Cluster && Along - Car.Passes.Last().Leave < Radius)
			{
				Car.Passes.Last().Leave = Along + Radius;
				break;
			}
			FPass& Pass = Car.Passes.AddDefaulted_GetRef();
			Pass.Cluster = Feature.Cluster;
			Pass.Enter = Along - Radius;
			Pass.Leave = Along + Radius;
			Pass.bStop = Feature.bStop;
			break;
		}
		case 1:
			Car.Crossings.Add(Along);
			break;
		case 2:
			TunnelStart = Along;
			break;
		default:
			Car.Tunnels.Add(FVector2f(TunnelStart, Along));
			break;
		}
	}
	Car.Node = Roads->EndOf(Route.Last());
	Car.LastEdge = Route.Last().Edge;
	Car.Stuck = 0.f;
	return true;
}

void URoadTrafficSubsystem::Release(FCar& Car)
{
	const int32 Index = UE_PTRDIFF_TO_INT32(&Car - Cars.GetData());
	for (int32& Holder : ClusterHolder)
	{
		Holder = Holder == Index ? INDEX_NONE : Holder;
	}
}

bool URoadTrafficSubsystem::AircraftNear(const FVector& Point, float Radius) const
{
	for (const FPlane& Plane : Planes)
	{
		if (Plane.Speed < 30.f)
		{
			continue;
		}
		const float Dist = float(FMath::PointDistToSegment(Point, Plane.Tail, Plane.Nose));
		if (Dist < Plane.HalfSpan + 2500.f)
		{
			return true;   // over the road or close to it
		}
		// Coming this way: within reach of the next few seconds
		if (Dist < Radius + Plane.Speed * 8.f)
		{
			const FVector Travel = (Plane.Nose - Plane.Tail).GetSafeNormal2D();
			const FVector ToPoint = (Point - Plane.Location).GetSafeNormal2D();
			if ((Travel | ToPoint) > -0.2f || Dist < 6000.f)
			{
				return true;
			}
		}
	}
	return false;
}

void URoadTrafficSubsystem::UpdateCar(int32 Index, float DeltaTime, const TMap<FIntPoint, TArray<int32>>& Grid)
{
	FCar& Car = Cars[Index];
	AGroundVehicle* Vehicle = Car.Vehicle.Get();
	if (!Vehicle)
	{
		return;
	}
	if (!Vehicle->IsDriving())
	{
		// There: wait a while (at a dead end it has work there), then drive on
		Release(Car);
		Car.Passes.Reset();
		Car.Reason = 5;
		if (Car.bErrand)
		{
			// On an errand: there; the one who sent it takes over (and may move it itself: nothing of the old route stays)
			Car.Crossings.Reset();
			Car.Tunnels.Reset();
			if (Car.bHidden)
			{
				Car.bHidden = false;
				Vehicle->SetActorHiddenInGame(false);
			}
			if (Car.OnArrived)
			{
				Arrived.Add(MoveTemp(Car.OnArrived));
				Car.OnArrived = nullptr;
			}
			return;
		}
		if (Car.Pause < 0.f)
		{
			Car.Pause = Roads->Nodes.IsValidIndex(Car.Node) && Roads->Nodes[Car.Node].Edges.Num() == 1 ? Random.FRandRange(15.f, 70.f) : Random.FRandRange(2.f, 8.f);
		}
		Car.Pause -= DeltaTime;
		if (Car.Pause <= 0.f)
		{
			Car.Pause = StartTrip(Car, {}) ? -1.f : 3.f;
		}
		if (Car.bHidden)
		{
			Car.bHidden = false;
			Vehicle->SetActorHiddenInGame(false);
		}
		return;
	}

	const float Distance = Vehicle->GetDistance(), Speed = Vehicle->GetSpeed(), Total = Vehicle->GetPathLength();
	const float Half = 0.5f * Car.LengthCm, Brake = Speed * Speed / (2.f * RoadDecel);
	float StopAt = TNumericLimits<float>::Max();
	uint8 Reason = 0;
	auto Limit = [&](float At, uint8 Why)
	{
		if (At < StopAt)
		{
			StopAt = At;
			Reason = Why;
		}
	};
	Car.Ghost = FMath::Max(Car.Ghost - DeltaTime, 0.f);

	// The vehicle ahead: something within 1.7 m of its own line, in the next metres
	if (Car.Ghost <= 0.f)
	{
		const float Look = FMath::Max(2500.f, Brake + 1500.f + Car.LengthCm);
		bool bFound = false;
		for (float At = Distance + Half + 100.f; At <= FMath::Min(Distance + Look, Total) && !bFound; At += 200.f)
		{
			const FVector Point = Vehicle->PointAt(At);
			const FIntPoint Cell = CellOf(Point);
			for (int32 DX = -1; DX <= 1 && !bFound; ++DX)
			{
				for (int32 DY = -1; DY <= 1 && !bFound; ++DY)
				{
					const TArray<int32>* List = Grid.Find(Cell + FIntPoint(DX, DY));
					for (int32 Each = 0; List && Each < List->Num() && !bFound; ++Each)
					{
						const FMover& Mover = Movers[(*List)[Each]];
						if (Mover.Vehicle != Vehicle && FVector::DistSquared2D(Mover.Location, Point) < FMath::Square(170.f))
						{
							Limit(At - (Half + Mover.HalfLength + RoadGap), 1);
							bFound = true;
						}
					}
				}
			}
		}
	}

	// Junctions: one vehicle at a time; from a smaller road first stand still
	for (FPass& Pass : Car.Passes)
	{
		if (Distance - Half > Pass.Leave)
		{
			if (ClusterHolder[Pass.Cluster] == Index)
			{
				ClusterHolder[Pass.Cluster] = INDEX_NONE;
			}
			continue;
		}
		if (Distance + Half >= Pass.Enter)
		{
			if (ClusterHolder[Pass.Cluster] == INDEX_NONE)
			{
				ClusterHolder[Pass.Cluster] = Index;   // on it already
			}
			continue;
		}
		const float Line = Pass.Enter - Half - 100.f;
		if (Line - Distance > Brake + 600.f || Car.Ghost > 0.f)
		{
			break;
		}
		if (Pass.bStop && !Pass.bStopped)
		{
			Limit(Line, 3);
			if (Speed < 30.f && Line - Distance < 300.f)
			{
				Car.StopTimer += DeltaTime;
				if (Car.StopTimer > 1.5f)
				{
					Pass.bStopped = true;
					Car.StopTimer = 0.f;
				}
			}
			break;
		}
		if (ClusterHolder[Pass.Cluster] == INDEX_NONE || ClusterHolder[Pass.Cluster] == Index)
		{
			ClusterHolder[Pass.Cluster] = Index;
		}
		else
		{
			Limit(Line, 2);
		}
		break;
	}

	// Aircraft have right of way where the road crosses a taxiway or apron line
	for (const float Crossing : Car.Crossings)
	{
		const float Line = Crossing - Half - 1200.f;
		if (Distance > Line + 50.f)
		{
			continue;   // already over the line: go on
		}
		if (Line - Distance > Brake + 3000.f)
		{
			break;
		}
		if (AircraftNear(Vehicle->PointAt(Crossing), 12000.f))
		{
			Limit(Line, 4);
		}
		break;
	}

	// Waiting too long for another vehicle or a junction (they wait for each other): go anyway, carefully
	Car.Stuck = Speed < 20.f && (Reason == 1 || Reason == 2) ? Car.Stuck + DeltaTime : 0.f;
	if (Car.Stuck > 25.f)
	{
		Car.Ghost = 8.f;
		Car.Stuck = 0.f;
	}
	Vehicle->SetStopAt(StopAt);
	Car.Reason = Speed < 30.f ? Reason : 0;

	// Not seen in a tunnel
	bool bHidden = false;
	for (const FVector2f& Tunnel : Car.Tunnels)
	{
		bHidden |= Distance > Tunnel.X + Half && Distance < Tunnel.Y - Half;
	}
	if (bHidden != Car.bHidden)
	{
		Car.bHidden = bHidden;
		Vehicle->SetActorHiddenInGame(bHidden);
	}
}

void URoadTrafficSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!Roads || Cars.Num() == 0)
	{
		return;
	}
	// The aircraft, once per frame
	Planes.Reset();
	if (const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		for (AActor* Actor : Traffic->GetAllAircraft())
		{
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
			if (!Aircraft || !Aircraft->Movement)
			{
				continue;
			}
			FPlane& Plane = Planes.AddDefaulted_GetRef();
			Aircraft->GetFootprint(Plane.Tail, Plane.Nose, Plane.HalfSpan);
			if (!Aircraft->Movement->bNoseAlongTravel)
			{
				Swap(Plane.Tail, Plane.Nose);   // pushed back: it goes tail first
			}
			Plane.Location = Aircraft->GetActorLocation();
			Plane.Speed = Aircraft->Movement->Speed;
		}
	}
	// Everything on wheels: ours and the ones at the stands
	OthersTimer -= DeltaTime;
	if (OthersTimer <= 0.f)
	{
		OthersTimer = 1.f;
		Others.Reset();
		for (TActorIterator<AGroundVehicle> It(GetWorld()); It; ++It)
		{
			Others.Add(*It);
		}
	}
	Movers.Reset();
	TMap<FIntPoint, TArray<int32>> Grid;
	for (const TWeakObjectPtr<AGroundVehicle>& Other : Others)
	{
		const AGroundVehicle* Vehicle = Other.Get();
		if (!Vehicle || Vehicle->IsAttached())
		{
			continue;
		}
		const UStaticMesh* Mesh = Vehicle->Body->GetStaticMesh();
		const FVector Location = Vehicle->GetActorLocation();
		Grid.FindOrAdd(CellOf(Location)).Add(Movers.Num());
		Movers.Add({ Location, Mesh ? 0.5f * float(Mesh->GetBoundingBox().GetSize().X) : 250.f, Vehicle });
	}
	for (int32 Index = 0; Index < Cars.Num(); ++Index)
	{
		UpdateCar(Index, DeltaTime, Grid);
	}
	// The errands that are there (they may send the vehicle on again)
	TArray<TFunction<void()>> Done = MoveTemp(Arrived);
	Arrived.Reset();
	for (TFunction<void()>& Call : Done)
	{
		Call();
	}
}

bool URoadTrafficSubsystem::SendErrand(AGroundVehicle* Vehicle, const TArray<FVector>& Depart, const TArray<FVector>& Approach, float SpeedFactor, TFunction<void()> OnArrived,
	bool bStayOnRoad)
{
	if (!Roads)
	{
		Setup();
	}
	if (!Vehicle || !Roads || Approach.Num() == 0 || Roads->Edges.Num() == 0)
	{
		return false;
	}
	// Onto the road where it is nearest to the end of Depart, off it where it is nearest to the start of Approach (same part)
	int32 JoinEdge = INDEX_NONE, ExitEdge = INDEX_NONE;
	float JoinAlong = 0.f, ExitAlong = 0.f;
	const FVector Start = Depart.Num() > 0 ? Depart.Last() : Vehicle->GetActorLocation();
	if (!Roads->FindNearest(Start, JoinEdge, JoinAlong, [](int32) { return true; }))
	{
		return false;
	}
	const int32 Part = PartOf[Roads->Edges[JoinEdge].A];
	if (!Roads->FindNearest(Approach[0], ExitEdge, ExitAlong, [this, Part](int32 Edge) { return PartOf[Roads->Edges[Edge].A] == Part; }))
	{
		return false;
	}
	// The shortest way: each way along the road it joins (not against a one-way road), each way along the one it leaves.
	// Against the way it faces when it joins, or the way it must go when it leaves: much longer (no U-turn on the spot)
	const FRoadEdge& Join = Roads->Edges[JoinEdge];
	const FRoadEdge& Exit = Roads->Edges[ExitEdge];
	const FVector Facing = Depart.Num() >= 2 ? Depart.Last() - Depart[Depart.Num() - 2] : Depart.Num() == 1 ? Depart[0] - Vehicle->GetActorLocation() : Vehicle->GetActorForwardVector();
	const FVector Leaving = Approach.Num() >= 2 ? Approach[1] - Approach[0] : FVector::ZeroVector;
	auto Against = [](const FRoadEdge& Edge, float Along, const FVector& Way)
	{
		FVector Direction = FVector::ZeroVector;
		PointOnLine(Edge.Points, Along, &Direction);
		return (Direction.GetSafeNormal2D() | Way.GetSafeNormal2D()) < -0.25;
	};
	TArray<FRoadStep> Best;
	float BestLength = TNumericLimits<float>::Max(), BestFrom = 0.f, BestTo = 0.f;
	for (const bool bJoinForward : { true, false })
	{
		if (!bJoinForward && Join.bOneWay)
		{
			continue;
		}
		const float From = bJoinForward ? JoinAlong : Join.LengthCm - JoinAlong;
		const float JoinPenalty = Against(Join, JoinAlong, bJoinForward ? Facing : -Facing) ? 100000.f : 0.f;
		for (const bool bExitForward : { true, false })
		{
			if (!bExitForward && Exit.bOneWay)
			{
				continue;
			}
			const float To = bExitForward ? ExitAlong : Exit.LengthCm - ExitAlong;
			TArray<FRoadStep> Route;
			float Length = JoinPenalty + (Against(Exit, ExitAlong, bExitForward ? Leaving : -Leaving) ? 100000.f : 0.f);
			if (JoinEdge == ExitEdge && bJoinForward == bExitForward && To > From + 500.f)
			{
				Route.Add({ JoinEdge, bJoinForward });
				Length += To - From;
			}
			else
			{
				const FRoadStep First{ JoinEdge, bJoinForward }, Last{ ExitEdge, bExitForward };
				const TArray<FRoadStep> Middle = Roads->FindRoute(Roads->EndOf(First), Roads->StartOf(Last), JoinEdge);
				if (Middle.Num() == 0 && Roads->EndOf(First) != Roads->StartOf(Last))
				{
					continue;
				}
				Route.Add(First);
				Route.Append(Middle);
				Route.Add(Last);
				Length += Join.LengthCm - From + To;
				for (const FRoadStep& Step : Middle)
				{
					Length += Roads->Edges[Step.Edge].LengthCm;
				}
			}
			if (Length < BestLength)
			{
				Best = MoveTemp(Route);
				BestLength = Length;
				BestFrom = From;
				BestTo = To;
			}
		}
	}
	if (Best.Num() == 0)
	{
		return false;
	}
	FCar* Car = Cars.FindByPredicate([Vehicle](const FCar& Each) { return Each.Vehicle.Get() == Vehicle; });
	if (!Car)
	{
		Car = &Cars.AddDefaulted_GetRef();
		Car->Vehicle = Vehicle;
		Car->Model = TEXT("Errand");
		Car->bErrand = true;
		const UStaticMesh* Mesh = Vehicle->Body->GetStaticMesh();
		Car->LengthCm = Mesh ? float(Mesh->GetBoundingBox().GetSize().X) : 1000.f;
	}
	Release(*Car);
	Car->SpeedFactor = SpeedFactor;
	Car->LastEdge = INDEX_NONE;
	Car->Ghost = 0.f;
	Car->Stuck = 0.f;
	Car->OnArrived = MoveTemp(OnArrived);
	return DriveRoute(*Car, Depart, Best, BestFrom, BestTo, bStayOnRoad ? TArray<FVector>() : Approach);
}

void URoadTrafficSubsystem::RemoveErrand(const AGroundVehicle* Vehicle)
{
	const int32 Index = Cars.IndexOfByPredicate([Vehicle](const FCar& Each) { return Each.Vehicle.Get() == Vehicle; });
	if (Index == INDEX_NONE)
	{
		return;
	}
	Cars.RemoveAt(Index);
	for (int32& Holder : ClusterHolder)
	{
		Holder = Holder == Index ? INDEX_NONE : Holder > Index ? Holder - 1 : Holder;
	}
}

FString URoadTrafficSubsystem::DescribeVehicle(const AGroundVehicle* Vehicle) const
{
	const FCar* Car = Cars.FindByPredicate([Vehicle](const FCar& Each) { return Each.Vehicle.Get() == Vehicle; });
	if (!Car || !Vehicle)
	{
		return FString();
	}
	static const TCHAR* Why[] = { TEXT("free"), TEXT("vehicle ahead"), TEXT("junction"), TEXT("stop sign"), TEXT("aircraft"), TEXT("there") };
	return FString::Printf(TEXT("%s%s, %.0f of %.0f m%s%s"), Vehicle->IsDriving() ? TEXT("driving, ") : TEXT(""), Why[FMath::Min<int32>(Car->Reason, 5)],
		Vehicle->GetDistance() / 100.f, Vehicle->GetPathLength() / 100.f, Car->Ghost > 0.f ? TEXT(", ghost") : TEXT(""), Car->bHidden ? TEXT(", in a tunnel") : TEXT(""));
}

FString URoadTrafficSubsystem::Describe() const
{
	if (!Roads)
	{
		return TEXT("no road network for this map (DA_Roads_<map>: ATC.BakeRoads)");
	}
	int32 Driving = 0, Hidden = 0, Held = 0;
	int32 Why[6] = { 0, 0, 0, 0, 0, 0 };
	float SpeedSum = 0.f;
	for (const FCar& Car : Cars)
	{
		const AGroundVehicle* Vehicle = Car.Vehicle.Get();
		if (!Vehicle)
		{
			continue;
		}
		Driving += Vehicle->IsDriving() && Vehicle->GetSpeed() >= 30.f ? 1 : 0;
		SpeedSum += Vehicle->GetSpeed();
		Hidden += Car.bHidden ? 1 : 0;
		++Why[FMath::Min<int32>(Car.Reason, 5)];
	}
	for (const int32 Holder : ClusterHolder)
	{
		Held += Holder != INDEX_NONE ? 1 : 0;
	}
	int32 Errands = 0;
	for (const FCar& Car : Cars)
	{
		Errands += Car.bErrand ? 1 : 0;
	}
	return FString::Printf(TEXT("%d vehicles (%d on an errand: buses): %d driving (%.0f km/h on average), waiting for a vehicle ahead %d, a junction %d, a stop %d, an aircraft %d; %d at work; %d in a tunnel; %d junctions taken"),
		Cars.Num(), Errands, Driving, Cars.Num() > 0 ? SpeedSum / Cars.Num() * 0.036f : 0.f, Why[1], Why[2], Why[3], Why[4], Why[5], Hidden, Held);
}

void URoadTrafficSubsystem::Show(float Seconds) const
{
	if (!Roads)
	{
		return;
	}
	const FVector Lift(0.0, 0.0, 150.0);
	for (const FRoadEdge& Edge : Roads->Edges)
	{
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			DrawDebugLine(GetWorld(), Edge.Points[Point - 1] + Lift, Edge.Points[Point] + Lift, Edge.bTunnel ? FColor(60, 120, 255) : FColor(60, 230, 90), false, Seconds, 0, 120.f);
		}
		for (const float Crossing : Edge.Crossings)
		{
			DrawDebugSphere(GetWorld(), PointOnLine(Edge.Points, Crossing) + Lift, 500.f, 8, FColor::Red, false, Seconds, 0, 40.f);
		}
	}
	for (int32 Cluster = 0; Cluster < ClusterMiddle.Num(); ++Cluster)
	{
		DrawDebugCircle(GetWorld(), ClusterMiddle[Cluster] + Lift, ClusterRadius[Cluster], 24, FColor::Yellow, false, Seconds, 0, 60.f, FVector(1, 0, 0), FVector(0, 1, 0), false);
	}
}

AGroundVehicle* URoadTrafficSubsystem::GetVehicle(int32 Index) const
{
	return Cars.IsValidIndex(Index) ? Cars[Index].Vehicle.Get() : nullptr;
}

int32 URoadTrafficSubsystem::FindTunnelAhead(float Metres) const
{
	for (int32 Index = 0; Index < Cars.Num(); ++Index)
	{
		const AGroundVehicle* Vehicle = Cars[Index].Vehicle.Get();
		for (const FVector2f& Tunnel : Cars[Index].Tunnels)
		{
			if (Vehicle && !Cars[Index].bHidden && Tunnel.X > Vehicle->GetDistance() && Tunnel.X - Vehicle->GetDistance() < Metres * 100.f)
			{
				return Index;
			}
		}
	}
	return INDEX_NONE;
}
