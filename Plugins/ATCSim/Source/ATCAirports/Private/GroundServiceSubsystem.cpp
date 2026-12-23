#include "GroundServiceSubsystem.h"
#include "GroundObstacles.h"
#include "AircraftIdentityComponent.h"
#include "AircraftLightsComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "GroundVehicle.h"
#include "PushbackControllerComponent.h"
#include "RoadTrafficSubsystem.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "TimeOfDaySubsystem.h"
#include "TrafficSubsystem.h"
#include "WeatherSubsystem.h"
#include "Algo/AnyOf.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"
#include "TimerManager.h"

static TAutoConsoleVariable<int32> CVarGroundVehicles(TEXT("atc.GroundVehicles"), 1, TEXT("Ground vehicles at the stands: 1 = on, 0 = none (set it before Play)"));

bool UGroundServiceSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UGroundServiceSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UGroundServiceSubsystem, STATGROUP_Tickables);
}

void UGroundServiceSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	if (UTrafficSubsystem* Traffic = InWorld.GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->OnAircraftEvent.AddUniqueDynamic(this, &UGroundServiceSubsystem::HandleAircraftEvent);
	}
	if (CVarGroundVehicles.GetValueOnGameThread() != 0)
	{
		SetupDepots();   // the fuel trucks and the catering at their depots (GroundServiceDepots.cpp)
	}
}

void UGroundServiceSubsystem::Deinitialize()
{
	Crews.Reset();
	FollowMes.Reset();
	Tugs.Reset();
	Inbound.Reset();
	Depots.Reset();
	DepotVehicles.Reset();
	Waiting.Reset();
	Super::Deinitialize();
}

int32 UGroundServiceSubsystem::GetNumVehicles() const
{
	int32 Count = 0;
	for (const FGroundCrew& Crew : Crews)
	{
		for (const FGroundUnit& Unit : Crew.Units)
		{
			Count += Unit.Vehicle.IsValid() ? 1 : 0;
		}
	}
	return Count;
}

UStaticMesh* UGroundServiceSubsystem::Model(const TCHAR* Name)
{
	if (const TObjectPtr<UStaticMesh>* Known = Models.Find(Name))
	{
		return *Known;
	}
	const FString Package = FString::Printf(TEXT("/Game/Airports/Vehicles/SM_Veh_%s"), Name);
	UStaticMesh* Mesh = FPackageName::DoesPackageExist(Package) ? LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s.SM_Veh_%s"), *Package, Name)) : nullptr;
	Models.Add(Name, Mesh);
	return Mesh;
}

bool UGroundServiceSubsystem::IsWinter() const
{
	const UWeatherSubsystem* Weather = GetWorld()->GetSubsystem<UWeatherSubsystem>();
	return Weather && (Weather->GetCurrentWeather().Precipitation == EPrecipitationType::Snow || Weather->GetCurrentWeather().SnowCover > 0.1f);
}

TArray<FGroundUnit> UGroundServiceSubsystem::PlanUnits(const UAircraftTypeData* Type, bool bCargo, int32 Seed, bool bWinter)
{
	TArray<FGroundUnit> Units;
	if (!Type)
	{
		return Units;
	}
	const bool bWide = Type->AerodromeCode >= EAerodromeCode::E;
	const float Nose = Type->GetNoseOffsetCm();
	const float Span = Type->GetHalfSpanCm();
	const float Length = Type->GetLengthCm();
	// Half the width of the fuselage: 2 m for an A320, 3 m for a wide-body, the A380 3.6 m
	const float Half = Type->AerodromeCode >= EAerodromeCode::F ? 360.f : bWide ? 305.f : Type->LengthM < 37.f && Type->WingspanM < 30.f ? 155.f : 205.f;
	// The equipment area on the right, ahead of the wing: rows beside the nose, out of reach of the fuselage and the next stand's jet bridge
	const float Row0 = bWide ? 1500.f : 1050.f;
	const float RowStep = bWide ? 430.f : 390.f;
	// Around the wing: under its outer part (it is 4 m up there) or past its tip
	const float Outside = bWide ? 0.78f * Span : Span + 250.f;

	auto Add = [&Units](EGroundJob Job, const FVector& Wait, float WaitYaw, const FVector& Work, float WorkYaw, const TArray<FVector>& Way)
	{
		FGroundUnit& Unit = Units.AddDefaulted_GetRef();
		Unit.Job = Job;
		Unit.Wait = Wait;
		Unit.WaitYaw = WaitYaw;
		Unit.Work = Work;
		Unit.WorkYaw = WorkYaw;
		Unit.Way = Way;
	};
	auto Slot = [Nose, Row0, RowStep, bWide](int32 Row, int32 Column) { return FVector(Nose - (bWide ? 650.f : 450.f) - Column * (bWide ? 1300.f : 1050.f), Row0 + Row * RowStep, 0.f); };

	// The tug beside the nose, facing the way it drives off; its work is at the nose gear (ConnectTug)
	const FVector TugWait(Nose - 50.f, bWide ? 900.f : 620.f, 0.f);
	Add(EGroundJob::Tug, TugWait, 0.f, TugWait, 0.f, {});

	// Fuel: ahead of the right wing, outside the engine
	const FVector Fuel(FMath::Max(0.13f * Length, 0.2f * Nose), bWide ? 0.46f * Span : 0.5f * Span, 0.f);
	Add(EGroundJob::Fuel, Slot(0, 1), 180.f, Fuel, 180.f, {});

	if (bCargo)
	{
		// Freighters: container loaders at the side cargo door, behind the wing on the left in life, here on the right where the road is, and at the nose
		const FVector Main(-0.24f * Length, Half + 520.f, 0.f), Lower(Nose - 0.24f * Length, Half + 520.f, 0.f);
		Add(EGroundJob::Loader, Slot(1, 1), 180.f, Lower, -90.f, { FVector(Lower.X + 300.f, Half + 1500.f, 0.f), FVector(Lower.X, Half + 1100.f, 0.f) });
		Add(EGroundJob::Loader, Slot(2, 1), 180.f, Main, -90.f, { FVector(Nose - 1400.f, Outside, 0.f), FVector(Main.X + 200.f, Outside, 0.f), FVector(Main.X, Half + 1100.f, 0.f) });
		Add(EGroundJob::Baggage, Slot(2, 0), 180.f, FVector(Main.X - 100.f, Half + 1350.f, 0.f), 180.f, { FVector(Nose - 1400.f, Outside + 350.f, 0.f), FVector(Main.X + 1400.f, Outside + 350.f, 0.f), FVector(Main.X + 900.f, Half + 1350.f, 0.f) });
		return Units;
	}

	// Catering at the first door on the right (5 m behind the nose on a small one, 8 m on a wide-body): nose to the fuselage
	const FVector Door(Nose - (bWide ? 800.f : 520.f), Half + 500.f, 0.f);
	Add(EGroundJob::Catering, Slot(0, 0), 180.f, Door, -90.f, { FVector(Door.X + 60.f, Row0 + 250.f, 0.f), FVector(Door.X, Row0 - 100.f, 0.f) });

	// Baggage at the rear hold: the belt against the fuselage, the carts behind it
	const FVector Hold(-0.17f * Length, Half + 470.f, 0.f);
	Add(EGroundJob::Belt, Slot(1, 1), 180.f, Hold, -90.f, { FVector(Nose - 1500.f, Outside, 0.f), FVector(Hold.X + 300.f, Outside, 0.f), FVector(Hold.X, Half + 1050.f, 0.f) });
	Add(EGroundJob::Baggage, Slot(1, 0), 180.f, FVector(Hold.X - 200.f, Half + 1150.f, 0.f), 180.f,
		{ FVector(Nose - 1500.f, Outside + 300.f, 0.f), FVector(Hold.X + 1500.f, Outside + 300.f, 0.f), FVector(Hold.X + 1000.f, Half + 1150.f, 0.f) });
	if (bWide)
	{
		const FVector Front(Nose - 0.29f * Length, Half + 520.f, 0.f);
		Add(EGroundJob::Loader, Slot(2, 1), 180.f, Front, -90.f, { FVector(Front.X + 300.f, Half + 1600.f, 0.f), FVector(Front.X, Half + 1150.f, 0.f) });
		const FVector Aft(-0.33f * Length, Half + 500.f, 0.f);
		Add(EGroundJob::CateringAft, Slot(2, 0), 180.f, Aft, -90.f, { FVector(Nose - 1500.f, Outside + 100.f, 0.f), FVector(Aft.X + 300.f, Outside + 100.f, 0.f), FVector(Aft.X, Half + 1100.f, 0.f) });
	}
	// Now and then somebody else: maintenance, the airport's own car, the marechaussee
	if (Seed % 4 == 0)
	{
		const FVector Car(Nose + 100.f, Row0 + 3.f * RowStep, 0.f);
		Add(EGroundJob::Extra, Car, 180.f, FVector(Nose - 300.f, Row0 + 2.3f * RowStep, 0.f), 180.f, {});
	}
	if (bWinter)
	{
		Add(EGroundJob::Deice, FVector(Nose - 2200.f, Outside + 900.f, 0.f), 180.f, FVector(0.05f * Length, 0.62f * Span, 0.f), 180.f, { FVector(Nose - 1500.f, 0.8f * Span, 0.f) });
	}
	return Units;
}

