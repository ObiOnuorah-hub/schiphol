#include "AirportLightsSubsystem.h"
#include "AirportMastData.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TimeOfDaySubsystem.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "WeatherSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SpotLightComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/PackageName.h"

namespace
{
	TAutoConsoleVariable<int32> CVarRunwayLights(TEXT("atc.RunwayLights"), 1,
		TEXT("Runway lights: 0 = off, 1 = the runways in use, in their direction (default), 2 = every runway (unused ones by the wind), 3 = every runway as a landing runway into the wind (to check the approach lights, PAPI and thresholds of each end)"));
	TAutoConsoleVariable<float> CVarRunwayLightsDay(TEXT("atc.RunwayLightsDay"), 0.45f,
		TEXT("Brightness of the runway lights by day (1 = as at night)"));
	TAutoConsoleVariable<int32> CVarTaxiEdgeLights(TEXT("atc.TaxiEdgeLights"), 1,
		TEXT("Blue taxiway edge lights at night and in low visibility: 0 = never, 1 = yes, 2 = always (also by day)"));
	TAutoConsoleVariable<int32> CVarTaxiCentreLights(TEXT("atc.TaxiCentreLights"), 1,
		TEXT("Green taxiway centreline lights in the pavement (green and yellow on the runway exits) at night and in low visibility: 0 = never, 1 = yes, 2 = always"));
	TAutoConsoleVariable<int32> CVarTaxiEdgeStraights(TEXT("atc.TaxiEdgeStraights"), 0,
		TEXT("Blue taxiway edge lights on the straight parts too (every 30 m): 0 = no, only in the curves as at Schiphol (eAIP AD 2.9: blue reflectors on the straights), 1 = yes (the older look). Read when the lights are built"));
	TAutoConsoleVariable<int32> CVarStopBars(TEXT("atc.StopBars"), 1,
		TEXT("Red stop bars at the runway-holding points, off while an aircraft that has its clearance over the bar comes up to it and goes over (not for one that still has to stop there): 0 = never, 1 = in low visibility (RVR 1500 m or less) and H24 at the NO ENTRY taxiways and the runway crossings (eAIP AD 2.9), 2 = always"));
	TAutoConsoleVariable<int32> CVarGuardLights(TEXT("atc.RunwayGuardLights"), 1,
		TEXT("Yellow runway guard lights that flash by turns beside the runway-holding points: 0 = off, 1 = on (day and night)"));
	TAutoConsoleVariable<int32> CVarApronLights(TEXT("atc.ApronLights"), 1,
		TEXT("Apron floodlights over the stands at night: 0 = none, 1 = yes"));
	TAutoConsoleVariable<int32> CVarHighwayLights(TEXT("atc.HighwayLights"), 0,
		TEXT("The lower road masts of the map (under 24 m) away from the aprons and taxiways, along the motorways: 0 off (user 22-12-2026: \"remove the light from the highway\"), 1 on"));
	TAutoConsoleVariable<int32> CVarMastLights(TEXT("atc.MastLights"), 160,
		TEXT("Light masts of the map that light the apron at night: the nearest this many to the camera, taller ones count nearer (all of them glow)"));
	TAutoConsoleVariable<int32> CVarLampPostLights(TEXT("atc.LampPostLights"), 120,
		TEXT("Lamp posts along the roads that light the ground at night: the nearest this many to the camera (all of them glow)"));
	TAutoConsoleVariable<float> CVarApronCandela(TEXT("atc.ApronLightCandela"), 30000.f,
		TEXT("Brightness of one apron floodlight (candela)"));

	const FLinearColor White(1.f, 0.93f, 0.8f), Yellow(1.f, 0.66f, 0.05f), Red(1.f, 0.04f, 0.02f), Green(0.06f, 1.f, 0.32f),
		Blue(0.05f, 0.22f, 1.f), Sodium(1.f, 0.84f, 0.62f);

	/** Per runway end, from the eAIP of LVNL (EHAM AD 2.9, AD 2.12 and AD 2.14, AIRAC AMDT 12-2026): approach lights (m, 0
	 * none), simple (SALS) or CAT II/III, touchdown zone lights, PAPI (0 none, 1 left, 2 both sides) and its angle, a displaced
	 * threshold (m in from the runway end, worked out from the THR and RWY end coordinates of AD 2.12), how far a runway from
	 * this end stops short of the far end (36R: "no lights beyond displaced RWY-end", up to the threshold of 18L), and the
	 * spacing of the centreline lights (m, 0 none) and the edge lights (m) going from this end */
	struct FEndSpec
	{
		const TCHAR* End;
		float ApproachM;
		bool bSimpleApproach;
		bool bTouchdown;
		int32 Papi;
		float PapiDeg;
		float DisplacedM;
		float StopShortM;
		float CentreM;
		float EdgeM;
	};
	const FEndSpec EndSpecs[] = {
		{ TEXT("04"), 450.f, true, false, 1, 3.0f, 0.f, 0.f, 0.f, 50.f },
		{ TEXT("22"), 450.f, true, false, 1, 3.1f, 0.f, 0.f, 0.f, 50.f },
		{ TEXT("06"), 900.f, false, true, 1, 3.0f, 244.f, 0.f, 15.f, 60.f },
		{ TEXT("24"), 0.f, false, false, 2, 3.0f, 0.f, 0.f, 15.f, 60.f },
		{ TEXT("09"), 0.f, false, false, 1, 3.0f, 90.f, 0.f, 15.f, 30.f },
		{ TEXT("27"), 750.f, false, true, 1, 3.0f, 0.f, 0.f, 30.f, 30.f },
		{ TEXT("18C"), 900.f, false, true, 1, 3.0f, 0.f, 0.f, 15.f, 30.f },
		{ TEXT("36C"), 900.f, false, true, 1, 3.0f, 451.f, 0.f, 15.f, 30.f },
		{ TEXT("18L"), 0.f, false, false, 0, 3.0f, 578.f, 0.f, 15.f, 30.f },
		{ TEXT("36R"), 900.f, false, true, 1, 3.0f, 0.f, 578.f, 15.f, 30.f },
		{ TEXT("18R"), 900.f, false, true, 1, 3.0f, 270.f, 0.f, 15.f, 60.f },
		{ TEXT("36L"), 0.f, false, false, 0, 3.0f, 0.f, 0.f, 15.f, 60.f },
	};

	/** The end in the table; an end that is not in it: a CAT II/III system and touchdown zone on a long runway, PAPI on the left. */
	FEndSpec FindEnd(const FString& End, float LengthCm)
	{
		for (const FEndSpec& Spec : EndSpecs)
		{
			if (End == Spec.End)
			{
				return Spec;
			}
		}
		const bool bLong = LengthCm > 250000.f;
		return FEndSpec{ nullptr, bLong ? 900.f : 0.f, false, bLong, 1, 3.f, 0.f, 0.f, bLong ? 15.f : 0.f, 60.f };
	}

	/** Heading of a runway end from its number: "18R" -> 180. */
	float EndHeading(const FString& End)
	{
		return float(FCString::Atoi(*End) * 10);
	}

	void SetLamp(UInstancedStaticMeshComponent* Lamps, int32 Index, bool bOn, const FLinearColor& Color, float Size, float Period = 0.f, float Phase = 0.f, float Duty = 1.f)
	{
		const float Data[8] = { bOn ? 1.f : 0.f, Color.R, Color.G, Color.B, Period, FMath::Frac(Phase), Duty, Size };
		Lamps->SetCustomData(Index, MakeArrayView(Data, 8), false);
	}
}

bool UAirportLightsSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UAirportLightsSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UAirportLightsSubsystem, STATGROUP_Tickables);
}

void UAirportLightsSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	Build();
}

void UAirportLightsSubsystem::Deinitialize()
{
	// The actor is transient and goes with the world
	LightsActor = nullptr;
	Runways.Reset();
	Papis.Reset();
	Floodlights.Reset();
	Super::Deinitialize();
}

ATrafficDirector* UAirportLightsSubsystem::FindDirector()
{
	if (!Director.IsValid())
	{
		for (TActorIterator<ATrafficDirector> It(GetWorld()); It; ++It)
		{
			Director = *It;
			break;
		}
	}
	return Director.Get();
}

