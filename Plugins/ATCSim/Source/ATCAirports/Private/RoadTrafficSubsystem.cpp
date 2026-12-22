#include "RoadTrafficSubsystem.h"
#include "RoadNetworkData.h"
#include "TaxiGraphData.h"
#include "GroundDepots.h"
#include "Algo/AnyOf.h"
#include "Algo/Count.h"
#include "GroundVehicle.h"
#include "ATCAircraft.h"
#include "AircraftMovementComponent.h"
#include "ATCUnits.h"
#include "TrafficSubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/Material.h"
#include "Materials/MaterialInterface.h"
#include "DrawDebugHelpers.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"

static TAutoConsoleVariable<int32> CVarBrightOnTaxiways(TEXT("atc.BrightOnTaxiways"), 1,
	TEXT("Only the bright vehicles (havendienst, follow-me, LVNL) take a road over a taxiway or runway; 0 = every vehicle. At the start of play"));

static TAutoConsoleVariable<int32> CVarRoadPaint(TEXT("atc.RoadPaint"), 1,
	TEXT("At the start: asphalt under the roads that lie on grass in the map and a dashed centre line on the roads without paint (0 = no)"));
static TAutoConsoleVariable<int32> CVarRoadVehicles(TEXT("atc.RoadVehicles"), 30,
	TEXT("Vehicles on the roads of the airport (only inside the fence); 0 = none. Set it before Play, or ATC.Roads <number> while playing"));

namespace
{
	constexpr float RoadLaneOffset = 170.f;   // the right-hand side of a two-way road: 1.7 m from the middle
	constexpr float RoadGap = 300.f;          // standing still: 3 m between bumpers
	constexpr float RoadDecel = 150.f;        // the brakes of AGroundVehicle::SetStopAt
	constexpr float RoadCellCm = 2000.f;
	const FName LvnlRoad(TEXT("lvnl"));        // a road on grass only the LVNL car takes (ATC.BakeRoads)

	struct FKind
	{
		const TCHAR* Model;
		float Weight;
		float Speed;
	};
	// What drives around inside the fence (Art/Voertuigen; Bestelbus, Auto and Vrachtwagen from vehicles_blender.py). The fuel trucks and
	// the catering come from their depots to the aircraft that need them (UGroundServiceSubsystem), not here
	const FKind Kinds[] = {
		{ TEXT("Bestelbus"), 24.f, 1.f }, { TEXT("Auto"), 16.f, 1.f }, { TEXT("Havendienst"), 10.f, 1.f }, { TEXT("Marechaussee"), 7.f, 1.f },
		{ TEXT("Onderhoud"), 9.f, 0.95f }, { TEXT("FollowMe"), 5.f, 1.f }, { TEXT("Vrachtwagen"), 10.f, 0.8f }, { TEXT("LVNL"), 4.f, 1.f } };
	// On a round past three places, not to one place and back
	bool DoesRounds(FName Model) { return Model == TEXT("Havendienst") || Model == TEXT("Marechaussee") || Model == TEXT("FollowMe"); }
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
	BuildRoadPaint();
	if (Roads)
	{
		Respawn(CVarRoadVehicles.GetValueOnGameThread());
	}
}