// Who handles an airline at Schiphol (2026, until the new concession of 28-03-2027): KLM Ground Services for KLM, Transavia
// and SkyTeam (KLM blue, a third white with the blue logo), dnata for Emirates, the others spread over Swissport, Menzies,
// Aviapartner and dnata. The result is the end of the model name (Art/Voertuigen/gse_blender.py LIVERIES); "" = KLM blue.
FString UGroundServiceSubsystem::LiveryOf(const AATCAircraft* Aircraft, int32 Seed)
{
	const FString Airline = Aircraft && Aircraft->Identity ? Aircraft->Identity->Callsign.ToString().Left(3) : FString();
	static const TCHAR* const KlmGroundServices[] = { TEXT("KLM"), TEXT("KLC"), TEXT("TRA"), TEXT("AFR"), TEXT("DAL"), TEXT("KQA"), TEXT("CES"),
		TEXT("CAL"), TEXT("KAL"), TEXT("AMX"), TEXT("SVA"), TEXT("MEA"), TEXT("GIA"), TEXT("AEA"), TEXT("ROT"), TEXT("VIR"), TEXT("HVN"), TEXT("ARG") };
	if (Airline.IsEmpty() || Algo::AnyOf(KlmGroundServices, [&Airline](const TCHAR* Each) { return Airline == Each; }))
	{
		return Seed % 3 == 0 ? TEXT("Wit") : TEXT("");
	}
	if (Airline == TEXT("UAE"))
	{
		return TEXT("dnata");
	}
	static const TCHAR* const Others[] = { TEXT("Swissport"), TEXT("Menzies"), TEXT("Aviapartner"), TEXT("dnata") };
	return Others[GetTypeHash(Airline) % UE_ARRAY_COUNT(Others)];
}

// The model in the livery of the handler, or the KLM one when that livery is not there (yet)
UStaticMesh* UGroundServiceSubsystem::Variant(const TCHAR* Name, const FString& Livery)
{
	UStaticMesh* Mesh = Livery.IsEmpty() ? nullptr : Model(*(FString(Name) + Livery));
	return Mesh ? Mesh : Model(Name);
}