UInstancedStaticMeshComponent* UAirportLightsSubsystem::NewLamps(const TCHAR* Name)
{
	UInstancedStaticMeshComponent* Lamps = NewObject<UInstancedStaticMeshComponent>(LightsActor, FName(Name), RF_Transient);
	Lamps->SetMobility(EComponentMobility::Static);
	Lamps->SetStaticMesh(LampMesh);
	Lamps->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Lamps->SetCastShadow(false);
	Lamps->bReceivesDecals = false;
	Lamps->bAffectDynamicIndirectLighting = false;
	Lamps->bAffectDistanceFieldLighting = false;
	Lamps->SetNumCustomDataFloats(8);
	// Never in the editor's hit proxy pass (the lamp material moves its vertices; see UAircraftLightsComponent)
	Lamps->bSelectable = false;
	Lamps->SetupAttachment(LightsActor->GetRootComponent());
	Lamps->RegisterComponent();
	LightsActor->AddInstanceComponent(Lamps);
	return Lamps;
}

FVector UAirportLightsSubsystem::OnGround(const FVector2D& Where, double FallbackZ, double LiftCm) const
{
	FHitResult Hit;
	const FCollisionQueryParams Params(SCENE_QUERY_STAT(ATCAirportLights), false);
	const FVector Top(Where.X, Where.Y, FallbackZ + 3000.0), Bottom(Where.X, Where.Y, FallbackZ - 3000.0);
	double Z = FallbackZ;
	if (GetWorld()->LineTraceSingleByObjectType(Hit, Top, Bottom, FCollisionObjectQueryParams(ECC_WorldStatic), Params))
	{
		Z = Hit.ImpactPoint.Z;
	}
	return FVector(Where.X, Where.Y, Z + LiftCm);
}

void UAirportLightsSubsystem::Build()
{
	UWorld* World = GetWorld();
	const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
	if (bBuilt || !Graph)
	{
		return;
	}
	LampMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/ATCSim/Lights/SM_AircraftLight.SM_AircraftLight"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!LampMesh)
	{
		UE_LOG(LogATC, Warning, TEXT("Airport lights: no /ATCSim/Lights/SM_AircraftLight (ATC.CreateAircraftLights makes it)"));
		return;
	}
	bBuilt = true;
	const double Start = FPlatformTime::Seconds();
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	Params.Name = TEXT("AirportLights");
	Params.NameMode = FActorSpawnParameters::ESpawnActorNameMode::Requested;
	LightsActor = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
	USceneComponent* Root = NewObject<USceneComponent>(LightsActor, TEXT("Root"), RF_Transient);
	Root->SetMobility(EComponentMobility::Static);
	LightsActor->SetRootComponent(Root);
	Root->RegisterComponent();

	for (const FTaxiGraphRunway& Runway : Graph->Runways)
	{
		BuildRunway(Runway);
	}
	PapiLamps = NewLamps(TEXT("PAPI"));
	for (int32 Index = 0; Index < Papis.Num(); ++Index)
	{
		const FPapiUnit& Unit = Papis[Index];
		// Two lamps per unit, side by side across the final
		const FVector2D Across(-Unit.Final.Y, Unit.Final.X);
		for (int32 Lamp = 0; Lamp < 2; ++Lamp)
		{
			const int32 Added = PapiLamps->AddInstance(FTransform(Unit.Location + FVector(Across * (Lamp * 110.0 - 55.0), 0.0)), true);
			SetLamp(PapiLamps, Added, false, Red, 0.9f);
		}
	}
	PapiLamps->MarkRenderStateDirty();
	BuildTaxiwayEdges();
	BuildTaxiwayCentre();
	BuildHoldingLights();
	if (CVarApronLights.GetValueOnGameThread() > 0)
	{
		BuildApronLights();
	}
	LastApronSetting = CVarApronLights.GetValueOnGameThread();
	FixTowerScreens();
	int32 RunwayLamps = 0;
	for (const FRunwayLights& Each : Runways)
	{
		RunwayLamps += Each.Info.Num();
	}
	UE_LOG(LogATC, Display, TEXT("Airport lights: %d runways (%d lamps, %d PAPI units), %d taxiway edge lights, %d taxiway centreline lights, %d apron floodlights, %d tower screens unlit, built in %.0f ms"),
		Runways.Num(), RunwayLamps, Papis.Num(), EdgeLamps ? EdgeLamps->GetInstanceCount() : 0, CentreLamps ? CentreLamps->GetInstanceCount() : 0, Floodlights.Num(), ScreensFixed, (FPlatformTime::Seconds() - Start) * 1000.0);
	bForce = true;
	UpdateTimer = 0.f;
}

