#include "GroundVehicle.h"
#include "ATCAircraft.h"
#include "AircraftMovementComponent.h"
#include "TrafficSubsystem.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
#include "RoadNetworkData.h"
#include "Stand.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "TimerManager.h"
#include "HAL/IConsoleManager.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/PlayerController.h"

// ATC.OnTaxiways: which vehicles drive along a taxiway (not across it), and where. 15-12-2026 the user: "the vehicles just
// drive on the taxiways, which is not meant to be".
namespace
{
	struct FOnTaxiways
	{
		FTimerHandle Timer;
		float Interval = 1.f;
		/** Metres driven along a taxi line, by model; all metres driven, by model. */
		TMap<FString, float> Along, Driven;
		/** Metres along a taxi line per place (100 m squares), with the taxiway and the models. */
		struct FPlace { float Metres = 0.f; TSet<FString> Taxiways, Models; };
		TMap<FIntPoint, FPlace> Places;
	};
	FOnTaxiways Check;

	FString ModelOf(const AGroundVehicle* Vehicle)
	{
		const UStaticMesh* Mesh = Vehicle->Body ? Vehicle->Body->GetStaticMesh() : nullptr;
		return Mesh ? Mesh->GetName().Replace(TEXT("SM_Veh_"), TEXT("")) : TEXT("?");
	}

	void Sample(TWeakObjectPtr<UWorld> WeakWorld)
	{
		UWorld* World = WeakWorld.Get();
		const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
		if (!Graph)
		{
			return;
		}
		for (TActorIterator<AGroundVehicle> It(World); It; ++It)
		{
			const AGroundVehicle* Vehicle = *It;
			if (Vehicle->IsAttached() || FMath::Abs(Vehicle->GetSpeed()) < 100.f)
			{
				continue;   // standing, or a tug pushing its aircraft
			}
			const FString Model = ModelOf(Vehicle);
			const float Metres = FMath::Abs(Vehicle->GetSpeed()) * Check.Interval / ATCUnits::MetersToCm;
			Check.Driven.FindOrAdd(Model) += Metres;
			const FVector Location = Vehicle->GetActorLocation();
			const FVector2D Heading = FVector2D(Vehicle->GetActorForwardVector()).GetSafeNormal();
			// On the centre line of a taxiway (6 m), along it (Locate: within 35 degrees, either way round)
			FTaxiGraphPosition On = Graph->Locate(Location, Heading, 600.f, ETaxiEdgeKind::Taxiway);
			if (!On.IsValid())
			{
				On = Graph->Locate(Location, -Heading, 600.f, ETaxiEdgeKind::Taxiway);
			}
			if (!On.IsValid())
			{
				continue;
			}
			Check.Along.FindOrAdd(Model) += Metres;
			FOnTaxiways::FPlace& Place = Check.Places.FindOrAdd(FIntPoint(FMath::FloorToInt(Location.X / 10000.f), FMath::FloorToInt(Location.Y / 10000.f)));
			Place.Metres += Metres;
			const FName Taxiway = Graph->Edges[On.Edge].Taxiway;
			Place.Taxiways.Add(Taxiway.IsNone() ? TEXT("?") : Taxiway.ToString());
			Place.Models.Add(Model);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs OnTaxiwaysCommand(TEXT("ATC.OnTaxiways"),
		TEXT("ATC.OnTaxiways [start [s] | stop]: which vehicles drive along a taxiway centre line (within 6 m, not across it) and where; without arguments the count so far"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World)
			{
				return;
			}
			if (Args.Num() > 0 && (Args[0] == TEXT("start") || Args[0] == TEXT("stop")))
			{
				World->GetTimerManager().ClearTimer(Check.Timer);
				Check = FOnTaxiways();
				if (Args[0] == TEXT("start"))
				{
					Check.Interval = Args.Num() > 1 ? FMath::Max(0.1f, FCString::Atof(*Args[1])) : 1.f;
					World->GetTimerManager().SetTimer(Check.Timer, FTimerDelegate::CreateStatic(&Sample, TWeakObjectPtr<UWorld>(World)), Check.Interval, true);
					UE_LOG(LogATC, Display, TEXT("ATC.OnTaxiways: counting every %.1f s"), Check.Interval);
				}
				return;
			}
			float All = 0.f, Along = 0.f;
			for (const TPair<FString, float>& Each : Check.Driven)
			{
				All += Each.Value;
				Along += Check.Along.FindRef(Each.Key);
			}
			UE_LOG(LogATC, Display, TEXT("ATC.OnTaxiways: %.0f m of %.0f m driven along a taxiway"), Along, All);
			Check.Driven.ValueSort([](float A, float B) { return A > B; });
			for (const TPair<FString, float>& Each : Check.Driven)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.OnTaxiways:   %-20s %6.0f m along a taxiway of %7.0f m"), *Each.Key, Check.Along.FindRef(Each.Key), Each.Value);
			}
			Check.Places.ValueSort([](const FOnTaxiways::FPlace& A, const FOnTaxiways::FPlace& B) { return A.Metres > B.Metres; });
			int32 Shown = 0;
			for (const TPair<FIntPoint, FOnTaxiways::FPlace>& Each : Check.Places)
			{
				if (Shown++ >= 25)
				{
					break;
				}
				UE_LOG(LogATC, Display, TEXT("ATC.OnTaxiways:   at %5d %5d m: %5.0f m on %s by %s"), Each.Key.X * 100 + 50, Each.Key.Y * 100 + 50, Each.Value.Metres,
					*FString::Join(Each.Value.Taxiways.Array(), TEXT("/")), *FString::Join(Each.Value.Models.Array(), TEXT(" ")));
			}
		}));
}