AGroundVehicle* UGroundServiceSubsystem::Spawn(EGroundJob Job, bool bWide, int32 Seed, const FVector& Place, float Yaw, const FString& Livery)
{
	UStaticMesh* Driving = nullptr;
	UStaticMesh* Working = nullptr;
	switch (Job)
	{
	case EGroundJob::Tug:         Driving = Variant(bWide ? TEXT("Pushback") : TEXT("PushbackKlein"), Livery); break;
	case EGroundJob::Fuel:        Driving = Model(TEXT("Tankwagen")); Working = Model(TEXT("TankwagenWerk")); break;   // working: platform up, hose to the pit
	case EGroundJob::Catering:
	case EGroundJob::CateringAft: Driving = Model(TEXT("Catering")); Working = Model(TEXT("CateringHoog")); break;
	case EGroundJob::Baggage:     Driving = Variant(TEXT("Bagage"), Livery); break;
	case EGroundJob::Belt:        Driving = Variant(TEXT("Transportband"), Livery); break;
	case EGroundJob::Loader:      Driving = Variant(TEXT("Containerlader"), Livery); Working = Variant(TEXT("ContainerladerHoog"), Livery); break;
	case EGroundJob::Follow:      Driving = Model(TEXT("FollowMe")); break;
	case EGroundJob::Deice:       Driving = Model(TEXT("Deicing")); Working = Model(TEXT("DeicingWerk")); break;   // working: the boom up over the wing
	default:                      Driving = Model(Seed % 3 == 0 ? TEXT("Onderhoud") : Seed % 3 == 1 ? TEXT("Havendienst") : TEXT("Marechaussee")); break;
	}
	if (!Driving)
	{
		return nullptr;   // Art/Voertuigen/import_vehicles.py puts them in the project
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AGroundVehicle* Vehicle = GetWorld()->SpawnActor<AGroundVehicle>(AGroundVehicle::StaticClass(), FTransform(FRotator(0.f, Yaw, 0.f), Place), Params);
	if (Vehicle)
	{
		Vehicle->SetModels(Driving, Working);
	}
	return Vehicle;
}

AGroundVehicle* UGroundServiceSubsystem::SpawnGAFuelTruck(bool bAvgas, const FVector& Place, float Yaw)
{
	UStaticMesh* Driving = CVarGroundVehicles.GetValueOnGameThread() == 0 ? nullptr : Model(bAvgas ? TEXT("TankwagenGAAvgas") : TEXT("TankwagenGAJet"));
	if (!Driving)
	{
		return nullptr;
	}
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	AGroundVehicle* Vehicle = GetWorld()->SpawnActor<AGroundVehicle>(AGroundVehicle::StaticClass(), FTransform(FRotator(0.f, Yaw, 0.f), Place), Params);
	if (Vehicle)
	{
		Vehicle->SetModels(Driving, Model(bAvgas ? TEXT("TankwagenGAAvgasWerk") : TEXT("TankwagenGAJetWerk")));
	}
	return Vehicle;
}

FGroundCrew* UGroundServiceSubsystem::CrewOf(const AATCAircraft* Aircraft)
{
	return Aircraft ? Crews.FindByPredicate([Aircraft](const FGroundCrew& Crew) { return Crew.Aircraft.Get() == Aircraft; }) : nullptr;
}

void UGroundServiceSubsystem::Place(FGroundCrew& Crew, int32 Index, bool bAtWork)
{
	FGroundUnit& Unit = Crew.Units[Index];
	if (AGroundVehicle* Vehicle = Unit.Vehicle.Get())
	{
		const FVector Local = bAtWork ? Unit.Work : Unit.Wait;
		const float Yaw = bAtWork ? Unit.WorkYaw : Unit.WaitYaw;
		Vehicle->StopDriving();
		Vehicle->SetActorLocationAndRotation(Crew.Origin.TransformPosition(Local), FRotator(0.f, Crew.Origin.Rotator().Yaw + Yaw, 0.f));
		Vehicle->SetWorking(bAtWork);
	}
	Unit.bAtWork = bAtWork;
}

void UGroundServiceSubsystem::Serve(AATCAircraft* Aircraft, bool bAtWork)
{
	AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
	if (!Stand || !Aircraft->AircraftType || CVarGroundVehicles.GetValueOnGameThread() == 0)
	{
		return;
	}
	FGroundCrew* Crew = Crews.FindByPredicate([Stand](const FGroundCrew& Each) { return Each.Stand.Get() == Stand; });
	if (Crew && Crew->Aircraft.Get() == Aircraft)
	{
		return;
	}
	const bool bWide = Aircraft->AircraftType->AerodromeCode >= EAerodromeCode::E;
	const int32 Seed = int32(GetTypeHash(Stand->StandTag.ToString()) & 0xFFFF);
	TArray<FGroundUnit> Plan = PlanUnits(Aircraft->AircraftType, Aircraft->AircraftType->IsFreighter(), Seed, IsWinter());
	const FTransform Origin(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation());
	const FString Livery = LiveryOf(Aircraft, Seed + int32(GetTypeHash(Aircraft->Identity ? Aircraft->Identity->Callsign : NAME_None) & 0xFF));
	if (!Crew)
	{
		Crew = &Crews.AddDefaulted_GetRef();
		Crew->Stand = Stand;
		Crew->Livery = Livery;
		for (FGroundUnit& Unit : Plan)
		{
			if (IsDepotJob(Unit.Job) && Depots.Num() > 0)
			{
				continue;   // fuel and catering come from their depots
			}
			Unit.Vehicle = Spawn(Unit.Job, bWide, Seed, Origin.TransformPosition(Unit.Wait), Origin.Rotator().Yaw + Unit.WaitYaw, Livery);
		}
	}
	else
	{
		// The vehicles that are here already take the new places; only what this type needs more comes extra
		for (FGroundUnit& Unit : Plan)
		{
			if (IsDepotJob(Unit.Job) && Depots.Num() > 0)
			{
				continue;
			}
			// another handler: its own vehicles come (fuel and catering are the same for everyone)
			FGroundUnit* Same = Crew->Livery != Livery && Unit.Job != EGroundJob::Fuel && Unit.Job != EGroundJob::Catering && Unit.Job != EGroundJob::CateringAft ? nullptr
				: Crew->Units.FindByPredicate([&Unit](const FGroundUnit& Old) { return Old.Job == Unit.Job && Old.Vehicle.IsValid(); });
			if (Same)
			{
				Unit.Vehicle = Same->Vehicle;
				Same->Vehicle = nullptr;
			}
			else
			{
				Unit.Vehicle = Spawn(Unit.Job, bWide, Seed, Origin.TransformPosition(Unit.Wait), Origin.Rotator().Yaw + Unit.WaitYaw, Livery);
			}
		}
		Crew->Livery = Livery;
		for (FGroundUnit& Old : Crew->Units)
		{
			if (AGroundVehicle* Left = Old.Vehicle.Get())
			{
				if (const FDepotVehicle* Entry = FindDepotVehicle(Left))
				{
					JobDone(Left, Entry->JobId);   // its job at the one before is over: home
				}
				else
				{
					Left->Destroy();
				}
			}
		}
	}
	Crew->Aircraft = Aircraft;
	Crew->Origin = Origin;
	Crew->Units = MoveTemp(Plan);
	for (int32 Index = 0; Index < Crew->Units.Num(); ++Index)
	{
		const EGroundJob Job = Crew->Units[Index].Job;
		if (Job == EGroundJob::Tug || Job == EGroundJob::Deice)
		{
			continue;   // later: the push, the de-icing before it
		}
		const bool bFromDepot = IsDepotJob(Job) && Depots.Num() > 0;
		if (bAtWork)
		{
			// At the start a quarter of the fuel trucks and the catering are still at work there
			if (bFromDepot && FMath::FRand() < 0.25f)
			{
				SpawnAtWork(*Crew, Index, bWide, Seed + Index);
			}
			Place(*Crew, Index, true);
		}
		else
		{
			// Engines off, beacon off: then they come, one after the other
			FTimerHandle Handle;
			GetWorld()->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, WeakStand = Crew->Stand, WeakAircraft = Crew->Aircraft, Index, bFromDepot]()
			{
				FGroundCrew* Now = Crews.FindByPredicate([WeakStand](const FGroundCrew& Each) { return Each.Stand == WeakStand; });
				if (Now && WeakAircraft.IsValid() && Now->Aircraft == WeakAircraft && Now->Units.IsValidIndex(Index) && WeakAircraft->PushbackController->GetState() != EPushbackState::Pushing)
				{
					if (bFromDepot)
					{
						CallFromDepot(*Now, Index);
					}
					else
					{
						SendToWork(*Now, Index);
					}
				}
			}), 24.f + Index * 7.f + FMath::FRandRange(0.f, 10.f), false);
		}
	}
}

