// ATC.BakeTaxiGraph: the taxi network of Tools/Lines/bake.js (Data/TaxiGraph/EHAM.txt) into a data asset for the game,
// with the height of the ground under every point, and a picture to check it (step 1 of Docs/Plan_Knooppuntennetwerk.md).

#include "ATCMapSurvey.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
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
			else if (Parts[0] == TEXT("edge") && Parts.Num() >= 11 && FCString::Atoi(*Parts[1]) == Edges.Num())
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
				const int32 Count = FCString::Atoi(*Parts[10]);
				if (Parts.Num() < 11 + 2 * Count || !Nodes.IsValidIndex(Edge.A) || !Nodes.IsValidIndex(Edge.B))
				{
					++Bad;
					Edges.Pop();
					continue;
				}
				for (int32 Index = 0; Index < Count; ++Index)
				{
					Edge.Points.Add(OnGround(FCString::Atod(*Parts[11 + 2 * Index]), FCString::Atod(*Parts[12 + 2 * Index])));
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
}