// ATC.RoadCheck: where the ground vehicles drive (21-12-2026, user spec "ground vehicle road network": only on the service roads,
// never along a taxiway, onto a runway or straight over the apron; off the road only at the stand they work at). Every sample each
// moving vehicle counts its metres as: runway (on the pavement of one, plus 7.5 m), taxiway (along a taxiway centre line), road
// (on a road of the road network), stand (within 75 m of a stand's parking point) or off road (the rest). Not counted: a tug with
// its aircraft, the follow-me (it leads on the taxiways), a hidden one. One more than 2.5 m under the runway or taxiway it is
// over drives through a tunnel (the Kaagbaan tunnel is 6 m deep): it counts as road, and its metres are shown on their own
namespace
{
	struct FRoadCheck
	{
		FTimerHandle Timer;
		float Interval = 1.f;
		/** Per model, per class (0 runway, 1 taxiway, 2 road, 3 stand, 4 off road): metres. */
		TMap<FString, TStaticArray<float, 5>> Metres;
		/** Per class 0 and 4, per place (100 m squares): metres and models. */
		TMap<FIntPoint, TPair<float, TSet<FString>>> Places[5];
		/** The road segments per 100 m square: edge and point index. */
		TMap<FIntPoint, TArray<FIntPoint>> Grid;
		TArray<FVector> Stands;
		/** Metres driven under a runway or taxiway (in a tunnel), and the least depth seen there (cm). */
		float Under = 0.f;
		float UnderLeastCm = TNumericLimits<float>::Max();
		/** Off-road places already told about (vehicle, 50 m square). */
		TSet<FString> Told;
	};
	FRoadCheck RoadsSeen;