void UGroundServiceSubsystem::SendToWork(FGroundCrew& Crew, int32 Index)
{
	FGroundUnit& Unit = Crew.Units[Index];
	AGroundVehicle* Vehicle = Unit.Vehicle.Get();
	if (!Vehicle || Unit.bAtWork)
	{
		return;
	}
	TArray<FVector> Points;
	for (const FVector& Local : Unit.Way)
	{
		Points.Add(Crew.Origin.TransformPosition(Local));
	}
	Points.Add(Crew.Origin.TransformPosition(Unit.Work));
	Unit.bAtWork = true;
	Vehicle->Drive(Points, 9.f, false, [Weak = TWeakObjectPtr<AGroundVehicle>(Vehicle)]()
	{
		if (Weak.IsValid())
		{
			Weak->SetWorking(true);
		}
	});
}

void UGroundServiceSubsystem::SendToWait(FGroundCrew& Crew, int32 Index)
{
	FGroundUnit& Unit = Crew.Units[Index];
	AGroundVehicle* Vehicle = Unit.Vehicle.Get();
	if (!Vehicle || !Unit.bAtWork)
	{
		return;
	}
	Unit.bAtWork = false;
	Vehicle->SetWorking(false);
	// Nose to the fuselage: first back off from it, then drive off
	TArray<FVector> Points;
	for (int32 Step = Unit.Way.Num() - 1; Step >= 0; --Step)
	{
		Points.Add(Crew.Origin.TransformPosition(Unit.Way[Step]));
	}
	Points.Add(Crew.Origin.TransformPosition(Unit.Wait));
	const float Yaw = Crew.Origin.Rotator().Yaw + Unit.WaitYaw;
	TWeakObjectPtr<AGroundVehicle> Weak = Vehicle;
	if (FMath::IsNearlyEqual(Unit.WorkYaw, -90.f, 1.f) && Points.Num() > 1)
	{
		const FVector Off = Points[0];
		Points.RemoveAt(0);
		Vehicle->Drive({ Off }, 5.f, true, [Weak, Points]()
		{
			if (Weak.IsValid())
			{
				Weak->Drive(Points, 9.f);
			}
		});
	}
	else
	{
		Vehicle->Drive(Points, 9.f);
	}
}

void UGroundServiceSubsystem::Leave(AATCAircraft* Aircraft)
{
	if (FGroundCrew* Crew = CrewOf(Aircraft))
	{
		// Who did not come yet does not come any more
		Waiting.RemoveAll([Crew](const TPair<TWeakObjectPtr<AStand>, int32>& Job) { return Job.Key == Crew->Stand; });
		for (int32 Index = 0; Index < Crew->Units.Num(); ++Index)
		{
			if (Crew->Units[Index].Job == EGroundJob::Deice)
			{
				SendToWork(*Crew, Index);   // last of all, just before the push
			}
			else if (const FDepotVehicle* Entry = FindDepotVehicle(Crew->Units[Index].Vehicle.Get()))
			{
				JobDone(Crew->Units[Index].Vehicle, Entry->JobId);   // not done yet: it goes anyway
			}
			else if (IsDepotJob(Crew->Units[Index].Job) && Depots.Num() > 0)
			{
				continue;
			}
			else if (Crew->Units[Index].Job != EGroundJob::Tug)
			{
				SendToWait(*Crew, Index);
			}
		}
	}
}

void UGroundServiceSubsystem::ConnectTug(AATCAircraft* Aircraft)
{
	FGroundCrew* Crew = CrewOf(Aircraft);
	if (!Crew)
	{
		return;
	}
	for (int32 Index = 0; Index < Crew->Units.Num(); ++Index)
	{
		FGroundUnit& Unit = Crew->Units[Index];
		AGroundVehicle* Tug = Unit.Vehicle.Get();
		if (Unit.Job == EGroundJob::Deice)
		{
			SendToWait(*Crew, Index);
		}
		if (Unit.Job != EGroundJob::Tug || !Tug)
		{
			continue;
		}
		// Past the nose, then backwards onto the nose gear
		const float Gear = Aircraft->AircraftType->GetWheelbaseCm();
		const float Reach = Tug->Body->GetStaticMesh() ? 0.5f * float(Tug->Body->GetStaticMesh()->GetBoundingBox().GetSize().X) - 130.f : 290.f;
		const TArray<FVector> Out = { Crew->Origin.TransformPosition(FVector(Unit.Wait.X + 220.f, Unit.Wait.Y - 60.f, 0.f)), Crew->Origin.TransformPosition(FVector(FMath::Max(Gear + Reach + 520.f, Unit.Wait.X + 420.f), 300.f, 0.f)) };
		const TArray<FVector> Back = { Crew->Origin.TransformPosition(FVector(Gear + Reach + 150.f, 20.f, 0.f)), Crew->Origin.TransformPosition(FVector(Gear + Reach, 0.f, 0.f)) };
		TWeakObjectPtr<AGroundVehicle> Weak = Tug;
		Tug->Drive(Out, 6.f, false, [Weak, Back]()
		{
			if (Weak.IsValid())
			{
				Weak->Drive(Back, 2.5f, true);
			}
		});
		Tugs.Add(Aircraft, Tug);
	}
}