void UAirportLightsSubsystem::BuildRunway(const FTaxiGraphRunway& Graph)
{
	FRunwayLights& Runway = Runways.AddDefaulted_GetRef();
	Runway.EndA = Graph.EndA.ToString();
	Runway.EndB = Graph.EndB.ToString();
	Runway.A = Graph.A;
	Runway.B = Graph.B;
	Runway.LengthCm = float(FVector::Dist2D(Graph.A, Graph.B));
	const FEndSpec Ends[2] = { FindEnd(Runway.EndA, Runway.LengthCm), FindEnd(Runway.EndB, Runway.LengthCm) };
	for (int32 End = 0; End < 2; ++End)
	{
		Runway.ThresholdCm[End] = Ends[End].DisplacedM * 100.f;
		Runway.StopShortCm[End] = Ends[End].StopShortM * 100.f;
		Runway.CentreEvery[End] = Ends[End].CentreM > 20.f ? 2 : 1;
	}
	const double Length = Runway.LengthCm, Half = Graph.HalfWidthCm;
	const FVector2D A2(Graph.A), Dir = FVector2D(Graph.B - Graph.A).GetSafeNormal();
	// Right of A -> B (X east, Y south)
	const FVector2D Side(-Dir.Y, Dir.X);
	const bool bLong = Length > 250000.0;
	auto ZAt = [&Graph, Length](double Along) { return FMath::Lerp(Graph.A.Z, Graph.B.Z, FMath::Clamp(Along / FMath::Max(Length, 1.0), 0.0, 1.0)); };
	UInstancedStaticMeshComponent* Lamps = NewLamps(*FString::Printf(TEXT("Runway_%s"), *Graph.Ref.ToString().Replace(TEXT("/"), TEXT("_"))));
	Runway.Lamps = Lamps;
	TArray<FTransform> Places;
	auto Add = [&Runway, &Places](const FVector& Where, EKind Kind, bool bAtB, float Along, int32 Index)
	{
		Places.Add(FTransform(Where));
		FLamp& Lamp = Runway.Info.AddDefaulted_GetRef();
		Lamp.Kind = Kind;
		Lamp.bAtB = bAtB;
		Lamp.AlongCm = Along;
		Lamp.Index = Index;
	};
	auto At = [&](double Along, double Lateral, double Lift)
	{
		return OnGround(A2 + Dir * Along + Side * Lateral, ZAt(Along), Lift);
	};

	// Edge lights on both sides, just outside the edge, at the spacing of the eAIP (30, 50 or 60 m)
	const int32 EdgeSteps = FMath::Max(FMath::CeilToInt32(Length / (FMath::Max(Ends[0].EdgeM, 10.f) * 100.0)), 1);
	for (int32 Step = 0; Step <= EdgeSteps; ++Step)
	{
		const double Along = Length * Step / EdgeSteps;
		Add(At(Along, -(Half + 75.0), 25.0), EKind::Edge, false, float(Along), Step);
		Add(At(Along, Half + 75.0, 25.0), EKind::Edge, false, float(Along), Step);
	}
	// Centreline every 15 m (none on the Oostbaan, 04/22)
	if (Ends[0].CentreM > 0.f || Ends[1].CentreM > 0.f)
	{
		int32 Index = 0;
		for (double Along = 1500.0; Along < Length - 700.0; Along += 1500.0, ++Index)
		{
			Add(At(Along, 0.0, 8.0), EKind::Centre, false, float(Along), Index);
		}
	}
	// Threshold and end rows across the whole width, every 3 m (green or red by the direction in use), at both runway ends
	// and at a displaced threshold
	for (int32 End = 0; End < 2; ++End)
	{
		const double Along = End == 0 ? 0.0 : Length;
		const double Displaced = End == 0 ? Runway.ThresholdCm[0] : Length - Runway.ThresholdCm[1];
		for (double Lateral = -Half; Lateral <= Half + 1.0; Lateral += 300.0)
		{
			Add(At(Along, Lateral, 10.0), EKind::EndRow, End == 1, 0.f, 0);
			if (Runway.ThresholdCm[End] > 0.f)
			{
				Add(At(Displaced, Lateral, 10.0), EKind::Displaced, End == 1, float(Displaced), 0);
			}
		}
	}
	// Per landing end: touchdown zone, approach lights, PAPI
	for (int32 End = 0; End < 2; ++End)
	{
		const bool bAtB = End == 1;
		// From this end's threshold: into the runway and out along the final; left of the landing direction
		const double Sign = bAtB ? -1.0 : 1.0;
		const double Base = bAtB ? Length : 0.0;
		const double ThresholdZ = bAtB ? Graph.B.Z : Graph.A.Z;
		const FEndSpec& Spec = Ends[End];
		// From the (displaced) threshold
		const double Threshold = Runway.ThresholdCm[End];
		auto Into = [&](double Along, double LeftCm, double Lift) { return At(Base + Sign * (Threshold + Along), -Sign * LeftCm, Lift); };
		if (Spec.bTouchdown)
		{
			// Touchdown zone: a barrette of three on each side every 60 m over the first 900 m
			for (double Along = 6000.0; Along <= 90000.0; Along += 6000.0)
			{
				for (const double Lateral : { 900.0, 1050.0, 1200.0, -900.0, -1050.0, -1200.0 })
				{
					Add(Into(Along, Lateral, 8.0), EKind::Touchdown, bAtB, float(Along), 0);
				}
			}
		}
		if (Spec.ApproachM > 0.f)
		{
			// Out from the threshold; before a displaced threshold the lights lie in the runway (inset), further out on masts
			const double Reach = Spec.ApproachM * 100.0;
			auto Mast = [&](double Out, double Lateral, double Lift)
			{
				const double FromEnd = Threshold - Out;
				const FVector2D Where = A2 + Dir * (Base + Sign * FromEnd) + Side * (-Sign * Lateral);
				if (FromEnd > 0.0)
				{
					return OnGround(Where, ZAt(Base + Sign * FromEnd), 8.0);
				}
				const FVector Ground = OnGround(Where, ThresholdZ, 0.0);
				return FVector(Where.X, Where.Y, FMath::Max(Ground.Z, ThresholdZ) + Lift);
			};
			if (Spec.bSimpleApproach)
			{
				// Simple approach lights (SALS, 04 and 22): a barrette of three every 30 m and a crossbar at 300 m
				for (double Out = 3000.0; Out <= Reach + 1.0; Out += 3000.0)
				{
					for (double Lateral = -100.0; Lateral <= 100.0; Lateral += 100.0)
					{
						Add(Mast(Out, Lateral, 60.0), EKind::Approach, bAtB, float(Out), 0);
					}
				}
				for (double Lateral = 450.0; Lateral <= 1501.0; Lateral += 150.0)
				{
					Add(Mast(30000.0, Lateral, 60.0), EKind::Approach, bAtB, 30000.f, 0);
					Add(Mast(30000.0, -Lateral, 60.0), EKind::Approach, bAtB, 30000.f, 0);
				}
			}
			else
			{
				// CAT II/III: a barrette of five every 30 m out to 900 m (27: 750 m), crossbars at 150 and 300 m, red side rows over
				// the inner 270 m, and the sequenced flashers from 300 m out
				int32 Flashers = 0;
				for (double Out = 3000.0; Out <= Reach + 1.0; Out += 3000.0)
				{
					for (double Lateral = -200.0; Lateral <= 200.0; Lateral += 100.0)
					{
						Add(Mast(Out, Lateral, 60.0), EKind::Approach, bAtB, float(Out), 0);
					}
					if (Out >= 30000.0)
					{
						Add(Mast(Out, 0.0, 110.0), EKind::Flasher, bAtB, float(Out), int32((Reach - Out) / 3000.0 + 0.5));
						++Flashers;
					}
					if (Out <= 27000.0)
					{
						for (const double Lateral : { 900.0, 1050.0, 1200.0, -900.0, -1050.0, -1200.0 })
						{
							Add(Mast(Out, Lateral, 60.0), EKind::ApproachSide, bAtB, float(Out), 0);
						}
					}
				}
				Runway.NumFlashers = Flashers;
				for (const double Out : { 15000.0, 30000.0 })
				{
					const double Width = Out < 20000.0 ? 900.0 : 1500.0;
					for (double Lateral = 450.0; Lateral <= Width + 1.0; Lateral += 150.0)
					{
						Add(Mast(Out, Lateral, 60.0), EKind::Approach, bAtB, float(Out), 0);
						Add(Mast(Out, -Lateral, 60.0), EKind::Approach, bAtB, float(Out), 0);
					}
				}
			}
		}
		if (Spec.Papi > 0)
		{
			// Four units on the left (24: also on the right), 15 m from the edge and 9 m apart; the one nearest the runway has
			// the highest angle (the angle of the eAIP + 0.5, + 1/6, - 1/6, - 0.5 degrees)
			const double Distance = bLong ? 40000.0 : 30000.0;
			const float Offsets[4] = { 0.5f, 0.16667f, -0.16667f, -0.5f };
			for (int32 Copy = 0; Copy < Spec.Papi; ++Copy)
			{
				const double Left = Copy == 0 ? 1.0 : -1.0;
				for (int32 Unit = 0; Unit < 4; ++Unit)
				{
					FPapiUnit& Papi = Papis.AddDefaulted_GetRef();
					Papi.Runway = Runways.Num() - 1;
					Papi.bAtB = bAtB;
					Papi.Location = Into(Distance, Left * (Half + 1500.0 + Unit * 900.0), 60.0);
					Papi.Final = Dir * -Sign;
					Papi.AngleDeg = Spec.PapiDeg + Offsets[Unit];
				}
			}
		}
	}
	Lamps->AddInstances(Places, false, true);
	for (int32 Index = 0; Index < Places.Num(); ++Index)
	{
		SetLamp(Lamps, Index, false, White, 0.5f);
	}
	Lamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::BuildTaxiwayEdges()
{
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph || CVarTaxiEdgeLights.GetValueOnGameThread() <= 0)
	{
		return;
	}
	// Every piece of pavement as segments with their half width, in a grid of 50 m
	struct FSegment
	{
		FVector2D P, Q;
		double Half;
	};
	TArray<FSegment> Segments;
	TMap<FIntPoint, TArray<int32>> Grid;
	const double Cell = 5000.0;
	auto CellOf = [Cell](const FVector2D& Point) { return FIntPoint(FMath::FloorToInt32(Point.X / Cell), FMath::FloorToInt32(Point.Y / Cell)); };
	auto AddSegment = [&](const FVector2D& P, const FVector2D& Q, double Half)
	{
		const int32 Index = Segments.Add({ P, Q, Half });
		const FIntPoint Low = CellOf(FVector2D(FMath::Min(P.X, Q.X) - Half, FMath::Min(P.Y, Q.Y) - Half));
		const FIntPoint High = CellOf(FVector2D(FMath::Max(P.X, Q.X) + Half, FMath::Max(P.Y, Q.Y) + Half));
		for (int32 X = Low.X; X <= High.X; ++X)
		{
			for (int32 Y = Low.Y; Y <= High.Y; ++Y)
			{
				Grid.FindOrAdd(FIntPoint(X, Y)).Add(Index);
			}
		}
	};
	auto PavementHalf = [](const FTaxiGraphEdge& Edge)
	{
		if (Edge.WidthM > 0.f)
		{
			return double(Edge.WidthM) * 50.0;
		}
		return Edge.Kind == ETaxiEdgeKind::Apron ? 1600.0 : Edge.Kind == ETaxiEdgeKind::LeadIn ? 900.0 : 1150.0;
	};
	for (const FTaxiGraphEdge& Edge : Graph->Edges)
	{
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			AddSegment(FVector2D(Edge.Points[Point - 1]), FVector2D(Edge.Points[Point]), PavementHalf(Edge));
		}
	}
	for (const FTaxiGraphRunway& Runway : Graph->Runways)
	{
		// With its shoulders
		AddSegment(FVector2D(Runway.A), FVector2D(Runway.B), Runway.HalfWidthCm + 1200.0);
	}
	auto OnPavement = [&](const FVector2D& Point)
	{
		if (const TArray<int32>* Near = Grid.Find(CellOf(Point)))
		{
			for (const int32 Index : *Near)
			{
				const FSegment& Segment = Segments[Index];
				if (FMath::Sqrt(FMath::PointDistToSegmentSquared(FVector(Point, 0.0), FVector(Segment.P, 0.0), FVector(Segment.Q, 0.0))) < Segment.Half - 50.0)
				{
					return true;
				}
			}
		}
		return false;
	};
	TMap<FIntPoint, TArray<FVector2D>> Placed;
	auto TooClose = [&Placed](const FVector2D& Point)
	{
		const FIntPoint Key(FMath::FloorToInt32(Point.X / 1500.0), FMath::FloorToInt32(Point.Y / 1500.0));
		for (int32 X = -1; X <= 1; ++X)
		{
			for (int32 Y = -1; Y <= 1; ++Y)
			{
				if (const TArray<FVector2D>* Near = Placed.Find(Key + FIntPoint(X, Y)))
				{
					for (const FVector2D& Other : *Near)
					{
						if (FVector2D::DistSquared(Other, Point) < 1200.0 * 1200.0)
						{
							return true;
						}
					}
				}
			}
		}
		Placed.FindOrAdd(Key).Add(Point);
		return false;
	};

	TArray<FTransform> Places;
	const bool bStraights = CVarTaxiEdgeStraights.GetValueOnGameThread() > 0;
	for (const FTaxiGraphEdge& Edge : Graph->Edges)
	{
		if (Edge.Kind != ETaxiEdgeKind::Taxiway || Edge.Points.Num() < 2)
		{
			continue;
		}
		const double Out = PavementHalf(Edge) + 75.0;
		// eAIP AD 2.9: blue lights in the curves (here every 15 m), blue reflectors on the straight parts (no light; with
		// atc.TaxiEdgeStraights 1 a light every 30 m there too)
		const bool bCurve = Edge.Shape == ETaxiEdgeShape::Turn || Edge.Shape == ETaxiEdgeShape::Join;
		double Next = 750.0, Walked = 0.0;
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			const FVector P = Edge.Points[Point - 1], Q = Edge.Points[Point];
			const double Piece = FVector::Dist2D(P, Q);
			if (Piece < 1.0)
			{
				continue;
			}
			// A bend in the line itself counts as a curve too (the piece before and after a bend of more than 8 degrees)
			bool bBend = bCurve;
			for (const int32 Other : { Point - 2, Point })
			{
				if (Other >= 0 && Other + 1 < Edge.Points.Num())
				{
					const FVector2D Way = FVector2D(Q - P).GetSafeNormal(), That = FVector2D(Edge.Points[Other + 1] - Edge.Points[Other]).GetSafeNormal();
					bBend |= FVector2D::DotProduct(Way, That) < FMath::Cos(FMath::DegreesToRadians(8.0));
				}
			}
			const FVector2D Way = FVector2D(Q - P) / Piece, Across(-Way.Y, Way.X);
			while (Next <= Walked + Piece)
			{
				const double T = (Next - Walked) / Piece;
				const FVector On = FMath::Lerp(P, Q, T);
				for (const double Sign : { -1.0, 1.0 })
				{
					const FVector2D Lamp = FVector2D(On) + Across * Out * Sign;
					if ((bBend || bStraights) && !OnPavement(Lamp) && !TooClose(Lamp))
					{
						Places.Add(FTransform(FVector(Lamp, On.Z + 25.0)));
					}
				}
				Next += bBend ? 1500.0 : 3000.0;
			}
			Walked += Piece;
		}
	}
	EdgeLamps = NewLamps(TEXT("TaxiwayEdges"));
	EdgeLamps->AddInstances(Places, false, true);
	for (int32 Index = 0; Index < Places.Num(); ++Index)
	{
		SetLamp(EdgeLamps, Index, true, Blue, 0.42f);
	}
	EdgeLamps->SetVisibility(false);
	EdgeLamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::BuildTaxiwayCentre()
{
	// Like at Schiphol (user 22-12-2026: "make sure ther is also light in the taxi line like in real life"): green lamps in the
	// pavement on the yellow centreline of the taxiways and taxilanes, every 15 m and every 7.5 m in the curves (ICAO Annex 14);
	// on a runway exit and over a runway green and yellow by turns. Not on the lead-in lines of the stands nor on the runways.
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph || CVarTaxiCentreLights.GetValueOnGameThread() <= 0)
	{
		return;
	}
	TMap<FIntPoint, TArray<FVector2D>> Placed;
	auto Free = [&Placed](const FVector2D& Point)
	{
		const FIntPoint Key(FMath::FloorToInt32(Point.X / 1000.0), FMath::FloorToInt32(Point.Y / 1000.0));
		for (int32 X = -1; X <= 1; ++X)
		{
			for (int32 Y = -1; Y <= 1; ++Y)
			{
				if (const TArray<FVector2D>* Near = Placed.Find(Key + FIntPoint(X, Y)))
				{
					for (const FVector2D& Other : *Near)
					{
						if (FVector2D::DistSquared(Other, Point) < 550.0 * 550.0)
						{
							return false;
						}
					}
				}
			}
		}
		Placed.FindOrAdd(Key).Add(Point);
		return true;
	};
	TArray<FTransform> Places;
	TArray<bool> Yellows;
	for (const FTaxiGraphEdge& Edge : Graph->Edges)
	{
		const bool bExit = Edge.Kind == ETaxiEdgeKind::Exit || Edge.Kind == ETaxiEdgeKind::Crossing;
		if ((Edge.Kind != ETaxiEdgeKind::Taxiway && Edge.Kind != ETaxiEdgeKind::Apron && !bExit) || Edge.Points.Num() < 2)
		{
			continue;
		}
		const bool bCurve = Edge.Shape == ETaxiEdgeShape::Turn || Edge.Shape == ETaxiEdgeShape::Join;
		double Next = 0.0, Walked = 0.0;
		int32 Count = 0;
		for (int32 Point = 1; Point < Edge.Points.Num(); ++Point)
		{
			const FVector P = Edge.Points[Point - 1], Q = Edge.Points[Point];
			const double Piece = FVector::Dist2D(P, Q);
			if (Piece < 1.0)
			{
				continue;
			}
			// A bend in the line itself counts as a curve too
			bool bBend = bCurve;
			if (Point + 1 < Edge.Points.Num())
			{
				const FVector2D Way = FVector2D(Q - P).GetSafeNormal(), After = FVector2D(Edge.Points[Point + 1] - Q).GetSafeNormal();
				bBend |= FVector2D::DotProduct(Way, After) < FMath::Cos(FMath::DegreesToRadians(8.0));
			}
			while (Next <= Walked + Piece)
			{
				const FVector On = FMath::Lerp(P, Q, (Next - Walked) / Piece);
				if (Free(FVector2D(On)))
				{
					Places.Add(FTransform(On + FVector(0.0, 0.0, 6.0)));
					Yellows.Add(bExit && Count % 2 == 1);
				}
				++Count;
				Next += bBend ? 750.0 : 1500.0;
			}
			Walked += Piece;
		}
	}
	CentreLamps = NewLamps(TEXT("TaxiwayCentre"));
	CentreLamps->AddInstances(Places, false, true);
	for (int32 Index = 0; Index < Places.Num(); ++Index)
	{
		SetLamp(CentreLamps, Index, true, Yellows[Index] ? Yellow : Green, 0.36f);
	}
	CentreLamps->SetVisibility(false);
	CentreLamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::BuildHoldingLights()
{
	// At every painted runway-holding position (taxi graph, within 300 m of a runway centreline): a red stop bar across the
	// taxiway, a lamp every 3 m in the pavement, and a yellow runway guard light on both sides that flash by turns (ICAO
	// Annex 14, configuration A)
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph)
	{
		return;
	}
	auto RunwayDistance = [Graph](const FVector2D& Point)
	{
		double Best = UE_BIG_NUMBER;
		for (const FTaxiGraphRunway& Runway : Graph->Runways)
		{
			Best = FMath::Min(Best, FMath::Sqrt(FMath::PointDistToSegmentSquared(FVector(Point, 0.0), FVector(FVector2D(Runway.A), 0.0), FVector(FVector2D(Runway.B), 0.0))));
		}
		return Best;
	};
	BarLamps = NewLamps(TEXT("StopBars"));
	GuardLamps = NewLamps(TEXT("RunwayGuards"));
	TArray<FTransform> Bars, Guards;
	for (int32 NodeIndex = 0; NodeIndex < Graph->Nodes.Num(); ++NodeIndex)
	{
		const FTaxiGraphNode& Node = Graph->Nodes[NodeIndex];
		const FVector2D Here(Node.Location);
		const double Distance = Node.bHoldingPoint ? RunwayDistance(Here) : UE_BIG_NUMBER;
		// (a holding node on or next to a runway, closer than 60 m to its centreline, is a crossing: no bar across the runway)
		if (Distance > 30000.0 || Distance < 6000.0 || HoldBars.ContainsByPredicate([&Here](const FHoldBar& Other) { return FVector2D::Distance(Other.Where, Here) < 1500.0; }))
		{
			continue;
		}
		// The way to the runway: the edge from here that gets nearer to it
		FVector2D Toward = FVector2D::ZeroVector;
		double Half = 1150.0, Nearest = Distance;
		bool bH24 = false;
		for (const int32 EdgeIndex : Node.Edges)
		{
			if (!Graph->Edges.IsValidIndex(EdgeIndex) || Graph->Edges[EdgeIndex].Points.Num() < 2)
			{
				continue;
			}
			const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
			const FVector Next = Edge.A == NodeIndex ? Edge.Points[1] : Edge.Points[Edge.Points.Num() - 2];
			const FVector2D Way = (FVector2D(Next) - Here).GetSafeNormal();
			const double There = RunwayDistance(Here + Way * 1000.0);
			if (!Way.IsNearlyZero() && There < Nearest)
			{
				Nearest = There;
				Toward = Way;
				Half = Edge.WidthM > 0.f ? FMath::Clamp(double(Edge.WidthM) * 50.0, 900.0, 3000.0) : 1150.0;
				// eAIP AD 2.9: H24 at the NO ENTRY taxiways and at the runway crossings
				static const TSet<FName> NoEntry = { TEXT("E1"), TEXT("G3"), TEXT("W6"), TEXT("N9") };
				bH24 = NoEntry.Contains(Edge.Taxiway) || Edge.Kind == ETaxiEdgeKind::Crossing;
			}
		}
		if (Toward.IsNearlyZero())
		{
			continue;
		}
		const FVector2D Across(-Toward.Y, Toward.X);
		FHoldBar Bar;
		Bar.Where = Here;
		Bar.bH24 = bH24;
		Bar.First = Bars.Num();
		for (double Side = -(Half - 150.0); Side <= Half - 149.0; Side += 300.0)
		{
			// (on the pavement as the map has it: the nodes of the taxi graph have no height of their own)
			Bars.Add(FTransform(OnGround(Here + Across * Side, Node.Location.Z, 8.0)));
		}
		Bar.Num = Bars.Num() - Bar.First;
		HoldBars.Add(Bar);
		for (const double Sign : { -1.0, 1.0 })
		{
			Guards.Add(FTransform(OnGround(Here + Across * (Half + 300.0) * Sign, Node.Location.Z, 70.0)));
		}
	}
	BarLamps->AddInstances(Bars, false, true);
	for (int32 Index = 0; Index < Bars.Num(); ++Index)
	{
		SetLamp(BarLamps, Index, false, Red, 0.6f);
	}
	GuardLamps->AddInstances(Guards, false, true);
	for (int32 Index = 0; Index < Guards.Num(); ++Index)
	{
		// 45 flashes a minute each, the two of a pair by turns
		SetLamp(GuardLamps, Index, true, Yellow, 1.f, 1.33f, (Index % 2) * 0.5f, 0.45f);
	}
	BarLamps->MarkRenderStateDirty();
	GuardLamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::UpdateStopBars()
{
	if (!BarLamps || HoldBars.Num() == 0)
	{
		return;
	}
	if (GuardLamps)
	{
		GuardLamps->SetVisibility(CVarGuardLights.GetValueOnGameThread() > 0);
	}
	// eAIP AD 2.9: the stop bars of the runway entries in reduced visibility (RVR 1500 m or less), H24 the NO ENTRY ones and
	// the runway crossings. (Before 23-12-2026 every bar from dusk on.)
	const int32 Setting = CVarStopBars.GetValueOnGameThread();
	// Phase 5 §4, in step with the clearances: the controller drops a bar for an aircraft that has its clearance over it
	// (UTaxiControllerComponent::IsClearedOver: the bar on its way within 150 m, no stop there it still waits at), and it
	// comes back 5 s after the aircraft is about 45 m past. Before 24-12-2026 a bar went off for any aircraft that moved within
	// 80 m, also one still taxiing up to it without a clearance, and stayed off 25 s.
	TArray<TPair<FVector2D, const UTaxiControllerComponent*>> Taxiing;
	if (const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		for (AActor* Aircraft : Traffic->GetAllAircraft())
		{
			const UTaxiControllerComponent* Taxi = Aircraft ? Aircraft->FindComponentByClass<UTaxiControllerComponent>() : nullptr;
			if (Taxi && (Taxi->GetState() == ETaxiState::Taxiing || Taxi->GetState() == ETaxiState::Braking))
			{
				Taxiing.Emplace(FVector2D(Aircraft->GetActorLocation()), Taxi);
			}
		}
	}
	bool bChanged = false;
	for (FHoldBar& Bar : HoldBars)
	{
		Bar.OffFor = FMath::Max(Bar.OffFor - 1.f, 0.f);
		const bool bInUse = Setting >= 2 || (Setting == 1 && (bLowVisibility || Bar.bH24));
		for (const TPair<FVector2D, const UTaxiControllerComponent*>& Plane : Taxiing)
		{
			if (FVector2D::DistSquared(Plane.Key, Bar.Where) < 15000.0 * 15000.0 && Plane.Value->IsClearedOver(FVector(Bar.Where, 0.0), 15000.f))
			{
				BarsDropped += Bar.OffFor <= 0.f && bInUse ? 1 : 0;
				Bar.OffFor = 5.f;
				break;
			}
		}
		const bool bLit = bInUse && Bar.OffFor <= 0.f;
		if (bLit != Bar.bLit || bForce)
		{
			Bar.bLit = bLit;
			bChanged = true;
			for (int32 Index = Bar.First; Index < Bar.First + Bar.Num; ++Index)
			{
				SetLamp(BarLamps, Index, bLit, Red, 0.6f);
			}
		}
	}
	if (bChanged)
	{
		BarLamps->MarkRenderStateDirty();
	}
}

