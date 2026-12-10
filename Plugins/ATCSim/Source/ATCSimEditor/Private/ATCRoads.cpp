// ATC.BakeRoads: the roads of Schiphol (Data/OSM/EHAM_wegen.txt: Tools/Roads/roads.js, then snap.js) into DA_Roads_EHAM,
// every point on the surface of the open map, without the roads the map shows as grass.
#include "ATCUnits.h"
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
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"

namespace ATCRoads
{
	/** The triangles of the map near the roads, to find the surface under a point (the map has no collision to trace against). */
	struct FSurfaces
	{
		static constexpr double Cell = 1000.0;
		struct FTri
		{
			FVector A, B, C;
		};
		TSet<FIntPoint> Wanted;
		TArray<FTri> Tris;
		TMap<FIntPoint, TArray<int32>> Grid;

		static FIntPoint CellOf(double X, double Y) { return FIntPoint(FMath::FloorToInt(X / Cell), FMath::FloorToInt(Y / Cell)); }

		void Add(const FTri& Tri)
		{
			const FIntPoint Min = CellOf(FMath::Min3(Tri.A.X, Tri.B.X, Tri.C.X), FMath::Min3(Tri.A.Y, Tri.B.Y, Tri.C.Y));
			const FIntPoint Max = CellOf(FMath::Max3(Tri.A.X, Tri.B.X, Tri.C.X), FMath::Max3(Tri.A.Y, Tri.B.Y, Tri.C.Y));
			if ((int64(Max.X - Min.X) + 1) * (int64(Max.Y - Min.Y) + 1) > 40000)
			{
				return;   // a huge triangle far below or a sky dome
			}
			int32 Index = INDEX_NONE;
			for (int32 Y = Min.Y; Y <= Max.Y; ++Y)
			{
				for (int32 X = Min.X; X <= Max.X; ++X)
				{
					if (Wanted.Contains(FIntPoint(X, Y)))
					{
						Index = Index == INDEX_NONE ? Tris.Add(Tri) : Index;
						Grid.FindOrAdd(FIntPoint(X, Y)).Add(Index);
					}
				}
			}
		}

		/** The height of the highest surface right under a point, no more than Up above Z and no more than Down below it; false if none. */
		bool Pick(double X, double Y, double Z, double Up, double Down, double& OutZ) const
		{
			bool bAny = false;
			const TArray<int32>* List = Grid.Find(CellOf(X, Y));
			for (int32 Each = 0; List && Each < List->Num(); ++Each)
			{
				const FTri& T = Tris[(*List)[Each]];
				const double D = (T.B.X - T.A.X) * (T.C.Y - T.A.Y) - (T.C.X - T.A.X) * (T.B.Y - T.A.Y);
				if (FMath::Abs(D) < 1.0)
				{
					continue;
				}
				const double U = ((X - T.A.X) * (T.C.Y - T.A.Y) - (T.C.X - T.A.X) * (Y - T.A.Y)) / D;
				const double V = ((T.B.X - T.A.X) * (Y - T.A.Y) - (X - T.A.X) * (T.B.Y - T.A.Y)) / D;
				if (U < -1e-6 || V < -1e-6 || U + V > 1.0 + 1e-6)
				{
					continue;
				}
				const double Height = T.A.Z + (T.B.Z - T.A.Z) * U + (T.C.Z - T.A.Z) * V;
				if (Height <= Z + Up && Height >= Z - Down && (!bAny || Height > OutZ))
				{
					OutZ = Height;
					bAny = true;
				}
			}
			return bAny;
		}

		/** Read the triangles of every visible mesh near the roads (not the aircraft, placed vehicles, trees and our scenery tiles). */
		int32 Read(UWorld* World)
		{
			const FRegexPattern Skip(TEXT("KLM_|Emirates|Boeing|Airbus|Tree|Aircraft|Fleet|TowerScreen|TowerStrip|^VHC_"), ERegexPatternFlags::CaseInsensitive);
			FIntPoint Low(MAX_int32, MAX_int32), High(MIN_int32, MIN_int32);
			for (const FIntPoint& Spot : Wanted)
			{
				Low = FIntPoint(FMath::Min(Low.X, Spot.X), FMath::Min(Low.Y, Spot.Y));
				High = FIntPoint(FMath::Max(High.X, Spot.X), FMath::Max(High.Y, Spot.Y));
			}
			int32 Meshes = 0;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				FRegexMatcher Matcher(Skip, It->GetActorLabel());
				if (Matcher.FindNext() || It->Tags.Contains(TEXT("ATCScenery")) || It->IsHidden())
				{
					continue;
				}
				TInlineComponentArray<UStaticMeshComponent*> Components(*It);
				for (const UStaticMeshComponent* Component : Components)
				{
					const UStaticMesh* Mesh = Component->GetStaticMesh();
					const FMeshDescription* Description = Mesh && Component->IsVisible() && !Component->IsA<UInstancedStaticMeshComponent>() ? Mesh->GetMeshDescription(0) : nullptr;
					const FBox Box = Component->Bounds.GetBox();
					const FIntPoint Min = CellOf(Box.Min.X, Box.Min.Y), Max = CellOf(Box.Max.X, Box.Max.Y);
					if (!Description || Max.X < Low.X || Max.Y < Low.Y || Min.X > High.X || Min.Y > High.Y)
					{
						continue;
					}
					FStaticMeshConstAttributes Attributes(*Description);
					const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
					const FTransform Transform = Component->GetComponentTransform();
					for (const FTriangleID Id : Description->Triangles().GetElementIDs())
					{
						const TArrayView<const FVertexID> V = Description->GetTriangleVertices(Id);
						Add({ Transform.TransformPosition(FVector(Positions[V[0]])), Transform.TransformPosition(FVector(Positions[V[1]])), Transform.TransformPosition(FVector(Positions[V[2]])) });
					}
					++Meshes;
				}
			}
			return Meshes;
		}
	};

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
		const int32 Parts = Keep(Nodes, Edges, Drop, 3.0);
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
	}

	FAutoConsoleCommand BakeRoadsCommand(TEXT("ATC.BakeRoads"),
		TEXT("ATC.BakeRoads [list | all]: the roads of Schiphol from Data/OSM/EHAM_wegen.txt (Tools/Roads: roads.js, shots.js, snap.js) into DA_Roads_EHAM, on the map surface, without the roads on grass"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeRoads));
}