void UGroundServiceSubsystem::ReleaseTug(AATCAircraft* Aircraft)
{
	// A tug without a crew (BringHangarTug: a general aviation pushback at Schiphol-Oost, 22-12-2026): off to the side and back to
	// where it came from, then gone (else it stood there detached for good)
	if (HangarTugHomes.Contains(Aircraft) && Tugs.Contains(Aircraft))
	{
		KeepTowTug(Aircraft);
		ReleaseTowTug(Aircraft, true);
		return;
	}
	TWeakObjectPtr<AGroundVehicle> Weak;
	if (!Tugs.RemoveAndCopyValue(Aircraft, Weak) || !Weak.IsValid())
	{
		return;
	}
	AGroundVehicle* Tug = Weak.Get();
	Tug->Detach();
	// Off ahead of the nose, aside, and back to its place at the stand
	FGroundCrew* Crew = Crews.FindByPredicate([Tug](const FGroundCrew& Each)
	{
		return Each.Units.ContainsByPredicate([Tug](const FGroundUnit& Unit) { return Unit.Vehicle.Get() == Tug; });
	});
	if (!Crew)
	{
		return;
	}
	const FGroundUnit* Unit = Crew->Units.FindByPredicate([Tug](const FGroundUnit& Each) { return Each.Vehicle.Get() == Tug; });
	const float Span = Aircraft->AircraftType ? Aircraft->AircraftType->GetHalfSpanCm() : 1800.f;
	const FVector Forward = Tug->GetActorForwardVector();
	const FVector Home = Crew->Origin.TransformPosition(Unit->Wait);
	// Back onto the stand over its right side (the left one has the jet bridge): behind the parked wings, then beside the nose
	const FVector Tail = Crew->Origin.TransformPosition(FVector(-Span * 0.9f, FMath::Max(0.55f * Span, 900.f), 0.f));
	const float Yaw = Crew->Origin.Rotator().Yaw + Unit->WaitYaw;
	TWeakObjectPtr<AGroundVehicle> Again = Tug;
	Tug->Drive({ Tug->GetActorLocation() + Forward * 900.f, Tail, Crew->Origin.TransformPosition(FVector(Unit->Wait.X - 900.f, Unit->Wait.Y, 0.f)), Home }, 12.f, false, [Again, Yaw]()
	{
		if (Again.IsValid())
		{
			Again->SetActorRotation(FRotator(0.f, Yaw, 0.f));
		}
	});
}

void UGroundServiceSubsystem::StartFollowMe(AATCAircraft* Aircraft)
{
	// The A380 is always led in, a 747 one in three (user 16-12-2026: "not every 747 needs a follow-me"), now and then another stranger
	const bool bSuper = Aircraft->AircraftType && Aircraft->AircraftType->WakeCategory == EWakeCategory::Super;
	const bool bJumbo = Aircraft->AircraftType && (Aircraft->AircraftType->ICAOType == TEXT("B744") || Aircraft->AircraftType->ICAOType == TEXT("B748"));
	const bool bHome = Aircraft->Identity->Callsign.ToString().StartsWith(TEXT("KL")) || Aircraft->Identity->Callsign.ToString().StartsWith(TEXT("TRA"));
	const uint32 Hash = GetTypeHash(Aircraft->Identity->Callsign);
	const bool bLed = bSuper || (bJumbo ? Hash % 3 == 0 : !bHome && Hash % 8 == 0);
	if (CVarGroundVehicles.GetValueOnGameThread() == 0 || !Aircraft->TaxiController->Route || !bLed || FollowMes.Num() >= 3)
	{
		return;
	}
	FFollowMe Follow;
	Follow.Aircraft = Aircraft;
	// It joins once the aircraft has left the runway, from the side of the taxiway ahead
	Follow.Lead = 12000.f;
	FollowMes.Add(Follow);
}

