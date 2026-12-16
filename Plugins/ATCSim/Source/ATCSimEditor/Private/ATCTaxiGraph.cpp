// ATC.BakeTaxiGraph: the taxi network of Tools/Lines/bake.js (Data/TaxiGraph/EHAM.txt) into a data asset for the game,
// with the height of the ground under every point, and a picture to check it (step 1 of Docs/Plan_Knooppuntennetwerk.md).
// ATC.PlanRoutes: every fixed route of the map planned again over that network, to compare (step 2).

#include "ATCMapSurvey.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "Components/SplineComponent.h"
#include "EngineUtils.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/World.h"
#include "FileHelpers.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

namespace ATCTaxiGraph
{
	/** Height of the ground: the average of the painted marks in every 50 m square, else of the nearest square around. */
	struct FGroundHeights
	{
		TMap<FIntPoint, FVector2D> Cells;   // sum of Z, count
		double Average = 0.0;

		static FIntPoint CellOf(const FVector& Location) { return FIntPoint(FMath::FloorToInt(Location.X / 5000.0), FMath::FloorToInt(Location.Y / 5000.0)); }

		void Add(const FVector& Point)
		{
			FVector2D& Cell = Cells.FindOrAdd(CellOf(Point));
			Cell += FVector2D(Point.Z, 1.0);
		}

		void Finish()
		{
			double Sum = 0.0, Count = 0.0;
			for (const TPair<FIntPoint, FVector2D>& Pair : Cells)
			{
				Sum += Pair.Value.X;
				Count += Pair.Value.Y;
			}
			Average = Count > 0.0 ? Sum / Count : 0.0;
		}

		double At(const FVector& Location) const
		{
			const FIntPoint Cell = CellOf(Location);
			for (int32 Ring = 0; Ring <= 6; ++Ring)
			{
				double Sum = 0.0, Count = 0.0;
				for (int32 X = -Ring; X <= Ring; ++X)
				{
					for (int32 Y = -Ring; Y <= Ring; ++Y)
					{
						if (FMath::Max(FMath::Abs(X), FMath::Abs(Y)) != Ring)
						{
							continue;
						}
						if (const FVector2D* Found = Cells.Find(Cell + FIntPoint(X, Y)))
						{
							Sum += Found->X;
							Count += Found->Y;
						}
					}
				}
				if (Count > 0.0)
				{
					return Sum / Count;
				}
			}
			return Average;
		}
	};

	ETaxiEdgeKind KindOf(const FString& Text)
	{
		return Text == TEXT("apron") ? ETaxiEdgeKind::Apron : Text == TEXT("leadin") ? ETaxiEdgeKind::LeadIn : Text == TEXT("exit") ? ETaxiEdgeKind::Exit
			: Text == TEXT("runway") ? ETaxiEdgeKind::Runway : Text == TEXT("crossing") ? ETaxiEdgeKind::Crossing : ETaxiEdgeKind::Taxiway;
	}

	ETaxiEdgeShape ShapeOf(const FString& Text)
	{
		return Text == TEXT("turn") ? ETaxiEdgeShape::Turn : Text == TEXT("gap") ? ETaxiEdgeShape::Gap : Text == TEXT("join") ? ETaxiEdgeShape::Join
			: Text == TEXT("osm") ? ETaxiEdgeShape::Osm : Text == TEXT("connector") ? ETaxiEdgeShape::Connector : Text == TEXT("runway") ? ETaxiEdgeShape::Centreline
			: ETaxiEdgeShape::Line;
	}

	FName NameOrNone(const FString& Text)
	{
		return Text == TEXT("-") ? NAME_None : FName(*Text);
	}