void URoadTrafficSubsystem::BuildRoadPaint()
{
	// User 22-12-2026: "make the cars liek follow the road as paintoed on the grpounf and if it isnt good quality make the road"
	if (!Roads || PaintActor || CVarRoadPaint.GetValueOnGameThread() <= 0)
	{
		return;
	}
	UStaticMesh* Plane = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Plane.Plane"));
	UMaterialInterface* White = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Roads/M_RoadPaint.M_RoadPaint"));
	UMaterialInterface* Asphalt = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/EHAM/EHAM_V34_0/Materials/Decal_AsphaltMedium_m.Decal_AsphaltMedium_m"));
	if (!Plane || !White || !Asphalt)
	{
		return;
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	PaintActor = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	if (!PaintActor)
	{
		return;
	}
	USceneComponent* Root = NewObject<USceneComponent>(PaintActor, TEXT("Root"), RF_Transient);
	PaintActor->SetRootComponent(Root);
	Root->RegisterComponent();
	auto NewLayer = [this, Plane, Root](const TCHAR* Name, UMaterialInterface* Material)
	{
		UInstancedStaticMeshComponent* Layer = NewObject<UInstancedStaticMeshComponent>(PaintActor, FName(Name), RF_Transient);
		Layer->SetMobility(EComponentMobility::Static);
		Layer->SetStaticMesh(Plane);
		Layer->SetMaterial(0, Material);
		Layer->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Layer->SetCastShadow(false);
		Layer->bSelectable = false;
		Layer->SetupAttachment(Root);
		Layer->RegisterComponent();
		PaintActor->AddInstanceComponent(Layer);
		return Layer;
	};
	// What lies there in the map: 1 the terrain photo (grass, fields), 0 something else (a road, a taxiway), -1 nothing to hit
	auto Ground = [this](const FVector& At)
	{
		FHitResult Hit;
		const FCollisionQueryParams Query(SCENE_QUERY_STAT(ATCRoadPaint), true);
		if (!GetWorld()->LineTraceSingleByChannel(Hit, At + FVector(0.0, 0.0, 3000.0), At - FVector(0.0, 0.0, 3000.0), ECC_Visibility, Query))
		{
			return -1;
		}
		const UPrimitiveComponent* Component = Hit.GetComponent();
		const UMaterialInterface* Material = Component ? Component->GetMaterial(0) : nullptr;
		const UMaterial* Base = Material ? Material->GetMaterial() : nullptr;
		return Base && Base->GetFName() == FName(TEXT("M_TerrainVT")) ? 1 : 0;
	};
	TArray<FTransform> Road, Dashes;
	int32 Paved = 0, Painted = 0, BesideRoad = 0, Unknown = 0;
	for (const FRoadEdge& Edge : Roads->Edges)
	{
		if (Edge.bTunnel || Edge.Points.Num() < 2)
		{
			continue;
		}
		if (Edge.Kind == FName(TEXT("lvnl")))
		{
			// On grass in the map: a 3.5 m service road of asphalt, a little above the grass; only where it is grass across (not
			// beside a road of the map that the OSM line runs next to)
			for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
			{
				const FVector P = Edge.Points[Point - 1], Q = Edge.Points[Point];
				const double Length = FVector::Dist2D(P, Q);
				if (Length <= 1.0)
				{
					continue;
				}
				const FVector Middle = (P + Q) * 0.5;
				const FVector Side = FVector(-(Q - P).Y, (Q - P).X, 0.0).GetSafeNormal() * 600.0;
				const int32 Here = Ground(Middle), Left = Ground(Middle + Side), Right = Ground(Middle - Side);
				if (Here == 0 || Left == 0 || Right == 0)
				{
					++BesideRoad;
					continue;
				}
				Unknown += Here < 0 ? 1 : 0;
				Road.Add(FTransform(FRotator(0.0, (Q - P).Rotation().Yaw, 0.0), Middle + FVector(0.0, 0.0, 8.0), FVector((Length + 100.0) / 100.0, 3.5, 1.0)));
			}
			++Paved;
			continue;
		}
		// A two-way road without paint in the map (under a quarter of it): a 3 m dash every 9 m on its middle, not within 15 m of
		// its ends (the junctions) nor 30 m of a taxi line it crosses
		if (Edge.bOneWay || Edge.PaintShare < 0.f || Edge.PaintShare >= 0.25f || Edge.LengthCm < 5000.f)
		{
			continue;
		}
		++Painted;
		double Walked = 0.0;
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			const FVector P = Edge.Points[Point - 1], Q = Edge.Points[Point];
			const double Length = FVector::Dist(P, Q);
			if (Length < 1.0)
			{
				continue;
			}
			for (double At = FMath::CeilToDouble(Walked / 900.0) * 900.0; At + 300.0 <= Walked + Length; At += 900.0)
			{
				const double Middle = At + 150.0;
				const bool bNearCrossing = Algo::AnyOf(Edge.Crossings, [Middle](float Crossing) { return FMath::Abs(Middle - Crossing) < 3000.0; });
				if (Middle < 1500.0 || Middle > Edge.LengthCm - 1500.0 || bNearCrossing)
				{
					continue;
				}
				const FVector Where = FMath::Lerp(P, Q, (Middle - Walked) / Length);
				Dashes.Add(FTransform(FRotator(0.0, (Q - P).Rotation().Yaw, 0.0), Where + FVector(0.0, 0.0, 4.0), FVector(3.0, 0.12, 1.0)));
			}
			Walked += Length;
		}
	}
	if (Road.Num() > 0)
	{
		NewLayer(TEXT("RoadAsphalt"), Asphalt)->AddInstances(Road, false, true);
	}
	if (Dashes.Num() > 0)
	{
		NewLayer(TEXT("RoadCentreLines"), White)->AddInstances(Dashes, false, true);
	}
	const FVector Sample = Dashes.Num() > 0 ? Dashes[Dashes.Num() / 3].GetLocation() / 100.0 : FVector::ZeroVector;
	UE_LOG(LogATC, Display, TEXT("Road paint: asphalt under %d roads on grass (%d pieces; %d left out beside a road of the map, %d over nothing hit), a centre line on %d roads without paint in the map (%d dashes, one at %.0f %.0f m)"),
		Paved, Road.Num(), BesideRoad, Unknown, Painted, Dashes.Num(), Sample.X, Sample.Y);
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
	bBrightOnly = CVarBrightOnTaxiways.GetValueOnGameThread() != 0;
	CostTaxiways();
	// The parts of the network, with their nodes and dead ends (a trip stays in its part; not over a taxiway: only the bright
	// vehicles go there, and they find their way over the whole network)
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
				if (PartOf[Next] == INDEX_NONE && Roads->Edges[EdgeIndex].Kind != LvnlRoad && !Roads->TaxiwayRoad[EdgeIndex])   // nor the LVNL roads
				{
					PartOf[Next] = Part;
					Open.Add(Next);
				}
			}
		}
	}
	// The parts as they are over the taxiways too (an errand to a remote stand, SendErrand)
	OpenPartOf.Init(INDEX_NONE, NumNodes);
	for (int32 Start = 0, NumParts = 0; Start < NumNodes; ++Start)
	{
		if (OpenPartOf[Start] != INDEX_NONE)
		{
			continue;
		}
		TArray<int32> Open = { Start };
		OpenPartOf[Start] = NumParts;
		while (Open.Num() > 0)
		{
			const int32 Here = Open.Pop();
			for (const int32 EdgeIndex : Roads->Nodes[Here].Edges)
			{
				const int32 Next = Roads->Edges[EdgeIndex].A == Here ? Roads->Edges[EdgeIndex].B : Roads->Edges[EdgeIndex].A;
				if (OpenPartOf[Next] == INDEX_NONE && Roads->Edges[EdgeIndex].Kind != LvnlRoad)
				{
					OpenPartOf[Next] = NumParts;
					Open.Add(Next);
				}
			}
		}
		++NumParts;
	}
	// The homes: per depot a dead end round the buildings within 250 m of it (a yard, a dock), else its own road node
	DepotHomes.Reset();
	for (const FGroundDepot& Depot : GroundDepots)
	{
		const FVector Where(Depot.X * 100.f, Depot.Y * 100.f, 0.f);
		int32 Best = INDEX_NONE;
		double BestDist = FMath::Square(25000.0);
		for (const int32 Node : HomeDeadEnds)
		{
			const double Dist = FVector::DistSquared2D(Roads->Nodes[Node].Location, Where);
			if (Dist < BestDist)
			{
				BestDist = Dist;
				Best = Node;
			}
		}
		if (Best == INDEX_NONE)
		{
			// A depot far from the buildings (LVNL at Schiphol-Oost): the nearest road there, else the nearest road round the buildings
			Best = NearestNode(Where, 40000.f);
		}
		if (Best == INDEX_NONE)
		{
			BestDist = TNumericLimits<double>::Max();
			for (const int32 Node : HomeNodes)
			{
				const double Dist = FVector::DistSquared2D(Roads->Nodes[Node].Location, Where);
				if (Dist < BestDist)
				{
					BestDist = Dist;
					Best = Node;
				}
			}
		}
		TArray<FString> Lives;
		FString(Depot.Models).ParseIntoArray(Lives, TEXT(","));
		for (const FString& Each : Lives)
		{
			if (Best != INDEX_NONE)
			{
				DepotHomes.FindOrAdd(FName(*Each)).Add(Best);
			}
		}
	}
	UE_LOG(LogATC, Display, TEXT("Road traffic: %s; %d junctions, %d dead ends; %d of %d nodes round the buildings"), *Roads->Summary, Members.Num(), Ends,
		HomeNodes.Num(), NumNodes);
	// The LVNL round: the road nearest each radar and the tower at the Polderbaan that its home can reach (over the LVNL roads)
	const TArray<int32>* LvnlHome = DepotHomes.Find(TEXT("LVNL"));
	auto Place = [this, LvnlHome](const FServicePlace& Each)
	{
		int32 Node = NearestNode(FVector(Each.X * 100.f, Each.Y * 100.f, 0.f), 60000.f);
		Node = LvnlHome && LvnlHome->Num() > 0 && Node != INDEX_NONE && Roads->FindRoute((*LvnlHome)[0], Node, INDEX_NONE, true).Num() > 0 ? Node : INDEX_NONE;
		UE_LOG(LogATC, Display, TEXT("Road traffic: LVNL round %s: %s"), Each.Name, Node == INDEX_NONE ? TEXT("no road near")
			: *FString::Printf(TEXT("road %.0f m from it"), FVector::Dist2D(Roads->Nodes[Node].Location, FVector(Each.X * 100.f, Each.Y * 100.f, 0.f)) / 100.f));
		return Node;
	};
	LvnlRadarNodes.Reset();
	for (const FServicePlace& Radar : LvnlRadars)
	{
		if (const int32 Node = Place(Radar); Node != INDEX_NONE)
		{
			LvnlRadarNodes.Add(Node);
		}
	}
	LvnlTowerNode = Place(LvnlTower);
}