void UGroundServiceSubsystem::UpdateFollowMe(float DeltaTime)
{
	for (int32 Index = FollowMes.Num() - 1; Index >= 0; --Index)
	{
		FFollowMe& Follow = FollowMes[Index];
		AATCAircraft* Aircraft = Follow.Aircraft.Get();
		AGroundVehicle* Car = Follow.Car.Get();
		const ATaxiRoute* Route = Aircraft ? Aircraft->TaxiController->Route.Get() : nullptr;
		const ETaxiState State = Aircraft ? Aircraft->TaxiController->GetState() : ETaxiState::Idle;
		const bool bTaxiing = Route && (State == ETaxiState::Taxiing || State == ETaxiState::Braking || State == ETaxiState::Holding);
		if (!Follow.bDone && bTaxiing)
		{
			const USplineComponent* Line = Route->Spline;
			const float NoseAt = Aircraft->Movement->Distance + Aircraft->GetNoseOffsetCm();
			// Off the runway: 250 m along the arrival route
			if (!Car && Aircraft->Movement->Distance > 25000.f && Aircraft->Movement->Distance + 35000.f < Line->GetSplineLength())
			{
				Car = Spawn(EGroundJob::Follow, false, 0, UAircraftMovementComponent::PointOn(Line, NoseAt + Follow.Lead), 0.f);
				Follow.Car = Car;
				// It drives on the aircraft's own line ahead of it: never in that one's way (Phase 2 B10 look-ahead)
				if (UGroundObstacleSubsystem* Obstacles = Car ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
				{
					Obstacles->SetWith(Car, Aircraft);
					Obstacles->SetMoving(Car, true);
				}
			}
			if (Car)
			{
				// 45 to 70 m ahead of the nose, further when it goes faster; smooth, also when the aircraft stops
				const float Want = 4500.f + Aircraft->Movement->Speed * 2.5f;
				Follow.Lead = FMath::FInterpTo(Follow.Lead, Want, DeltaTime, 0.4f);
				const float At = FMath::Min(NoseAt + Follow.Lead, Line->GetSplineLength() - 1000.f);
				const FVector Place = UAircraftMovementComponent::PointOn(Line, At);
				const FVector Ahead = UAircraftMovementComponent::PointOn(Line, At + 200.f) - Place;
				Car->SetActorLocationAndRotation(Place, FRotator(0.f, Ahead.IsNearlyZero() ? Car->GetActorRotation().Yaw : Ahead.Rotation().Yaw, 0.f));
				// Near the stand it drives off to the right
				if (Line->GetSplineLength() - NoseAt < 12000.f)
				{
					Follow.bDone = true;
					Follow.DoneAt = GetWorld()->GetTimeSeconds();
					const FVector Dir = Ahead.GetSafeNormal2D();
					const FVector Right(-Dir.Y, Dir.X, 0.f);
					Car->Drive({ Place + Dir * 1500.f + Right * 600.f, Place + Dir * 2600.f + Right * (Aircraft->AircraftType ? Aircraft->AircraftType->GetHalfSpanCm() + 600.f : 3000.f) }, 14.f);
				}
			}
			continue;
		}
		Follow.bDone = true;
		// Done: gone when nobody looks at it
		if (!Car || (!Car->IsDriving() && GetWorld()->GetTimeSeconds() - Follow.DoneAt > 20.f && !Car->WasRecentlyRendered(1.f)) || GetWorld()->GetTimeSeconds() - Follow.DoneAt > 600.f)
		{
			if (Car)
			{
				Car->Destroy();
			}
			FollowMes.RemoveAt(Index);
		}
	}
}

void UGroundServiceSubsystem::HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
	if (!Aircraft)
	{
		return;
	}
	if (EventTag == TAG_ATC_Event_Taxi_Arrived && !Aircraft->Identity->bRemoveAtRouteEnd)
	{
		// (At the end of a tow: at a hangar, no crew; UHangarTowSubsystem lets the tug go)
		if (!(Aircraft->Identity->bTowToHangar && Aircraft->PushbackController->GetState() == EPushbackState::Completed))
		{
			Serve(Aircraft, false);
		}
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Landed)
	{
		StartFollowMe(Aircraft);
		if (!Aircraft->Identity->bRemoveAtRouteEnd && Depots.Num() > 0)
		{
			Inbound.AddUnique(Aircraft);   // CheckStaging calls ahead when it is near its stand
		}
	}
	else if (EventTag == TAG_ATC_Event_Pushback_State && Detail == TEXT("DoorsClosing"))
	{
		Leave(Aircraft);
	}
	else if (EventTag == TAG_ATC_Event_Pushback_State && Detail == TEXT("TugConnecting"))
	{
		Leave(Aircraft);
		ConnectTug(Aircraft);
	}
	else if (EventTag == TAG_ATC_Event_Pushback_State && Detail == TEXT("Pushing"))
	{
		if (AGroundVehicle* Tug = Tugs.FindRef(Aircraft).Get())
		{
			Tug->AttachTo(Aircraft);
		}
	}
	else if (EventTag == TAG_ATC_Event_Pushback_Completed && Aircraft->PushbackController->GetRequest().bTow)
	{
		KeepTowTug(Aircraft);   // it pulls the aircraft on to the hangar
	}
	else if (EventTag == TAG_ATC_Event_Pushback_Completed || (EventTag == TAG_ATC_Event_Traffic_Removed && Tugs.Contains(Aircraft)))
	{
		ReleaseTug(Aircraft);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed && TowTugs.Contains(Aircraft))
	{
		ReleaseTowTug(Aircraft);
	}
}

void UGroundServiceSubsystem::KeepTowTug(AATCAircraft* Aircraft)
{
	TWeakObjectPtr<AGroundVehicle> Weak;
	if (!Tugs.RemoveAndCopyValue(Aircraft, Weak) || !Weak.IsValid())
	{
		return;
	}
	FTowTug Entry;
	Entry.Tug = Weak;
	// Out of its crew: a next aircraft on that stand gets a tug of its own (Serve)
	for (FGroundCrew& Crew : Crews)
	{
		for (FGroundUnit& Unit : Crew.Units)
		{
			if (Unit.Vehicle == Weak)
			{
				Entry.Stand = Crew.Stand;
				Entry.Home = Crew.Origin.TransformPosition(Unit.Wait);
				Entry.HomeYaw = Crew.Origin.Rotator().Yaw + Unit.WaitYaw;
				Unit.Vehicle = nullptr;
			}
		}
	}
	// A hangar's own tug (BringHangarTug): its place there
	FTransform HangarHome;
	if (!Entry.Stand.IsValid() && HangarTugHomes.RemoveAndCopyValue(Aircraft, HangarHome))
	{
		Entry.Home = HangarHome.GetLocation();
		Entry.HomeYaw = HangarHome.Rotator().Yaw;
	}
	TowTugs.Add(Aircraft, Entry);
}

AGroundVehicle* UGroundServiceSubsystem::GetTowTug(const AATCAircraft* Aircraft) const
{
	for (const TPair<TWeakObjectPtr<AATCAircraft>, FTowTug>& Each : TowTugs)
	{
		if (Each.Key.Get() == Aircraft)
		{
			return Each.Value.Tug.Get();
		}
	}
	return nullptr;
}