	/** Height of the surface under a location: the nearest point (seen from above) of a line of points, its height in between. */
	double SurfaceUnder(const TArray<FVector>& Points, const FVector& Location)
	{
		double Best = TNumericLimits<double>::Max(), Z = Location.Z;
		for (int32 Point = 1; Point < Points.Num(); ++Point)
		{
			const FVector2D A(Points[Point - 1]), Along = FVector2D(Points[Point]) - A;
			const double Length2 = Along.SizeSquared();
			const double T = Length2 > 0.0 ? FMath::Clamp(FVector2D::DotProduct(FVector2D(Location) - A, Along) / Length2, 0.0, 1.0) : 0.0;
			const double Distance2 = FVector2D::DistSquared(A + Along * T, FVector2D(Location));
			if (Distance2 < Best)
			{
				Best = Distance2;
				Z = FMath::Lerp(Points[Point - 1].Z, Points[Point].Z, T);
			}
		}
		return Z;
	}
	const TCHAR* RoadCheckClass[5] = { TEXT("runway"), TEXT("taxiway"), TEXT("road"), TEXT("stand"), TEXT("off road") };

	void SampleRoadCheck(TWeakObjectPtr<UWorld> WeakWorld)
	{
		UWorld* World = WeakWorld.Get();
		const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
		const URoadNetworkData* Net = World ? URoadNetworkData::ForWorld(World) : nullptr;
		if (!Graph || !Net)
		{
			return;
		}
		if (RoadsSeen.Grid.Num() == 0)
		{
			for (int32 Edge = 0; Edge < Net->Edges.Num(); ++Edge)
			{
				const TArray<FVector>& Points = Net->Edges[Edge].Points;
				for (int32 Point = 1; Point < Points.Num(); ++Point)
				{
					const FVector Mid = (Points[Point - 1] + Points[Point]) * 0.5f;
					const float Reach = FVector::Dist2D(Points[Point - 1], Points[Point]) * 0.5f + 2000.f;
					for (int32 X = FMath::FloorToInt((Mid.X - Reach) / 10000.f); X <= FMath::FloorToInt((Mid.X + Reach) / 10000.f); ++X)
					{
						for (int32 Y = FMath::FloorToInt((Mid.Y - Reach) / 10000.f); Y <= FMath::FloorToInt((Mid.Y + Reach) / 10000.f); ++Y)
						{
							RoadsSeen.Grid.FindOrAdd(FIntPoint(X, Y)).Add(FIntPoint(Edge, Point));
						}
					}
				}
			}
			for (TActorIterator<AStand> It(World); It; ++It)
			{
				RoadsSeen.Stands.Add(It->GetParkingTransform().GetLocation());
			}
		}
		for (TActorIterator<AGroundVehicle> It(World); It; ++It)
		{
			const AGroundVehicle* Vehicle = *It;
			const FString Model = ModelOf(Vehicle);
			if (Vehicle->IsAttached() || Vehicle->IsHidden() || Model == TEXT("FollowMe") || FMath::Abs(Vehicle->GetSpeed()) < 100.f)
			{
				continue;
			}
			const float Metres = FMath::Abs(Vehicle->GetSpeed()) * RoadsSeen.Interval / ATCUnits::MetersToCm;
			const FVector Location = Vehicle->GetActorLocation();
			const FVector2D Heading = FVector2D(Vehicle->GetActorForwardVector()).GetSafeNormal();
			int32 Class = 4;
			double Depth = -1.0;   // how far under the runway or taxiway it is over (cm), < 0 = over none
			for (const FTaxiGraphRunway& Runway : Graph->Runways)
			{
				const FVector Nearest = FMath::ClosestPointOnSegment(FVector(FVector2D(Location), 0.0), FVector(FVector2D(Runway.A), 0.0), FVector(FVector2D(Runway.B), 0.0));
				if (FVector::Dist2D(Nearest, Location) < Runway.HalfWidthCm + 750.f)
				{
					const double Below = SurfaceUnder({ Runway.A, Runway.B }, Location) - Location.Z;
					Depth = FMath::Max(Depth, Below);
					if (Below < 250.0)
					{
						Class = 0;
					}
				}
			}
			if (Class == 4)
			{
				for (const FVector2D& Way : { Heading, -Heading })
				{
					const FTaxiGraphPosition On = Graph->Locate(Location, Way, 600.f, ETaxiEdgeKind::Taxiway);
					if (On.IsValid() && Graph->Edges.IsValidIndex(On.Edge))
					{
						const double Below = SurfaceUnder(Graph->Edges[On.Edge].Points, Location) - Location.Z;
						Depth = FMath::Max(Depth, Below);
						if (Below < 250.0)
						{
							Class = 1;
							break;
						}
					}
				}
			}
			if (Class == 4 && Depth >= 250.0)
			{
				RoadsSeen.Under += Metres;
				RoadsSeen.UnderLeastCm = FMath::Min(RoadsSeen.UnderLeastCm, float(Depth));
			}
			if (Class == 4)
			{
				for (const FIntPoint& Segment : RoadsSeen.Grid.FindRef(FIntPoint(FMath::FloorToInt(Location.X / 10000.f), FMath::FloorToInt(Location.Y / 10000.f))))
				{
					const FRoadEdge& Edge = Net->Edges[Segment.X];
					const FVector Nearest = FMath::ClosestPointOnSegment(Location, Edge.Points[Segment.Y - 1], Edge.Points[Segment.Y]);
					if (FVector::Dist2D(Nearest, Location) < FMath::Max(Edge.WidthCm * 0.5f, 400.f) + 300.f)
					{
						Class = 2;
						break;
					}
				}
			}
			if (Class == 4 && RoadsSeen.Stands.ContainsByPredicate([&Location](const FVector& Stand) { return FVector::DistSquared2D(Stand, Location) < FMath::Square(7500.f); }))
			{
				Class = 3;
			}
			// Off the road: where, how high, and the drive it is on (from, to, how far along), once per vehicle and 50 m square
			bool bTold = true;
			if (Class == 4 && Vehicle->IsDriving())
			{
				RoadsSeen.Told.Add(FString::Printf(TEXT("%s %d %d"), *Vehicle->GetName(), FMath::FloorToInt(Location.X / 5000.f), FMath::FloorToInt(Location.Y / 5000.f)), &bTold);
			}
			if (!bTold)
			{
				const FVector From = Vehicle->At(0.f), To = Vehicle->At(Vehicle->GetPathLength());
				UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck: off road %s (%s) at %.0f %.0f m, %.1f m high, %.0f of %.0f m of its drive from %.0f %.0f to %.0f %.0f m"), *Model,
					*Vehicle->GetName(), Location.X / 100.f, Location.Y / 100.f, Location.Z / 100.f, Vehicle->GetDistance() / 100.f, Vehicle->GetPathLength() / 100.f,
					From.X / 100.f, From.Y / 100.f, To.X / 100.f, To.Y / 100.f);
			}
			TStaticArray<float, 5>* PerClass = RoadsSeen.Metres.Find(Model);
			if (!PerClass)
			{
				TStaticArray<float, 5> Zero;
				for (float& Each : Zero)
				{
					Each = 0.f;
				}
				PerClass = &RoadsSeen.Metres.Add(Model, Zero);
			}
			(*PerClass)[Class] += Metres;
			TPair<float, TSet<FString>>& Place = RoadsSeen.Places[Class].FindOrAdd(FIntPoint(FMath::FloorToInt(Location.X / 10000.f), FMath::FloorToInt(Location.Y / 10000.f)));
			Place.Key += Metres;
			Place.Value.Add(Model);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs RoadCheckCommand(TEXT("ATC.RoadCheck"),
		TEXT("ATC.RoadCheck [start [s] | stop]: where the ground vehicles drive: runway, along a taxiway, road, at a stand or off road (metres per model, places); without arguments the count so far"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World)
			{
				return;
			}
			if (Args.Num() > 0 && (Args[0] == TEXT("start") || Args[0] == TEXT("stop")))
			{
				World->GetTimerManager().ClearTimer(RoadsSeen.Timer);
				RoadsSeen = FRoadCheck();
				if (Args[0] == TEXT("start"))
				{
					RoadsSeen.Interval = Args.Num() > 1 ? FMath::Max(0.1f, FCString::Atof(*Args[1])) : 1.f;
					World->GetTimerManager().SetTimer(RoadsSeen.Timer, FTimerDelegate::CreateStatic(&SampleRoadCheck, TWeakObjectPtr<UWorld>(World)), RoadsSeen.Interval, true);
					UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck: counting every %.1f s"), RoadsSeen.Interval);
				}
				return;
			}
			float Total[5] = { 0.f, 0.f, 0.f, 0.f, 0.f };
			for (const TPair<FString, TStaticArray<float, 5>>& Each : RoadsSeen.Metres)
			{
				for (int32 Class = 0; Class < 5; ++Class)
				{
					Total[Class] += Each.Value[Class];
				}
				UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck:   %-22s runway %5.0f m, taxiway %5.0f m, road %6.0f m, stand %6.0f m, off road %5.0f m"), *Each.Key,
					Each.Value[0], Each.Value[1], Each.Value[2], Each.Value[3], Each.Value[4]);
			}
			UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck: runway %.0f m, taxiway %.0f m, road %.0f m, stand %.0f m, off road %.0f m"), Total[0], Total[1], Total[2], Total[3], Total[4]);
			if (RoadsSeen.Under > 0.f)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck: %.0f m of it under a runway or taxiway (in a tunnel, at least %.1f m deep)"), RoadsSeen.Under, RoadsSeen.UnderLeastCm / 100.f);
			}
			for (const int32 Class : { 0, 1, 4 })
			{
				RoadsSeen.Places[Class].ValueSort([](const TPair<float, TSet<FString>>& A, const TPair<float, TSet<FString>>& B) { return A.Key > B.Key; });
				int32 Shown = 0;
				for (const TPair<FIntPoint, TPair<float, TSet<FString>>>& Each : RoadsSeen.Places[Class])
				{
					if (Shown++ >= 20)
					{
						break;
					}
					UE_LOG(LogATC, Display, TEXT("ATC.RoadCheck:   %s at %5d %5d m: %5.0f m by %s"), RoadCheckClass[Class], Each.Key.X * 100 + 50, Each.Key.Y * 100 + 50, Each.Value.Key,
						*FString::Join(Each.Value.Value.Array(), TEXT(" ")));
				}
			}
		}));
}

