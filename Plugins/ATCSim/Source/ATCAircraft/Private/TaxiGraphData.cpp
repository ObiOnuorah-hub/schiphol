#include "TaxiGraphData.h"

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
	return Edges.IsValidIndex(Edge) ? StartDirection(Edges[Edge].Points, Edges[Edge].A != Node) : FVector2D::ZeroVector;
}

FVector2D UTaxiGraphData::DirectionInto(int32 Edge, int32 Node) const
{
	// Arriving at Node is leaving it backwards
	return Edges.IsValidIndex(Edge) ? -StartDirection(Edges[Edge].Points, Edges[Edge].A != Node) : FVector2D::ZeroVector;
}

float UTaxiGraphData::MaxWingspanM(float WidthM)
{
	// ICAO Annex 14 taxiway widths: F 25 m, D/E 23 m, C 15-18 m, B 10.5 m, A 7.5 m
	return WidthM <= 0.f ? 0.f : WidthM >= 25.f ? 80.f : WidthM >= 23.f ? 65.f : WidthM >= 18.f ? 52.f : WidthM >= 15.f ? 36.f : WidthM >= 10.5f ? 24.f : 15.f;
}