// 15-12-2026 the user: "the vehicles just drive on the taxiways", "around the Schiphol building there are roads". So a road over a
// taxiway costs time: a main taxiway (only letters: A, B, V, Z ...) or a runway 5 minutes, a link (A19, N4) 1 minute, a line
// without a name 20 s; the lines of the aprons and the stands nothing. The trips stay on the roads round the terminal and the piers
// (the part reached without crossing a main taxiway, with the most stands); the ring over the grass between the taxiways only where
// a vehicle has to (a tunnel is free)
void URoadTrafficSubsystem::CostTaxiways()
{
	const int32 NumNodes = Roads->Nodes.Num();
	Roads->ExtraSeconds.Init(0.f, Roads->Edges.Num());
	Roads->TaxiwayRoad.Init(false, Roads->Edges.Num());
	CrossesTaxiway.Init(false, Roads->Edges.Num());
	UnderRunway.Init(false, Roads->Edges.Num());
	Roads->AtGround.Init(false, Roads->Edges.Num());
	TunnelCrossings.Reset();
	TaxiwayTrips.Reset();
	bHome.Init(false, NumNodes);
	HomeNodes.Reset();
	HomeDeadEnds.Reset();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph)
	{
		return;
	}
	constexpr float Cell = 5000.f, MainSeconds = 300.f, LinkSeconds = 60.f, LineSeconds = 20.f;
	struct FSegment { FVector2D A, B; int32 Edge; float ZA, ZB; };
	TArray<FSegment> Segments;
	TMap<FIntPoint, TArray<int32>> Grid;
	auto CellsOf = [](const FVector2D& A, const FVector2D& B, TFunctionRef<void(const FIntPoint&)> Each)
	{
		for (int32 X = FMath::FloorToInt(FMath::Min(A.X, B.X) / Cell); X <= FMath::FloorToInt(FMath::Max(A.X, B.X) / Cell); ++X)
		{
			for (int32 Y = FMath::FloorToInt(FMath::Min(A.Y, B.Y) / Cell); Y <= FMath::FloorToInt(FMath::Max(A.Y, B.Y) / Cell); ++Y)
			{
				Each(FIntPoint(X, Y));
			}
		}
	};
	for (int32 EdgeIndex = 0; EdgeIndex < Graph->Edges.Num(); ++EdgeIndex)
	{
		const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
		if (Edge.Kind == ETaxiEdgeKind::Apron || Edge.Kind == ETaxiEdgeKind::LeadIn)
		{
			continue;
		}
		for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
		{
			const int32 Segment = Segments.Add({ FVector2D(Edge.Points[Index - 1]), FVector2D(Edge.Points[Index]), EdgeIndex, float(Edge.Points[Index - 1].Z), float(Edge.Points[Index].Z) });
			CellsOf(Segments[Segment].A, Segments[Segment].B, [&Grid, Segment](const FIntPoint& Key) { Grid.FindOrAdd(Key).Add(Segment); });
		}
	}
	FString TunnelDepths;   // the tunnels: how deep (m), * = no getting on or off there
	auto Side = [](const FVector2D& P, const FVector2D& Q, const FVector2D& R) { return FVector2D::CrossProduct(Q - P, R - P); };
	for (int32 RoadIndex = 0; RoadIndex < Roads->Edges.Num(); ++RoadIndex)
	{
		const FRoadEdge& Road = Roads->Edges[RoadIndex];
		TSet<int32> Crossed;
		struct FUnder { float At; float Depth; int32 Edge; };
		TArray<FUnder> Under;   // a tunnel: where along it (cm from A), how deep under the taxi line
		TSet<FIntPoint> Seen;   // a piece of road and a taxi segment in two cells of the grid: once
		float Walked = 0.f;
		for (int32 Index = 1; Index < Road.Points.Num(); ++Index)
		{
			const FVector2D A(Road.Points[Index - 1]), B(Road.Points[Index]);
			CellsOf(A, B, [&](const FIntPoint& Key)
			{
				if (const TArray<int32>* There = Grid.Find(Key))
				{
					for (const int32 Segment : *There)
					{
						const FSegment& S = Segments[Segment];
						bool bSeen = false;
						if (Side(A, B, S.A) * Side(A, B, S.B) < 0.0 && Side(S.A, S.B, A) * Side(S.A, S.B, B) < 0.0 && (Seen.Add(FIntPoint(Index, Segment), &bSeen), !bSeen))
						{
							Crossed.Add(S.Edge);
							const double Before = Side(S.A, S.B, A), After = Side(S.A, S.B, B);
							const double OnRoad = Before / (Before - After), OnLine = Side(A, B, S.A) / (Side(A, B, S.A) - Side(A, B, S.B));
							const float RoadZ = FMath::Lerp(float(Road.Points[Index - 1].Z), float(Road.Points[Index].Z), float(OnRoad));
							Under.Add({ Walked + float(OnRoad * FVector2D::Distance(A, B)), FMath::Lerp(S.ZA, S.ZB, float(OnLine)) - RoadZ, S.Edge });
						}
					}
				}
			});
			Walked += float(FVector2D::Distance(A, B));
		}
		// The tunnels of OpenStreetMap: no vehicle goes out of sight any more (21-12-2026 the user: "no tunnel, just let them drive
		// through"), and everyone may take them as before. Deep under a taxi line (2.5 m or more: the ramps of the map) it drives
		// under it; less deep it crosses it as any road does, giving way to aircraft. Over a runway it never drives: a tunnel that
		// is not deep there stays out of sight as before (UnderRunway)
		if (Road.bTunnel)
		{
			Under.Sort([](const FUnder& A, const FUnder& B) { return A.At < B.At; });
			TArray<float> Stops;
			FString Told;
			for (const FUnder& Each : Under)
			{
				const FTaxiGraphEdge& Line = Graph->Edges[Each.Edge];
				const bool bRunway = Line.Kind == ETaxiEdgeKind::Runway;
				const bool bDeep = Each.Depth >= 250.f;
				UnderRunway[RoadIndex] |= bRunway && !bDeep;
				if (!bDeep && !bRunway && (Stops.Num() == 0 || Each.At - Stops.Last() > 1000.f))
				{
					Stops.Add(Each.At);   // a taxi line in two cells of the grid: once
				}
				Told += FString::Printf(TEXT("%s%s %s %.1f m deep"), Told.IsEmpty() ? TEXT("") : TEXT(", "), bRunway ? TEXT("runway") : TEXT("taxiway"),
					*(bRunway ? Line.Runway : Line.Taxiway).ToString(), Each.Depth / 100.f);
			}
			if (Stops.Num() > 0)
			{
				TunnelCrossings.Add(RoadIndex, MoveTemp(Stops));
			}
			// A covered road at ground level (along or under a pier: its lowest point less than 2.5 m under the nearest taxi node,
			// within 400 m) and over no taxi line deep: a vehicle may join or leave the roads there (FindNearest), as on any road
			float Lowest = TNumericLimits<float>::Max();
			for (const FVector& Point : Road.Points)
			{
				Lowest = FMath::Min(Lowest, float(Point.Z));
			}
			const FVector Middle = PointOnLine(Road.Points, Road.LengthCm * 0.5f);
			double NearestNode = FMath::Square(40000.0);
			float Surface = TNumericLimits<float>::Lowest();
			for (const FTaxiGraphNode& Node : Graph->Nodes)
			{
				const double Dist = FVector::DistSquared2D(Node.Location, Middle);
				if (Dist < NearestNode)
				{
					NearestNode = Dist;
					Surface = float(Node.Location.Z);
				}
			}
			Roads->AtGround[RoadIndex] = !UnderRunway[RoadIndex] && NearestNode < FMath::Square(40000.0) && Surface - Lowest < 250.f && !Under.ContainsByPredicate([](const FUnder& Each) { return Each.Depth >= 250.f; });
			TunnelDepths += FString::Printf(TEXT(" %d:%.1f%s"), RoadIndex, (Surface - Lowest) / 100.f, Roads->AtGround[RoadIndex] ? TEXT("") : TEXT("*"));
			if (!Told.IsEmpty())
			{
				UE_LOG(LogATC, Display, TEXT("Road traffic: tunnel road %d (%.0f m): %s -> %s"), RoadIndex, Road.LengthCm / 100.f, *Told,
					UnderRunway[RoadIndex] ? TEXT("stays a tunnel (out of sight)") : TunnelCrossings.Contains(RoadIndex) ? TEXT("open, gives way there") : TEXT("open, under it"));
			}
			continue;
		}
		// Each taxiway once per road; all lines without a name together once
		TSet<FName> Names;
		bool bLine = false;
		float Seconds = 0.f;
		for (const int32 EdgeIndex : Crossed)
		{
			const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
			const bool bRunway = Edge.Kind == ETaxiEdgeKind::Runway || Edge.Kind == ETaxiEdgeKind::Exit || Edge.Kind == ETaxiEdgeKind::Crossing;
			const FName Name = bRunway ? Edge.Runway : Edge.Taxiway;
			if (Name.IsNone())
			{
				Seconds += bLine ? 0.f : LineSeconds;
				bLine = true;
				continue;
			}
			CrossesTaxiway[RoadIndex] = true;
			bool bAlreadyIn = false;
			Names.Add(Name, &bAlreadyIn);
			if (!bAlreadyIn)
			{
				const FString Text = Name.ToString();
				const bool bLink = Algo::AnyOf(Text, [](TCHAR Char) { return FChar::IsDigit(Char); });
				Seconds += bRunway || !bLink ? MainSeconds : LinkSeconds;
			}
		}
		Roads->ExtraSeconds[RoadIndex] = Seconds;
		Roads->TaxiwayRoad[RoadIndex] = bBrightOnly && CrossesTaxiway[RoadIndex];
	}
	UE_LOG(LogATC, Display, TEXT("Road traffic: %d roads cross a taxiway or runway: %s"), Algo::CountIf(CrossesTaxiway, [](bool b) { return b; }),
		bBrightOnly ? TEXT("only for havendienst, follow-me and LVNL") : TEXT("for everyone (atc.BrightOnTaxiways 0)"));
	UE_LOG(LogATC, Display, TEXT("Road traffic: %d tunnels are open roads (%d covered at ground level: on and off the road there too; %d over a taxi line: give way there), %d under a runway stay tunnels"),
		Algo::CountIf(Roads->Edges, [](const FRoadEdge& Edge) { return Edge.bTunnel; }) - Algo::CountIf(UnderRunway, [](bool b) { return b; }),
		Algo::CountIf(Roads->AtGround, [](bool b) { return b; }), TunnelCrossings.Num(), Algo::CountIf(UnderRunway, [](bool b) { return b; }));
	UE_LOG(LogATC, Display, TEXT("Road traffic: tunnel depths under the nearest taxi node (road:m, * = not on or off there):%s"), *TunnelDepths);
	// The roads only the LVNL car takes (on grass in the map, ATC.BakeRoads): 10 hours, so the others never do
	for (int32 RoadIndex = 0; RoadIndex < Roads->Edges.Num(); ++RoadIndex)
	{
		Roads->ExtraSeconds[RoadIndex] += Roads->Edges[RoadIndex].Kind == LvnlRoad ? 36000.f : 0.f;
	}
	// The roads round the buildings: the part without a main taxiway crossed that has the most stands near it
	TArray<FVector2D> Stands;
	for (const FTaxiGraphNode& Node : Graph->Nodes)
	{
		if (!Node.Stand.IsNone())
		{
			Stands.Add(FVector2D(Node.Location));
		}
	}
	TArray<int32> Zone;
	Zone.Init(INDEX_NONE, NumNodes);
	int32 BestZone = INDEX_NONE, BestStands = 0;
	for (int32 Start = 0, NumZones = 0; Start < NumNodes; ++Start)
	{
		if (Zone[Start] != INDEX_NONE)
		{
			continue;
		}
		TArray<int32> Open = { Start }, Members;
		Zone[Start] = NumZones;
		while (Open.Num() > 0)
		{
			const int32 Here = Open.Pop();
			Members.Add(Here);
			for (const int32 EdgeIndex : Roads->Nodes[Here].Edges)
			{
				const FRoadEdge& Edge = Roads->Edges[EdgeIndex];
				const int32 Next = Edge.A == Here ? Edge.B : Edge.A;
				if (Roads->ExtraSeconds[EdgeIndex] < MainSeconds && !Roads->TaxiwayRoad[EdgeIndex] && Zone[Next] == INDEX_NONE)
				{
					Zone[Next] = NumZones;
					Open.Add(Next);
				}
			}
		}
		int32 Near = 0;
		for (const FVector2D& Stand : Stands)
		{
			Near += Algo::AnyOf(Members, [this, &Stand](int32 Node) { return FVector2D::DistSquared(FVector2D(Roads->Nodes[Node].Location), Stand) < FMath::Square(30000.f); }) ? 1 : 0;
		}
		if (Near > BestStands)
		{
			BestStands = Near;
			BestZone = NumZones;
		}
		++NumZones;
	}
	for (int32 Node = 0; Node < NumNodes; ++Node)
	{
		if (BestZone != INDEX_NONE && Zone[Node] == BestZone)
		{
			bHome[Node] = true;
			HomeNodes.Add(Node);
			const TArray<int32>& Edges = Roads->Nodes[Node].Edges;
			if (Edges.Num() == 1 && !Roads->Edges[Edges[0]].bTunnel && Roads->Edges[Edges[0]].LengthCm > 2000.f)
			{
				HomeDeadEnds.Add(Node);
			}
		}
	}
}

