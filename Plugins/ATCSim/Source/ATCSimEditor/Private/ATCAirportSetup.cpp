// Real airport data in the maps. ATC.GeoFit lays the OpenStreetMap runways over what the map shows (runway paint or
// lights) and finds where north is and where the map origin lies; the setup commands use that to place stands and
// taxi routes, and the scenario that uses them.

#include "ATCAirportSetup.h"
#include "Algo/Reverse.h"
#include "ATCExampleContent.h"
#include "ATCMapSurvey.h"
#include "ATCTowerScreens.h"
#include "AircraftMovementComponent.h"
#include "AircraftSpawnPoint.h"
#include "GMICamera.h"
#include "LensSetData.h"
#include "MonitorDisplay.h"
#include "PTZControllerComponent.h"
#include "RadioLogDisplay.h"
#include "TowerStripPanel.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "AircraftTypeData.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "ScenarioData.h"
#include "Stand.h"
#include "TaxiRoute.h"
#include "TaxiShape.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "Algo/Find.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/SkinnedMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/SkinnedAsset.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "FileHelpers.h"
#include "GameplayTagsManager.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "Interfaces/IPluginManager.h"
#include "MeshDescription.h"
#include "Rendering/SkeletalMeshLODModel.h"
#include "Rendering/SkeletalMeshModel.h"
#include "Engine/SkeletalMesh.h"
#include "StaticMeshAttributes.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"

namespace ATCSetup
{
	const FName SetupTag(TEXT("ATCSetup"));

	FGameplayTag Tag(const FName& Name)
	{
		return UGameplayTagsManager::Get().RequestGameplayTag(Name, true);
	}

	template<typename T>
	T* GetOrCreateAsset(const FString& Folder, const FString& Name);
	FScenarioEvent Event(float Seconds, const TCHAR* Callsign, const TCHAR* Command, const FString& Parameter = FString());

	FVector FGeo::ToMap(const FVector2D& LatLon) const
	{
		return UAirportData::ProjectGeo(Latitude, Longitude, NorthYawDeg, Origin, LatLon.X, LatLon.Y);
	}

	// ---------------------------------------------------------------- Fitting OSM onto the map

	TArray<FRunwayFit> MeasureRunways(const FGeo& Geo, const TArray<ATCOsm::FRunway>& Runways, const TArray<FVector>& Evidence)
	{
		TArray<FRunwayFit> Result;
		for (const ATCOsm::FRunway& Runway : Runways)
		{
			const FVector2D A(Geo.ToMap(Runway.A));
			const FVector2D B(Geo.ToMap(Runway.B));
			const double Length = FVector2D::Distance(A, B);
			const FVector2D Along = (B - A) / Length;
			const FVector2D Side(-Along.Y, Along.X);
			const double HalfWidth = Runway.WidthM * 50.0 + 2000.0;

			TArray<FVector2D> Points;
			for (const FVector& Point : Evidence)
			{
				const FVector2D D = FVector2D(Point) - A;
				const double T = D | Along;
				if (T > 0.0 && T < Length && FMath::Abs(D | Side) < HalfWidth)
				{
					Points.Add(FVector2D(Point));
				}
			}
			if (Points.Num() < 50)
			{
				continue;
			}

			// Principal axis of the evidence
			FVector2D Center = FVector2D::ZeroVector;
			for (const FVector2D& Point : Points)
			{
				Center += Point;
			}
			Center /= Points.Num();
			double XX = 0.0, XY = 0.0, YY = 0.0;
			for (const FVector2D& Point : Points)
			{
				const FVector2D D = Point - Center;
				XX += D.X * D.X;
				XY += D.X * D.Y;
				YY += D.Y * D.Y;
			}
			const double Angle = 0.5 * FMath::Atan2(2.0 * XY, XX - YY);
			FVector2D Axis(FMath::Cos(Angle), FMath::Sin(Angle));
			if ((Axis | Along) < 0.0)
			{
				Axis = -Axis;
			}
			const FVector2D AxisSide(-Axis.Y, Axis.X);
			double Spread = 0.0;
			for (const FVector2D& Point : Points)
			{
				Spread += FMath::Square((Point - Center) | AxisSide);
			}

			FRunwayFit Fit;
			Fit.Ref = Runway.Ref;
			Fit.AngleDeg = FMath::RadiansToDegrees(FMath::Atan2(Along.X * Axis.Y - Along.Y * Axis.X, Along | Axis));
			Fit.OffsetCm = (Center - A) | Side;
			Fit.Normal = Side;
			Fit.Points = Points.Num();
			Fit.SpreadCm = FMath::Sqrt(Spread / Points.Num());
			Fit.LengthCm = Length;
			Result.Add(Fit);
		}
		return Result;
	}

	FGeo FitGeo(FGeo Geo, const TArray<ATCOsm::FRunway>& Runways, const TArray<FVector>& Evidence, bool bRotate)
	{
		for (int32 Iteration = 0; Iteration < 5; ++Iteration)
		{
			if (bRotate)
			{
				// Rotation: weighted mean angle between the OSM runways and the evidence
				double Sum = 0.0, Weight = 0.0;
				for (const FRunwayFit& Fit : MeasureRunways(Geo, Runways, Evidence))
				{
					Sum += Fit.AngleDeg * Fit.LengthCm;
					Weight += Fit.LengthCm;
				}
				if (Weight > 0.0)
				{
					Geo.NorthYawDeg += float(Sum / Weight);
				}
			}

			// Translation: least squares over the sideways offsets (runways in different directions fix both axes;
			// with one runway direction only the sideways offset is known)
			double M00 = 0.0, M01 = 0.0, M11 = 0.0, R0 = 0.0, R1 = 0.0;
			const TArray<FRunwayFit> Fits = MeasureRunways(Geo, Runways, Evidence);
			for (const FRunwayFit& Fit : Fits)
			{
				const double W = Fit.LengthCm;
				M00 += W * Fit.Normal.X * Fit.Normal.X;
				M01 += W * Fit.Normal.X * Fit.Normal.Y;
				M11 += W * Fit.Normal.Y * Fit.Normal.Y;
				R0 += W * Fit.Normal.X * Fit.OffsetCm;
				R1 += W * Fit.Normal.Y * Fit.OffsetCm;
			}
			const double Det = M00 * M11 - M01 * M01;
			FVector2D Shift = FVector2D::ZeroVector;
			if (Fits.Num() > 0 && FMath::Abs(Det) > 1e-6 * FMath::Square(M00 + M11))
			{
				Shift = FVector2D((M11 * R0 - M01 * R1) / Det, (M00 * R1 - M01 * R0) / Det);
			}
			else if (Fits.Num() > 0)
			{
				Shift = Fits[0].Normal * Fits[0].OffsetCm;
			}
			Geo.Origin += FVector(Shift, 0.0);
		}
		return Geo;
	}

	void LogFits(const TCHAR* Label, const FGeo& Geo, const TArray<ATCOsm::FRunway>& Runways, const TArray<FVector>& Evidence)
	{
		UE_LOG(LogATC, Display, TEXT("ATC.GeoFit %s: north yaw %.3f, map origin X=%.1f Y=%.1f m"), Label, Geo.NorthYawDeg, Geo.Origin.X / 100.0, Geo.Origin.Y / 100.0);
		for (const FRunwayFit& Fit : MeasureRunways(Geo, Runways, Evidence))
		{
			UE_LOG(LogATC, Display, TEXT("ATC.GeoFit %s:   runway %-8s %6d points, angle %+.3f deg, sideways %+.1f m, spread %.1f m"), Label, *Fit.Ref, Fit.Points,
				Fit.AngleDeg, Fit.OffsetCm / 100.0, Fit.SpreadCm / 100.0);
		}
	}