void UGroundServiceSubsystem::ReleaseTowTug(AATCAircraft* Aircraft, bool bSideways)
{
	FTowTug Entry;
	if (!TowTugs.RemoveAndCopyValue(Aircraft, Entry) || !Entry.Tug.IsValid())
	{
		return;
	}
	AGroundVehicle* Tug = Entry.Tug.Get();
	Tug->Detach();
	// Off the nose gear: a little ahead, a U-turn to the right, back past the wingtip and behind the wing; from there over
	// the nearest service road home (in the axes of the aircraft: X ahead of the nose gear, Y to the right)
	const float HalfSpan = Aircraft && Aircraft->AircraftType ? Aircraft->AircraftType->GetHalfSpanCm() : 1800.f;
	const float Wheelbase = Aircraft && Aircraft->AircraftType ? Aircraft->AircraftType->GetWheelbaseCm() : 1500.f;
	const FVector Gear = Aircraft ? Aircraft->NoseGear->GetComponentLocation() : Tug->GetActorLocation();
	const FTransform Axes(FRotator(0.f, Aircraft ? Aircraft->GetActorRotation().Yaw : Tug->GetActorRotation().Yaw, 0.f), Gear);
	const float Out = HalfSpan + 1200.f;
	// On a stand (a tow back from a hangar) the building is ahead: out to the side from under the nose
	const TArray<FVector> Depart = bSideways
		? TArray<FVector>{ Axes.TransformPosition(FVector(500.f, 500.f, 0.f)), Axes.TransformPosition(FVector(400.f, 1500.f, 0.f)),
			Axes.TransformPosition(FVector(-200.f, Out, 0.f)), Axes.TransformPosition(FVector(-Wheelbase - 1500.f, Out, 0.f)) }
		: TArray<FVector>{ Axes.TransformPosition(FVector(1100.f, 0.f, 0.f)), Axes.TransformPosition(FVector(1800.f, 700.f, 0.f)),
			Axes.TransformPosition(FVector(1100.f, 1500.f, 0.f)), Axes.TransformPosition(FVector(-200.f, Out, 0.f)), Axes.TransformPosition(FVector(-Wheelbase - 1500.f, Out, 0.f)) };
	const FVector HomeAhead = FRotator(0.f, Entry.HomeYaw, 0.f).Vector();
	const TArray<FVector> Approach = { Entry.Home - HomeAhead * 900.f, Entry.Home };
	TWeakObjectPtr<UGroundServiceSubsystem> Self(this);
	TWeakObjectPtr<AGroundVehicle> Weak = Tug;
	auto Home = [Self, Weak, Entry]()
	{
		UGroundServiceSubsystem* Service = Self.Get();
		AGroundVehicle* Vehicle = Weak.Get();
		if (!Service || !Vehicle)
		{
			return;
		}
		--Service->ReturningTugs;
		if (URoadTrafficSubsystem* Road = Service->GetWorld()->GetSubsystem<URoadTrafficSubsystem>())
		{
			Road->RemoveErrand(Vehicle);
		}
		// A hangar's own tug (a tow back to a gate): into its hangar
		if (!Entry.Stand.IsValid())
		{
			UE_LOG(LogATC, Display, TEXT("Tow tug %s is back at the hangar"), *Vehicle->GetName());
			Vehicle->Destroy();
			return;
		}
		// Its crew's tug again, else into the depot
		for (FGroundCrew& Crew : Service->Crews)
		{
			if (Crew.Stand != Entry.Stand)
			{
				continue;
			}
			for (FGroundUnit& Unit : Crew.Units)
			{
				if (Unit.Job == EGroundJob::Tug && !Unit.Vehicle.IsValid())
				{
					Unit.Vehicle = Vehicle;
					Vehicle->SetActorRotation(FRotator(0.f, Entry.HomeYaw, 0.f));
					UE_LOG(LogATC, Display, TEXT("Tow tug %s is back at its stand"), *Vehicle->GetName());
					return;
				}
			}
		}
		UE_LOG(LogATC, Display, TEXT("Tow tug %s is back; its stand has a tug, it goes into the depot"), *Vehicle->GetName());
		Vehicle->Destroy();
	};
	++ReturningTugs;
	URoadTrafficSubsystem* Road = GetWorld()->GetSubsystem<URoadTrafficSubsystem>();
	if ((Entry.Stand.IsValid() || !Entry.Home.IsZero()) && Road && Road->SendErrand(Tug, Depart, Approach, 1.f, Home))
	{
		UE_LOG(LogATC, Display, TEXT("Tow tug %s let go of %s, back to its stand over the service roads"), *Tug->GetName(),
			Aircraft ? *Aircraft->Identity->Callsign.ToString() : TEXT("?"));
		return;
	}
	// No way over the roads (or no stand to go back to): only round the wing, and it stays parked there (21-12-2026 user spec
	// "ground vehicle road network": never straight over the apron; no route: keep it parked)
	UE_LOG(LogATC, Warning, TEXT("Tow tug %s: no way back over the service roads, it stays parked by the aircraft"), *Tug->GetName());
	Tug->Drive(Depart, 6.f, false, [Self]()
	{
		if (Self.IsValid())
		{
			--Self->ReturningTugs;
		}
	});
}

void UGroundServiceSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (FollowMes.Num() > 0)
	{
		UpdateFollowMe(DeltaTime);
	}
	// Aircraft that were put on their stands at the start (and by scenarios): their vehicles stand around them already
	CheckTimer -= DeltaTime;
	if (CheckTimer > 0.f)
	{
		return;
	}
	CheckTimer = 2.f;
	CheckStaging();
	// A map with the environment rig can be dark; the EHAM map's own light is always day
	const UWeatherSubsystem* Weather = GetWorld()->GetSubsystem<UWeatherSubsystem>();
	const UTimeOfDaySubsystem* TimeOfDay = GetWorld()->GetSubsystem<UTimeOfDaySubsystem>();
	UAircraftLightsComponent::SetNight(GetWorld(), Weather && Weather->HasRig() && TimeOfDay && TimeOfDay->GetDayPhase() != EDayPhase::Day);
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (Traffic && Weather && Weather->HasRig())
	{
		const FWeatherState State = Weather->GetCurrentWeather();
		Traffic->WindSpeedKt = State.WindSpeedKt;
		Traffic->WindFromDeg = State.WindDirectionDeg;
		// Phase 3 (B11): visibility, cloud base, rain and snow too; UpdateWeatherOps turns them into LVP and the runway condition
		Traffic->VisibilityM = State.VisibilityM;
		Traffic->CloudBaseFt = State.CloudBaseFt;
		Traffic->RainRate = State.Precipitation == EPrecipitationType::Rain ? State.PrecipitationRate : 0.f;
		Traffic->bSnowing = State.Precipitation == EPrecipitationType::Snow && State.PrecipitationRate > 0.f;
		Traffic->SnowCover = State.SnowCover;
		Traffic->Wetness = State.Wetness;
		if (TimeOfDay)
		{
			Traffic->SunElevationDeg = TimeOfDay->GetSunElevation();
		}
		Traffic->UpdateWeatherOps();
	}
	if (!Traffic || CVarGroundVehicles.GetValueOnGameThread() == 0)
	{
		return;
	}
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		if (Aircraft && Aircraft->Identity->Stand && Aircraft->Identity->Stand->GetOccupant() == Aircraft && Aircraft->PushbackController->GetState() == EPushbackState::Parked
			&& Aircraft->TaxiController->GetState() == ETaxiState::Idle && !Aircraft->IsLanding() && !CrewOf(Aircraft)
			&& FVector::DistSquared2D(Aircraft->GetActorLocation(), Aircraft->Identity->Stand->GetActorLocation()) < FMath::Square(2000.f))
		{
			Serve(Aircraft, true);
		}
	}
}

