// ATC.BakeRoads: the roads of Schiphol (Data/OSM/EHAM_wegen.txt: Tools/Roads/roads.js, then snap.js) into DA_Roads_EHAM,
// every point on the surface of the open map, without the roads the map shows as grass.
#include "ATCMapSurfaces.h"
#include "ATCMapSurvey.h"
#include "ATCUnits.h"
#include "GroundDepots.h"
#include "Algo/Find.h"
#include "RoadNetworkData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Internationalization/Regex.h"
#include "MeshDescription.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionConstant3Vector.h"
#include "Materials/MaterialInterface.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"

namespace ATCRoads
{
	using FSurfaces = ATCMapSurfaces::FMapSurfaces;

	/**
	 * Every road point on the surface of the map. Along the road from a node on the ground, each next point on the highest surface
	 * at most 1.2 m above the one before (10 m on): so down a tunnel ramp, and under a bridge or a jetway, not over it. Near a
	 * tunnel (within 250 m) a point that lies beside its ramp moves into it: to the deep middle within 6 m, when that is more than
	 * 2 m lower (smoothed along the road, not at junctions). Tunnel parts go straight from mouth to mouth.
	 */
	void PutOnSurface(UWorld* World, TArray<FRoadNode>& Nodes, TArray<FRoadEdge>& Edges)
	{
		FSurfaces Surfaces;
		for (const FRoadEdge& Edge : Edges)
		{
			for (const FVector& Point : Edge.Points)
			{
				for (int32 DY = -1; DY <= 1; ++DY)
				{
					for (int32 DX = -1; DX <= 1; ++DX)
					{
						Surfaces.Wanted.Add(FSurfaces::CellOf(Point.X + DX * 1000.0, Point.Y + DY * 1000.0));
					}
				}
			}
		}
		const int32 Meshes = Surfaces.Read(World);
		constexpr double Up = 120.0, Down = 1500.0;

		// Where the tunnels are, and which roads lead to them (within 250 m: their ramps)
		TArray<bool> AtTunnel;
		AtTunnel.Init(false, Nodes.Num());
		TArray<TArray<int32>> Around;
		Around.SetNum(Nodes.Num());
		for (int32 Index = 0; Index < Edges.Num(); ++Index)
		{
			const FRoadEdge& Edge = Edges[Index];
			Around[Edge.A].Add(Index);
			Around[Edge.B].Add(Index);
			if (Edge.bTunnel)
			{
				AtTunnel[Edge.A] = AtTunnel[Edge.B] = true;
			}
		}
		auto LengthOf = [](const TArray<FVector>& Points)
		{
			double Length = 0.0;
			for (int32 Point = 1; Point < Points.Num(); ++Point)
			{
				Length += FVector::Dist2D(Points[Point - 1], Points[Point]);
			}
			return Length;
		};
		TArray<double> FromTunnel;
		FromTunnel.Init(TNumericLimits<double>::Max(), Nodes.Num());
		TArray<int32> Open;
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			if (AtTunnel[Node])
			{
				FromTunnel[Node] = 0.0;
				Open.Add(Node);
			}
		}
		while (Open.Num() > 0)
		{
			const int32 Here = Open.Pop();
			for (const int32 Index : Around[Here])
			{
				const FRoadEdge& Edge = Edges[Index];
				const int32 Next = Edge.A == Here ? Edge.B : Edge.A;
				const double Via = FromTunnel[Here] + LengthOf(Edge.Points);
				if (!Edge.bTunnel && Via < 25000.0 && Via < FromTunnel[Next])
				{
					FromTunnel[Next] = Via;
					Open.Add(Next);
				}
			}
		}
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			FVector& Here = Nodes[Node].Location;
			double Z = Here.Z;
			if (!AtTunnel[Node] && Surfaces.Pick(Here.X, Here.Y, Here.Z, Up, Down, Z))
			{
				Here.Z = Z;
			}
		}
		auto RightAt = [](const TArray<FVector>& Points, int32 Index)
		{
			const FVector Direction = Points[FMath::Min(Index + 1, Points.Num() - 1)] - Points[FMath::Max(Index - 1, 0)];
			return URoadNetworkData::RightOf(FVector::ZeroVector, Direction, 1.f);
		};
		auto FromB = [&AtTunnel](const FRoadEdge& Edge) { return AtTunnel[Edge.A] && !AtTunnel[Edge.B]; };

		// Into the ramps: per point the deep middle beside it, smoothed, nothing at a junction
		int32 Shifted = 0;
		for (FRoadEdge& Edge : Edges)
		{
			if (Edge.bTunnel || Edge.Points.Num() < 2 || FMath::Min(FromTunnel[Edge.A], FromTunnel[Edge.B]) >= 25000.0)
			{
				continue;
			}
			const bool bFromB = FromB(Edge);
			TArray<float> Shift;
			Shift.Init(0.f, Edge.Points.Num());
			double Previous = Nodes[bFromB ? Edge.B : Edge.A].Location.Z;
			for (int32 Step = 0; Step < Edge.Points.Num(); ++Step)
			{
				const int32 Index = bFromB ? Edge.Points.Num() - 1 - Step : Step;
				const FVector Point = Edge.Points[Index], Right = RightAt(Edge.Points, Index);
				double Side[13];
				for (int32 O = -6; O <= 6; ++O)
				{
					const FVector At = Point + Right * (O * 100.0);
					Side[O + 6] = TNumericLimits<double>::Max();
					Surfaces.Pick(At.X, At.Y, Previous, Up, Down, Side[O + 6]);
				}
				int32 Deepest = 6;
				for (int32 O = 0; O <= 12; ++O)
				{
					Deepest = Side[O] < Side[Deepest] ? O : Deepest;
				}
				const double Centre = Side[6] != TNumericLimits<double>::Max() ? Side[6] : Previous;
				int32 Chosen = 6;
				if (Side[Deepest] < Centre - 200.0)
				{
					int32 Low = Deepest, High = Deepest;
					while (Low > 0 && Side[Low - 1] < Side[Deepest] + 60.0)
					{
						--Low;
					}
					while (High < 12 && Side[High + 1] < Side[Deepest] + 60.0)
					{
						++High;
					}
					Shift[Index] = (0.5f * float(Low + High) - 6.f) * 100.f;
					Chosen = (Low + High) / 2;
				}
				Previous = Side[Chosen] != TNumericLimits<double>::Max() ? Side[Chosen] : Centre;
			}
			TArray<float> Median = Shift;
			for (int32 Index = 0; Index < Shift.Num(); ++Index)
			{
				TArray<float> Window;
				for (int32 K = FMath::Max(0, Index - 2); K <= FMath::Min(Shift.Num() - 1, Index + 2); ++K)
				{
					Window.Add(Shift[K]);
				}
				Window.Sort();
				Median[Index] = Window[Window.Num() / 2];
			}
			const double Length = LengthOf(Edge.Points);
			double Walked = 0.0;
			TArray<FVector> Moved = Edge.Points;
			for (int32 Index = 0; Index < Shift.Num(); ++Index)
			{
				Walked += Index > 0 ? FVector::Dist2D(Edge.Points[Index - 1], Edge.Points[Index]) : 0.0;
				float S = (Median[FMath::Max(Index - 1, 0)] + Median[Index] + Median[FMath::Min(Index + 1, Shift.Num() - 1)]) / 3.f;
				S *= Around[Edge.A].Num() >= 3 ? float(FMath::Clamp(Walked / 3000.0, 0.0, 1.0)) : 1.f;
				S *= Around[Edge.B].Num() >= 3 ? float(FMath::Clamp((Length - Walked) / 3000.0, 0.0, 1.0)) : 1.f;
				Moved[Index] = Edge.Points[Index] + RightAt(Edge.Points, Index) * S;
				Shifted += FMath::Abs(S) > 50.f ? 1 : 0;
			}
			Edge.Points = MoveTemp(Moved);
		}
		// A node where one or two roads meet moves with them; the tunnels follow their mouths
		TArray<FVector> Was;
		for (const FRoadNode& Node : Nodes)
		{
			Was.Add(Node.Location);
		}
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			FVector Sum = FVector::ZeroVector;
			int32 Count = 0;
			for (const int32 Index : Around[Node])
			{
				const FRoadEdge& Edge = Edges[Index];
				if (!Edge.bTunnel && Edge.Points.Num() > 0)
				{
					Sum += Edge.A == Node ? Edge.Points[0] : Edge.Points.Last();
					++Count;
				}
			}
			if (Around[Node].Num() < 3 && Count > 0)
			{
				Nodes[Node].Location.X = Sum.X / Count;
				Nodes[Node].Location.Y = Sum.Y / Count;
			}
		}
		for (FRoadEdge& Edge : Edges)
		{
			if (Edge.Points.Num() < 2)
			{
				continue;
			}
			if (Edge.bTunnel)
			{
				const FVector MoveA = Nodes[Edge.A].Location - Was[Edge.A], MoveB = Nodes[Edge.B].Location - Was[Edge.B];
				const double Length = LengthOf(Edge.Points);
				double Walked = 0.0;
				for (int32 Index = 0; Index < Edge.Points.Num(); ++Index)
				{
					Walked += Index > 0 ? FVector::Dist2D(Edge.Points[Index - 1], Edge.Points[Index]) : 0.0;
					const FVector Move = FMath::Lerp(MoveA, MoveB, Length > 0.0 ? Walked / Length : 0.0);
					Edge.Points[Index].X += Move.X;
					Edge.Points[Index].Y += Move.Y;
				}
			}
			Edge.Points[0].X = Nodes[Edge.A].Location.X;
			Edge.Points[0].Y = Nodes[Edge.A].Location.Y;
			Edge.Points.Last().X = Nodes[Edge.B].Location.X;
			Edge.Points.Last().Y = Nodes[Edge.B].Location.Y;
		}

		// The heights on the final line
		int32 Missed = 0;
		for (FRoadEdge& Edge : Edges)
		{
			if (Edge.bTunnel || Edge.Points.Num() < 2)
			{
				continue;
			}
			const bool bFromB = FromB(Edge);
			const int32 End = bFromB ? Edge.A : Edge.B;
			double Previous = Nodes[bFromB ? Edge.B : Edge.A].Location.Z;
			for (int32 Step = 0; Step < Edge.Points.Num(); ++Step)
			{
				FVector& Point = Edge.Points[bFromB ? Edge.Points.Num() - 1 - Step : Step];
				double Z = Previous;
				Missed += Surfaces.Pick(Point.X, Point.Y, Previous, Up, Down, Z) ? 0 : 1;
				Point.Z = Previous = Z;
			}
			if (AtTunnel[End])
			{
				Nodes[End].Location.Z = Previous;
			}
		}
		// Through the tunnels in a straight line from mouth to mouth
		for (FRoadEdge& Edge : Edges)
		{
			if (!Edge.bTunnel || Edge.Points.Num() < 2)
			{
				continue;
			}
			const double Length = LengthOf(Edge.Points);
			double Walked = 0.0;
			for (int32 Point = 0; Point < Edge.Points.Num(); ++Point)
			{
				Walked += Point > 0 ? FVector::Dist2D(Edge.Points[Point - 1], Edge.Points[Point]) : 0.0;
				Edge.Points[Point].Z = FMath::Lerp(Nodes[Edge.A].Location.Z, Nodes[Edge.B].Location.Z, Length > 0.0 ? Walked / Length : 0.0);
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: on the surface of %d meshes (%d triangles near the roads), %d points without one; %d points moved into a tunnel ramp"),
			Meshes, Surfaces.Tris.Num(), Missed, Shifted);
	}


	/**
	 * On the aprons the service roads are painted: white lines along both sides, often a dashed one in the middle. There a road
	 * point moves to the middle of the painted road beside it (within 10 m), and the road gets the painted width, so that the
	 * lanes (URoadNetworkData::LanePoints) lie between the paint (user 22-12-2026: "make the cars follow the road as painted on
	 * the ground"). Per point: the white lines that run the same way (within 12 degrees) within 4 m before and after it, how far
	 * left or right; two lines 5 to 13 m apart are the road. A junction moves so that it fits all its roads.
	 */
	int32 SnapToPaint(UWorld* World, TArray<FRoadNode>& Nodes, TArray<FRoadEdge>& Edges)
	{
		ATCMapSurvey::LoadWholeWorld(World);
		// The white paint as segments: the long side of thin triangles (a painted line is a quad of two)
		struct FSeg { FVector2D A, B; };
		TArray<FSeg> Segs;
		TMap<FIntPoint, TArray<int32>> Grid;
		constexpr double GridCm = 2000.0;
		auto AddSeg = [&Segs, &Grid](const FVector& P, const FVector& Q)
		{
			const int32 Index = Segs.Add({ FVector2D(P), FVector2D(Q) });
			TSet<FIntPoint> Cells;
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(P, Q) / (GridCm * 0.5)));
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				const FVector At = FMath::Lerp(P, Q, double(Step) / Steps);
				Cells.Add(FIntPoint(FMath::FloorToInt(At.X / GridCm), FMath::FloorToInt(At.Y / GridCm)));
			}
			for (const FIntPoint& Cell : Cells)
			{
				Grid.FindOrAdd(Cell).Add(Index);
			}
		};
		int32 Components = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			TInlineComponentArray<UStaticMeshComponent*> Parts(*It);
			for (const UStaticMeshComponent* Component : Parts)
			{
				UStaticMesh* Mesh = Component->GetStaticMesh();
				const FMeshDescription* Description = Mesh && Component->IsVisible() && !Component->IsA<UInstancedStaticMeshComponent>() ? Mesh->GetMeshDescription(0) : nullptr;
				if (!Description)
				{
					continue;
				}
				TSet<int32> Slots;
				for (int32 Index = 0; Index < Component->GetNumMaterials(); ++Index)
				{
					const UMaterialInterface* Material = Component->GetMaterial(Index);
					const FString Name = Material ? Material->GetName() : FString();
					if (Name.Contains(TEXT("Marking_White")) || Name.Contains(TEXT("WhiteMarkling")))
					{
						Slots.Add(Index);
					}
				}
				if (Slots.IsEmpty())
				{
					continue;
				}
				++Components;
				FStaticMeshConstAttributes Attributes(*Description);
				const TPolygonGroupAttributesConstRef<FName> SlotNames = Attributes.GetPolygonGroupMaterialSlotNames();
				const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
				const TArray<FStaticMaterial>& Materials = Mesh->GetStaticMaterials();
				TSet<FPolygonGroupID> Groups;
				for (const FPolygonGroupID Group : Description->PolygonGroups().GetElementIDs())
				{
					int32 Slot = Materials.IndexOfByPredicate([&](const FStaticMaterial& Each) { return Each.ImportedMaterialSlotName == SlotNames[Group]; });
					Slot = Slot == INDEX_NONE || SlotNames[Group].IsNone() ? Group.GetValue() : Slot;
					if (Slots.Contains(Slot))
					{
						Groups.Add(Group);
					}
				}
				const FTransform Transform = Component->GetComponentTransform();
				for (const FTriangleID Triangle : Description->Triangles().GetElementIDs())
				{
					if (!Groups.Contains(Description->GetTrianglePolygonGroup(Triangle)))
					{
						continue;
					}
					const TArrayView<const FVertexID> V = Description->GetTriangleVertices(Triangle);
					const FVector C[3] = { Transform.TransformPosition(FVector(Positions[V[0]])), Transform.TransformPosition(FVector(Positions[V[1]])),
						Transform.TransformPosition(FVector(Positions[V[2]])) };
					int32 Long = 0;
					double Longest = 0.0;
					for (int32 K = 0; K < 3; ++K)
					{
						const double Length = FVector::Dist2D(C[K], C[(K + 1) % 3]);
						if (Length > Longest)
						{
							Longest = Length;
							Long = K;
						}
					}
					const double Area = 0.5 * FMath::Abs(FVector::CrossProduct(C[1] - C[0], C[2] - C[0]).Z);
					if (Longest >= 80.0 && 2.0 * Area / Longest <= 40.0)   // a line at most 40 cm wide
					{
						AddSeg(C[Long], C[(Long + 1) % 3]);
					}
				}
			}
		}

		// Points at most 10 m apart, so that the road can follow the paint round a bend
		for (FRoadEdge& Edge : Edges)
		{
			if (Edge.bTunnel || Edge.Points.Num() < 2)
			{
				continue;
			}
			TArray<FVector> Dense = { Edge.Points[0] };
			for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
			{
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(Edge.Points[Index - 1], Edge.Points[Index]) / 1000.0));
				for (int32 Step = 1; Step <= Steps; ++Step)
				{
					Dense.Add(FMath::Lerp(Edge.Points[Index - 1], Edge.Points[Index], double(Step) / Steps));
				}
			}
			Edge.Points = MoveTemp(Dense);
		}

		// Per point: the painted road beside it (its middle, signed to the right of the way the edge goes, and its width)
		auto PaintedRoad = [&Segs, &Grid](const FVector& Point, const FVector& Direction, float& OutShift, float& OutWidth)
		{
			const FVector2D P(Point), D = FVector2D(Direction).GetSafeNormal();
			const FVector2D N(-D.Y, D.X);   // to the right (URoadNetworkData::RightOf)
			constexpr int32 Bins = 94;
			constexpr double BinCm = 30.0, Reach = 1400.0, Along = 400.0;
			double Weight[Bins] = {};
			TSet<int32> Seen;
			const FIntPoint Cell(FMath::FloorToInt(P.X / GridCm), FMath::FloorToInt(P.Y / GridCm));
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					const TArray<int32>* List = Grid.Find(Cell + FIntPoint(DX, DY));
					for (const int32 Index : List ? *List : TArray<int32>())
					{
						if (Seen.Contains(Index))
						{
							continue;
						}
						Seen.Add(Index);
						const FSeg& Seg = Segs[Index];
						const FVector2D U = (Seg.B - Seg.A).GetSafeNormal();
						if (FMath::Abs(FVector2D::DotProduct(U, D)) < 0.978)
						{
							continue;
						}
						const double AlongA = FVector2D::DotProduct(Seg.A - P, D), AlongB = FVector2D::DotProduct(Seg.B - P, D);
						const double Overlap = FMath::Min(FMath::Max(AlongA, AlongB), Along) - FMath::Max(FMath::Min(AlongA, AlongB), -Along);
						if (Overlap <= 0.0)
						{
							continue;
						}
						const double T = FMath::Abs(AlongB - AlongA) > 1.0 ? FMath::Clamp((0.0 - AlongA) / (AlongB - AlongA), 0.0, 1.0) : 0.5;
						const double Across = FMath::Lerp(FVector2D::DotProduct(Seg.A - P, N), FVector2D::DotProduct(Seg.B - P, N), T);
						if (FMath::Abs(Across) < Reach)
						{
							Weight[FMath::Clamp(int32((Across + Reach) / BinCm), 0, Bins - 1)] += Overlap;
						}
					}
				}
			}
			// The lines: runs of bins with paint, at least 2.5 m of it within the 8 m around the point
			TArray<double> Lines;
			for (int32 Bin = 0; Bin < Bins;)
			{
				if (Weight[Bin] <= 0.0)
				{
					++Bin;
					continue;
				}
				double Sum = 0.0, Moment = 0.0;
				while (Bin < Bins && Weight[Bin] > 0.0)
				{
					Sum += Weight[Bin];
					Moment += Weight[Bin] * ((Bin + 0.5) * BinCm - Reach);
					++Bin;
				}
				if (Sum >= 250.0)
				{
					Lines.Add(Moment / Sum);
				}
			}
			double Best = TNumericLimits<double>::Max();
			for (int32 I = 0; I < Lines.Num(); ++I)
			{
				for (int32 J = I + 1; J < Lines.Num(); ++J)
				{
					const double Width = Lines[J] - Lines[I], Middle = 0.5 * (Lines[I] + Lines[J]);
					if (Width < 500.0 || Width > 1300.0 || FMath::Abs(Middle) > 1000.0)
					{
						continue;
					}
					// Closest to where the road is; a dashed line in the middle helps, other lines in between count against
					double Score = FMath::Abs(Middle) + 0.2 * FMath::Abs(Width - 750.0);
					for (int32 K = I + 1; K < J; ++K)
					{
						Score += FMath::Abs(Lines[K] - Middle) < 80.0 ? -200.0 : 300.0;
					}
					if (Score < Best)
					{
						Best = Score;
						OutShift = float(Middle);
						OutWidth = float(Width);
					}
				}
			}
			return Best < TNumericLimits<double>::Max();
		};

		TArray<TArray<int32>> Around;
		Around.SetNum(Nodes.Num());
		for (int32 Index = 0; Index < Edges.Num(); ++Index)
		{
			if (Nodes.IsValidIndex(Edges[Index].A) && Nodes.IsValidIndex(Edges[Index].B))
			{
				Around[Edges[Index].A].Add(Index);
				Around[Edges[Index].B].Add(Index);
			}
		}
		auto RightAt = [](const TArray<FVector>& Points, int32 Index)
		{
			const FVector Direction = Points[FMath::Min(Index + 1, Points.Num() - 1)] - Points[FMath::Max(Index - 1, 0)];
			return URoadNetworkData::RightOf(FVector::ZeroVector, Direction, 1.f);
		};
		TArray<TArray<float>> Shifts;
		Shifts.SetNum(Edges.Num());
		int32 Painted = 0, EdgesPainted = 0, Total = 0;
		for (int32 E = 0; E < Edges.Num(); ++E)
		{
			FRoadEdge& Edge = Edges[E];
			const int32 Count = Edge.Points.Num();
			Shifts[E].Init(0.f, Count);
			if (Edge.bTunnel || Count < 2)
			{
				continue;
			}
			TArray<float> Raw, Widths;
			TArray<bool> Found;
			Raw.Init(0.f, Count);
			Found.Init(false, Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector Direction = Edge.Points[FMath::Min(Index + 1, Count - 1)] - Edge.Points[FMath::Max(Index - 1, 0)];
				float Shift = 0.f, Width = 0.f;
				if (PaintedRoad(Edge.Points[Index], Direction, Shift, Width))
				{
					Raw[Index] = Shift;
					Found[Index] = true;
					Widths.Add(Width);
				}
			}
			Total += Count;
			Painted += Widths.Num();
			// Gaps of up to 4 points between two found ones: in between; a longer stretch without paint stays where it is,
			// with 3 points to come back
			for (int32 Index = 0; Index < Count; ++Index)
			{
				if (Found[Index])
				{
					continue;
				}
				int32 Before = Index - 1, After = Index + 1;
				while (Before >= 0 && !Found[Before]) { --Before; }
				while (After < Count && !Found[After]) { ++After; }
				if (Before >= 0 && After < Count && After - Before <= 5)
				{
					Raw[Index] = FMath::Lerp(Raw[Before], Raw[After], float(Index - Before) / (After - Before));
				}
				else
				{
					const int32 Near = Before >= 0 && (After >= Count || Index - Before <= After - Index) ? Before : After;
					const int32 Away = FMath::Abs(Near - Index);
					Raw[Index] = Near >= 0 && Near < Count && Away <= 3 ? Raw[Near] * (1.f - Away / 4.f) : 0.f;
				}
			}
			TArray<float>& Smooth = Shifts[E];
			for (int32 Index = 0; Index < Count; ++Index)
			{
				TArray<float> Window;
				for (int32 K = FMath::Max(0, Index - 2); K <= FMath::Min(Count - 1, Index + 2); ++K)
				{
					Window.Add(Raw[K]);
				}
				Window.Sort();
				Smooth[Index] = Window[Window.Num() / 2];
			}
			TArray<float> Mean = Smooth;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Mean[Index] = (Smooth[FMath::Max(Index - 1, 0)] + Smooth[Index] + Smooth[FMath::Min(Index + 1, Count - 1)]) / 3.f;
			}
			Smooth = Mean;
			Edge.PaintShare = float(Widths.Num()) / float(Count);
			if (Widths.Num() * 2 >= Count)
			{
				Widths.Sort();
				Edge.WidthCm = Widths[Widths.Num() / 2];
				++EdgesPainted;
			}
		}
		// The nodes: the move that fits the shifts of all their roads best (least squares over the side-ways of the road ends)
		TArray<FVector> NodeMove;
		NodeMove.Init(FVector::ZeroVector, Nodes.Num());
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			double Sxx = 1e-3, Sxy = 0.0, Syy = 1e-3, Bx = 0.0, By = 0.0;
			for (const int32 E : Around[Node])
			{
				const FRoadEdge& Edge = Edges[E];
				if (Edge.bTunnel || Edge.Points.Num() < 2)
				{
					continue;
				}
				const int32 End = Edge.A == Node ? 0 : Edge.Points.Num() - 1;
				const FVector R = RightAt(Edge.Points, End);
				const double S = Shifts[E][End];
				Sxx += R.X * R.X; Sxy += R.X * R.Y; Syy += R.Y * R.Y;
				Bx += R.X * S; By += R.Y * S;
			}
			const double Det = Sxx * Syy - Sxy * Sxy;
			if (FMath::Abs(Det) > 1e-6)
			{
				NodeMove[Node] = FVector((Syy * Bx - Sxy * By) / Det, (Sxx * By - Sxy * Bx) / Det, 0.0);
				NodeMove[Node] = NodeMove[Node].GetClampedToMaxSize2D(1000.0);
			}
		}
		// The points: their own shift, near the ends (15 m) blended into the move of the node
		for (int32 E = 0; E < Edges.Num(); ++E)
		{
			FRoadEdge& Edge = Edges[E];
			const int32 Count = Edge.Points.Num();
			if (Edge.bTunnel || Count < 2)
			{
				continue;
			}
			TArray<double> Walked;
			Walked.Init(0.0, Count);
			for (int32 Index = 1; Index < Count; ++Index)
			{
				Walked[Index] = Walked[Index - 1] + FVector::Dist2D(Edge.Points[Index - 1], Edge.Points[Index]);
			}
			TArray<FVector> Moved = Edge.Points;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				const FVector Own = RightAt(Edge.Points, Index) * Shifts[E][Index];
				const double FromA = Walked[Index], FromB = Walked.Last() - Walked[Index];
				FVector Move = Own;
				if (FromA < 1500.0 && FromA <= FromB)
				{
					Move = FMath::Lerp(NodeMove[Edge.A], Own, FromA / 1500.0);
				}
				else if (FromB < 1500.0)
				{
					Move = FMath::Lerp(NodeMove[Edge.B], Own, FromB / 1500.0);
				}
				Moved[Index] = Edge.Points[Index] + FVector(Move.X, Move.Y, 0.0);
			}
			Edge.Points = MoveTemp(Moved);
		}
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			Nodes[Node].Location += NodeMove[Node];
		}
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: white paint in %d meshes, %d line pieces; %d of %d road points beside a painted road, %d roads with a painted width"),
			Components, Segs.Num(), Painted, Total, EdgesPainted);
		return Painted;
	}

	/** Leave out the edges in Drop, then keep the connected parts of at least MinKm; the nodes and edges are numbered again. */
	int32 Keep(TArray<FRoadNode>& Nodes, TArray<FRoadEdge>& Edges, const TArray<bool>& Drop, double MinKm)
	{
		TArray<int32> Parent;
		Parent.SetNum(Nodes.Num());
		for (int32 Node = 0; Node < Nodes.Num(); ++Node)
		{
			Parent[Node] = Node;
		}
		auto Root = [&Parent](int32 Node)
		{
			while (Parent[Node] != Node)
			{
				Node = Parent[Node] = Parent[Parent[Node]];
			}
			return Node;
		};
		for (int32 Edge = 0; Edge < Edges.Num(); ++Edge)
		{
			if (!Drop[Edge])
			{
				Parent[Root(Edges[Edge].A)] = Root(Edges[Edge].B);
			}
		}
		TMap<int32, double> Km;
		for (int32 Edge = 0; Edge < Edges.Num(); ++Edge)
		{
			if (!Drop[Edge])
			{
				double Length = 0.0;
				for (int32 Point = 1; Point < Edges[Edge].Points.Num(); ++Point)
				{
					Length += FVector::Dist(Edges[Edge].Points[Point - 1], Edges[Edge].Points[Point]) / 100000.0;
				}
				Km.FindOrAdd(Root(Edges[Edge].A)) += Length;
			}
		}
		int32 Parts = 0;
		for (const TPair<int32, double>& Part : Km)
		{
			Parts += Part.Value >= MinKm ? 1 : 0;
		}
		TArray<int32> NewNode;
		NewNode.Init(INDEX_NONE, Nodes.Num());
		TArray<FRoadNode> KeptNodes;
		TArray<FRoadEdge> KeptEdges;
		for (int32 Edge = 0; Edge < Edges.Num(); ++Edge)
		{
			if (Drop[Edge] || Km[Root(Edges[Edge].A)] < MinKm)
			{
				continue;
			}
			FRoadEdge Kept = Edges[Edge];
			for (int32* End : { &Kept.A, &Kept.B })
			{
				if (NewNode[*End] == INDEX_NONE)
				{
					NewNode[*End] = KeptNodes.Add(Nodes[*End]);
				}
				*End = NewNode[*End];
			}
			KeptEdges.Add(MoveTemp(Kept));
		}
		Nodes = MoveTemp(KeptNodes);
		Edges = MoveTemp(KeptEdges);
		return Parts;
	}

	/**
	 * ATC.BakeRoads [list | all]: reads Data/OSM/EHAM_wegen.txt (decimetres) into /Game/Airports/EHAM/Data/DA_Roads_EHAM. With
	 * /Game/EHAM/EHAM open every point goes on the surface of the map. The roads that lie on grass in the map (the "grass" lines of
	 * Tools/Roads/snap.js: more than half, or a stretch of more than 30 m) are left out, then the parts that are left of at least 3 km stay.
	 * list: only read and check the file; all: keep the grass roads too.
	 */
	/** White road paint for the lines the game adds (opaque, on instanced meshes): /ATCSim/Roads/M_RoadPaint. */
	UMaterial* MakeRoadPaintMaterial()
	{
		if (UMaterial* Existing = LoadObject<UMaterial>(nullptr, TEXT("/ATCSim/Roads/M_RoadPaint.M_RoadPaint"), nullptr, LOAD_NoWarn | LOAD_Quiet))
		{
			return Existing;
		}
		UMaterial* Material = NewObject<UMaterial>(CreatePackage(TEXT("/ATCSim/Roads/M_RoadPaint")), TEXT("M_RoadPaint"), RF_Public | RF_Standalone | RF_Transactional);
		UMaterialExpressionConstant3Vector* Color = Cast<UMaterialExpressionConstant3Vector>(
			UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionConstant3Vector::StaticClass(), -300, 0));
		Color->Constant = FLinearColor(0.72f, 0.72f, 0.68f);
		UMaterialEditingLibrary::ConnectMaterialProperty(Color, FString(), MP_BaseColor);
		UMaterialExpressionConstant* Rough = Cast<UMaterialExpressionConstant>(
			UMaterialEditingLibrary::CreateMaterialExpression(Material, UMaterialExpressionConstant::StaticClass(), -300, 200));
		Rough->R = 0.65f;
		UMaterialEditingLibrary::ConnectMaterialProperty(Rough, FString(), MP_Roughness);
		Material->bUsedWithInstancedStaticMeshes = true;
		UMaterialEditingLibrary::RecompileMaterial(Material);
		FAssetRegistryModule::AssetCreated(Material);
		Material->MarkPackageDirty();
		return Material;
	}

	void BakeRoads(const TArray<FString>& Args)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / TEXT("Data/OSM/EHAM_wegen.txt");
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *File))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeRoads: %s not found (node Tools/Roads/roads.js)"), *File);
			return;
		}
		TArray<FRoadNode> Nodes;
		TArray<FRoadEdge> Edges;
		TArray<TPair<int32, float>> Crossings, Widths;
		TSet<int32> OnGrass;
		int32 Bad = 0;
		for (const FString& Line : Lines)
		{
			TArray<FString> P;
			Line.ParseIntoArrayWS(P);
			if (P.Num() == 0 || P[0].StartsWith(TEXT("#")))
			{
				continue;
			}
			if (P[0] == TEXT("node") && P.Num() >= 5)
			{
				FRoadNode Node;
				Node.Location = FVector(FCString::Atod(*P[2]), FCString::Atod(*P[3]), FCString::Atod(*P[4])) * 10.0;
				Nodes.SetNum(FMath::Max(Nodes.Num(), FCString::Atoi(*P[1]) + 1));
				Nodes[FCString::Atoi(*P[1])] = Node;
			}
			else if (P[0] == TEXT("edge") && P.Num() >= 9)
			{
				FRoadEdge Edge;
				Edge.A = FCString::Atoi(*P[2]);
				Edge.B = FCString::Atoi(*P[3]);
				Edge.Kind = FName(*P[4]);
				Edge.bOneWay = P[5] == TEXT("1");
				Edge.SpeedKmh = FCString::Atof(*P[6]);
				Edge.bTunnel = P[7] == TEXT("1");
				const int32 Count = FCString::Atoi(*P[8]);
				if (P.Num() < 9 + 3 * Count)
				{
					++Bad;
					continue;
				}
				for (int32 Point = 0; Point < Count; ++Point)
				{
					Edge.Points.Add(FVector(FCString::Atod(*P[9 + 3 * Point]), FCString::Atod(*P[10 + 3 * Point]), FCString::Atod(*P[11 + 3 * Point])) * 10.0);
				}
				Edges.SetNum(FMath::Max(Edges.Num(), FCString::Atoi(*P[1]) + 1));
				Edges[FCString::Atoi(*P[1])] = MoveTemp(Edge);
			}
			else if (P[0] == TEXT("cross") && P.Num() >= 3)
			{
				Crossings.Add({ FCString::Atoi(*P[1]), FCString::Atof(*P[2]) * 10.f });
			}
			else if (P[0] == TEXT("width") && P.Num() >= 3)
			{
				Widths.Add({ FCString::Atoi(*P[1]), FCString::Atof(*P[2]) * 10.f });
			}
			else if (P[0] == TEXT("grass") && P.Num() >= 3)
			{
				// more than half on grass, or a stretch of grass of more than 30 m
				if (FCString::Atof(*P[2]) > 0.5f || (P.Num() >= 4 && FCString::Atof(*P[3]) > 30.f))
				{
					OnGrass.Add(FCString::Atoi(*P[1]));
				}
			}
			else
			{
				++Bad;
			}
		}
		for (const TPair<int32, float>& Crossing : Crossings)
		{
			if (Edges.IsValidIndex(Crossing.Key))
			{
				Edges[Crossing.Key].Crossings.Add(Crossing.Value);
			}
		}
		for (const TPair<int32, float>& Width : Widths)
		{
			if (Edges.IsValidIndex(Width.Key))
			{
				Edges[Width.Key].WidthCm = Width.Value;
			}
		}
		auto Describe = [&Nodes, &Edges]()
		{
			double Km = 0.0;
			int32 Tunnels = 0, OneWay = 0, Crossed = 0;
			for (const FRoadEdge& Edge : Edges)
			{
				for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
				{
					Km += FVector::Dist(Edge.Points[Point - 1], Edge.Points[Point]) / 100000.0;
				}
				Tunnels += Edge.bTunnel ? 1 : 0;
				OneWay += Edge.bOneWay ? 1 : 0;
				Crossed += Edge.Crossings.Num();
			}
			return FString::Printf(TEXT("%d nodes, %d edges, %.1f km (%d one-way, %d in tunnels), %d taxiway crossings"), Nodes.Num(), Edges.Num(), Km, OneWay, Tunnels, Crossed);
		};
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: read %s; %d bad lines"), *Describe(), Bad);
		if (Args.Contains(TEXT("list")) || Nodes.Num() == 0)
		{
			return;
		}
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (World && World->GetOutermost()->GetName() == TEXT("/Game/EHAM/EHAM"))
		{
			if (!Args.Contains(TEXT("nopaint")))
			{
				SnapToPaint(World, Nodes, Edges);
			}
			PutOnSurface(World, Nodes, Edges);
		}
		else
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.BakeRoads: /Game/EHAM/EHAM is not open: heights from the file only"));
		}
		TArray<bool> Drop;
		Drop.Init(false, Edges.Num());
		int32 Dropped = 0;
		for (const int32 Each : OnGrass)
		{
			if (Edges.IsValidIndex(Each) && !Edges[Each].bTunnel && !Args.Contains(TEXT("all")))
			{
				Drop[Each] = true;
				++Dropped;
			}
		}
		// The LVNL car (15-12-2026 the user: "an LVNL car that goes to the radars and the tower at the Polderbaan"): the roads there lie
		// on grass in the map. The grass roads on the shortest way from LVNL to each place stay, as Kind "lvnl" (only that car drives there)
		int32 LvnlRoads = 0;
		if (Dropped > 0)
		{
			auto NearestTo = [&Nodes, &Edges](float X, float Y)
			{
				int32 Best = INDEX_NONE;
				double BestDist = FMath::Square(60000.0);
				for (const FRoadEdge& Edge : Edges)
				{
					for (const int32 Node : { Edge.A, Edge.B })
					{
						const double Dist = Nodes.IsValidIndex(Node) ? FVector::DistSquared2D(Nodes[Node].Location, FVector(X * 100.f, Y * 100.f, 0.f)) : BestDist;
						if (Dist < BestDist)
						{
							BestDist = Dist;
							Best = Node;
						}
					}
				}
				return Best;
			};
			const FGroundDepot* Lvnl = Algo::FindByPredicate(GroundDepots, [](const FGroundDepot& Depot) { return FString(Depot.Models) == TEXT("LVNL"); });
			const int32 Home = Lvnl ? NearestTo(Lvnl->X, Lvnl->Y) : INDEX_NONE;
			// Shortest way from home over all roads, a road on grass counted 3 times as long
			TArray<double> Cost;
			TArray<int32> Via;
			Cost.Init(TNumericLimits<double>::Max(), Nodes.Num());
			Via.Init(INDEX_NONE, Nodes.Num());
			TArray<TArray<int32>> NodeEdges;
			NodeEdges.SetNum(Nodes.Num());
			for (int32 Edge = 0; Edge < Edges.Num(); ++Edge)
			{
				if (Nodes.IsValidIndex(Edges[Edge].A) && Nodes.IsValidIndex(Edges[Edge].B))
				{
					NodeEdges[Edges[Edge].A].Add(Edge);
					NodeEdges[Edges[Edge].B].Add(Edge);
				}
			}
			TSet<int32> Open;
			if (Home != INDEX_NONE)
			{
				Cost[Home] = 0.0;
				Open.Add(Home);
			}
			while (Open.Num() > 0)
			{
				int32 Here = INDEX_NONE;
				for (const int32 Node : Open)
				{
					Here = Here == INDEX_NONE || Cost[Node] < Cost[Here] ? Node : Here;
				}
				Open.Remove(Here);
				for (const int32 Edge : NodeEdges[Here])
				{
					double Length = 0.0;
					for (int32 Point = 1; Point < Edges[Edge].Points.Num(); ++Point)
					{
						Length += FVector::Dist2D(Edges[Edge].Points[Point - 1], Edges[Edge].Points[Point]);
					}
					const int32 Next = Edges[Edge].A == Here ? Edges[Edge].B : Edges[Edge].A;
					const double Through = Cost[Here] + Length * (Drop[Edge] ? 3.0 : 1.0);
					if (Through < Cost[Next])
					{
						Cost[Next] = Through;
						Via[Next] = Edge;
						Open.Add(Next);
					}
				}
			}
			TArray<FServicePlace> Places(LvnlRadars, UE_ARRAY_COUNT(LvnlRadars));
			Places.Add(LvnlTower);
			for (const FServicePlace& Place : Places)
			{
				for (int32 Node = NearestTo(Place.X, Place.Y); Node != INDEX_NONE && Node != Home && Via[Node] != INDEX_NONE;)
				{
					const int32 Edge = Via[Node];
					if (Drop[Edge])
					{
						Drop[Edge] = false;
						Edges[Edge].Kind = TEXT("lvnl");
						++LvnlRoads;
					}
					Node = Edges[Edge].A == Node ? Edges[Edge].B : Edges[Edge].A;
				}
			}
		}
		const int32 Parts = Keep(Nodes, Edges, Drop, 3.0);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: %d roads on grass kept for the LVNL car"), LvnlRoads);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: %d roads on grass left out; %d parts of 3 km or more"), Dropped, Parts);
		const FString Summary = Describe() + FString::Printf(TEXT(" in %d parts"), Parts);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: %s"), *Summary);

		// What went into the asset, to draw and check (same format as the input, centimetres)
		FString Baked;
		for (int32 Edge = 0; Edge < Edges.Num(); ++Edge)
		{
			Baked += FString::Printf(TEXT("edge %d %d %d %s %d %.0f %d %d"), Edge, Edges[Edge].A, Edges[Edge].B, *Edges[Edge].Kind.ToString(), Edges[Edge].bOneWay ? 1 : 0,
				Edges[Edge].SpeedKmh, Edges[Edge].bTunnel ? 1 : 0, Edges[Edge].Points.Num());
			for (const FVector& Point : Edges[Edge].Points)
			{
				Baked += FString::Printf(TEXT(" %.0f %.0f %.0f"), Point.X, Point.Y, Point.Z);
			}
			Baked += LINE_TERMINATOR;
		}
		FFileHelper::SaveStringToFile(Baked, *(FPaths::ProjectSavedDir() / TEXT("ATC/roads_baked.txt")));

		const FString Folder = TEXT("/Game/Airports/EHAM/Data"), Name = TEXT("DA_Roads_EHAM"), PackageName = Folder / Name;
		URoadNetworkData* Roads = FPackageName::DoesPackageExist(PackageName) ? LoadObject<URoadNetworkData>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Roads)
		{
			Roads = NewObject<URoadNetworkData>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Roads);
		}
		Roads->Modify();
		Roads->Summary = Summary;
		Roads->Nodes = MoveTemp(Nodes);
		Roads->Edges = MoveTemp(Edges);
		Roads->Link();
		Roads->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Roads->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: saved %s"), *PackageName);
		// The road paint and asphalt that the game adds (URoadTrafficSubsystem::BuildRoadPaint) are instances: the white paint is
		// its own material (the map's paint is a decal material of an engine plugin: not to be changed), the asphalt the map's
		TArray<UPackage*> Materials;
		if (UMaterial* Paint = MakeRoadPaintMaterial())
		{
			Materials.Add(Paint->GetPackage());
		}
		for (const TCHAR* Path : { TEXT("/Game/EHAM/EHAM_V34_0/Materials/Decal_AsphaltMedium_m.Decal_AsphaltMedium_m") })
		{
			const UMaterialInterface* Loaded = LoadObject<UMaterialInterface>(nullptr, Path);
			UMaterial* Base = Loaded ? const_cast<UMaterial*>(Loaded->GetMaterial()) : nullptr;
			bool bNeedsRecompile = false;
			if (Base && !Base->bUsedWithInstancedStaticMeshes && Base->SetMaterialUsage(bNeedsRecompile, MATUSAGE_InstancedStaticMeshes))
			{
				Base->MarkPackageDirty();
				Materials.Add(Base->GetPackage());
			}
			UE_LOG(LogATC, Display, TEXT("ATC.BakeRoads: material %s: base %s, domain %d, blend %d, instanced %d"), Path, Base ? *Base->GetName() : TEXT("-"),
				Base ? int32(Base->MaterialDomain) : -1, Base ? int32(Base->BlendMode) : -1, Base ? int32(Base->bUsedWithInstancedStaticMeshes) : -1);
		}
		if (Materials.Num() > 0)
		{
			UEditorLoadingAndSavingUtils::SavePackages(Materials, false);
		}
	}

	FAutoConsoleCommand BakeRoadsCommand(TEXT("ATC.BakeRoads"),
		TEXT("ATC.BakeRoads [list | all | nopaint]: the roads of Schiphol (on the aprons along their white paint) from Data/OSM/EHAM_wegen.txt (Tools/Roads: roads.js, shots.js, snap.js) into DA_Roads_EHAM, on the map surface, without the roads on grass"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeRoads));
}