const UAirportMastData* UAirportMastData::ForWorld(const UWorld* World)
{
	if (!World)
	{
		return nullptr;
	}
	const FString Map = UWorld::RemovePIEPrefix(World->GetMapName());
	const FString Package = FString::Printf(TEXT("/Game/Airports/%s/Data/DA_Masts_%s"), *Map, *Map);
	const FString Path = FString::Printf(TEXT("%s.DA_Masts_%s"), *Package, *Map);
	if (const UAirportMastData* Loaded = FindObject<UAirportMastData>(nullptr, *Path))
	{
		return Loaded;
	}
	return FPackageName::DoesPackageExist(Package) ? LoadObject<UAirportMastData>(nullptr, *Path) : nullptr;
}

void UAirportLightsSubsystem::BuildApronLights()
{
	MastLamps = NewLamps(TEXT("ApronMasts"));
	const float Candela = CVarApronCandela.GetValueOnGameThread();
	auto NewSpot = [this](const FVector& Where, float Intensity, float Radius, float Inner, float Outer, float Kelvin)
	{
		USpotLightComponent* Light = NewObject<USpotLightComponent>(LightsActor, NAME_None, RF_Transient);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetupAttachment(LightsActor->GetRootComponent());
		Light->SetRelativeLocationAndRotation(Where, FRotator(-90.0, 0.0, 0.0));
		Light->SetCastShadows(false);
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(Intensity);
		Light->SetAttenuationRadius(Radius);
		Light->SetInnerConeAngle(Inner);
		Light->SetOuterConeAngle(Outer);
		Light->SetUseTemperature(true);
		Light->SetTemperature(Kelvin);
		Light->SetVolumetricScatteringIntensity(0.f);
		Light->SetVisibility(false);
		Light->RegisterComponent();
		return Light;
	};

	// The light comes from the masts and lamp posts that stand in the map (ATC.BakeMasts; user 22-12-2026: "make sure the lighting is
	// from lanterns that are scattered around the map"): a floodlight mast lights the apron around it (as bright under a taller one:
	// candela with the square of its height), a lamp post the road under it
	MastsFromMap = 0;
	HighwayMasts = 0;
	if (const UAirportMastData* Data = UAirportMastData::ForWorld(GetWorld()); Data && Data->Masts.Num() > 0)
	{
		// The aprons and taxiways: the nodes of the taxi graph on a 100 m grid
		TSet<FIntPoint> Airside;
		if (const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld()))
		{
			for (const FTaxiGraphNode& Node : Graph->Nodes)
			{
				Airside.Add(FIntPoint(FMath::FloorToInt(Node.Location.X / 10000.0), FMath::FloorToInt(Node.Location.Y / 10000.0)));
			}
		}
		auto NearAirside = [&Airside](const FVector& At)
		{
			const FIntPoint Cell(FMath::FloorToInt(At.X / 10000.0), FMath::FloorToInt(At.Y / 10000.0));
			for (int32 DY = -1; DY <= 1; ++DY)
			{
				for (int32 DX = -1; DX <= 1; ++DX)
				{
					if (Airside.Contains(Cell + FIntPoint(DX, DY)))
					{
						return true;
					}
				}
			}
			return false;
		};
		const bool bHighways = CVarHighwayLights.GetValueOnGameThread() > 0;
		for (const FAirportMast& Mast : Data->Masts)
		{
			const FVector Top(Mast.Top);
			// The rows of lower masts along the A4, A5 and A9 (OutskirtFloodlights in the map): not near any apron or taxiway
			if (Mast.Kind == 0 && Mast.HeightCm < 2400.f && !NearAirside(Top))
			{
				++HighwayMasts;
				if (!bHighways)
				{
					continue;
				}
			}
			const int32 Index = MastLamps->AddInstance(FTransform(Top), true);
			if (Mast.Kind == 0)
			{
				const float Scale = FMath::Square(FMath::Clamp(Mast.HeightCm / 2500.f, 0.6f, 1.8f));
				USpotLightComponent* Light = NewSpot(Top - FVector(0.0, 0.0, 80.0), Candela * Scale, FMath::Max(9000.f, Mast.HeightCm * 4.f), 48.f, 74.f, 4200.f);
				Light->ComponentTags.Add(TEXT("Mast"));
				Floodlights.Add(Light);
				SetLamp(MastLamps, Index, true, White, Mast.HeightCm >= 2400.f ? 1.15f : 0.75f);   // the lower road masts smaller
			}
			else
			{
				PostLights.Add(NewSpot(Top - FVector(0.0, 0.0, 40.0), Candela * 0.08f, FMath::Max(2200.f, Mast.HeightCm * 2.6f), 42.f, 70.f, 3300.f));
				SetLamp(MastLamps, Index, true, Sodium, 0.7f);
			}
			++MastsFromMap;
		}
		MastLamps->SetVisibility(false);
		MastLamps->MarkRenderStateDirty();
		return;
	}

	// No masts baked for this map: over the head of every stand, 25 m up, shining down onto it; stands closer than 40 m share one
	TArray<FTransform> Heads;
	for (TActorIterator<AStand> It(GetWorld()); It; ++It)
	{
		const FTransform Parking = It->GetParkingTransform();
		const FVector Forward = Parking.GetRotation().GetForwardVector().GetSafeNormal2D();
		const FVector Head = Parking.GetLocation() + Forward * 2500.0 + FVector(0.0, 0.0, 2500.0);
		if (Heads.ContainsByPredicate([&Head](const FTransform& Other) { return FVector::Dist2D(Other.GetLocation(), Head) < 4000.0; }))
		{
			continue;
		}
		Heads.Add(FTransform(FRotator(-55.0, Forward.Rotation().Yaw + 180.0, 0.0), Head));
	}
	for (const FTransform& Head : Heads)
	{
		USpotLightComponent* Light = NewObject<USpotLightComponent>(LightsActor, NAME_None, RF_Transient);
		Light->SetMobility(EComponentMobility::Movable);
		Light->SetupAttachment(LightsActor->GetRootComponent());
		Light->SetRelativeLocationAndRotation(Head.GetLocation(), Head.Rotator());
		Light->SetCastShadows(false);
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(Candela);
		Light->SetAttenuationRadius(11000.f);
		Light->SetInnerConeAngle(38.f);
		Light->SetOuterConeAngle(64.f);
		Light->SetUseTemperature(true);
		Light->SetTemperature(4000.f);
		Light->SetVolumetricScatteringIntensity(0.f);
		Light->SetVisibility(false);
		Light->RegisterComponent();
		Floodlights.Add(Light);
		const int32 Index = MastLamps->AddInstance(FTransform(Head.GetLocation()), true);
		SetLamp(MastLamps, Index, true, Sodium, 1.1f);
	}
	MastLamps->SetVisibility(false);
	MastLamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::FixTowerScreens()
{
	// The screens of the tower model are lit materials: by day the sun through the windows washes them out white
	// (audit 22-12-2026, B13). As unlit displays (M_Monitor, like the camera screens) they look the same by day and by night.
	UMaterialInterface* Monitor = LoadObject<UMaterialInterface>(nullptr, TEXT("/ATCSim/Materials/M_Monitor.M_Monitor"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Monitor)
	{
		return;
	}
	TMap<UMaterialInterface*, UMaterialInstanceDynamic*> Made;
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		TInlineComponentArray<UStaticMeshComponent*> Meshes(*It);
		for (UStaticMeshComponent* Mesh : Meshes)
		{
			if (!Mesh || Mesh->IsA<UInstancedStaticMeshComponent>())
			{
				continue;
			}
			for (int32 Slot = 0; Slot < Mesh->GetNumMaterials(); ++Slot)
			{
				UMaterialInterface* Material = Mesh->GetMaterial(Slot);
				if (!Material || !Material->GetPathName().StartsWith(TEXT("/Game/Schermafbeeldingen/")))
				{
					continue;
				}
				UMaterialInstanceDynamic* Screen = Made.FindRef(Material);
				if (!Screen)
				{
					// The picture: the texture beside it ("EFSS" for "EFSS_Mat"), else the first one the material uses
					FString Package = Material->GetOutermost()->GetName();
					Package.RemoveFromEnd(TEXT("_Inst"));
					Package.RemoveFromEnd(TEXT("_Mat"));
					const FString Name = FPackageName::GetShortName(Package);
					UTexture* Feed = FPackageName::DoesPackageExist(Package) ? LoadObject<UTexture>(nullptr, *(Package + TEXT(".") + Name), nullptr, LOAD_NoWarn | LOAD_Quiet) : nullptr;
					if (!Feed)
					{
						TArray<UTexture*> Used;
						Material->GetUsedTextures(Used, EMaterialQualityLevel::Num, true, GetWorld()->GetFeatureLevel(), true);
						Feed = Used.Num() > 0 ? Used[0] : nullptr;
					}
					if (!Feed)
					{
						continue;
					}
					Screen = UMaterialInstanceDynamic::Create(Monitor, this);
					Screen->SetTextureParameterValue(TEXT("Feed"), Feed);
					Screen->SetScalarParameterValue(TEXT("Brightness"), 0.7f);
					Made.Add(Material, Screen);
				}
				Mesh->SetMaterial(Slot, Screen);
				++ScreensFixed;
			}
		}
	}
}

