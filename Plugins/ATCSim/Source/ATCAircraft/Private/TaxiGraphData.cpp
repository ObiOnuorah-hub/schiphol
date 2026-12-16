#include "TaxiGraphData.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"

TArray<float> UTaxiGraphData::FindStopMarks(const FVector& End, const FVector& Direction) const
{
	TArray<float> Marks;
	const FVector2D Along = FVector2D(Direction).GetSafeNormal();
	if (Along.IsNearlyZero())
	{
		return Marks;
	}
	for (const FTaxiStopMark& Mark : StopMarks)
	{
		const FVector2D Offset(Mark.Location - End);
		const float At = float(Offset | Along);
		if (At > -4000.f && At < 2500.f && FMath::Abs(float(Offset ^ Along)) < 150.f)
		{
			Marks.Add(At);
		}
	}
	if (Marks.Num() == 0)
	{
		return Marks;
	}
	Marks.Sort();
	// Only the row of marks at the end of the line: from the one nearest to End outwards and inwards while they lie at most
	// 8 m apart (a bar of another line further out is not one of them)
	int32 Anchor = 0;
	for (int32 Index = 1; Index < Marks.Num(); ++Index)
	{
		Anchor = FMath::Abs(Marks[Index]) < FMath::Abs(Marks[Anchor]) ? Index : Anchor;
	}
	int32 First = Anchor, Last = Anchor;
	while (First > 0 && Marks[First] - Marks[First - 1] <= 800.f)
	{
		--First;
	}
	while (Last < Marks.Num() - 1 && Marks[Last + 1] - Marks[Last] <= 800.f)
	{
		++Last;
	}
	return TArray<float>(Marks.GetData() + First, Last - First + 1);
}

const FTaxiLeadOff* UTaxiGraphData::FindLeadOff(int32 Edge, bool bReverse) const
{
	if (!Edges.IsValidIndex(Edge) || Edges[Edge].Kind != ETaxiEdgeKind::Exit)
	{
		return nullptr;
	}
	const int32 Paint = ToNode(Edge, bReverse);
	const int32 From = FromNode(Edge, bReverse);
	for (const FTaxiLeadOff& LeadOff : LeadOffs)
	{
		// Its paint end, and driven off the runway the way the paint leaves the centre line
		if (LeadOff.PaintNode == Paint && LeadOff.Runway == Edges[Edge].Runway && LeadOff.Points.Num() >= 3 && Nodes.IsValidIndex(From) && Nodes[From].bOnRunway
			&& FVector2D::DotProduct(FVector2D(LeadOff.Points[2] - LeadOff.Points[0]).GetSafeNormal(), StartTangent(Edge, bReverse)) > 0.5)
		{
			return &LeadOff;
		}
	}
	return nullptr;
}

int32 UTaxiGraphData::FindStand(FName Stand) const
{
	return Nodes.IndexOfByPredicate([Stand](const FTaxiGraphNode& Node) { return Node.Stand == Stand; });
}

int32 UTaxiGraphData::NearestNode(const FVector& Location, float MaxDistanceCm) const
{
	int32 Best = INDEX_NONE;
	double BestDistance = FMath::Square(double(MaxDistanceCm));
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const double Distance = FVector::DistSquared2D(Nodes[Index].Location, Location);
		if (Distance < BestDistance)
		{
			BestDistance = Distance;
			Best = Index;
		}
	}
	return Best;
}

int32 UTaxiGraphData::OtherEnd(int32 Edge, int32 Node) const
{
	return Edges.IsValidIndex(Edge) ? (Edges[Edge].A == Node ? Edges[Edge].B : Edges[Edge].A) : INDEX_NONE;
}

namespace
{
	/** Direction of a line at its start: towards the first point at least a metre away (the last points of a short one). */
	FVector2D StartDirection(const TArray<FVector>& Points, bool bFromEnd)
	{
		const int32 Num = Points.Num();
		if (Num < 2)
		{
			return FVector2D::ZeroVector;
		}
		const FVector& First = bFromEnd ? Points[Num - 1] : Points[0];
		for (int32 Step = 1; Step < Num; ++Step)
		{
			const FVector& Point = bFromEnd ? Points[Num - 1 - Step] : Points[Step];
			if (FVector::Dist2D(First, Point) >= 100.0 || Step == Num - 1)
			{
				return FVector2D(Point - First).GetSafeNormal();
			}
		}
		return FVector2D::ZeroVector;
	}
}