int32 URoadTrafficSubsystem::NearestNode(const FVector& Where, float MaxCm, int32 Part) const
{
	int32 Best = INDEX_NONE;
	double BestDist = FMath::Square(double(MaxCm));
	for (int32 Node = 0; Node < Roads->Nodes.Num(); ++Node)
	{
		if (Roads->Nodes[Node].Edges.Num() == 0 || (Part != INDEX_NONE && PartOf[Node] != Part))
		{
			continue;
		}
		const double Dist = FVector::DistSquared2D(Roads->Nodes[Node].Location, Where);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			Best = Node;
		}
	}
	return Best;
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
	if (Edge.bTunnel || Edge.LengthCm < 4000.f || (HomeNodes.Num() > 0 && (!bHome[Edge.A] || !bHome[Edge.B] || Roads->ExtraSeconds[EdgeIndex] > 0.f)))
	{
		return false;   // only on the roads round the buildings, not on one over a taxiway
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
	// Its home: the depot of its kind, a car its own car park (a dead end); half of them are on their way home now
	const TArray<int32>* Homes = DepotHomes.Find(Car.Model);
	Car.Home = Homes && Homes->Num() > 0 ? (*Homes)[Stream.RandHelper(Homes->Num())] : HomeDeadEnds.Num() > 0 ? HomeDeadEnds[Stream.RandHelper(HomeDeadEnds.Num())] : INDEX_NONE;
	Car.bOut = Stream.FRand() < 0.5f;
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
	// 15-12-2026 ("every vehicle has a task"): from home on an errand (a dead end round the buildings: a building, a dock, a gate), the
	// airport's own cars and the marechaussee on a round past three places, then back home and stay there a while
	auto DriveTo = [this, &Car, &Lead, NotFirst](int32 Target)
	{
		const bool bReach = PartOf[Target] == PartOf[Car.Node] || IsBright(Car.Model);   // the bright ones over the whole network
		const TArray<FRoadStep> Route = Target != Car.Node && bReach ? Roads->FindRoute(Car.Node, Target, NotFirst, MayCross(Car)) : TArray<FRoadStep>();
		return Route.Num() > 0 && DriveRoute(Car, Lead, Route);
	};
	while (Car.Stops.Num() > 0)
	{
		if (DriveTo(Car.Stops.Pop()))
		{
			return true;
		}
	}
	if (Car.bOut && Car.Home != INDEX_NONE && DriveTo(Car.Home))
	{
		Car.bOut = false;
		return true;
	}
	// LVNL: two of the radars and then the tower at the Polderbaan (Stops is taken from the back), then home
	if (Car.Model == TEXT("LVNL") && (LvnlRadarNodes.Num() > 0 || LvnlTowerNode != INDEX_NONE))
	{
		TArray<int32> Radars = LvnlRadarNodes;
		Car.Stops.Reset();
		if (LvnlTowerNode != INDEX_NONE)
		{
			Car.Stops.Add(LvnlTowerNode);
		}
		for (int32 Count = 0; Count < 2 && Radars.Num() > 0; ++Count)
		{
			Car.Stops.Add(Radars[Random.RandHelper(Radars.Num())]);
			Radars.Remove(Car.Stops.Last());
		}
		Car.bOut = Car.Home != INDEX_NONE;
		while (Car.Stops.Num() > 0)
		{
			if (DriveTo(Car.Stops.Pop()))
			{
				return true;
			}
		}
	}
	for (int32 Try = 0; Try < 10; ++Try)
	{
		// Round the buildings when it can get there (CostTaxiways), else in its own part of the network
		const bool bToHome = HomeNodes.Num() > 0 && PartOf[HomeNodes[0]] == PartOf[Car.Node];
		const TArray<int32>& Ends = bToHome ? HomeDeadEnds : PartDeadEnds[PartOf[Car.Node]];
		const TArray<int32>& Anywhere = bToHome ? HomeNodes : PartNodes[PartOf[Car.Node]];
		const int32 Target = Ends.Num() > 0 && Random.FRand() < 0.85f ? Ends[Random.RandHelper(Ends.Num())] : Anywhere[Random.RandHelper(Anywhere.Num())];
		if (Target == Car.Node)
		{
			continue;
		}
		const TArray<FRoadStep> Route = Roads->FindRoute(Car.Node, Target, NotFirst, MayCross(Car));
		float Length = 0.f;
		for (const FRoadStep& Step : Route)
		{
			Length += Roads->Edges[Step.Edge].LengthCm;
		}
		if (Route.Num() > 0 && Length > 30000.f && DriveRoute(Car, Lead, Route))
		{
			Car.bOut = Car.Home != INDEX_NONE;
			if (DoesRounds(Car.Model) && Anywhere.Num() > 0)
			{
				Car.Stops = { Anywhere[Random.RandHelper(Anywhere.Num())], Anywhere[Random.RandHelper(Anywhere.Num())] };
			}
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
	if (Algo::AnyOf(Route, [this](const FRoadStep& Step) { return CrossesTaxiway.IsValidIndex(Step.Edge) && CrossesTaxiway[Step.Edge]; }))
	{
		TaxiwayTrips.FindOrAdd(Vehicle->Body->GetStaticMesh() ? Vehicle->Body->GetStaticMesh()->GetFName() : NAME_None)++;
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
		// Out of sight only in the tunnel under the runway (CostTaxiways); the other tunnels are open roads
		const bool bTunnel = Edge.bTunnel && UnderRunway.IsValidIndex(Step.Edge) && UnderRunway[Step.Edge];
		if (bTunnel && bWhole)
		{
			Features.Add({ 2, StepStart, Lane[0] });
		}
		for (const FVector& Point : Lane)
		{
			Add(Point);
		}
		const TArray<float>* Opened = TunnelCrossings.Find(Step.Edge);
		for (const float Crossing : Opened ? *Opened : Edge.Crossings)
		{
			const float At = (Step.bForward ? Crossing : Edge.LengthCm - Crossing) - StepFrom;
			if (At >= 0.f && At <= StepTo - StepFrom)
			{
				Features.Add({ 1, StepStart + At, PointOnLine(Lane, At * Scale) });
			}
		}
		if (bTunnel && bWhole)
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
			Pass.Where = Feature.Location;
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

float URoadTrafficSubsystem::AircraftNear(const FVector& Point, float Radius) const
{
	float Widest = -1.f;
	for (const FPlane& Plane : Planes)
	{
		if (Plane.Speed < 30.f)
		{
			continue;
		}
		const float Dist = float(FMath::PointDistToSegment(Point, Plane.Tail, Plane.Nose));
		if (Dist < Plane.HalfSpan + 2500.f)
		{
			Widest = FMath::Max(Widest, Plane.HalfSpan);   // over the road or close to it
			continue;
		}
		// Coming this way: within reach of the next few seconds
		if (Dist < Radius + Plane.Speed * 8.f)
		{
			const FVector Travel = (Plane.Nose - Plane.Tail).GetSafeNormal2D();
			const FVector ToPoint = (Point - Plane.Location).GetSafeNormal2D();
			if ((Travel | ToPoint) > -0.2f || Dist < 6000.f)
			{
				Widest = FMath::Max(Widest, Plane.HalfSpan);
			}
		}
	}
	return Widest;
}

bool URoadTrafficSubsystem::BlockRoadNear(const FVector& Point, float RadiusCm, FVector& OutWhere)
{
	if (!Roads)
	{
		return false;
	}
	double Best = FMath::Square(30000.0);
	bool bFound = false;
	for (const FRoadEdge& Edge : Roads->Edges)
	{
		for (int32 Index = 0; Index + 1 < Edge.Points.Num(); ++Index)
		{
			const FVector Closest = FMath::ClosestPointOnSegment(Point, Edge.Points[Index], Edge.Points[Index + 1]);
			const double Dist = FVector::DistSquared2D(Closest, Point);
			if (Dist < Best)
			{
				Best = Dist;
				OutWhere = Closest;
				bFound = true;
			}
		}
	}
	if (bFound)
	{
		RoadBlocks.Add(FVector4f(float(OutWhere.X), float(OutWhere.Y), float(OutWhere.Z), RadiusCm));
		UE_LOG(LogATC, Display, TEXT("Road traffic: road blocked at %.0f %.0f m (%.0f m), vehicles wait before it"), OutWhere.X / 100.0, OutWhere.Y / 100.0, RadiusCm / 100.f);
	}
	return bFound;
}

bool URoadTrafficSubsystem::TrafficFromRight(int32 Index, const FPass& Pass) const
{
	const AGroundVehicle* Me = Cars[Index].Vehicle.Get();
	if (!Me)
	{
		return false;
	}
	const FVector Forward = Me->GetActorForwardVector().GetSafeNormal2D();
	const FVector Right = URoadNetworkData::RightOf(FVector::ZeroVector, Forward, 1.f);
	for (int32 Other = 0; Other < Cars.Num(); ++Other)
	{
		const AGroundVehicle* Them = Cars[Other].Vehicle.Get();
		if (Other == Index || !Them || !Them->IsDriving() || Cars[Other].bHidden)
		{
			continue;
		}
		for (const FPass& Theirs : Cars[Other].Passes)
		{
			if (Theirs.Cluster != Pass.Cluster)
			{
				continue;
			}
			// Coming, not in it yet, within 25 m of its line, not one that has to stop for us anyway
			const float Gap = Theirs.Enter - 0.5f * Cars[Other].LengthCm - Them->GetDistance();
			const FVector Away = (Them->GetActorLocation() - Pass.Where).GetSafeNormal2D();
			if (!Theirs.bStop && Gap > -50.f && Gap < 2500.f && FVector::DotProduct(Away, Right) > 0.6f
				&& FVector::DotProduct(Them->GetActorForwardVector().GetSafeNormal2D(), -Away) > 0.3f)
			{
				return true;
			}
			break;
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
			// At home a while (60 to 240 s), at a stop of a round a moment, at a dead end it has work there
			// LVNL works a while at a radar or the tower (2 to 5 minutes)
			Car.Pause = Car.Node == Car.Home && !Car.bOut ? Random.FRandRange(60.f, 240.f)
				: Car.Model == TEXT("LVNL") && (LvnlRadarNodes.Contains(Car.Node) || Car.Node == LvnlTowerNode) ? Random.FRandRange(120.f, 300.f)
				: Car.Stops.Num() > 0 ? Random.FRandRange(1.f, 4.f)
				: Roads->Nodes.IsValidIndex(Car.Node) && Roads->Nodes[Car.Node].Edges.Num() == 1 ? Random.FRandRange(15.f, 70.f) : Random.FRandRange(2.f, 8.f);
			if (Car.Model == TEXT("LVNL") && (LvnlRadarNodes.Contains(Car.Node) || Car.Node == LvnlTowerNode))
			{
				UE_LOG(LogATC, Display, TEXT("Road traffic: LVNL car at %s (%.0f, %.0f m)"), Car.Node == LvnlTowerNode ? TEXT("the tower at the Polderbaan") : TEXT("a radar"),
					Roads->Nodes[Car.Node].Location.X / 100.f, Roads->Nodes[Car.Node].Location.Y / 100.f);
			}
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
		if (ClusterHolder[Pass.Cluster] == INDEX_NONE && !Pass.bStop && Car.Stuck < 12.f && TrafficFromRight(Index, Pass))
		{
			Limit(Line, 2);   // equal roads: traffic from the right goes first (user 22-12-2026: "normal traffic rules")
		}
		else if (ClusterHolder[Pass.Cluster] == INDEX_NONE || ClusterHolder[Pass.Cluster] == Index)
		{
			ClusterHolder[Pass.Cluster] = Index;
		}
		else
		{
			Limit(Line, 2);
		}
		break;
	}

	// Aircraft have right of way where the road crosses a taxiway or apron line: wait clear of its wing (half its span and
	// 6 m from the line, at least 12 m; user 16-12-2026: "the aircraft always has right of way over a small vehicle")
	for (const float Crossing : Car.Crossings)
	{
		if (Distance > Crossing - Half - 1200.f + 50.f)
		{
			continue;   // already over the line: go on
		}
		if (Crossing - Half - 4600.f - Distance > Brake + 3000.f)
		{
			break;   // the widest wing (an A380) still far
		}
		const float HalfSpan = AircraftNear(Vehicle->PointAt(Crossing), 12000.f);
		const float Line = Crossing - Half - FMath::Max(1200.f, HalfSpan + 600.f);
		if (HalfSpan >= 0.f && Distance <= Line + 50.f)
		{
			Limit(Line, 4);   // past its line already (under where the wing comes): on and over, not stand there
		}
		break;
	}

	// A road the instructor blocked (BlockRoadNear): stop before it; one that is in it already drives out
	for (const FVector4f& Block : RoadBlocks)
	{
		const FVector Centre(Block.X, Block.Y, Block.Z);
		if (FVector::DistSquared2D(Vehicle->GetActorLocation(), Centre) < FMath::Square(Block.W))
		{
			continue;
		}
		for (float At = Distance + Half; At <= FMath::Min(Distance + Half + Brake + 3000.f, Total); At += 300.f)
		{
			if (FVector::DistSquared2D(Vehicle->PointAt(At), Centre) < FMath::Square(Block.W))
			{
				Limit(At - Half - 300.f, 6);
				break;
			}
		}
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
	if (!Roads->FindNearest(Approach[0], ExitEdge, ExitAlong, [this, Part](int32 Edge) { return PartOf[Roads->Edges[Edge].A] == Part && !Roads->TaxiwayRoad[Edge]; }))
	{
		return false;
	}
	// Only the bright vehicles take a road over a taxiway (atc.BrightOnTaxiways). Is its work beyond one (a remote stand: no road
	// on this side within 100 m of it), then the road over the taxiway after all, rather than straight over the apron
	bool bOverTaxiway = !bBrightOnly;
	if (!bOverTaxiway && FVector::Dist2D(PointOnLine(Roads->Edges[ExitEdge].Points, ExitAlong), Approach[0]) > 10000.f)
	{
		const int32 OpenPart = OpenPartOf[Roads->Edges[JoinEdge].A];
		int32 Edge = INDEX_NONE;
		float Along = 0.f;
		if (Roads->FindNearest(Approach[0], Edge, Along, [this, OpenPart](int32 Each) { return OpenPartOf[Roads->Edges[Each].A] == OpenPart; })
			&& FVector::Dist2D(PointOnLine(Roads->Edges[Edge].Points, Along), Approach[0]) < FVector::Dist2D(PointOnLine(Roads->Edges[ExitEdge].Points, ExitAlong), Approach[0]) - 5000.f)
		{
			ExitEdge = Edge;
			ExitAlong = Along;
			bOverTaxiway = true;
		}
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
				const TArray<FRoadStep> Middle = Roads->FindRoute(Roads->EndOf(First), Roads->StartOf(Last), JoinEdge, bOverTaxiway);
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
	FString Crossed;
	for (const TPair<FName, int32>& Each : TaxiwayTrips)
	{
		Crossed += FString::Printf(TEXT("%s%s %d"), Crossed.IsEmpty() ? TEXT("") : TEXT(", "), *Each.Key.ToString().Replace(TEXT("SM_Veh_"), TEXT("")), Each.Value);
	}
	return FString::Printf(TEXT("%d vehicles (%d on an errand: buses): %d driving (%.0f km/h on average), waiting for a vehicle ahead %d, a junction %d, a stop %d, an aircraft %d; %d at work; %d in a tunnel; %d junctions taken; routes over a taxiway: %s"),
		Cars.Num(), Errands, Driving, Cars.Num() > 0 ? SpeedSum / Cars.Num() * 0.036f : 0.f, Why[1], Why[2], Why[3], Why[4], Why[5], Hidden, Held, Crossed.IsEmpty() ? TEXT("none") : *Crossed);
}

bool URoadTrafficSubsystem::IsBright(FName Model)
{
	return Model == TEXT("Havendienst") || Model == TEXT("FollowMe") || Model == TEXT("LVNL");
}

void URoadTrafficSubsystem::Show(float Seconds) const
{
	if (!Roads)
	{
		return;
	}
	const FVector Lift(0.0, 0.0, 150.0);
	for (int32 Index = 0; Index < Roads->Edges.Num(); ++Index)
	{
		const FRoadEdge& Edge = Roads->Edges[Index];
		const bool bTunnel = UnderRunway.IsValidIndex(Index) && UnderRunway[Index];
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			DrawDebugLine(GetWorld(), Edge.Points[Point - 1] + Lift, Edge.Points[Point] + Lift, bTunnel ? FColor(60, 120, 255) : FColor(60, 230, 90), false, Seconds, 0, 120.f);
		}
		const TArray<float>* Opened = TunnelCrossings.Find(Index);
		for (const float Crossing : Opened ? *Opened : Edge.Crossings)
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