void UAirportLightsSubsystem::Tick(float DeltaTime)
{
	if (!bBuilt)
	{
		return;
	}
	PapiTimer -= DeltaTime;
	if (PapiTimer <= 0.f)
	{
		PapiTimer = 0.15f;
		UpdatePapi();
	}
	UpdateTimer -= DeltaTime;
	if (UpdateTimer > 0.f)
	{
		return;
	}
	UpdateTimer = 1.f;
	// Dark: from civil twilight on, or in low visibility (only with the environment rig; the map's own light is day)
	const UWeatherSubsystem* Weather = GetWorld()->GetSubsystem<UWeatherSubsystem>();
	const UTimeOfDaySubsystem* TimeOfDay = GetWorld()->GetSubsystem<UTimeOfDaySubsystem>();
	const bool bRig = Weather && Weather->HasRig();
	const bool bNowDark = bRig && ((TimeOfDay && TimeOfDay->GetDayPhase() != EDayPhase::Day) || Weather->GetCurrentWeather().VisibilityM < 1500.f);
	const bool bNowLow = bRig && Weather->GetCurrentWeather().VisibilityM < 1500.f;
	if (bNowDark != bDark || bNowLow != bLowVisibility)
	{
		bDark = bNowDark;
		bLowVisibility = bNowLow;
		bForce = true;
	}
	const int32 EdgeSetting = CVarTaxiEdgeLights.GetValueOnGameThread();
	if (EdgeLamps)
	{
		EdgeLamps->SetVisibility(EdgeSetting >= 2 || (EdgeSetting == 1 && bDark));
	}
	const int32 CentreSetting = CVarTaxiCentreLights.GetValueOnGameThread();
	if (CentreLamps)
	{
		CentreLamps->SetVisibility(CentreSetting >= 2 || (CentreSetting == 1 && bDark));
	}
	const int32 ApronSetting = CVarApronLights.GetValueOnGameThread();
	if (ApronSetting != LastApronSetting)
	{
		LastApronSetting = ApronSetting;
		if (ApronSetting > 0 && Floodlights.Num() == 0 && PostLights.Num() == 0)
		{
			BuildApronLights();
		}
		bForce = true;
	}
	if (bForce)
	{
		const bool bApron = ApronSetting > 0 && bDark;
		for (USpotLightComponent* Light : Floodlights)
		{
			if (Light && MastsFromMap == 0)
			{
				Light->SetIntensity(CVarApronCandela.GetValueOnGameThread());
				Light->SetVisibility(bApron);
			}
		}
		PostTimer = 0.f;
		if (MastLamps)
		{
			MastLamps->SetVisibility(bApron);
		}
	}
	UpdateStopBars();
	UpdatePostLights();
	UpdateRunways();
	bForce = false;
}