FVector2D UTaxiGraphData::DirectionFrom(int32 Edge, int32 Node) const
{
	if (!Edges.IsValidIndex(Edge))
	{
		return FVector2D::ZeroVector;
	}
	const bool bReverse = Edges[Edge].A != Node;
	const FVector2D Tangent = StartTangent(Edge, bReverse);
	return Tangent.IsZero() ? StartDirection(Edges[Edge].Points, bReverse) : Tangent;
}

FVector2D UTaxiGraphData::DirectionInto(int32 Edge, int32 Node) const
{
	if (!Edges.IsValidIndex(Edge))
	{
		return FVector2D::ZeroVector;
	}
	// Arriving at Node: driven from the other end
	const bool bReverse = Edges[Edge].B != Node;
	const FVector2D Tangent = EndTangent(Edge, bReverse);
	return Tangent.IsZero() ? -StartDirection(Edges[Edge].Points, !bReverse) : Tangent;
}

FTaxiGraphPosition UTaxiGraphData::Locate(const FVector& Location, const FVector2D& Heading, float MaxDistanceCm, TOptional<ETaxiEdgeKind> OnlyKind) const
{
	FTaxiGraphPosition Best;
	double BestDistance = MaxDistanceCm;
	const double MinCos = FMath::Cos(FMath::DegreesToRadians(35.0));
	const FVector2D Here(Location);
	for (int32 EdgeIndex = 0; EdgeIndex < Edges.Num(); ++EdgeIndex)
	{
		const FTaxiGraphEdge& Edge = Edges[EdgeIndex];
		// A hop between two touching lines goes sideways: never a place to be on
		if (Edge.Shape == ETaxiEdgeShape::Join || (OnlyKind.IsSet() && Edge.Kind != OnlyKind.GetValue()))
		{
			continue;
		}
		double Along = 0.0;
		for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
		{
			const FVector2D P0(Edge.Points[Index - 1]), P1(Edge.Points[Index]);
			const FVector2D Segment = P1 - P0;
			const double Length = Segment.Size();
			if (Length < 1.0)
			{
				continue;
			}
			const FVector2D Direction = Segment / Length;
			const double T = FMath::Clamp(FVector2D::DotProduct(Here - P0, Direction), 0.0, Length);
			const double Distance = FVector2D::Distance(Here, P0 + Direction * T);
			if (Distance < BestDistance)
			{
				const double Cos = Heading.IsZero() ? 1.0 : FVector2D::DotProduct(Direction, Heading.GetSafeNormal());
				if (FMath::Abs(Cos) >= MinCos)
				{
					BestDistance = Distance;
					Best.Edge = EdgeIndex;
					Best.bReverse = Cos < 0.0;
					Best.DistanceCm = Best.bReverse ? Edge.LengthCm - float(Along + T) : float(Along + T);
					Best.OffsetCm = float(Distance);
				}
			}
			Along += FVector::Dist(Edge.Points[Index - 1], Edge.Points[Index]);
		}
	}
	return Best;
}

FVector UTaxiGraphData::PointAlong(int32 Edge, bool bReverse, float DistanceCm, FVector2D* OutDirection) const
{
	const TArray<FVector>& Points = Edges[Edge].Points;
	const int32 Num = Points.Num();
	float Left = FMath::Max(DistanceCm, 0.f);
	for (int32 Step = 1; Step < Num; ++Step)
	{
		const FVector& P0 = bReverse ? Points[Num - Step] : Points[Step - 1];
		const FVector& P1 = bReverse ? Points[Num - 1 - Step] : Points[Step];
		const float Length = FVector::Dist(P0, P1);
		if (Left <= Length || Step == Num - 1)
		{
			if (OutDirection)
			{
				*OutDirection = FVector2D(P1 - P0).GetSafeNormal();
			}
			return Length > 0.f ? FMath::Lerp(P0, P1, FMath::Min(Left / Length, 1.f)) : P1;
		}
		Left -= Length;
	}
	if (OutDirection)
	{
		*OutDirection = StartTangent(Edge, bReverse);
	}
	return Num > 0 ? (bReverse ? Points[0] : Points.Last()) : FVector::ZeroVector;
}

float UTaxiGraphData::MaxWingspanM(float WidthM)
{
	// ICAO Annex 14 taxiway widths: F 25 m, D/E 23 m, C 15-18 m, B 10.5 m, A 7.5 m
	return WidthM <= 0.f ? 0.f : WidthM >= 25.f ? 80.f : WidthM >= 23.f ? 65.f : WidthM >= 18.f ? 52.f : WidthM >= 15.f ? 36.f : WidthM >= 10.5f ? 24.f : 15.f;
}

