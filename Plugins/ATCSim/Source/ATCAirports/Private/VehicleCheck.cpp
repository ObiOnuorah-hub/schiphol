#include "GroundVehicle.h"
#include "ATCAircraft.h"
#include "AircraftMovementComponent.h"
#include "TrafficSubsystem.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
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
