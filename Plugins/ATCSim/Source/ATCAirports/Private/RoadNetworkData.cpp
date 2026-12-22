#include "RoadNetworkData.h"
#include "Engine/World.h"
#include "UObject/Package.h"
#include "Algo/Reverse.h"

const URoadNetworkData* URoadNetworkData::ForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	const FString Package = FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Roads_%s"), *Map, *Map);
	const FString Path = FString::Printf(TEXT("%s.DA_Roads_%s"), *Package, *Map);
	if (const URoadNetworkData* Loaded = FindObject<URoadNetworkData>(nullptr, *Path))
	{
		return Loaded;
	}
	return FPackageName::DoesPackageExist(Package) ? LoadObject<URoadNetworkData>(nullptr, *Path) : nullptr;
}

void URoadNetworkData::Link()
{
	for (FRoadNode& Node : Nodes)
	{
		Node.Edges.Reset();
	}
	for (int32 Index = 0; Index < Edges.Num(); ++Index)
	{
		FRoadEdge& Edge = Edges[Index];
		Edge.LengthCm = 0.f;
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			Edge.LengthCm += float(FVector::Dist(Edge.Points[Point - 1], Edge.Points[Point]));
		}
		if (Nodes.IsValidIndex(Edge.A) && Nodes.IsValidIndex(Edge.B))
		{
			Nodes[Edge.A].Edges.Add(Index);
			Nodes[Edge.B].Edges.AddUnique(Index);
		}
	}
}

int32 URoadNetworkData::Rank(FName Kind)
{
	static const FName Residential(TEXT("residential")), Unclassified(TEXT("unclassified")), LivingStreet(TEXT("living_street")),
		Tertiary(TEXT("tertiary")), Secondary(TEXT("secondary")), Primary(TEXT("primary"));
	if (Kind == Primary)
	{
		return 4;
	}
	if (Kind == Secondary)
	{
		return 3;
	}
	if (Kind == Tertiary)
	{
		return 2;
	}
	return Kind == Residential || Kind == Unclassified || Kind == LivingStreet ? 1 : 0;
}

TArray<FRoadStep> URoadNetworkData::FindRoute(int32 From, int32 To, int32 NotFirst, bool bBright) const
{
	TArray<FRoadStep> Route;
	if (!Nodes.IsValidIndex(From) || !Nodes.IsValidIndex(To) || From == To)
	{
		return Route;
	}
	// Dijkstra over seconds
	TArray<float> Cost;
	Cost.Init(TNumericLimits<float>::Max(), Nodes.Num());
	TArray<FRoadStep> Came;
	Came.SetNum(Nodes.Num());
	struct FOpen
	{
		float Cost;
		int32 Node;
		bool operator<(const FOpen& Other) const { return Cost < Other.Cost; }
	};
	TArray<FOpen> Open;
	Cost[From] = 0.f;
	Open.HeapPush({ 0.f, From });
	while (Open.Num() > 0)
	{
		FOpen Here;
		Open.HeapPop(Here);
		if (Here.Cost > Cost[Here.Node])
		{
			continue;
		}
		if (Here.Node == To)
		{
			break;
		}
		const float Junction = Nodes[Here.Node].Edges.Num() >= 3 ? 3.f : 0.f;
		for (const int32 EdgeIndex : Nodes[Here.Node].Edges)
		{
			if ((Here.Node == From && EdgeIndex == NotFirst) || (!bBright && TaxiwayRoad.IsValidIndex(EdgeIndex) && TaxiwayRoad[EdgeIndex]))
			{
				continue;
			}
			const FRoadEdge& Edge = Edges[EdgeIndex];
			const bool bForward = Edge.A == Here.Node;
			if (!bForward && (Edge.bOneWay || Edge.B != Here.Node))
			{
				continue;
			}
			const int32 Next = bForward ? Edge.B : Edge.A;
			const float Step = Edge.LengthCm / (FMath::Max(Edge.SpeedKmh, 5.f) * 27.78f) + Junction + (ExtraSeconds.IsValidIndex(EdgeIndex) ? ExtraSeconds[EdgeIndex] : 0.f);
			if (Here.Cost + Step < Cost[Next])
			{
				Cost[Next] = Here.Cost + Step;
				Came[Next] = { EdgeIndex, bForward };
				Open.HeapPush({ Cost[Next], Next });
			}
		}
	}
	if (Cost[To] == TNumericLimits<float>::Max())
	{
		return Route;
	}
	for (int32 Node = To; Node != From; )
	{
		const FRoadStep Step = Came[Node];
		Route.Insert(Step, 0);
		Node = StartOf(Step);
	}
	return Route;
}