const UTaxiGraphData* UTaxiGraphData::ForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	const FString Path = FString::Printf(TEXT("/Game/Airports/%s/Data/DA_TaxiGraph_%s.DA_TaxiGraph_%s"), *Map, *Map, *Map);
	// Loaded once; after that it is found in memory
	if (const UTaxiGraphData* Loaded = FindObject<UTaxiGraphData>(nullptr, *Path))
	{
		return Loaded;
	}
	return FPackageName::DoesPackageExist(FString::Printf(TEXT("/Game/Airports/%s/Data/DA_TaxiGraph_%s"), *Map, *Map)) ? LoadObject<UTaxiGraphData>(nullptr, *Path) : nullptr;
}

FName UTaxiGraphData::RunwayUnder(int32 Edge) const
{
	if (EdgeRunways.Num() != Edges.Num())
	{
		EdgeRunways.Init(NAME_None, Edges.Num());
		for (int32 Index = 0; Index < Edges.Num(); ++Index)
		{
			const FTaxiGraphEdge& Each = Edges[Index];
			EdgeRunways[Index] = Each.Runway;
			for (int32 Point = 0; Point < Each.Points.Num() && EdgeRunways[Index].IsNone(); ++Point)
			{
				for (const FTaxiGraphRunway& Runway : Runways)
				{
					const FVector2D Direction = FVector2D(Runway.B - Runway.A).GetSafeNormal();
					const FVector2D Offset(Each.Points[Point] - Runway.A);
					const double Along = FVector2D::DotProduct(Offset, Direction);
					if (Along > 0.0 && Along < FVector::Dist2D(Runway.A, Runway.B) && FMath::Abs(FVector2D::CrossProduct(Offset, Direction)) < Runway.HalfWidthCm)
					{
						EdgeRunways[Index] = Runway.Ref;
						break;
					}
				}
			}
		}
	}
	return EdgeRunways.IsValidIndex(Edge) ? EdgeRunways[Edge] : NAME_None;
}

bool UTaxiGraphData::OnEmptyApron(int32 Edge) const
{
	if (EdgeOnEmptyApron.Num() != Edges.Num())
	{
		EdgeOnEmptyApron.Init(false, Edges.Num());
		EdgeNearEmptyApron.Init(false, Edges.Num());
		// Where the stands are: every node on a lead-in line
		TArray<FVector2D> Stands;
		for (const FTaxiGraphNode& Node : Nodes)
		{
			if (!Node.Stand.IsNone())
			{
				Stands.Add(FVector2D(Node.Location));
			}
		}
		auto Middle = [this](int32 Index)
		{
			const TArray<FVector>& Points = Edges[Index].Points;
			return Points.Num() > 0 ? FVector2D(Points[Points.Num() / 2]) : FVector2D::ZeroVector;
		};
		// The points of the apron lines far from all of them
		TArray<FVector2D> Empty;
		for (int32 Index = 0; Index < Edges.Num(); ++Index)
		{
			const FVector2D At = Middle(Index);
			if (Edges[Index].Kind == ETaxiEdgeKind::Apron
				&& !Stands.ContainsByPredicate([&At](const FVector2D& Stand) { return FVector2D::DistSquared(Stand, At) < FMath::Square(12000.0); }))
			{
				for (const FVector& Point : Edges[Index].Points)
				{
					Empty.Add(FVector2D(Point));
				}
			}
		}
		for (int32 Index = 0; Index < Edges.Num(); ++Index)
		{
			const FVector2D At = Middle(Index);
			EdgeOnEmptyApron[Index] = Empty.ContainsByPredicate([&At](const FVector2D& Point) { return FVector2D::DistSquared(Point, At) < FMath::Square(3000.0); });
			EdgeNearEmptyApron[Index] = EdgeOnEmptyApron[Index]
				|| Empty.ContainsByPredicate([&At](const FVector2D& Point) { return FVector2D::DistSquared(Point, At) < FMath::Square(25000.0); });
		}
	}
	return EdgeOnEmptyApron.IsValidIndex(Edge) && EdgeOnEmptyApron[Edge];
}

bool UTaxiGraphData::NearEmptyApron(int32 Edge) const
{
	OnEmptyApron(Edge);
	return EdgeNearEmptyApron.IsValidIndex(Edge) && EdgeNearEmptyApron[Edge];
}