void UAirportLightsSubsystem::UpdatePostLights()
{
	// Only the masts and lamp posts near the camera really light the ground (all of them glow): the nearest atc.MastLights and
	// atc.LampPostLights, every 2 s (1278 lights in the EHAM map: too many to draw all)
	PostTimer -= 1.f;
	if (PostTimer > 0.f || (PostLights.Num() == 0 && MastsFromMap == 0))
	{
		return;
	}
	PostTimer = 2.f;
	const bool bOn = CVarApronLights.GetValueOnGameThread() > 0 && bDark;
	const APlayerCameraManager* Camera = GetWorld()->GetFirstPlayerController() ? GetWorld()->GetFirstPlayerController()->PlayerCameraManager.Get() : nullptr;
	const FVector Eye = Camera ? Camera->GetCameraLocation() : FVector::ZeroVector;
	if (MastsFromMap > 0)
	{
		LightNearest(Floodlights, bOn ? CVarMastLights.GetValueOnGameThread() : 0, Eye, true);
	}
	LightNearest(PostLights, bOn ? CVarLampPostLights.GetValueOnGameThread() : 0, Eye, false);
}

void UAirportLightsSubsystem::LightNearest(const TArray<TObjectPtr<USpotLightComponent>>& Lights, int32 Count, const FVector& Eye, bool bByHeight)
{
	TArray<TPair<double, int32>> Near;
	Near.Reserve(Lights.Num());
	for (int32 Index = 0; Index < Lights.Num(); ++Index)
	{
		if (const USpotLightComponent* Light = Lights[Index])
		{
			// A taller mast lights more and is seen from further: it counts as nearer (radius: 4 times its height)
			const double Weight = bByHeight ? FMath::Max(Light->AttenuationRadius / 10000.0, 0.5) : 1.0;
			Near.Add({ FVector::DistSquared(Light->GetComponentLocation(), Eye) / (Weight * Weight), Index });
		}
	}
	Near.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key < B.Key; });
	for (int32 Rank = 0; Rank < Near.Num(); ++Rank)
	{
		USpotLightComponent* Light = Lights[Near[Rank].Value];
		const bool bWant = Rank < Count;
		if (Light->IsVisible() != bWant)
		{
			Light->SetVisibility(bWant);
		}
	}
}