// ATC.RightOfWay: how often a ground vehicle is in front of a taxiing aircraft (on the next metres of its way). 16-12-2026 the
// user: "when aircraft come along the taxiway in front of a small vehicle, the aircraft always has right of way".
namespace
{
	struct FRightOfWay
	{
		FTimerHandle Timer;
		float Interval = 0.5f;
		int32 Samples = 0;
		/** Per model: how many times (per sample) one stood or drove in front of a taxiing aircraft; of those standing. */
		TMap<FString, int32> InFront, Standing;
		/** The vehicles already told about (standing in a way). */
		TSet<FString> Told;
		/** Per place (100 m squares): how many times, and which models. */
		TMap<FIntPoint, TPair<int32, TSet<FString>>> Places;
	};
	FRightOfWay Way;

	void SampleWay(TWeakObjectPtr<UWorld> WeakWorld)
	{
		UWorld* World = WeakWorld.Get();
		const UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!Traffic)
		{
			return;
		}
		++Way.Samples;
		FAircraftWay Path;
		for (AActor* Actor : Traffic->GetAllAircraft())
		{
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
			if (!Aircraft || Aircraft->IsLanding() || !Aircraft->Movement || Aircraft->Movement->Speed < 100.f || !Aircraft->Movement->bNoseAlongTravel
				|| !Path.Make(Aircraft, 1000.f + Aircraft->Movement->Speed * 4.f))
			{
				continue;   // standing, pushed back, or on the runway; its way: the next 4 seconds
			}
			const FVector Nose = Path.Nose;
			for (TActorIterator<AGroundVehicle> It(World); It; ++It)
			{
				const AGroundVehicle* Vehicle = *It;
				const FString Model = ModelOf(Vehicle);
				if (Vehicle->IsAttached() || Model == TEXT("FollowMe") || Vehicle->IsHidden())
				{
					continue;   // its own tug, the follow-me that leads it, one in a tunnel
				}
				const FVector Location = Vehicle->GetActorLocation();
				if (FVector::DistSquared2D(Location, Nose) > FMath::Square(30000.f) || Path.DistanceTo(Location) > Path.HalfSpan + 200.f
					|| FMath::PointDistToSegment(Location, Path.Tail, Path.Nose) < Path.HalfSpan)
				{
					continue;   // not in its way, or beside the fuselage (at work at a standing one: it moves, but just)
				}
				Way.InFront.FindOrAdd(Model)++;
				if (FMath::Abs(Vehicle->GetSpeed()) < 50.f)
				{
					Way.Standing.FindOrAdd(Model)++;
					bool bTold = false;
					Way.Told.Add(Vehicle->GetName(), &bTold);
					if (!bTold)
					{
						UE_LOG(LogATC, Display, TEXT("ATC.RightOfWay: %s %s stands %.0f m from the way of %s (half span %.0f m) at (%.0f, %.0f) m, %s"), *Model, *Vehicle->GetName(),
							Path.DistanceTo(Location) / 100.f, *Aircraft->GetName(), Path.HalfSpan / 100.f, Location.X / 100.f, Location.Y / 100.f,
							Vehicle->IsDriving() ? *FString::Printf(TEXT("on its way (%.0f of %.0f m)"), Vehicle->GetDistance() / 100.f, Vehicle->GetPathLength() / 100.f) : TEXT("parked"));
					}
				}
				TPair<int32, TSet<FString>>& Place = Way.Places.FindOrAdd(FIntPoint(FMath::FloorToInt(Location.X / 10000.f), FMath::FloorToInt(Location.Y / 10000.f)));
				++Place.Key;
				Place.Value.Add(Model);
			}
		}
	}

	FAutoConsoleCommandWithWorldAndArgs RightOfWayCommand(TEXT("ATC.RightOfWay"),
		TEXT("ATC.RightOfWay [start | stop]: how often a ground vehicle is in front of a taxiing aircraft (its next 4 s), by model and place; without arguments the count so far"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World)
			{
				return;
			}
			if (Args.Num() > 0 && (Args[0] == TEXT("start") || Args[0] == TEXT("stop")))
			{
				World->GetTimerManager().ClearTimer(Way.Timer);
				Way = FRightOfWay();
				if (Args[0] == TEXT("start"))
				{
					World->GetTimerManager().SetTimer(Way.Timer, FTimerDelegate::CreateStatic(&SampleWay, TWeakObjectPtr<UWorld>(World)), Way.Interval, true);
					UE_LOG(LogATC, Display, TEXT("ATC.RightOfWay: counting every %.1f s"), Way.Interval);
				}
				return;
			}
			int32 All = 0;
			FString By;
			Way.InFront.ValueSort([](int32 A, int32 B) { return A > B; });
			for (const TPair<FString, int32>& Each : Way.InFront)
			{
				All += Each.Value;
				By += FString::Printf(TEXT("%s%s %d (%d standing)"), By.IsEmpty() ? TEXT("") : TEXT(", "), *Each.Key, Each.Value, Way.Standing.FindRef(Each.Key));
			}
			UE_LOG(LogATC, Display, TEXT("ATC.RightOfWay: %d times a vehicle in front of a taxiing aircraft in %d samples (%.1f s each)%s%s"), All, Way.Samples, Way.Interval,
				By.IsEmpty() ? TEXT("") : TEXT(": "), *By);
			Way.Places.ValueSort([](const TPair<int32, TSet<FString>>& A, const TPair<int32, TSet<FString>>& B) { return A.Key > B.Key; });
			int32 Shown = 0;
			for (const TPair<FIntPoint, TPair<int32, TSet<FString>>>& Each : Way.Places)
			{
				if (Shown++ >= 15)
				{
					break;
				}
				UE_LOG(LogATC, Display, TEXT("ATC.RightOfWay:   at %5d %5d m: %d times, %s"), Each.Key.X * 100 + 50, Each.Key.Y * 100 + 50, Each.Value.Key,
					*FString::Join(Each.Value.Value.Array(), TEXT(" ")));
			}
		}));
}