	/** ATC.GeoFit <ICAO> <filter> <lat> <lon> <north yaw> [norotate]: fit the OSM runways onto runway paint/lights in the open map. */
	void GeoFitCommand(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World || Args.Num() < 5)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.GeoFit <ICAO> <material or mesh filter> <lat> <lon> <north yaw> [norotate]"));
			return;
		}
		ATCOsm::FData Data;
		if (!Data.Load(Args[0]))
		{
			return;
		}
		const TArray<ATCOsm::FRunway> Runways = ATCOsm::Runways(Data);
		TArray<FVector> Evidence;
		const int32 Components = ATCMapSurvey::SampleMaterial(World, Args[1], 200.f, Evidence);
		UE_LOG(LogATC, Display, TEXT("ATC.GeoFit %s: %d runways in OSM, %d evidence points from %d components (%s)"), *Args[0], Runways.Num(), Evidence.Num(), Components, *Args[1]);

		FGeo Geo;
		Geo.Latitude = FCString::Atod(*Args[2]);
		Geo.Longitude = FCString::Atod(*Args[3]);
		Geo.NorthYawDeg = FCString::Atof(*Args[4]);
		LogFits(TEXT("before"), Geo, Runways, Evidence);
		Geo = FitGeo(Geo, Runways, Evidence, !(Args.Num() > 5 && Args[5] == TEXT("norotate")));
		LogFits(TEXT("after"), Geo, Runways, Evidence);

		// Picture: evidence grey, OSM runways red
		FBox Box(Evidence);
		for (const ATCOsm::FRunway& Runway : Runways)
		{
			Box += Geo.ToMap(Runway.A);
			Box += Geo.ToMap(Runway.B);
		}
		ATCMapSurvey::FPlot Plot(FBox2D(FVector2D(Box.Min), FVector2D(Box.Max)).ExpandBy(20000.0), 2000);
		Plot.Grid(50000.f, FColor(45, 50, 60), true);
		for (const FVector& Point : Evidence)
		{
			Plot.Point(Point, FColor(150, 150, 150), 0);
		}
		for (const ATCOsm::FRunway& Runway : Runways)
		{
			for (int32 Index = 1; Index < Runway.Line.Num(); ++Index)
			{
				Plot.Line(Geo.ToMap(Runway.Line[Index - 1]), Geo.ToMap(Runway.Line[Index]), FColor::Red, 1);
			}
		}
		Plot.Save(FString(TEXT("geofit_")) + Args[0]);
	}

	FAutoConsoleCommand GeoFitConsoleCommand(TEXT("ATC.GeoFit"),
		TEXT("ATC.GeoFit <ICAO> <material or mesh filter> <lat> <lon> <north yaw> [norotate]: fit OpenStreetMap runways onto the open map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&GeoFitCommand));

	// ---------------------------------------------------------------- Runways in the map

	void FMapRunway::Locate(const FVector& Point, double& OutAlong, double& OutSide) const
	{
		const FVector Dir = Along();
		const FVector D = Point - A;
		OutAlong = D.X * Dir.X + D.Y * Dir.Y;
		OutSide = FMath::Abs(D.X * -Dir.Y + D.Y * Dir.X);
	}

	TArray<FMapRunway> MapRunways(const FGeo& Geo, const TArray<ATCOsm::FRunway>& Runways, const TArray<FVector>& Evidence)
	{
		const TArray<FRunwayFit> Fits = MeasureRunways(Geo, Runways, Evidence);
		TArray<FMapRunway> Result;
		for (const ATCOsm::FRunway& Runway : Runways)
		{
			FMapRunway Mapped;
			Mapped.Ref = Runway.Ref;
			Mapped.A = Geo.ToMap(Runway.A);
			Mapped.B = Geo.ToMap(Runway.B);
			Mapped.HalfWidthCm = Runway.WidthM * 50.0;
			for (const FRunwayFit& Fit : Fits)
			{
				if (!Fit.Ref.IsEmpty() && Fit.Ref == Runway.Ref)
				{
					// OSM is a few metres off; the paint in the map is what the controller sees
					const FVector Shift(Fit.Normal * Fit.OffsetCm, 0.0);
					Mapped.A += Shift;
					Mapped.B += Shift;
				}
			}
			// Then onto the painted centreline itself: one shift for the whole runway left it 1-4 m beside the dashes, and
			// skewed (06/24: 4 m at one end, 1 m at the other; 16-11-2026). The dashes' median offset every 100 m, a
			// straight line through those (stations more than 50 cm off the line dropped), twice with a narrower window
			for (const double Window : { 600.0, 250.0 })
			{
				if (Evidence.IsEmpty())
				{
					break;
				}
				const FVector2D Dir(Mapped.Along());
				const FVector2D Normal(-Dir.Y, Dir.X);
				const double Length = Mapped.Length();
				TArray<FVector2D> Band;   // (along, side) of the paint near the line
				for (const FVector& Point : Evidence)
				{
					const FVector2D Delta = FVector2D(Point - Mapped.A);
					const double Side = Delta | Normal;
					const double Along = Delta | Dir;
					if (FMath::Abs(Side) < Window && Along > 10000.0 && Along < Length - 10000.0)
					{
						Band.Add({ Along, Side });
					}
				}
				TArray<FVector2D> Stations;   // (along, median side)
				for (double Station = 15000.0; Station <= Length - 15000.0; Station += 10000.0)
				{
					TArray<double> Sides;
					for (const FVector2D& Sample : Band)
					{
						if (FMath::Abs(Sample.X - Station) < 5000.0)
						{
							Sides.Add(Sample.Y);
						}
					}
					if (Sides.Num() >= 5)
					{
						Sides.Sort();
						Stations.Add({ Station, Sides[Sides.Num() / 2] });
					}
				}
				double Offset = 0.0, Slope = 0.0;
				for (int32 Round = 0; Round < 2; ++Round)
				{
					double N = 0.0, SumX = 0.0, SumY = 0.0, SumXX = 0.0, SumXY = 0.0;
					for (const FVector2D& Station : Stations)
					{
						if (Round == 0 || FMath::Abs(Station.Y - (Offset + Slope * Station.X)) < 50.0)
						{
							N += 1.0;
							SumX += Station.X;
							SumY += Station.Y;
							SumXX += Station.X * Station.X;
							SumXY += Station.X * Station.Y;
						}
					}
					const double Denominator = N * SumXX - SumX * SumX;
					if (N < 4.0 || FMath::Abs(Denominator) < 1.0)
					{
						Offset = Slope = 0.0;
						break;
					}
					Slope = (N * SumXY - SumX * SumY) / Denominator;
					Offset = (SumY - Slope * SumX) / N;
				}
				const FVector2D ShiftA = Normal * Offset;
				const FVector2D ShiftB = Normal * (Offset + Slope * Length);
				Mapped.A += FVector(ShiftA, 0.0);
				Mapped.B += FVector(ShiftB, 0.0);
				if (Window < 600.0)
				{
					UE_LOG(LogATC, Display, TEXT("Runway %s fitted onto its painted centreline (%d stations), last step %+.2f m / %+.2f m at its ends; ends at %.0f %.0f and %.0f %.0f m"),
						*Mapped.Ref, Stations.Num(), ShiftA.Size() * FMath::Sign(Offset) / 100.0, ShiftB.Size() * FMath::Sign(Offset + Slope * Length) / 100.0,
						Mapped.A.X / 100.0, Mapped.A.Y / 100.0, Mapped.B.X / 100.0, Mapped.B.Y / 100.0);
				}
			}
			Result.Add(Mapped);
		}
		return Result;
	}

	/** The runway end where a takeoff on Designator starts ("36L": the south end of 18R/36L) and the takeoff direction. */
	bool FindTakeoff(const FSite& Site, const FString& Designator, FVector& OutStart, FVector& OutDirection, int32& OutRunway)
	{
		const double Heading = FCString::Atoi(*Designator) * 10.0;
		for (int32 Index = 0; Index < Site.Runways.Num(); ++Index)
		{
			const FMapRunway& Runway = Site.Runways[Index];
			TArray<FString> Ends;
			Runway.Ref.ParseIntoArray(Ends, TEXT("/"));
			if (!Ends.Contains(Designator))
			{
				continue;
			}
			const FVector Along = Runway.Along();
			const double Bearing = FMath::RadiansToDegrees(FMath::Atan2(Along.Y, Along.X)) - Site.Geo.NorthYawDeg;
			const bool bFromA = FMath::Abs(FMath::FindDeltaAngleDegrees(Bearing, Heading)) < 90.0;
			OutStart = bFromA ? Runway.A : Runway.B;
			OutDirection = bFromA ? Along : -Along;
			OutRunway = Index;
			return true;
		}
		UE_LOG(LogATC, Error, TEXT("%s: runway %s not in the OSM data"), *Site.ICAO, *Designator);
		return false;
	}

	FString CompassWord(const FSite& Site, const FVector& Direction)
	{
		const double Bearing = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X)) - Site.Geo.NorthYawDeg + 720.0, 360.0);
		static const TCHAR* Words[] = { TEXT("North"), TEXT("East"), TEXT("South"), TEXT("West") };
		return Words[FMath::RoundToInt(Bearing / 90.0) % 4];
	}

	// ---------------------------------------------------------------- Stands and departures

	struct FStandSpot
	{
		FVector NoseStop = FVector::ZeroVector;
		FVector Direction = FVector::ForwardVector;
		FVector TailEnd = FVector::ZeroVector;
		TSet<int32> LineNodes;
		/** Not a painted or mapped lead-in line: the aircraft is pushed straight back to TailEnd first. */
		bool bSynthetic = false;
	};

	bool FindStand(const FSite& Site, const FString& Ref, FStandSpot& Out)
	{
		const ATCMapSurvey::FNetwork& Network = *Site.Network;

		// "@lat,lon,heading": a stand that is not in the data, nose at that point and heading (true degrees);
		// "#x,y,yaw": the same in map coordinates (cm, degrees), for example under a parked aircraft model of the map
		if (Ref.StartsWith(TEXT("@")) || Ref.StartsWith(TEXT("#")))
		{
			TArray<FString> Parts;
			Ref.RightChop(1).ParseIntoArray(Parts, TEXT(","));
			if (Parts.Num() != 3)
			{
				return false;
			}
			const bool bMap = Ref.StartsWith(TEXT("#"));
			const FVector Nose = bMap ? FVector(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1]), 0.0)
				: Site.Geo.ToMap(FVector2D(FCString::Atod(*Parts[0]), FCString::Atod(*Parts[1])));
			const double Yaw = FMath::DegreesToRadians((bMap ? 0.0 : Site.Geo.NorthYawDeg) + FCString::Atod(*Parts[2]));
			Out.Direction = FVector(FMath::Cos(Yaw), FMath::Sin(Yaw), 0.0);
			const int32 Near = Network.Nearest(Nose, 20000.f);
			Out.NoseStop = FVector(Nose.X, Nose.Y, Near != INDEX_NONE ? Network.Nodes[Near].Z : 0.0);
			Out.TailEnd = Out.NoseStop - Out.Direction * 4000.0;
			Out.bSynthetic = true;
			UE_LOG(LogATC, Display, TEXT("%s stand %s: placed by hand (not in OSM), nose stop X=%.1f Y=%.1f m, heading %s"), *Site.ICAO, *Ref,
				Out.NoseStop.X / 100.0, Out.NoseStop.Y / 100.0, *CompassWord(Site, Out.Direction));
			return true;
		}

		// The mapped lead-in line; OSM often has the stand twice, as a point and as a line: the line is used
		const ATCOsm::FElement* Element = nullptr;
		for (const ATCOsm::FElement* Candidate : Site.Osm.WithTag(TEXT("aeroway"), TEXT("parking_position")))
		{
			if (Candidate->Tag(TEXT("ref")) == Ref && (!Element || (Candidate->bWay && !Element->bWay)))
			{
				Element = Candidate;
			}
		}
		if (Element && !Element->bWay && Site.OwnedNetwork.IsValid())
		{
			// Without paint the lead-in line has to come from OSM
			UE_LOG(LogATC, Error, TEXT("%s: stand %s is only a point in OSM; give it as @lat,lon,heading"), *Site.ICAO, *Ref);
			return false;
		}
		if (!Element)
		{
			UE_LOG(LogATC, Error, TEXT("%s: stand %s not in the OSM data"), *Site.ICAO, *Ref);
			return false;
		}
		const FVector Center = Site.Geo.ToMap(Element->Center());
		const int32 Near = Network.Nearest(Center, 3000.f);
		if (Near == INDEX_NONE)
		{
			UE_LOG(LogATC, Error, TEXT("%s: no lead-in line near stand %s"), *Site.ICAO, *Ref);
			return false;
		}

		// The lead-in line: its own painted line. A network made from OSM lines is one part; there the stand line is
		// the set of nodes along the OSM parking position way
		TArray<int32> Line;
		if (!Site.OwnedNetwork.IsValid() && Network.LinePart[Near] != Network.MainLinePart)
		{
			Line = Network.LineMembers[Network.LinePart[Near]];
		}
		else
		{
			for (int32 Index = 1; Index < Element->Points.Num(); ++Index)
			{
				const FVector P0 = Site.Geo.ToMap(Element->Points[Index - 1]);
				const FVector P1 = Site.Geo.ToMap(Element->Points[Index]);
				TArray<int32> Nearby;
				Network.Query((P0 + P1) * 0.5, FVector::Dist2D(P0, P1) * 0.5 + 200.f, Nearby);
				for (int32 Node : Nearby)
				{
					if (FMath::PointDistToSegment(Network.Nodes[Node] * FVector(1, 1, 0), P0 * FVector(1, 1, 0), P1 * FVector(1, 1, 0)) < 150.f)
					{
						Line.AddUnique(Node);
					}
				}
			}
		}
		Out.LineNodes = TSet<int32>(Line);
		if (Line.Num() < 2)
		{
			UE_LOG(LogATC, Error, TEXT("%s: no lead-in line found for stand %s"), *Site.ICAO, *Ref);
			return false;
		}

		// Ends of the line along its main direction
		FVector Mean = FVector::ZeroVector;
		for (int32 Node : Line)
		{
			Mean += Network.Nodes[Node];
		}
		Mean /= FMath::Max(Line.Num(), 1);
		double XX = 0.0, XY = 0.0, YY = 0.0;
		for (int32 Node : Line)
		{
			const FVector D = Network.Nodes[Node] - Mean;
			XX += D.X * D.X;
			XY += D.X * D.Y;
			YY += D.Y * D.Y;
		}
		const double Angle = 0.5 * FMath::Atan2(2.0 * XY, XX - YY);
		const FVector Axis(FMath::Cos(Angle), FMath::Sin(Angle), 0.0);
		int32 Low = Line[0], High = Line[0];
		for (int32 Node : Line)
		{
			const double T = (Network.Nodes[Node] - Mean) | Axis;
			Low = T < ((Network.Nodes[Low] - Mean) | Axis) ? Node : Low;
			High = T > ((Network.Nodes[High] - Mean) | Axis) ? Node : High;
		}

		// The nose end is the one away from other paint: the other end points at the taxilane
		auto Clearance = [&](int32 End)
		{
			TArray<int32> Nearby;
			Network.Query(Network.Nodes[End], 10000.f, Nearby);
			double Best = 10000.0;
			for (int32 Node : Nearby)
			{
				if (!Out.LineNodes.Contains(Node))
				{
					Best = FMath::Min(Best, FVector::Dist2D(Network.Nodes[Node], Network.Nodes[End]));
				}
			}
			return Best;
		};
		bool bHighIsNose = Clearance(High) > Clearance(Low);

		// On an apron grid from OSM every end touches other lines; there the nose is the end nearest a building
		// (aircraft park nose-in at the terminal)
		if (Site.OwnedNetwork.IsValid())
		{
			auto BuildingDistance = [&Site](const FVector& Point)
			{
				double Best = 20000.0;
				for (const ATCOsm::FElement& Building : Site.Osm.Elements)
				{
					if (!Building.bWay || !Building.IsClosed() || (Building.Tag(TEXT("building")).IsEmpty() && Building.Tag(TEXT("aeroway")) != TEXT("terminal")))
					{
						continue;
					}
					for (int32 Index = 1; Index < Building.Points.Num(); ++Index)
					{
						const FVector A = Site.Geo.ToMap(Building.Points[Index - 1]) * FVector(1, 1, 0);
						const FVector B = Site.Geo.ToMap(Building.Points[Index]) * FVector(1, 1, 0);
						Best = FMath::Min(Best, double(FMath::PointDistToSegment(Point * FVector(1, 1, 0), A, B)));
					}
				}
				return Best;
			};
			const double HighToBuilding = BuildingDistance(Network.Nodes[High]);
			const double LowToBuilding = BuildingDistance(Network.Nodes[Low]);
			if (FMath::Abs(HighToBuilding - LowToBuilding) > 1000.0)
			{
				bHighIsNose = HighToBuilding < LowToBuilding;
			}
		}
		Out.NoseStop = Network.Nodes[bHighIsNose ? High : Low];
		Out.TailEnd = Network.Nodes[bHighIsNose ? Low : High];
		Out.Direction = (Out.NoseStop - Out.TailEnd).GetSafeNormal2D();
		UE_LOG(LogATC, Display, TEXT("%s stand %s: lead-in %d nodes, %.0f m, nose stop X=%.1f Y=%.1f m, heading %s"), *Site.ICAO, *Ref, Line.Num(),
			FVector::Dist2D(Out.NoseStop, Out.TailEnd) / 100.0, Out.NoseStop.X / 100.0, Out.NoseStop.Y / 100.0, *CompassWord(Site, Out.Direction));
		return true;
	}

	/** Point in polygon (ray casting). */
	bool IsInside(const TArray<FVector2D>& Polygon, const FVector2D& Point)
	{
		bool bInside = false;
		for (int32 I = 0, J = Polygon.Num() - 1; I < Polygon.Num(); J = I++)
		{
			const FVector2D& A = Polygon[I];
			const FVector2D& B = Polygon[J];
			if ((A.Y > Point.Y) != (B.Y > Point.Y) && Point.X < (B.X - A.X) * (Point.Y - A.Y) / (B.Y - A.Y) + A.X)
			{
				bInside = !bInside;
			}
		}
		return bInside;
	}

	TArray<FVector> ToPoints(const ATCMapSurvey::FNetwork& Network, const TArray<int32>& Path)
	{
		TArray<FVector> Points;
		for (int32 Node : Path)
		{
			Points.Add(Network.Nodes[Node]);
		}
		return Points;
	}

	/**
	 * Not a centreline to begin or end a route on. With OSM centrelines to compare with (Site.SideCost) those decide;
	 * the paint alone (a line with paint on one side only is an edge line) calls a centreline with one edge line an
	 * edge too, as on the 36R exit of Schiphol.
	 */
	bool IsBesideCentreline(const FSite& Site, int32 Node)
	{
		return Site.SideCost.Num() > 0 ? Site.IsSideLine(Node) : Site.Network->LineCost(Node) > 1.f;
	}

	/**
	 * Where a stand's routes begin: the end of its lead-in line that points at the taxilane. A stand made by hand has no
	 * line: the nearest centreline within 60 m of the point behind it that is not another stand's parking place.
	 */
	int32 StandTail(const FSite& Site, const FStandSpot& Stand, const TArray<float>& Cost)
	{
		const ATCMapSurvey::FNetwork& Network = *Site.Network;
		int32 Tail = Network.Nearest(Stand.TailEnd, Stand.bSynthetic ? 5000.f : 500.f);
		if (Stand.bSynthetic)
		{
			TArray<int32> Around;
			Network.Query(Stand.TailEnd, 6000.f, Around);
			double Best = TNumericLimits<double>::Max();
			for (const int32 Node : Around)
			{
				const double Distance = FVector::DistSquared2D(Network.Nodes[Node], Stand.TailEnd);
				if (Cost[Node] <= 1.f && Distance < Best)
				{
					Best = Distance;
					Tail = Node;
				}
			}
		}
		return Tail;
	}

	/**
	 * The nodes that can be reached from Start over centrelines alone (cost 1): not over a taxiway edge line, a loose
	 * mark or another stand's parking place. A route's far end (holding point, runway exit) is picked among these: a
	 * shoulder stripe on a taxiway edge can lie nearer the runway than the centreline does, but only the edge line
	 * leads to it.
	 */
	TBitArray<> CentrelineReach(const ATCMapSurvey::FNetwork& Network, const TArray<float>& Cost, int32 Start)
	{
		TBitArray<> Reached(false, Network.Nodes.Num());
		if (!Network.Nodes.IsValidIndex(Start))
		{
			return Reached;
		}
		TArray<int32> Open = { Start };
		Reached[Start] = true;
		while (Open.Num() > 0)
		{
			const int32 Node = Open.Pop(EAllowShrinking::No);
			for (const int32 Next : Network.Links[Node])
			{
				if (Reached[Next])
				{
					continue;
				}
				if (Cost[Next] <= 1.f)
				{
					Reached[Next] = true;
					Open.Add(Next);
				}
				else if (Cost[Next] < 100.f)
				{
					// A few nodes of another line in the way (where a centreline crosses a stop bar or the edge line of the
					// taxiway it joins): across them, at most 8 nodes far, to the centreline behind
					TArray<TPair<int32, int32>> Across = { TPair<int32, int32>(Next, 1) };
					TSet<int32> Seen = { Next };
					while (Across.Num() > 0)
					{
						const TPair<int32, int32> At = Across.Pop(EAllowShrinking::No);
						for (const int32 Beyond : Network.Links[At.Key])
						{
							if (Cost[Beyond] <= 1.f)
							{
								if (!Reached[Beyond])
								{
									Reached[Beyond] = true;
									Open.Add(Beyond);
								}
							}
							else if (Cost[Beyond] < 100.f && At.Value < 8 && !Seen.Contains(Beyond))
							{
								Seen.Add(Beyond);
								Across.Add(TPair<int32, int32>(Beyond, At.Value + 1));
							}
						}
					}
				}
			}
		}
		return Reached;
	}

	/** True when the points run through the parking place of another stand (same rule as StandCuts). */
	bool CutsOtherPlace(const FSite& Site, const FString& OwnRef, const FVector& OwnSpot, const TArray<FVector>& Points)
	{
		const FVector Spot(OwnSpot.X, OwnSpot.Y, 0.0);
		for (const FStandZone& Zone : Site.Stands)
		{
			if (Zone.Ref == OwnRef || FMath::PointDistToSegment(Spot, Zone.Nose, Zone.Back) < 2500.f)
			{
				continue;
			}
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(Points[Index - 1], Points[Index]) / 200.f));
				for (int32 Step = 0; Step <= Steps; ++Step)
				{
					if (Zone.Contains(FMath::Lerp(Points[Index - 1], Points[Index], float(Step) / Steps)))
					{
						return true;
					}
				}
			}
		}
		return false;
	}

	/** True when the path follows an edge line beside the centreline for 10 m or more in a row (OutWhere: where that run starts). */
	bool FollowsSideLine(const FSite& Site, const TArray<int32>& Path, FVector* OutWhere = nullptr, float LimitCm = 1000.f)
	{
		double Run = 0.0;
		for (int32 Index = 1; Index < Path.Num(); ++Index)
		{
			if (Site.IsSideLine(Path[Index]) && Site.IsSideLine(Path[Index - 1]))
			{
				Run += FVector::Dist2D(Site.Network->Nodes[Path[Index]], Site.Network->Nodes[Path[Index - 1]]);
				if (Run >= LimitCm)
				{
					if (OutWhere)
					{
						*OutWhere = Site.Network->Nodes[Path[Index]];
					}
					return true;
				}
			}
			else
			{
				Run = 0.0;
			}
		}
		return false;
	}

	bool BuildDeparture(const FSite& Site, FDeparture& D)
	{
		const ATCMapSurvey::FNetwork& Network = *Site.Network;
		FStandSpot Stand;
		if (!D.Type || !FindStand(Site, D.StandRef, Stand))
		{
			return false;
		}
		const float Wheelbase = D.Type->WheelbaseM * ATCUnits::MetersToCm;
		const FVector MainGear = Stand.NoseStop - Stand.Direction * Wheelbase;
		D.Parking = FTransform(Stand.Direction.Rotation(), MainGear);

		FVector RunwayStart, RunwayDirection;
		if (!FindTakeoff(Site, D.Runway, RunwayStart, RunwayDirection, D.RunwayIndex))
		{
			return false;
		}
		const FMapRunway& Runway = Site.Runways[D.RunwayIndex];

		// Centrelines only, and never through another stand's parking place: stands that stand nose to nose would be a
		// short cut between two taxilanes
		const TArray<float> Cost = StandCosts(Site, D.StandRef, MainGear);

		// The route starts at the end of the lead-in line that points at the taxilane
		const int32 Tail = StandTail(Site, Stand, Cost);
		if (Tail == INDEX_NONE)
		{
			UE_LOG(LogATC, Error, TEXT("%s: stand %s is not near any taxi line"), *Site.ICAO, *D.StandRef);
			return false;
		}

		// Goal: the centerline that comes closest to the runway near its start, on the stand's side of the runway. A
		// taxiway around the runway end connects both sides, but lining up from the far side would meet the departures
		// from this side head-on at the holding point
		TArray<int32> Nearby;
		Network.Query(RunwayStart + RunwayDirection * 20000.0, 40000.f, Nearby);
		int32 Goal = INDEX_NONE;
		double BestScore = TNumericLimits<double>::Max();
		const FVector FromStand = MainGear - RunwayStart;
		const double StandSide = FromStand.X * -RunwayDirection.Y + FromStand.Y * RunwayDirection.X;
		// Among the nodes that centrelines lead to from the stand; only when there are none, any centreline node
		const TBitArray<> Reach = CentrelineReach(Network, Cost, Tail);
		for (const bool bReachedOnly : { true, false })
		{
			for (int32 Node : Nearby)
			{
				const FVector Delta = Network.Nodes[Node] - RunwayStart;
				if (Network.Part[Node] != Network.Part[Tail] || IsBesideCentreline(Site, Node) || (bReachedOnly && !Reach[Node])
					|| (Delta.X * -RunwayDirection.Y + Delta.Y * RunwayDirection.X) * StandSide < 0.0)
				{
					continue;
				}
				const double Along = Delta.X * RunwayDirection.X + Delta.Y * RunwayDirection.Y;
				const double Side = FMath::Abs(Delta.X * -RunwayDirection.Y + Delta.Y * RunwayDirection.X);
				const double Score = Side + 0.25 * FMath::Abs(Along - 3000.0);
				if (Along > -5000.0 && Score < BestScore)
				{
					BestScore = Score;
					Goal = Node;
				}
			}
			if (Goal != INDEX_NONE)
			{
				break;
			}
		}
		if (Goal == INDEX_NONE)
		{
			UE_LOG(LogATC, Error, TEXT("%s: no taxiway paint near the start of runway %s"), *Site.ICAO, *D.Runway);
			return false;
		}

		// The pushback and the way out of the stand. A gate that has its pushback already (ATC.AddRunwayRoutes) starts its taxi
		// where that pushback ends, nose the way the tug left it: forwards to the runway, round a block if it lies behind
		TArray<FVector> PushPoints, TaxiPoints;
		TArray<int32> TaxiPath;
		bool bPushSmooth = true;
		if (D.bFromPushEnd)
		{
			// From the pushback end, else from further along its own way out: where it can turn off towards this runway
			TArray<FVector> Along = D.TaxiPrefix;
			if (Along.IsEmpty())
			{
				Along.Add(D.PushEnd);
			}
			int32 Branch = INDEX_NONE;
			for (int32 Index = 0; Index < Along.Num() && TaxiPath.IsEmpty(); Index += 5)
			{
				const FVector From = Index == 0 ? D.PushEnd : Along[Index];
				const FVector2D Heading = Index == 0 ? D.PushEndHeading
					: FVector2D(Along[FMath::Min(Index + 1, Along.Num() - 1)] - Along[Index - 1]).GetSafeNormal();
				TArray<int32> Close;
				Network.Query(From, 1500.f, Close);
				int32 Start = INDEX_NONE;
				for (const int32 Node : Close)
				{
					if (Network.Part[Node] == Network.Part[Goal] && Cost[Node] <= 1.f
						&& (Start == INDEX_NONE || FVector::DistSquared2D(Network.Nodes[Node], From) < FVector::DistSquared2D(Network.Nodes[Start], From)))
					{
						Start = Node;
					}
				}
				if (Start != INDEX_NONE)
				{
					TaxiPath = Network.FindPath(Start, Goal, &Cost, &Heading);
					Branch = Index;
				}
			}
			if (TaxiPath.IsEmpty())
			{
				UE_LOG(LogATC, Error, TEXT("%s: no route from the pushback end of %s to runway %s, nor from further along its own way out"), *Site.ICAO, *D.StandRef, *D.Runway);
				return false;
			}
			TaxiPoints = ToPoints(Network, TaxiPath);
			for (int32 Index = Branch; Index >= 1; --Index)
			{
				TaxiPoints.Insert(Along[Index], 0);
			}
			TaxiPoints.Insert(D.PushEnd, 0);
			D.Face = CompassWord(Site, FVector(D.PushEndHeading, 0.0));
			if (Branch > 0)
			{
				UE_LOG(LogATC, Display, TEXT("%s %s -> %s: follows its own way out for %d m first"), *Site.ICAO, *D.StandRef, *D.Runway, Branch * 10);
			}
		}
		else
		{
			// First the route from the end of the lead-in: where it joins the taxilane and which way it goes from there
			const TArray<int32> First = Network.FindPath(Tail, Goal, &Cost);
			if (First.IsEmpty())
			{
				UE_LOG(LogATC, Error, TEXT("%s: no route from stand %s to runway %s (stand line end node %d in part %d, goal in part %d; main part %d)"), *Site.ICAO,
					*D.StandRef, *D.Runway, Tail, Tail != INDEX_NONE ? Network.Part[Tail] : -1, Network.Part[Goal], Network.MainPart);
				return false;
			}
			int32 JoinIndex = 0;
			while (JoinIndex < First.Num() - 1 && Stand.LineNodes.Contains(First[JoinIndex]))
			{
				++JoinIndex;
			}
			// Past the gap between lead-in and taxilane (a bridge), the first painted node of the taxilane
			const FVector Join = Network.Nodes[First[JoinIndex]];
			FVector Ahead = Join;
			double Walked = 0.0;
			for (int32 Index = JoinIndex + 1; Index < First.Num(); ++Index)
			{
				Walked += FVector::Dist2D(Network.Nodes[First[Index]], Network.Nodes[First[Index - 1]]);
				Ahead = Network.Nodes[First[Index]];
				if (Walked >= 4000.0)
				{
					break;
				}
			}
			const FVector TaxiDirection = (Ahead - Join).GetSafeNormal2D();
			D.Face = CompassWord(Site, TaxiDirection);

			// Pushback: tail first the other way along the taxilane, until the aircraft stands straight on it. A stand placed
			// by hand has no line to follow: straight back to the taxilane first
			// As a tug does it: straight back out of the stand, then one turn of at most 20 m radius (main gear) that ends
			// on the taxilane, tail towards the other way than the aircraft will taxi; the taxi starts there, straight ahead
			{
				const FVector2D Axis = -FVector2D(Stand.Direction).GetSafeNormal();
				const FVector2D Along = FVector2D(TaxiDirection).GetSafeNormal();
				const double Across = Axis ^ Along;
				// Straight back to where the stand's axis crosses the taxilane
				const double Back = ((FVector2D(Join) - FVector2D(MainGear)) ^ Along) / (FMath::Abs(Across) > 1e-3 ? Across : 1e-3);
				const double Turn = FMath::Acos(FMath::Clamp(Axis | -Along, -1.0, 1.0));
				// Only where the stand's axis meets the taxilane near the end of its lead-in, not somewhere far down the line
				const bool bNear = Back < 12000.0 && FVector2D::Distance(FVector2D(MainGear) + Axis * Back, FVector2D(Join)) < 4000.0;
				if (FMath::Abs(Across) > 0.5 && Back > 1000.0 && bNear && Turn < FMath::DegreesToRadians(150.0))
				{
					const double Tan = FMath::Tan(Turn * 0.5);
					const double Radius = FMath::Clamp((Back - 500.0) / Tan, 600.0, 2000.0);
					const double Tangent = FMath::Min(Radius * Tan, Back);
					const double Bend = Tangent / Tan;
					const FVector2D Corner = FVector2D(MainGear) + Axis * Back;
					const FVector2D ArcStart = Corner - Axis * Tangent;
					// Turning left (Axis x -Along > 0): the centre lies left of the way back
					const double Side = (Axis ^ -Along) > 0.0 ? 1.0 : -1.0;
					const FVector2D Center = ArcStart + FVector2D(-Axis.Y, Axis.X) * Side * Bend;
					TArray<FVector> Arc = { MainGear };
					const int32 Steps = FMath::Clamp(FMath::CeilToInt(Bend * Turn / 100.0), 4, 60);
					for (int32 Step = 0; Step <= Steps; ++Step)
					{
						const FVector2D Point = Center + (ArcStart - Center).GetRotated(FMath::RadiansToDegrees(Side * Turn * Step / Steps));
						Arc.Add(FVector(Point, MainGear.Z));
					}
					for (const float Extra : { Wheelbase + 3000.f, Wheelbase + 1500.f, Wheelbase + 500.f })
					{
						const FVector End(Corner - Along * FMath::Max<double>(Extra, Tangent + 100.0), Join.Z);
						TArray<FVector> Candidate = Arc;
						Candidate.Add(End);
						if (!CutsOtherPlace(Site, D.StandRef, MainGear, Candidate))
						{
							PushPoints = Candidate;
							PushPoints.RemoveAt(0);   // MainGear goes in again below
							TaxiPath = TArray<int32>(First.GetData() + JoinIndex, First.Num() - JoinIndex);
							TaxiPoints = ToPoints(Network, TaxiPath);
							TaxiPoints.Insert(End, 0);
							break;
						}
					}
				}
			}
			const int32 PushStart = Stand.bSynthetic ? Tail : Network.Nearest(MainGear, 1000.f);
			int32 PushEnd = Network.Nearest(Join - TaxiDirection * (Wheelbase + 3000.f), 2500.f);
			TArray<int32> PushPath = PushPoints.IsEmpty() && PushEnd != INDEX_NONE && Cost[PushEnd] <= 1.f ? Network.FindPath(PushStart, PushEnd, &Cost) : TArray<int32>();
			if (!PushPoints.IsEmpty())
			{
				// Done above
			}
			else if (PushPath.Num() > 0 && !PushPath.ContainsByPredicate([&Cost](int32 Node) { return Cost[Node] >= 100.f; }))
			{
				PushPoints = ToPoints(Network, PushPath);
				// Taxi: from the end of the pushback to the runway
				TaxiPath = Network.FindPath(PushEnd, Goal, &Cost);
				TaxiPoints = ToPoints(Network, TaxiPath);
			}
			else
			{
				// No centreline that way (the end of a taxilane), or only through the parking place of the stand next door:
				// back along its own lead-in and from there tail first onto the taxilane's own line, as far as that stays out
				// of the other parking places; then it taxis out over the way found first
				auto InOtherPlace = [&Site, &D, &MainGear](const FVector& Point)
				{
					const FVector Spot(MainGear.X, MainGear.Y, 0.0);
					return Site.Stands.ContainsByPredicate([&](const FStandZone& Zone)
					{
						return Zone.Ref != D.StandRef && FMath::PointDistToSegment(Spot, Zone.Nose, Zone.Back) >= 2500.f && Zone.Contains(Point);
					});
				};
				PushPath = Network.FindPath(PushStart, First[JoinIndex], &Cost);
				PushPoints = ToPoints(Network, PushPath);
				TaxiPath = TArray<int32>(First.GetData() + JoinIndex, First.Num() - JoinIndex);
				TaxiPoints = ToPoints(Network, TaxiPath);
				for (const float Back : { Wheelbase + 3000.f, Wheelbase + 1500.f, Wheelbase + 500.f })
				{
					const FVector End = Join - TaxiDirection * Back;
					if (!InOtherPlace(End) && !InOtherPlace((End + Join) * 0.5))
					{
						PushPoints.Add(End);
						TaxiPoints.Insert(End, 0);
						break;
					}
				}
				UE_LOG(LogATC, Display, TEXT("%s stand %s: no centreline to push back along, pushback onto the line of its taxilane (%d points)"), *Site.ICAO,
					*D.StandRef, PushPoints.Num());
			}
			if (PushPoints.Num() == 0 || TaxiPoints.Num() == 0)
			{
				UE_LOG(LogATC, Error, TEXT("%s: no pushback or taxi route for stand %s"), *Site.ICAO, *D.StandRef);
				return false;
			}
			PushPoints.Insert(MainGear, 0);
			// Simplify: the nodes of painted lines zigzag a few decimetres, which the curve speed limit would read as bends.
			// No bend tighter than a tug turns an airliner (about 11 m at the main gear)
			// A tug turns the aircraft almost about its main gear: down to 6 m there. But no loops: a pushback turns the
			// aircraft at most about half round
			D.Push = ATCMapSurvey::SmoothBends(ATCMapSurvey::Simplify(PushPoints, 20.f), 600.f, &bPushSmooth);
			double PushTurn = 0.0;
			for (int32 Index = 2; Index < D.Push.Num(); ++Index)
			{
				const FVector2D In = FVector2D(D.Push[Index - 1] - D.Push[Index - 2]).GetSafeNormal();
				const FVector2D Out = FVector2D(D.Push[Index] - D.Push[Index - 1]).GetSafeNormal();
				PushTurn += FMath::Acos(FMath::Clamp(In | Out, -1.0, 1.0));
			}
			bPushSmooth &= PushTurn < FMath::DegreesToRadians(200.0);
		}

		const FVector Last = TaxiPoints.Last();
		const double LastAlong = (Last - RunwayStart) | RunwayDirection;
		FVector OnCenterline = RunwayStart + RunwayDirection * LastAlong;
		OnCenterline.Z = Last.Z;
		if (FVector::Dist2D(OnCenterline, Last) > 500.0)
		{
			TaxiPoints.Add(OnCenterline);
		}
		// No bend tighter than an airliner taxies (about 21 m): zigzags over gaps in the paint become one smooth line. The
		// lineup ends with a straight that is kept exactly on the runway centreline (the smoothing pulled the old 60 m end
		// up to 34 m sideways, 16-11-2026): 60 m kept after 40 m to finish the turn in, else more room for the turn
		bool bTaxiSmooth = false;
		for (const TPair<double, double>& Lineup : { TPair<double, double>(10000.0, 6000.0), TPair<double, double>(16000.0, 8000.0), TPair<double, double>(25000.0, 10000.0) })
		{
			TArray<FVector> Points = TaxiPoints;
			Points.Add(OnCenterline + RunwayDirection * Lineup.Key);
			bTaxiSmooth = true;
			D.Taxi = ATCMapSurvey::SmoothBends(ATCMapSurvey::RoundCorners(ATCMapSurvey::Simplify(Points, 80.f), 3500.f), 2100.f, &bTaxiSmooth, Lineup.Value);
			if (bTaxiSmooth)
			{
				break;
			}
		}
		FVector SideAt = FVector::ZeroVector;
		const bool bCutsPush = CutsOtherPlace(Site, D.StandRef, MainGear, D.Push), bCutsTaxi = CutsOtherPlace(Site, D.StandRef, MainGear, D.Taxi);
		if (bCutsPush || bCutsTaxi || FollowsSideLine(Site, TaxiPath, &SideAt, D.SideLineLimitCm))
		{
			UE_LOG(LogATC, Warning, TEXT("%s: stand %s skipped for %s, its %s"), *Site.ICAO, *D.StandRef, *D.Runway, bCutsPush ? TEXT("pushback runs through another parking place")
				: bCutsTaxi ? TEXT("way out runs through another parking place") : *FString::Printf(TEXT("way out runs along an edge line at %.0f %.0f m"), SideAt.X / 100.0, SideAt.Y / 100.0));
			return false;
		}
		if (!bPushSmooth || !bTaxiSmooth)
		{
			UE_LOG(LogATC, Warning, TEXT("%s: stand %s skipped, its %s would turn back on itself"), *Site.ICAO, *D.StandRef, bPushSmooth ? TEXT("taxi route") : TEXT("pushback"));
			return false;
		}

		// The apron ends where the route leaves the mapped aprons, or (paint) where it reaches the taxiway system
		D.ApronEnd = TaxiPoints[0];
		if (Site.Aprons.Num() > 0)
		{
			for (const FVector& Point : TaxiPoints)
			{
				bool bOnApron = false;
				for (const TArray<FVector2D>& Apron : Site.Aprons)
				{
					bOnApron |= IsInside(Apron, FVector2D(Point));
				}
				if (!bOnApron)
				{
					D.ApronEnd = Point;
					break;
				}
			}
		}
		else
		{
			for (int32 Node : TaxiPath)
			{
				if (Network.LinePart[Node] == Network.MainLinePart)
				{
					D.ApronEnd = Network.Nodes[Node];
					break;
				}
			}
		}

		double Length = 0.0;
		for (int32 Index = 1; Index < D.Taxi.Num(); ++Index)
		{
			Length += FVector::Dist2D(D.Taxi[Index - 1], D.Taxi[Index]);
		}
		UE_LOG(LogATC, Display, TEXT("%s %s -> %s: pushback %d points face %s, taxi %d points %.0f m"), *Site.ICAO, *D.StandRef, *D.Runway, D.Push.Num(),
			*D.Face, D.Taxi.Num(), Length / 100.0);
		return true;
	}

	/** atc.LogExits 1: BuildArrival logs the paint nodes it could have left the runway on (and why not). */
	static int32 GLogArrivalExits = 0;
	static FAutoConsoleVariableRef LogExitsVar(TEXT("atc.LogExits"), GLogArrivalExits, TEXT("1: arrival building logs the candidate runway exit nodes"));

	bool BuildArrival(const FSite& Site, FDeparture& D)
	{
		const ATCMapSurvey::FNetwork& Network = *Site.Network;
		FStandSpot Stand;
		if (D.ArrivalRunway.IsEmpty() || !D.Type || !FindStand(Site, D.StandRef, Stand))
		{
			return false;
		}
		const float Wheelbase = D.Type->WheelbaseM * ATCUnits::MetersToCm;
		const FVector MainGear = Stand.NoseStop - Stand.Direction * Wheelbase;
		// Centrelines only, and never through another stand's parking place (see StandCosts)
		const TArray<float> BaseCost = StandCosts(Site, D.StandRef, MainGear);
		const int32 Tail = StandTail(Site, Stand, BaseCost);
		const int32 Parked = Network.Nearest(MainGear, 1500.f);
		FVector Threshold, LandingDirection;
		if (Tail == INDEX_NONE || Parked == INDEX_NONE || !FindTakeoff(Site, D.ArrivalRunway, Threshold, LandingDirection, D.ArrivalRunwayIndex))
		{
			UE_LOG(LogATC, Warning, TEXT("%s: no arrival for %s on %s (stand line or runway missing)"), *Site.ICAO, *D.StandRef, *D.ArrivalRunway);
			return false;
		}
		const FMapRunway& Runway = Site.Runways[D.ArrivalRunwayIndex];

		// Exit: a taxiway centreline beside the runway 42 to 78 % of its length past the threshold (1.4 to 2.6 km on a
		// 3.3 km runway, 0.85 to 1.5 km on the 2 km Oostbaan), connected to the stand. Paint stops at the runway edge, so
		// the exit is the line node closest to the runway in that stretch
		const double RunwayLength = FVector::Dist2D(Runway.A, Runway.B);
		// Narrow-bodies brake to taxi speed sooner and leave earlier than wide-bodies: two exit streams on one landing
		// runway (with all on one exit the next landing went around while the last still taxied off, 17-11-2026)
		// User 18-11-2026: on 27 they left too early (small ones at 1.37 km): small ones now around 57 % (the 2 km exit the
		// wide-bodies had), wide-bodies around 70 % (about 2.4 km on 27); near the runway edge counts more than the exact place
		const bool bWide = (D.Type->AerodromeCode >= EAerodromeCode::E && !D.bEarlyExit) || D.bLateExit;   // the 787 brakes like a small one (bEarlyExit); a small one rolls on (bLateExit)
		// The end exit (user 01-12-2026: both exits taken -> roll on fast to the end): the last 750 m, best right at the end
		const double ExitFrom = D.bEndExit ? RunwayLength - 75000.0 : (bWide ? 0.62 : 0.52) * RunwayLength;
		const double ExitBest = D.bEndExit ? RunwayLength - 10000.0 : (bWide ? 0.70 : 0.575) * RunwayLength;
		const double AlongWeight = 0.15;
		// A short runway (the Oostbaan, 2 km) may be left at its end
		const double ExitTo = D.bEndExit || RunwayLength < 250000.0 ? RunwayLength + 15000.0 : FMath::Min(0.78 * RunwayLength, RunwayLength - 30000.0);
		TArray<int32> Nearby;
		Network.Query(Threshold + LandingDirection * (0.5 * (ExitFrom + ExitTo)), float(0.5 * (ExitTo - ExitFrom) + 40000.0), Nearby);
		int32 Exit = INDEX_NONE;
		double ExitAlong = 0.0;
		double BestScore = TNumericLimits<double>::Max();
		// Among the nodes that centrelines lead to from the stand (a shoulder stripe on the taxiway edge lies nearer the
		// runway, but from it the way in runs along the edge line); only when there are none, any centreline node
		const TBitArray<> Reach = CentrelineReach(Network, BaseCost, Tail);
		// First pass also only on the main taxiway lines: a stop bar is loose paint, and as the exit it put an S-bend into the
		// turn off the end of the Oostbaan (17-11-2026)
		for (const int32 Pass : { 0, 1, 2 })
		{
			const bool bReachedOnly = Pass < 2;
			for (int32 Node : Nearby)
			{
				if (Network.Part[Node] != Network.Part[Tail] || IsBesideCentreline(Site, Node) || (bReachedOnly && !Reach[Node])
					|| (Pass == 0 && Network.LinePart[Node] != Network.MainLinePart))
				{
					continue;
				}
				const FVector Delta = Network.Nodes[Node] - Threshold;
				const double Along = Delta.X * LandingDirection.X + Delta.Y * LandingDirection.Y;
				const double Side = FMath::Abs(Delta.X * -LandingDirection.Y + Delta.Y * LandingDirection.X);
				const bool bPastEnd = Along > RunwayLength;   // a taxiway straight on beyond the runway end
				if (Along < ExitFrom || Along > ExitTo || (!bPastEnd && Side < Runway.HalfWidthCm + 800.0) || Side > Runway.HalfWidthCm + 15000.0)
				{
					continue;
				}
				// Not an exit angled back against the landing (at 2 km on 27 two exits cross in an X, one made for 09 landings):
				// the paint line, taken away from the runway, must not lead back more than about 20 degrees
				if (Pass < 2 && !bPastEnd)
				{
					FVector2D Line = Network.LineDirection(Node);
					const FVector2D Normal(-LandingDirection.Y, LandingDirection.X);
					const double Outward = FMath::Sign(FVector2D(Delta) | Normal);
					Line = (Line | Normal) * Outward < 0.0 ? -Line : Line;
					if (FMath::Abs(Line | Normal) > 0.2 && (Line | FVector2D(LandingDirection)) < -0.35)
					{
						continue;
					}
				}
				const double Score = Side + AlongWeight * FMath::Abs(Along - ExitBest);
				if (Score < BestScore)
				{
					BestScore = Score;
					Exit = Node;
					ExitAlong = Along;
				}
			}
			if (Exit != INDEX_NONE)
			{
				break;
			}
		}
		if (Exit == INDEX_NONE)
		{
			// Why not: the painted nodes in the stretch beside the runway, by their distance to it
			int32 InStretch = 0, Connected = 0, Centre = 0;
			double NearestSide = TNumericLimits<double>::Max();
			for (int32 Node : Nearby)
			{
				const FVector Delta = Network.Nodes[Node] - Threshold;
				const double Along = Delta.X * LandingDirection.X + Delta.Y * LandingDirection.Y;
				const double Side = FMath::Abs(Delta.X * -LandingDirection.Y + Delta.Y * LandingDirection.X);
				if (Along >= ExitFrom && Along <= ExitTo && Side > Runway.HalfWidthCm + 800.0 && Side < Runway.HalfWidthCm + 30000.0)
				{
					++InStretch;
					Connected += Network.Part[Node] == Network.Part[Tail] ? 1 : 0;
					Centre += IsBesideCentreline(Site, Node) ? 0 : 1;
					NearestSide = FMath::Min(NearestSide, Side - Runway.HalfWidthCm);
				}
			}
			UE_LOG(LogATC, Warning, TEXT("%s: no exit off runway %s towards stand %s (%d painted nodes beside it within 300 m, %d connected to the stand, %d on a centreline, nearest %.0f m from the edge)"),
				*Site.ICAO, *D.ArrivalRunway, *D.StandRef, InStretch, Connected, Centre, NearestSide < 1e9 ? NearestSide / 100.0 : -1.0);
			return false;
		}
		// To the far end of the stand's lead-in line and along it onto the stand: nose-in, also where another painted
		// line passes closer to the main gear than the lead-in does. Into the lead-in only at that far end: coming in
		// from the nose end and turning back would be a U-turn on the stand
		TArray<float> Cost = BaseCost;
		for (int32 Node : Stand.LineNodes)
		{
			Cost[Node] = Node == Tail ? 1.f : 1000.f;
		}
		// Leaving the runway the aircraft already heads for the exit: no turning back from there
		const FVector2D ExitHeading = FVector2D(Network.Nodes[Exit] - (Threshold + LandingDirection * (ExitAlong - 1.5 * FMath::Abs(
			(Network.Nodes[Exit] - Threshold).X * -LandingDirection.Y + (Network.Nodes[Exit] - Threshold).Y * LandingDirection.X)))).GetSafeNormal();
		TArray<int32> Path = Network.FindPath(Exit, Tail, &Cost, &ExitHeading);
		if (Path.IsEmpty())
		{
			Path = Network.FindPath(Exit, Tail, &Cost);
		}
		if (Path.IsEmpty())
		{
			UE_LOG(LogATC, Warning, TEXT("%s: no taxi route from the %s exit to stand %s"), *Site.ICAO, *D.ArrivalRunway, *D.StandRef);
			return false;
		}
		FVector SideAt = FVector::ZeroVector;
		if (FollowsSideLine(Site, Path, &SideAt, D.SideLineLimitCm))
		{
			UE_LOG(LogATC, Warning, TEXT("%s: stand %s skipped for %s, its taxi-in runs along an edge line at %.0f %.0f m"), *Site.ICAO, *D.StandRef, *D.ArrivalRunway,
				SideAt.X / 100.0, SideAt.Y / 100.0);
			return false;
		}
		// Worth knowing: a taxi-in that could not stay on the centrelines
		int32 Beside = 0;
		FVector FirstBeside = FVector::ZeroVector;
		for (const int32 Node : Path)
		{
			if (Site.IsSideLine(Node) && Beside++ == 0)
			{
				FirstBeside = Network.Nodes[Node];
			}
		}
		if (Beside > 50)
		{
			UE_LOG(LogATC, Warning, TEXT("%s %s -> %s: %d of %d points of the taxi-in lie on a line beside the centreline, from X=%.0f Y=%.0f m (exit at X=%.0f Y=%.0f m, part %d, main %d; line part %d of exit, main line %d)"),
				*Site.ICAO, *D.ArrivalRunway, *D.StandRef, Beside, Path.Num(), FirstBeside.X / 100.0, FirstBeside.Y / 100.0, Network.Nodes[Exit].X / 100.0,
				Network.Nodes[Exit].Y / 100.0, Network.Part[Exit], Network.MainPart, Network.LinePart[Exit], Network.MainLinePart);
		}

		// Why this exit: the paint nodes near the runway edge in the stretch, per 100 m, and what keeps them out
		if (GLogArrivalExits)
		{
			TMap<int32, FString> PerStretch;
			for (int32 Node : Nearby)
			{
				const FVector Delta = Network.Nodes[Node] - Threshold;
				const double Along = Delta.X * LandingDirection.X + Delta.Y * LandingDirection.Y;
				const double Side = FMath::Abs(Delta.X * -LandingDirection.Y + Delta.Y * LandingDirection.X);
				if (Side > Runway.HalfWidthCm + 800.0 && Side < Runway.HalfWidthCm + 4000.0)
				{
					FString& Text = PerStretch.FindOrAdd(FMath::FloorToInt(Along / 10000.0));
					Text += FString::Printf(TEXT("%s%s%s "), Network.Part[Node] != Network.Part[Tail] ? TEXT("P") : TEXT(""),
						IsBesideCentreline(Site, Node) ? TEXT("B") : TEXT(""), Reach[Node] ? TEXT("r") : TEXT("-"));
				}
			}
			PerStretch.KeySort(TLess<int32>());
			for (const TPair<int32, FString>& Pair : PerStretch)
			{
				UE_LOG(LogATC, Display, TEXT("%s %s exit nodes at %d00 m: %s"), *Site.ICAO, *D.ArrivalRunway, Pair.Key, *Pair.Value.Left(120));
			}
		}
		// Rollout on the centreline, turn off towards the exit, taxi in, last metres straight onto the stand
		const FVector ExitPoint = Network.Nodes[Exit];
		const double ExitSide = FMath::Abs((ExitPoint - Threshold).X * -LandingDirection.Y + (ExitPoint - Threshold).Y * LandingDirection.X);
		auto OnCenterline = [&](double Along)
		{
			FVector Point = Threshold + LandingDirection * Along;
			Point.Z = ExitPoint.Z;
			return Point;
		};
		// Straight on down the centre line to where the exit's own line meets it, then the turn: a right-angled exit (the one
		// at the end of the Oostbaan) was cut across the grass from 140 m before it (user 17-11-2026: "first a bit straight,
		// then right", "not over the grass at the end of the runway"). An exit line nearly along the runway: 1.5 times its
		// offset before it, as before
		double TurnAlong = ExitAlong - ExitSide * 1.5;
		{
			// The way the taxi-in leaves the exit (its first 60 m): a loose paint mark at the exit can run along the runway
			FVector2D Line = Network.LineDirection(Exit);
			for (const int32 Node : Path)
			{
				if (FVector::Dist2D(Network.Nodes[Node], ExitPoint) >= 6000.0)
				{
					Line = FVector2D(Network.Nodes[Node] - ExitPoint).GetSafeNormal();
					break;
				}
			}
			const FVector2D Way(LandingDirection);
			const double Cross = Way.X * Line.Y - Way.Y * Line.X;
			// Only an exit that goes on forwards or at a right angle; one whose way leads back against the landing direction
			// (a line along a parallel taxiway) keeps the turn before it, or the route makes an S on the runway
			if (FMath::Abs(Cross) > FMath::Sin(FMath::DegreesToRadians(20.0)) && (Line | Way) > -0.15)
			{
				const FVector2D Delta(ExitPoint - Threshold);
				const double SignedSide = Way.X * Delta.Y - Way.Y * Delta.X;
				const double Meet = -SignedSide / Cross;   // along the exit line from the exit node to the centre line
				TurnAlong = FMath::Clamp(ExitAlong + Meet * (Line | Way), ExitAlong - ExitSide * 3.0, ExitAlong + 5000.0);
			}
		}
		// The painted lead-off line itself, back from the exit to where it leaves the runway centre line: the yellow exit line
		// starts on the centre line and curves off; turning onto the exit node in a straight line cut the corner across the
		// grass (27: 50 m, 22: 30-100 m, 17-11-2026). Each step goes to a linked paint node nearer the centre line and not
		// further down the runway, at most 3 m (no bridges)
		TArray<FVector> LeadOff;
		const double MeetAlong = TurnAlong;
		{
			auto SideOf = [&](int32 Node)
			{
				const FVector Delta = Network.Nodes[Node] - Threshold;
				return FMath::Abs(Delta.X * -LandingDirection.Y + Delta.Y * LandingDirection.X);
			};
			auto AlongOf = [&](int32 Node)
			{
				const FVector Delta = Network.Nodes[Node] - Threshold;
				return Delta.X * LandingDirection.X + Delta.Y * LandingDirection.Y;
			};
			// Back towards the runway: nearer the centre line, or (where the curve runs almost along the runway) back up it
			int32 Here = Exit;
			TArray<int32> Back;
			TSet<int32> Seen = { Exit };
			double Walked = 0.0;
			for (int32 Step = 0; Step < 600 && SideOf(Here) > 150.0 && Walked < 40000.0; ++Step)
			{
				int32 Best = INDEX_NONE;
				double BestSide = TNumericLimits<double>::Max();
				for (const int32 Next : Network.Links[Here])
				{
					const double Side = SideOf(Next);
					// Never forwards along the runway: a lead-off line meets the runway before its exit (for the 27 wide-body exit
					// a line further on was followed, and the route ran past the exit and hooked back)
					if (!Seen.Contains(Next) && FVector::Dist2D(Network.Nodes[Next], Network.Nodes[Here]) <= 300.0 && Side <= SideOf(Here) + 20.0
						&& AlongOf(Next) <= AlongOf(Here) + 50.0 && (Side < SideOf(Here) - 5.0 || AlongOf(Next) < AlongOf(Here) - 20.0) && Side < BestSide)
					{
						BestSide = Side;
						Best = Next;
					}
				}
				if (Best == INDEX_NONE)
				{
					break;
				}
				Walked += FVector::Dist2D(Network.Nodes[Best], Network.Nodes[Here]);
				Seen.Add(Best);
				Back.Add(Best);
				Here = Best;
			}
			const double EndSide = SideOf(Here);
			if (Back.Num() > 0 && EndSide <= 300.0)
			{
				// The paint reaches the centre line: along it all the way
				TurnAlong = AlongOf(Here);
				for (int32 Index = Back.Num() - 1; Index >= 0; --Index)
				{
					LeadOff.Add(Network.Nodes[Back[Index]]);
				}
				LeadOff[0] = OnCenterline(TurnAlong);
			}
			else if (EndSide < Runway.HalfWidthCm + 2500.0)
			{
				// The paint stops at the runway edge: its own line goes on straight to the centre line. Its direction from the
				// last 15 m walked, or (the exit node itself is the paint end, 27 at 2 km) from the taxi-in's first 15 m
				FVector2D Towards = FVector2D::ZeroVector;
				if (Back.Num() >= 8)
				{
					Towards = FVector2D(Network.Nodes[Here] - Network.Nodes[Back[Back.Num() - 8]]).GetSafeNormal();
				}
				else
				{
					for (const int32 Node : Path)
					{
						if (FVector::Dist2D(Network.Nodes[Node], Network.Nodes[Here]) >= 1500.0)
						{
							Towards = FVector2D(Network.Nodes[Here] - Network.Nodes[Node]).GetSafeNormal();
							break;
						}
					}
				}
				const FVector2D Normal(-LandingDirection.Y, LandingDirection.X);
				const FVector2D Delta(Network.Nodes[Here] - Threshold);
				const double Signed = Delta | Normal;
				const double Rate = Towards | Normal;   // change of the signed side per cm along Towards
				if (Signed * Rate < 0.0 && FMath::Abs(Rate) > 0.2)
				{
					const double ToCentre = -Signed / Rate;
					if (ToCentre < 8000.0)
					{
						TurnAlong = AlongOf(Here) + ToCentre * (Towards | FVector2D(LandingDirection));
						LeadOff.Add(OnCenterline(TurnAlong));
						for (int32 Index = Back.Num() - 1; Index >= 0; --Index)
						{
							LeadOff.Add(Network.Nodes[Back[Index]]);
						}
					}
				}
			}
			// The turn off the runway never lies past the exit itself
			if (LeadOff.Num() > 0 && TurnAlong > ExitAlong + 2000.0)
			{
				UE_LOG(LogATC, Display, TEXT("%s %s -> %s: lead-off paint met the runway %.0f m past the exit, not used"), *Site.ICAO,
					*D.ArrivalRunway, *D.StandRef, (TurnAlong - ExitAlong) / 100.0);
				LeadOff.Reset();
				TurnAlong = MeetAlong;
			}
			if (LeadOff.Num() == 0)
			{
				UE_LOG(LogATC, Display, TEXT("%s %s -> %s: lead-off walk from the exit ended %.0f m from the centre line after %d steps"), *Site.ICAO,
					*D.ArrivalRunway, *D.StandRef, EndSide / 100.0, Back.Num());
			}
		}
		TArray<FVector> Points = { OnCenterline(TurnAlong - 40000.0), OnCenterline(TurnAlong) };
		Points.Append(LeadOff);
		TArray<FVector> Taxi = ToPoints(Network, Path);
		// Without lead-off paint the exit can be a loose mark (the stop bar across the taxiway off the Oostbaan end, which has
		// no centre line): those first points go, the route runs straight on to the taxiway paint beyond
		if (LeadOff.Num() == 0)
		{
			int32 Loose = 0;
			while (Loose + 1 < Path.Num() && Network.LinePart[Path[Loose]] != Network.MainLinePart
				&& FVector::Dist2D(Network.Nodes[Path[Loose]], ExitPoint) < 6000.0)
			{
				++Loose;
			}
			Taxi.RemoveAt(0, Loose);
		}
		// Without lead-off paint: straight from the turn on the runway to the taxiway 40 m past the exit node, when the paint
		// in between lies within 3 m of that line (at the end of the Oostbaan the paint around the stop bar made a 5 m jog)
		if (LeadOff.Num() == 0 && Taxi.Num() > 2)
		{
			const FVector From = OnCenterline(TurnAlong);
			int32 Skip = 0;
			while (Skip + 1 < Taxi.Num() && FVector::Dist2D(Taxi[Skip + 1], Taxi[0]) < 4000.0)
			{
				++Skip;
			}
			bool bStraight = Skip > 0;
			for (int32 Index = 0; Index < Skip && bStraight; ++Index)
			{
				bStraight = FMath::PointDistToSegment(FVector(Taxi[Index].X, Taxi[Index].Y, 0.0), FVector(From.X, From.Y, 0.0),
					FVector(Taxi[Skip].X, Taxi[Skip].Y, 0.0)) < 300.0;
			}
			if (bStraight)
			{
				Taxi.RemoveAt(0, Skip);
			}
		}
		Points.Append(Taxi);
		Points.Add(Stand.TailEnd + (MainGear - Stand.TailEnd).GetSafeNormal2D() * 1000.0);
		Points.Add(MainGear);
		bool bArrivalSmooth = true;
		D.Arrival = ATCMapSurvey::SmoothBends(ATCMapSurvey::RoundCorners(ATCMapSurvey::Simplify(Points, 80.f), 3500.f), 2100.f, &bArrivalSmooth);
		UE_LOG(LogATC, Display, TEXT("%s %s -> %s: %s"), *Site.ICAO, *D.ArrivalRunway, *D.StandRef, LeadOff.Num() > 0
			? *FString::Printf(TEXT("leaves the runway along its painted lead-off line (%d points, from %.0f m past the threshold)"), LeadOff.Num(), TurnAlong / 100.0)
			: TEXT("no lead-off paint on the runway, turns onto the exit"));
		if (CutsOtherPlace(Site, D.StandRef, MainGear, D.Arrival) || !bArrivalSmooth)
		{
			UE_LOG(LogATC, Warning, TEXT("%s: stand %s skipped for %s, its taxi-in %s"), *Site.ICAO, *D.StandRef, *D.ArrivalRunway,
				bArrivalSmooth ? TEXT("runs through another parking place") : TEXT("would turn back on itself"));
			return false;
		}

		// The apron starts where the path leaves the main taxiway lines (the taxilane and lead-in)
		D.ArrivalApronStart = MainGear;
		for (int32 Index = Path.Num() - 1; Index >= 0; --Index)
		{
			if (Network.LinePart[Path[Index]] == Network.MainLinePart)
			{
				D.ArrivalApronStart = Network.Nodes[Path[Index]];
				break;
			}
		}

		double Length = 0.0;
		for (int32 Index = 1; Index < D.Arrival.Num(); ++Index)
		{
			Length += FVector::Dist2D(D.Arrival[Index - 1], D.Arrival[Index]);
		}
		if (Length > 3000000.0)
		{
			UE_LOG(LogATC, Warning, TEXT("%s %s -> %s: arrival of %.0f km is not a route, left out"), *Site.ICAO, *D.ArrivalRunway, *D.StandRef, Length / 100000.0);
			D.Arrival.Reset();
			return false;
		}
		UE_LOG(LogATC, Display, TEXT("%s %s -> %s: arrival, exit %.0f m past the threshold, %d points %.0f m"), *Site.ICAO, *D.ArrivalRunway, *D.StandRef,
			ExitAlong / 100.0, D.Arrival.Num(), Length / 100.0);
		return true;
	}

	/**
	 * Clearance stops before every runway on the route: crossings, and the holding point of the departure runway.
	 * An arrival starts on its landing runway: that one is skipped and every other runway is a crossing.
	 */
	void AddRunwayStops(const FSite& Site, const FDeparture& D, ATaxiRoute* Route, bool bArrival = false)
	{
		const USplineComponent* Spline = Route->Spline;
		const float Length = Spline->GetSplineLength();
		const float NoseOffset = (D.Type->WheelbaseM + 0.12f * D.Type->LengthM + 3.f) * ATCUnits::MetersToCm;

		// Where the route crosses a painted runway-holding position marking
		TMap<FIntPoint, TArray<FVector>> HoldGrid;
		for (const FVector& Point : Site.HoldMarkings)
		{
			HoldGrid.FindOrAdd(FIntPoint(FMath::FloorToInt(Point.X / 500.0), FMath::FloorToInt(Point.Y / 500.0))).Add(Point);
		}
		TArray<float> Bars;
		float LastHit = -1e9f;
		for (float Distance = 0.f; Distance < Length; Distance += 100.f)
		{
			const FVector P = Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
			const FIntPoint Cell(FMath::FloorToInt(P.X / 500.0), FMath::FloorToInt(P.Y / 500.0));
			bool bHit = false;
			for (int32 DX = -1; DX <= 1 && !bHit; ++DX)
			{
				for (int32 DY = -1; DY <= 1 && !bHit; ++DY)
				{
					if (const TArray<FVector>* Points = HoldGrid.Find(Cell + FIntPoint(DX, DY)))
					{
						for (const FVector& Point : *Points)
						{
							bHit |= FVector::DistSquared2D(Point, P) < 150.f * 150.f;
						}
					}
				}
			}
			if (bHit)
			{
				if (Distance - LastHit > 1000.f)
				{
					Bars.Add(Distance);
				}
				LastHit = Distance;
			}
		}

		// Where the route enters a runway
		struct FEntry { float Distance; int32 Runway; };
		TArray<FEntry> Entries;
		for (int32 Index = 0; Index < Site.Runways.Num(); ++Index)
		{
			if (bArrival && Index == D.ArrivalRunwayIndex)
			{
				continue;
			}
			const FMapRunway& Runway = Site.Runways[Index];
			bool bWasInside = false;
			for (float Distance = 0.f; Distance <= Length; Distance += 100.f)
			{
				double Along, Side;
				Runway.Locate(Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World), Along, Side);
				const bool bInside = Along > 0.0 && Along < Runway.Length() && Side < Runway.HalfWidthCm + 1000.0;
				if (bInside && !bWasInside)
				{
					Entries.Add({ Distance, Index });
				}
				bWasInside = bInside;
			}
		}
		Entries.Sort([](const FEntry& A, const FEntry& B) { return A.Distance < B.Distance; });

		for (const FEntry& Entry : Entries)
		{
			const FMapRunway& Runway = Site.Runways[Entry.Runway];
			// The last painted marking before the runway; without paint 90 m from the centerline
			float StopLine = -1.f;
			for (float Bar : Bars)
			{
				if (Bar < Entry.Distance && Bar > Entry.Distance - 25000.f)
				{
					StopLine = FMath::Max(StopLine, Bar);
				}
			}
			if (StopLine < 0.f)
			{
				for (float Distance = Entry.Distance; Distance > 0.f; Distance -= 100.f)
				{
					double Along, Side;
					Runway.Locate(Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World), Along, Side);
					if (Side >= 9000.0)
					{
						StopLine = Distance;
						break;
					}
				}
			}
			const bool bDeparture = !bArrival && Entry.Runway == D.RunwayIndex && Entry.Distance > Length - 50000.f;

			FTaxiStop Stop;
			Stop.Name = FName(bDeparture ? FString::Printf(TEXT("Holding point %s"), *D.Runway) : FString::Printf(TEXT("Runway crossing %s"), *Runway.Ref));
			Stop.Type = ETaxiStopType::HoldingPoint;
			Stop.bRequiresClearance = true;
			Stop.HoldTime = 0.f;
			Stop.Distance = FMath::Max(StopLine - NoseOffset, 0.f);
			Route->Stops.Add(Stop);

			FTaxiWaypoint Waypoint;
			Waypoint.Name = Stop.Name;
			Waypoint.Distance = FMath::Max(StopLine, 0.f);
			Route->Waypoints.Add(Waypoint);
			UE_LOG(LogATC, Display, TEXT("%s %s: %s, stop line at %.0f m (%s), main gear stops at %.0f m"), *Site.ICAO, *D.TaxiRouteTag.ToString(),
				*Stop.Name.ToString(), StopLine / 100.0, Bars.Num() > 0 ? TEXT("holding position marking") : TEXT("90 m rule"), Stop.Distance / 100.0);
		}
	}

	/** Puts a line of points into the spline of a route. */
	void SetRoutePoints(ATaxiRoute* Route, const TArray<FVector>& Points)
	{
		ATCTaxiShape::SetSplinePoints(Route->Spline, Points);
	}

	ATaxiRoute* SpawnRoute(UWorld* World, const FName& RouteTag, const TArray<FVector>& Points)
	{
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(Points[0], FRotator::ZeroRotator);
		Route->RouteTag = Tag(RouteTag);
		Route->bShowCenterline = false;   // the map has its own paint
		SetRoutePoints(Route, Points);
		Route->SetActorLabel(RouteTag.ToString().Replace(TEXT("."), TEXT("_")));
		Route->SetFolderPath(TEXT("ATC"));
		Route->Tags.Add(SetupTag);
		return Route;
	}

	/** The arrival route actor of D (rollout, exit, taxi in), 10 kt on the apron, stops before runway crossings. */
	ATaxiRoute* SpawnArrivalRoute(UWorld* World, const FSite& Site, FDeparture& D)
	{
		if (D.Arrival.Num() < 2 || D.ArrivalRouteTag.IsNone())
		{
			return nullptr;
		}
		ATaxiRoute* Route = SpawnRoute(World, D.ArrivalRouteTag, D.Arrival);
		FSpeedZone ArrivalApron;
		ArrivalApron.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, D.ArrivalApronStart);
		ArrivalApron.EndDistance = Route->GetLength();
		ArrivalApron.MaxSpeedKt = 10.f;
		Route->SpeedZones = { ArrivalApron };
		AddRunwayStops(Site, D, Route, true);
		Route->RerunConstructionScripts();
		return Route;
	}

	/**
	 * A wide-body gate's second arrival: over the early runway exit of the narrow-bodies, for the 787 (user 18-11-2026: of
	 * the wide-bodies only the 787 leaves 27 where the small ones do, the others take the far exit). Tag
	 * Route.EHAM.<gate>.Early.Arr<runway>; the traffic director gives it to types by their EarlyRunwayExitShare.
	 */
	void AddEarlyExit(UWorld* World, const FSite& Site, FDeparture& D)
	{
		FDeparture E = D;
		const FString Taxi = D.TaxiRouteTag.ToString();
		E.bEarlyExit = true;
		E.ArrivalRouteTag = FName(*(Taxi.Left(Taxi.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd)) + TEXT(".Early.Arr") + D.ArrivalRunway));
		E.Arrival.Reset();
		if (!D.ArrivalRunway.IsEmpty() && BuildArrival(Site, E))
		{
			D.EarlyExitRoute = SpawnArrivalRoute(World, Site, E);
		}
	}

	bool SpawnDeparture(UWorld* World, const FSite& Site, FDeparture& D)
	{
		UBlueprint* StandBlueprint = LoadObject<UBlueprint>(nullptr, TEXT("/ATCSim/Blueprints/BP_Stand.BP_Stand"));
		UClass* StandClass = StandBlueprint && StandBlueprint->GeneratedClass ? StandBlueprint->GeneratedClass.Get() : AStand::StaticClass();

		D.PushRoute = SpawnRoute(World, D.PushRouteTag, D.Push);
		D.PushRoute->bShowLights = false;
		D.TaxiRoute = SpawnRoute(World, D.TaxiRouteTag, D.Taxi);

		FSpeedZone Apron;
		Apron.StartDistance = 0.f;
		Apron.EndDistance = UAircraftMovementComponent::GetDistanceClosestTo(D.TaxiRoute->Spline, D.ApronEnd);
		Apron.MaxSpeedKt = 10.f;
		D.TaxiRoute->SpeedZones = { Apron };
		AddRunwayStops(Site, D, D.TaxiRoute);
		D.PushRoute->RerunConstructionScripts();
		D.TaxiRoute->RerunConstructionScripts();

		D.ArrivalRoute = SpawnArrivalRoute(World, Site, D);

		D.Stand = World->SpawnActor<AStand>(StandClass, D.Parking);
		D.Stand->StandTag = Tag(D.StandTag);
		FPushbackOption Option;
		Option.OptionTag = Tag(FName(FString(TEXT("Pushback.Face")) + D.Face));
		Option.Route = D.PushRoute;
		Option.Phraseology = FText::FromString(FString::Printf(TEXT("push back approved, face %s"), *D.Face.ToLower()));
		D.Stand->PushbackOptions = { Option };
		D.Stand->SetActorLabel(FString(TEXT("Stand_")) + D.StandRef);
		D.Stand->SetFolderPath(TEXT("ATC"));
		D.Stand->Tags.Add(SetupTag);
		return true;
	}

	void RemoveSetupActors(UWorld* World)
	{
		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(SetupTag))
			{
				Old.Add(*It);
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		if (Old.Num() > 0)
		{
			UE_LOG(LogATC, Display, TEXT("Removed %d actors of an earlier setup"), Old.Num());
		}
	}

	void PlotSite(const FSite& Site, const TArray<FDeparture>& Departures, const FString& Name)
	{
		FBox Box(ForceInit);
		for (const FDeparture& D : Departures)
		{
			for (const FVector& Point : D.Taxi)
			{
				Box += Point;
			}
		}
		if (!Box.IsValid)
		{
			return;
		}
		Box = Box.ExpandBy(FVector(30000.0, 30000.0, 0.0));
		ATCMapSurvey::FPlot Plot(FBox2D(FVector2D(Box.Min), FVector2D(Box.Max)), 2200);
		Plot.Grid(50000.f, FColor(45, 50, 60), true);
		if (Site.Network)
		{
			for (const FVector& Node : Site.Network->Nodes)
			{
				Plot.Point(Node, FColor(110, 95, 40), 0);
			}
		}
		for (const FMapRunway& Runway : Site.Runways)
		{
			Plot.Line(Runway.A, Runway.B, FColor(200, 200, 200), 3);
		}
		for (const FVector& Point : Site.HoldMarkings)
		{
			Plot.Point(Point, FColor(255, 120, 0), 0);
		}
		for (const FDeparture& D : Departures)
		{
			for (int32 Index = 1; Index < D.Taxi.Num(); ++Index)
			{
				Plot.Line(D.Taxi[Index - 1], D.Taxi[Index], FColor::Red, 3);
			}
			for (int32 Index = 1; Index < D.Push.Num(); ++Index)
			{
				Plot.Line(D.Push[Index - 1], D.Push[Index], FColor::Cyan, 3);
			}
			for (int32 Index = 1; Index < D.Arrival.Num(); ++Index)
			{
				Plot.Line(D.Arrival[Index - 1], D.Arrival[Index], FColor(60, 140, 255), 2);
			}
			Plot.Point(D.Parking.GetLocation(), FColor::Green, 6);
			Plot.Label(D.Parking.GetLocation(), D.StandRef, FColor::Green, 2);
			if (D.TaxiRoute)
			{
				for (const FTaxiStop& Stop : D.TaxiRoute->Stops)
				{
					Plot.Point(D.TaxiRoute->Spline->GetLocationAtDistanceAlongSpline(Stop.Distance, ESplineCoordinateSpace::World), FColor::Magenta, 7);
				}
			}
		}
		Plot.Save(Name);
	}

	// ---------------------------------------------------------------- OSM-based sites (no painted lines)

	void AddOsmHoldingAndAprons(FSite& Site)
	{
		for (const ATCOsm::FElement* Element : Site.Osm.WithTag(TEXT("aeroway"), TEXT("holding_position")))
		{
			if (!Element->bWay)
			{
				Site.HoldMarkings.Add(Site.Geo.ToMap(Element->Points[0]));
			}
		}
		for (const ATCOsm::FElement* Element : Site.Osm.WithTag(TEXT("aeroway"), TEXT("apron")))
		{
			if (Element->IsClosed())
			{
				TArray<FVector2D>& Outline = Site.Aprons.AddDefaulted_GetRef();
				for (const FVector2D& Point : Element->Points)
				{
					Outline.Add(FVector2D(Site.Geo.ToMap(Point)));
				}
			}
		}
	}

	void BuildOsmNetwork(FSite& Site, TFunctionRef<double(const FVector&)> GroundZ)
	{
		// Every metre along the taxiway, taxilane and stand lines; OSM lines share their crossing points, so they connect
		TArray<FVector> Points;
		for (const ATCOsm::FElement& Element : Site.Osm.Elements)
		{
			const FString Kind = Element.Tag(TEXT("aeroway"));
			if (!Element.bWay || Element.Tag(TEXT("area")) == TEXT("yes")
				|| (Kind != TEXT("taxiway") && Kind != TEXT("taxilane") && Kind != TEXT("parking_position")))
			{
				continue;
			}
			for (int32 Index = 1; Index < Element.Points.Num(); ++Index)
			{
				const FVector A = Site.Geo.ToMap(Element.Points[Index - 1]);
				const FVector B = Site.Geo.ToMap(Element.Points[Index]);
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(A, B) / 100.0));
				for (int32 Step = 0; Step <= Steps; ++Step)
				{
					FVector Point = FMath::Lerp(A, B, double(Step) / Steps);
					Point.Z = GroundZ(Point);
					Points.Add(Point);
				}
			}
		}
		Site.OwnedNetwork = MakeShared<ATCMapSurvey::FNetwork>();
		Site.OwnedNetwork->Build(Points, 75.f, 220.f);
		Site.Network = Site.OwnedNetwork.Get();
		UE_LOG(LogATC, Display, TEXT("%s: OSM network %d nodes from %d points"), *Site.ICAO, Site.Network->Nodes.Num(), Points.Num());
	}

	UAirportData* UpdateAirport(const FSite& Site, const FString& Name, const FString& MapPackage, const TArray<FTowerPosition>& Towers, float ElevationFt)
	{
		UAirportData* Airport = GetOrCreateAsset<UAirportData>(FString::Printf(TEXT("/Game/Airports/%s/Data"), *Site.ICAO), TEXT("DA_Airport_") + Site.ICAO);
		Airport->ICAO = FName(*Site.ICAO);
		Airport->DisplayName = FText::FromString(Name);
		Airport->Latitude = Site.Geo.Latitude;
		Airport->Longitude = Site.Geo.Longitude;
		Airport->MapOrigin = Site.Geo.Origin;
		Airport->NorthOffsetDeg = Site.Geo.NorthYawDeg;
		Airport->ElevationFt = ElevationFt;
		const FString MapName = FPackageName::GetLongPackageAssetName(MapPackage);
		Airport->Map = TSoftObjectPtr<UWorld>(FSoftObjectPath(MapPackage + TEXT(".") + MapName));
		Airport->TowerPositions = Towers;
		Airport->Runways.Reset();
		for (const FMapRunway& Runway : Site.Runways)
		{
			FRunwayInfo Info;
			Info.Designator = Runway.Ref;
			Info.LengthM = Runway.Length() / 100.0;
			Airport->Runways.Add(Info);
		}
		Airport->DefaultWeather = TSoftObjectPtr<UWeatherPresetData>(FSoftObjectPath(TEXT("/Game/Environment/Weather/DA_Weather_Clear.DA_Weather_Clear")));
		UEditorLoadingAndSavingUtils::SavePackages({ Airport->GetPackage() }, false);
		return Airport;
	}

	UScenarioData* MakeDepartureScenario(const FSite& Site, const FDeparture& D, const TCHAR* Callsign, const FGameplayTag& Tower, const FString& Title)
	{
		UBlueprint* AircraftBlueprint = LoadObject<UBlueprint>(nullptr, TEXT("/ATCSim/Blueprints/BP_Aircraft_Base.BP_Aircraft_Base"));
		UScenarioData* Scenario = GetOrCreateAsset<UScenarioData>(TEXT("/Game/Scenarios"), FString::Printf(TEXT("DA_Scenario_%s_Vertrek"), *Site.ICAO));
		Scenario->Title = FText::FromString(Title);
		Scenario->Airport = TSoftObjectPtr<UAirportData>(FSoftObjectPath(FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Airport_%s.DA_Airport_%s"), *Site.ICAO, *Site.ICAO, *Site.ICAO)));
		Scenario->TowerPosition = Tower;
		Scenario->StartTimeUTC = FDateTime(2026, 10, 13, 8, 0, 0);
		Scenario->Weather = TSoftObjectPtr<UWeatherPresetData>(FSoftObjectPath(TEXT("/Game/Environment/Weather/DA_Weather_Clear.DA_Weather_Clear")));
		FScenarioAircraft Aircraft;
		Aircraft.Callsign = Callsign;
		Aircraft.Type = D.Type;
		Aircraft.AircraftClass = TSoftClassPtr<AATCAircraft>(FSoftObjectPath(AircraftBlueprint ? AircraftBlueprint->GeneratedClass.Get() : AATCAircraft::StaticClass()));
		Aircraft.Stand = Tag(D.StandTag);
		Aircraft.TaxiRoute = Tag(D.TaxiRouteTag);
		Scenario->Aircraft = { Aircraft };
		Scenario->Events = { Event(5.f, Callsign, TEXT("Cmd.Pushback"), FString(TEXT("Pushback.Face")) + D.Face) };
		UEditorLoadingAndSavingUtils::SavePackages({ Scenario->GetPackage() }, false);
		return Scenario;
	}

	// ---------------------------------------------------------------- Schiphol

	/** Saves a copy of a map file once, before the first setup run changes it. */
	void BackupMapOnce(const FString& PackageName)
	{
		const FString MapFile = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_ATCSetup") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
			UE_LOG(LogATC, Display, TEXT("Map backup: %s"), *Backup);
		}
	}

	template<typename T>
	T* GetOrCreateAsset(const FString& Folder, const FString& Name)
	{
		const FString PackageName = Folder / Name;
		T* Asset = FPackageName::DoesPackageExist(PackageName) ? LoadObject<T>(nullptr, *(PackageName + TEXT(".") + Name)) : nullptr;
		if (!Asset)
		{
			Asset = NewObject<T>(CreatePackage(*PackageName), *Name, RF_Public | RF_Standalone | RF_Transactional);
			FAssetRegistryModule::AssetCreated(Asset);
		}
		Asset->Modify();
		Asset->MarkPackageDirty();
		return Asset;
	}

	FScenarioEvent Event(float Seconds, const TCHAR* Callsign, const TCHAR* Command, const FString& Parameter)
	{
		FScenarioEvent Result;
		Result.TimeOffsetSeconds = Seconds;
		Result.Callsign = Callsign;
		Result.Command = Tag(Command);
		if (!Parameter.IsEmpty())
		{
			Result.Parameter = Tag(FName(*Parameter));
		}
		return Result;
	}

	// ---------------------------------------------------------------- Schiphol traffic

	const FName TrafficTag(TEXT("ATCTraffic"));

	/**
	 * The Schiphol gates in the simulation: landings on the Buitenveldertbaan (27), departures from the Kaagbaan (24) and
	 * the Polderbaan (36L) (user 17-11-2026; a real Schiphol combination, e.g. "27 18R 24 18L" in Stcrt. 2024-4851); before
	 * that arrivals 36C/36R. No routes on runway 22 (user 24-11-2026).
	 * The pier decides the aircraft size the routes are built for: E, F and G are the wide-body piers. Checked with
	 * ATC.ProbeEHAMGates.
	 */
	struct FGatePlan
	{
		const TCHAR* Ref;
		const TCHAR* Departure;
		const TCHAR* Arrival;
		bool bWideBody;
	};

	const FGatePlan EHAMGates[] = {
		// G7 and G4 carry the morning scenario
		{ TEXT("G7"), TEXT("36L"), TEXT("27"), true },
		{ TEXT("G4"), TEXT("24"), TEXT("27"), false },
		// B and C: Schengen narrow-body piers, Kaagbaan departures
		{ TEXT("B15"), TEXT("24"), TEXT("27"), false }, { TEXT("B23"), TEXT("24"), TEXT("27"), false }, { TEXT("B31"), TEXT("24"), TEXT("27"), false },
		{ TEXT("C5"), TEXT("24"), TEXT("27"), false }, { TEXT("C9"), TEXT("24"), TEXT("27"), false }, { TEXT("C14"), TEXT("24"), TEXT("27"), false },
		// D: narrow-body low numbers, wide-body high numbers, Polderbaan departures
		{ TEXT("D2"), TEXT("36L"), TEXT("27"), false }, { TEXT("D12"), TEXT("36L"), TEXT("27"), false }, { TEXT("D16"), TEXT("36L"), TEXT("27"), false },
		{ TEXT("D7"), TEXT("36L"), TEXT("27"), true }, { TEXT("D43"), TEXT("36L"), TEXT("27"), true }, { TEXT("D53"), TEXT("36L"), TEXT("27"), true },
		// E, F, G: intercontinental wide-body piers
		{ TEXT("E2"), TEXT("36L"), TEXT("27"), true }, { TEXT("E6"), TEXT("36L"), TEXT("27"), true }, { TEXT("E18"), TEXT("36L"), TEXT("27"), true },
		{ TEXT("E22"), TEXT("36L"), TEXT("27"), true }, { TEXT("F3"), TEXT("36L"), TEXT("27"), true }, { TEXT("F7"), TEXT("36L"), TEXT("27"), true },
		{ TEXT("G2"), TEXT("36L"), TEXT("27"), true }, { TEXT("G6"), TEXT("36L"), TEXT("27"), true }, { TEXT("G9"), TEXT("36L"), TEXT("27"), true },
		// H: low-cost narrow-body pier, Kaagbaan departures
		{ TEXT("H1"), TEXT("24"), TEXT("27"), false }, { TEXT("H3"), TEXT("24"), TEXT("27"), false }, { TEXT("H6"), TEXT("24"), TEXT("27"), false },
	};

	ATaxiRoute* FindRouteInWorld(UWorld* World, const TCHAR* RouteTag)
	{
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			if (It->RouteTag == Tag(RouteTag))
			{
				return *It;
			}
		}
		return nullptr;
	}

	/**
	 * Spawn point on a route, BeforeHoldM before its holding point (the first stop that needs clearance), but never on
	 * the apron part. Traffic from here taxis to the holding point and queues there.
	 */
	AAircraftSpawnPoint* AddSpawnPoint(UWorld* World, UClass* Class, ATaxiRoute* Route, const TCHAR* SpawnTag, float BeforeHoldM, UTrafficMixData* Mix)
	{
		Route->Rebuild();
		float Hold = Route->GetLength();
		for (const FTaxiStop& Stop : Route->GetAllStops())
		{
			if (Stop.bRequiresClearance)
			{
				Hold = Stop.Distance;
				break;
			}
		}
		float ApronEnd = 0.f;
		for (const FSpeedZone& Zone : Route->SpeedZones)
		{
			ApronEnd = FMath::Max(ApronEnd, Zone.EndDistance);
		}
		const float Distance = FMath::Max(Hold - BeforeHoldM * ATCUnits::MetersToCm, ApronEnd + 10000.f);
		const FVector Location = Route->Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);

		AAircraftSpawnPoint* Point = World->SpawnActor<AAircraftSpawnPoint>(Class, Location, Route->GetDirectionAt(Distance).Rotation());
		Point->SpawnPointTag = Tag(SpawnTag);
		Point->Route = Route;
		Point->TrafficMix = Mix;
		Point->RerunConstructionScripts();
		Point->SetActorLabel(FString(SpawnTag).Replace(TEXT("."), TEXT("_")));
		Point->SetFolderPath(TEXT("ATC"));
		Point->Tags.Add(SetupTag);
		Point->Tags.Add(TrafficTag);
		UE_LOG(LogATC, Display, TEXT("%s: on %s at %.0f m, %.0f m before the holding point"), SpawnTag, *Route->RouteTag.ToString(),
			Point->StartDistanceM, (Hold - Distance) / 100.0);
		return Point;
	}

	/** A preset that looks from From at Target; pan relative to the camera mount, which faces MountYawDeg. */
	FCameraPreset AimAt(const FVector& From, const FVector& Target, const TCHAR* TagName, float FocalMm, float MountYawDeg = 0.f)
	{
		const FVector Delta = Target - From;
		FCameraPreset Preset;
		Preset.Tag = Tag(TagName);
		Preset.PanDeg = FRotator::NormalizeAxis(FMath::RadiansToDegrees(FMath::Atan2(Delta.Y, Delta.X)) - MountYawDeg);
		Preset.TiltDeg = FMath::RadiansToDegrees(FMath::Atan2(Delta.Z, FVector2D(Delta.X, Delta.Y).Size()));
		Preset.FocalLengthMm = FocalMm;
		return Preset;
	}

	/** A preset by its pan (from the mount), tilt and focal length. */
	FCameraPreset LookAlong(const TCHAR* TagName, float PanDeg, float TiltDeg, float FocalMm)
	{
		FCameraPreset Preset;
		Preset.Tag = Tag(TagName);
		Preset.PanDeg = PanDeg;
		Preset.TiltDeg = TiltDeg;
		Preset.FocalLengthMm = FocalMm;
		return Preset;
	}

	/** Top of the roof over a tower cab: the middle of the highest 1 m slice of the meshes there that is at least 6 m across. */
	FVector TowerRoof(UWorld* World, const FVector& CabCenter, double FloorZ)
	{
		TMap<int32, FBox2D> Slices;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			TInlineComponentArray<UStaticMeshComponent*> Components(*It);
			for (const UStaticMeshComponent* Component : Components)
			{
				const FMeshDescription* Description = Component->GetStaticMesh() ? Component->GetStaticMesh()->GetMeshDescription(0) : nullptr;
				const FBox Box = Component->Bounds.GetBox();
				if (!Description || !Component->IsVisible() || Box.Max.Z < FloorZ
					|| Box.ComputeSquaredDistanceToPoint(FVector(CabCenter.X, CabCenter.Y, FloorZ)) > FMath::Square(3000.0))
				{
					continue;
				}
				FStaticMeshConstAttributes Attributes(*Description);
				const TVertexAttributesConstRef<FVector3f> Positions = Attributes.GetVertexPositions();
				const FTransform Transform = Component->GetComponentTransform();
				for (const FVertexID Vertex : Description->Vertices().GetElementIDs())
				{
					const FVector Point = Transform.TransformPosition(FVector(Positions[Vertex]));
					if (Point.Z >= FloorZ && FVector::Dist2D(Point, CabCenter) < 3000.0)
					{
						Slices.FindOrAdd(FMath::FloorToInt(Point.Z / 100.0), FBox2D(ForceInit)) += FVector2D(Point);
					}
				}
			}
		}
		FVector Roof(CabCenter.X, CabCenter.Y, FloorZ + 500.0);
		for (const TPair<int32, FBox2D>& Slice : Slices)
		{
			// Antennas are thin, the roof is wide
			if (Slice.Value.GetSize().GetMax() >= 600.0 && (Slice.Key + 1) * 100.0 > Roof.Z)
			{
				Roof = FVector(Slice.Value.GetCenter(), (Slice.Key + 1) * 100.0);
			}
		}
		return Roof;
	}

	/** The airport boundary as a camera at From sees it: the farthest runway end plus 500 m. */
	float BoundaryDistanceM(const FSite& Site, const FVector& From)
	{
		double Farthest = 0.0;
		for (const FMapRunway& Runway : Site.Runways)
		{
			Farthest = FMath::Max3(Farthest, FVector::Dist2D(From, Runway.A), FVector::Dist2D(From, Runway.B));
		}
		return float(Farthest / 100.0 + 500.0);
	}

	/** Runway ends in the order the traffic uses them (south flow first): presets 1 to 9 of the tower camera. */
	const TCHAR* const EHAMThresholds[] = { TEXT("36L"), TEXT("24"), TEXT("36C"), TEXT("36R"), TEXT("18R"), TEXT("06"), TEXT("18C"), TEXT("18L"),
		TEXT("27"), TEXT("09"), TEXT("22"), TEXT("04") };

	/**
	 * Screens of the Tower Centrum model that show the cameras (ATC.TowerScreens lists them all). On the console in front of
	 * the controller the right display shows the way to the Polderbaan and the one beside it runway 27; the strips and the
	 * information display stay. The console on the right is the camera desk: its four screens go round the bays.
	 */
	const TCHAR* const EHAMCameraScreens[] = { TEXT("SketchUp_Model13/TWR_Rechts_Mat"), TEXT("SketchUp_Model13/TWR_Midden_Mat"), TEXT("SketchUp_Model15/CCIS_Mat"),
		TEXT("SketchUp_Model15/TWR_Midden_Mat"), TEXT("SketchUp_Model15/TWR_Rechts_Mat"), TEXT("SketchUp_Model15/EFSS_Mat") };

	/** A bay between two piers as a camera high over the terminal sees it: both rows of gates, the taxilane between them. */
	struct FBayView
	{
		const TCHAR* Ref;
		double XM, YM, ZM;
		float YawDeg, TiltDeg;
	};
	/** From west to east; the positions were picked on pictures (24-11-2026). */
	const FBayView EHAMBays[] = { { TEXT("GH"), -700.0, -185.0, 45.0, -62.f, -10.f }, { TEXT("FG"), -200.0, -372.0, 50.0, -90.f, -13.f },
		{ TEXT("EF"), 70.0, -325.0, 50.0, -74.f, -13.f }, { TEXT("DE"), 160.0, -205.0, 50.0, -22.f, -13.f },
		{ TEXT("CD"), 150.0, 20.0, 50.0, 15.f, -13.f }, { TEXT("BC"), 13.0, 131.0, 50.0, 58.f, -14.f } };
	/** The bays on the four screens of the camera desk at the start: the ones with the most traffic. */
	const TCHAR* const EHAMFirstBays[] = { TEXT("FG"), TEXT("DE"), TEXT("CD"), TEXT("BC") };

	bool MakeEHAMSite(UWorld* World, FSite& Site);

	/**
	 * The GMI cameras of Schiphol, on the screens of the Tower Centrum model. GMI-TWR is a dome camera on the tower roof
	 * that turns all the way round: first the whole way to the Polderbaan, then a preset for every runway threshold
	 * (Cam.EHAM.Threshold36L ...). GMI-27 on the head of pier E looks at runway 27, GMI-GH to GMI-BC each at a whole bay
	 * between two piers. The screens of the camera desk go round the bays (AMonitorDisplay::CycleCameras). Every camera
	 * draws as far as the airport boundary seen from it. ScreenKeys: which screens get the cameras, in order (empty =
	 * EHAMCameraScreens; when those are not in the map, the working screens nearest the eye).
	 */
	void AddEHAMCameras(UWorld* World, const FSite& Site, const TArray<FString>& ScreenKeys)
	{
		UClass* CameraClass = ATCExample::MakeBlueprint(AGMICamera::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_GMICamera"));
		UClass* MonitorClass = ATCExample::MakeBlueprint(AMonitorDisplay::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_MonitorDisplay"));
		ULensSetData* Lenses = ATCExample::MakeLensSet();
		const UAirportData* Airport = LoadObject<UAirportData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_Airport_EHAM.DA_Airport_EHAM"));
		const FTowerPosition* Tower = Airport ? Airport->FindTower(Tag(TEXT("Tower.EHAM.Centrum"))) : nullptr;
		if (!Tower)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.SetupGMI: Tower Centrum not found, no cameras"));
			return;
		}
		const FVector Eye = Tower->Transform.GetLocation() + FVector(0.f, 0.f, Tower->EyeHeightM * ATCUnits::MetersToCm);
		const float ViewYaw = Tower->Transform.Rotator().Yaw;

		auto Spawn = [&](const FVector& Location, const FString& Id, float MountYawDeg = 0.f)
		{
			AGMICamera* Camera = World->SpawnActor<AGMICamera>(CameraClass, Location, FRotator(0.f, MountYawDeg, 0.f));
			Camera->CameraId = FName(*Id);
			Camera->RenderTargetSize = FIntPoint(1280, 720);
			Camera->CaptureRateHz = 20.f;
			Camera->MaxViewDistanceM = BoundaryDistanceM(Site, Location);
			Camera->PTZ->LensSet = Lenses;
			Camera->SetActorLabel(Id.Replace(TEXT("-"), TEXT("_")));
			Camera->SetFolderPath(TEXT("ATC"));
			Camera->Tags.Add(SetupTag);
			Camera->Tags.Add(TrafficTag);
			return Camera;
		};

		// Tower cab: the tower position stands 3 m in front of the middle of the cab
		const FVector CabCenter = Tower->Transform.GetLocation() - FRotator(0.f, ViewYaw, 0.f).Vector() * 300.f;
		const FVector Roof = TowerRoof(World, CabCenter, Tower->Transform.GetLocation().Z);
		AGMICamera* Dome = Spawn(Roof + FVector(0.f, 0.f, 300.f), TEXT("GMI-TWR"));
		Dome->PTZ->PanLimitsDeg = FVector2D(-180.f, 180.f);
		// A little right of the 36L threshold and zoomed in on it: the whole taxi route to the Polderbaan (user 24-11-2026)
		Dome->PTZ->Presets.Add(LookAlong(TEXT("Cam.EHAM.Polderbaan"), -140.5f, -2.6f, 128.f));
		for (const TCHAR* Designator : EHAMThresholds)
		{
			FVector Start, Direction;
			int32 Runway = INDEX_NONE;
			if (FindTakeoff(Site, Designator, Start, Direction, Runway))
			{
				// 300 m past the threshold, about 600 m of it in the picture
				const FVector Target = Start + Direction * 30000.0 + FVector(0.f, 0.f, 200.f);
				const float FocalMm = FMath::Clamp(36.f * float(FVector::Dist(Dome->GetActorLocation(), Target)) / 60000.f, 24.f, 400.f);
				Dome->PTZ->Presets.Add(AimAt(Dome->GetActorLocation(), Target, *FString::Printf(TEXT("Cam.EHAM.Threshold%s"), Designator), FocalMm));
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.SetupGMI: GMI-TWR on the tower roof at Z=%.0f m with %d runway presets, draws %.0f m far"),
			Dome->GetActorLocation().Z / 100.0, Dome->PTZ->Presets.Num(), Dome->MaxViewDistanceM);

		// Runway 27 from the head of pier E: the landing from the final to the roll-out, the final close by, the exits
		AGMICamera* Runway27 = Spawn(FVector(45000.0, -74500.0, 4200.0), TEXT("GMI-27"), -26.f);
		Runway27->PTZ->Presets = { LookAlong(TEXT("Cam.EHAM.Runway27"), 3.5f, -1.2f, 72.f), LookAlong(TEXT("Cam.EHAM.Final27"), 10.f, -0.3f, 147.f),
			LookAlong(TEXT("Cam.EHAM.Exits27"), -69.f, -5.f, 24.f) };

		TArray<TObjectPtr<AGMICamera>> Bays;
		for (const FBayView& Bay : EHAMBays)
		{
			AGMICamera* Camera = Spawn(FVector(Bay.XM, Bay.YM, Bay.ZM) * 100.0, FString::Printf(TEXT("GMI-%s"), Bay.Ref), Bay.YawDeg);
			const FString Name = FString::Printf(TEXT("Cam.EHAM.Bay%s"), Bay.Ref);
			Camera->PTZ->Presets = { LookAlong(*Name, 0.f, Bay.TiltDeg, 24.f), LookAlong(*(Name + TEXT(".Left")), -20.f, Bay.TiltDeg + 5.f, 45.f),
				LookAlong(*(Name + TEXT(".Right")), 20.f, Bay.TiltDeg + 5.f, 45.f) };
			Bays.Add(Camera);
		}

		// Their screens in the tower model
		TArray<FString> Keys = ScreenKeys;
		if (Keys.Num() == 0)
		{
			for (const TCHAR* Key : EHAMCameraScreens)
			{
				Keys.Add(Key);
			}
		}
		TArray<ATCTowerScreens::FScreenFace> Faces = ATCTowerScreens::ScreensByKey(World, Eye, Keys);
		if (Faces.Num() == 0)
		{
			Faces = ATCTowerScreens::WorkingScreens(World, Eye, ViewYaw);
		}
		TArray<AGMICamera*> Shown = { Dome, Runway27 };
		for (const TCHAR* Ref : EHAMFirstBays)
		{
			Shown.Add(*Bays.FindByPredicate([Ref](const AGMICamera* Camera) { return Camera->CameraId == FName(*FString::Printf(TEXT("GMI-%s"), Ref)); }));
		}
		for (int32 Index = 0; Index < FMath::Min(Faces.Num(), Shown.Num()); ++Index)
		{
			AMonitorDisplay* Monitor = ATCTowerScreens::PlaceMonitor(World, MonitorClass, Faces[Index], Shown[Index], Index + 1);
			Monitor->Tags.Add(SetupTag);
			Monitor->Tags.Add(TrafficTag);
			if (Bays.Contains(Shown[Index]))
			{
				Monitor->CycleCameras = Bays;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.SetupGMI: screen %d (%s, %.0fx%.0f cm) shows %s%s"), Index + 1, *Faces[Index].Key(), Faces[Index].WidthCm,
				Faces[Index].HeightCm, *Shown[Index]->CameraId.ToString(), Monitor->CycleCameras.Num() > 0 ? TEXT(", goes round the bays") : TEXT(""));
		}
		if (Faces.Num() < Shown.Num())
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.SetupGMI: %d screens for %d pictures; the others only with ATC.Monitor <screen> <camera>"), Faces.Num(), Shown.Num());
		}
		UEditorLoadingAndSavingUtils::SavePackages({ CameraClass->GetOutermost(), MonitorClass->GetOutermost() }, false);
	}

	/**
	 * The radio log and the strip panel on the console that looks out at runway 27 (user 30-11-2026: "put the radio log on a
	 * screen in the tower, one that faces runway 27"; the strips within reach of a VR hand, on the desk). Of the screens of
	 * the Tower Centrum model that show no camera: the upright one whose viewer looks most towards the middle of 09/27 (5
	 * degrees count as much as a metre further from the eye), and the strip screen (EFSS, almost flat on the desk) of the
	 * same console. Both lie over the model's screen. Earlier radio logs and strip panels go. Does not save the map.
	 */
	bool PlaceEHAMTowerPanels(UWorld* World, const FSite& Site, bool bListOnly)
	{
		const UAirportData* Airport = LoadObject<UAirportData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_Airport_EHAM.DA_Airport_EHAM"));
		const FTowerPosition* Tower = Airport ? Airport->FindTower(Tag(TEXT("Tower.EHAM.Centrum"))) : nullptr;
		const FMapRunway* Runway = Site.Runways.FindByPredicate([](const FMapRunway& Candidate) { return Candidate.Ref.Contains(TEXT("27")); });
		if (!Tower || !Runway)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupTowerPanels: %s"), !Tower ? TEXT("no Tower.EHAM.Centrum in DA_Airport_EHAM") : TEXT("no runway 09/27 in the map"));
			return false;
		}
		const FVector Eye = Tower->Transform.GetLocation() + FVector(0.f, 0.f, Tower->EyeHeightM * ATCUnits::MetersToCm);
		const float Bearing = ((Runway->A + Runway->B) / 2.0 - Eye).Rotation().Yaw;
		TArray<FString> Cameras;
		for (const TCHAR* Key : EHAMCameraScreens)
		{
			Cameras.Add(Key);
		}
		const TArray<ATCTowerScreens::FScreenFace> Screens = ATCTowerScreens::FindScreens(World, Eye, 600.f);
		// The viewer of a screen looks into it, against its normal
		auto Score = [&](const ATCTowerScreens::FScreenFace& Face)
		{
			return FMath::Abs(FMath::FindDeltaAngleDegrees((-Face.Normal).Rotation().Yaw, Bearing)) + 5.0 * FVector::Dist(Face.Center, Eye) / 100.0;
		};
		auto Console = [](const ATCTowerScreens::FScreenFace& Face)
		{
			FString Left, Right;
			Face.Key().Split(TEXT("/"), &Left, &Right);
			return Left;
		};
		const ATCTowerScreens::FScreenFace* LogFace = nullptr;
		for (const ATCTowerScreens::FScreenFace& Face : Screens)
		{
			const bool bUpright = Face.Normal.Z < 0.88 && !Face.Key().Contains(TEXT("EFSS"));
			if (bUpright && Face.WidthCm >= 45.0 && !Cameras.Contains(Face.Key()) && (!LogFace || Score(Face) < Score(*LogFace)))
			{
				LogFace = &Face;
			}
		}
		// The strip screen of the same console when it has a free one, else the best other one
		const ATCTowerScreens::FScreenFace* StripFace = nullptr;
		for (const ATCTowerScreens::FScreenFace& Face : Screens)
		{
			if (!Face.Key().Contains(TEXT("EFSS")) || Cameras.Contains(Face.Key()))
			{
				continue;
			}
			const bool bSame = LogFace && Console(Face) == Console(*LogFace);
			const bool bBestSame = StripFace && LogFace && Console(*StripFace) == Console(*LogFace);
			if (!StripFace || (bSame && !bBestSame) || (bSame == bBestSame && Score(Face) < Score(*StripFace)))
			{
				StripFace = &Face;
			}
		}
		if (!LogFace || !StripFace)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupTowerPanels: no free %s screen around the eye"), !LogFace ? TEXT("upright") : TEXT("strip"));
			return false;
		}
		UE_LOG(LogATC, Display, TEXT("ATC.SetupTowerPanels: runway 27 lies at yaw %.0f from the eye (view yaw %.0f): radio log on %s (looks at %.0f, %.1f m), strips on %s (looks at %.0f, %.1f m)%s"),
			Bearing, Tower->Transform.Rotator().Yaw, *LogFace->Key(), (-LogFace->Normal).Rotation().Yaw, FVector::Dist(LogFace->Center, Eye) / 100.0,
			*StripFace->Key(), (-StripFace->Normal).Rotation().Yaw, FVector::Dist(StripFace->Center, Eye) / 100.0, bListOnly ? TEXT(" (list only)") : TEXT(""));
		if (bListOnly)
		{
			return true;
		}

		TArray<AActor*> Old;
		for (TActorIterator<ARadioLogDisplay> It(World); It; ++It)
		{
			Old.Add(*It);
		}
		for (TActorIterator<ATowerStripPanel> It(World); It; ++It)
		{
			Old.Add(*It);
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		// +X out of the screen, +Z up in the picture; just in front of the model's screen
		auto Place = [](AActor* Actor, const ATCTowerScreens::FScreenFace& Face, const TCHAR* Label)
		{
			Actor->SetActorLocationAndRotation(Face.Center + Face.Normal * 1.2, FRotationMatrix::MakeFromXZ(Face.Normal, Face.Up).Rotator());
			Actor->SetActorLabel(Label);
			Actor->SetFolderPath(TEXT("ATC"));
			Actor->Tags.Add(SetupTag);
			Actor->Tags.Add(TrafficTag);
		};
		UClass* RadioLogClass = ATCExample::MakeBlueprint(ARadioLogDisplay::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_RadioLogDisplay"));
		ARadioLogDisplay* Log = World->SpawnActor<ARadioLogDisplay>(RadioLogClass, FTransform::Identity);
		Log->WidthCm = LogFace->WidthCm;
		Place(Log, *LogFace, TEXT("TowerRadioLog"));
		Log->RerunConstructionScripts();
		ATowerStripPanel* Strips = World->SpawnActor<ATowerStripPanel>(ATowerStripPanel::StaticClass(), FTransform::Identity);
		Strips->WidthCm = StripFace->WidthCm;
		Strips->HeightCm = StripFace->HeightCm;
		Place(Strips, *StripFace, TEXT("TowerStripPanel"));
		Strips->RerunConstructionScripts();
		// Blueprints made here are new packages: without saving them the map would refer to classes that do not exist
		UEditorLoadingAndSavingUtils::SavePackages({ RadioLogClass->GetOutermost() }, false);
		return true;
	}

	/**
	 * ATC.SetupTowerPanels [list]: the radio log and the strip panel (stop an aircraft by touching its strip) on the console
	 * of the Tower Centrum model that looks out at runway 27. Saves the map, with a copy first in Saved/Backup_before_TowerPanels.
	 */
	void SetupTowerPanels(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		FSite Site;
		if (!World || World->GetOutermost()->GetName() != MapPackage || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupTowerPanels: open %s first"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		if (!bListOnly)
		{
			const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_TowerPanels") / FPaths::GetCleanFilename(MapFile);
			if (!FPaths::FileExists(Backup))
			{
				IFileManager::Get().Copy(*Backup, *MapFile);
			}
		}
		if (PlaceEHAMTowerPanels(World, Site, bListOnly) && !bListOnly)
		{
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
			UE_LOG(LogATC, Display, TEXT("ATC.SetupTowerPanels: done, map saved"));
		}
	}

	FAutoConsoleCommand SetupTowerPanelsCommand(TEXT("ATC.SetupTowerPanels"),
		TEXT("ATC.SetupTowerPanels [list]: radio log and strip panel on the tower console that looks out at runway 27; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&SetupTowerPanels));

	/** GMI cameras and tower screens, plus the radio log and the strips on the console of runway 27. */
	void AddEHAMCameras(UWorld* World)
	{
		FSite Site;
		if (MakeEHAMSite(World, Site))
		{
			AddEHAMCameras(World, Site, TArray<FString>());
			PlaceEHAMTowerPanels(World, Site, false);
		}
	}

	/**
	 * ATC.SetupGMI [screens]: the GMI cameras of Schiphol again, on the screens of the Tower Centrum model. A screen is
	 * "actor label/material" as ATC.TowerScreens lists it; without screens EHAMCameraScreens. Only cameras and their
	 * screens change; the map is saved, with a copy first in Saved/Backup_before_GMI.
	 */
	void SetupGMI(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupGMI: open %s first"), *MapPackage);
			return;
		}
		FSite Site;
		if (!MakeEHAMSite(World, Site))
		{
			return;
		}
		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_GMI") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
		}

		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->IsA<AGMICamera>() || It->IsA<AMonitorDisplay>())
			{
				Old.Add(*It);
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		AddEHAMCameras(World, Site, Args);
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.SetupGMI: %d old cameras and screens replaced, map saved"), Old.Num());
	}

	FAutoConsoleCommand SetupGMICommand(TEXT("ATC.SetupGMI"),
		TEXT("ATC.SetupGMI [actor/material ...]: GMI cameras of Schiphol (tower roof dome, runway 27, the bays) on the screens of Tower Centrum; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&SetupGMI));

	/**
	 * Plain Play as a live airport (bOn): the traffic directors start and the player stands in the airport's first tower.
	 * Off: plain Play keeps the map as it is and traffic only comes from a scenario. Adds the changed packages to Packages.
	 */
	int32 SetLivePlay(UWorld* World, bool bOn, TArray<UPackage*>& Packages)
	{
		int32 Count = 0;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It, ++Count)
		{
			It->Modify();
			It->bStartOnBeginPlay = bOn;
			if (UPackage* External = It->GetExternalPackage())
			{
				Packages.AddUnique(External);
			}
		}
		if (UAirportData* Airport = UAirportData::FindForWorld(World))
		{
			Airport->Modify();
			Airport->PlayTower = bOn && Airport->TowerPositions.Num() > 0 ? Airport->TowerPositions[0].Tag : FGameplayTag();
			Packages.AddUnique(Airport->GetPackage());
		}
		return Count;
	}

	/** Spawn points on both EHAM routes, the Schiphol traffic mix and the busy scenario. The map is saved. */
	bool AddEHAMTraffic(UWorld* World)
	{
		ATaxiRoute* To36L = FindRouteInWorld(World, TEXT("Route.EHAM.G7.Rwy36L"));
		ATaxiRoute* To24 = FindRouteInWorld(World, TEXT("Route.EHAM.G4.Rwy24"));
		if (!To36L || !To24)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupEHAMTraffic: routes not in the map; run ATC.SetupEHAM first"));
			return false;
		}
		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(TrafficTag))
			{
				Old.Add(*It);
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}

		// Traffic mix: only types with a model, so the spawned traffic fits the look of the map
		UTrafficMixData* Mix = GetOrCreateAsset<UTrafficMixData>(TEXT("/Game/Airports/EHAM/Data"), TEXT("DA_TrafficMix_EHAM"));
		ATCExample::FillEHAMTrafficMix(Mix);
		UBlueprint* AircraftBlueprint = LoadObject<UBlueprint>(nullptr, TEXT("/ATCSim/Blueprints/BP_Aircraft_Base.BP_Aircraft_Base"));
		Mix->AircraftClass = TSoftClassPtr<AATCAircraft>(FSoftObjectPath(AircraftBlueprint ? AircraftBlueprint->GeneratedClass.Get() : AATCAircraft::StaticClass()));

		UClass* PointClass = ATCExample::MakeBlueprint(AAircraftSpawnPoint::StaticClass(), TEXT("/ATCSim/Blueprints"), TEXT("BP_AircraftSpawnPoint"));
		AddSpawnPoint(World, PointClass, To36L, TEXT("Spawn.EHAM.Rwy36L"), 1800.f, Mix);
		AddSpawnPoint(World, PointClass, To24, TEXT("Spawn.EHAM.Rwy24"), 1000.f, Mix);

		// Traffic director: every stand of the setup with its departure route and (if built) arrival route
		ATrafficDirector* Director = World->SpawnActor<ATrafficDirector>(FVector(0.f, 0.f, 20000.f), FRotator::ZeroRotator);
		Director->TrafficMix = Mix;
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			const FString Ref = It->StandTag.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len());
			if (!It->StandTag.ToString().StartsWith(TEXT("Stand.EHAM.")) || It->PushbackOptions.Num() == 0)
			{
				continue;
			}
			FTrafficGate Gate;
			Gate.Stand = It->StandTag;
			Gate.PushbackOption = It->PushbackOptions[0].OptionTag;
			for (TActorIterator<ATaxiRoute> RouteIt(World); RouteIt; ++RouteIt)
			{
				const FString RouteTag = RouteIt->RouteTag.ToString();
				if (RouteTag.StartsWith(FString::Printf(TEXT("Route.EHAM.%s.Rwy"), *Ref)))
				{
					Gate.DepartureRoute = RouteIt->RouteTag;
				}
				else if (RouteTag.StartsWith(FString::Printf(TEXT("Route.EHAM.%s.Early.Arr"), *Ref)))
				{
					Gate.EarlyExitArrivalRoute = RouteIt->RouteTag;
				}
				else if (RouteTag.StartsWith(FString::Printf(TEXT("Route.EHAM.%s.Arr"), *Ref)))
				{
					Gate.ArrivalRoute = RouteIt->RouteTag;
				}
			}
			for (const FGatePlan& Plan : EHAMGates)
			{
				Gate.bWideBody |= Ref == Plan.Ref && Plan.bWideBody;
			}
			if (Gate.DepartureRoute.IsValid())
			{
				Director->Gates.Add(Gate);
			}
		}
		Director->SetActorLabel(TEXT("TrafficDirector_EHAM"));
		Director->SetFolderPath(TEXT("ATC"));
		Director->Tags.Add(SetupTag);
		Director->Tags.Add(TrafficTag);
		UE_LOG(LogATC, Display, TEXT("ATC.SetupEHAMTraffic: traffic director with %d gates"), Director->Gates.Num());
		AddEHAMCameras(World);

		// Plain Play stays the same: the spawn points only send traffic when a scenario asks for it
		UScenarioData* Base = LoadObject<UScenarioData>(nullptr, TEXT("/Game/Scenarios/DA_Scenario_EHAM_Ochtendpiek.DA_Scenario_EHAM_Ochtendpiek"));
		UScenarioData* Scenario = GetOrCreateAsset<UScenarioData>(TEXT("/Game/Scenarios"), TEXT("DA_Scenario_EHAM_Verkeer"));
		Scenario->Title = FText::FromString(TEXT("Schiphol druk: rijen voor de Polderbaan en de Kaagbaan"));
		Scenario->Airport = TSoftObjectPtr<UAirportData>(FSoftObjectPath(TEXT("/Game/Airports/EHAM/Data/DA_Airport_EHAM.DA_Airport_EHAM")));
		Scenario->TowerPosition = Tag(TEXT("Tower.EHAM.Centrum"));
		Scenario->StartTimeUTC = FDateTime(2026, 10, 13, 7, 10, 0);
		Scenario->Weather = TSoftObjectPtr<UWeatherPresetData>(FSoftObjectPath(TEXT("/Game/Environment/Weather/DA_Weather_Clear.DA_Weather_Clear")));
		Scenario->Aircraft = Base ? Base->Aircraft : TArray<FScenarioAircraft>();
		for (FScenarioAircraft& Entry : Scenario->Aircraft)
		{
			Entry.bRemoveAtRouteEnd = true;
		}
		Scenario->Events = Base ? Base->Events : TArray<FScenarioEvent>();
		auto Stream = [](float Seconds, const TCHAR* SpawnTag, int32 Count, float Interval)
		{
			FScenarioSpawn Spawn;
			Spawn.TimeOffsetSeconds = Seconds;
			Spawn.SpawnPoint = Tag(SpawnTag);
			Spawn.Count = Count;
			Spawn.IntervalSeconds = Interval;
			return Spawn;
		};
		Scenario->Spawns = { Stream(0.f, TEXT("Spawn.EHAM.Rwy36L"), 3, 75.f), Stream(15.f, TEXT("Spawn.EHAM.Rwy24"), 2, 90.f) };

		// A real day: the traffic director runs arrivals, turnarounds and departures, a colleague gives the clearances
		UScenarioData* Day = GetOrCreateAsset<UScenarioData>(TEXT("/Game/Scenarios"), TEXT("DA_Scenario_EHAM_Dag"));
		Day->Title = FText::FromString(TEXT("Schiphol, een gewone drukke dag: aankomsten, turnarounds en vertrekken"));
		Day->Airport = Scenario->Airport;
		Day->TowerPosition = Scenario->TowerPosition;
		Day->StartTimeUTC = FDateTime(2026, 10, 13, 7, 30, 0);
		Day->Weather = Scenario->Weather;
		Day->Aircraft.Reset();
		Day->Events.Reset();
		Day->Spawns.Reset();
		Day->bStartTrafficDirector = true;
		Day->bAutoClearances = true;

		// The same day, but every crossing and line-up clearance is the trainee's
		UScenarioData* Training = GetOrCreateAsset<UScenarioData>(TEXT("/Game/Scenarios"), TEXT("DA_Scenario_EHAM_DagZelf"));
		Training->Title = FText::FromString(TEXT("Schiphol drukke dag, alle klaringen zelf geven"));
		Training->Airport = Day->Airport;
		Training->TowerPosition = Day->TowerPosition;
		Training->StartTimeUTC = Day->StartTimeUTC;
		Training->Weather = Day->Weather;
		Training->Aircraft.Reset();
		Training->Events.Reset();
		Training->Spawns.Reset();
		Training->bStartTrafficDirector = true;
		Training->bAutoClearances = false;
		Training->ArrivalsPerHour = 24.f;

		TArray<UPackage*> Packages = { World->GetOutermost(), Mix->GetPackage(), Scenario->GetPackage(), PointClass->GetOutermost(),
			Day->GetPackage(), Training->GetPackage() };
		SetLivePlay(World, true, Packages);
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(TrafficTag))
			{
				if (UPackage* External = It->GetExternalPackage())
				{
					Packages.AddUnique(External);
				}
			}
		}
		UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		UE_LOG(LogATC, Display, TEXT("ATC.SetupEHAMTraffic: done (2 spawn points, %s, %s)"), *Mix->GetName(), *Scenario->GetName());
		return true;
	}

	/** ATC.SetupEHAMTraffic: spawn points, traffic mix and the busy scenario in the open EHAM map (the routes stay as they are). */
	void SetupEHAMTraffic(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupEHAMTraffic: open %s first"), *MapPackage);
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		AddEHAMTraffic(World);
	}

	FAutoConsoleCommand SetupEHAMTrafficCommand(TEXT("ATC.SetupEHAMTraffic"),
		TEXT("Add the spawn points (36L and 24 queues), the Schiphol traffic mix and the EHAM_Verkeer scenario to the open EHAM map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&SetupEHAMTraffic));

	/** ATC.TrafficOnPlay [0|1]: plain Play as a live airport, traffic and tower view (1), or the map as it is (0); saves map and airport. */
	void TrafficOnPlay(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		if (!World)
		{
			return;
		}
		const bool bOn = Args.Num() == 0 || Args[0] != TEXT("0");
		TArray<UPackage*> Packages = { World->GetOutermost() };
		const int32 Count = SetLivePlay(World, bOn, Packages);
		if (Count == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.TrafficOnPlay: %s has no traffic director (ATC.SetupEHAMTraffic adds one to EHAM)"), *World->GetOutermost()->GetName());
			return;
		}
		UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		UE_LOG(LogATC, Display, TEXT("ATC.TrafficOnPlay: %d traffic director(s) %s, tower on Play %s, saved"), Count,
			bOn ? TEXT("start on Play") : TEXT("wait for a scenario"), bOn ? TEXT("on") : TEXT("off"));
	}

	FAutoConsoleCommand TrafficOnPlayCommand(TEXT("ATC.TrafficOnPlay"),
		TEXT("ATC.TrafficOnPlay [0|1]: plain Play starts the map's traffic and puts you in the first tower, or keeps the map as it is"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&TrafficOnPlay));

	/** The Schiphol map as a site: OSM data, the painted lines, runways and hold markings (loads the whole map). */
	bool MakeEHAMSite(UWorld* World, FSite& Site)
	{
		// The EHAM map is made around the Schiphol Centre tower with +X east and +Y south (checked with ATC.GeoFit:
		// the OSM runways lie within 0.1 degree and 10 m of the runway paint)
		Site.ICAO = TEXT("EHAM");
		Site.Geo.Latitude = 52.3075170;
		Site.Geo.Longitude = 4.7624393;
		Site.Geo.NorthYawDeg = -90.f;
		if (!Site.Osm.Load(Site.ICAO))
		{
			return false;
		}
		Site.Network = &ATCMapSurvey::PaintNetwork(World);
		Site.Runways = MapRunways(Site.Geo, ATCOsm::Runways(Site.Osm), ATCMapSurvey::RunwayMarkingPoints(World));
		Site.HoldMarkings = ATCMapSurvey::HoldMarkingPoints(World);
		AddStandZones(Site, World);
		AddStraightGaps(Site);
		AddSideLines(Site);
		return true;
	}

	/** Gate with its tags: Stand.EHAM.<ref>, Route.EHAM.<ref>.Pushback / .Rwy<departure> / .Arr<arrival>. */
	FDeparture MakeGate(const FString& Ref, const FString& Departure, const FString& Arrival, UAircraftTypeData* Type)
	{
		FDeparture D;
		D.StandRef = Ref;
		D.Runway = Departure;
		D.Type = Type;
		D.StandTag = FName(*FString::Printf(TEXT("Stand.EHAM.%s"), *Ref));
		D.PushRouteTag = FName(*FString::Printf(TEXT("Route.EHAM.%s.Pushback"), *Ref));
		D.TaxiRouteTag = FName(*FString::Printf(TEXT("Route.EHAM.%s.Rwy%s"), *Ref, *Departure));
		D.ArrivalRunway = Arrival;
		if (!Arrival.IsEmpty())
		{
			D.ArrivalRouteTag = FName(*FString::Printf(TEXT("Route.EHAM.%s.Arr%s"), *Ref, *Arrival));
		}
		return D;
	}

	UAircraftTypeData* LoadType(const TCHAR* ICAO)
	{
		return LoadObject<UAircraftTypeData>(nullptr, *FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), ICAO, ICAO, ICAO));
	}

	/**
	 * ATC.ProbeEHAMGates <departure runways> <arrival runways> <ref>...: tries the departure and arrival routes of
	 * these stands without placing anything, logs which work and how long they are, and plots them (Saved/ATC/eham_probe.png).
	 * Example: ATC.ProbeEHAMGates 36L,24 36C,36R D7 E18 F5
	 */
	void ProbeEHAMGates(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		FSite Site;
		if (Args.Num() < 3 || !World || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ProbeEHAMGates <departure runways, comma separated> <arrival runways> <stand refs...> (EHAM map open)"));
			return;
		}
		TArray<FString> DepartureRunways, ArrivalRunways;
		Args[0].ParseIntoArray(DepartureRunways, TEXT(","));
		Args[1].ParseIntoArray(ArrivalRunways, TEXT(","));
		UAircraftTypeData* NarrowType = LoadType(TEXT("A320"));

		auto RouteLength = [](const TArray<FVector>& Points)
		{
			double Length = 0.0;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				Length += FVector::Dist2D(Points[Index - 1], Points[Index]);
			}
			return Length / 100.0;
		};
		TArray<FDeparture> Plotted;
		for (int32 Index = 2; Index < Args.Num(); ++Index)
		{
			FString Line = Args[Index] + TEXT(":");
			// A wide-body gate of the plan is tried with a 787 (its own exit), the others with an A320
			const bool bWideGate = Algo::FindByPredicate(EHAMGates, [&](const FGatePlan& Plan) { return Args[Index] == Plan.Ref && Plan.bWideBody; }) != nullptr;
			UAircraftTypeData* Type = bWideGate ? LoadType(TEXT("B789")) : NarrowType;
			FDeparture Best;
			double BestDeparture = 0.0, BestArrival = 0.0;
			for (const FString& Runway : DepartureRunways)
			{
				FDeparture D = MakeGate(Args[Index], Runway, FString(), Type);
				const bool bOk = BuildDeparture(Site, D);
				const double Length = bOk ? RouteLength(D.Taxi) : 0.0;
				Line += bOk ? FString::Printf(TEXT(" dep %s %.0f m"), *Runway, Length) : FString::Printf(TEXT(" dep %s FAIL"), *Runway);
				if (bOk && (BestDeparture == 0.0 || Length < BestDeparture))
				{
					BestDeparture = Length;
					Best = D;
				}
			}
			for (const FString& Runway : ArrivalRunways)
			{
				FDeparture D = MakeGate(Args[Index], DepartureRunways[0], Runway, Type);
				const bool bOk = BuildArrival(Site, D);
				const double Length = bOk ? RouteLength(D.Arrival) : 0.0;
				Line += bOk ? FString::Printf(TEXT(" | arr %s %.0f m"), *Runway, Length) : FString::Printf(TEXT(" | arr %s FAIL"), *Runway);
				if (bOk && (BestArrival == 0.0 || Length < BestArrival))
				{
					BestArrival = Length;
					Best.Arrival = D.Arrival;
				}
			}
			UE_LOG(LogATC, Display, TEXT("ATC.ProbeEHAMGates %s"), *Line);
			if (BestDeparture > 0.0)
			{
				Plotted.Add(Best);
			}
		}
		PlotSite(Site, Plotted, TEXT("eham_probe"));
		UE_LOG(LogATC, Display, TEXT("ATC.ProbeEHAMGates: done"));
	}

	FAutoConsoleCommand ProbeEHAMGatesCommand(TEXT("ATC.ProbeEHAMGates"),
		TEXT("ATC.ProbeEHAMGates <departure runways> <arrival runways> <stand refs...>: try routes for stands without placing anything"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ProbeEHAMGates));

	/**
	 * ATC.CheckRoutes: which taxi routes of the open EHAM map leave the pavement. A point counts as paved on the painted
	 * lines, an OSM apron, a runway, or within half the width (plus a 7.5 m shoulder) of an OSM taxiway or taxilane.
	 * Logs every stretch of 20 m or more off the pavement and plots the routes (Saved/ATC/route_check.png, off = red).
	 * Also stores on every arrival route how much runway lies behind its start and where landings touch down (AimingPoint);
	 * saves the map.
	 */
	void CheckRoutes(const TArray<FString>& Args);

	/**
	 * Where the aiming point markings of a runway end lie (cm from that end, landing towards the other end): the two big
	 * white blocks either side of the centre line, 45-60 m long, the most white paint of any 50 m stretch 100 m to 1.2 km
	 * in, 5 to 21 m beside the centre line (threshold bars, numbers, centre line and edge lines fall outside that; touchdown
	 * zone bars are much thinner). 0 = none found. User 17-11-2026: "all aircraft land around the white blocks".
	 */
	double AimingPoint(const TArray<FVector>& White, const FMapRunway& Runway, bool bFromA)
	{
		const FVector End = bFromA ? Runway.A : Runway.B;
		const FVector2D Along = FVector2D(bFromA ? Runway.B - Runway.A : Runway.A - Runway.B).GetSafeNormal();
		const FVector2D Side(-Along.Y, Along.X);
		TArray<int32> Bins;   // 10 m each
		Bins.SetNumZeroed(120);
		for (const FVector& Point : White)
		{
			const FVector2D Delta(Point - End);
			const double Down = Delta | Along;
			const double Beside = FMath::Abs(Delta | Side);
			if (Down >= 10000.0 && Down < 120000.0 && Beside > 500.0 && Beside < 2100.0)
			{
				++Bins[FMath::FloorToInt(Down / 1000.0)];
			}
		}
		int32 Best = INDEX_NONE, BestCount = 0;
		for (int32 First = 0; First + 5 <= Bins.Num(); ++First)
		{
			const int32 Count = Bins[First] + Bins[First + 1] + Bins[First + 2] + Bins[First + 3] + Bins[First + 4];
			if (Count > BestCount)
			{
				BestCount = Count;
				Best = First;
			}
		}
		return Best == INDEX_NONE ? 0.0 : Best * 1000.0 + 2500.0;
	}

	void CheckRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		FSite Site;
		if (!World)
		{
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		if (!MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.CheckRoutes: open the EHAM map first"));
			return;
		}
		AddOsmHoldingAndAprons(Site);

		struct FSegment
		{
			FVector A;
			FVector B;
			double Reach = 0.0;
		};
		TArray<FSegment> Taxiways;
		for (const ATCOsm::FElement& Element : Site.Osm.Elements)
		{
			const FString Kind = Element.Tag(TEXT("aeroway"));
			if (!Element.bWay || (Kind != TEXT("taxiway") && Kind != TEXT("taxilane")))
			{
				continue;
			}
			const FString WidthTag = Element.Tag(TEXT("width"));
			const double Width = WidthTag.IsEmpty() ? (Kind == TEXT("taxilane") ? 15.0 : 23.0) : FCString::Atod(*WidthTag);
			for (int32 Index = 1; Index < Element.Points.Num(); ++Index)
			{
				FSegment Segment;
				Segment.A = Site.Geo.ToMap(Element.Points[Index - 1]);
				Segment.B = Site.Geo.ToMap(Element.Points[Index]);
				Segment.A.Z = Segment.B.Z = 0.0;
				Segment.Reach = (Width * 0.5 + 7.5) * 100.0;
				Taxiways.Add(Segment);
			}
		}
		const ATCMapSurvey::FNetwork& Paint = *Site.Network;
		auto IsPaved = [&](const FVector& Point)
		{
			if (Paint.Nearest(Point, 800.f) != INDEX_NONE)
			{
				return true;
			}
			const FVector Flat(Point.X, Point.Y, 0.0);
			for (const TArray<FVector2D>& Apron : Site.Aprons)
			{
				if (IsInside(Apron, FVector2D(Flat)))
				{
					return true;
				}
			}
			for (const FMapRunway& Runway : Site.Runways)
			{
				double Along = 0.0, Side = 0.0;
				Runway.Locate(Point, Along, Side);
				if (Along > -3000.0 && Along < Runway.Length() + 3000.0 && Side < Runway.HalfWidthCm + 750.0)
				{
					return true;
				}
			}
			for (const FSegment& Segment : Taxiways)
			{
				if (FMath::PointDistToSegment(Flat, Segment.A, Segment.B) < Segment.Reach)
				{
					return true;
				}
			}
			return false;
		};

		FBox2D Area(ForceInit);
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			for (float D = 0.f; D <= It->GetLength(); D += 5000.f)
			{
				Area += FVector2D(It->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World));
			}
		}
		Area = Area.ExpandBy(20000.0);
		ATCMapSurvey::FPlot Plot(Area, 2400);
		for (const TArray<FVector2D>& Apron : Site.Aprons)
		{
			for (int32 Index = 1; Index < Apron.Num(); ++Index)
			{
				Plot.Line(FVector(Apron[Index - 1], 0.0), FVector(Apron[Index], 0.0), FColor(70, 70, 100), 1);
			}
		}
		for (const FSegment& Segment : Taxiways)
		{
			Plot.Line(Segment.A, Segment.B, FColor(80, 80, 80), 1);
		}
		for (const FMapRunway& Runway : Site.Runways)
		{
			Plot.Line(Runway.A, Runway.B, FColor(160, 160, 160), 3);
		}

		int32 OffRoutes = 0, Arrivals = 0;
		TArray<UPackage*> Packages = { World->GetOutermost() };
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			ATaxiRoute* Route = *It;
			const float Length = Route->GetLength();
			TArray<FString> Stretches;
			float OffStart = -1.f, Total = 0.f;
			FVector Worst = FVector::ZeroVector;
			for (float D = 0.f; D <= Length + 1.f; D += 500.f)
			{
				const FVector Point = Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(D, Length), ESplineCoordinateSpace::World);
				const bool bPaved = IsPaved(Point);
				Plot.Point(Point, bPaved ? FColor(70, 190, 90) : FColor(255, 40, 40), bPaved ? 0 : 2);
				if (!bPaved && OffStart < 0.f)
				{
					OffStart = D;
					Worst = Point;
				}
				if ((bPaved || D + 500.f > Length) && OffStart >= 0.f)
				{
					if (D - OffStart >= 2000.f)
					{
						Stretches.Add(FString::Printf(TEXT("%.0f-%.0f m"), OffStart / 100.f, D / 100.f));
						Total += D - OffStart;
					}
					OffStart = -1.f;
				}
			}
			if (Stretches.Num() > 0)
			{
				++OffRoutes;
				Plot.Label(Worst, Route->RouteTag.ToString().RightChop(11), FColor(255, 120, 120), 1);
				UE_LOG(LogATC, Display, TEXT("ATC.CheckRoutes: OFF %s %.0f m of %.0f m: %s"), *Route->RouteTag.ToString(), Total / 100.f, Length / 100.f,
					*FString::Join(Stretches, TEXT(", ")));
			}

			// An arrival route starts on its landing runway: the runway behind the start is where landings touch down
			// A departure route ends lined up on its runway: the runway centre line, for the takeoff roll and climb-out
			if (Route->RouteTag.ToString().Contains(TEXT(".Rwy")) && Length > 7000.f)
			{
				const FVector End = Route->GetLocationAt(Length);
				const FVector EndDirection = (End - Route->GetLocationAt(Length - 5000.f)).GetSafeNormal2D();
				for (const FMapRunway& Runway : Site.Runways)
				{
					double Along = 0.0, Side = 0.0;
					Runway.Locate(End, Along, Side);
					if (Side < Runway.HalfWidthCm && Along > 0.0 && Along < Runway.Length() && FMath::Abs(FVector::DotProduct(EndDirection, Runway.Along())) > 0.98)
					{
						Route->Modify();
						Route->TakeoffDirection = FVector::DotProduct(EndDirection, Runway.Along()) > 0.0 ? Runway.Along() : -Runway.Along();
						Route->TakeoffLinePoint = FVector(Runway.A.X, Runway.A.Y, End.Z) + Runway.Along() * Along;
						if (UPackage* External = Route->GetExternalPackage())
						{
							Packages.AddUnique(External);
						}
						break;
					}
				}
			}
			if (Route->RouteTag.ToString().Contains(TEXT(".Arr")))
			{
				// The direction from two points: the spline tangent at its very first point can be zero
				const FVector Start = Route->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
				const FVector Direction = (Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(2000.f, Length), ESplineCoordinateSpace::World) - Start).GetSafeNormal2D();
				for (const FMapRunway& Runway : Site.Runways)
				{
					double Along = 0.0, Side = 0.0;
					Runway.Locate(Start, Along, Side);
					if (Side < Runway.HalfWidthCm && Along > 0.0 && Along < Runway.Length()
						&& FMath::Abs(FVector::DotProduct(Direction, Runway.Along())) > 0.95)
					{
						Route->Modify();
						const bool bFromA = FVector::DotProduct(Direction, Runway.Along()) > 0.0;
						Route->RunwayBeforeStartCm = bFromA ? Along : Runway.Length() - Along;
						Route->TouchdownFromEndCm = AimingPoint(ATCMapSurvey::RunwayMarkingPoints(World), Runway, bFromA);
						if (UPackage* External = Route->GetExternalPackage())
						{
							Packages.AddUnique(External);
						}
						UE_LOG(LogATC, Display, TEXT("ATC.CheckRoutes: %s starts %.0f m down runway %s, touchdown on the aiming point %.0f m from the end"),
							*Route->RouteTag.ToString(), Route->RunwayBeforeStartCm / 100.f, *Runway.Ref, Route->TouchdownFromEndCm / 100.f);
						++Arrivals;
						break;
					}
				}
				// And it ends nose-in on its stand, along the lead-in line, not across the stand (the direction of the last
				// two metres: the tangent at the end point is zero)
				FString Ref = Route->RouteTag.ToString().RightChop(FString(TEXT("Route.EHAM.")).Len());
				Ref.Split(TEXT("."), &Ref, nullptr);
				const FVector EndDirection = (Route->GetLocationAt(Length) - Route->GetLocationAt(Length - 200.f)).GetSafeNormal2D();
				for (TActorIterator<AStand> StandIt(World); StandIt; ++StandIt)
				{
					const double Off = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(double(EndDirection
						| StandIt->GetActorForwardVector().GetSafeNormal2D()), -1.0, 1.0)));
					if (StandIt->StandTag.ToString() == TEXT("Stand.EHAM.") + Ref && Off > 20.0)
					{
						UE_LOG(LogATC, Warning, TEXT("ATC.CheckRoutes: %s ends %.0f degrees off the direction of its stand"), *Route->RouteTag.ToString(), Off);
					}
				}
			}
		}
		Plot.Save(TEXT("route_check"));
		UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		UE_LOG(LogATC, Display, TEXT("ATC.CheckRoutes: %d routes leave the pavement, %d arrival routes got their runway, map saved"), OffRoutes, Arrivals);
	}

	FAutoConsoleCommand CheckRoutesCommand(TEXT("ATC.CheckRoutes"),
		TEXT("Find taxi routes of the open EHAM map that leave the pavement (log and Saved/ATC/route_check.png); stores the runway behind arrival routes"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&CheckRoutes));

	/**
	 * ATC.AimingPoints: where the aiming point markings (the big white blocks) of every runway end of the open EHAM map lie,
	 * from its threshold, as a line for ATrafficDirector::TouchdownFromEndM (user 09-12-2026: touch down on the blocks).
	 */
	void AimingPoints(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		FSite Site;
		if (!World)
		{
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		if (!MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AimingPoints: open the EHAM map first"));
			return;
		}
		const TArray<FVector>& White = ATCMapSurvey::RunwayMarkingPoints(World);
		FString All;
		for (const FMapRunway& Runway : Site.Runways)
		{
			TArray<FString> Ends;
			Runway.Ref.ParseIntoArray(Ends, TEXT("/"));
			for (const bool bFromA : { true, false })
			{
				// Which end this is by the landing heading (A is the first OSM point, not always the first name): 0 north, 90 east
				const FVector Landing = bFromA ? Runway.B - Runway.A : Runway.A - Runway.B;
				const double Heading = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Landing.X, -Landing.Y)) + 360.0, 360.0);
				FString End = TEXT("?");
				double BestOff = 1e9;
				for (const FString& Name : Ends)
				{
					const double Off = FMath::Abs(FMath::Fmod(Heading - FCString::Atoi(*Name.Left(2)) * 10.0 + 540.0, 360.0) - 180.0);
					if (Off < BestOff)
					{
						BestOff = Off;
						End = Name;
					}
				}
				const double Aim = AimingPoint(White, Runway, bFromA);
				UE_LOG(LogATC, Display, TEXT("ATC.AimingPoints: %s (%s from its %s end) aiming point %.0f m from the threshold, runway %.0f m"), *End, *Runway.Ref,
					bFromA ? TEXT("A") : TEXT("B"), Aim / 100.0, Runway.Length() / 100.0);
				All += FString::Printf(TEXT("{ TEXT(\"%s\"), %.0f.f }, "), *End, Aim / 100.0);
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.AimingPoints: %s"), *All);
	}

	FAutoConsoleCommand AimingPointsCommand(TEXT("ATC.AimingPoints"),
		TEXT("ATC.AimingPoints: where the aiming point markings of every runway end of the open EHAM map lie (log)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AimingPoints));

	void AddStandZones(FSite& Site, UWorld* World)
	{
		struct FSegment
		{
			FVector A;
			FVector B;
		};
		TArray<FSegment> Taxi;
		for (const ATCOsm::FElement& Element : Site.Osm.Elements)
		{
			const FString Kind = Element.Tag(TEXT("aeroway"));
			for (int32 Index = 1; Element.bWay && (Kind == TEXT("taxiway") || Kind == TEXT("taxilane")) && Index < Element.Points.Num(); ++Index)
			{
				Taxi.Add({ Site.Geo.ToMap(Element.Points[Index - 1]) * FVector(1, 1, 0), Site.Geo.ToMap(Element.Points[Index]) * FVector(1, 1, 0) });
			}
		}
		auto ToTaxi = [&Taxi](const FVector& Point)
		{
			double Best = 1e9;
			for (const FSegment& Segment : Taxi)
			{
				Best = FMath::Min(Best, double(FMath::PointDistToSegment(Point, Segment.A, Segment.B)));
			}
			return Best;
		};
		TArray<FStandZone>& Zones = Site.Stands;
		Zones.Reset();
		for (const ATCOsm::FElement* Element : Site.Osm.WithTag(TEXT("aeroway"), TEXT("parking_position")))
		{
			FStandZone Zone;
			Zone.Ref = Element->Tag(TEXT("ref"));
			if (Element->bWay && Element->Points.Num() >= 2)
			{
				const FVector A = Site.Geo.ToMap(Element->Points[0]) * FVector(1, 1, 0);
				const FVector B = Site.Geo.ToMap(Element->Points.Last()) * FVector(1, 1, 0);
				const bool bNoseIsA = ToTaxi(A) > ToTaxi(B);
				Zone.Nose = bNoseIsA ? A : B;
				Zone.Back = FMath::Lerp(Zone.Nose, bNoseIsA ? B : A, 0.65);
				// A short lead-in (a small stand right beside its taxilane): the taxilane itself must stay outside. Up to
				// 10 m: the map's painted line lies a few metres beside the OSM line
				Zone.ReachCm = FMath::Clamp(FVector::Dist2D(A, B) * 0.25, 300.0, 1000.0);
			}
			else
			{
				Zone.Nose = Zone.Back = Site.Geo.ToMap(Element->Center()) * FVector(1, 1, 0);
				Zone.ReachCm = 1000.f;
			}
			Zones.Add(Zone);
		}
		if (World)
		{
			for (TActorIterator<AStand> It(World); It; ++It)
			{
				FStandZone Zone;
				Zone.Ref = It->StandTag.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len());
				const FTransform Parking = It->GetParkingTransform();
				const FVector At = Parking.GetLocation() * FVector(1, 1, 0);
				const FVector Forward = Parking.GetUnitAxis(EAxis::X).GetSafeNormal2D();
				Zone.Nose = At + Forward * 2000.0;
				Zone.Back = At - Forward * 1500.0;
				Zones.Add(Zone);
			}
		}
		for (FStandZone& Zone : Zones)
		{
			TArray<int32> Near;
			if (Site.Network)
			{
				Site.Network->Query((Zone.Nose + Zone.Back) * 0.5, FVector::Dist2D(Zone.Nose, Zone.Back) * 0.5 + Zone.ReachCm, Near);
			}
			for (const int32 Node : Near)
			{
				if (Zone.Contains(Site.Network->Nodes[Node]))
				{
					Zone.Nodes.Add(Node);
				}
			}
		}
	}

	/** The OSM taxiway, taxilane and stand centrelines as points every metre, in cells of 5 m. */
	FIntPoint OsmCell(const FVector2D& Point)
	{
		return FIntPoint(FMath::FloorToInt(Point.X / 500.0), FMath::FloorToInt(Point.Y / 500.0));
	}

	TMap<FIntPoint, TArray<FVector2D>> OsmCentrelinePoints(const FSite& Site, bool bWithStands = true)
	{
		TMap<FIntPoint, TArray<FVector2D>> Grid;
		for (const ATCOsm::FElement& Element : Site.Osm.Elements)
		{
			const FString Kind = Element.Tag(TEXT("aeroway"));
			if (!Element.bWay || Element.Tag(TEXT("area")) == TEXT("yes")
				|| (Kind != TEXT("taxiway") && Kind != TEXT("taxilane") && (!bWithStands || Kind != TEXT("parking_position"))))
			{
				continue;
			}
			for (int32 Index = 1; Index < Element.Points.Num(); ++Index)
			{
				const FVector2D A(Site.Geo.ToMap(Element.Points[Index - 1]));
				const FVector2D B(Site.Geo.ToMap(Element.Points[Index]));
				const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector2D::Distance(A, B) / 100.0));
				for (int32 Step = 0; Step <= Steps; ++Step)
				{
					const FVector2D Point = FMath::Lerp(A, B, double(Step) / Steps);
					Grid.FindOrAdd(OsmCell(Point)).Add(Point);
				}
			}
		}
		return Grid;
	}

	/**
	 * Straight on over junctions where the paint stops (user's screenshot 17-11-2026: "where there is no yellow line you
	 * still go straight, only in these places"): a gap is bridged only when the straight line over it follows a real
	 * taxiway, every 5 m within 6 m of an OSM taxiway or taxilane centreline, so never over grass or diagonally.
	 */
	void AddStraightGaps(FSite& Site)
	{
		const TMap<FIntPoint, TArray<FVector2D>> Grid = OsmCentrelinePoints(Site, false);
		auto NearOsm = [&Grid](const FVector2D& Point)
		{
			const FIntPoint Cell = OsmCell(Point);
			for (int32 DX = -2; DX <= 2; ++DX)
			{
				for (int32 DY = -2; DY <= 2; ++DY)
				{
					const TArray<FVector2D>* Points = Grid.Find(Cell + FIntPoint(DX, DY));
					for (int32 Index = 0; Points && Index < Points->Num(); ++Index)
					{
						if (FVector2D::DistSquared((*Points)[Index], Point) < 600.0 * 600.0)
						{
							return true;
						}
					}
				}
			}
			return false;
		};
		ATCMapSurvey::FNetwork& Network = const_cast<ATCMapSurvey::FNetwork&>(*Site.Network);
		Network.AddStraightGaps(9000.f, [&NearOsm](const FVector& A, const FVector& B)
		{
			const int32 Steps = FMath::Max(1, FMath::CeilToInt(FVector::Dist2D(A, B) / 500.0));
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				if (!NearOsm(FVector2D(FMath::Lerp(A, B, double(Step) / Steps))))
				{
					return false;
				}
			}
			return true;
		});
	}

	void AddSideLines(FSite& Site)
	{
		const ATCMapSurvey::FNetwork& Network = *Site.Network;
		const TMap<FIntPoint, TArray<FVector2D>> Grid = OsmCentrelinePoints(Site);
		auto CellOf = [](const FVector2D& Point) { return OsmCell(Point); };

		// How far every painted node lies from the nearest OSM centreline (25 m and more: away from every taxiway)
		const float Far = 2500.f;
		TArray<float> ToOsm;
		ToOsm.Init(Far, Network.Nodes.Num());
		for (int32 Node = 0; Node < Network.Nodes.Num(); ++Node)
		{
			const FVector2D Point(Network.Nodes[Node]);
			const FIntPoint Cell = CellOf(Point);
			double Best = double(Far) * Far;
			for (int32 DX = -5; DX <= 5; ++DX)
			{
				for (int32 DY = -5; DY <= 5; ++DY)
				{
					if (const TArray<FVector2D>* Points = Grid.Find(Cell + FIntPoint(DX, DY)))
					{
						for (const FVector2D& Other : *Points)
						{
							Best = FMath::Min(Best, FVector2D::DistSquared(Point, Other));
						}
					}
				}
			}
			ToOsm[Node] = FMath::Sqrt(Best);
		}

		// Beside a line that runs the same way 4 to 25 m away and lies at least 3 m nearer its OSM centreline: an edge line
		Site.SideCost.Init(1.f, Network.Nodes.Num());
		int32 Edges = 0, Away = 0;
		for (int32 Node = 0; Node < Network.Nodes.Num(); ++Node)
		{
			if (ToOsm[Node] >= Far)
			{
				Site.SideCost[Node] = 10.f;
				++Away;
				continue;
			}
			const FVector2D Along = Network.LineDirection(Node);
			const FVector2D Side(-Along.Y, Along.X);
			TArray<int32> Near;
			Network.Query(Network.Nodes[Node], 2500.f, Near);
			for (const int32 Other : Near)
			{
				const FVector2D Delta = FVector2D(Network.Nodes[Other]) - FVector2D(Network.Nodes[Node]);
				if (FMath::Abs(Delta | Along) < 150.0 && FMath::Abs(Delta | Side) > 400.0 && ToOsm[Other] + 300.f < ToOsm[Node]
					&& FMath::Abs(Network.LineDirection(Other) | Along) > 0.94)
				{
					Site.SideCost[Node] = 30.f;
					++Edges;
					break;
				}
			}
		}
		UE_LOG(LogATC, Display, TEXT("%s: %d painted nodes: %d on lines beside a centreline (edge lines), %d away from every taxiway, the rest centreline"),
			*Site.ICAO, Network.Nodes.Num(), Edges, Away);
	}

	TArray<float> StandCosts(const FSite& Site, const FString& OwnRef, const FVector& OwnSpot, float Factor)
	{
		// Centrelines first: a taxiway edge line or a loose mark only where nothing else leads there
		TArray<float> Cost = Site.SideCost;
		if (Cost.Num() == 0)
		{
			Cost.Init(1.f, Site.Network ? Site.Network->Nodes.Num() : 0);
		}
		const FVector Spot(OwnSpot.X, OwnSpot.Y, 0.0);
		for (const FStandZone& Zone : Site.Stands)
		{
			if (Zone.Ref == OwnRef || FMath::PointDistToSegment(Spot, Zone.Nose, Zone.Back) < 2500.f)
			{
				continue;
			}
			for (const int32 Node : Zone.Nodes)
			{
				Cost[Node] = FMath::Max(Cost[Node], Factor);
			}
		}
		return Cost;
	}

	/** The parking places a route runs through that are not its own (its stand's zone, or any zone within 25 m of that stand). */
	TMap<int32, float> StandCuts(const TArray<FStandZone>& Zones, const ATaxiRoute* Route, const FString& OwnRef, const FVector* OwnStand, TArray<FVector>* OutPoints = nullptr)
	{
		TArray<int32> Foreign;
		for (int32 Index = 0; Index < Zones.Num(); ++Index)
		{
			const FStandZone& Zone = Zones[Index];
			if (Zone.Ref != OwnRef && !(OwnStand && FMath::PointDistToSegment(*OwnStand, Zone.Nose, Zone.Back) < 2500.f))
			{
				Foreign.Add(Index);
			}
		}
		TMap<int32, float> Cuts;
		const float Length = Route->GetLength();
		for (float D = 0.f; D <= Length; D += 200.f)
		{
			const FVector Point = Route->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
			bool bCut = false;
			for (const int32 Index : Foreign)
			{
				const FStandZone& Zone = Zones[Index];
				if (FMath::Abs(Point.X - Zone.Nose.X) < 12000.0 && FMath::Abs(Point.Y - Zone.Nose.Y) < 12000.0 && Zone.Contains(Point))
				{
					Cuts.FindOrAdd(Index) += 2.f;
					bCut = true;
				}
			}
			if (bCut && OutPoints)
			{
				OutPoints->Add(Point);
			}
		}
		return Cuts;
	}

	/**
	 * ATC.CheckStands: which taxi routes of the open EHAM map run through a parking place that is not their own (the
	 * lead-in line of another stand, where its aircraft stands). Logs them and plots the worst areas from above with the
	 * map's painted lines (Saved/ATC/stand_cuts_<n>.png: paint brown, parking places yellow, routes green, cuts red).
	 */
	void CheckStands(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		FSite Site;
		if (!World)
		{
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		if (!MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.CheckStands: open the EHAM map first"));
			return;
		}
		const TArray<FStandZone>& Zones = Site.Stands;
		TMap<FString, FVector> StandAt;
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			StandAt.Add(It->StandTag.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len()), It->GetParkingTransform().GetLocation() * FVector(1, 1, 0));
		}

		int32 Routes = 0, CutRoutes = 0, SideRoutes = 0, TightRoutes = 0, OffRunway = 0;
		float CutMetres = 0.f, SideMetres = 0.f;
		TArray<float> TightestRadius;

		// The painted runway centreline against the runway line the routes use: the signed sideways offset of the white
		// centreline dashes (within 6 m of the line, away from the ends), every 250 m
		const TArray<FVector>& WhitePaint = ATCMapSurvey::RunwayMarkingPoints(World);
		for (const FMapRunway& Runway : Site.Runways)
		{
			FString Offsets;
			const FVector2D Along2D(Runway.Along());
			const FVector2D Across(-Along2D.Y, Along2D.X);
			for (double Station = 25000.0; Station < Runway.Length() - 25000.0; Station += 25000.0)
			{
				TArray<double> Sides;
				for (const FVector& Point : WhitePaint)
				{
					const FVector2D Delta = FVector2D(Point - Runway.A);
					const double Along = Delta | Along2D;
					const double Side = Delta | Across;
					if (FMath::Abs(Along - Station) < 5000.0 && FMath::Abs(Side) < 600.0)
					{
						Sides.Add(Side);
					}
				}
				if (Sides.Num() >= 5)
				{
					Sides.Sort();
					Offsets += FString::Printf(TEXT(" %.0f:%+.1f"), Station / 100.0, Sides[Sides.Num() / 2] / 100.0);
				}
			}
			UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: RUNWAY %s %.0f m, painted centreline beside the runway line (station m: offset m):%s"), *Runway.Ref,
				Runway.Length() / 100.0, *Offsets);
		}
		// How far a route's part on a runway lies beside the runway line: a departure's last 60 m, an arrival's first 300 m
		auto RunwayOffset = [&Site](const FVector& Point)
		{
			double Best = TNumericLimits<double>::Max();
			for (const FMapRunway& Runway : Site.Runways)
			{
				double Along = 0.0, Side = 0.0;
				Runway.Locate(Point, Along, Side);
				if (Along > -10000.0 && Along < Runway.Length() + 10000.0)
				{
					Best = FMath::Min(Best, Side);
				}
			}
			return Best;
		};
		TSet<int32> CutZones;
		TArray<FVector> CutPoints, SidePoints;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			FString Ref = It->RouteTag.ToString().RightChop(FString(TEXT("Route.EHAM.")).Len());
			Ref.Split(TEXT("."), &Ref, nullptr);
			++Routes;
			// Beside the centreline: on a taxiway edge line or a loose mark (within 1.5 m of such a painted line)
			float Beside = 0.f;
			FVector FirstSide = FVector::ZeroVector;
			for (float D = 0.f; D <= It->GetLength(); D += 200.f)
			{
				const FVector Point = It->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
				// Not on the runway itself: on its centreline the lead-off lines start within a metre of it
				if (RunwayOffset(Point) > 2250.0 && Site.IsSideLine(Site.Network->Nearest(Point, 150.f)))
				{
					FirstSide = Beside == 0.f ? Point : FirstSide;
					Beside += 2.f;
					SidePoints.Add(Point);
				}
			}
			if (Beside >= 20.f)
			{
				++SideRoutes;
				SideMetres += Beside;
				UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: SIDE %s follows a line beside the centreline for %.0f m, from X=%.0f Y=%.0f m"), *It->RouteTag.ToString(), Beside,
					FirstSide.X / 100.0, FirstSide.Y / 100.0);
			}
			// On the runway: lined up exactly on the centre line?
			{
				const FString Tag = It->RouteTag.ToString();
				const bool bDeparture = Tag.Contains(TEXT(".Rwy"));
				const bool bArrival = Tag.Contains(TEXT(".Arr"));
				if (bDeparture || bArrival)
				{
					const float Length = It->GetLength();
					double Worst = 0.0;
					for (float D = bDeparture ? FMath::Max(Length - 6000.f, 0.f) : 0.f; D <= (bDeparture ? Length : FMath::Min(30000.f, Length)); D += 200.f)
					{
						Worst = FMath::Max(Worst, RunwayOffset(It->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World)));
					}
					if (Worst > 50.0)
					{
						++OffRunway;
						UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: LINEUP %s lies up to %.2f m beside the runway centre line on its runway part"), *Tag, Worst / 100.0);
					}
				}
			}
			// Bends: the tightest radius (turn over 3 m chords), away from the first and last 10 m. A taxiing airliner
			// steers no tighter than about 20 m; a tug turns the main gear of a pushback down to about 6 m
			{
				const bool bPush = It->RouteTag.ToString().Contains(TEXT(".Pushback"));
				const float Length = It->GetLength();
				float Tightest = BIG_NUMBER, TightestAt = 0.f;
				for (float D = 1300.f; D <= Length - 1300.f; D += 100.f)
				{
					const FVector A = It->Spline->GetLocationAtDistanceAlongSpline(D - 300.f, ESplineCoordinateSpace::World);
					const FVector B = It->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
					const FVector C = It->Spline->GetLocationAtDistanceAlongSpline(D + 300.f, ESplineCoordinateSpace::World);
					const float Turn = FMath::Acos(FMath::Clamp(FVector::DotProduct((B - A).GetSafeNormal2D(), (C - B).GetSafeNormal2D()), -1.f, 1.f));
					const float Radius = Turn > 1e-4f ? 300.f / Turn : BIG_NUMBER;
					if (Radius < Tightest)
					{
						Tightest = Radius;
						TightestAt = D;
					}
				}
				TightestRadius.Add(Tightest);
				if (Tightest < (bPush ? 550.f : 1800.f))
				{
					++TightRoutes;
					const FVector At = It->Spline->GetLocationAtDistanceAlongSpline(TightestAt, ESplineCoordinateSpace::World);
					UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: BEND %s turns with a %.0f m radius at %.0f m (X=%.0f Y=%.0f m)"), *It->RouteTag.ToString(),
						Tightest / 100.f, TightestAt / 100.f, At.X / 100.0, At.Y / 100.0);
				}
			}
			const TMap<int32, float> Cuts = StandCuts(Zones, *It, Ref, StandAt.Find(Ref), &CutPoints);
			if (Cuts.Num() == 0)
			{
				continue;
			}
			++CutRoutes;
			FString Text;
			for (const TPair<int32, float>& Cut : Cuts)
			{
				Text += FString::Printf(TEXT(" %s (%.0f m)"), Zones[Cut.Key].Ref.IsEmpty() ? TEXT("?") : *Zones[Cut.Key].Ref, Cut.Value);
				CutZones.Add(Cut.Key);
				CutMetres += Cut.Value;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: CUT %s%s through%s"), *It->RouteTag.ToString(), It->ActorHasTag(TEXT("ATCParallel")) ? TEXT(" (parallel lane)") : TEXT(""), *Text);
		}

		// The areas with the most cuts and side lines, 600 m squares at 3 pixels a metre
		TMap<FIntPoint, int32> Cells;
		for (const TArray<FVector>* Points : { &CutPoints, &SidePoints })
		{
			for (const FVector& Point : *Points)
			{
				++Cells.FindOrAdd(FIntPoint(FMath::FloorToInt(Point.X / 60000.0), FMath::FloorToInt(Point.Y / 60000.0)));
			}
		}
		Cells.ValueSort([](int32 A, int32 B) { return A > B; });
		// "ATC.CheckStands at <x m> <y m> <half m>": one picture of that square instead, with the routes' names
		const bool bZoom = Args.Num() >= 4 && Args[0] == TEXT("at");
		if (bZoom)
		{
			Cells.Reset();
			Cells.Add(FIntPoint(0, 0), 0);
		}
		int32 Tile = 0;
		for (const TPair<FIntPoint, int32>& Cell : Cells)
		{
			if (++Tile > (Args.Num() > 0 && !bZoom ? FCString::Atoi(*Args[0]) : 6))
			{
				break;
			}
			FBox2D Area(FVector2D(Cell.Key.X * 60000.0 - 3000.0, Cell.Key.Y * 60000.0 - 3000.0), FVector2D((Cell.Key.X + 1) * 60000.0 + 3000.0, (Cell.Key.Y + 1) * 60000.0 + 3000.0));
			if (bZoom)
			{
				const FVector2D Center(FCString::Atod(*Args[1]) * 100.0, FCString::Atod(*Args[2]) * 100.0);
				const double Half = FCString::Atod(*Args[3]) * 100.0;
				Area = FBox2D(Center - FVector2D(Half, Half), Center + FVector2D(Half, Half));
			}
			ATCMapSurvey::FPlot Plot(Area, 1980);
			Plot.Grid(bZoom ? 2000.f : 10000.f, FColor(40, 44, 52), true);
			// The map's painted lines: centrelines brown (loose ones, stand lead-ins, purple), lines beside a centreline
			// (taxiway edges) dark red, paint away from every taxiway grey
			for (int32 Index = 0; Index < Site.Network->Nodes.Num(); ++Index)
			{
				const FVector& Node = Site.Network->Nodes[Index];
				if (Area.IsInside(FVector2D(Node)))
				{
					const float Side = Site.SideCost.IsValidIndex(Index) ? Site.SideCost[Index] : 1.f;
					Plot.Point(Node, Side > 20.f ? FColor(150, 40, 40) : Side > 1.f ? FColor(90, 90, 100)
						: Site.Network->LinePart[Index] == Site.Network->MainLinePart ? FColor(170, 140, 50) : FColor(190, 90, 160), bZoom ? 1 : 0);
				}
			}
			for (const FStandZone& Zone : Zones)
			{
				if (Area.IsInside(FVector2D(Zone.Nose)))
				{
					Plot.Line(Zone.Nose, Zone.Back, FColor(235, 215, 60), 3);
					Plot.Label(Zone.Nose, Zone.Ref, FColor(235, 215, 60), 1);
				}
			}
			for (TActorIterator<ATaxiRoute> It(World); It; ++It)
			{
				const FString Name = It->RouteTag.ToString();
				// "ATC.CheckStands at x y half <text>": only the routes with that text in their name
				if (bZoom && Args.Num() > 4 && !Name.Contains(Args[4]))
				{
					continue;
				}
				const FColor Color = Name.Contains(TEXT(".Pushback")) ? FColor(60, 200, 220) : Name.Contains(TEXT(".Arr")) ? FColor(80, 130, 255) : FColor(70, 200, 90);
				FVector Last = It->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World);
				if (bZoom && Area.IsInside(FVector2D(Last)))
				{
					Plot.Label(Last, Name.RightChop(11), Color, 1);
				}
				for (float D = 300.f; D <= It->GetLength(); D += 300.f)
				{
					const FVector Point = It->Spline->GetLocationAtDistanceAlongSpline(D, ESplineCoordinateSpace::World);
					if (Area.IsInside(FVector2D(Point)) || Area.IsInside(FVector2D(Last)))
					{
						Plot.Line(Last, Point, Color, 1);
					}
					Last = Point;
				}
			}
			for (const FVector& Point : SidePoints)
			{
				if (Area.IsInside(FVector2D(Point)))
				{
					Plot.Point(Point, FColor(255, 150, 30), 2);
				}
			}
			for (const FVector& Point : CutPoints)
			{
				if (Area.IsInside(FVector2D(Point)))
				{
					Plot.Point(Point, FColor(255, 40, 40), 2);
				}
			}
			if (bZoom)
			{
				Plot.Save(FString::Printf(TEXT("stand_zoom_%s_%s%s"), *Args[1], *Args[2], Args.Num() > 4 ? *(TEXT("_") + Args[4]) : TEXT("")));
				break;
			}
			Plot.Save(FString::Printf(TEXT("stand_cuts_%d"), Tile));
			UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: stand_cuts_%d.png around X=%.0f Y=%.0f m (%d cut points)"), Tile, (Cell.Key.X + 0.5) * 600.0, (Cell.Key.Y + 0.5) * 600.0, Cell.Value);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: %d routes lie more than 0.5 m beside the runway centre line on their runway part"), OffRunway);
		TightestRadius.Sort();
		UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: %d routes bend tighter than 18 m (pushback 5.5 m); tightest radius per route: min %.0f m, median %.0f m"),
			TightRoutes, TightestRadius.Num() ? TightestRadius[0] / 100.f : 0.f, TightestRadius.Num() ? TightestRadius[TightestRadius.Num() / 2] / 100.f : 0.f);
		UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: %d routes follow a line beside the centreline for 20 m or more, %.0f m in all"), SideRoutes, SideMetres);
		UE_LOG(LogATC, Display, TEXT("ATC.CheckStands: %d of %d routes run through %d parking places that are not their own, %.0f m in all (%d parking places known)"),
			CutRoutes, Routes, CutZones.Num(), CutMetres, Zones.Num());
	}

	FAutoConsoleCommand CheckStandsCommand(TEXT("ATC.CheckStands"),
		TEXT("ATC.CheckStands [pictures 6]: taxi routes of the open EHAM map that run through another stand's parking place (log and Saved/ATC/stand_cuts_<n>.png)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&CheckStands));

	const FName ParallelTag(TEXT("ATCParallel"));

	/**
	 * ATC.AddParallelRoutes: every departure and arrival route of the open EHAM map gets, where Schiphol has one, the same
	 * trip over the parallel taxiway as its Alternative: A* over the painted lines that stays off the middle of the route.
	 * Kept when it runs 30-150 m beside the route for at least 250 m, is at most 25 % longer and enters no runway the route
	 * does not enter. Same stops (crossings, holding point), apron speed zone and runway data as its route. Running it
	 * again replaces them; saves the map (copy first in Saved/Backup_before_ParallelRoutes) and plots Saved/ATC/parallel_routes.png.
	 */
	void AddParallelRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		FSite Site;
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddParallelRoutes: open %s first"), *MapPackage);
			return;
		}
		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_ParallelRoutes") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
		}
		ATCMapSurvey::LoadWholeWorld(World);
		if (!MakeEHAMSite(World, Site))
		{
			return;
		}
		const ATCMapSurvey::FNetwork& Network = *Site.Network;

		// An earlier run: its routes go, the routes they belonged to forget them
		TArray<AActor*> Old;
		TArray<ATaxiRoute*> Routes;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			if (It->Tags.Contains(ParallelTag))
			{
				Old.Add(*It);
			}
			else if (It->RouteTag.ToString().Contains(TEXT(".Rwy")) || It->RouteTag.ToString().Contains(TEXT(".Arr")))
			{
				// "ATC.AddParallelRoutes Arr36C Rwy36L": only routes with one of these in their tag (16-11-2026: lanes
				// only where 36C arrivals meet 36L departures head-on north of the terminal; elsewhere fewer splines)
				bool bWanted = Args.Num() == 0;
				for (const FString& Part : Args)
				{
					bWanted |= It->RouteTag.ToString().Contains(TEXT(".") + Part);
				}
				if (bWanted)
				{
					Routes.Add(*It);
				}
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		Routes.Sort([](const ATaxiRoute& A, const ATaxiRoute& B) { return A.RouteTag.ToString() < B.RouteTag.ToString(); });

		auto PointsOf = [](const ATaxiRoute* Route)
		{
			TArray<FVector> Points;
			for (float Distance = 0.f; Distance <= Route->GetLength(); Distance += 100.f)
			{
				Points.Add(Route->Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World));
			}
			return Points;
		};
		auto LengthOf = [](const TArray<FVector>& Points)
		{
			double Length = 0.0;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				Length += FVector::Dist2D(Points[Index - 1], Points[Index]);
			}
			return Length;
		};
		// Runways a line enters (a bit wider than the paved runway, like the crossing stops)
		auto RunwaysOf = [&Site](const TArray<FVector>& Points)
		{
			TSet<int32> Entered;
			for (int32 Index = 0; Index < Site.Runways.Num(); ++Index)
			{
				for (const FVector& Point : Points)
				{
					double Along, Side;
					Site.Runways[Index].Locate(Point, Along, Side);
					if (Along > 0.0 && Along < Site.Runways[Index].Length() && Side < Site.Runways[Index].HalfWidthCm + 1000.0)
					{
						Entered.Add(Index);
						break;
					}
				}
			}
			return Entered;
		};

		UAircraftTypeData* WideBody = LoadType(TEXT("B789"));
		UAircraftTypeData* NarrowBody = LoadType(TEXT("A320"));
		// A gate of a parked model (ATC.AddParkedGates) is built for the model's type
		TMap<FString, UAircraftTypeData*> ParkedTypes;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			for (const FTrafficGate& Gate : It->Gates)
			{
				const FString Ref = Gate.Stand.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len());
				if (!Gate.ParkedType.IsNull() && !Algo::FindByPredicate(EHAMGates, [&Ref](const FGatePlan& Plan) { return Ref == Plan.Ref; }))
				{
					ParkedTypes.Add(Ref, Gate.ParkedType.LoadSynchronous());
				}
			}
		}
		TArray<TPair<TArray<FVector>, TArray<FVector>>> Plotted;
		int32 Added = 0;
		for (ATaxiRoute* Route : Routes)
		{
			const FString Tag = Route->RouteTag.ToString();
			const TArray<FVector> Original = PointsOf(Route);

			// The part over the painted lines: from the first to the last point on them. Before it lies the runway of an
			// arrival, after it the line-up of a departure or the last metres onto a stand; those stay as they are
			int32 FirstOn = INDEX_NONE, LastOn = INDEX_NONE;
			// A departure joins its own route again before the last 150 m: its turn onto the runway and the lineup straight
			// stay as they are (a lead-on line ends beside the centreline, 2.5 m off, 16-11-2026)
			const int32 LastAllowed = Tag.Contains(TEXT(".Rwy")) ? Original.Num() - 151 : Original.Num() - 1;
			// An arrival leaves its own route only once it is off the runway: lead-off lines start on the runway centreline,
			// so the 27 lanes took another way from the very start, 17 m beside the centreline (17-11-2026)
			int32 FirstAllowed = 0;
			if (Tag.Contains(TEXT(".Arr")))
			{
				auto OnRunway = [&Site](const FVector& Point)
				{
					for (const FMapRunway& Runway : Site.Runways)
					{
						if (FMath::PointDistToSegment(FVector(Point.X, Point.Y, 0.0), FVector(Runway.A.X, Runway.A.Y, 0.0), FVector(Runway.B.X, Runway.B.Y, 0.0)) < Runway.HalfWidthCm + 500.0)
						{
							return true;
						}
					}
					return false;
				};
				while (FirstAllowed < Original.Num() - 1 && OnRunway(Original[FirstAllowed]))
				{
					++FirstAllowed;
				}
			}
			const bool bArrivalLane = Tag.Contains(TEXT(".Arr"));
			for (int32 Index = FirstAllowed; Index <= LastAllowed; ++Index)
			{
				const int32 Near = Network.Nearest(Original[Index], 150.f);
				if (Near != INDEX_NONE)
				{
					// An arrival's lane starts on the taxiway lines, not on loose paint like the stop bar off the Oostbaan end
					// (the lane got the S-bend there that its route had lost, 17-11-2026)
					if (FirstOn == INDEX_NONE && bArrivalLane && Network.LinePart[Near] != Network.MainLinePart)
					{
						continue;
					}
					FirstOn = FirstOn == INDEX_NONE ? Index : FirstOn;
					LastOn = Index;
				}
			}
			if (FirstOn == INDEX_NONE || LastOn - FirstOn < 300)
			{
				continue;   // points every metre: shorter than 300 m on the lines
			}
			const int32 Start = Network.Nearest(Original[FirstOn], 150.f);
			const int32 Goal = Network.Nearest(Original[LastOn], 150.f);

			// Apron and stand lines are for the route's own start and end only (no short cuts between stands); the
			// route's middle, 150 m from where it starts and ends, costs double: where a parallel taxiway runs close
			// by, that one is cheaper, elsewhere the route stays as it is
			FString OwnRef = Tag.RightChop(FString(TEXT("Route.EHAM.")).Len());
			OwnRef.Split(TEXT("."), &OwnRef, nullptr);
			FVector OwnSpot(1e9, 1e9, 0.0);
			for (TActorIterator<AStand> StandIt(World); StandIt; ++StandIt)
			{
				if (StandIt->StandTag.ToString() == TEXT("Stand.EHAM.") + OwnRef)
				{
					OwnSpot = StandIt->GetParkingTransform().GetLocation();
				}
			}
			const TArray<float> StandCost = StandCosts(Site, OwnRef, OwnSpot);
			TArray<float> Cost;
			Cost.Init(1.f, Network.Nodes.Num());
			for (int32 Node = 0; Node < Network.Nodes.Num(); ++Node)
			{
				Cost[Node] = Network.LinePart[Node] == Network.MainLinePart ? 1.f : 10.f;
			}
			for (int32 Index = 0; Index < Original.Num(); Index += 5)
			{
				TArray<int32> Near;
				Network.Query(Original[Index], 3000.f, Near);
				for (int32 Node : Near)
				{
					Cost[Node] = 1.f;
				}
			}
			for (int32 Index = FirstOn + 150; Index < LastOn - 150; Index += 5)
			{
				TArray<int32> Near;
				Network.Query(Original[Index], 1500.f, Near);
				for (int32 Node : Near)
				{
					Cost[Node] = 2.f;
				}
			}
			// And like the route itself never through another stand's parking place
			for (int32 Node = 0; Node < Network.Nodes.Num(); ++Node)
			{
				Cost[Node] = FMath::Max(Cost[Node], StandCost[Node]);
			}
			// Going on the way the route goes there
			const FVector2D Heading = FVector2D(Original[FMath::Min(FirstOn + 3, Original.Num() - 1)] - Original[FMath::Max(FirstOn - 3, 0)]).GetSafeNormal();
			const TArray<int32> Path = Network.FindPath(Start, Goal, &Cost, &Heading);
			if (Path.Num() < 2)
			{
				continue;
			}
			TArray<FVector> Points(Original.GetData(), FirstOn);
			Points.Append(ToPoints(Network, Path));
			Points.Append(Original.GetData() + LastOn + 1, Original.Num() - LastOn - 1);
			bool bSmooth = false;
			// A departure keeps its lineup straight on the runway centreline as it is (the smoothing pulled it 2.5 m aside)
			const float KeepEnd = Tag.Contains(TEXT(".Rwy")) ? 6000.f : 0.f;
			// An arrival keeps its rollout on the runway centreline as it is, up to 60 m before the paint of its exit (the
			// smoothing pulled the 27 lanes 17 m aside while still on the runway, 17-11-2026): smoothed back to front
			const float KeepStart = Tag.Contains(TEXT(".Arr")) ? FMath::Max(FirstOn - 60, 0) * 100.f : 0.f;
			if (KeepStart > 0.f)
			{
				Algo::Reverse(Points);
				Points = ATCMapSurvey::SmoothBends(ATCMapSurvey::RoundCorners(ATCMapSurvey::Simplify(Points, 80.f), 3500.f), 2100.f, &bSmooth, KeepStart);
				Algo::Reverse(Points);
			}
			else
			{
				Points = ATCMapSurvey::SmoothBends(ATCMapSurvey::RoundCorners(ATCMapSurvey::Simplify(Points, 80.f), 3500.f), 2100.f, &bSmooth, KeepEnd);
			}
			// The simplification before left the lineup up to 0.9 m beside the centreline: its last 100 m resampled every
			// 5 m and pulled onto the line, fully from 60 m before the end
			FVector LineStart, LineDirection;
			int32 LineRunway = INDEX_NONE;
			if (KeepEnd > 0.f && bSmooth && FindTakeoff(Site, Tag.RightChop(Tag.Find(TEXT(".Rwy")) + 4), LineStart, LineDirection, LineRunway))
			{
				TArray<double> FromEnd;
				FromEnd.SetNumZeroed(Points.Num());
				for (int32 Index = Points.Num() - 2; Index >= 0; --Index)
				{
					FromEnd[Index] = FromEnd[Index + 1] + FVector::Dist(Points[Index], Points[Index + 1]);
				}
				TArray<FVector> Pinned = { Points[0] };
				for (int32 Index = 1; Index < Points.Num(); ++Index)
				{
					// A point every 5 m (counted from the end) inside this segment, within the last 100 m
					for (double Mark = FMath::FloorToDouble(FMath::Min(FromEnd[Index - 1], 10000.0) / 500.0) * 500.0; Mark > FromEnd[Index] + 1.0; Mark -= 500.0)
					{
						if (Mark < FromEnd[Index - 1] - 1.0)
						{
							Pinned.Add(FMath::Lerp(Points[Index - 1], Points[Index], (FromEnd[Index - 1] - Mark) / (FromEnd[Index - 1] - FromEnd[Index])));
						}
					}
					Pinned.Add(Points[Index]);
				}
				// Pull onto the centreline by how far into the last 100 m a point lies
				double Walked = 0.0;
				for (int32 Index = Pinned.Num() - 1; Index >= 0; --Index)
				{
					Walked += Index < Pinned.Num() - 1 ? FVector::Dist(Pinned[Index], Pinned[Index + 1]) : 0.0;
					const double Weight = FMath::Clamp((10000.0 - Walked) / 4000.0, 0.0, 1.0);
					FVector OnLine = LineStart + LineDirection * ((Pinned[Index] - LineStart) | LineDirection);
					OnLine.Z = Pinned[Index].Z;
					Pinned[Index] = FMath::Lerp(Pinned[Index], OnLine, Weight);
				}
				Points = Pinned;
			}
			if (!bSmooth || CutsOtherPlace(Site, OwnRef, OwnSpot, Points))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.AddParallelRoutes: %s: the parallel lane %s"), *Tag, bSmooth ? TEXT("runs through another parking place") : TEXT("would turn back on itself"));
				continue;
			}

			// A real parallel lane: beside the route for a while, not far from it, not much longer, no other runways
			double Beside = 0.0, Farthest = 0.0;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				const FVector Mid = (Points[Index - 1] + Points[Index]) * 0.5f;
				const double Away = FVector::Dist2D(Mid, Route->Spline->FindLocationClosestToWorldLocation(Mid, ESplineCoordinateSpace::World));
				Farthest = FMath::Max(Farthest, Away);
				Beside += Away > 3000.0 ? FVector::Dist2D(Points[Index - 1], Points[Index]) : 0.0;
			}
			const double Length = LengthOf(Points);
			const double RouteLength = LengthOf(Original);
			const bool bNewRunway = RunwaysOf(Points).Difference(RunwaysOf(Original)).Num() > 0;
			if (Beside < 25000.0 || Farthest > 15000.0 || Length > RouteLength * 1.25 + 30000.0 || bNewRunway)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.AddParallelRoutes: %s: no parallel taxiway (%.0f m beside, up to %.0f m away, %.0f vs %.0f m%s)"), *Tag,
					Beside / 100.0, Farthest / 100.0, Length / 100.0, RouteLength / 100.0, bNewRunway ? TEXT(", crosses another runway") : TEXT(""));
				continue;
			}

			// Route.EHAM.D7.Rwy36L -> Route.EHAM.D7.Alt.Rwy36L, with the stops, zone and runway data of its route
			FString Prefix, Trip;
			Tag.Split(TEXT("."), &Prefix, &Trip, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			const FName AltTag(*FString::Printf(TEXT("%s.Alt.%s"), *Prefix, *Trip));
			if (!UGameplayTagsManager::Get().RequestGameplayTag(AltTag, false).IsValid())
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddParallelRoutes: tag %s is not in Config/Tags/ATCSimTags.ini, %s skipped"), *AltTag.ToString(), *Tag);
				continue;
			}
			ATaxiRoute* Parallel = SpawnRoute(World, AltTag, Points);
			Parallel->Tags.Add(ParallelTag);
			Parallel->RunwayBeforeStartCm = Route->RunwayBeforeStartCm;
			Parallel->TouchdownFromEndCm = Route->TouchdownFromEndCm;
			Parallel->TakeoffLinePoint = Route->TakeoffLinePoint;
			Parallel->TakeoffDirection = Route->TakeoffDirection;
			for (const FSpeedZone& Zone : Route->SpeedZones)
			{
				FSpeedZone& Copy = Parallel->SpeedZones.Add_GetRef(Zone);
				Copy.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Parallel->Spline, Route->GetLocationAt(Zone.StartDistance));
				Copy.EndDistance = Zone.EndDistance >= Route->GetLength() - 1.f ? Parallel->GetLength()
					: UAircraftMovementComponent::GetDistanceClosestTo(Parallel->Spline, Route->GetLocationAt(Zone.EndDistance));
			}
			const bool bArrival = Trip.StartsWith(TEXT("Arr"));
			const FString Ref = Prefix.RightChop(FString(TEXT("Route.EHAM.")).Len());
			FDeparture D = MakeGate(Ref, bArrival ? FString() : Trip.RightChop(3), bArrival ? Trip.RightChop(3) : FString(), NarrowBody);
			for (const FGatePlan& Plan : EHAMGates)
			{
				D.Type = Ref == Plan.Ref && Plan.bWideBody ? WideBody : D.Type;
			}
			D.Type = ParkedTypes.Contains(Ref) && ParkedTypes[Ref] ? ParkedTypes[Ref] : D.Type;
			D.TaxiRouteTag = AltTag;
			FVector RunwayStart, RunwayDirection;
			if (bArrival)
			{
				FindTakeoff(Site, D.ArrivalRunway, RunwayStart, RunwayDirection, D.ArrivalRunwayIndex);
			}
			else
			{
				FindTakeoff(Site, D.Runway, RunwayStart, RunwayDirection, D.RunwayIndex);
			}
			AddRunwayStops(Site, D, Parallel, bArrival);
			Parallel->RerunConstructionScripts();
			Route->Modify();
			Route->Alternatives = { Parallel };
			Plotted.Add({ Original, Points });
			++Added;
			UE_LOG(LogATC, Display, TEXT("ATC.AddParallelRoutes: %s -> %s: %.0f m (route %.0f m), %.0f m on the parallel taxiway, up to %.0f m beside it"),
				*Tag, *AltTag.ToString(), Length / 100.0, RouteLength / 100.0, Beside / 100.0, Farthest / 100.0);
		}

		// Check picture: routes grey, their parallel lanes cyan
		FBox2D Area(ForceInit);
		for (const ATaxiRoute* Route : Routes)
		{
			for (const FVector& Point : PointsOf(Route))
			{
				Area += FVector2D(Point);
			}
		}
		ATCMapSurvey::FPlot Plot(Area.ExpandBy(20000.0), 2400);
		for (const ATaxiRoute* Route : Routes)
		{
			const TArray<FVector> Points = PointsOf(Route);
			for (int32 Index = 10; Index < Points.Num(); Index += 10)
			{
				Plot.Line(Points[Index - 10], Points[Index], FColor(90, 90, 90), 1);
			}
		}
		for (const TPair<TArray<FVector>, TArray<FVector>>& Pair : Plotted)
		{
			for (int32 Index = 1; Index < Pair.Value.Num(); ++Index)
			{
				Plot.Line(Pair.Value[Index - 1], Pair.Value[Index], FColor(60, 220, 255), 2);
			}
		}
		Plot.Save(TEXT("parallel_routes"));
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.AddParallelRoutes: %d of %d routes got a parallel lane, map saved"), Added, Routes.Num());
	}

	FAutoConsoleCommand AddParallelRoutesCommand(TEXT("ATC.AddParallelRoutes"),
		TEXT("Give every EHAM departure and arrival route a parallel lane over the other taxiway where there is one (its Alternative); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddParallelRoutes));

	// ---------------------------------------------------------------- The map's own parked aircraft

	const FName ParkedGateTag(TEXT("ATCParkedGate"));

	/** Type and airline of the aircraft models (Content/Datasmith/Vliegtuigen) that stand parked in the EHAM map. */
	struct FParkedModelKind
	{
		const TCHAR* Model;
		const TCHAR* ICAO;
		const TCHAR* Airline;
	};

	const FParkedModelKind ParkedModelKinds[] = {
		{ TEXT("737_TUI"), TEXT("B738"), TEXT("TFL") }, { TEXT("737-8_Transavia"), TEXT("B738"), TEXT("TRA") },
		{ TEXT("A320_Easyjet"), TEXT("A320"), TEXT("EZY") }, { TEXT("A320_Vueling"), TEXT("A320"), TEXT("VLG") },
		{ TEXT("KLM_Cityhopper"), TEXT("E190"), TEXT("KLC") },
		{ TEXT("787-9_KLM"), TEXT("B789"), TEXT("KLM") }, { TEXT("KLM_Boeing_787_9_Dreamliner"), TEXT("B789"), TEXT("KLM") },
		{ TEXT("787-10_KLM"), TEXT("B78X"), TEXT("KLM") },
		{ TEXT("777-306_KLM_orange_pride"), TEXT("B77W"), TEXT("KLM") }, { TEXT("KLM_Boeing_777_306_ER"), TEXT("B77W"), TEXT("KLM") },
		{ TEXT("Air_New_Zealand_Boeing_777"), TEXT("B77W"), TEXT("ANZ") }, { TEXT("American_Airlines_Boeing_777_323_ER_2013"), TEXT("B77W"), TEXT("AAL") },
		{ TEXT("Korean_Air_Korean_Air_Boeing_777"), TEXT("B77W"), TEXT("KAL") }, { TEXT("FedEx_Express_Boeing_777_"), TEXT("B77L"), TEXT("FDX") },
		{ TEXT("Norwegian_Long_Haul_Boeing_787_8_Dreamliner"), TEXT("B788"), TEXT("NAX") },
		{ TEXT("Delta_Air_Lines_Airbus_A330_"), TEXT("A333"), TEXT("DAL") },
		{ TEXT("Lufthansa_Airbus_A350_900XWB"), TEXT("A359"), TEXT("DLH") }, { TEXT("Singapore_Airlines_Airbus_A350"), TEXT("A359"), TEXT("SIA") },
		{ TEXT("Finnair_Airbus_A350"), TEXT("A359"), TEXT("FIN") }, { TEXT("Qatar_Airways_Airbus_A350"), TEXT("A359"), TEXT("QTR") },
		{ TEXT("China_Airlines_Cargo_China_Cargo_Boeing_747"), TEXT("B744"), TEXT("CAL") }, { TEXT("NCA_Boeing_747"), TEXT("B744"), TEXT("NCA") },
		{ TEXT("A380_Emirates"), TEXT("A388"), TEXT("UAE") }, { TEXT("Emirates_Airbus_A380_861_A6_EOI"), TEXT("A388"), TEXT("UAE") },
	};

	/** A parked aircraft of the map: the visible static or skeletal meshes from Datasmith/Vliegtuigen on one actor. */
	struct FParkedModel
	{
		AActor* Actor = nullptr;
		/** Its folder under Vliegtuigen, for example KLM_Cityhopper. */
		FString Model;
		FVector Center = FVector::ZeroVector;
	};

	TArray<FParkedModel> FindParkedModels(UWorld* World)
	{
		TArray<FParkedModel> Models;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			FParkedModel Parked;
			FBox Box(ForceInit);
			TInlineComponentArray<UMeshComponent*> Components(*It);
			for (const UMeshComponent* Component : Components)
			{
				const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(Component);
				const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Component);
				const UObject* Mesh = Static ? static_cast<const UObject*>(Static->GetStaticMesh()) : Skinned ? Skinned->GetSkinnedAsset() : nullptr;
				FString InFolder;
				if (It->IsHidden() || !Component->IsVisible() || Component->bHiddenInGame || !Mesh
					|| !Mesh->GetPathName().Split(TEXT("/Vliegtuigen/"), nullptr, &InFolder))
				{
					continue;
				}
				InFolder.Split(TEXT("/"), &Parked.Model, nullptr);
				Box += Component->Bounds.GetBox();
			}
			if (Box.IsValid)
			{
				Parked.Actor = *It;
				Parked.Center = Box.GetCenter();
				Models.Add(Parked);
			}
		}
		return Models;
	}

	/**
	 * Where a parked model stands: the tip of its nose and the direction it points in. The top of the fin is the
	 * highest point, at the back. False when the model's vertices cannot be read.
	 */
	bool ModelFrame(const AActor* Actor, FVector& OutNoseTip, FVector& OutDirection, double& OutLengthCm)
	{
		TArray<FVector> Points;
		TInlineComponentArray<UMeshComponent*> Components(Actor);
		for (const UMeshComponent* Component : Components)
		{
			const FTransform Transform = Component->GetComponentTransform();
			const UStaticMeshComponent* Static = Cast<UStaticMeshComponent>(Component);
			const USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(Component);
			const FMeshDescription* Description = Static && Static->GetStaticMesh() ? Static->GetStaticMesh()->GetMeshDescription(0) : nullptr;
			const USkeletalMesh* Skeletal = Skinned ? Cast<USkeletalMesh>(Skinned->GetSkinnedAsset()) : nullptr;
			if (!Component->IsVisible() || Component->bHiddenInGame)
			{
				continue;
			}
			if (Description)
			{
				const TVertexAttributesConstRef<FVector3f> Positions = FStaticMeshConstAttributes(*Description).GetVertexPositions();
				for (const FVertexID Vertex : Description->Vertices().GetElementIDs())
				{
					Points.Add(Transform.TransformPosition(FVector(Positions[Vertex])));
				}
			}
			else if (Skeletal && Skeletal->GetImportedModel() && Skeletal->GetImportedModel()->LODModels.Num() > 0)
			{
				for (const FSkelMeshSection& Section : Skeletal->GetImportedModel()->LODModels[0].Sections)
				{
					for (const FSoftSkinVertex& Vertex : Section.SoftVertices)
					{
						Points.Add(Transform.TransformPosition(FVector(Vertex.Position)));
					}
				}
			}
		}
		if (Points.Num() < 3)
		{
			return false;
		}
		FBox Box(Points);
		FVector Fin = Points[0];
		for (const FVector& Point : Points)
		{
			Fin = Point.Z > Fin.Z ? Point : Fin;
		}
		OutDirection = (Box.GetCenter() - Fin).GetSafeNormal2D();
		double Front = -UE_DOUBLE_BIG_NUMBER, Back = UE_DOUBLE_BIG_NUMBER;
		for (const FVector& Point : Points)
		{
			Front = FMath::Max(Front, double((Point - Box.GetCenter()) | OutDirection));
			Back = FMath::Min(Back, double((Point - Box.GetCenter()) | OutDirection));
		}
		OutNoseTip = Box.GetCenter() * FVector(1, 1, 0) + OutDirection * Front + FVector(0, 0, Box.Min.Z);
		OutLengthCm = Front - Back;
		return !OutDirection.IsNearlyZero();
	}

	/**
	 * ATC.PlaceHotel747 [list]: the 747 in the garden of the Corendon Village Hotel in Badhoevedorp (user 01-12-2026: "give one
	 * 747 the Corendon livery and put it by the hotel"). The map has a parked NCA 747 there, alone, 2.8 km from the apron. In
	 * its place comes our 747 body in the colours of the real one (PH-BFB): MI_b744_CND, red engines (MI_b744_CND_Motor on
	 * slot NACELLE). Since 01-12-2026 the body is the NCA model itself (747-8F), scaled to the 70.6 m of the real 747-400. The NCA model is hidden. Running it again puts it back first. Saves the map, with a copy first
	 * in Saved/Backup_before_Corendon.
	 */
	void PlaceHotel747(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.PlaceHotel747: open %s first"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		const FName PlaneTag(TEXT("Corendon747")), HiddenTag(TEXT("Corendon747.Hidden"));
		UStaticMesh* Body = LoadObject<UStaticMesh>(nullptr, TEXT("/Game/Aircraft/Fleet/Bodies/SM_Body_B748F.SM_Body_B748F"));
		UMaterialInterface* Paint = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Aircraft/Fleet/Liveries/MI_b744_CND.MI_b744_CND"));
		UMaterialInterface* Engines = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/Aircraft/Fleet/Liveries/MI_b744_CND_Motor.MI_b744_CND_Motor"));
		if (!Body || !Paint || !Engines)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.PlaceHotel747: SM_Body_B748F, MI_b744_CND or MI_b744_CND_Motor missing (Art/KLM_liveries/import_bodies.py)"));
			return;
		}
		// The hotel: OpenStreetMap node 340024452 (Schipholweg 275, Badhoevedorp)
		FGeo Geo;
		Geo.Latitude = 52.3075170;
		Geo.Longitude = 4.7624393;
		Geo.NorthYawDeg = -90.f;
		const FVector Hotel = Geo.ToMap(FVector2D(52.3291782, 4.7854663));

		// A second run: the model we hid comes back and the old Corendon goes
		TArray<AActor*> OldPlanes;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(PlaneTag))
			{
				OldPlanes.Add(*It);
			}
			if (It->Tags.Contains(HiddenTag) && !bListOnly)
			{
				It->Modify();
				It->Tags.Remove(HiddenTag);
				TInlineComponentArray<UMeshComponent*> Components(*It);
				for (UMeshComponent* Component : Components)
				{
					Component->Modify();
					Component->SetVisibility(true);
					Component->SetHiddenInGame(false);
				}
			}
		}
		if (bListOnly && OldPlanes.Num() > 0)
		{
			const FVector At = OldPlanes[0]->GetActorLocation();
			UE_LOG(LogATC, Display, TEXT("ATC.PlaceHotel747: already there: %s at %.1f, %.1f m, yaw %.1f"), *OldPlanes[0]->GetActorNameOrLabel(), At.X / 100.0, At.Y / 100.0,
				OldPlanes[0]->GetActorRotation().Yaw + 90.0);
			return;
		}

		// The 747 model nearest to the hotel
		const FParkedModel* Best = nullptr;
		const TArray<FParkedModel> Models = FindParkedModels(World);
		for (const FParkedModel& Parked : Models)
		{
			if (Parked.Model.Contains(TEXT("747")) && (!Best || FVector::Dist2D(Parked.Center, Hotel) < FVector::Dist2D(Best->Center, Hotel)))
			{
				Best = &Parked;
			}
		}
		FVector NoseTip, Direction;
		double LengthCm = 0.0;
		if (!Best || FVector::Dist2D(Best->Center, Hotel) > 50000.0 || !ModelFrame(Best->Actor, NoseTip, Direction, LengthCm))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.PlaceHotel747: no 747 model within 500 m of the hotel (%.0f, %.0f m)%s"), Hotel.X / 100.0, Hotel.Y / 100.0,
				Best ? *FString::Printf(TEXT("; nearest %s at %.0f m"), *Best->Actor->GetActorNameOrLabel(), FVector::Dist2D(Best->Center, Hotel) / 100.0) : TEXT(""));
			return;
		}

		// Where the real one stands: the aerial photo of the map shows it on the ground (top-down orthographic render,
		// 01-12-2026). The model stands about 6 degrees and 4 m off it, so the photo's plane showed beside ours.
		const FVector PhotoNose(157863.0, -235305.0, NoseTip.Z);
		const double PhotoYaw = -171.5;
		// Our body has its nose along +Y and its wheels at the bottom of its bounds: its nose on the photo's, on the model's ground
		// the body is a 747-8 (76.3 m); PH-BFB is a 747-400 of 70.6 m: scaled down evenly, so it lies on the photo's plane
		const FBox Bounds = Body->GetBoundingBox();
		const double Scale = 7060.0 / Bounds.GetSize().Y;
		const FRotator Rotation(0.0, PhotoYaw - 90.0, 0.0);
		const FVector Middle = PhotoNose - FRotator(0.0, PhotoYaw, 0.0).Vector() * (Bounds.GetSize().Y * Scale / 2.0);
		const FVector Location = Middle - Rotation.RotateVector(FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z) * Scale);
		UE_LOG(LogATC, Display, TEXT("ATC.PlaceHotel747: %s (%s) at %.0f, %.0f m, %.0f m from the hotel, nose to yaw %.0f, %.1f m long; our 747 (%.1f m) on the photo: nose %.1f m off the model's, yaw %.1f"),
			*Best->Actor->GetActorNameOrLabel(), *Best->Model, Best->Center.X / 100.0, Best->Center.Y / 100.0, FVector::Dist2D(Best->Center, Hotel) / 100.0,
			Direction.Rotation().Yaw, LengthCm / 100.0, Bounds.GetSize().Y / 100.0, FVector::Dist2D(PhotoNose, NoseTip) / 100.0, PhotoYaw);
		if (bListOnly)
		{
			return;
		}

		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_Corendon") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
		}
		for (AActor* Old : OldPlanes)
		{
			World->EditorDestroyActor(Old, true);
		}
		AStaticMeshActor* Plane = World->SpawnActor<AStaticMeshActor>(Location, Rotation);
		Plane->SetActorLabel(TEXT("Corendon747_Hotel"));
		Plane->Tags.Add(PlaneTag);
		UStaticMeshComponent* Mesh = Plane->GetStaticMeshComponent();
		Mesh->SetStaticMesh(Body);
		Mesh->SetMaterialByName(TEXT("PAINT"), Paint);
		Mesh->SetMaterialByName(TEXT("NACELLE"), Engines);
		Plane->SetActorScale3D(FVector(Scale));
		Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);

		AActor* Model = Best->Actor;
		Model->Modify();
		Model->Tags.AddUnique(HiddenTag);
		TInlineComponentArray<UMeshComponent*> Components(Model);
		for (UMeshComponent* Component : Components)
		{
			Component->Modify();
			Component->SetVisibility(false);
			Component->SetHiddenInGame(true);
		}
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.PlaceHotel747: Corendon747_Hotel placed, %s hidden, map saved"), *Model->GetActorNameOrLabel());
	}

	/**
	 * ATC.ReplaceMapModels <model folder> <mesh> <paint> [list]: the parked models of the map from that Datasmith folder that
	 * are not traffic gates (they stay as they are all day) are hidden, and in their place comes our model: same nose, heading
	 * and length, on the same ground. User 01-12-2026: the map's 787-10 in the KLM 100 jaar livery was broken; now
	 * "ATC.ReplaceMapModels 787-10_KLM /Game/Aircraft/Fleet/Bodies/SM_Body_B789 /Game/Aircraft/Fleet/Liveries/MI_b789_K100".
	 * Running it again puts the models back first. Saves the map (copy first in Saved/Backup_before_ReplaceModels).
	 */
	void ReplaceMapModels(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage || Args.Num() < 3)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ReplaceMapModels <model folder> <mesh> <paint> [list] (in %s)"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		const FString Folder = Args[0];
		const FName Tag(*(TEXT("Replaces.") + Folder)), HiddenTag(*(TEXT("ReplacedBy.") + Folder));
		auto Load = [](const FString& Path) { return Path + TEXT(".") + FPackageName::GetShortName(Path); };
		UStaticMesh* Body = LoadObject<UStaticMesh>(nullptr, *Load(Args[1]));
		UMaterialInterface* Paint = LoadObject<UMaterialInterface>(nullptr, *Load(Args[2]));
		if (!Body || !Paint)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ReplaceMapModels: %s or %s not found"), *Args[1], *Args[2]);
			return;
		}
		// Models that are a traffic gate: the director already puts a fleet aircraft in their place
		TSet<const AActor*> GateModels;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			for (const FTrafficGate& Gate : It->Gates)
			{
				for (const AActor* Model : Gate.ParkedModels)
				{
					GateModels.Add(Model);
				}
			}
		}
		// A second run: the old replacements go, the models come back
		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(Tag))
			{
				Old.Add(*It);
			}
			if (It->Tags.Contains(HiddenTag) && !bListOnly)
			{
				It->Modify();
				It->Tags.Remove(HiddenTag);
				TInlineComponentArray<UMeshComponent*> Components(*It);
				for (UMeshComponent* Component : Components)
				{
					Component->Modify();
					Component->SetVisibility(true);
					Component->SetHiddenInGame(false);
				}
			}
		}
		if (!bListOnly)
		{
			const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_ReplaceModels") / FPaths::GetCleanFilename(MapFile);
			if (!FPaths::FileExists(Backup))
			{
				IFileManager::Get().Copy(*Backup, *MapFile);
			}
			for (AActor* Actor : Old)
			{
				World->EditorDestroyActor(Actor, true);
			}
		}
		const FBox Bounds = Body->GetBoundingBox();
		int32 Replaced = 0, Gates = 0;
		for (const FParkedModel& Parked : FindParkedModels(World))
		{
			FVector NoseTip, Direction;
			double LengthCm = 0.0;
			if (Parked.Model != Folder)
			{
				continue;
			}
			if (GateModels.Contains(Parked.Actor))
			{
				++Gates;
				continue;
			}
			if (!ModelFrame(Parked.Actor, NoseTip, Direction, LengthCm))
			{
				continue;
			}
			// Our body has its nose along +Y: stretched to the model's length (a 787-9 body for a 787-10), wings as they are
			const double Stretch = LengthCm / Bounds.GetSize().Y;
			const FVector Scale(1.0, Stretch, 1.0);
			const FRotator Rotation(0.0, Direction.Rotation().Yaw - 90.0, 0.0);
			const FVector Middle = NoseTip - Direction * (LengthCm / 2.0);
			const FVector Location = Middle - Rotation.RotateVector(FVector(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z) * Scale);
			UE_LOG(LogATC, Display, TEXT("ATC.ReplaceMapModels: %s (%s) at %.0f, %.0f m, %.1f m long -> %s, stretched %.2f"), *Parked.Actor->GetActorNameOrLabel(), *Folder,
				Parked.Center.X / 100.0, Parked.Center.Y / 100.0, LengthCm / 100.0, *Body->GetName(), Stretch);
			++Replaced;
			if (bListOnly)
			{
				continue;
			}
			AStaticMeshActor* Plane = World->SpawnActor<AStaticMeshActor>(Location, Rotation);
			Plane->SetActorLabel(FString::Printf(TEXT("%s_%s"), *Folder, *Body->GetName()));
			Plane->Tags.Add(Tag);
			Plane->SetActorScale3D(Scale);
			UStaticMeshComponent* Mesh = Plane->GetStaticMeshComponent();
			Mesh->SetStaticMesh(Body);
			Mesh->SetMaterialByName(TEXT("PAINT"), Paint);
			Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			AActor* Model = Parked.Actor;
			Model->Modify();
			Model->Tags.AddUnique(HiddenTag);
			TInlineComponentArray<UMeshComponent*> Components(Model);
			for (UMeshComponent* Component : Components)
			{
				Component->Modify();
				Component->SetVisibility(false);
				Component->SetHiddenInGame(true);
			}
		}
		if (!bListOnly && Replaced > 0)
		{
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.ReplaceMapModels: %d %s models replaced, %d are traffic gates (left to the director)%s"), Replaced, *Folder, Gates,
			bListOnly ? TEXT(" (list only)") : Replaced > 0 ? TEXT(", map saved") : TEXT(""));
	}

	FAutoConsoleCommand ReplaceMapModelsCommand(TEXT("ATC.ReplaceMapModels"),
		TEXT("ATC.ReplaceMapModels <model folder> <mesh> <paint> [list]: put our painted model in place of the map's parked models from that folder (not gates); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ReplaceMapModels));

	FAutoConsoleCommand PlaceHotel747Command(TEXT("ATC.PlaceHotel747"),
		TEXT("ATC.PlaceHotel747 [list]: the 747 at the Corendon hotel in Badhoevedorp gets the Corendon livery (replaces the parked NCA model); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&PlaceHotel747));

	/** An aircraft parked at a hangar: the middle of the aircraft (lat, lon), its nose bearing (0 = north) and its model. */
	struct FHangarPlane
	{
		const TCHAR* Name;
		double Lat, Lon, BearingDeg;
		const TCHAR* ICAO;
		/** The livery's mesh (or the type's own mesh) and paint whose names contain these; empty paint = the model's own. */
		const TCHAR* Mesh;
		const TCHAR* Paint;
	};

	/**
	 * ATC.ParkAtHangars [list] (user 16-12-2026: "take away all the aircraft that do nothing at the terminals and leave a few
	 * parked airliners at the hangars, as on Google"). The map's parked models that are no traffic gate never move (13 at
	 * piers A, B, D, E and G, with our 787-10 replacements): they are hidden. At the KLM E&M hangars at Schiphol-Oost come
	 * the aircraft that stand there on the Google satellite picture (16-12-2026), in our fleet models: a 787-9 and a 777 at
	 * Hangar 10, three Embraers at building 410, the OrangePride 777 at Hangar 14 and three 737s at Hangar 11; business jets
	 * and propeller aircraft on the GA apron. Running it
	 * again puts the models back first. Saves the map (copy first in Saved/Backup_before_Hangars).
	 */
	void ParkAtHangars(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ParkAtHangars: open %s first"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		const FName PlaneTag(TEXT("Hangars.Parked")), HiddenTag(TEXT("Hangars.Hidden"));
		static const FHangarPlane Planes[] = {
			{ TEXT("H10_B789"),  52.302193, 4.789980,  21.0, TEXT("B789"), TEXT("SM_Fleet_B789_KLM"), TEXT("") },
			{ TEXT("H10_B77W"),  52.302489, 4.791663, 313.0, TEXT("B77W"), TEXT("SM_Fleet_B77W_KLM"), TEXT("") },
			{ TEXT("G410_E190a"), 52.304108, 4.794264, 351.0, TEXT("E190"), TEXT("SM_Fleet_E190_KLM"), TEXT("") },
			{ TEXT("G410_E190b"), 52.303642, 4.795566, 230.0, TEXT("E190"), TEXT("SM_Fleet_E190_KLM"), TEXT("") },
			{ TEXT("G410_E190c"), 52.303468, 4.795873, 230.0, TEXT("E190"), TEXT("SM_Fleet_E190_KLM"), TEXT("") },
			{ TEXT("H14_B77W_OrangePride"), 52.306078, 4.797263, 168.0, TEXT("B77W"), TEXT("SM_KLM_B77W_OrangePride"), TEXT("") },
			{ TEXT("H11_B738a"), 52.299403, 4.789826, 320.0, TEXT("B738"), TEXT("SM_Body_B738"), TEXT("MI_b738_KLM") },
			{ TEXT("H11_B738b"), 52.298943, 4.787284, 312.0, TEXT("B738"), TEXT("SM_Body_B738"), TEXT("MI_b738_KLM") },
			{ TEXT("H11_B738c"), 52.298517, 4.786694, 310.0, TEXT("B738"), TEXT("SM_Body_B738"), TEXT("MI_b738_KLM") },
		};
		// Business jets on the GA apron by the GA terminal (same picture): FlightGear models (GPL, Art/GA), one mesh per livery
		// (each spot another one), origin in the middle on the ground, nose along +X. A spot 6 m from a service road is left out.
		struct FBizJet
		{
			const TCHAR* Name;
			double Lat, Lon, BearingDeg;
			const TCHAR* Model;
		};
		static const FBizJet Jets[] = {
			{ TEXT("GA_K2"), 52.311743, 4.805378, 140.0, TEXT("PC24_Blauw") }, { TEXT("GA_K3"), 52.311366, 4.804895, 310.0, TEXT("PC24_Wit") },
			{ TEXT("GA_K4"), 52.311143, 4.805566, 130.0, TEXT("FA50_N116GB") }, { TEXT("GA_K5"), 52.310879, 4.804171, 300.0, TEXT("PC24_Oranje") },
			{ TEXT("GA_J1"), 52.310994, 4.807698, 305.0, TEXT("FA50_MVGIN") }, { TEXT("GA_J2"), 52.310249, 4.807227, 268.0, TEXT("C750_Paars") },
			{ TEXT("GA_J3"), 52.310019, 4.807414, 308.0, TEXT("C750_Blauw") }, { TEXT("GA_J4"), 52.309856, 4.807216, 310.0, TEXT("PC24_Groen") },
			{ TEXT("GA_J5"), 52.309714, 4.806841, 300.0, TEXT("FA50_SwissAF") }, { TEXT("GA_J9"), 52.311201, 4.807789, 300.0, TEXT("PC24_Geel") },
			// Propvliegtuigen (user 16-12-2026: "voeg ook prop vliegtuigen en alles dat je zou kunnen vinden"): the five small
			// ones on the small stands along the grass (W, nose to the grass), the bigger ones on the open apron; all at least
			// 8 m from a business jet and 26 m from a taxi line
			{ TEXT("GA_W1"), 52.311897, 4.804270, 311.4, TEXT("TBM9_Basis") }, { TEXT("GA_W2"), 52.311704, 4.803963, 311.4, TEXT("SR22_blue") },
			{ TEXT("GA_W3"), 52.311495, 4.803685, 311.4, TEXT("DA42_Basis") }, { TEXT("GA_W4"), 52.311312, 4.803382, 311.4, TEXT("P28A_aeroclub") },
			{ TEXT("GA_W5"), 52.311092, 4.803095, 311.4, TEXT("P06T_Basis") }, { TEXT("GA_E1"), 52.311187, 4.804675, 310.0, TEXT("PC12_civil3") },
			{ TEXT("GA_P1"), 52.310917, 4.806857, 310.0, TEXT("B350_Basis") }, { TEXT("GA_P2"), 52.310515, 4.806576, 310.0, TEXT("C208_Wit") },
		};

		// The models that stand still all day: parked models of the map that are no traffic gate (the director brings those
		// to life or hides them), and our replacements of them (ATC.ReplaceMapModels). Not the 747 at the Corendon hotel.
		TSet<const AActor*> GateModels;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			for (const FTrafficGate& Gate : It->Gates)
			{
				for (const AActor* Model : Gate.ParkedModels)
				{
					GateModels.Add(Model);
				}
			}
		}
		// A second run: the models come back and the old hangar aircraft go
		TArray<AActor*> OldPlanes;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(PlaneTag))
			{
				OldPlanes.Add(*It);
			}
			if (It->Tags.Contains(HiddenTag) && !bListOnly)
			{
				It->Modify();
				It->Tags.Remove(HiddenTag);
				TInlineComponentArray<UMeshComponent*> Components(*It);
				for (UMeshComponent* Component : Components)
				{
					Component->Modify();
					Component->SetVisibility(true);
					Component->SetHiddenInGame(false);
				}
			}
		}
		TArray<AActor*> StandStill;
		for (const FParkedModel& Parked : FindParkedModels(World))
		{
			if (!GateModels.Contains(Parked.Actor) && !Parked.Actor->Tags.Contains(TEXT("Corendon747.Hidden")))
			{
				StandStill.Add(Parked.Actor);
			}
		}
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			const bool bReplacement = It->Tags.ContainsByPredicate([](const FName& Tag) { return Tag.ToString().StartsWith(TEXT("Replaces.")); });
			if (bReplacement && !It->IsHidden() && !It->Tags.Contains(HiddenTag))
			{
				StandStill.AddUnique(*It);
			}
		}
		for (const AActor* Actor : StandStill)
		{
			FVector Origin, Extent;
			Actor->GetActorBounds(false, Origin, Extent);
			UE_LOG(LogATC, Display, TEXT("ATC.ParkAtHangars: hide %s at %.0f, %.0f m"), *Actor->GetActorNameOrLabel(), Origin.X / 100.0, Origin.Y / 100.0);
		}

		// The hangar aircraft: the model of the type (or its livery) whose name matches, main gear on the ground under the photo's
		// middle of the aircraft moved back by (nose offset - half the length)
		FGeo Geo;
		Geo.Latitude = 52.3075170;
		Geo.Longitude = 4.7624393;
		Geo.NorthYawDeg = -90.f;
		struct FPlaced
		{
			const TCHAR* Name;
			UStaticMesh* Mesh;
			UMaterialInterface* Paint;
			FTransform Transform;
		};
		TArray<FPlaced> Placed;
		// The ground: the highest thing under a point that is no aircraft
		FCollisionQueryParams Query(TEXT("ParkAtHangars"), true);
		Query.AddIgnoredActors(StandStill);
		Query.AddIgnoredActors(OldPlanes);
		auto PutOnGround = [World, &Query](FVector& Point)
		{
			FHitResult Hit;
			Point.Z = World->LineTraceSingleByChannel(Hit, FVector(Point.X, Point.Y, 10000.0), FVector(Point.X, Point.Y, -10000.0), ECC_Visibility, Query)
				? Hit.ImpactPoint.Z : 0.0;
			return Hit.bBlockingHit ? GetNameSafe(Hit.GetActor()) : FString(TEXT("nothing hit"));
		};
		for (const FHangarPlane& Plane : Planes)
		{
			const FString TypePath = FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), Plane.ICAO, Plane.ICAO, Plane.ICAO);
			const UAircraftTypeData* Type = LoadObject<UAircraftTypeData>(nullptr, *TypePath);
			UStaticMesh* Mesh = nullptr;
			UMaterialInterface* Paint = nullptr;
			FTransform Offset;
			if (Type)
			{
				for (const FAircraftLivery& Livery : Type->Liveries)
				{
					if (Livery.Mesh.ToSoftObjectPath().GetAssetName().Contains(Plane.Mesh)
						&& (FCString::Strlen(Plane.Paint) == 0 ? Livery.Paint.IsNull() : Livery.Paint.ToSoftObjectPath().GetAssetName().Contains(Plane.Paint)))
					{
						Mesh = Livery.Mesh.LoadSynchronous();
						Paint = Livery.Paint.LoadSynchronous();
						Offset = Livery.MeshOffset;
						break;
					}
				}
				if (!Mesh && FCString::Strlen(Plane.Paint) == 0 && Type->Mesh.ToSoftObjectPath().GetAssetName().Contains(Plane.Mesh))
				{
					Mesh = Type->Mesh.LoadSynchronous();
					Offset = Type->MeshOffset;
				}
			}
			if (!Type || !Mesh)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.ParkAtHangars: %s: no %s model %s%s in %s, skipped"), Plane.Name, Plane.ICAO, Plane.Mesh, Plane.Paint, *TypePath);
				continue;
			}
			const FRotator Rotation(0.0, Plane.BearingDeg - 90.0, 0.0);
			const FVector Middle = Geo.ToMap(FVector2D(Plane.Lat, Plane.Lon));
			FVector MainGear = Middle - Rotation.Vector() * (Type->GetNoseOffsetCm() - Type->GetLengthCm() / 2.0);
			const FString Ground = PutOnGround(MainGear);
			Placed.Add({ Plane.Name, Mesh, Paint, Offset * FTransform(Rotation, MainGear) });
			UE_LOG(LogATC, Display, TEXT("ATC.ParkAtHangars: %s (%s, %s) main gear at %.1f, %.1f m, ground %.2f m (%s), nose to bearing %.0f"), Plane.Name, Plane.ICAO,
				*Mesh->GetName(), MainGear.X / 100.0, MainGear.Y / 100.0, MainGear.Z / 100.0, *Ground, Plane.BearingDeg);
		}
		for (const FBizJet& Jet : Jets)
		{
			const FString MeshPath = FString::Printf(TEXT("/Game/Airports/GA/%s/SM_%s.SM_%s"), Jet.Model, Jet.Model, Jet.Model);
			UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *MeshPath);
			if (!Mesh)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.ParkAtHangars: %s: no %s (import it with Art/GA/import_ga.py), skipped"), Jet.Name, *MeshPath);
				continue;
			}
			const FRotator Rotation(0.0, Jet.BearingDeg - 90.0, 0.0);
			FVector Middle = Geo.ToMap(FVector2D(Jet.Lat, Jet.Lon));
			const FString Ground = PutOnGround(Middle);
			Placed.Add({ Jet.Name, Mesh, nullptr, FTransform(Rotation, Middle) });
			UE_LOG(LogATC, Display, TEXT("ATC.ParkAtHangars: %s (%s) at %.1f, %.1f m, ground %.2f m (%s), nose to bearing %.0f"), Jet.Name, Jet.Model,
				Middle.X / 100.0, Middle.Y / 100.0, Middle.Z / 100.0, *Ground, Jet.BearingDeg);
		}
		if (bListOnly)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.ParkAtHangars: %d to hide, %d at the hangars (list only)"), StandStill.Num(), Placed.Num());
			return;
		}

		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_Hangars") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
		}
		for (AActor* Old : OldPlanes)
		{
			World->EditorDestroyActor(Old, true);
		}
		for (AActor* Model : StandStill)
		{
			Model->Modify();
			Model->Tags.AddUnique(HiddenTag);
			TInlineComponentArray<UMeshComponent*> Components(Model);
			for (UMeshComponent* Component : Components)
			{
				Component->Modify();
				Component->SetVisibility(false);
				Component->SetHiddenInGame(true);
			}
		}
		for (const FPlaced& Each : Placed)
		{
			AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(Each.Transform.GetLocation(), Each.Transform.Rotator());
			Actor->SetActorLabel(FString(TEXT("Hangar_")) + Each.Name);
			Actor->Tags.Add(PlaneTag);
			Actor->SetActorScale3D(Each.Transform.GetScale3D());
			UStaticMeshComponent* Mesh = Actor->GetStaticMeshComponent();
			Mesh->SetStaticMesh(Each.Mesh);
			if (Each.Paint)
			{
				Mesh->SetMaterialByName(TEXT("PAINT"), Each.Paint);
			}
			Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		}
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.ParkAtHangars: %d models hidden, %d aircraft at the hangars, map saved"), StandStill.Num(), Placed.Num());
	}

	FAutoConsoleCommand ParkAtHangarsCommand(TEXT("ATC.ParkAtHangars"),
		TEXT("ATC.ParkAtHangars [list]: hide the map's parked models that never move (no traffic gate) and park KLM aircraft at the Schiphol-Oost hangars and business jets on the GA apron, as on the satellite picture; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ParkAtHangars));

	/** The OSM stand under a parked model: its lead-in line within 12 m of the model's middle (a stand point within 30 m). */
	FString FindStandUnder(const FSite& Site, const FVector& Center)
	{
		FString Best;
		double BestDistance = TNumericLimits<double>::Max();
		const FVector Flat = Center * FVector(1, 1, 0);
		for (const ATCOsm::FElement* Element : Site.Osm.WithTag(TEXT("aeroway"), TEXT("parking_position")))
		{
			double Distance = TNumericLimits<double>::Max();
			for (int32 Index = 0; Index < Element->Points.Num(); ++Index)
			{
				const FVector A = Site.Geo.ToMap(Element->Points[Index]) * FVector(1, 1, 0);
				const FVector B = Site.Geo.ToMap(Element->Points[FMath::Min(Index + 1, Element->Points.Num() - 1)]) * FVector(1, 1, 0);
				Distance = FMath::Min(Distance, double(FMath::PointDistToSegment(Flat, A, B)));
			}
			if (!Element->Tag(TEXT("ref")).IsEmpty() && Distance < (Element->bWay ? 1200.0 : 3000.0) && Distance < BestDistance)
			{
				BestDistance = Distance;
				Best = Element->Tag(TEXT("ref"));
			}
		}
		return Best;
	}

	/**
	 * ATC.AddParkedGates [list]: the aircraft that stand parked in the EHAM map (static and skeletal models from
	 * Datasmith/Vliegtuigen) join the traffic. A model on one of the traffic gates gives that gate its model; any other
	 * gets a gate of its own on the OSM stand it stands on: stand, pushback, departure (36L or 24) and arrival route
	 * (36C or 36R), whichever is shortest. When the traffic starts, an aircraft of the model's type and airline takes its
	 * place (the model is hidden) and departs later in the day. New gameplay tags go into Config/Tags/ATCSimTags.ini
	 * first: then restart the editor and run it again. Afterwards ATC.CheckRoutes and ATC.AddParallelRoutes; saves the map
	 * (copy first in Saved/Backup_before_ParkedGates). "list" only logs what it would do.
	 */
	void AddParkedGates(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		FSite Site;
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddParkedGates: open %s first"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Num() > 0 && Args[0] == TEXT("list");
		ATCMapSurvey::LoadWholeWorld(World);
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			Director = *It;
		}
		if (!Director || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddParkedGates: no traffic director in the map (ATC.SetupEHAM first)"));
			return;
		}

		// The traffic gates, and the gates of an earlier run (replaced)
		TMap<FString, const AStand*> TrafficStands;
		TSet<FGameplayTag> OldStands;
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			if (It->Tags.Contains(ParkedGateTag))
			{
				OldStands.Add(It->StandTag);
			}
			else if (It->StandTag.ToString().StartsWith(TEXT("Stand.EHAM.")))
			{
				TrafficStands.Add(It->StandTag.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len()), *It);
			}
		}
		auto LengthOf = [](const TArray<FVector>& Points)
		{
			double Length = 0.0;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				Length += FVector::Dist2D(Points[Index - 1], Points[Index]);
			}
			return Length;
		};

		struct FPlan
		{
			FParkedModel Parked;
			/** Every model on the stand: normally one, sometimes a copy on top of it. */
			TArray<TObjectPtr<AActor>> Models;
			UAircraftTypeData* Type = nullptr;
			FString Airline;
			/** How FindStand finds the stand: the OSM ref, or "#x,y,yaw" for a stand made from the model itself. */
			FString Ref;
			/** The stand in the tags (Stand.EHAM.<name>): the OSM ref, or P1, P2, ... for a stand made from the model. */
			FString Name;
			const AStand* TrafficStand = nullptr;
			FDeparture Gate;
		};
		TArray<FPlan> Plans;
		TArray<FString> MissingTags;
		int32 Skipped = 0, Copies = 0, OwnStands = 0;
		for (const FParkedModel& Parked : FindParkedModels(World))
		{
			FPlan Plan;
			Plan.Parked = Parked;
			Plan.Models = { Parked.Actor };
			const FParkedModelKind* Kind = Algo::FindByPredicate(ParkedModelKinds, [&Parked](const FParkedModelKind& Entry) { return Parked.Model == Entry.Model; });
			Plan.Type = Kind ? LoadType(Kind->ICAO) : nullptr;
			Plan.Airline = Kind ? Kind->Airline : TEXT("");
			const FString Where = FString::Printf(TEXT("%s (%s) at X=%.0f Y=%.0f m"), *Parked.Actor->GetActorLabel(), *Parked.Model, Parked.Center.X / 100.0, Parked.Center.Y / 100.0);
			if (!Plan.Type)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddParkedGates: %s: no aircraft type for this model, stays parked"), *Where);
				++Skipped;
				continue;
			}
			// A copy standing on top of a model that already has its gate is hidden with that one
			if (FPlan* Under = Plans.FindByPredicate([&Parked](const FPlan& Other) { return FVector::Dist2D(Other.Parked.Center, Parked.Center) < 1500.0; }))
			{
				Under->Models.Add(Parked.Actor);
				UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: %s: a copy on top of %s, hidden with it"), *Where, *Under->Parked.Actor->GetActorLabel());
				++Copies;
				continue;
			}

			// On a traffic gate already, on an OSM stand, or else a stand where the model itself stands
			for (const TPair<FString, const AStand*>& Pair : TrafficStands)
			{
				if (FVector::Dist2D(Pair.Value->GetParkingTransform().GetLocation(), Parked.Center) < 2000.0)
				{
					Plan.Ref = Pair.Key;
				}
			}
			Plan.Ref = Plan.Ref.IsEmpty() ? FindStandUnder(Site, Parked.Center) : Plan.Ref;
			if (Plans.ContainsByPredicate([&Plan](const FPlan& Other) { return Other.Ref == Plan.Ref; }))
			{
				Plan.Ref.Reset();   // that stand has a model already: this one stands beside it
			}
			Plan.TrafficStand = TrafficStands.FindRef(Plan.Ref);
			for (const TCHAR Char : Plan.Ref)
			{
				Plan.Name += FChar::IsAlnum(Char) ? FString::Chr(Char) : FString();
			}
			FVector NoseTip, Direction;
			double Length = 0.0;
			if (Plan.Ref.IsEmpty())
			{
				if (!ModelFrame(Parked.Actor, NoseTip, Direction, Length))
				{
					UE_LOG(LogATC, Warning, TEXT("ATC.AddParkedGates: %s: not on a known stand and its shape cannot be read, stays parked"), *Where);
					++Skipped;
					continue;
				}
				// The nose gear stands about 12 % of the length behind the tip
				const FVector NoseGear = NoseTip - Direction * 0.12 * Length;
				Plan.Ref = FString::Printf(TEXT("#%.0f,%.0f,%.1f"), NoseGear.X, NoseGear.Y, FMath::RadiansToDegrees(FMath::Atan2(Direction.Y, Direction.X)));
				Plan.Name = FString::Printf(TEXT("P%d"), ++OwnStands);
			}

			if (!Plan.TrafficStand)
			{
				// Its own gate. Departures by pier like the traffic gates: B, C and H to the Kaagbaan (24), D to G to the
				// Polderbaan (36L), the other runway only when there is no route; other stands (cargo, regional) the
				// shortest. Then the shortest arrival
				const FString Pier = Plan.Name.Left(1);
				const FString Preferred = Pier == TEXT("B") || Pier == TEXT("C") || Pier == TEXT("H") ? TEXT("24")
					: Pier == TEXT("D") || Pier == TEXT("E") || Pier == TEXT("F") || Pier == TEXT("G") ? TEXT("36L") : TEXT("");
				double Best = 0.0;
				for (const TCHAR* Runway : { TEXT("36L"), TEXT("24") })
				{
					FDeparture D = MakeGate(Plan.Name, Runway, FString(), Plan.Type);
					D.StandRef = Plan.Ref;
					const double Score = BuildDeparture(Site, D) ? LengthOf(D.Taxi) * (Preferred.IsEmpty() || Preferred == Runway ? 1.0 : 1000.0) : 0.0;
					if (Score > 0.0 && (Best == 0.0 || Score < Best))
					{
						Best = Score;
						Plan.Gate = D;
					}
				}
				if (Best == 0.0)
				{
					UE_LOG(LogATC, Warning, TEXT("ATC.AddParkedGates: %s: no departure route from stand %s, stays parked"), *Where, *Plan.Ref);
					++Skipped;
					continue;
				}
				double BestArrival = 0.0;
				FDeparture WithArrival = Plan.Gate;
				for (const TCHAR* Runway : { TEXT("27") })   // the Buitenveldertbaan, like the traffic gates
				{
					FDeparture D = Plan.Gate;
					D.ArrivalRunway = Runway;
					D.ArrivalRouteTag = MakeGate(Plan.Name, Plan.Gate.Runway, Runway, Plan.Type).ArrivalRouteTag;
					if (BuildArrival(Site, D) && (BestArrival == 0.0 || LengthOf(D.Arrival) < BestArrival))
					{
						BestArrival = LengthOf(D.Arrival);
						WithArrival = D;
					}
				}
				Plan.Gate = WithArrival;
				if (BestArrival == 0.0)
				{
					Plan.Gate.ArrivalRouteTag = NAME_None;
				}

				// Tags for the stand, its routes and their parallel lanes (ATC.AddParallelRoutes)
				TArray<FName> Names = { Plan.Gate.StandTag, Plan.Gate.PushRouteTag, Plan.Gate.TaxiRouteTag,
					FName(*FString::Printf(TEXT("Route.EHAM.%s.Alt.Rwy%s"), *Plan.Name, *Plan.Gate.Runway)) };
				if (!Plan.Gate.ArrivalRouteTag.IsNone())
				{
					Names.Append({ Plan.Gate.ArrivalRouteTag, FName(*FString::Printf(TEXT("Route.EHAM.%s.Alt.Arr%s"), *Plan.Name, *Plan.Gate.ArrivalRunway)),
						FName(*FString::Printf(TEXT("Route.EHAM.%s.Early.Arr%s"), *Plan.Name, *Plan.Gate.ArrivalRunway)),
						FName(*FString::Printf(TEXT("Route.EHAM.%s.Early.Alt.Arr%s"), *Plan.Name, *Plan.Gate.ArrivalRunway)) });
				}
				for (const FName& Name : Names)
				{
					if (!UGameplayTagsManager::Get().RequestGameplayTag(Name, false).IsValid())
					{
						MissingTags.AddUnique(Name.ToString());
					}
				}
			}
			UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: %s -> %s %s on %s"), *Where, *Plan.Type->ICAOType.ToString(), *Plan.Airline,
				Plan.TrafficStand ? *FString::Printf(TEXT("traffic gate %s"), *Plan.Name) : *FString::Printf(TEXT("new gate %s%s, departure %s %.0f m, arrival %s %.0f m"),
					*Plan.Name, Plan.Ref.StartsWith(TEXT("#")) ? TEXT(" (stand made from the model)") : TEXT(""), *Plan.Gate.Runway, LengthOf(Plan.Gate.Taxi) / 100.0,
					*Plan.Gate.ArrivalRunway, LengthOf(Plan.Gate.Arrival) / 100.0));
			Plans.Add(Plan);
		}
		// Half the gates of before (user, 16 Nov): of the new gates only every fourth, the other models stay parked as
		// they are in the map (fewer routes and splines, a calmer apron). The traffic gates keep their models
		const int32 Every = 4;
		int32 NewIndex = 0;
		const int32 Thinned = Plans.RemoveAll([&NewIndex, Every](const FPlan& Plan) { return !Plan.TrafficStand && (NewIndex++ % Every) != 0; });
		Skipped += Thinned;
		UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: %d parked models join the traffic (%d copies on top of another hidden with it), %d stay parked (%d of them to keep the gates few)"),
			Plans.Num(), Copies, Skipped, Thinned);
		TArray<FDeparture> NewGates;
		for (const FPlan& Plan : Plans)
		{
			if (!Plan.TrafficStand)
			{
				NewGates.Add_GetRef(Plan.Gate).StandRef = Plan.Name;
			}
		}
		PlotSite(Site, NewGates, TEXT("parked_gates"));
		for (const FMapRunway& Runway : Site.Runways)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: runway %s from X=%.0f Y=%.0f to X=%.0f Y=%.0f m"), *Runway.Ref, Runway.A.X / 100.0, Runway.A.Y / 100.0,
				Runway.B.X / 100.0, Runway.B.Y / 100.0);
		}
		if (bListOnly)
		{
			return;
		}
		if (MissingTags.Num() > 0)
		{
			const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
			const FString Ini = Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("Config") / TEXT("Tags") / TEXT("ATCSimTags.ini") : FString();
			FString Lines;
			for (const FString& Name : MissingTags)
			{
				Lines += FString::Printf(TEXT("GameplayTagList=(Tag=\"%s\",DevComment=\"Schiphol gate of a parked model, made by ATC.AddParkedGates\")\n"), *Name);
			}
			FFileHelper::SaveStringToFile(Lines, *Ini, FFileHelper::EEncodingOptions::ForceAnsi, &IFileManager::Get(), FILEWRITE_Append);
			UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: %d new tags in %s; restart the editor and run ATC.AddParkedGates again (map not changed)"),
				MissingTags.Num(), *Ini);
			return;
		}

		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_ParkedGates") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
		}

		// An earlier run: its gates go, the traffic gates forget their models
		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(ParkedGateTag))
			{
				Old.Add(*It);
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		Director->Modify();
		Director->Gates.RemoveAll([&OldStands](const FTrafficGate& Gate) { return OldStands.Contains(Gate.Stand); });
		for (FTrafficGate& Gate : Director->Gates)
		{
			Gate.ParkedModels.Reset();
			Gate.ParkedType.Reset();
			Gate.ParkedAirline.Reset();
		}

		int32 Added = 0;
		for (FPlan& Plan : Plans)
		{
			FTrafficGate* Gate = nullptr;
			if (Plan.TrafficStand)
			{
				Gate = Director->Gates.FindByPredicate([&Plan](const FTrafficGate& Existing) { return Existing.Stand == Plan.TrafficStand->StandTag; });
			}
			else if (SpawnDeparture(World, Site, Plan.Gate))
			{
				if (Plan.Type->AerodromeCode >= EAerodromeCode::E && Plan.Gate.ArrivalRoute)
				{
					AddEarlyExit(World, Site, Plan.Gate);
				}
				for (AActor* Actor : TArray<AActor*>({ Plan.Gate.Stand, Plan.Gate.PushRoute, Plan.Gate.TaxiRoute, Plan.Gate.ArrivalRoute, Plan.Gate.EarlyExitRoute }))
				{
					if (Actor)
					{
						Actor->Tags.Add(ParkedGateTag);
					}
				}
				Plan.Gate.Stand->SetActorLabel(FString(TEXT("Stand_")) + Plan.Name);
				Gate = &Director->Gates.AddDefaulted_GetRef();
				Gate->Stand = Plan.Gate.Stand->StandTag;
				Gate->PushbackOption = Plan.Gate.Stand->PushbackOptions[0].OptionTag;
				Gate->DepartureRoute = Plan.Gate.TaxiRoute->RouteTag;
				Gate->ArrivalRoute = Plan.Gate.ArrivalRoute ? Plan.Gate.ArrivalRoute->RouteTag : FGameplayTag();
				Gate->EarlyExitArrivalRoute = Plan.Gate.EarlyExitRoute ? Plan.Gate.EarlyExitRoute->RouteTag : FGameplayTag();
				Gate->bWideBody = Plan.Type->AerodromeCode >= EAerodromeCode::E;
				++Added;
			}
			if (Gate)
			{
				Gate->ParkedModels = Plan.Models;
				Gate->ParkedType = Plan.Type;
				Gate->ParkedAirline = Plan.Airline;
			}
		}
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.AddParkedGates: %d models on %d new gates and %d traffic gates, director has %d gates, map saved"),
			Plans.Num(), Added, Plans.Num() - Added, Director->Gates.Num());
	}

	FAutoConsoleCommand AddParkedGatesCommand(TEXT("ATC.AddParkedGates"),
		TEXT("ATC.AddParkedGates [list]: the aircraft parked in the EHAM map join the traffic (a gate each, replaced by traffic at the start); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddParkedGates));

	/** Actor tag of what ATC.AddAllStands placed: a run again replaces it. */
	const FName AllStandsTag(TEXT("ATCAllStands"));

	/**
	 * ATC.AddAllStands [list] [stand...]: every stand of the taxi network (DA_TaxiGraph_EHAM) that is no traffic gate yet
	 * becomes one (user 08-12-2026: all stands of Schiphol get traffic, not only the 33 gates). Its stand and pushback like
	 * the other gates; the taxi routes are planned live over the network, so there are no fixed ones. A parked model of the
	 * map on it becomes the gate's model. Wide-bodies on the cargo stands and where the next stand is 55 m away or more, the
	 * rest narrow-bodies. Departures by pier like ATC.AddParkedGates (B, C, H: 24; D to G: 36L; the others the shortest).
	 * New gameplay tags go into Config/Tags/ATCSimTags.ini first: then restart the editor and run it again. Saves the map
	 * (copy first in Saved/Backup_before_AllStands). "list" only logs what it would do; stand names: only those.
	 */
	void AddAllStands(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddAllStands: open %s first"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		const TArray<FString> Only = Args.FilterByPredicate([](const FString& Arg) { return Arg != TEXT("list"); });
		ATCMapSurvey::LoadWholeWorld(World);
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			Director = *It;
		}
		FSite Site;
		const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
		if (!Director || !Graph || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddAllStands: no traffic director or taxi network in the map"));
			return;
		}
		const FString Prefix = TEXT("Stand.EHAM.");
		auto LengthOf = [](const TArray<FVector>& Points)
		{
			double Length = 0.0;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				Length += FVector::Dist2D(Points[Index - 1], Points[Index]);
			}
			return Length;
		};

		// The gates of an earlier run go; the traffic gates stay, with their models
		TSet<FName> OldStands;
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			if (It->Tags.Contains(AllStandsTag))
			{
				OldStands.Add(It->StandTag.GetTagName());
			}
		}
		TSet<FString> GateStands;
		TSet<const AActor*> GateModels;
		for (const FTrafficGate& Gate : Director->Gates)
		{
			if (!OldStands.Contains(Gate.Stand.GetTagName()))
			{
				GateStands.Add(Gate.Stand.ToString().RightChop(Prefix.Len()));
				for (const AActor* Model : Gate.ParkedModels)
				{
					GateModels.Add(Model);
				}
			}
		}

		// Every stand node of the network by name (a traffic gate has a second one at the OSM spot), and the new ones
		TArray<TPair<FString, FVector>> Nodes;
		for (const FTaxiGraphNode& Node : Graph->Nodes)
		{
			const FString Name = Node.Stand.ToString();
			if (!Node.Stand.IsNone() && Name.StartsWith(Prefix))
			{
				Nodes.Emplace(Name.RightChop(Prefix.Len()), Node.Location);
			}
		}
		TMap<FString, FVector> New;
		for (const TPair<FString, FVector>& Each : Nodes)
		{
			if (!GateStands.Contains(Each.Key) && !New.Contains(Each.Key) && (Only.IsEmpty() || Only.Contains(Each.Key)))
			{
				New.Add(Each.Key, Each.Value);
			}
		}
		New.KeySort(TLess<FString>());

		// OSM refs by the network's names (letters and digits only: G1A;G1F is G1AG1F)
		auto Clean = [](const FString& Ref)
		{
			FString Out;
			for (const TCHAR Char : Ref)
			{
				if (FChar::IsAlnum(Char))
				{
					Out.AppendChar(Char);
				}
			}
			return Out;
		};
		TMap<FString, FString> RefOf;
		for (const ATCOsm::FElement* Element : Site.Osm.WithTag(TEXT("aeroway"), TEXT("parking_position")))
		{
			const FString Ref = Element->Tag(TEXT("ref"));
			if (!Ref.IsEmpty())
			{
				RefOf.Add(Clean(Ref), Ref);
			}
		}

		// The map's parked models that are no gate's model yet: the model of the nearest stand within 60 m when that one is new
		TMap<FString, TArray<TObjectPtr<AActor>>> ModelsOf;
		TMap<FString, const FParkedModelKind*> KindOf;
		int32 ModelsLeft = 0;
		for (const FParkedModel& Parked : FindParkedModels(World))
		{
			if (GateModels.Contains(Parked.Actor))
			{
				continue;
			}
			FString Nearest;
			double Best = 6000.0;
			for (const TPair<FString, FVector>& Each : Nodes)
			{
				const double Distance = FVector::Dist2D(Each.Value, Parked.Center);
				if (Distance < Best)
				{
					Best = Distance;
					Nearest = Each.Key;
				}
			}
			const FParkedModelKind* Kind = Algo::FindByPredicate(ParkedModelKinds, [&Parked](const FParkedModelKind& Entry) { return Parked.Model == Entry.Model; });
			if (!Kind || !New.Contains(Nearest))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: parked model %s (%s) at X=%.0f Y=%.0f m stays as it is: %s"), *Parked.Actor->GetActorLabel(), *Parked.Model,
					Parked.Center.X / 100.0, Parked.Center.Y / 100.0, !Kind ? TEXT("no aircraft type for it")
					: Nearest.IsEmpty() ? TEXT("no stand within 60 m") : *FString::Printf(TEXT("beside traffic gate %s"), *Nearest));
				++ModelsLeft;
				continue;
			}
			ModelsOf.FindOrAdd(Nearest).Add(Parked.Actor);
			if (!KindOf.Contains(Nearest))
			{
				KindOf.Add(Nearest, Kind);   // a second one is a copy on top of it, hidden with it
			}
		}

		// The planned departure starts where the pushback ends, nose against the push: there has to be a way over the network
		// from there to its runway, as the game plans it (a pushback onto paint that the network does not have is no use: M5, PA)
		auto DepartsFromPushEnd = [Graph, &Prefix](const FDeparture& D, const FString& Name)
		{
			if (D.Push.Num() < 2)
			{
				return false;
			}
			FTaxiPlanRequest Request;
			Request.OwnStand = FName(*(Prefix + Name));
			Request.WingspanM = D.Type ? D.Type->WingspanM : 0.f;
			const FVector2D Heading = -FVector2D(D.Push.Last() - D.Push[D.Push.Num() - 2]).GetSafeNormal();
			return ATCTaxiPlanner::PlanDeparture(*Graph, Request, D.Push.Last(), Heading, FName(*D.Runway)).IsValid();
		};
		UAircraftTypeData* const A320 = LoadType(TEXT("A320"));
		UAircraftTypeData* const B789 = LoadType(TEXT("B789"));
		struct FNewGate
		{
			FString Name;
			FDeparture Gate;
			bool bWide = false;
			TArray<TObjectPtr<AActor>> Models;
			UAircraftTypeData* ModelType = nullptr;
			FString Airline;
		};
		TArray<FNewGate> Plans;
		TArray<FString> MissingTags, NotBuilt;
		int32 Wide = 0, Cargo = 0, WithModel = 0;
		for (const TPair<FString, FVector>& Stand : New)
		{
			const FString& Name = Stand.Key;
			const FString* Ref = RefOf.Find(Name);
			if (!Ref)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddAllStands: %s: not in the OSM data, no gate"), *Name);
				NotBuilt.Add(Name);
				continue;
			}
			// The way it stands: by the map's data, unless the network's lead-in line comes onto the stand more than 25 degrees
			// another way (E3: the data says south, its painted line and parked model point south-east): then by that line, and
			// when there is no pushback that way no gate (the data is not to be trusted there)
			FString StandRef = *Ref;
			FStandSpot Spot;
			if (!FindStand(Site, *Ref, Spot))
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddAllStands: %s (OSM %s): no lead-in line found, no gate"), *Name, **Ref);
				NotBuilt.Add(Name);
				continue;
			}
			// Its depth: from where the lead-in line leaves the taxilane to the nose stop. A parked aircraft's tail stands its
			// length less than that behind the taxilane (P10: a 787 on 53 m stood on it and an A330 taxiing by hit it,
			// 08-12-2026): under 55 m no gate, wide-bodies only from 100 m
			const double Depth = FVector::Dist2D(Spot.NoseStop, Spot.TailEnd);
			if (Depth < 5500.0)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddAllStands: %s (OSM %s): only %.0f m deep, a parked tail would stand on the taxilane behind it, no gate"), *Name, **Ref, Depth / 100.0);
				NotBuilt.Add(Name);
				continue;
			}
			const int32 StandNode = Graph->FindStand(FName(*(Prefix + Name)));
			if (StandNode != INDEX_NONE)
			{
				const FVector2D DataWay = FVector2D(Spot.Direction).GetSafeNormal();
				FVector2D LineWay = FVector2D::ZeroVector;
				for (const int32 EdgeIndex : Graph->Nodes[StandNode].Edges)
				{
					const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
					if (Edge.Kind != ETaxiEdgeKind::LeadIn || Edge.Points.Num() < 2 || Edge.LengthCm < 500.f)
					{
						continue;
					}
					// Onto the node: from a point at least 5 m before it
					TArray<FVector> Points = Edge.Points;
					if (Edge.A == StandNode)
					{
						Algo::Reverse(Points);
					}
					int32 From = Points.Num() - 2;
					while (From > 0 && FVector::Dist2D(Points[From], Points.Last()) < 500.0)
					{
						--From;
					}
					// The line one way or the other (the node can be at either end of it): the way nearest to the data's
					const FVector2D Into = FVector2D(Points.Last() - Points[From]).GetSafeNormal();
					for (const FVector2D& Way : { Into, -Into })
					{
						if (LineWay.IsZero() || FVector2D::DotProduct(Way, DataWay) > FVector2D::DotProduct(LineWay, DataWay))
						{
							LineWay = Way;
						}
					}
				}
				if (!LineWay.IsZero() && FVector2D::DotProduct(LineWay, DataWay) < FMath::Cos(FMath::DegreesToRadians(25.f)))
				{
					const FVector Nose = Graph->Nodes[StandNode].Location;
					StandRef = FString::Printf(TEXT("#%.0f,%.0f,%.1f"), Nose.X, Nose.Y, FMath::RadiansToDegrees(FMath::Atan2(LineWay.Y, LineWay.X)));
					UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: %s: its data points %.0f degrees off the lead-in line of the network, placed along that line (%s)"), *Name,
						FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(FVector2D::DotProduct(LineWay, DataWay), -1.0, 1.0))), *StandRef);
				}
			}

			// Room: the next stand of another name; one within 30 m overlaps this one (the director uses one of them at a time)
			double Room = TNumericLimits<double>::Max();
			for (const TPair<FString, FVector>& Other : Nodes)
			{
				const double Distance = FVector::Dist2D(Other.Value, Stand.Value);
				if (Other.Key != Name && Distance >= 3000.0)
				{
					Room = FMath::Min(Room, Distance);
				}
			}
			const bool bCargo = Director->CargoStands.ContainsByPredicate([&Name, &Prefix](const FString& Start) { return (Prefix + Name).StartsWith(Start); });
			FNewGate Plan;
			Plan.Name = Name;
			Plan.Models = ModelsOf.FindRef(Name);
			const FParkedModelKind* Kind = KindOf.FindRef(Name);
			Plan.ModelType = Kind ? LoadType(Kind->ICAO) : nullptr;
			Plan.Airline = Kind ? Kind->Airline : TEXT("");
			Plan.bWide = (Plan.ModelType ? Plan.ModelType->AerodromeCode >= EAerodromeCode::E : bCargo || Room >= 5500.0) && Depth >= 10000.0;
			UAircraftTypeData* Type = Plan.ModelType ? Plan.ModelType : Plan.bWide ? B789 : A320;

			// Departures by pier like the traffic gates, the other runway only when there is no way; other stands the shortest
			const FString Pier = Name.Left(1);
			const FString Preferred = Pier == TEXT("B") || Pier == TEXT("C") || Pier == TEXT("H") ? TEXT("24")
				: Pier == TEXT("D") || Pier == TEXT("E") || Pier == TEXT("F") || Pier == TEXT("G") ? TEXT("36L") : TEXT("");
			double Best = 0.0;
			for (const TCHAR* Runway : { TEXT("36L"), TEXT("24") })
			{
				FDeparture D = MakeGate(Name, Runway, TEXT("27"), Type);
				D.StandRef = StandRef;
				const double Score = BuildDeparture(Site, D) && DepartsFromPushEnd(D, Name) ? LengthOf(D.Taxi) * (Preferred.IsEmpty() || Preferred == Runway ? 1.0 : 1000.0) : 0.0;
				if (Score > 0.0 && (Best == 0.0 || Score < Best))
				{
					Best = Score;
					Plan.Gate = D;
				}
			}
			if (Best == 0.0 || Plan.Gate.Push.Num() < 2)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.AddAllStands: %s (OSM %s): no pushback with a way over the taxi network to 24 or 36L, no gate"), *Name, **Ref);
				NotBuilt.Add(Name);
				continue;
			}
			for (const TCHAR* Ending : { TEXT("Pushback"), TEXT("Rwy24"), TEXT("Rwy36C"), TEXT("Rwy36L"), TEXT("Arr27"), TEXT("Arr06"), TEXT("Arr18C"), TEXT("Arr18R"), TEXT("Arr18L") })
			{
				MissingTags.Add(FString::Printf(TEXT("Route.EHAM.%s.%s"), *Name, Ending));
			}
			MissingTags.Add(Prefix + Name);
			UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: %s (OSM %s): %s%s gate, %.0f m deep, room %.0f m, departs %s, push back facing %s%s"), *Name, **Ref,
				Plan.bWide ? TEXT("wide-body") : TEXT("narrow-body"), bCargo ? TEXT(" cargo") : TEXT(""), Depth / 100.0, FMath::Min(Room, 99999.0) / 100.0, *Plan.Gate.Runway,
				*Plan.Gate.Face, Plan.ModelType ? *FString::Printf(TEXT(", parked model %s %s (%d)"), *Plan.ModelType->ICAOType.ToString(), *Plan.Airline, Plan.Models.Num()) : TEXT(""));
			Wide += Plan.bWide ? 1 : 0;
			Cargo += bCargo ? 1 : 0;
			WithModel += Plan.ModelType ? 1 : 0;
			Plans.Add(Plan);
		}
		MissingTags.RemoveAll([](const FString& Name) { return UGameplayTagsManager::Get().RequestGameplayTag(FName(*Name), false).IsValid(); });
		UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: %d new gates (%d wide-body, %d cargo, %d with a parked model), %d stands without a gate%s%s; %d parked models stay as they are; %d tags missing"),
			Plans.Num(), Wide, Cargo, WithModel, NotBuilt.Num(), NotBuilt.Num() > 0 ? TEXT(": ") : TEXT(""), *FString::Join(NotBuilt, TEXT(" ")), ModelsLeft, MissingTags.Num());
		if (bListOnly)
		{
			return;
		}
		if (MissingTags.Num() > 0)
		{
			const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
			const FString Ini = Plugin.IsValid() ? Plugin->GetBaseDir() / TEXT("Config") / TEXT("Tags") / TEXT("ATCSimTags.ini") : FString();
			FString Lines;
			for (const FString& Name : MissingTags)
			{
				Lines += FString::Printf(TEXT("GameplayTagList=(Tag=\"%s\",DevComment=\"Schiphol stand made a gate by ATC.AddAllStands\")\n"), *Name);
			}
			FFileHelper::SaveStringToFile(Lines, *Ini, FFileHelper::EEncodingOptions::ForceAnsi, &IFileManager::Get(), FILEWRITE_Append);
			UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: %d new tags in %s; restart the editor and run ATC.AddAllStands again (map not changed)"), MissingTags.Num(), *Ini);
			return;
		}

		const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
		const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_AllStands") / FPaths::GetCleanFilename(MapFile);
		if (!FPaths::FileExists(Backup))
		{
			IFileManager::Get().Copy(*Backup, *MapFile);
			UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: map backup %s"), *Backup);
		}

		// An earlier run: its stands, pushbacks and gates go
		TArray<AActor*> Old;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (It->Tags.Contains(AllStandsTag))
			{
				Old.Add(*It);
			}
		}
		for (AActor* Actor : Old)
		{
			World->EditorDestroyActor(Actor, true);
		}
		Director->Modify();
		Director->Gates.RemoveAll([&OldStands](const FTrafficGate& Gate) { return OldStands.Contains(Gate.Stand.GetTagName()); });

		UBlueprint* StandBlueprint = LoadObject<UBlueprint>(nullptr, TEXT("/ATCSim/Blueprints/BP_Stand.BP_Stand"));
		UClass* StandClass = StandBlueprint && StandBlueprint->GeneratedClass ? StandBlueprint->GeneratedClass.Get() : AStand::StaticClass();
		for (FNewGate& Plan : Plans)
		{
			FDeparture& D = Plan.Gate;
			D.PushRoute = SpawnRoute(World, D.PushRouteTag, D.Push);
			D.PushRoute->bShowLights = false;
			D.PushRoute->Tags.Add(AllStandsTag);
			D.PushRoute->RerunConstructionScripts();
			D.Stand = World->SpawnActor<AStand>(StandClass, D.Parking);
			D.Stand->StandTag = Tag(D.StandTag);
			FPushbackOption Option;
			Option.OptionTag = Tag(FName(FString(TEXT("Pushback.Face")) + D.Face));
			Option.Route = D.PushRoute;
			Option.Phraseology = FText::FromString(FString::Printf(TEXT("push back approved, face %s"), *D.Face.ToLower()));
			D.Stand->PushbackOptions = { Option };
			D.Stand->SetActorLabel(FString(TEXT("Stand_")) + Plan.Name);
			D.Stand->SetFolderPath(TEXT("ATC"));
			D.Stand->Tags.Add(SetupTag);
			D.Stand->Tags.Add(AllStandsTag);

			FTrafficGate& Gate = Director->Gates.AddDefaulted_GetRef();
			Gate.Stand = D.Stand->StandTag;
			Gate.PushbackOption = Option.OptionTag;
			Gate.DepartureRoute = Tag(D.TaxiRouteTag);
			Gate.ArrivalRoute = Tag(D.ArrivalRouteTag);
			Gate.bWideBody = Plan.bWide;
			Gate.ParkedModels = Plan.Models;
			Gate.ParkedType = Plan.ModelType;
			Gate.ParkedAirline = Plan.Airline;
		}
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.AddAllStands: %d new gates placed, director has %d gates, map saved"), Plans.Num(), Director->Gates.Num());
	}

	FAutoConsoleCommand AddAllStandsCommand(TEXT("ATC.AddAllStands"),
		TEXT("ATC.AddAllStands [list] [stand...]: every stand of the taxi network becomes a traffic gate (stand + pushback, routes planned live); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddAllStands));

	/** ATC.SetupEHAM: the gates of EHAMGates with pushback, departure and arrival routes over the painted lines, traffic and scenarios. */
	void SetupEHAM(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupEHAM: open %s first"), *MapPackage);
			return;
		}
		BackupMapOnce(MapPackage);
		FSite Site;
		if (!MakeEHAMSite(World, Site))
		{
			return;
		}
		RemoveSetupActors(World);

		UAircraftTypeData* B789 = LoadType(TEXT("B789"));
		UAircraftTypeData* A320 = LoadType(TEXT("A320"));

		// A gate that does not work is left out; G7 and G4 carry the morning scenario and must work
		TArray<FDeparture> Departures;
		for (const FGatePlan& Plan : EHAMGates)
		{
			FDeparture D = MakeGate(Plan.Ref, Plan.Departure, Plan.Arrival, Plan.bWideBody ? B789 : A320);
			if (!BuildDeparture(Site, D))
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.SetupEHAM: gate %s left out (no departure route)"), Plan.Ref);
				continue;
			}
			if (!BuildArrival(Site, D))
			{
				D.Arrival.Reset();
				D.ArrivalRouteTag = NAME_None;
			}
			if (SpawnDeparture(World, Site, D))
			{
				if (Plan.bWideBody && D.ArrivalRoute)
				{
					AddEarlyExit(World, Site, D);
				}
				Departures.Add(D);
			}
		}
		const FDeparture* Klm =Departures.FindByPredicate([](const FDeparture& D) { return D.StandRef == TEXT("G7"); });
		const FDeparture* Ezy = Departures.FindByPredicate([](const FDeparture& D) { return D.StandRef == TEXT("G4"); });
		if (!Klm || !Ezy)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.SetupEHAM: G7 or G4 failed, map not saved"));
			return;
		}
		PlotSite(Site, Departures, TEXT("eham_routes"));
		UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);

		// Scenario: two departures in the morning peak, seen from Tower Centrum
		UBlueprint* AircraftBlueprint = LoadObject<UBlueprint>(nullptr, TEXT("/ATCSim/Blueprints/BP_Aircraft_Base.BP_Aircraft_Base"));
		UScenarioData* Scenario = GetOrCreateAsset<UScenarioData>(TEXT("/Game/Scenarios"), TEXT("DA_Scenario_EHAM_Ochtendpiek"));
		Scenario->Title = FText::FromString(TEXT("Schiphol ochtendpiek: G7 naar de Polderbaan, G4 naar de Kaagbaan"));
		Scenario->Airport = TSoftObjectPtr<UAirportData>(FSoftObjectPath(TEXT("/Game/Airports/EHAM/Data/DA_Airport_EHAM.DA_Airport_EHAM")));
		Scenario->TowerPosition = Tag(TEXT("Tower.EHAM.Centrum"));
		Scenario->StartTimeUTC = FDateTime(2026, 10, 13, 7, 10, 0);
		Scenario->Weather = TSoftObjectPtr<UWeatherPresetData>(FSoftObjectPath(TEXT("/Game/Environment/Weather/DA_Weather_Clear.DA_Weather_Clear")));

		auto Entry = [AircraftBlueprint](const TCHAR* Callsign, UAircraftTypeData* Type, const FDeparture& D)
		{
			FScenarioAircraft Result;
			Result.Callsign = Callsign;
			Result.Type = Type;
			Result.AircraftClass = TSoftClassPtr<AATCAircraft>(FSoftObjectPath(AircraftBlueprint ? AircraftBlueprint->GeneratedClass.Get() : AATCAircraft::StaticClass()));
			Result.Stand = Tag(D.StandTag);
			Result.TaxiRoute = Tag(D.TaxiRouteTag);
			return Result;
		};
		Scenario->Aircraft = { Entry(TEXT("KLM1023"), B789, *Klm), Entry(TEXT("EZY45LK"), A320, *Ezy) };
		// Only the pushbacks are scripted: crossing and line-up clearances are the controller's job (ATC.Cmd <callsign> Continue)
		Scenario->Events = {
			Event(5.f, TEXT("KLM1023"), TEXT("Cmd.Pushback"), FString(TEXT("Pushback.Face")) + Klm->Face),
			Event(40.f, TEXT("EZY45LK"), TEXT("Cmd.Pushback"), FString(TEXT("Pushback.Face")) + Ezy->Face) };
		UEditorLoadingAndSavingUtils::SavePackages({ Scenario->GetPackage() }, false);
		UE_LOG(LogATC, Display, TEXT("ATC.SetupEHAM: done (%d gates, scenario %s)"), Departures.Num(), *Scenario->GetName());
		AddEHAMTraffic(World);
	}

	FAutoConsoleCommand SetupEHAMCommand(TEXT("ATC.SetupEHAM"),
		TEXT("Place stands G7/G4 and their pushback and taxi routes in the EHAM map (over the painted lines) and make the EHAM scenario"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&SetupEHAM));

	/**
	 * A new arrival (Far, from another runway exit) until it meets Own off the runway (both along the same line for 30 m),
	 * then Own's way onto the stand; the small sideways difference runs out over the next 30 m. False: they never meet.
	 */
	bool MergeIntoRoute(const TArray<FVector>& Arrival, const ATaxiRoute* Own, const FMapRunway& Runway, TArray<FVector>& OutPoints)
	{
		auto Resample = [](const TArray<FVector>& Line, double Step)
		{
			TArray<FVector> Out;
			double Next = 0.0;
			for (int32 Index = 1; Index < Line.Num(); ++Index)
			{
				const double Length = FVector::Dist(Line[Index - 1], Line[Index]);
				double At = Next;
				for (; At < Length; At += Step)
				{
					Out.Add(FMath::Lerp(Line[Index - 1], Line[Index], At / Length));
				}
				Next = At - Length;
			}
			if (Line.Num() > 0)
			{
				Out.Add(Line.Last());
			}
			return Out;
		};
		constexpr double Step = 200.0;
		TArray<FVector> Far = Resample(Arrival, Step);
		TArray<FVector> Near;
		for (float Distance = 0.f; Distance < Own->GetLength(); Distance += float(Step))
		{
			Near.Add(Own->GetLocationAt(Distance));
		}
		auto DirectionAt = [](const TArray<FVector>& Line, int32 Index)
		{
			const FVector Way = Line[FMath::Min(Index + 1, Line.Num() - 1)] - Line[FMath::Max(Index - 1, 0)];
			return Way.GetSafeNormal2D();
		};
		int32 MergeFar = INDEX_NONE, MergeNear = INDEX_NONE;
		for (int32 Index = 1; Index + 20 < Far.Num() && MergeFar == INDEX_NONE; ++Index)
		{
			double Along, Side;
			Runway.Locate(Far[Index], Along, Side);
			if (Side < Runway.HalfWidthCm + 6000.0)
			{
				continue;   // still on or beside the runway
			}
			int32 Closest = INDEX_NONE;
			double BestDistance = 150.0;
			for (int32 Other = 0; Other < Near.Num(); ++Other)
			{
				const double Distance = FVector::Dist2D(Far[Index], Near[Other]);
				if (Distance < BestDistance && (DirectionAt(Far, Index) | DirectionAt(Near, Other)) > 0.995)
				{
					BestDistance = Distance;
					Closest = Other;
				}
			}
			bool bSame = Closest != INDEX_NONE && Closest + 16 < Near.Num();
			for (int32 Ahead = 1; Ahead <= 15 && bSame; ++Ahead)
			{
				double Best = 1e9;
				for (int32 Other = FMath::Max(0, Closest + Ahead - 2); Other <= FMath::Min(Near.Num() - 1, Closest + Ahead + 2); ++Other)
				{
					Best = FMath::Min(Best, FVector::Dist2D(Far[Index + Ahead], Near[Other]));
				}
				bSame = Best < 150.0;
			}
			if (bSame)
			{
				MergeFar = Index;
				MergeNear = Closest;
			}
		}
		if (MergeFar == INDEX_NONE)
		{
			return false;
		}

		// The new way to there, then the gate's own; the small sideways difference runs out over the next 30 m
		OutPoints = TArray<FVector>(Far.GetData(), MergeFar + 1);
		const FVector Offset = Far[MergeFar] - Near[MergeNear];
		for (int32 Other = MergeNear + 1; Other < Near.Num(); ++Other)
		{
			const double Ran = (Other - MergeNear) * Step;
			const double Fade = 1.0 - FMath::SmoothStep(0.0, 3000.0, Ran);
			OutPoints.Add(Near[Other] + Offset * Fade);
		}
		OutPoints.Add(Own->GetLocationAt(Own->GetLength()));
		return true;
	}

	/**
	 * ATC.AddLateExits [list]: every narrow-body gate gets a second arrival on 27 over the far exit the wide-bodies take
	 * (Route.EHAM.<gate>.Late.Arr27). When its own exit is taken a landing rolls on to that one (user 24-11-2026: "if the
	 * exit is full, roll on to the next one or take one earlier; both full: go around"). The route runs from the far exit
	 * to where it meets the gate's own arrival, and from there along that one to the stand; the rest of the map stays as it
	 * is. Afterwards ATC.CheckRoutes (touchdown point and runway data of the new routes). "list": only says what it would do.
	 * ATC.AddEndExits [list]: the same for every gate over the last exit at the end of 27 (Route.EHAM.<gate>.End.Arr27,
	 * user 01-12-2026: "when both exits are used let the plane roll fast to the end").
	 */
	void AddExitRoutes(const TArray<FString>& Args, bool bEnd)
	{
		const TCHAR* Cmd = bEnd ? TEXT("ATC.AddEndExits") : TEXT("ATC.AddLateExits");
		const FString Infix = bEnd ? TEXT(".End.") : TEXT(".Late.");
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		FSite Site;
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("%s: open %s first"), Cmd, *MapPackage);
			return;
		}
		const bool bListOnly = Args.Num() > 0 && Args[0] == TEXT("list");
		ATCMapSurvey::LoadWholeWorld(World);
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			Director = *It;
		}
		if (!Director || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("%s: no traffic director in the map (ATC.SetupEHAM first)"), Cmd);
			return;
		}
		if (!bListOnly)
		{
			const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const FString Backup = FPaths::ProjectSavedDir() / (bEnd ? TEXT("Backup_before_EndExits") : TEXT("Backup_before_LateExits")) / FPaths::GetCleanFilename(MapFile);
			if (!FPaths::FileExists(Backup))
			{
				IFileManager::Get().Copy(*Backup, *MapFile);
				UE_LOG(LogATC, Display, TEXT("%s: map backup %s"), Cmd, *Backup);
			}
		}

		// An earlier run's routes
		TMap<FString, ATaxiRoute*> Routes;
		TMap<FString, const AStand*> Stands;
		TArray<AActor*> Old;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			const FString Tag = It->RouteTag.ToString();
			if (Tag.Contains(Infix))
			{
				Old.Add(*It);
			}
			else
			{
				Routes.Add(Tag, *It);
			}
		}
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			Stands.Add(It->StandTag.ToString(), *It);
		}
		if (!bListOnly)
		{
			for (AActor* Actor : Old)
			{
				World->EditorDestroyActor(Actor, true);
			}
			Director->Modify();
		}

		const FMapRunway* Runway27 = Site.Runways.FindByPredicate([](const FMapRunway& Runway) { return Runway.Ref.Contains(TEXT("27")); });
		int32 Added = 0, Failed = 0;
		for (FTrafficGate& Gate : Director->Gates)
		{
			const FString Name = Gate.Stand.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len());
			ATaxiRoute* const* Own = Routes.Find(Gate.ArrivalRoute.ToString());
			const AStand* const* Stand = Stands.Find(Gate.Stand.ToString());
			if ((Gate.bWideBody && !bEnd) || !Own || !Stand || !Gate.ArrivalRoute.ToString().EndsWith(TEXT(".Arr27")) || !Runway27)
			{
				continue;
			}
			UAircraftTypeData* Type = !Gate.ParkedType.IsNull() ? Gate.ParkedType.LoadSynchronous() : LoadType(TEXT("A320"));
			if (!Type)
			{
				continue;
			}
			const FTransform Parking = (*Stand)->GetParkingTransform();
			const FVector Direction = Parking.GetRotation().GetForwardVector().GetSafeNormal2D();
			const FVector Nose = Parking.GetLocation() + Direction * Type->GetWheelbaseCm();
			FDeparture D = MakeGate(Name, Gate.DepartureRoute.ToString().RightChop(FString::Printf(TEXT("Route.EHAM.%s.Rwy"), *Name).Len()), TEXT("27"), Type);
			D.StandRef = FString::Printf(TEXT("#%.1f,%.1f,%.2f"), Nose.X, Nose.Y, Direction.Rotation().Yaw);
			D.bLateExit = !bEnd;
			D.bEndExit = bEnd;
			D.ArrivalRouteTag = FName(*FString::Printf(TEXT("Route.EHAM.%s%sArr27"), *Name, *Infix));
			if (!UGameplayTagsManager::Get().RequestGameplayTag(D.ArrivalRouteTag, false).IsValid())
			{
				UE_LOG(LogATC, Warning, TEXT("%s: tag %s is not in Config/Tags/ATCSimTags.ini"), Cmd, *D.ArrivalRouteTag.ToString());
				++Failed;
				continue;
			}
			if (!BuildArrival(Site, D))
			{
				UE_LOG(LogATC, Warning, TEXT("%s: %s: no arrival over the %s exit"), Cmd, *Name, bEnd ? TEXT("end") : TEXT("far"));
				++Failed;
				continue;
			}

			TArray<FVector> Points;
			if (!MergeIntoRoute(D.Arrival, *Own, *Runway27, Points))
			{
				UE_LOG(LogATC, Warning, TEXT("%s: %s: the way from the exit never meets its own arrival"), Cmd, *Name);
				++Failed;
				continue;
			}
			UE_LOG(LogATC, Display, TEXT("%s: %s: over the %s exit, meets %s, %.0f m in all (own arrival %.0f m)"), Cmd, *Name, bEnd ? TEXT("end") : TEXT("far"),
				*Gate.ArrivalRoute.ToString(), Points.Num() * 2.0, (*Own)->GetLength() / 100.0);
			++Added;
			if (bListOnly)
			{
				continue;
			}

			ATaxiRoute* Route = SpawnRoute(World, D.ArrivalRouteTag, ATCMapSurvey::Simplify(Points, 15.f));
			for (const FSpeedZone& Zone : (*Own)->SpeedZones)
			{
				FSpeedZone& Copy = Route->SpeedZones.Add_GetRef(Zone);
				Copy.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, (*Own)->GetLocationAt(Zone.StartDistance));
				Copy.EndDistance = Route->GetLength();
			}
			D.ArrivalRunwayIndex = INDEX_NONE;
			FVector RunwayStart, RunwayDirection;
			FindTakeoff(Site, D.ArrivalRunway, RunwayStart, RunwayDirection, D.ArrivalRunwayIndex);
			AddRunwayStops(Site, D, Route, true);
			Route->RerunConstructionScripts();
			(bEnd ? Gate.EndExitArrivalRoute : Gate.LateExitArrivalRoute) = Route->RouteTag;
		}
		if (!bListOnly)
		{
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		}
		UE_LOG(LogATC, Display, TEXT("%s: %d gates got a route over the %s exit, %d could not%s"), Cmd, Added, bEnd ? TEXT("end") : TEXT("far"), Failed, bListOnly ? TEXT(" (list only)") : TEXT(", map saved"));
	}

	void AddLateExits(const TArray<FString>& Args) { AddExitRoutes(Args, false); }
	void AddEndExits(const TArray<FString>& Args) { AddExitRoutes(Args, true); }

	FAutoConsoleCommand AddLateExitsCommand(TEXT("ATC.AddLateExits"),
		TEXT("ATC.AddLateExits [list]: give every narrow-body gate a second 27 arrival over the far exit, to roll on to when its own exit is taken; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddLateExits));

	FAutoConsoleCommand AddEndExitsCommand(TEXT("ATC.AddEndExits"),
		TEXT("ATC.AddEndExits [list]: give every gate an arrival over the last exit at the end of 27, to roll on to when its other exits are taken; saves the map (then ATC.CheckRoutes)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddEndExits));

	/**
	 * ATC.AddRunwayRoutes <Rwy<new>:<now> | Arr<new>>... [list]: routes for another runway combination (user 30-11-2026: the
	 * runways change with the wind), for the gates that are there, without touching their routes:
	 *   Rwy36C:24  every gate that departs from 24 now also gets Route.EHAM.<gate>.Rwy36C, starting where its pushback ends;
	 *   Arr06      every gate with an arrival gets Route.EHAM.<gate>.Arr06, from the exit of 06 to where it meets its own
	 *              arrival, and from there along that one onto the stand.
	 * The traffic director picks them by the wind (ATrafficDirector::RunwayCombinations). Tags must be in ATCSimTags.ini.
	 * Afterwards ATC.CheckRoutes (runway data of the new routes). "list": only says what it would do.
	 */
	void AddRunwayRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		FSite Site;
		if (!World || World->GetOutermost()->GetName() != MapPackage || Args.Num() == 0)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddRunwayRoutes Rwy<new>:<now>... Arr<new>... [list] (open %s first)"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Contains(TEXT("list"));
		struct FNewDeparture { FString Runway, Now, Fallback; };
		TArray<FNewDeparture> NewDepartures;   // "Rwy36C:24/36L": 36C for the gates that depart from 24 now, else 36L
		TArray<FString> NewArrivals, FarExitArrivals;
		for (const FString& Arg : Args)
		{
			FString New, Rest, Now, Fallback;
			if (Arg.StartsWith(TEXT("Rwy")) && Arg.RightChop(3).Split(TEXT(":"), &New, &Rest))
			{
				if (!Rest.Split(TEXT("/"), &Now, &Fallback))
				{
					Now = Rest;
				}
				NewDepartures.Add({ New, Now, Fallback });
			}
			else if (Arg.StartsWith(TEXT("Arr")))
			{
				// "Arr06:far": the narrow-bodies over the far exit too (on 06 their own is a right-angled one: 21 m turns on
				// the runway at walking pace, the next landing went around, 30-11-2026)
				FString Runway = Arg.RightChop(3), Option;
				if (Runway.Split(TEXT(":"), &Runway, &Option) && Option == TEXT("far"))
				{
					FarExitArrivals.Add(Runway);
				}
				NewArrivals.Add(Runway);
			}
		}
		ATCMapSurvey::LoadWholeWorld(World);
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			Director = *It;
		}
		if (!Director || !MakeEHAMSite(World, Site))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.AddRunwayRoutes: no traffic director in the map (ATC.SetupEHAM first)"));
			return;
		}
		if (!bListOnly)
		{
			const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_RunwayRoutes") / FPaths::GetCleanFilename(MapFile);
			if (!FPaths::FileExists(Backup))
			{
				IFileManager::Get().Copy(*Backup, *MapFile);
				UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: map backup %s"), *Backup);
			}
		}
		TMap<FString, ATaxiRoute*> Routes;
		TMap<FString, const AStand*> Stands;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			Routes.Add(It->RouteTag.ToString(), *It);
		}
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			Stands.Add(It->StandTag.ToString(), *It);
		}
		auto Replace = [&](const FName& RouteTag)
		{
			if (ATaxiRoute* const* Old = Routes.Find(RouteTag.ToString()); Old && !bListOnly)
			{
				World->EditorDestroyActor(*Old, true);
			}
			return UGameplayTagsManager::Get().RequestGameplayTag(RouteTag, false).IsValid();
		};
		if (!bListOnly)
		{
			Director->Modify();
		}

		int32 Added = 0, Failed = 0;
		TMap<FString, int32> PerRunway;
		TArray<FDeparture> Plotted;
		for (const FTrafficGate& Gate : Director->Gates)
		{
			const FString Name = Gate.Stand.ToString().RightChop(FString(TEXT("Stand.EHAM.")).Len());
			const AStand* const* Stand = Stands.Find(Gate.Stand.ToString());
			UAircraftTypeData* Type = !Gate.ParkedType.IsNull() ? Gate.ParkedType.LoadSynchronous() : LoadType(Gate.bWideBody ? TEXT("B789") : TEXT("A320"));
			if (!Stand || !Type)
			{
				continue;
			}
			const FTransform Parking = (*Stand)->GetParkingTransform();
			const FVector Direction = Parking.GetRotation().GetForwardVector().GetSafeNormal2D();
			const FVector Nose = Parking.GetLocation() + Direction * Type->GetWheelbaseCm();
			const FString Spot = FString::Printf(TEXT("#%.1f,%.1f,%.2f"), Nose.X, Nose.Y, Direction.Rotation().Yaw);
			const FString Departure = Gate.DepartureRoute.ToString();
			const FString Own = Departure.Mid(Departure.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4);

			// Departures: from the end of its pushback, nose the way the tug leaves it
			const ATaxiRoute* Push = (*Stand)->FindPushbackRoute(Gate.PushbackOption);
			for (const FNewDeparture& Runway : NewDepartures)
			{
				if (Own != Runway.Now || !Push || Push->GetLength() < 300.f)
				{
					continue;
				}
				// The new runway; when there is no good way there, the other departure runway of that combination
				FDeparture D;
				bool bBuilt = false;
				for (const FString& Try : { Runway.Runway, Runway.Fallback })
				{
					if (Try.IsEmpty() || bBuilt)
					{
						continue;
					}
					D = MakeGate(Name, Try, FString(), Type);
					D.StandRef = Spot;
					D.bFromPushEnd = true;
					D.PushEnd = Push->GetLocationAt(Push->GetLength());
					D.PushEndHeading = FVector2D(D.PushEnd - Push->GetLocationAt(Push->GetLength() - 200.f)).GetSafeNormal() * -1.0;
					if (ATaxiRoute* const* OwnWay = Routes.Find(Gate.DepartureRoute.ToString()))
					{
						for (float Distance = 0.f; Distance < FMath::Min((*OwnWay)->GetLength() - 5000.f, 120000.f); Distance += 1000.f)
						{
							D.TaxiPrefix.Add((*OwnWay)->GetLocationAt(Distance));
						}
					}
					if (!Replace(D.TaxiRouteTag))
					{
						UE_LOG(LogATC, Warning, TEXT("ATC.AddRunwayRoutes: tag %s is not in Config/Tags/ATCSimTags.ini"), *D.TaxiRouteTag.ToString());
						continue;
					}
					bBuilt = BuildDeparture(Site, D);
					if (!bBuilt)
					{
						UE_LOG(LogATC, Warning, TEXT("ATC.AddRunwayRoutes: %s: no way to %s"), *Name, *Try);
					}
				}
				if (!bBuilt)
				{
					++Failed;
					continue;
				}
				double Length = 0.0;
				for (int32 Index = 1; Index < D.Taxi.Num(); ++Index)
				{
					Length += FVector::Dist2D(D.Taxi[Index - 1], D.Taxi[Index]);
				}
				UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: %s -> %s %.0f m"), *Name, *D.Runway, Length / 100.0);
				++Added;
				++PerRunway.FindOrAdd(TEXT("Rwy") + D.Runway);
				Plotted.Add(D);
				if (bListOnly)
				{
					continue;
				}
				ATaxiRoute* Route = SpawnRoute(World, D.TaxiRouteTag, D.Taxi);
				FSpeedZone Apron;
				Apron.StartDistance = 0.f;
				Apron.EndDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, D.ApronEnd);
				Apron.MaxSpeedKt = 10.f;
				Route->SpeedZones = { Apron };
				AddRunwayStops(Site, D, Route);
				Route->RerunConstructionScripts();
			}

			// Arrivals: from the new runway's exit until it meets the gate's own arrival, then along that one
			ATaxiRoute* const* OwnArrival = Routes.Find(Gate.ArrivalRoute.ToString());
			for (const FString& Runway : NewArrivals)
			{
				if (!OwnArrival || Gate.ArrivalRoute.ToString().EndsWith(TEXT(".Arr") + Runway))
				{
					continue;
				}
				FDeparture D = MakeGate(Name, Own, Runway, Type);
				D.StandRef = Spot;
				D.bLateExit = !Gate.bWideBody && FarExitArrivals.Contains(Runway);
				if (!Replace(D.ArrivalRouteTag))
				{
					UE_LOG(LogATC, Warning, TEXT("ATC.AddRunwayRoutes: tag %s is not in Config/Tags/ATCSimTags.ini"), *D.ArrivalRouteTag.ToString());
					++Failed;
					continue;
				}
				bool bBuilt = BuildArrival(Site, D);
				if (!bBuilt)
				{
					// Where two painted curves cross (an S between parallel taxiways) one of them counts as an edge line
					// (30-11-2026: every 18C arrival to the D-G piers, at -1431 -204 m); the old routes run there too
					D.Arrival.Reset();
					D.SideLineLimitCm = 4000.f;
					bBuilt = BuildArrival(Site, D);
					UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: %s <- %s: %s with up to 40 m on a line that counts as an edge line"), *Name, *Runway,
						bBuilt ? TEXT("built") : TEXT("not even"));
				}
				// Another exit: a narrow-body gate over the far one, a wide-body gate over the early one (an exit that leads the
				// other way makes the taxi-in turn round somewhere)
				for (const bool bOther : { true, false })
				{
					if (bBuilt || !bOther)
					{
						continue;
					}
					D.Arrival.Reset();
					D.SideLineLimitCm = 1000.f;
					D.bLateExit = !Gate.bWideBody;
					D.bEarlyExit = Gate.bWideBody;
					bBuilt = BuildArrival(Site, D);
					UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: %s <- %s over the %s exit: %s"), *Name, *Runway, Gate.bWideBody ? TEXT("early") : TEXT("far"),
						bBuilt ? TEXT("built") : TEXT("no"));
				}
				if (!bBuilt)
				{
					UE_LOG(LogATC, Warning, TEXT("ATC.AddRunwayRoutes: %s: no arrival from %s"), *Name, *Runway);
					++Failed;
					continue;
				}
				FVector LandingStart, LandingDirection;
				if (!FindTakeoff(Site, Runway, LandingStart, LandingDirection, D.ArrivalRunwayIndex))
				{
					++Failed;
					continue;
				}
				const FMapRunway& Landing = Site.Runways[D.ArrivalRunwayIndex];
				TArray<FVector> Points;
				const bool bMerged = MergeIntoRoute(D.Arrival, *OwnArrival, Landing, Points);
				if (!bMerged)
				{
					Points = D.Arrival;
				}
				double Length = 0.0;
				for (int32 Index = 1; Index < Points.Num(); ++Index)
				{
					Length += FVector::Dist2D(Points[Index - 1], Points[Index]);
				}
				UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: %s <- %s %.0f m%s"), *Name, *Runway, Length / 100.0,
					bMerged ? TEXT(", the last part along its own arrival") : TEXT(", its own way onto the stand"));
				++Added;
				++PerRunway.FindOrAdd(TEXT("Arr") + Runway);
				{
					FDeparture& Shown = Plotted.Add_GetRef(D);
					Shown.Taxi.Reset();
					Shown.Arrival = Points;
				}
				if (bListOnly)
				{
					continue;
				}
				ATaxiRoute* Route = SpawnRoute(World, D.ArrivalRouteTag, ATCMapSurvey::Simplify(Points, 15.f));
				if (bMerged)
				{
					for (const FSpeedZone& Zone : (*OwnArrival)->SpeedZones)
					{
						FSpeedZone& Copy = Route->SpeedZones.Add_GetRef(Zone);
						Copy.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, (*OwnArrival)->GetLocationAt(Zone.StartDistance));
						Copy.EndDistance = Route->GetLength();
					}
				}
				else
				{
					FSpeedZone Apron;
					Apron.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, D.ArrivalApronStart);
					Apron.EndDistance = Route->GetLength();
					Apron.MaxSpeedKt = 10.f;
					Route->SpeedZones = { Apron };
				}
				AddRunwayStops(Site, D, Route, true);
				Route->RerunConstructionScripts();
			}
		}
		FString Counts;
		for (const TPair<FString, int32>& Pair : PerRunway)
		{
			Counts += FString::Printf(TEXT(" %s %d"), *Pair.Key, Pair.Value);
		}
		PlotSite(Site, Plotted, TEXT("eham_runway_routes"));
		if (!bListOnly)
		{
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.AddRunwayRoutes: %d routes (%s), %d could not%s"), Added, *Counts.TrimStart(), Failed, bListOnly ? TEXT(" (list only)") : TEXT(", map saved"));
	}

	FAutoConsoleCommand AddRunwayRoutesCommand(TEXT("ATC.AddRunwayRoutes"),
		TEXT("ATC.AddRunwayRoutes Rwy<new>:<now>... Arr<new>... [list]: routes to and from other runways for the gates there are; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&AddRunwayRoutes));

	/**
	 * ATC.RemoveRoutes <tag ending>... [list]: takes the routes whose tag ends in one of these out of the EHAM map and saves
	 * it (user 30-11-2026: "remove the spline going to runway 18L and 36C" = ATC.RemoveRoutes Rwy36C Rwy18L). Their tags can
	 * go from ATCSimTags.ini afterwards, not before: a route whose tag is gone loads without one. "list": only says which.
	 */
	void RemoveRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		const bool bListOnly = Args.Contains(TEXT("list"));
		TArray<FString> Endings;
		for (const FString& Arg : Args)
		{
			if (Arg != TEXT("list"))
			{
				Endings.Add(TEXT(".") + Arg);
			}
		}
		if (!World || World->GetOutermost()->GetName() != MapPackage || Endings.Num() == 0)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.RemoveRoutes <tag ending>... [list] (open %s first)"), *MapPackage);
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		TArray<ATaxiRoute*> Found;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			const FString Tag = It->RouteTag.ToString();
			if (Endings.ContainsByPredicate([&Tag](const FString& Ending) { return Tag.EndsWith(Ending); }))
			{
				Found.Add(*It);
			}
		}
		for (ATaxiRoute* Route : Found)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.RemoveRoutes: %s"), *Route->RouteTag.ToString());
			if (!bListOnly)
			{
				World->EditorDestroyActor(Route, true);
			}
		}
		if (!bListOnly && Found.Num() > 0)
		{
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.RemoveRoutes: %d routes%s"), Found.Num(), bListOnly ? TEXT(" (list only)") : TEXT(" removed, map saved"));
	}

	FAutoConsoleCommand RemoveRoutesCommand(TEXT("ATC.RemoveRoutes"),
		TEXT("ATC.RemoveRoutes <tag ending>... [list]: removes the EHAM routes whose tag ends in one of these (Rwy36C); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&RemoveRoutes));

	/**
	 * ATC.RemoveFixedRoutes [list]: step 7, part 3 (user 08-12-2026 "Helemaal weghalen"): takes every fixed departure and
	 * arrival route (a tag with .Rwy or .Arr: also their Alt, Late, Early and End lanes) out of the EHAM map and saves it;
	 * the pushbacks stay. Every aircraft plans its own way over the taxi network instead. A spawn point on such a route
	 * keeps the route's name (RouteTag) and plans from that gate; anything else that points at one is named in the log.
	 * "list": only says what it would do. Back up Content/EHAM/EHAM.umap first.
	 */
	void RemoveFixedRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		const bool bListOnly = Args.Contains(TEXT("list"));
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.RemoveFixedRoutes [list] (open %s first)"), *MapPackage);
			return;
		}
		ATCMapSurvey::LoadWholeWorld(World);
		TSet<UObject*> Fixed;
		int32 Departures = 0, Arrivals = 0, Kept = 0, External = 0;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			const FString Tag = It->RouteTag.ToString();
			const bool bDeparture = Tag.Contains(TEXT(".Rwy"));
			const bool bArrival = Tag.Contains(TEXT(".Arr"));
			if (It->bTemporary || (!bDeparture && !bArrival))
			{
				++Kept;
				continue;
			}
			Fixed.Add(*It);
			Departures += bDeparture ? 1 : 0;
			Arrivals += bArrival ? 1 : 0;
			External += It->GetExternalPackage() ? 1 : 0;
		}
		if (External > 0)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.RemoveFixedRoutes: %d of the routes are saved outside the map (one file per actor): not done"), External);
			return;
		}

		// Spawn points: the route's name instead of the route
		int32 Points = 0;
		for (TActorIterator<AAircraftSpawnPoint> It(World); It; ++It)
		{
			if (It->Route && Fixed.Contains(It->Route))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.RemoveFixedRoutes: spawn point %s keeps the name %s (start %.0f m, end at %s)"), *It->SpawnPointTag.ToString(),
					*It->Route->RouteTag.ToString(), It->StartDistanceM, It->EndStop.IsNone() ? TEXT("the end") : *It->EndStop.ToString());
				++Points;
				if (!bListOnly)
				{
					It->Modify();
					It->RouteTag = It->Route->RouteTag;
					It->Route = nullptr;
				}
			}
		}
		// Anything else that still points at one of them
		int32 Others = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (Fixed.Contains(*It) || It->IsA<AAircraftSpawnPoint>())
			{
				continue;
			}
			TArray<UObject*> Referenced;
			FReferenceFinder Finder(Referenced, nullptr, false, true, false, false);
			Finder.FindReferences(*It);
			for (UActorComponent* Component : It->GetComponents())
			{
				Finder.FindReferences(Component);
			}
			for (UObject* Object : Referenced)
			{
				if (Fixed.Contains(Object))
				{
					UE_LOG(LogATC, Warning, TEXT("ATC.RemoveFixedRoutes: %s points at %s"), *It->GetActorNameOrLabel(), *CastChecked<ATaxiRoute>(Object)->RouteTag.ToString());
					++Others;
				}
			}
		}
		if (!bListOnly)
		{
			for (UObject* Route : Fixed)
			{
				World->EditorDestroyActor(CastChecked<AActor>(Route), true);
			}
			UEditorLoadingAndSavingUtils::SavePackages({ World->GetOutermost() }, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.RemoveFixedRoutes: %d routes (%d departure, %d arrival), %d spawn points now by name, %d other references, %d routes stay%s"),
			Fixed.Num(), Departures, Arrivals, Points, Others, Kept, bListOnly ? TEXT(" (list only)") : TEXT("; removed, map saved"));
	}

	FAutoConsoleCommand RemoveFixedRoutesCommand(TEXT("ATC.RemoveFixedRoutes"),
		TEXT("ATC.RemoveFixedRoutes [list]: removes every fixed departure and arrival route from the EHAM map (pushbacks stay); spawn points keep the route's name; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&RemoveFixedRoutes));

	/**
	 * ATC.ApplyLines [list]: lays the taxi routes of EHAM exactly over the map's yellow lines (user 24-11-2026: "check
	 * everywhere on the spline and make sure it all follow the yellow line, and if it suddenly ends use logic"). The lines
	 * were worked out beforehand by Tools/Lines (the middle of every painted strip, painted curves at junctions instead of
	 * short cuts, smooth curves over asphalt where the paint stops) and stand in Data/Lines/EHAM.txt: every route by its
	 * tag, every stand on its painted lead-in line. Stops, waypoints and speed zones keep their place on the ground.
	 * Afterwards ATC.CheckRoutes and ATC.CheckStands. "list": only says what it would do.
	 */
	void ApplyLines(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ApplyLines: open %s first"), *MapPackage);
			return;
		}
		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim"));
		const FString File = (Plugin ? Plugin->GetBaseDir() : FString()) / TEXT("Data/Lines/EHAM.txt");
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *File))
		{
			UE_LOG(LogATC, Error, TEXT("ATC.ApplyLines: no %s"), *File);
			return;
		}
		const bool bListOnly = Args.Num() > 0 && Args[0] == TEXT("list");
		ATCMapSurvey::LoadWholeWorld(World);
		if (!bListOnly)
		{
			const FString MapFile = FPackageName::LongPackageNameToFilename(MapPackage, FPackageName::GetMapPackageExtension());
			const FString Backup = FPaths::ProjectSavedDir() / TEXT("Backup_before_Lines") / FPaths::GetCleanFilename(MapFile);
			if (!FPaths::FileExists(Backup))
			{
				IFileManager::Get().Copy(*Backup, *MapFile);
				UE_LOG(LogATC, Display, TEXT("ATC.ApplyLines: map backup %s"), *Backup);
			}
		}
		TMap<FString, ATaxiRoute*> Routes;
		TMap<FString, AStand*> Stands;
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			Routes.Add(It->RouteTag.ToString(), *It);
		}
		for (TActorIterator<AStand> It(World); It; ++It)
		{
			Stands.Add(It->StandTag.ToString(), *It);
		}
		for (TActorIterator<ATrafficDirector> It(World); It; ++It)
		{
			Director = *It;
		}

		TArray<UPackage*> Packages = { World->GetOutermost() };
		auto Touch = [&Packages](AActor* Actor)
		{
			Actor->Modify();
			if (UPackage* External = Actor->GetExternalPackage())
			{
				Packages.AddUnique(External);
			}
		};
		int32 Moved = 0, Changed = 0, Missing = 0;
		double Farthest = 0.0;
		for (int32 Line = 0; Line < Lines.Num(); ++Line)
		{
			TArray<FString> Parts;
			Lines[Line].ParseIntoArrayWS(Parts);
			if (Parts.Num() >= 6 && Parts[0] == TEXT("stand"))
			{
				// stand <tag> <x> <y> <yaw> <North|East|South|West or ->
				AStand* const* Found = Stands.Find(Parts[1]);
				if (!Found)
				{
					++Missing;
					UE_LOG(LogATC, Warning, TEXT("ATC.ApplyLines: %s is not in the map"), *Parts[1]);
					continue;
				}
				AStand* Stand = *Found;
				const FVector Old = Stand->GetActorLocation();
				const FVector New(FCString::Atod(*Parts[2]), FCString::Atod(*Parts[3]), Old.Z);
				const float Yaw = FCString::Atof(*Parts[4]);
				UE_LOG(LogATC, Display, TEXT("ATC.ApplyLines: %s %.1f m, %.1f degrees onto its lead-in line"), *Parts[1], FVector::Dist2D(Old, New) / 100.0,
					FMath::FindDeltaAngleDegrees(static_cast<float>(Stand->GetActorRotation().Yaw), Yaw));
				++Moved;
				if (bListOnly)
				{
					continue;
				}
				Touch(Stand);
				Stand->SetActorLocationAndRotation(New, FRotator(0.f, Yaw, 0.f));
				// Pushed back the other way than before: the option says so, the old name stays as a second name for it
				const FGameplayTag Option = Parts[5] == TEXT("-") ? FGameplayTag() : Tag(FName(*(FString(TEXT("Pushback.Face")) + Parts[5])));
				if (Option.IsValid() && Stand->PushbackOptions.Num() > 0 && Stand->PushbackOptions[0].OptionTag != Option)
				{
					FPushbackOption First = Stand->PushbackOptions[0];
					First.OptionTag = Option;
					First.Phraseology = FText::FromString(FString::Printf(TEXT("push back approved, face %s"), *Parts[5].ToLower()));
					Stand->PushbackOptions.RemoveAll([&Option](const FPushbackOption& Other) { return Other.OptionTag == Option; });
					Stand->PushbackOptions.Insert(First, 0);
					for (int32 Gate = 0; Director && Gate < Director->Gates.Num(); ++Gate)
					{
						if (Director->Gates[Gate].Stand == Stand->StandTag)
						{
							Touch(Director);
							Director->Gates[Gate].PushbackOption = Option;
						}
					}
				}
			}
			else if (Parts.Num() >= 3 && Parts[0] == TEXT("route"))
			{
				const int32 Count = FCString::Atoi(*Parts[2]);
				ATaxiRoute* const* Found = Routes.Find(Parts[1]);
				if (!Found || Count < 2 || Line + Count >= Lines.Num())
				{
					++Missing;
					UE_LOG(LogATC, Warning, TEXT("ATC.ApplyLines: %s is not in the map"), *Parts[1]);
					Line += Count;
					continue;
				}
				ATaxiRoute* Route = *Found;
				const float OldLength = Route->GetLength();
				const double Z = Route->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World).Z;
				TArray<FVector> Points;
				for (int32 Index = 1; Index <= Count; ++Index)
				{
					FString X, Y;
					if (Lines[Line + Index].Split(TEXT(" "), &X, &Y))
					{
						Points.Add(FVector(FCString::Atod(*X), FCString::Atod(*Y), Z));
					}
				}
				Line += Count;
				++Changed;
				if (bListOnly)
				{
					continue;
				}
				// What lies along the route stays where it is on the ground
				TArray<TPair<float*, FVector>> Keep;
				auto Remember = [&Keep, Route](float& Distance)
				{
					Keep.Emplace(&Distance, Route->Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World));
				};
				for (FTaxiStop& Stop : Route->Stops)
				{
					Remember(Stop.Distance);
				}
				for (FTaxiWaypoint& Waypoint : Route->Waypoints)
				{
					Remember(Waypoint.Distance);
				}
				for (FSpeedZone& Zone : Route->SpeedZones)
				{
					Remember(Zone.StartDistance);
					Remember(Zone.EndDistance);
				}
				Touch(Route);
				Route->SetActorLocation(Points[0]);
				SetRoutePoints(Route, Points);
				const float Length = Route->GetLength();
				for (TPair<float*, FVector>& Item : Keep)
				{
					const float Was = *Item.Key;
					*Item.Key = Was < 1.f ? 0.f : Was > OldLength - 1.f ? Length : UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, Item.Value);
					if (Was >= 1.f && Was <= OldLength - 1.f)
					{
						const double Off = FVector::Dist2D(Route->Spline->GetLocationAtDistanceAlongSpline(*Item.Key, ESplineCoordinateSpace::World), Item.Value);
						Farthest = FMath::Max(Farthest, Off);
						if (Off > 2000.0)
						{
							UE_LOG(LogATC, Warning, TEXT("ATC.ApplyLines: %s: something at %.0f m lies %.0f m beside the new line"), *Route->RouteTag.ToString(), Was / 100.f, Off / 100.0);
						}
					}
				}
			}
		}
		if (!bListOnly)
		{
			World->MarkPackageDirty();
			UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.ApplyLines: %d stands and %d routes onto the yellow lines, %d not in the map, stops and zones at most %.0f m beside where they were%s"),
			Moved, Changed, Missing, Farthest / 100.0, bListOnly ? TEXT(" (list only)") : TEXT(", map saved"));
	}

	FAutoConsoleCommand ApplyLinesCommand(TEXT("ATC.ApplyLines"),
		TEXT("ATC.ApplyLines [list]: lay the taxi routes of the open EHAM map exactly over its yellow lines (Data/Lines/EHAM.txt, made by Tools/Lines); saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&ApplyLines));

	/**
	 * ATC.RemoveRunwayRoutes <runway, for example 22> [list]: takes every arrival route that starts on that runway out of the
	 * open EHAM map (user 24-11-2026: "take away all splines on runway 22"), with its lanes; the gates forget them. Saves
	 * the map. "list": only says which.
	 */
	void RemoveRunwayRoutes(const TArray<FString>& Args)
	{
		UWorld* World = GEditor ? GEditor->GetEditorWorldContext().World() : nullptr;
		const FString MapPackage = TEXT("/Game/EHAM/EHAM");
		if (!World || World->GetOutermost()->GetName() != MapPackage || Args.Num() < 1)
		{
			UE_LOG(LogATC, Error, TEXT("ATC.RemoveRunwayRoutes <runway> [list], with %s open"), *MapPackage);
			return;
		}
		const bool bListOnly = Args.Num() > 1 && Args[1] == TEXT("list");
		ATCMapSurvey::LoadWholeWorld(World);
		TArray<ATaxiRoute*> Gone;
		TSet<FGameplayTag> Tags;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			if (It->RouteTag.ToString().EndsWith(TEXT(".Arr") + Args[0]))
			{
				Gone.Add(*It);
				Tags.Add(It->RouteTag);
				UE_LOG(LogATC, Display, TEXT("ATC.RemoveRunwayRoutes: %s"), *It->RouteTag.ToString());
			}
		}
		if (!bListOnly && Gone.Num() > 0)
		{
			TArray<UPackage*> Packages = { World->GetOutermost() };
			for (TActorIterator<ATrafficDirector> It(World); It; ++It)
			{
				It->Modify();
				for (FTrafficGate& Gate : It->Gates)
				{
					for (FGameplayTag* Tag : { &Gate.ArrivalRoute, &Gate.SidestepArrivalRoute, &Gate.EarlyExitArrivalRoute, &Gate.LateExitArrivalRoute, &Gate.EndExitArrivalRoute })
					{
						if (Tags.Contains(*Tag))
						{
							*Tag = FGameplayTag();
						}
					}
				}
			}
			for (TActorIterator<ATaxiRoute> It(World); It; ++It)
			{
				if (!Gone.Contains(*It))
				{
					It->Alternatives.RemoveAll([&Gone](const TObjectPtr<ATaxiRoute>& Lane) { return Gone.Contains(Lane.Get()); });
				}
			}
			for (ATaxiRoute* Route : Gone)
			{
				World->EditorDestroyActor(Route, true);
			}
			World->MarkPackageDirty();
			UEditorLoadingAndSavingUtils::SavePackages(Packages, false);
		}
		UE_LOG(LogATC, Display, TEXT("ATC.RemoveRunwayRoutes: %d routes on runway %s%s"), Gone.Num(), *Args[0], bListOnly ? TEXT(" (list only)") : TEXT(" taken away, map saved"));
	}

	FAutoConsoleCommand RemoveRunwayRoutesCommand(TEXT("ATC.RemoveRunwayRoutes"),
		TEXT("ATC.RemoveRunwayRoutes <runway> [list]: take the arrival routes of that runway out of the open EHAM map; saves the map"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&RemoveRunwayRoutes));

	// ---------------------------------------------------------------- Checking OSM data

	/** ATC.PlotOsm <ICAO> <lat> <lon>: OSM lines, aprons and holding points around a point, in metres (to choose stands). */
	void PlotOsm(const TArray<FString>& Args)
	{
		if (Args.Num() < 3)
		{
			return;
		}
		FSite Site;
		Site.ICAO = Args[0];
		Site.Geo.Latitude = FCString::Atod(*Args[1]);
		Site.Geo.Longitude = FCString::Atod(*Args[2]);
		Site.Geo.NorthYawDeg = -90.f;
		if (!Site.Osm.Load(Site.ICAO))
		{
			return;
		}
		Site.Runways = MapRunways(Site.Geo, ATCOsm::Runways(Site.Osm), {});
		AddOsmHoldingAndAprons(Site);
		BuildOsmNetwork(Site, [](const FVector&) { return 0.0; });
		const double Half = Args.Num() > 3 ? FCString::Atod(*Args[3]) * 100.0 : 150000.0;
		ATCMapSurvey::FPlot Plot(FBox2D(FVector2D(-Half, -Half), FVector2D(Half, Half)), 1800);
		Plot.Grid(Half > 50000.0 ? 10000.f : 1000.f, FColor(45, 50, 60), true);
		for (const TArray<FVector2D>& Apron : Site.Aprons)
		{
			for (int32 Index = 1; Index < Apron.Num(); ++Index)
			{
				Plot.Line(FVector(Apron[Index - 1], 0.0), FVector(Apron[Index], 0.0), FColor(90, 90, 120), 1);
			}
		}
		// The connected taxiway system yellow, loose parts in other colours
		for (int32 Node = 0; Node < Site.Network->Nodes.Num(); ++Node)
		{
			const int32 Part = Site.Network->Part[Node];
			Plot.Point(Site.Network->Nodes[Node], Part == Site.Network->MainPart ? FColor(240, 200, 30)
				: FLinearColor::MakeFromHSV8(uint8(Part * 53), 200, 255).ToFColor(true), Half > 50000.0 ? 0 : 1);
		}
		for (const FMapRunway& Runway : Site.Runways)
		{
			Plot.Line(Runway.A, Runway.B, FColor(200, 200, 200), 3);
		}
		for (const FVector& Hold : Site.HoldMarkings)
		{
			Plot.Point(Hold, FColor::Red, 3);
		}
		for (const ATCOsm::FElement* Stand : Site.Osm.WithTag(TEXT("aeroway"), TEXT("parking_position")))
		{
			if (Stand->bWay)
			{
				Plot.Label(Site.Geo.ToMap(Stand->Points.Last()), Stand->Tag(TEXT("ref")), FColor::White, 2);
			}
		}
		Plot.Point(FVector::ZeroVector, FColor::Green, 5);
		Plot.Save(FString::Printf(TEXT("osm_%s"), *Site.ICAO));
	}

	FAutoConsoleCommand PlotOsmCommand(TEXT("ATC.PlotOsm"), TEXT("ATC.PlotOsm <ICAO> <lat> <lon> [half size m]: plot the OSM airport data around a point (north up)"),
		FConsoleCommandWithArgsDelegate::CreateStatic(&PlotOsm));
}