	/**
	 * ATC.BakeTaxiGraph [list]: reads Data/TaxiGraph/EHAM.txt (run `node Tools/Lines/bake.js` first) into
	 * /Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM, puts every point on the ground of the open map and draws
	 * Saved/ATC/taxigraph_asset.png. "list": only reads and checks the file.
	 */
	void BakeTaxiGraph(const TArray<FString>& Args)
	{
		const bool bListOnly = Args.Contains(TEXT("list"));
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / TEXT("Data/TaxiGraph/EHAM.txt");
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *File))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeTaxiGraph: %s not found (node Tools/Lines/bake.js)"), *File);
			return;
		}
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World || World->GetOutermost()->GetName() != TEXT("/Game/EHAM/EHAM"))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeTaxiGraph: open /Game/EHAM/EHAM first"));
			return;
		}

		// The ground: the painted lines and the runway marks of the map
		FGroundHeights Ground;
		for (const FVector& Point : ATCMapSurvey::PaintNetwork(World).Nodes)
		{
			Ground.Add(Point);
		}
		for (const FVector& Point : ATCMapSurvey::RunwayMarkingPoints(World))
		{
			Ground.Add(Point);
		}
		Ground.Finish();
		auto OnGround = [&Ground](double X, double Y) { const FVector Flat(X, Y, 0.0); return FVector(X, Y, Ground.At(Flat)); };

		TArray<FTaxiGraphRunway> Runways;
		TArray<FTaxiGraphNode> Nodes;
		TArray<FTaxiGraphEdge> Edges;
		int32 Bad = 0;
		for (const FString& Line : Lines)
		{
			TArray<FString> Parts;
			Line.ParseIntoArray(Parts, TEXT(" "));
			if (Parts.Num() == 0 || Parts[0].StartsWith(TEXT("#")))
			{
				continue;
			}
			if (Parts[0] == TEXT("runway") && Parts.Num() >= 9)
			{
				FTaxiGraphRunway& Runway = Runways.AddDefaulted_GetRef();
				Runway.Ref = FName(*Parts[1]);
				Runway.EndA = FName(*Parts[2]);
				Runway.EndB = FName(*Parts[3]);
				Runway.A = OnGround(FCString::Atod(*Parts[4]), FCString::Atod(*Parts[5]));
				Runway.B = OnGround(FCString::Atod(*Parts[6]), FCString::Atod(*Parts[7]));
				Runway.HalfWidthCm = FCString::Atof(*Parts[8]);
			}
			else if (Parts[0] == TEXT("node") && Parts.Num() >= 7 && FCString::Atoi(*Parts[1]) == Nodes.Num())
			{
				FTaxiGraphNode& Node = Nodes.AddDefaulted_GetRef();
				Node.Location = OnGround(FCString::Atod(*Parts[2]), FCString::Atod(*Parts[3]));
				const FString& Flags = Parts[4];
				Node.bHoldingPoint = Flags.Contains(TEXT("H"));
				Node.bOnRunway = Flags.Contains(TEXT("R"));
				Node.bRunwayEnd = Flags.Contains(TEXT("T"));
				Node.bTrafficGate = Flags.Contains(TEXT("G"));
				Node.Runway = NameOrNone(Parts[5]);
				Node.Stand = NameOrNone(Parts[6]);
			}
			else if (Parts[0] == TEXT("edge") && Parts.Num() >= 15 && FCString::Atoi(*Parts[1]) == Edges.Num())
			{
				FTaxiGraphEdge& Edge = Edges.AddDefaulted_GetRef();
				Edge.A = FCString::Atoi(*Parts[2]);
				Edge.B = FCString::Atoi(*Parts[3]);
				Edge.Kind = KindOf(Parts[4]);
				Edge.Shape = ShapeOf(Parts[5]);
				Edge.Taxiway = NameOrNone(Parts[6]);
				Edge.WidthM = FCString::Atof(*Parts[7]);
				Edge.KeepRight = FCString::Atoi(*Parts[8]);
				Edge.Runway = NameOrNone(Parts[9]);
				Edge.TangentA = FVector2D(FCString::Atod(*Parts[10]), FCString::Atod(*Parts[11]));
				Edge.TangentB = FVector2D(FCString::Atod(*Parts[12]), FCString::Atod(*Parts[13]));
				const int32 Count = FCString::Atoi(*Parts[14]);
				if (Parts.Num() < 15 + 2 * Count || !Nodes.IsValidIndex(Edge.A) || !Nodes.IsValidIndex(Edge.B))
				{
					++Bad;
					Edges.Pop();
					continue;
				}
				for (int32 Index = 0; Index < Count; ++Index)
				{
					Edge.Points.Add(OnGround(FCString::Atod(*Parts[15 + 2 * Index]), FCString::Atod(*Parts[16 + 2 * Index])));
				}
				// The ends exactly on their nodes
				Edge.Points[0] = Nodes[Edge.A].Location;
				Edge.Points.Last() = Nodes[Edge.B].Location;
				for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
				{
					Edge.LengthCm += FVector::Dist(Edge.Points[Index - 1], Edge.Points[Index]);
				}
				Nodes[Edge.A].Edges.Add(Edges.Num() - 1);
				if (Edge.B != Edge.A)
				{
					Nodes[Edge.B].Edges.Add(Edges.Num() - 1);
				}
			}
			else if (Parts[0] == TEXT("node") || Parts[0] == TEXT("edge"))
			{
				++Bad;
			}
		}

		// Count what is in it
		int32 Holds = 0, Gates = 0, Stands = 0, RunwayNodes = 0, Loose = 0;
		for (const FTaxiGraphNode& Node : Nodes)
		{
			Holds += Node.bHoldingPoint;
			Gates += Node.bTrafficGate;
			Stands += !Node.Stand.IsNone();
			RunwayNodes += Node.bOnRunway;
			Loose += Node.Edges.Num() == 0;
		}
		int32 Kinds[8] = {};
		double TotalKm = 0.0;
		for (const FTaxiGraphEdge& Edge : Edges)
		{
			++Kinds[uint8(Edge.Kind) & 7];
			TotalKm += Edge.LengthCm / 100000.0;
		}
		const FString Summary = FString::Printf(TEXT("%d nodes (%d holding points, %d stands of which %d traffic gates, %d on runways), %d edges, %.0f km: taxiway %d, apron %d, lead-in %d, exit %d, runway %d, crossing %d; %d runways"),
			Nodes.Num(), Holds, Stands, Gates, RunwayNodes, Edges.Num(), TotalKm, Kinds[uint8(ETaxiEdgeKind::Taxiway)], Kinds[uint8(ETaxiEdgeKind::Apron)], Kinds[uint8(ETaxiEdgeKind::LeadIn)],
			Kinds[uint8(ETaxiEdgeKind::Exit)], Kinds[uint8(ETaxiEdgeKind::Runway)], Kinds[uint8(ETaxiEdgeKind::Crossing)], Runways.Num());
		UE_LOG(LogATC, Display, TEXT("ATC.BakeTaxiGraph: %s; %d bad lines, %d nodes without an edge; ground %.1f m on average"), *Summary, Bad, Loose, Ground.Average / 100.0);
		if (bListOnly || Nodes.Num() == 0)
		{
			return;
		}

		// The asset
		const FString Folder = TEXT("/Game/Airports/EHAM/Data"), Name = TEXT("DA_TaxiGraph_EHAM"), PackageName = Folder / Name;
		UTaxiGraphData* Graph = FPackageName::DoesPackageExist(PackageName) ? LoadObject<UTaxiGraphData>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Graph)
		{
			Graph = NewObject<UTaxiGraphData>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Graph);
		}
		Graph->Modify();
		Graph->Airport = TEXT("EHAM");
		Graph->Summary = Summary;
		Graph->Runways = MoveTemp(Runways);
		Graph->Nodes = MoveTemp(Nodes);
		Graph->Edges = MoveTemp(Edges);
		Graph->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Graph->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeTaxiGraph: saved %s"), *PackageName);

		// The picture, from the asset itself: taxiways green, aprons teal, lead-ins blue, exits orange, runways white,
		// crossings pink; holding points red, traffic gates cyan
		FBox Box(ForceInit);
		for (const FTaxiGraphNode& Node : Graph->Nodes)
		{
			Box += Node.Location;
		}
		ATCMapSurvey::FPlot Plot(FBox2D(FVector2D(Box.Min), FVector2D(Box.Max)).ExpandBy(10000.0), 3000);
		for (const FTaxiGraphEdge& Edge : Graph->Edges)
		{
			const FColor Color = Edge.Kind == ETaxiEdgeKind::Apron ? FColor(60, 170, 170) : Edge.Kind == ETaxiEdgeKind::LeadIn ? FColor(40, 120, 160)
				: Edge.Kind == ETaxiEdgeKind::Exit ? FColor(255, 150, 40) : Edge.Kind == ETaxiEdgeKind::Runway ? FColor(250, 250, 250)
				: Edge.Kind == ETaxiEdgeKind::Crossing ? FColor(255, 60, 220) : FColor(70, 200, 90);
			for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
			{
				Plot.Line(Edge.Points[Index - 1], Edge.Points[Index], Color, 1);
			}
		}
		for (const FTaxiGraphNode& Node : Graph->Nodes)
		{
			if (Node.bHoldingPoint || Node.bTrafficGate)
			{
				Plot.Point(Node.Location, Node.bHoldingPoint ? FColor(255, 40, 40) : FColor(0, 220, 255), 3);
			}
		}
		Plot.Label(FVector(Box.Min.X, Box.Min.Y - 5000.0, 0.0), FString::Printf(TEXT("DA_TaxiGraph_EHAM %d NODES %d EDGES"), Graph->Nodes.Num(), Graph->Edges.Num()), FColor::White, 4);
		Plot.Save(TEXT("taxigraph_asset"));
	}

	FAutoConsoleCommand BakeTaxiGraphCommand(TEXT("ATC.BakeTaxiGraph"),
		TEXT("ATC.BakeTaxiGraph [list]: read Data/TaxiGraph/EHAM.txt (Tools/Lines/bake.js) into /Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM on the map's ground, with a picture in Saved/ATC"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeTaxiGraph));

	/**
	 * ATC.BakeLeadOffs: the painted lead-off lines of Data/TaxiGraph/EHAM_leadoffs.txt (node Tools/Lines/leadoffs.js) into
	 * DA_TaxiGraph_EHAM (FTaxiLeadOff), the rest of the asset as it is. Heights from the network: from its runway node to its
	 * paint node.
	 */
	void BakeLeadOffs(const TArray<FString>& Args)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / TEXT("Data/TaxiGraph/EHAM_leadoffs.txt");
		TArray<FString> Lines;
		UTaxiGraphData* Graph = LoadObject<UTaxiGraphData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM.DA_TaxiGraph_EHAM"));
		if (!FFileHelper::LoadFileToStringArray(Lines, *File) || !Graph)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeLeadOffs: %s"), !Graph ? TEXT("no DA_TaxiGraph_EHAM (ATC.BakeTaxiGraph)") : *FString::Printf(TEXT("%s not found (node Tools/Lines/leadoffs.js)"), *File));
			return;
		}
		TArray<FTaxiLeadOff> LeadOffs;
		int32 Bad = 0;
		for (const FString& Line : Lines)
		{
			TArray<FString> Parts;
			Line.ParseIntoArray(Parts, TEXT(" "));
			if (Parts.Num() < 5 || Parts[0] != TEXT("leadoff"))
			{
				continue;
			}
			const int32 Count = FCString::Atoi(*Parts[4]);
			const int32 PaintNode = Graph->NearestNode(FVector(FCString::Atod(*Parts[2]), FCString::Atod(*Parts[3]), 0.0), 150.f);
			if (Count < 3 || Parts.Num() < 5 + 2 * Count || PaintNode == INDEX_NONE)
			{
				++Bad;
				continue;
			}
			FTaxiLeadOff& LeadOff = LeadOffs.AddDefaulted_GetRef();
			LeadOff.Runway = FName(*Parts[1]);
			LeadOff.PaintNode = PaintNode;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				LeadOff.Points.Add(FVector(FCString::Atod(*Parts[5 + 2 * Index]), FCString::Atod(*Parts[6 + 2 * Index]), 0.0));
			}
			const int32 RunwayNode = Graph->NearestNode(LeadOff.Points[0], 50000.f);
			const double FromZ = RunwayNode != INDEX_NONE ? Graph->Nodes[RunwayNode].Location.Z : Graph->Nodes[PaintNode].Location.Z;
			const double ToZ = Graph->Nodes[PaintNode].Location.Z;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				LeadOff.Points[Index].Z = FMath::Lerp(FromZ, ToZ, double(Index) / (Count - 1));
			}
		}
		Graph->Modify();
		Graph->LeadOffs = MoveTemp(LeadOffs);
		Graph->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Graph->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeLeadOffs: %d painted lead-off lines in DA_TaxiGraph_EHAM (%d not matched to a node)"), Graph->LeadOffs.Num(), Bad);
	}

	FAutoConsoleCommand BakeLeadOffsCommand(TEXT("ATC.BakeLeadOffs"),
		TEXT("ATC.BakeLeadOffs: the painted lead-off lines of Data/TaxiGraph/EHAM_leadoffs.txt (Tools/Lines/leadoffs.js) into DA_TaxiGraph_EHAM"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeLeadOffs));

	/**
	 * ATC.BakeStopMarks: the painted nose-gear stop marks of Data/TaxiGraph/EHAM_stopmarks.txt (node Tools/Lines/stopmarks.js)
	 * into DA_TaxiGraph_EHAM (FTaxiStopMark), the rest of the asset as it is. Heights from the nearest node.
	 */
	void BakeStopMarks(const TArray<FString>& Args)
	{
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / TEXT("Data/TaxiGraph/EHAM_stopmarks.txt");
		TArray<FString> Lines;
		UTaxiGraphData* Graph = LoadObject<UTaxiGraphData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM.DA_TaxiGraph_EHAM"));
		if (!FFileHelper::LoadFileToStringArray(Lines, *File) || !Graph)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.BakeStopMarks: %s"), !Graph ? TEXT("no DA_TaxiGraph_EHAM (ATC.BakeTaxiGraph)") : *FString::Printf(TEXT("%s not found (node Tools/Lines/stopmarks.js)"), *File));
			return;
		}
		TArray<FTaxiStopMark> Marks;
		int32 Stands = 0, Bad = 0;
		for (const FString& Line : Lines)
		{
			TArray<FString> Parts;
			Line.ParseIntoArray(Parts, TEXT(" "));
			if (Parts.Num() < 3 || Parts[0] != TEXT("stopmarks"))
			{
				continue;
			}
			const int32 Count = FCString::Atoi(*Parts[2]);
			if (Count < 1 || Parts.Num() < 3 + 2 * Count)
			{
				++Bad;
				continue;
			}
			++Stands;
			for (int32 Index = 0; Index < Count; ++Index)
			{
				FTaxiStopMark& Mark = Marks.AddDefaulted_GetRef();
				Mark.Stand = FName(*Parts[1]);
				Mark.Location = FVector(FCString::Atod(*Parts[3 + 2 * Index]), FCString::Atod(*Parts[4 + 2 * Index]), 0.0);
				const int32 Node = Graph->NearestNode(Mark.Location, 6000.f);
				Mark.Location.Z = Node != INDEX_NONE ? Graph->Nodes[Node].Location.Z : 0.0;
			}
		}
		Graph->Modify();
		Graph->StopMarks = MoveTemp(Marks);
		Graph->MarkPackageDirty();
		UEditorLoadingAndSavingUtils::SavePackages({ Graph->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.BakeStopMarks: %d painted stop marks of %d stands in DA_TaxiGraph_EHAM (%d bad lines)"), Graph->StopMarks.Num(), Stands, Bad);
	}

	FAutoConsoleCommand BakeStopMarksCommand(TEXT("ATC.BakeStopMarks"),
		TEXT("ATC.BakeStopMarks: the painted nose-gear stop marks of Data/TaxiGraph/EHAM_stopmarks.txt (Tools/Lines/stopmarks.js) into DA_TaxiGraph_EHAM"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&BakeStopMarks));

	/** Distance (2D) from a point to a line of points. */
	double DistanceToLine(const FVector& Point, const TArray<FVector>& Line)
	{
		double Best = TNumericLimits<double>::Max();
		for (int32 Index = 1; Index < Line.Num(); ++Index)
		{
			Best = FMath::Min(Best, FMath::PointDistToSegment(FVector(Point.X, Point.Y, 0.0), FVector(Line[Index - 1].X, Line[Index - 1].Y, 0.0), FVector(Line[Index].X, Line[Index].Y, 0.0)));
		}
		return Line.Num() == 1 ? FVector::Dist2D(Point, Line[0]) : Best;
	}

	double LineLength(const TArray<FVector>& Line)
	{
		double Length = 0.0;
		for (int32 Index = 1; Index < Line.Num(); ++Index)
		{
			Length += FVector::Dist2D(Line[Index - 1], Line[Index]);
		}
		return Length;
	}

	/**
	 * ATC.PlanRoutes [part of a tag]: plans every fixed taxi route of the map again over DA_TaxiGraph_EHAM (from the end of
	 * its pushback to where it lines up, or from 150 m before its exit to its stand) and says how far the two lie apart.
	 * Pictures of the worst ones in Saved/ATC/planroute_*.png.
	 */
	void PlanRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const UTaxiGraphData* Graph = LoadObject<UTaxiGraphData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TaxiGraph_EHAM.DA_TaxiGraph_EHAM"));
		if (!World || !Graph)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.PlanRoutes: %s"), !World ? TEXT("no editor world") : TEXT("no DA_TaxiGraph_EHAM (ATC.BakeTaxiGraph)"));
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		const FString Filter = Args.Num() > 0 ? Args[0] : FString();
		struct FResult
		{
			FString Tag;
			TArray<FVector> Fixed;
			TArray<FVector> Planned;
			double MaxCm = 0.0;
			double Within3m = 0.0;
			double LengthRatio = 0.0;
			/** Metres against keep right on a dual taxiway. */
			double WrongFixedM = 0.0;
			double WrongPlannedM = 0.0;
		};
		TArray<FResult> Results;
		TArray<FString> Failed;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			const FString Tag = It->RouteTag.ToString();
			if (!It->Spline || Tag.Contains(TEXT("Pushback")) || !Tag.StartsWith(TEXT("Route.EHAM.")) || (!Filter.IsEmpty() && !Tag.Contains(Filter)))
			{
				continue;
			}
			// Gate and runway from the tag: Route.EHAM.<gate>[.Early|.Late|.End|.Alt].<Rwy24|Arr27>
			TArray<FString> Parts;
			Tag.ParseIntoArray(Parts, TEXT("."));
			const FString Gate = Parts.Num() > 2 ? Parts[2] : FString();
			const FString Last = Parts.Last();
			const bool bArrival = Last.StartsWith(TEXT("Arr"));
			const FName End(*Last.RightChop(3));
			const FTaxiGraphRunway* Runway = Graph->Runways.FindByPredicate([End](const FTaxiGraphRunway& R) { return R.EndA == End || R.EndB == End; });
			if (!Runway || (!bArrival && !Last.StartsWith(TEXT("Rwy"))))
			{
				Failed.Add(Tag + TEXT(" (runway?)"));
				continue;
			}
			// The way it takes off or lands: from the threshold named End
			const FVector2D RunwayWay = FVector2D(Runway->EndA == End ? Runway->B - Runway->A : Runway->A - Runway->B).GetSafeNormal();
			TArray<FVector> Fixed;
			const float Length = It->Spline->GetSplineLength();
			for (float Distance = 0.f; Distance < Length + 199.f; Distance += 200.f)
			{
				Fixed.Add(It->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(Distance, Length), ESplineCoordinateSpace::World));
			}
			if (Fixed.Num() < 6)
			{
				continue;
			}
			auto OnRunway = [&](int32 Index)
			{
				const int32 Next = FMath::Min(Index + 1, Fixed.Num() - 1), Prev = FMath::Max(Index - 1, 0);
				const FVector2D Way = FVector2D(Fixed[Next] - Fixed[Prev]).GetSafeNormal();
				return FMath::PointDistToSegment(FVector(Fixed[Index].X, Fixed[Index].Y, 0.0), FVector(Runway->A.X, Runway->A.Y, 0.0), FVector(Runway->B.X, Runway->B.Y, 0.0)) < 300.0
					&& FVector2D::DotProduct(Way, RunwayWay) > 0.95;
			};
			FTaxiPlanRequest Request;
			Request.Runway = Runway->Ref;
			Request.OwnStand = FName(*(TEXT("Stand.EHAM.") + Gate));
			int32 From = 0, To = Fixed.Num() - 1;
			if (bArrival)
			{
				// From 150 m before it leaves the runway centreline
				int32 Leave = INDEX_NONE;
				for (int32 Index = 0; Index < Fixed.Num(); ++Index)
				{
					if (OnRunway(Index))
					{
						Leave = Index;
					}
				}
				if (Leave == INDEX_NONE)
				{
					Failed.Add(Tag + TEXT(" (never on its runway)"));
					continue;
				}
				From = FMath::Max(Leave - 75, 0);
				Request.Start = Graph->Locate(Fixed[From], RunwayWay, 1500.f, ETaxiEdgeKind::Runway);
				const int32 Stand = Graph->FindStand(Request.OwnStand);
				if (Stand != INDEX_NONE)
				{
					Request.GoalNodes.Add(Stand);
				}
			}
			else
			{
				// From the end of its pushback (its first point on the network) to where it is on the runway centreline,
				// going the takeoff way
				for (int32 Index = 0; Index < FMath::Min(Fixed.Num() - 2, 75) && !Request.Start.IsValid(); ++Index)
				{
					Request.Start = Graph->Locate(Fixed[Index], FVector2D(Fixed[Index + 2] - Fixed[Index]).GetSafeNormal(), 300.f);
					From = Index;
				}
				for (int32 Index = 0; Index < Fixed.Num(); ++Index)
				{
					if (OnRunway(Index))
					{
						To = Index;
						break;
					}
				}
				// The runway node nearest to where it is on the centreline (within 200 m)
				double Nearest = 20000.0;
				for (int32 Node = 0; Node < Graph->Nodes.Num(); ++Node)
				{
					const double Distance = FVector::Dist2D(Graph->Nodes[Node].Location, Fixed[To]);
					if (Graph->Nodes[Node].bOnRunway && Graph->Nodes[Node].Runway == Runway->Ref && Distance < Nearest)
					{
						Nearest = Distance;
						Request.GoalNodes = { Node };
					}
				}
				Request.GoalHeading = RunwayWay;
			}
			if (!Request.Start.IsValid() || Request.GoalNodes.Num() == 0)
			{
				Failed.Add(Tag + (Request.Start.IsValid() ? TEXT(" (no goal node)") : TEXT(" (start not on the network)")));
				continue;
			}
			FTaxiPlan Plan = ATCTaxiPlanner::FindRoute(*Graph, Request);
			for (int32 Try = From + 3; !Plan.IsValid() && !bArrival && Try < FMath::Min(From + 60, To - 2); Try += 3)
			{
				const FTaxiGraphPosition Later = Graph->Locate(Fixed[Try], FVector2D(Fixed[Try + 2] - Fixed[Try]).GetSafeNormal(), 300.f);
				if (Later.IsValid())
				{
					Request.Start = Later;
					Plan = ATCTaxiPlanner::FindRoute(*Graph, Request);
					From = Plan.IsValid() ? Try : From;
				}
			}
			if (!Plan.IsValid())
			{
				Failed.Add(Tag + TEXT(" (no route)"));
				continue;
			}
			if (!Filter.IsEmpty())
			{
				// The taxiways in order, with their length; * = against keep right
				FString Way, Previous;
				float Metres = 0.f;
				for (int32 Index = 0; Index <= Plan.Edges.Num(); ++Index)
				{
					FString Name;
					if (Index < Plan.Edges.Num())
					{
						const FTaxiGraphEdge& Edge = Graph->Edges[Plan.Edges[Index]];
						Name = !Edge.Taxiway.IsNone() ? Edge.Taxiway.ToString() : Edge.Kind == ETaxiEdgeKind::Runway ? TEXT("RWY ") + Edge.Runway.ToString()
							: StaticEnum<ETaxiEdgeKind>()->GetNameStringByValue(int64(Edge.Kind)).ToLower();
						if (Edge.IsAgainst(Plan.Reverse[Index]))
						{
							Name += TEXT("*");
						}
					}
					if (Name != Previous && !Previous.IsEmpty())
					{
						Way += FString::Printf(TEXT("%s%s(%.0fm)"), Way.IsEmpty() ? TEXT("") : TEXT(" > "), *Previous, Metres);
						Metres = 0.f;
					}
					if (Index < Plan.Edges.Num())
					{
						Metres += Graph->Edges[Plan.Edges[Index]].LengthCm / 100.f;
					}
					Previous = Name;
				}
				UE_LOG(LogATC, Display, TEXT("ATC.PlanRoutes: %s planned %.0f m: %s"), *Tag, Plan.LengthCm / 100.f, *Way);
			}
			FResult& Result = Results.AddDefaulted_GetRef();
			Result.Tag = Tag;
			Result.Fixed = TArray<FVector>(Fixed.GetData() + From, To - From + 1);
			Result.Planned = Plan.Points(*Graph);
			int32 Near = 0;
			for (const FVector& Point : Result.Fixed)
			{
				const double Distance = DistanceToLine(Point, Result.Planned);
				Result.MaxCm = FMath::Max(Result.MaxCm, Distance);
				Near += Distance < 300.0;
			}
			for (const FVector& Point : Result.Planned)
			{
				Result.MaxCm = FMath::Max(Result.MaxCm, DistanceToLine(Point, Result.Fixed));
			}
			Result.Within3m = 100.0 * Near / FMath::Max(Result.Fixed.Num(), 1);
			for (int32 Index = 0; Index < Plan.Edges.Num(); ++Index)
			{
				const FTaxiGraphEdge& Edge = Graph->Edges[Plan.Edges[Index]];
				if (Edge.IsAgainst(Plan.Reverse[Index]))
				{
					Result.WrongPlannedM += Edge.LengthCm / 100.0;
				}
			}
			for (int32 Index = 1; Index + 1 < Result.Fixed.Num(); ++Index)
			{
				const FTaxiGraphPosition On = Graph->Locate(Result.Fixed[Index], FVector2D(Result.Fixed[Index + 1] - Result.Fixed[Index - 1]).GetSafeNormal(), 300.f, ETaxiEdgeKind::Taxiway);
				if (On.IsValid() && Graph->Edges[On.Edge].IsAgainst(On.bReverse))
				{
					Result.WrongFixedM += 2.0;
				}
			}
			Result.LengthRatio = LineLength(Result.Planned) / FMath::Max(LineLength(Result.Fixed), 1.0);
		}
		Results.Sort([](const FResult& A, const FResult& B) { return A.MaxCm > B.MaxCm; });
		int32 Within5 = 0, Within20 = 0, Spread[4] = {};
		double SumWithin = 0.0, WrongFixed = 0.0, WrongPlanned = 0.0, LengthFixed = 0.0, LengthPlanned = 0.0;
		for (const FResult& Result : Results)
		{
			Within5 += Result.MaxCm < 500.0;
			Within20 += Result.MaxCm < 2000.0;
			SumWithin += Result.Within3m;
			++Spread[Result.Within3m >= 95.0 ? 0 : Result.Within3m >= 80.0 ? 1 : Result.Within3m >= 50.0 ? 2 : 3];
			WrongFixed += Result.WrongFixedM;
			WrongPlanned += Result.WrongPlannedM;
			LengthFixed += LineLength(Result.Fixed) / 100.0;
			LengthPlanned += LineLength(Result.Planned) / 100.0;
			UE_LOG(LogATC, Display, TEXT("ATC.PlanRoutes: %-34s apart at most %6.1f m, %5.1f %% within 3 m, length %.2f x, against keep right %4.0f m fixed, %4.0f m planned"),
				*Result.Tag, Result.MaxCm / 100.0, Result.Within3m, Result.LengthRatio, Result.WrongFixedM, Result.WrongPlannedM);
		}
		for (const FString& Fail : Failed)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.PlanRoutes: %s"), *Fail);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.PlanRoutes: %d routes planned, %d not; %d within 5 m all the way, %d within 20 m; on average %.1f %% of the fixed route within 3 m"),
			Results.Num(), Failed.Num(), Within5, Within20, Results.Num() > 0 ? SumWithin / Results.Num() : 0.0);
		UE_LOG(LogATC, Display, TEXT("ATC.PlanRoutes: within 3 m: %d routes 95-100 %%, %d 80-95 %%, %d 50-80 %%, %d below 50 %%; all together %.0f km fixed, %.0f km planned; against keep right %.1f km fixed, %.1f km planned"),
			Spread[0], Spread[1], Spread[2], Spread[3], LengthFixed / 1000.0, LengthPlanned / 1000.0, WrongFixed / 1000.0, WrongPlanned / 1000.0);

		// Pictures of the worst: the fixed route red, the planned one green, the network grey
		for (int32 Index = 0; Index < FMath::Min(Results.Num(), 8); ++Index)
		{
			const FResult& Result = Results[Index];
			if (Result.MaxCm < 500.0)
			{
				break;
			}
			FBox Box(ForceInit);
			for (const FVector& Point : Result.Fixed)
			{
				Box += Point;
			}
			for (const FVector& Point : Result.Planned)
			{
				Box += Point;
			}
			const FBox2D Area = FBox2D(FVector2D(Box.Min), FVector2D(Box.Max)).ExpandBy(5000.0);
			ATCMapSurvey::FPlot Plot(Area, 1400);
			for (const FTaxiGraphEdge& Edge : Graph->Edges)
			{
				if (!Area.IsInside(FVector2D(Edge.Points[0])) && !Area.IsInside(FVector2D(Edge.Points.Last())))
				{
					continue;
				}
				for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
				{
					Plot.Line(Edge.Points[Point - 1], Edge.Points[Point], FColor(80, 80, 85), 0);
				}
			}
			for (int32 Point = 1; Point < Result.Fixed.Num(); ++Point)
			{
				Plot.Line(Result.Fixed[Point - 1], Result.Fixed[Point], FColor(255, 70, 60), 2);
			}
			for (int32 Point = 1; Point < Result.Planned.Num(); ++Point)
			{
				Plot.Line(Result.Planned[Point - 1], Result.Planned[Point], FColor(70, 230, 90), 1);
			}
			Plot.Label(FVector(Area.Min.X + 1000.0, Area.Min.Y + 1000.0, 0.0), FString::Printf(TEXT("%s %.0f M"), *Result.Tag.Replace(TEXT("Route.EHAM."), TEXT("")), Result.MaxCm / 100.0), FColor::White, 3);
			Plot.Save(FString::Printf(TEXT("planroute_%d"), Index));
		}
	}

	FAutoConsoleCommand PlanRoutesCommand(TEXT("ATC.PlanRoutes"),
		TEXT("ATC.PlanRoutes [part of a tag]: plan every fixed taxi route again over DA_TaxiGraph_EHAM and compare (pictures of the worst in Saved/ATC/planroute_*.png)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&PlanRoutes));
}