void UAirportLightsSubsystem::UpdateRunways()
{
	TSet<FString> Landing, Takeoff;
	ATrafficDirector* Traffic = FindDirector();
	if (Traffic)
	{
		Traffic->GetRunwaysInUse(Landing, Takeoff);
	}
	const int32 Mode = CVarRunwayLights.GetValueOnGameThread();
	const UTrafficSubsystem* TrafficSubsystem = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const float WindFrom = TrafficSubsystem ? TrafficSubsystem->WindFromDeg : 240.f;
	// The general aviation flies from the Oostbaan into the wind
	const IConsoleVariable* GaMinutes = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.GAMinutes"));
	const bool bGeneralAviation = GaMinutes && GaMinutes->GetFloat() > 0.f;
	const float Dim = bDark ? 1.f : FMath::Clamp(CVarRunwayLightsDay.GetValueOnGameThread(), 0.f, 1.f);
	for (FRunwayLights& Runway : Runways)
	{
		auto IntoWind = [&Runway, WindFrom]()
		{
			return FMath::Abs(FMath::FindDeltaAngleDegrees(EndHeading(Runway.EndA), WindFrom)) <= FMath::Abs(FMath::FindDeltaAngleDegrees(EndHeading(Runway.EndB), WindFrom)) ? 1 : -1;
		};
		int32 Direction = 0;
		bool bLanding = false;
		if (Mode >= 3)
		{
			Direction = IntoWind();
			bLanding = true;
		}
		else if (Mode > 0)
		{
			if (Landing.Contains(Runway.EndA) || Landing.Contains(Runway.EndB))
			{
				Direction = Landing.Contains(Runway.EndA) ? 1 : -1;
				bLanding = true;
			}
			else if (Takeoff.Contains(Runway.EndA) || Takeoff.Contains(Runway.EndB))
			{
				Direction = Takeoff.Contains(Runway.EndA) ? 1 : -1;
			}
			else if (bGeneralAviation && (Runway.EndA == TEXT("04") || Runway.EndA == TEXT("22")))
			{
				Direction = IntoWind();
				bLanding = true;
			}
			else if (Mode >= 2)
			{
				Direction = IntoWind();
			}
			if (Traffic && Traffic->IsRunwayClosed(Runway.EndA))
			{
				Direction = 0;
			}
		}
		if (bForce || Direction != Runway.Direction || bLanding != Runway.bLanding || Dim != Runway.Dim)
		{
			Runway.Direction = Direction;
			Runway.bLanding = bLanding;
			Runway.Dim = Dim;
			ApplyRunway(Runway);
		}
	}
}

void UAirportLightsSubsystem::ApplyRunway(FRunwayLights& Runway)
{
	UInstancedStaticMeshComponent* Lamps = Runway.Lamps.Get();
	if (!Lamps)
	{
		return;
	}
	const bool bFromA = Runway.Direction > 0;
	const int32 Start = bFromA ? 0 : 1;
	const float Length = Runway.LengthCm;
	// From its (displaced) threshold to where its runway ends: the far end, or short of it (36R)
	const float Threshold = Runway.ThresholdCm[Start];
	const float Usable = Length - Runway.StopShortCm[Start];
	const float Caution = FMath::Min(60000.f, (Usable - Threshold) / 3.f);
	for (int32 Index = 0; Index < Runway.Info.Num(); ++Index)
	{
		const FLamp& Lamp = Runway.Info[Index];
		if (Runway.Direction == 0)
		{
			SetLamp(Lamps, Index, false, White, 0.5f);
			continue;
		}
		const float FromStart = bFromA ? Lamp.AlongCm : Length - Lamp.AlongCm;
		const float ToEnd = Usable - FromStart;
		// The lamps of the end where it starts (its threshold), not those of the far end
		const bool bStartEnd = Lamp.bAtB != bFromA;
		switch (Lamp.Kind)
		{
		case EKind::Edge:
			// Red before a displaced threshold, yellow over the last 600 m, none beyond a runway end that is displaced (36R)
			SetLamp(Lamps, Index, ToEnd > -100.f, (FromStart < Threshold - 100.f ? Red : ToEnd < Caution ? Yellow : White) * Runway.Dim, 0.6f);
			break;
		case EKind::Centre:
			SetLamp(Lamps, Index, ToEnd > -100.f && Lamp.Index % Runway.CentreEvery[Start] == 0,
				(ToEnd < 30000.f ? Red : ToEnd < 90000.f && Lamp.Index % 2 == 1 ? Red : White) * Runway.Dim, 0.45f);
			break;
		case EKind::EndRow:
			// Green at the start (when its threshold is not displaced: then the row further in), red at the far end (not when
			// the runway stops short of it)
			SetLamp(Lamps, Index, bStartEnd ? Threshold <= 0.f : Runway.StopShortCm[Start] <= 0.f, (bStartEnd ? Green : Red) * Runway.Dim, 0.65f);
			break;
		case EKind::Displaced:
			// A displaced threshold: green when the runway is used from it; red as the end of a runway that stops there (36R at 18L)
			SetLamp(Lamps, Index, bStartEnd || Runway.StopShortCm[Start] > 0.f, (bStartEnd ? Green : Red) * Runway.Dim, 0.65f);
			break;
		case EKind::Touchdown:
			SetLamp(Lamps, Index, Runway.bLanding && bStartEnd, White * Runway.Dim, 0.45f);
			break;
		case EKind::Approach:
			SetLamp(Lamps, Index, Runway.bLanding && bStartEnd, White * Runway.Dim, 0.6f);
			break;
		case EKind::ApproachSide:
			SetLamp(Lamps, Index, Runway.bLanding && bStartEnd, Red * Runway.Dim, 0.55f);
			break;
		case EKind::Flasher:
		{
			// Twice a second from the far end towards the threshold, each a short flash
			const float Count = FMath::Max(Runway.NumFlashers, 1);
			SetLamp(Lamps, Index, Runway.bLanding && bStartEnd, FLinearColor(1.f, 1.f, 1.f) * FMath::Max(Runway.Dim, 0.7f), 1.f, 0.5f, -Lamp.Index / Count, 0.06f);
			break;
		}
		}
	}
	Lamps->MarkRenderStateDirty();
}