bool UGroundServiceSubsystem::BringHangarTug(AATCAircraft* Aircraft)
{
	if (!Aircraft || !Aircraft->AircraftType || !Aircraft->Identity || Tugs.Contains(Aircraft) || CVarGroundVehicles.GetValueOnGameThread() == 0)
	{
		return false;
	}
	// Beside the nose, then past it and backwards onto the nose gear: the same way as a stand's tug (ConnectTug)
	const bool bWide = Aircraft->AircraftType->AerodromeCode >= EAerodromeCode::E;
	const FTransform Origin(FRotator(0.f, Aircraft->GetActorRotation().Yaw, 0.f), Aircraft->GetActorLocation());
	const float Gear = Aircraft->AircraftType->GetWheelbaseCm();
	const FVector Wait(Gear - 300.f, bWide ? 1900.f : 1600.f, 0.f);
	const int32 Seed = int32(GetTypeHash(Aircraft->Identity->Callsign) & 0xFFFF);
	// Small general aviation (code A and B) gets a small tug with a tow bar, one in three a towing robot that clamps the nose wheel
	// (user 22-12-2026: "the small prop planes use a very small tug for pushback and some use those small robots")
	const bool bSmall = Aircraft->AircraftType->AerodromeCode <= EAerodromeCode::B;
	// The robot rides under the nose: not under the propeller of a single-engine one; half of the twins and jets
	const FString Icao = Aircraft->AircraftType->ICAOType.ToString();
	const bool bNoseProp = Icao == TEXT("SR22") || Icao == TEXT("P28A") || Icao == TEXT("TBM9") || Icao == TEXT("C208") || Icao == TEXT("PC12");
	const bool bRobot = bSmall && !bNoseProp && Seed % 2 == 0;
	// Where the nose wheel and the nose really are (measured on the model, ATCExampleContent: the light points and NoseOffsetM)
	const FAircraftLightPoints& Points = Aircraft->AircraftType->Lights;
	const float GearX = bSmall && Points.IsSet() ? float(Points.NoseGear.X) - 25.f : Gear;
	const float NoseX = Aircraft->AircraftType->GetNoseOffsetCm();
	UStaticMesh* SmallModel = bSmall ? Model(bRobot ? TEXT("PushbackRobot") : TEXT("PushbackGA")) : nullptr;
	AGroundVehicle* Tug = nullptr;
	if (SmallModel)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		Tug = GetWorld()->SpawnActor<AGroundVehicle>(AGroundVehicle::StaticClass(), FTransform(Origin.Rotator(), Origin.TransformPosition(Wait)), Params);
		if (Tug)
		{
			Tug->SetModels(SmallModel, nullptr);
		}
	}
	else
	{
		Tug = Spawn(EGroundJob::Tug, bWide, Seed, Origin.TransformPosition(Wait), Origin.Rotator().Yaw, LiveryOf(Aircraft, Seed));
	}
	if (!Tug)
	{
		return false;
	}
	// From the nose wheel to the middle of the tug: the eye of the small tug's tow bar is 3.2 m behind it (Art/Voertuigen/gse_blender.py
	// ga_tug), the robot's clamp 0.55 m; a big tug's cradle 1.3 m inside its back
	// (the small tug at least 0.8 m clear of the nose or the spinner: its back is 1.25 m behind its middle)
	const float Reach = SmallModel ? (bRobot ? 55.f : FMath::Max(320.f, NoseX + 80.f + 125.f - GearX))
		: Tug->Body->GetStaticMesh() ? 0.5f * float(Tug->Body->GetStaticMesh()->GetBoundingBox().GetSize().X) - 130.f : 290.f;
	const float At = SmallModel ? GearX : Gear;
	if (SmallModel)
	{
		// Held there while pushing too (AGroundVehicle::Tick), not at the aircraft's NoseGear with a towbarless tug's reach
		Tug->TowPivotCm = At;
		Tug->TowReachCm = Reach;
	}
	const TArray<FVector> Out = { Origin.TransformPosition(FVector(Wait.X + 220.f, Wait.Y - 60.f, 0.f)), Origin.TransformPosition(FVector(FMath::Max(At + Reach + 520.f, Wait.X + 420.f), 300.f, 0.f)) };
	const TArray<FVector> Back = { Origin.TransformPosition(FVector(At + Reach + 150.f, 20.f, 0.f)), Origin.TransformPosition(FVector(At + Reach, 0.f, 0.f)) };
	TWeakObjectPtr<AGroundVehicle> Weak = Tug;
	Tug->Drive(Out, 6.f, false, [Weak, Back]()
	{
		if (Weak.IsValid())
		{
			Weak->Drive(Back, 2.5f, true);
		}
	});
	Tugs.Add(Aircraft, Tug);
	HangarTugHomes.Add(Aircraft, FTransform(Origin.Rotator(), Origin.TransformPosition(Wait)));
	UE_LOG(LogATC, Display, TEXT("Hangar tug %s (%s) comes for %s (%s): nose wheel %.1f m, nose %.1f m ahead of its middle, the tug %.1f m ahead of the wheel"),
		*Tug->GetName(), !SmallModel ? TEXT("tug") : bRobot ? TEXT("towing robot") : TEXT("small tug with a tow bar"), *Aircraft->Identity->Callsign.ToString(), *Icao,
		At / 100.f, NoseX / 100.f, Reach / 100.f);
	return true;
}