FVector URoadNetworkData::RightOf(const FVector& Point, const FVector& Direction, float Cm)
{
	const FVector Flat = Direction.GetSafeNormal2D();
	return Point + FVector(-Flat.Y, Flat.X, 0.0) * Cm;
}

TArray<FVector> URoadNetworkData::LanePoints(const FRoadStep& Step, float LaneOffsetCm) const
{
	const FRoadEdge& Edge = Edges[Step.Edge];
	TArray<FVector> Points = Edge.Points;
	if (!Step.bForward)
	{
		Algo::Reverse(Points);
	}
	// The middle of the right half of the road (at least 1 m from the middle; a painted apron road up to 13 m wide: between its
	// paint, ATC.BakeRoads); 15 m and wider is an apron, not a road: the normal lane; not seen in the map: a service road is narrow (about 4 m)
	const float Offset = Edge.bOneWay ? 0.f
		: Edge.WidthCm >= 1500.f ? LaneOffsetCm
		: Edge.WidthCm > 0.f ? FMath::Clamp(Edge.WidthCm * 0.25f, FMath::Min(100.f, LaneOffsetCm), FMath::Max(LaneOffsetCm, 330.f))
		: Rank(Edge.Kind) == 0 ? LaneOffsetCm * 0.65f : LaneOffsetCm;
	if (Offset == 0.f || Points.Num() < 2)
	{
		return Points;
	}
	TArray<FVector> Lane;
	Lane.Reserve(Points.Num());
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		const FVector Direction = Points[FMath::Min(Index + 1, Points.Num() - 1)] - Points[FMath::Max(Index - 1, 0)];
		Lane.Add(RightOf(Points[Index], Direction, Offset));
	}
	return Lane;
}

bool URoadNetworkData::FindNearest(const FVector& Point, int32& OutEdge, float& OutAlong, TFunctionRef<bool(int32 Edge)> Allowed) const
{
	double Best = TNumericLimits<double>::Max();
	OutEdge = INDEX_NONE;
	OutAlong = 0.f;
	for (int32 Index = 0; Index < Edges.Num(); ++Index)
	{
		const FRoadEdge& Edge = Edges[Index];
		if (!Allowed(Index))
		{
			continue;
		}
		const bool bUnder = Edge.bTunnel && !(AtGround.IsValidIndex(Index) && AtGround[Index]);
		float Walked = 0.f;
		for (int32 Each = 1; Each < Edge.Points.Num(); ++Each)
		{
			const FVector A = Edge.Points[Each - 1], B = Edge.Points[Each];
			const float Length = float(FVector::Dist(A, B));
			const FVector Flat(B.X - A.X, B.Y - A.Y, 0.0);
			const double Along = Flat.SizeSquared() > 1.0 ? FMath::Clamp((FVector(Point.X - A.X, Point.Y - A.Y, 0.0) | Flat) / Flat.SizeSquared(), 0.0, 1.0) : 0.0;
			const double Distance = FVector::DistSquared2D(Point, FMath::Lerp(A, B, Along));
			if (Distance < Best && (!bUnder || FMath::Abs(Point.Z - FMath::Lerp(A.Z, B.Z, Along)) < 150.0))
			{
				Best = Distance;
				OutEdge = Index;
				OutAlong = Walked + float(Along) * Length;
			}
			Walked += Length;
		}
	}
	return OutEdge != INDEX_NONE;
}