void UAirportLightsSubsystem::UpdatePapi()
{
	if (!PapiLamps || Papis.Num() == 0)
	{
		return;
	}
	APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(GetWorld(), 0);
	if (!Camera)
	{
		return;
	}
	const FVector Eye = Camera->GetCameraLocation();
	bool bChanged = false;
	for (int32 Index = 0; Index < Papis.Num(); ++Index)
	{
		FPapiUnit& Unit = Papis[Index];
		const FRunwayLights& Runway = Runways[Unit.Runway];
		int32 Shown = 0;
		if (Runway.Direction != 0 && Runway.bLanding && Unit.bAtB == (Runway.Direction < 0))
		{
			const FVector2D Away = FVector2D(Eye - Unit.Location);
			const double Flat = FMath::Max(Away.Size(), 1.0);
			const bool bWhite = FMath::RadiansToDegrees(FMath::Atan2(Eye.Z - Unit.Location.Z, Flat)) > Unit.AngleDeg;
			// The beam points down the final: from the side (the tower) only a faint glow
			const bool bInBeam = FVector2D::DotProduct(Away / Flat, Unit.Final) > 0.7;
			Shown = bWhite ? (bInBeam ? 1 : 3) : (bInBeam ? 2 : 4);
		}
		if (Shown != Unit.Shown || bForce)
		{
			Unit.Shown = Shown;
			const FLinearColor Color = (Shown == 1 || Shown == 3 ? FLinearColor(1.f, 0.95f, 0.9f) : Red) * (Shown >= 3 ? 0.2f : 1.f) * FMath::Max(Runway.Dim, 0.2f);
			for (int32 Lamp = 0; Lamp < 2; ++Lamp)
			{
				SetLamp(PapiLamps, Index * 2 + Lamp, Shown > 0, Color, 0.9f);
			}
			bChanged = true;
		}
	}
	if (bChanged)
	{
		PapiLamps->MarkRenderStateDirty();
	}
}

FString UAirportLightsSubsystem::DescribeEnd(const FString& End, float LengthCm)
{
	const FEndSpec Spec = FindEnd(End, LengthCm);
	TArray<FString> Parts;
	Parts.Add(Spec.ApproachM > 0.f ? FString::Printf(TEXT("ALS %.0f %s"), Spec.ApproachM, Spec.bSimpleApproach ? TEXT("SALS") : TEXT("CAT")) : TEXT("no ALS"));
	if (Spec.bTouchdown)
	{
		Parts.Add(TEXT("TDZ"));
	}
	Parts.Add(Spec.Papi > 0 ? FString::Printf(TEXT("PAPI %s %.1f"), Spec.Papi > 1 ? TEXT("LR") : TEXT("L"), Spec.PapiDeg) : TEXT("no PAPI"));
	if (Spec.DisplacedM > 0.f)
	{
		Parts.Add(FString::Printf(TEXT("DTHR %.0f"), Spec.DisplacedM));
	}
	if (Spec.StopShortM > 0.f)
	{
		Parts.Add(FString::Printf(TEXT("ends %.0f short"), Spec.StopShortM));
	}
	Parts.Add(Spec.CentreM > 0.f ? FString::Printf(TEXT("CL %.0f"), Spec.CentreM) : TEXT("no CL"));
	Parts.Add(FString::Printf(TEXT("edge %.0f"), Spec.EdgeM));
	return FString::Join(Parts, TEXT(", "));
}

FString UAirportLightsSubsystem::Describe() const
{
	FString Text = FString::Printf(TEXT("Airport lights (%s): "), bDark ? TEXT("dark: full brightness, edge and apron lights on") : TEXT("day: runway lights dimmed"));
	for (const FRunwayLights& Runway : Runways)
	{
		Text += FString::Printf(TEXT("%s/%s %s; "), *Runway.EndA, *Runway.EndB, Runway.Direction == 0 ? TEXT("off")
			: *FString::Printf(TEXT("from %s%s"), Runway.Direction > 0 ? *Runway.EndA : *Runway.EndB, Runway.bLanding ? TEXT(" (landing: approach lights, PAPI)") : TEXT("")));
	}
	int32 PostsLit = 0, MastsLit = 0;
	for (const USpotLightComponent* Light : PostLights)
	{
		PostsLit += Light && Light->IsVisible() ? 1 : 0;
	}
	for (const USpotLightComponent* Light : Floodlights)
	{
		MastsLit += Light && Light->IsVisible() ? 1 : 0;
	}
	Text += FString::Printf(TEXT("%d taxiway edge lights%s, %d apron floodlights%s (%d lighting the ground now), %d lamp posts (%d lighting the ground now), %d tower screens unlit"),
		EdgeLamps ? EdgeLamps->GetInstanceCount() : 0, EdgeLamps && EdgeLamps->IsVisible() ? TEXT(" (on)") : TEXT(""), Floodlights.Num(),
		MastsFromMap > 0 ? *FString::Printf(TEXT(" on the masts of the map, %d along the motorways %s"), HighwayMasts, CVarHighwayLights.GetValueOnGameThread() > 0 ? TEXT("on") : TEXT("left out")) : TEXT(" over the stands (no DA_Masts: ATC.BakeMasts)"), MastsLit, PostLights.Num(), PostsLit, ScreensFixed);
	int32 BarsLit = 0, BarsH24 = 0;
	for (const FHoldBar& Bar : HoldBars)
	{
		BarsLit += Bar.bLit ? 1 : 0;
		BarsH24 += Bar.bH24 ? 1 : 0;
	}
	Text += FString::Printf(TEXT("; %d taxiway centreline lights%s; %d runway-holding points (%d H24, the rest in low visibility%s): %d stop bars red, %d dropped for an aircraft so far, guard lights %s"),
		CentreLamps ? CentreLamps->GetInstanceCount() : 0, CentreLamps && CentreLamps->IsVisible() ? TEXT(" (on)") : TEXT(""), HoldBars.Num(), BarsH24,
		bLowVisibility ? TEXT(", now") : TEXT(""), BarsLit, BarsDropped,
		GuardLamps && GuardLamps->IsVisible() ? TEXT("flashing") : TEXT("off"));
	return Text;
}

namespace
{
	void LightsCommand(const TArray<FString>& Args, UWorld* World)
	{
		UAirportLightsSubsystem* Lights = World ? World->GetSubsystem<UAirportLightsSubsystem>() : nullptr;
		if (!Lights)
		{
			return;
		}
		Lights->Refresh();
		UE_LOG(LogATC, Display, TEXT("ATC.AirportLights: %s"), *Lights->Describe());
	}

	FAutoConsoleCommandWithWorldAndArgs LightsCommandRegistration(TEXT("ATC.AirportLights"),
		TEXT("ATC.AirportLights: the runway, taxiway edge and apron lights now (and look again after a change of atc.RunwayLights, atc.TaxiEdgeLights, atc.ApronLights)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&LightsCommand));
}