// ATC.VehicleView <model> [n] [distance m] [angle deg] | off: a camera beside the n-th ground vehicle that shows SM_Veh_<model> now (TankwagenWerk =
// a fuel truck at work), from the front-left at that angle (0 = straight ahead), for pictures of the models (step 3 of the ground vehicles)
namespace
{
	void VehicleView(const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
		if (!Player || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.VehicleView <model> [n] [distance m] [angle deg] | off"));
			return;
		}
		ACameraActor* Camera = nullptr;
		for (TActorIterator<ACameraActor> It(World); It && !Camera; ++It)
		{
			Camera = It->ActorHasTag(TEXT("ATC.VehicleView")) ? *It : nullptr;
		}
		if (Args[0] == TEXT("off"))
		{
			if (Camera)
			{
				Camera->Destroy();
			}
			Player->SetViewTargetWithBlend(Player->GetPawn());
			return;
		}
		const FString Wanted = TEXT("SM_Veh_") + Args[0];
		const int32 N = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : 0;
		const float Distance = (Args.Num() > 2 ? FCString::Atof(*Args[2]) : 16.f) * 100.f;
		const float Angle = Args.Num() > 3 ? FCString::Atof(*Args[3]) : 40.f;
		AGroundVehicle* Found = nullptr;
		int32 Count = 0;
		for (TActorIterator<AGroundVehicle> It(World); It; ++It)
		{
			const UStaticMesh* Mesh = It->Body ? It->Body->GetStaticMesh() : nullptr;
			if (Mesh && Mesh->GetName() == Wanted && !It->IsHidden() && Count++ == N)
			{
				Found = *It;
				break;
			}
		}
		if (!Found)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.VehicleView: no %d-th %s (%d found)"), N, *Wanted, Count);
			return;
		}
		if (!Camera)
		{
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Camera = World->SpawnActor<ACameraActor>(ACameraActor::StaticClass(), FTransform::Identity, Params);
			Camera->Tags.Add(TEXT("ATC.VehicleView"));
			Camera->GetCameraComponent()->bConstrainAspectRatio = false;
			Camera->GetCameraComponent()->SetFieldOfView(40.f);
		}
		Camera->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
		const float Yaw = Found->GetActorRotation().Yaw + Angle;
		const FVector Target = Found->GetActorLocation() + FVector(0.f, 0.f, 150.f);
		const FVector Eye = Target + FRotator(0.f, Yaw, 0.f).Vector() * Distance + FVector(0.f, 0.f, 0.42f * Distance);
		Camera->SetActorLocationAndRotation(Eye, (Target - Eye).Rotation());
		Camera->AttachToActor(Found, FAttachmentTransformRules::KeepWorldTransform);
		Player->SetViewTargetWithBlend(Camera);
		UE_LOG(LogATC, Display, TEXT("ATC.VehicleView: %s %d of %d at (%.0f, %.0f) m"), *Wanted, N, Count, Found->GetActorLocation().X / 100.f, Found->GetActorLocation().Y / 100.f);
	}

	FAutoConsoleCommandWithWorldAndArgs VehicleViewCommand(TEXT("ATC.VehicleView"),
		TEXT("ATC.VehicleView <model> [n] [distance m] [angle deg] | off: a camera beside the n-th ground vehicle showing SM_Veh_<model> (TankwagenWerk = at work)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&VehicleView));
}
