// Automation tests for the ATC building blocks. Run: Session Frontend > Automation > ATCSim,
// or headless: -ExecCmds="Automation RunTests ATCSim" -TestExit="Automation Test Queue Empty"

#include "TowerStripPanel.h"
#include "AircraftIdentityComponent.h"
#include "AircraftSpawnSubsystem.h"
#include "AirportData.h"
#include "ATCSimSettings.h"
#include "TrafficSubsystem.h"
#include "ATCMapSurvey.h"
#include "ATCSchematic.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCGameplayTags.h"
#include "ATCScoreSubsystem.h"
#include "ATCSoundComponent.h"
#include "ATCAmbienceSubsystem.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "GMICamera.h"
#include "GMICameraSubsystem.h"
#include "LensSetData.h"
#include "MonitorDisplay.h"
#include "PTZControllerComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "LightingRigComponent.h"
#include "PushbackControllerComponent.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "RoadNetworkData.h"
#include "PlatformBusSubsystem.h"
#include "HangarTowSubsystem.h"
#include "GeneralAviationSubsystem.h"
#include "ParkedCarData.h"
#include "TaxiShape.h"
#include "TaxiRules.h"
#include "TimeOfDaySubsystem.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Materials/MaterialInterface.h"
#include "Algo/Reverse.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "Misc/AutomationTest.h"
#include "HAL/IConsoleManager.h"
#include "Misc/ScopeExit.h"
#include "UObject/StrongObjectPtr.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCLensTest, "ATCSim.Camera.FocalLengthToFOV", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCLensTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("24 mm"), ULensLibrary::FocalLengthToFOV(24.f), 73.74f, 0.05f);
	TestEqual(TEXT("50 mm"), ULensLibrary::FocalLengthToFOV(50.f), 39.60f, 0.05f);
	TestEqual(TEXT("100 mm"), ULensLibrary::FocalLengthToFOV(100.f), 20.41f, 0.05f);
	TestEqual(TEXT("400 mm"), ULensLibrary::FocalLengthToFOV(400.f), 5.15f, 0.05f);
	TestEqual(TEXT("round trip"), ULensLibrary::FOVToFocalLength(ULensLibrary::FocalLengthToFOV(135.f)), 135.f, 0.01f);
	// Logarithmic zoom: half way from 25 to 100 mm is 50 mm, so 25 -> 50 takes as long as 50 -> 100
	TestEqual(TEXT("log zoom half way"), ULensLibrary::InterpolateFocalLength(25.f, 100.f, 0.5f), 50.f, 0.01f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPTZTest, "ATCSim.Camera.PTZ", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A GMI camera on a mast: a preset arrives with pan, tilt and zoom together (the zoom logarithmic), every input is
 * clamped, a turn takes the short way only when that stays within the limits, the joystick is slower when zoomed in,
 * a dome camera turns all the way round, and a lens change zooms to that lens.
 */
bool FATCPTZTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCSimCameraWorld"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	if (!World->HasBegunPlay())
	{
		World->GetWorldSettings()->NotifyBeginPlay();
	}
	auto Run = [World](float Seconds, TFunction<void()> EachFrame = nullptr)
	{
		const float Step = 1.f / 30.f;
		for (int32 Frame = 0; Frame < FMath::RoundToInt(Seconds / Step); ++Frame)
		{
			if (EachFrame)
			{
				EachFrame();
			}
			++GFrameCounter;
			World->Tick(LEVELTICK_All, Step);
		}
	};

	ULensSetData* Lenses = NewObject<ULensSetData>();
	FLensPreset Wide;
	Wide.Name = FText::FromString(TEXT("Wide"));
	Wide.FocalLengthMm = 24.f;
	FLensPreset Tele;
	Tele.Name = FText::FromString(TEXT("Tele"));
	Tele.FocalLengthMm = 100.f;
	Lenses->Lenses = { Wide, Tele };
	FCameraPreset Gate;
	Gate.PanDeg = 10.f;
	Gate.TiltDeg = -5.f;
	Gate.FocalLengthMm = 24.f;
	FCameraPreset Runway;
	Runway.PanDeg = 120.f;
	Runway.TiltDeg = -2.f;
	Runway.FocalLengthMm = 400.f;

	AGMICamera* Camera = World->SpawnActorDeferred<AGMICamera>(AGMICamera::StaticClass(), FTransform::Identity);
	Camera->PTZ->LensSet = Lenses;
	Camera->PTZ->Presets = { Gate, Runway };
	Camera->FinishSpawning(FTransform::Identity);
	UPTZControllerComponent* PTZ = Camera->PTZ;
	TestEqual(TEXT("starts at the first preset"), PTZ->PanDeg, 10.f, 0.01f);
	TestEqual(TEXT("the capture gets the field of view of 24 mm"), Camera->Capture->FOVAngle, 73.74f, 0.05f);

	// Half way in time the zoom is at the geometric middle and the pan half way; then everything arrives together
	PTZ->TransitionTime = 2.f;
	PTZ->GoToPresetIndex(1);
	Run(1.f);
	TestEqual(TEXT("zoom half way: geometric middle"), PTZ->FocalLengthMm, FMath::Sqrt(24.f * 400.f), 1.f);
	TestEqual(TEXT("pan half way"), PTZ->PanDeg, 65.f, 0.5f);
	Run(1.f);
	TestEqual(TEXT("pan at the preset"), PTZ->PanDeg, 120.f, 0.01f);
	TestEqual(TEXT("tilt at the preset"), PTZ->TiltDeg, -2.f, 0.01f);
	TestEqual(TEXT("zoom at the preset"), PTZ->FocalLengthMm, 400.f, 0.01f);
	TestEqual(TEXT("the capture gets the field of view of 400 mm"), Camera->Capture->FOVAngle, 5.15f, 0.01f);

	// Full joystick for one second at 400 mm: 40 deg/s scaled with the field of view
	const float Before = PTZ->PanDeg;
	Run(1.f, [PTZ]() { PTZ->AddPanInput(1.f); });
	TestEqual(TEXT("slower when zoomed in"), PTZ->PanDeg - Before, 40.f * ULensLibrary::FocalLengthToFOV(400.f) / ULensLibrary::FocalLengthToFOV(24.f), 0.05f);

	PTZ->SetPanTilt(200.f, 30.f, false);
	TestEqual(TEXT("pan clamped"), PTZ->PanDeg, 170.f, 0.01f);
	TestEqual(TEXT("tilt clamped"), PTZ->TiltDeg, 15.f, 0.01f);
	PTZ->SetFocalLength(1000.f, false);
	TestEqual(TEXT("zoom clamped"), PTZ->FocalLengthMm, 400.f, 0.01f);

	// From 160 to -160 the short way (+40) passes the cable stop at 170: the camera goes round through 0
	PTZ->SetPanTilt(160.f, 0.f, false);
	PTZ->SetPanTilt(-160.f, 0.f);
	Run(0.5f);
	TestTrue(TEXT("the long way round"), PTZ->PanDeg < 159.f && PTZ->PanDeg > -159.f);
	Run(2.f);
	TestEqual(TEXT("arrives"), PTZ->PanDeg, -160.f, 0.01f);

	// A dome camera has no stop: the short way through 180
	PTZ->PanLimitsDeg = FVector2D(-180.f, 180.f);
	PTZ->SetPanTilt(160.f, 0.f, false);
	PTZ->SetPanTilt(-160.f, 0.f);
	Run(0.5f);
	TestTrue(TEXT("dome takes the short way"), PTZ->PanDeg > 160.f);
	Run(2.f);
	TestEqual(TEXT("dome arrives"), PTZ->PanDeg, -160.f, 0.01f);

	PTZ->ZoomDuration = 0.5f;
	PTZ->SelectLens(1);
	Run(0.6f);
	TestEqual(TEXT("tele lens"), PTZ->FocalLengthMm, 100.f, 0.01f);
	TestEqual(TEXT("lens name"), PTZ->GetLensName().ToString(), FString(TEXT("Tele")));

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCCaptureBudgetTest, "ATCSim.Camera.CaptureBudget", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Five cameras, four of them on a screen that is seen: the two that matter most render at their own 20 Hz, the other
 * two at 5 Hz, the one nobody sees not at all, and never more than two pictures in one frame.
 */
bool FATCCaptureBudgetTest::RunTest(const FString& Parameters)
{
	TArray<FGMICaptureState> States;
	for (int32 Index = 0; Index < 5; ++Index)
	{
		FGMICaptureState& State = States.AddDefaulted_GetRef();
		State.bViewed = Index < 4;
		State.Priority = 4.f - Index;
		State.LiveRateHz = 20.f;
	}
	TArray<int32> Count;
	Count.Init(0, States.Num());
	int32 MostInOneFrame = 0;
	TArray<int32> Capture;
	for (int32 Frame = 0; Frame < 600; ++Frame)
	{
		UGMICameraSubsystem::PlanCaptures(States, 1.f / 60.f, 2, 5.f, 2, Capture);
		MostInOneFrame = FMath::Max(MostInOneFrame, Capture.Num());
		for (const int32 Index : Capture)
		{
			++Count[Index];
		}
	}
	TestTrue(TEXT("the two that matter most are live"), States[0].bLive && States[1].bLive && !States[2].bLive && !States[3].bLive);
	TestEqual(TEXT("live camera at 20 Hz"), float(Count[0]), 200.f, 2.f);
	TestEqual(TEXT("second live camera at 20 Hz"), float(Count[1]), 200.f, 2.f);
	TestEqual(TEXT("seen camera at 5 Hz"), float(Count[2]), 50.f, 2.f);
	TestEqual(TEXT("another seen camera at 5 Hz"), float(Count[3]), 50.f, 2.f);
	TestEqual(TEXT("unseen camera renders nothing"), Count[4], 0);
	TestTrue(TEXT("at most two pictures per frame"), MostInOneFrame <= 2);

	// Six live cameras that each want every frame: still two pictures per frame
	TArray<FGMICaptureState> Busy;
	Busy.Init(FGMICaptureState(), 6);
	for (FGMICaptureState& State : Busy)
	{
		State.bViewed = true;
		State.LiveRateHz = 60.f;
	}
	int32 Total = 0;
	for (int32 Frame = 0; Frame < 60; ++Frame)
	{
		UGMICameraSubsystem::PlanCaptures(Busy, 1.f / 60.f, 6, 5.f, 2, Capture);
		Total += Capture.Num();
	}
	TestEqual(TEXT("two pictures every frame"), Total, 120);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCCurveSpeedTest, "ATCSim.Aircraft.CurveSpeed", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCCurveSpeedTest::RunTest(const FString& Parameters)
{
	// 0.5 m/s2 in a 50 m radius turn: v = sqrt(0.5 * 50) = 5 m/s = 9.7 kt
	const float Speed = UTaxiControllerComponent::CurveSpeed(1.f / 5000.f, 50.f);
	TestEqual(TEXT("50 m radius"), Speed / ATCUnits::KnotsToCms, 9.72f, 0.05f);
	TestTrue(TEXT("straight = no limit"), UTaxiControllerComponent::CurveSpeed(0.f, 50.f) > 100000.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCSunTest, "ATCSim.Environment.SunPosition", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCSunTest::RunTest(const FString& Parameters)
{
	float Elevation = 0.f, Azimuth = 0.f;

	// Schiphol, 21 June around solar noon (11:43 UTC): ~61 degrees, due south
	UTimeOfDaySubsystem::ComputeSun(52.3086, 4.7639, FDateTime(2026, 6, 21, 11, 43, 0), Elevation, Azimuth);
	TestEqual(TEXT("summer elevation"), Elevation, 61.1f, 1.f);
	TestEqual(TEXT("summer azimuth"), Azimuth, 180.f, 3.f);

	// 21 December: ~14 degrees
	UTimeOfDaySubsystem::ComputeSun(52.3086, 4.7639, FDateTime(2026, 12, 21, 11, 45, 0), Elevation, Azimuth);
	TestEqual(TEXT("winter elevation"), Elevation, 14.3f, 1.f);

	// Midnight: below the horizon, night
	UTimeOfDaySubsystem::ComputeSun(52.3086, 4.7639, FDateTime(2026, 12, 21, 23, 0, 0), Elevation, Azimuth);
	TestTrue(TEXT("night phase"), UTimeOfDaySubsystem::PhaseForElevation(Elevation) == EDayPhase::Night);

	// The light travels away from the sun: sun in the south at 30 degrees -> light points north and down
	const FVector Light = UTimeOfDaySubsystem::SunLightRotation(30.f, 180.f, 0.f).Vector();
	TestTrue(TEXT("light points north"), Light.X > 0.8f);
	TestTrue(TEXT("light points down"), Light.Z < -0.4f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCWeatherTest, "ATCSim.Environment.Weather", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCWeatherTest::RunTest(const FString& Parameters)
{
	FWeatherState Clear;
	Clear.VisibilityM = 10000.f;
	FWeatherState Mist;
	Mist.VisibilityM = 100.f;
	Mist.CloudCoverage = 1.f;
	Mist.Precipitation = EPrecipitationType::None;
	FWeatherState Rain;
	Rain.Precipitation = EPrecipitationType::Rain;
	Rain.PrecipitationRate = 1.f;
	FWeatherState Snow;
	Snow.Precipitation = EPrecipitationType::Snow;
	Snow.PrecipitationRate = 1.f;

	const FWeatherState Half = FWeatherState::Lerp(Clear, Mist, 0.5f);
	TestEqual(TEXT("visibility blends in log space"), Half.VisibilityM, 1000.f, 1.f);
	TestEqual(TEXT("coverage blends linearly"), Half.CloudCoverage, 0.55f, 0.001f);

	const FWeatherState Early = FWeatherState::Lerp(Rain, Snow, 0.25f);
	const FWeatherState Late = FWeatherState::Lerp(Rain, Snow, 0.75f);
	TestTrue(TEXT("rain fades out first"), Early.Precipitation == EPrecipitationType::Rain);
	TestEqual(TEXT("rain at half"), Early.PrecipitationRate, 0.5f, 0.001f);
	TestTrue(TEXT("then snow fades in"), Late.Precipitation == EPrecipitationType::Snow);

	// Koschmieder through the engine fog formula: 300 m mist and the engine default 0.02 (~4 km)
	TestEqual(TEXT("fog density at 300 m"), ULightingRigComponent::VisibilityToFogDensity(300.f), 0.2714f, 0.001f);
	TestEqual(TEXT("fog density at 4 km"), ULightingRigComponent::VisibilityToFogDensity(4000.f), 0.0204f, 0.001f);
	return true;
}

namespace ATCTest
{
	ATaxiRoute* MakeRoute(UWorld* World, const TArray<FVector>& Points)
	{
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(Points[0], FRotator::ZeroRotator);
		Route->bShowCenterline = false;
		Route->Spline->ClearSplinePoints(false);
		for (const FVector& Point : Points)
		{
			Route->Spline->AddSplinePoint(Point, ESplineCoordinateSpace::World, false);
		}
		Route->Spline->UpdateSpline();
		Route->Rebuild();
		return Route;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPushbackTaxiTest, "ATCSim.Aircraft.PushbackAndTaxi", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A B738 pushes back, taxis on its own, waits for clearance at the holding point and stops on the end of the route. */
bool FATCPushbackTaxiTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCSimTestWorld"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	if (!World->HasBegunPlay())
	{
		World->GetWorldSettings()->NotifyBeginPlay();
	}

	ATaxiRoute* Push = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(-2000, 0, 0), FVector(-4475, -1025, 0), FVector(-5500, -3500, 0), FVector(-5500, -4500, 0) });
	ATaxiRoute* Taxi = ATCTest::MakeRoute(World, { FVector(-5500, -4500, 0), FVector(-5500, 12000, 0), FVector(-4036, 15536, 0), FVector(-500, 17000, 0), FVector(20000, 17000, 0) });

	const FVector HoldingPointLocation(10000.f, 17000.f, 0.f);
	FTaxiStop HoldingPoint;
	HoldingPoint.Name = TEXT("HP");
	HoldingPoint.Distance = UAircraftMovementComponent::GetDistanceClosestTo(Taxi->Spline, HoldingPointLocation);
	HoldingPoint.bRequiresClearance = true;
	Taxi->Stops = { HoldingPoint };
	FSpeedZone Apron;
	Apron.EndDistance = UAircraftMovementComponent::GetDistanceClosestTo(Taxi->Spline, FVector(-5500, 12000, 0));
	Apron.MaxSpeedKt = 10.f;
	Taxi->SpeedZones = { Apron };
	Taxi->Rebuild();

	AStand* Stand = World->SpawnActor<AStand>(FVector::ZeroVector, FRotator::ZeroRotator);
	FPushbackOption Option;
	Option.Route = Push;
	Stand->PushbackOptions = { Option };

	UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
	Type->WingspanM = 35.8f;
	Type->LengthM = 39.5f;
	Type->WheelbaseM = 15.6f;

	AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
	Aircraft->SetAircraftType(Type);
	Aircraft->Identity->Callsign = TEXT("TEST01");
	Aircraft->Identity->Stand = Stand;
	Aircraft->PushbackController->TugConnectTime = 2.f;
	Aircraft->PushbackController->TugDisconnectTime = 2.f;
	Stand->SetOccupant(Aircraft);

	FPushbackRequest Request;
	Request.TaxiRouteAfter = Taxi;
	TestTrue(TEXT("pushback accepted"), IAircraftCommands::Execute_RequestPushback(Aircraft, Request));
	// No approval needed: Requested passes straight on to TugConnecting
	TestTrue(TEXT("tug connecting right after the request"), Aircraft->PushbackController->GetState() == EPushbackState::TugConnecting);

	TSet<EPushbackState> PushStates;
	TSet<ETaxiState> TaxiStates;
	float MaxApronSpeedKt = 0.f;
	float HoldingError = -1.f;
	FVector PushEndLocation = FVector::ZeroVector;
	FVector PushEndForward = FVector::ZeroVector;
	float HoldingTime = 0.f;
	bool bCleared = false;
	const float Step = 1.f / 30.f;
	float Time = 0.f;

	for (; Time < 900.f; Time += Step)
	{
		// Timers tick once per engine frame: advance the frame counter like the engine loop would
		++GFrameCounter;
		World->Tick(LEVELTICK_All, Step);

		const EPushbackState PushState = Aircraft->PushbackController->GetState();
		const ETaxiState TaxiState = Aircraft->TaxiController->GetState();
		if (!PushStates.Contains(EPushbackState::TugDisconnecting) && PushState == EPushbackState::TugDisconnecting)
		{
			PushEndLocation = Aircraft->GetActorLocation();
			PushEndForward = Aircraft->GetActorForwardVector();
		}
		PushStates.Add(PushState);
		TaxiStates.Add(TaxiState);

		if (TaxiState == ETaxiState::Taxiing || TaxiState == ETaxiState::Braking)
		{
			if (Aircraft->Movement->Distance < Apron.EndDistance)
			{
				MaxApronSpeedKt = FMath::Max(MaxApronSpeedKt, Aircraft->Movement->Speed / ATCUnits::KnotsToCms);
			}
		}

		if (TaxiState == ETaxiState::Holding && !bCleared)
		{
			if (HoldingError < 0.f)
			{
				HoldingError = FVector::Dist(Aircraft->GetActorLocation(), Taxi->Spline->GetLocationAtDistanceAlongSpline(HoldingPoint.Distance, ESplineCoordinateSpace::World));
			}
			// The controller gives clearance after 10 s
			HoldingTime += Step;
			if (HoldingTime > 10.f)
			{
				TestTrue(TEXT("clearance accepted"), IAircraftCommands::Execute_ContinueTaxi(Aircraft));
				bCleared = true;
			}
		}
		if (TaxiState == ETaxiState::Arrived)
		{
			break;
		}
	}

	for (EPushbackState Expected : { EPushbackState::TugConnecting, EPushbackState::Pushing, EPushbackState::Stopping,
		EPushbackState::TugDisconnecting, EPushbackState::Completed })
	{
		TestTrue(FString::Printf(TEXT("pushback went through %s"), *UEnum::GetValueAsString(Expected)), PushStates.Contains(Expected));
	}
	TestTrue(TEXT("pushback ends within 0.5 m of its end point"), FVector::Dist(PushEndLocation, FVector(-5500, -4500, 0)) < 50.f);
	TestTrue(TEXT("after pushback the nose faces east (+Y)"), PushEndForward.Y > 0.95f);
	TestTrue(TEXT("taxi started on its own after pushback"), TaxiStates.Contains(ETaxiState::Taxiing));
	TestTrue(TEXT("stopped at the holding point"), HoldingError >= 0.f && HoldingError < 50.f);
	TestTrue(TEXT("apron speed limit 10 kt"), MaxApronSpeedKt <= 10.5f);
	TestTrue(TEXT("arrived"), Aircraft->TaxiController->GetState() == ETaxiState::Arrived);
	TestTrue(TEXT("stopped within 0.5 m of the route end"), FVector::Dist(Aircraft->GetActorLocation(), FVector(20000, 17000, 0)) < 50.f);
	TestTrue(TEXT("stand vacated"), Stand->GetOccupant() == nullptr);
	AddInfo(FString::Printf(TEXT("Cycle took %.0f s, max apron speed %.1f kt, holding error %.1f cm"), Time, MaxApronSpeedKt, HoldingError));

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTaxiLightsTest, "ATCSim.Aircraft.TaxiLights", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Follow the greens on a straight 1 km route with a stop bar on the waypoint "HP" at 530 m. */
bool FATCTaxiLightsTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCSimLightsWorld"));
	ATaxiRoute* Route = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(100000, 0, 0) });
	FTaxiStop Stop;
	Stop.Name = TEXT("HP");
	Stop.Distance = 50000.f;
	Stop.bRequiresClearance = true;
	Route->Stops = { Stop };
	FTaxiWaypoint Line;
	Line.Name = TEXT("HP");
	Line.Distance = 53000.f;
	Route->Waypoints = { Line };
	// Fixed 15 m (low visibility) so the counts below don't depend on the default spacing
	Route->LightSpacingCm = 1500.f;
	Route->Rebuild();

	const TArray<float>& Data = Route->Lights->PerInstanceSMCustomData;
	const int32 Count = Route->Lights->GetInstanceCount();
	if (!TestTrue(TEXT("lights built (ATC.CreateTaxiLights has run)"), Count > 0))
	{
		World->DestroyWorld(false);
		return false;
	}
	// Centerline lights are green (custom data 2 = G), the stop bar lights red and last
	auto LitGreens = [&Data, Count]()
	{
		int32 Lit = 0;
		for (int32 Index = 0; Index < Count; ++Index)
		{
			Lit += Data[Index * 4] > 0.5f && Data[Index * 4 + 2] > 0.5f ? 1 : 0;
		}
		return Lit;
	};
	auto BarOn = [&Data, Count]() { return Data[(Count - 1) * 4] > 0.5f; };

	TestEqual(TEXT("67 centerline lights every 15 m plus a 9-light bar"), Count, 67 + 9);
	TestEqual(TEXT("idle: no greens"), LitGreens(), 0);
	TestTrue(TEXT("idle: bar on"), BarOn());

	// Two aircraft on the route: the first is "Route" (any object works as a key), the second "World"
	Route->ShowGuidance(Route, 10000.f, 0);
	TestEqual(TEXT("taxiing: greens 400 m ahead"), LitGreens(), 26);
	Route->ShowGuidance(Route, 49000.f, 0);
	TestEqual(TEXT("holding: greens up to the bar only"), LitGreens(), 2);
	TestTrue(TEXT("holding: bar on"), BarOn());
	Route->ShowGuidance(World, 1000.f, 0);
	TestEqual(TEXT("second aircraft behind: both stretches lit"), LitGreens(), 2 + 26);
	Route->ShowGuidance(Route, 49000.f, 1);
	TestFalse(TEXT("cleared: bar off"), BarOn());
	TestEqual(TEXT("cleared: greens past the bar, plus the second aircraft's"), LitGreens(), 26 + 26);
	Route->ShowGuidance(Route, 60000.f, 1);
	TestTrue(TEXT("bar back on once the aircraft is past it"), BarOn());
	Route->ClearGuidance(Route);
	TestEqual(TEXT("first aircraft gone: only the second one's greens"), LitGreens(), 26);
	Route->ClearGuidance(World);
	TestEqual(TEXT("empty route: no greens"), LitGreens(), 0);

	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCSpawnTrafficTest, "ATCSim.Aircraft.SpawnAndSeparation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Two aircraft asked for the same place on a 2 km route: the second waits in the queue until the first has left,
 * then follows it, stops the separation distance behind it at the holding point, and takes its place after the
 * first is cleared and removed at the route end.
 */
bool FATCSpawnTrafficTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCSimSpawnWorld"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	if (!World->HasBegunPlay())
	{
		World->GetWorldSettings()->NotifyBeginPlay();
	}
	auto Cleanup = [World]()
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	};

	ATaxiRoute* Route = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(200000, 0, 0) });
	FTaxiStop HoldingPoint;
	HoldingPoint.Name = TEXT("HP");
	HoldingPoint.Distance = 150000.f;
	HoldingPoint.bRequiresClearance = true;
	Route->Stops = { HoldingPoint };
	Route->Rebuild();

	UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
	Type->WingspanM = 35.8f;
	Type->LengthM = 39.5f;
	Type->WheelbaseM = 15.6f;
	Type->MaxTaxiSpeedKt = 20.f;

	UAircraftSpawnSubsystem* Spawner = World->GetSubsystem<UAircraftSpawnSubsystem>();
	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	if (!TestNotNull(TEXT("spawn manager"), Spawner) || !TestNotNull(TEXT("traffic subsystem"), Traffic))
	{
		Cleanup();
		return false;
	}

	FAircraftSpawnRequest Request;
	Request.Route = Route;
	Request.Type = Type;
	Request.AircraftClass = AATCAircraft::StaticClass();
	Request.StartDistanceM = 100.f;
	Request.RemoveDelaySeconds = 2.f;
	Request.Callsign = TEXT("LEAD1");
	TestEqual(TEXT("first spawns"), Spawner->RequestSpawn(Request), FName(TEXT("LEAD1")));
	Request.Callsign = TEXT("FOLL2");
	TestEqual(TEXT("second accepted"), Spawner->RequestSpawn(Request), FName(TEXT("FOLL2")));
	TestEqual(TEXT("second waits: the place is taken"), Spawner->GetQueuedCallsigns().Num(), 1);

	const float Separation = GetDefault<UATCSimSettings>()->TaxiSeparationM * 100.f;
	float MinGap = BIG_NUMBER;
	float QueueGap = -1.f;
	float HeldTime = 0.f;
	float FollowerHoldError = -1.f;
	bool bLeaderCleared = false;
	bool bLeaderRemoved = false;
	const float Step = 1.f / 30.f;
	for (float Time = 0.f; Time < 900.f; Time += Step)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, Step);

		AATCAircraft* Leader = Cast<AATCAircraft>(Traffic->FindAircraft(TEXT("LEAD1")));
		AATCAircraft* Follower = Cast<AATCAircraft>(Traffic->FindAircraft(TEXT("FOLL2")));
		if (bLeaderCleared && !Leader)
		{
			bLeaderRemoved = true;
		}
		if (Leader && Follower && !Leader->IsTakingOff())
		{
			FVector LeaderTail, LeaderNose, FollowerTail, FollowerNose;
			float HalfSpan = 0.f;
			Leader->GetFootprint(LeaderTail, LeaderNose, HalfSpan);
			Follower->GetFootprint(FollowerTail, FollowerNose, HalfSpan);
			const float Gap = LeaderTail.X - FollowerNose.X;
			MinGap = FMath::Min(MinGap, Gap);

			// Leader waiting for clearance and the follower standing still behind it: the queue
			if (!bLeaderCleared && Leader->TaxiController->GetState() == ETaxiState::Holding && Follower->Movement->Speed < 1.f
				&& Follower->TaxiController->GetTrafficAhead() == Leader)
			{
				HeldTime += Step;
				if (HeldTime > 5.f)
				{
					QueueGap = Gap;
					TestTrue(TEXT("leader cleared"), Leader->TaxiController->ContinueTaxi());
					bLeaderCleared = true;
				}
			}
		}
		if (Follower && bLeaderRemoved && Follower->TaxiController->GetState() == ETaxiState::Holding)
		{
			FollowerHoldError = FMath::Abs(Follower->Movement->Distance - HoldingPoint.Distance);
			break;
		}
	}

	TestEqual(TEXT("queue empty: the second aircraft spawned"), Spawner->GetQueuedCallsigns().Num(), 0);
	TestTrue(TEXT("never closer than the separation (5 m margin)"), MinGap > Separation - 500.f);
	TestTrue(TEXT("queued at the separation distance behind the leader"), QueueGap > Separation - 500.f && QueueGap < Separation + 1000.f);
	TestTrue(TEXT("leader removed after arriving at the route end"), bLeaderRemoved);
	TestTrue(TEXT("follower moved up and holds at the holding point"), FollowerHoldError >= 0.f && FollowerHoldError < 50.f);
	AddInfo(FString::Printf(TEXT("Minimum gap %.1f m, queue gap %.1f m, follower holding error %.1f cm"), MinGap / 100.f, QueueGap / 100.f, FollowerHoldError));

	Cleanup();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCParkedModelTest, "ATCSim.Aircraft.ParkedModelStandIn", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A gate with a parked model of the map: when the traffic starts, an aircraft of the model's type and airline stands on
 * the gate and the model is hidden. Removed before its pushback, the model is back; after its pushback it stays hidden.
 * With ParkedModelShare 0.5 the second gate's model is taken away instead (gate free), and is back when the traffic stops.
 */
bool FATCParkedModelTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCSimParkedWorld"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	if (!World->HasBegunPlay())
	{
		World->GetWorldSettings()->NotifyBeginPlay();
	}

	ATaxiRoute* Push = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(-6000, 0, 0) });
	ATaxiRoute* Taxi = ATCTest::MakeRoute(World, { FVector(-6000, 0, 0), FVector(-6000, 50000, 0) });
	Taxi->RouteTag = FGameplayTag::RequestGameplayTag(TEXT("Route.Showcase.S1.Runway"));
	AStand* Stand = World->SpawnActor<AStand>(FVector::ZeroVector, FRotator::ZeroRotator);
	Stand->StandTag = FGameplayTag::RequestGameplayTag(TEXT("Stand.Showcase.S1"));
	FPushbackOption Option;
	Option.Route = Push;
	Stand->PushbackOptions = { Option };
	AActor* Model = World->SpawnActor<AActor>(FVector::ZeroVector, FRotator::ZeroRotator);

	UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
	Type->WingspanM = 35.8f;
	Type->LengthM = 39.5f;
	Type->WheelbaseM = 15.6f;
	UTrafficMixData* Mix = NewObject<UTrafficMixData>();
	Mix->AircraftClass = AATCAircraft::StaticClass();

	ATrafficDirector* Director = World->SpawnActor<ATrafficDirector>();
	Director->TrafficMix = Mix;
	Director->bDeparturesAtStart = false;
	Director->ArrivalsPerHour = 0.f;
	FTrafficGate& Gate = Director->Gates.AddDefaulted_GetRef();
	Gate.Stand = Stand->StandTag;
	Gate.DepartureRoute = Taxi->RouteTag;
	Gate.ParkedModels = { Model };
	Gate.ParkedType = Type;
	Gate.ParkedAirline = TEXT("KLM");

	// A second gate with a model: with ParkedModelShare 0.5 only every other model comes to life, this one is taken away
	AStand* Stand2 = World->SpawnActor<AStand>(FVector(0, 8000, 0), FRotator::ZeroRotator);
	Stand2->StandTag = FGameplayTag::RequestGameplayTag(TEXT("Stand.Showcase.S2"));
	AActor* Model2 = World->SpawnActor<AActor>(FVector(0, 8000, 0), FRotator::ZeroRotator);
	FTrafficGate& Gate2 = Director->Gates.AddDefaulted_GetRef();
	Gate2.Stand = Stand2->StandTag;
	Gate2.DepartureRoute = Taxi->RouteTag;
	Gate2.ParkedModels = { Model2 };
	Gate2.ParkedType = Type;
	Gate2.ParkedAirline = TEXT("KLM");
	Director->ParkedModelShare = 0.5f;
	Director->StartTraffic();
	TestTrue(TEXT("second model taken away"), Model2->IsHidden());
	TestTrue(TEXT("its gate is free"), Stand2->GetOccupant() == nullptr);

	const AATCAircraft* StandIn = Cast<AATCAircraft>(Stand->GetOccupant());
	const FName Callsign = StandIn ? StandIn->Identity->Callsign : NAME_None;
	TestTrue(TEXT("an aircraft stands on the gate"), StandIn != nullptr);
	TestTrue(TEXT("of the model's type"), StandIn && StandIn->AircraftType == Type);
	TestTrue(TEXT("with a callsign of the model's airline"), Callsign.ToString().StartsWith(TEXT("KLM")));
	TestTrue(TEXT("the model is hidden"), Model->IsHidden());

	// A scenario clears the airport before it pushed back: the model stands there again
	World->GetSubsystem<UAircraftSpawnSubsystem>()->Despawn(Callsign);
	TestFalse(TEXT("removed while parked: the model is back"), Model->IsHidden());

	// One that pushed back has left the stand: the model stays hidden after it is gone
	AATCAircraft* Leaving = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
	Leaving->SetAircraftType(Type);
	Leaving->Identity->Callsign = TEXT("KLM2");
	Leaving->Identity->Stand = Stand;
	Stand->SetOccupant(Leaving);
	Leaving->StandInFor({ Model });
	TestTrue(TEXT("hidden again by the next stand-in"), Model->IsHidden());
	FPushbackRequest Request;
	Request.TaxiRouteAfter = Taxi;
	TestTrue(TEXT("pushback accepted"), IAircraftCommands::Execute_RequestPushback(Leaving, Request));
	Leaving->Destroy();
	TestTrue(TEXT("removed after its pushback: the model stays hidden"), Model->IsHidden());

	Director->StopTraffic();
	TestFalse(TEXT("traffic stopped: the model taken away is back"), Model2->IsHidden());
	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCGeoTest, "ATCSim.Airports.GeoToMap", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCGeoTest::RunTest(const FString& Parameters)
{
	// Schiphol Tower Centrum (map origin, north along -Y) to Tower West (OSM): 2690.8 m north, 3039.0 m west (WGS84)
	const double Lat0 = 52.3075170, Lon0 = 4.7624393;
	const FVector West = UAirportData::ProjectGeo(Lat0, Lon0, -90.f, FVector::ZeroVector, 52.3316991, 4.7178680);
	TestEqual(TEXT("west of the centre tower"), West.X, -303904.0, 100.0);
	TestEqual(TEXT("north of the centre tower"), West.Y, -269083.0, 100.0);

	double Lat = 0.0, Lon = 0.0;
	UAirportData::UnprojectGeo(Lat0, Lon0, -90.f, FVector::ZeroVector, West, Lat, Lon);
	TestEqual(TEXT("round trip latitude"), Lat, 52.3316991, 1e-7);
	TestEqual(TEXT("round trip longitude"), Lon, 4.7178680, 1e-7);

	// North along +X and an origin elsewhere: the same distance
	const FVector Turned = UAirportData::ProjectGeo(Lat0, Lon0, 0.f, FVector(1000.0, 2000.0, 0.0), 52.3316991, 4.7178680);
	TestEqual(TEXT("north is +X"), Turned.X - 1000.0, 269083.0, 100.0);
	TestEqual(TEXT("west is -Y"), Turned.Y - 2000.0, -303904.0, 100.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCNetworkTest, "ATCSim.Editor.RouteNetwork", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCNetworkTest::RunTest(const FString& Parameters)
{
	auto Line = [](TArray<FVector>& Points, const FVector& A, const FVector& B)
	{
		const int32 Steps = FMath::CeilToInt(FVector::Dist(A, B) / 100.0);
		for (int32 Step = 0; Step <= Steps; ++Step)
		{
			Points.Add(FMath::Lerp(A, B, double(Step) / Steps));
		}
	};

	// A taxiway: centerline with edge lines 11 m either side
	TArray<FVector> Taxiway;
	Line(Taxiway, FVector(0, 0, 0), FVector(10000, 0, 0));
	Line(Taxiway, FVector(0, 1100, 0), FVector(10000, 1100, 0));
	Line(Taxiway, FVector(0, -1100, 0), FVector(10000, -1100, 0));
	ATCMapSurvey::FNetwork Edges;
	Edges.Build(Taxiway, 75.f, 220.f);
	TestEqual(TEXT("centerline costs 1"), Edges.LineCost(Edges.Nearest(FVector(2500, 0, 0))), 1.f);
	TestTrue(TEXT("edge line costs more"), Edges.LineCost(Edges.Nearest(FVector(2500, 1100, 0))) > 1.f);

	// A centerline and a stand lead-in that stops 41 m short of it
	TArray<FVector> Points;
	Line(Points, FVector(0, 0, 0), FVector(10000, 0, 0));
	Line(Points, FVector(5000, -6000, 0), FVector(5000, -4100, 0));
	ATCMapSurvey::FNetwork Network;
	Network.Build(Points, 75.f, 220.f);

	// From the stand to the taxiway: along the lead-in, over the gap (bridged in the line's own direction) and on
	const TArray<FVector> Route = Network.Route(FVector(5000, -6000, 0), FVector(9000, 0, 0));
	double Length = 0.0;
	for (int32 Index = 1; Index < Route.Num(); ++Index)
	{
		Length += FVector::Dist2D(Route[Index - 1], Route[Index]);
	}
	TestTrue(TEXT("route found"), Route.Num() > 2);
	TestTrue(TEXT("route is lead-in + gap + taxiway (about 100 m)"), Length > 9500.0 && Length < 11000.0);
	TestTrue(TEXT("route ends on the centerline"), FMath::Abs(Route.Last().Y) < 100.0);

	// Corners get arcs that stay tangent to both legs
	const TArray<FVector> Round = ATCMapSurvey::RoundCorners({ FVector(0, 0, 0), FVector(10000, 0, 0), FVector(10000, 10000, 0) }, 3000.f);
	TestTrue(TEXT("corner rounded"), Round.Num() > 3);
	TestTrue(TEXT("arc starts 30 m before the corner"), Round.ContainsByPredicate([](const FVector& P) { return P.Equals(FVector(7000, 0, 0), 1.0); }));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTriangulateTest, "ATCSim.Editor.Triangulate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FATCTriangulateTest::RunTest(const FString& Parameters)
{
	// An L-shaped footprint (concave), clockwise, closed like an OSM way
	const TArray<FVector2D> Outline = { FVector2D(0, 0), FVector2D(0, 2), FVector2D(1, 2), FVector2D(1, 1), FVector2D(2, 1), FVector2D(2, 0), FVector2D(0, 0) };
	TArray<int32> Indices;
	TestTrue(TEXT("triangulated"), ATCSchematic::Triangulate(Outline, Indices));
	TestEqual(TEXT("n - 2 triangles"), Indices.Num(), 12);
	double Area = 0.0;
	for (int32 Index = 0; Index + 2 < Indices.Num(); Index += 3)
	{
		const FVector2D A = Outline[Indices[Index]], B = Outline[Indices[Index + 1]], C = Outline[Indices[Index + 2]];
		Area += FMath::Abs((B - A) ^ (C - A)) * 0.5;
	}
	TestEqual(TEXT("area of the L"), Area, 3.0, 1e-6);
	return true;
}

namespace ATCTest
{
	UWorld* MakePlayWorld(const TCHAR* Name)
	{
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, Name);
		FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
		Context.SetCurrentWorld(World);
		World->InitializeActorsForPlay(FURL());
		World->BeginPlay();
		if (!World->HasBegunPlay())
		{
			World->GetWorldSettings()->NotifyBeginPlay();
		}
		return World;
	}

	void DestroyPlayWorld(UWorld* World)
	{
		GEngine->DestroyWorldContext(World);
		World->DestroyWorld(false);
	}

	/** A taxiway like the Schiphol routes: straight lines with 30 m arcs in the corners, so shared stretches really coincide. */
	ATaxiRoute* MakeTaxiway(UWorld* World, const TArray<FVector>& Corners)
	{
		const TArray<FVector> Points = ATCMapSurvey::RoundCorners(Corners, 3000.f);
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(Points[0], FRotator::ZeroRotator);
		Route->bShowCenterline = false;
		Route->Spline->ClearSplinePoints(false);
		for (const FVector& Point : Points)
		{
			Route->Spline->AddSplinePoint(Point, ESplineCoordinateSpace::World, false);
		}
		for (int32 Index = 0; Index < Points.Num(); ++Index)
		{
			Route->Spline->SetSplinePointType(Index, ESplinePointType::CurveClamped, false);
		}
		Route->Spline->UpdateSpline();
		Route->Rebuild();
		return Route;
	}

	/** An A320-sized type that taxis at 20 kt. */
	UAircraftTypeData* MakeNarrowBody()
	{
		UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
		Type->WingspanM = 35.8f;
		Type->LengthM = 37.6f;
		Type->WheelbaseM = 12.6f;
		Type->MaxTaxiSpeedKt = 20.f;
		return Type;
	}

	/** An aircraft on a route with its nose along it, taxiing from there to EndCm (-1 = the end of the route). */
	AATCAircraft* StartOnRoute(UWorld* World, UAircraftTypeData* Type, const TCHAR* Callsign, ATaxiRoute* Route, float StartCm, float EndCm = -1.f)
	{
		AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
		Aircraft->Identity->Callsign = Callsign;
		Aircraft->SetAircraftType(Type);
		Aircraft->PlaceOnRoute(Route, StartCm);
		Aircraft->TaxiController->StartTaxiBetween(Route, StartCm, EndCm);
		return Aircraft;
	}

	/** How far the main gear is from the line it follows (0 = exactly on it). */
	float OffLine(const AATCAircraft* Aircraft)
	{
		const USplineComponent* Path = Aircraft->Movement->Path;
		if (!Path || Aircraft->Movement->Distance < 0.f || Aircraft->Movement->Distance > Path->GetSplineLength())
		{
			return 0.f;
		}
		return FVector::Dist(Aircraft->GetActorLocation(), Path->GetLocationAtDistanceAlongSpline(Aircraft->Movement->Distance, ESplineCoordinateSpace::World));
	}

	/** What a run of the world saw: overlaps, distance off the line, who stood still how long, when it was over. */
	struct FWatch
	{
		int32 Overlaps = 0;
		float MaxOffLineCm = 0.f;
		TMap<FName, float> StoodSeconds;
		float Seconds = 0.f;
		bool bAllArrived = false;

		/** One step of 1/30 s; true when every aircraft has arrived. */
		bool Step(UWorld* World, const TArray<AATCAircraft*>& Aircraft)
		{
			const float Delta = 1.f / 30.f;
			++GFrameCounter;
			World->Tick(LEVELTICK_All, Delta);
			Seconds += Delta;
			bAllArrived = true;
			for (int32 Index = 0; Index < Aircraft.Num(); ++Index)
			{
				const AATCAircraft* One = Aircraft[Index];
				const ETaxiState State = One->TaxiController->GetState();
				bAllArrived &= State == ETaxiState::Arrived;
				MaxOffLineCm = FMath::Max(MaxOffLineCm, OffLine(One));
				if ((State == ETaxiState::Taxiing || State == ETaxiState::Braking) && One->Movement->Speed < 50.f)
				{
					StoodSeconds.FindOrAdd(One->Identity->Callsign) += Delta;
				}
				for (int32 Other = Index + 1; Other < Aircraft.Num(); ++Other)
				{
					Overlaps += UTaxiNetworkSubsystem::Overlap(One, Aircraft[Other]) ? 1 : 0;
				}
			}
			return bAllArrived;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCHeadOnTest, "ATCSim.Aircraft.HeadOnOneTaxiway", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Two aircraft head for the same 1 km taxiway from opposite ends at the same time; a third follows the first. Nobody
 * leaves the line, nobody passes through another: one direction waits before the shared taxiway until it is empty.
 */
bool FATCHeadOnTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimHeadOnWorld"));
	ATaxiRoute* East = ATCTest::MakeTaxiway(World, { FVector(-50000, 40000, 0), FVector(-20000, 10000, 0), FVector(0, 0, 0), FVector(100000, 0, 0),
		FVector(120000, 10000, 0), FVector(150000, 40000, 0) });
	ATaxiRoute* West = ATCTest::MakeTaxiway(World, { FVector(150000, -40000, 0), FVector(120000, -10000, 0), FVector(100000, 0, 0), FVector(0, 0, 0),
		FVector(-20000, -10000, 0), FVector(-50000, -40000, 0) });
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* First = ATCTest::StartOnRoute(World, Type, TEXT("EAST1"), East, 15000.f);
	// Ends 150 m before the first one, which parks at the very end of the route
	AATCAircraft* Second = ATCTest::StartOnRoute(World, Type, TEXT("EAST2"), East, 0.f, East->GetLength() - 15000.f);
	AATCAircraft* Oncoming = ATCTest::StartOnRoute(World, Type, TEXT("WEST1"), West, 15000.f);
	const TArray<AATCAircraft*> All = { First, Second, Oncoming };

	// On the shared taxiway: between its two ends, on its line
	auto OnShared = [](const AATCAircraft* Aircraft)
	{
		const FVector Location = Aircraft->GetActorLocation();
		return Location.X > 0.f && Location.X < 100000.f && FMath::Abs(Location.Y) < 1500.f;
	};
	ATCTest::FWatch Watch;
	bool bHeadOn = false;
	while (Watch.Seconds < 900.f && !Watch.Step(World, All))
	{
		bHeadOn |= (OnShared(First) || OnShared(Second)) && OnShared(Oncoming);
	}

	TestEqual(TEXT("no overlap, ever"), Watch.Overlaps, 0);
	TestFalse(TEXT("never both directions on the shared taxiway at once"), bHeadOn);
	TestTrue(TEXT("all three arrived"), Watch.bAllArrived);
	TestTrue(TEXT("main gear on the line (within 1 cm)"), Watch.MaxOffLineCm < 1.f);
	TestTrue(TEXT("somebody had to wait"), Watch.StoodSeconds.FindRef(TEXT("EAST1")) + Watch.StoodSeconds.FindRef(TEXT("WEST1")) > 10.f);
	AddInfo(FString::Printf(TEXT("Done after %.0f s; stood still: EAST1 %.0f s, EAST2 %.0f s, WEST1 %.0f s; off the line at most %.2f cm"), Watch.Seconds,
		Watch.StoodSeconds.FindRef(TEXT("EAST1")), Watch.StoodSeconds.FindRef(TEXT("EAST2")), Watch.StoodSeconds.FindRef(TEXT("WEST1")), Watch.MaxOffLineCm));
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCCrossingTest, "ATCSim.Aircraft.CrossingQueue", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Two taxiways cross at right angles. Two aircraft get there at the same time, a third queues behind the first. One
 * at a time in the crossing, nobody waits inside it, no overlap; the order is logged.
 */
bool FATCCrossingTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimCrossingWorld"));
	ATaxiRoute* North = ATCTest::MakeTaxiway(World, { FVector(0, 60000, 0), FVector(0, -60000, 0) });
	ATaxiRoute* East = ATCTest::MakeTaxiway(World, { FVector(-60000, 0, 0), FVector(60000, 0, 0) });
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* First = ATCTest::StartOnRoute(World, Type, TEXT("NORTH1"), North, 15000.f);
	AATCAircraft* Behind = ATCTest::StartOnRoute(World, Type, TEXT("NORTH2"), North, 0.f, North->GetLength() - 15000.f);
	AATCAircraft* Crossing = ATCTest::StartOnRoute(World, Type, TEXT("EAST1"), East, 15000.f);
	const TArray<AATCAircraft*> All = { First, Behind, Crossing };

	// In the crossing: main gear within 25 m of where the lines cross; the time each one is through it
	auto InCrossing = [](const AATCAircraft* Aircraft) { return Aircraft->GetActorLocation().Size2D() < 2500.f; };
	TMap<FName, float> Through;
	ATCTest::FWatch Watch;
	bool bTwoInside = false;
	bool bStoodInside = false;
	while (Watch.Seconds < 900.f && !Watch.Step(World, All))
	{
		int32 Inside = 0;
		for (const AATCAircraft* Aircraft : All)
		{
			Inside += InCrossing(Aircraft) ? 1 : 0;
			bStoodInside |= InCrossing(Aircraft) && Aircraft->Movement->Speed < 50.f && Aircraft->TaxiController->GetState() != ETaxiState::Arrived;
			const FVector Location = Aircraft->GetActorLocation();
			if (!Through.Contains(Aircraft->Identity->Callsign) && (Aircraft == Crossing ? Location.X > 0.f : Location.Y < 0.f))
			{
				Through.Add(Aircraft->Identity->Callsign, Watch.Seconds);
			}
		}
		bTwoInside |= Inside > 1;
	}

	TestEqual(TEXT("no overlap, ever"), Watch.Overlaps, 0);
	TestFalse(TEXT("one aircraft at a time in the crossing"), bTwoInside);
	TestFalse(TEXT("nobody stood still in the crossing"), bStoodInside);
	TestTrue(TEXT("all three arrived"), Watch.bAllArrived);
	TestTrue(TEXT("main gear on the line (within 1 cm)"), Watch.MaxOffLineCm < 1.f);
	Through.ValueSort([](float A, float B) { return A < B; });
	TArray<FName> Order;
	Through.GenerateKeyArray(Order);
	AddInfo(FString::Printf(TEXT("Crossing order: %s, done after %.0f s"), *FString::JoinBy(Order, TEXT(", "), [](const FName& Name) { return Name.ToString(); }),
		Watch.Seconds));
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCMergeTest, "ATCSim.Aircraft.MergeSpacing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A taxiway joins a straight one at 45 and at 90 degrees; two aircraft get to where they meet at about the same time, in
 * five timings. The one that goes second slows down in time and follows at the taxi separation: nobody brakes harder
 * than 1.5 m/s2 (measured like ATC.GroundCheck) and on the straight line the follower stays the separation behind
 * (21-12-2026: the one on the line saw the other only when that had turned to within 60 degrees of its way, inside the
 * separation, and braked at up to 2.9 m/s2).
 */
bool FATCMergeTest::RunTest(const FString& Parameters)
{
	const float Separation = GetDefault<UATCSimSettings>()->TaxiSeparationM * 100.f;
	for (int32 Run = 0; Run < 10; ++Run)
	{
		const float JoinerAheadCm = (Run % 5 - 2) * 10000.f;
		const bool bSquare = Run >= 5;
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimMergeWorld"));
		ATaxiRoute* Straight = ATCTest::MakeTaxiway(World, { FVector(-100000, 0, 0), FVector(0, 0, 0), FVector(150000, 0, 0) });
		ATaxiRoute* Joining = ATCTest::MakeTaxiway(World, { bSquare ? FVector(0, -100000, 0) : FVector(-70711, -70711, 0), FVector(0, 0, 0), FVector(150000, 0, 0) });
		UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
		AATCAircraft* OnLine = ATCTest::StartOnRoute(World, Type, TEXT("LINE1"), Straight, 10000.f);
		AATCAircraft* Joiner = ATCTest::StartOnRoute(World, Type, TEXT("JOIN1"), Joining, 10000.f + JoinerAheadCm);
		const TArray<AATCAircraft*> All = { OnLine, Joiner };

		ATCTest::FWatch Watch;
		TMap<FName, float> Hardest, Before;
		float Sampled = 0.f;
		float MinGap = BIG_NUMBER;
		FName First;
		while (Watch.Seconds < 600.f && !Watch.Step(World, All))
		{
			Sampled += 1.f / 30.f;
			if (Sampled >= 0.25f)
			{
				for (const AATCAircraft* Aircraft : All)
				{
					const FName Callsign = Aircraft->Identity->Callsign;
					if (const float* Speed = Before.Find(Callsign))
					{
						Hardest.FindOrAdd(Callsign) = FMath::Max(Hardest.FindRef(Callsign), (*Speed - Aircraft->Movement->Speed) / Sampled);
					}
					Before.Add(Callsign, Aircraft->Movement->Speed);
				}
				Sampled = 0.f;
			}
			// Both on the straight line after the merge: the follower's nose to the leader's tail, while the follower rolls (one
			// that waited at the junction may have the other turn in front of it closer than that, and waits)
			const bool bLined = FMath::Abs(OnLine->GetActorLocation().Y) < 300.f && FMath::Abs(Joiner->GetActorLocation().Y) < 300.f
				&& Joiner->GetActorLocation().X > 0.f;
			if (bLined)
			{
				const bool bJoinerLeads = Joiner->GetActorLocation().X > OnLine->GetActorLocation().X;
				const AATCAircraft* Leader = bJoinerLeads ? Joiner : OnLine;
				const AATCAircraft* Follower = bJoinerLeads ? OnLine : Joiner;
				First = First.IsNone() ? Leader->Identity->Callsign : First;
				FVector LeaderTail, LeaderNose, FollowerTail, FollowerNose;
				float HalfSpan = 0.f;
				Leader->GetFootprint(LeaderTail, LeaderNose, HalfSpan);
				Follower->GetFootprint(FollowerTail, FollowerNose, HalfSpan);
				if (Follower->Movement->Speed > 50.f)
				{
					MinGap = FMath::Min(MinGap, LeaderTail.X - FollowerNose.X);
				}
			}
			if (OnLine->GetActorLocation().X > 60000.f && Joiner->GetActorLocation().X > 60000.f)
			{
				break;
			}
		}

		const FString Timing = FString::Printf(TEXT("%s, joiner %+.0f m"), bSquare ? TEXT("90 deg") : TEXT("45 deg"), JoinerAheadCm / 100.f);
		TestEqual(*(Timing + TEXT(": no overlap")), Watch.Overlaps, 0);
		TestTrue(*(Timing + TEXT(": both through the merge")), OnLine->GetActorLocation().X > 60000.f && Joiner->GetActorLocation().X > 60000.f);
		TestTrue(*FString::Printf(TEXT("%s: nobody brakes harder than 1.5 m/s2 (%.2f, %.2f)"), *Timing, Hardest.FindRef(TEXT("LINE1")) / 100.f,
			Hardest.FindRef(TEXT("JOIN1")) / 100.f), FMath::Max(Hardest.FindRef(TEXT("LINE1")), Hardest.FindRef(TEXT("JOIN1"))) <= 150.f);
		TestTrue(*FString::Printf(TEXT("%s: the follower rolls only the separation behind (%.1f m)"), *Timing, MinGap / 100.f), MinGap > Separation - 500.f);
		AddInfo(FString::Printf(TEXT("%s: %s first; hardest braking LINE1 %.2f, JOIN1 %.2f m/s2; closest rolling %.1f m; through after %.0f s"), *Timing, *First.ToString(),
			Hardest.FindRef(TEXT("LINE1")) / 100.f, Hardest.FindRef(TEXT("JOIN1")) / 100.f, MinGap / 100.f, Watch.Seconds));
		ATCTest::DestroyPlayWorld(World);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCParallelLanesTest, "ATCSim.Aircraft.ParallelLanes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Two parallel taxiways, 160 m apart, between the same two points. With nobody about each direction takes its
 * right-hand lane; an aircraft that would meet traffic head-on on its right-hand lane takes the other one. In both
 * cases the two pass each other without stopping.
 */
bool FATCParallelLanesTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimLanesWorld"));
	// +Y is right of the eastbound direction, -Y right of the westbound one
	const TArray<FVector> South = { FVector(0, 0, 0), FVector(30000, 8000, 0), FVector(170000, 8000, 0), FVector(200000, 0, 0) };
	const TArray<FVector> North = { FVector(0, 0, 0), FVector(30000, -8000, 0), FVector(170000, -8000, 0), FVector(200000, 0, 0) };
	auto Reversed = [](TArray<FVector> Points) { Algo::Reverse(Points); return Points; };
	ATaxiRoute* EastSouth = ATCTest::MakeTaxiway(World, South);
	ATaxiRoute* EastNorth = ATCTest::MakeTaxiway(World, North);
	ATaxiRoute* EastNorthOnly = ATCTest::MakeTaxiway(World, North);
	ATaxiRoute* WestNorth = ATCTest::MakeTaxiway(World, Reversed(North));
	ATaxiRoute* WestSouth = ATCTest::MakeTaxiway(World, Reversed(South));
	EastNorth->Alternatives = { EastSouth };
	WestSouth->Alternatives = { WestNorth };
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();

	// Nobody about: both take their right-hand lane, whatever they were sent on
	AATCAircraft* East = ATCTest::StartOnRoute(World, Type, TEXT("EAST1"), EastNorth, 0.f);
	AATCAircraft* West = ATCTest::StartOnRoute(World, Type, TEXT("WEST1"), WestSouth, 0.f);
	TestTrue(TEXT("eastbound keeps right (south lane)"), East->TaxiController->Route == EastSouth);
	TestTrue(TEXT("westbound keeps right (north lane)"), West->TaxiController->Route == WestNorth);
	ATCTest::FWatch First;
	while (First.Seconds < 600.f && !First.Step(World, { East, West }))
	{
	}
	TestTrue(TEXT("keeping right: both arrived"), First.bAllArrived);
	TestEqual(TEXT("keeping right: no overlap"), First.Overlaps, 0);
	TestTrue(TEXT("keeping right: nobody stopped"), First.StoodSeconds.FindRef(TEXT("EAST1")) < 2.f && First.StoodSeconds.FindRef(TEXT("WEST1")) < 2.f);
	East->Destroy();
	West->Destroy();

	// Traffic on the north lane coming east: the westbound one leaves its right-hand lane to it
	AATCAircraft* Coming = ATCTest::StartOnRoute(World, Type, TEXT("EAST2"), EastNorthOnly, 0.f);
	ATCTest::FWatch Second;
	for (int32 Frame = 0; Frame < 10; ++Frame)
	{
		Second.Step(World, { Coming });
	}
	AATCAircraft* Other = ATCTest::StartOnRoute(World, Type, TEXT("WEST2"), WestSouth, 0.f);
	TestTrue(TEXT("opposing traffic beats keeping right: westbound takes the south lane"), Other->TaxiController->Route == WestSouth);
	while (Second.Seconds < 600.f && !Second.Step(World, { Coming, Other }))
	{
	}
	TestTrue(TEXT("opposing traffic: both arrived"), Second.bAllArrived);
	TestEqual(TEXT("opposing traffic: no overlap"), Second.Overlaps, 0);
	TestTrue(TEXT("opposing traffic: nobody stopped"), Second.StoodSeconds.FindRef(TEXT("EAST2")) < 2.f && Second.StoodSeconds.FindRef(TEXT("WEST2")) < 2.f);
	TestTrue(TEXT("main gear on the line (within 1 cm)"), First.MaxOffLineCm < 1.f && Second.MaxOffLineCm < 1.f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRouteLegsTest, "ATCSim.Aircraft.RouteFromLegs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Two taxiway pieces meeting at a corner as one route: one smooth line along both, the stop of the second piece comes along. */
bool FATCRouteLegsTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimLegsWorld"));
	ATaxiRoute* First = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(50000, 0, 0) });
	ATaxiRoute* Second = ATCTest::MakeRoute(World, { FVector(50000, 0, 0), FVector(50000, 50000, 0) });
	FTaxiStop Stop;
	Stop.Name = TEXT("HOLD");
	Stop.Distance = 30000.f;
	Stop.HoldTime = 1.f;
	Second->Stops = { Stop };
	Second->Rebuild();

	ATaxiRoute* Joined = ATaxiRoute::JoinRoutes(World, { First, Second });
	if (!TestNotNull(TEXT("joined route"), Joined))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	const float Length = Joined->GetLength();
	auto Off = [Joined](const FVector& Point) { return FVector::Dist(Point, Joined->Spline->FindLocationClosestToWorldLocation(Point, ESplineCoordinateSpace::World)); };
	TestTrue(TEXT("length: both pieces, minus the rounded corner"), Length > 95000.f && Length < 100000.f);
	TestTrue(TEXT("on the first piece away from the corner"), Off(FVector(20000, 0, 0)) < 10.f);
	TestTrue(TEXT("on the second piece away from the corner"), Off(FVector(50000, 30000, 0)) < 10.f);
	TestTrue(TEXT("turn rounded: does not go through the corner point"), Off(FVector(50000, 0, 0)) > 300.f);
	const float StopAt = Joined->FindNamedDistance(TEXT("HOLD"));
	TestTrue(TEXT("stop of the second piece at its place"), FMath::Abs(StopAt - (Length - 20000.f)) < 200.f);

	// An aircraft over both pieces: through the corner, stops at HOLD for a second, ends at the end of the second piece
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
	Aircraft->Identity->Callsign = TEXT("LEGS1");
	Aircraft->SetAircraftType(Type);
	Aircraft->PlaceOnRoute(First, 0.f);
	TestTrue(TEXT("taxi via the two pieces"), Aircraft->TaxiController->StartTaxiVia({ First, Second }));
	ATCTest::FWatch Watch;
	bool bStopped = false;
	while (Watch.Seconds < 600.f && !Watch.Step(World, { Aircraft }))
	{
		bStopped |= Aircraft->TaxiController->GetState() == ETaxiState::Holding;
	}
	TestTrue(TEXT("arrived"), Watch.bAllArrived);
	TestTrue(TEXT("held at HOLD"), bStopped);
	TestTrue(TEXT("ends at the end of the second piece"), FVector::Dist(Aircraft->GetActorLocation(), FVector(50000, 50000, 0)) < 50.f);
	TestTrue(TEXT("main gear on the line (within 1 cm)"), Watch.MaxOffLineCm < 1.f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

namespace ATCTest
{
	/** A claim request for an aircraft of this type on a route. */
	FTaxiClaimRequest ClaimFor(const UAircraftTypeData* Type, ATaxiRoute* Route, float RearCm, float FrontCm)
	{
		FTaxiClaimRequest Request;
		Request.Route = Route;
		Request.RearCm = RearCm;
		Request.FrontCm = FrontCm;
		Request.HalfSpanCm = Type->GetHalfSpanCm();
		Request.LengthCm = Type->GetLengthCm();
		Request.NoseOffsetCm = Type->GetNoseOffsetCm();
		return Request;
	}

	/** An aircraft standing on a route, not taxiing: the test asks the network for its reservations itself. */
	AATCAircraft* StandOnRoute(UWorld* World, UAircraftTypeData* Type, const TCHAR* Callsign, ATaxiRoute* Route, float DistanceCm)
	{
		AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
		Aircraft->Identity->Callsign = Callsign;
		Aircraft->SetAircraftType(Type);
		Aircraft->PlaceOnRoute(Route, DistanceCm);
		Aircraft->Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, DistanceCm);
		return Aircraft;
	}

	/** Game time passes; frames of 0.25 s (the world takes at most 0.4 s per frame). */
	void Advance(UWorld* World, float Seconds)
	{
		for (float Done = 0.f; Done < Seconds; Done += 0.25f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.25f);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCLandingPriorityTest, "ATCSim.Aircraft.LandingPriority", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A departure queues for a taxiway while an aircraft on it comes the other way. When that one has gone, a landing asks
 * for the same taxiway in that other direction. On the ground whoever waits longest goes first; a landing counts as
 * having waited LandingHeadStartSeconds already, so it goes first, unless the departure has waited longer than that.
 * An aircraft still at its gate never holds a landing up.
 */
bool FATCLandingPriorityTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimPriorityWorld"));
	// The same 1 km taxiway both ways, like in HeadOnOneTaxiway; it starts as far along both routes
	ATaxiRoute* East = ATCTest::MakeTaxiway(World, { FVector(-50000, 40000, 0), FVector(-20000, 10000, 0), FVector(0, 0, 0), FVector(100000, 0, 0),
		FVector(120000, 10000, 0), FVector(150000, 40000, 0) });
	ATaxiRoute* West = ATCTest::MakeTaxiway(World, { FVector(150000, -40000, 0), FVector(120000, -10000, 0), FVector(100000, 0, 0), FVector(0, 0, 0),
		FVector(-20000, -10000, 0), FVector(-50000, -40000, 0) });
	const float SharedStart = (East->GetLength() - 100000.f) / 2.f;
	UTaxiNetworkSubsystem* Network = World->GetSubsystem<UTaxiNetworkSubsystem>();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* Taxiing = ATCTest::StandOnRoute(World, Type, TEXT("EAST1"), East, SharedStart + 50000.f);
	AATCAircraft* Departure = ATCTest::StandOnRoute(World, Type, TEXT("WEST1"), West, SharedStart - 10000.f);
	AATCAircraft* Landing = ATCTest::StandOnRoute(World, Type, TEXT("LAND1"), East, SharedStart + 5000.f);

	AActor* Blocker = nullptr;
	// WEST1 is out on the taxiways already: it holds a place on its own leg, far enough back (closer in the two legs
	// run side by side and already count as the shared two-way stretch)
	Network->ClaimBody(Departure, ATCTest::ClaimFor(Type, West, SharedStart - 55000.f, SharedStart - 50000.f));
	TestTrue(TEXT("EAST1 is on the shared taxiway"), Network->ClaimStretch(Taxiing, ATCTest::ClaimFor(Type, East, SharedStart + 45000.f, SharedStart + 55000.f), Blocker));
	const FTaxiClaimRequest Ahead = ATCTest::ClaimFor(Type, West, SharedStart - 5000.f, SharedStart + 5000.f);
	TestFalse(TEXT("WEST1 cannot take it the other way"), Network->ReserveTwoWay(Departure, Ahead, Blocker));
	TestTrue(TEXT("WEST1 waits for EAST1"), Blocker == Taxiing);
	ATCTest::Advance(World, 5.f);
	Network->ReleaseClaim(Taxiing);

	// The landing's exit lies on the shared taxiway, the way EAST1 went
	FTaxiClaimRequest Exit = ATCTest::ClaimFor(Type, East, SharedStart + 5000.f, SharedStart + 15000.f);
	TestFalse(TEXT("on the ground WEST1 would go first: it waited longer"), Network->ClaimStretch(Landing, Exit, Blocker, true));
	TestTrue(TEXT("held up by WEST1's place in the queue"), Blocker == Departure);
	Exit.bPriority = true;
	TestTrue(TEXT("a landing goes before everybody on the ground"), Network->ClaimStretch(Landing, Exit, Blocker));
	TestFalse(TEXT("WEST1 waits again"), Network->ReserveTwoWay(Departure, Ahead, Blocker));
	TestTrue(TEXT("now for the landing"), Blocker == Landing);

	// The landing is through and EAST1 is back on the shared taxiway: WEST1 keeps waiting, now longer than a landing's
	// head start. Then the next landing waits for WEST1
	Network->ReleaseClaim(Landing);
	Network->ClaimBody(Taxiing, ATCTest::ClaimFor(Type, East, SharedStart + 45000.f, SharedStart + 55000.f));
	TestFalse(TEXT("WEST1 keeps waiting"), Network->ReserveTwoWay(Departure, Ahead, Blocker));
	ATCTest::Advance(World, GetDefault<UATCSimSettings>()->LandingHeadStartSeconds);
	TestFalse(TEXT("WEST1, waiting longer than the head start, goes before the next landing"), Network->ClaimStretch(Landing, Exit, Blocker, true));
	TestTrue(TEXT("held up by WEST1"), Blocker == Departure);

	// At its gate an aircraft holds no taxiway and can wait there: however long it has waited, a landing goes first
	// (a pushback that waited at its gate sent landings around in the live runs)
	Network->ReleaseClaim(Departure);
	AATCAircraft* AtGate = ATCTest::StandOnRoute(World, Type, TEXT("GATE1"), West, SharedStart - 10000.f);
	TestFalse(TEXT("GATE1 waits for EAST1"), Network->ReserveTwoWay(AtGate, Ahead, Blocker));
	ATCTest::Advance(World, GetDefault<UATCSimSettings>()->LandingHeadStartSeconds + 10.f);
	TestTrue(TEXT("a landing does not wait for GATE1, still at its gate"), Network->ClaimStretch(Landing, Exit, Blocker, true));
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCDeadlockTest, "ATCSim.Aircraft.DeadlockBreaker", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A circle across the two layers: NORTH1 has reserved the crossing ahead, but stands still for EAST1, which is closer to
 * it (the give-way rule of the traffic layer), while EAST1 waits for that reservation. After a minute the deadlock
 * check sees the circle; NORTH1, which holds the crossing ahead of its nose, lets go of it and EAST1 gets the crossing.
 */
bool FATCDeadlockTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimDeadlockWorld"));
	ATaxiRoute* North = ATCTest::MakeTaxiway(World, { FVector(0, 60000, 0), FVector(0, -60000, 0) });
	ATaxiRoute* East = ATCTest::MakeTaxiway(World, { FVector(-60000, 0, 0), FVector(60000, 0, 0) });
	UTaxiNetworkSubsystem* Network = World->GetSubsystem<UTaxiNetworkSubsystem>();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	// Both cross at 600 m along their route. NORTH1 300 m before it; EAST1 with its nose just before it, so it holds
	// nothing ahead of its nose: only NORTH1 can free something
	const float Nose = Type->GetNoseOffsetCm();
	AATCAircraft* NorthOne = ATCTest::StandOnRoute(World, Type, TEXT("NORTH1"), North, 30000.f);
	AATCAircraft* EastOne = ATCTest::StandOnRoute(World, Type, TEXT("EAST1"), East, 54600.f - Nose);
	auto Ask = [&](AATCAircraft* Aircraft, ATaxiRoute* Route, const AActor* HeldBy)
	{
		const float Front = Aircraft->Movement->Distance + Nose;
		FTaxiClaimRequest Request = ATCTest::ClaimFor(Type, Route, Front - Type->GetLengthCm(), Front);
		Request.WantedCm = 80000.f;   // through the crossing
		Request.HeldBy = HeldBy;
		AActor* Blocker = nullptr;
		Network->UpdateClaim(Aircraft, Request, Blocker);
		return Blocker;
	};
	TestNull(TEXT("NORTH1 reserves through the crossing"), Ask(NorthOne, North, nullptr));
	TestTrue(TEXT("EAST1 waits for that reservation"), Ask(EastOne, East, nullptr) == NorthOne);
	Ask(NorthOne, North, EastOne);

	ATCTest::Advance(World, 40.f);
	TestEqual(TEXT("no deadlock yet after 40 s"), Network->GetDeadlockCount(), 0);
	ATCTest::Advance(World, 25.f);
	TestEqual(TEXT("one deadlock after a minute"), Network->GetDeadlockCount(), 1);
	ATaxiRoute* Route = nullptr;
	float From = 0.f;
	float To = 0.f;
	TestTrue(TEXT("NORTH1 keeps the place it stands on"), Network->GetClaim(NorthOne, Route, From, To));
	TestTrue(TEXT("NORTH1 let go of the crossing"), To < 55000.f);
	TestNull(TEXT("EAST1 now gets the crossing"), Ask(EastOne, East, nullptr));
	TestTrue(TEXT("EAST1 reserved through it"), Network->GetClaim(EastOne, Route, From, To) && To > 65000.f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCMonitorButtonsTest, "ATCSim.Camera.MonitorButtons", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The touch buttons on a tower screen: a ray at "CAM>" hits that button (the picture and the back of the screen are no
 * button), pressing it shows the next camera on that screen and operates it, after the last camera comes the first,
 * "<CAM" goes back and "PRE>" sends the screen's camera to its next preset.
 */
bool FATCMonitorButtonsTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimButtonsWorld"));
	auto MakeCamera = [World](const TCHAR* Id, float FirstPanDeg)
	{
		FCameraPreset Near;
		Near.PanDeg = FirstPanDeg;
		FCameraPreset Far;
		Far.PanDeg = FirstPanDeg + 90.f;
		AGMICamera* Camera = World->SpawnActorDeferred<AGMICamera>(AGMICamera::StaticClass(), FTransform::Identity);
		Camera->CameraId = Id;
		Camera->PTZ->Presets = { Near, Far };
		Camera->FinishSpawning(FTransform::Identity);
		return Camera;
	};
	AGMICamera* First = MakeCamera(TEXT("GMI-A"), 0.f);
	AGMICamera* Second = MakeCamera(TEXT("GMI-B"), 10.f);

	// A screen of the tower model, 40 x 30 cm, facing +X
	AMonitorDisplay* Monitor = World->SpawnActorDeferred<AMonitorDisplay>(AMonitorDisplay::StaticClass(), FTransform::Identity);
	Monitor->WidthCm = 40.f;
	Monitor->HeightCm = 30.f;
	Monitor->SourceCamera = First;
	Monitor->FinishSpawning(FTransform::Identity);

	float Distance = 0.f;
	const FVector Button = Monitor->GetButtonLocation(1);
	TestEqual(TEXT("looking straight at CAM> from 70 cm"), Monitor->ButtonAt(Button + FVector(70.f, 0.f, 0.f), FVector(-1.f, 0.f, 0.f), Distance), 1);
	TestEqual(TEXT("70 cm away"), Distance, 70.f, 0.5f);
	TestEqual(TEXT("the picture is no button"), Monitor->ButtonAt(Monitor->GetPictureCenter() + FVector(70.f, 0.f, 0.f), FVector(-1.f, 0.f, 0.f), Distance), INDEX_NONE);
	TestEqual(TEXT("from behind the screen nothing"), Monitor->ButtonAt(Button - FVector(70.f, 0.f, 0.f), FVector(1.f, 0.f, 0.f), Distance), INDEX_NONE);

	Monitor->PressButton(1);
	TestTrue(TEXT("CAM> shows the next camera"), Monitor->SourceCamera == Second);
	TestTrue(TEXT("and operates it"), World->GetSubsystem<UGMICameraSubsystem>()->GetSelectedCamera() == Second);
	Monitor->PressButton(1);
	TestTrue(TEXT("after the last camera the first again"), Monitor->SourceCamera == First);
	Monitor->PressButton(0);
	TestTrue(TEXT("<CAM goes back"), Monitor->SourceCamera == Second);

	Monitor->PressButton(3);
	ATCTest::Advance(World, Second->PTZ->TransitionTime + 1.f);
	TestEqual(TEXT("PRE> turns the camera to its next preset"), Second->PTZ->PanDeg, 100.f, 0.5f);

	// Pointed at, the screen shows its big buttons along the top of the picture: four keys over the whole width
	UGMICameraSubsystem* Cameras = World->GetSubsystem<UGMICameraSubsystem>();
	const FVector2D Picture = Monitor->GetPictureSize();
	int32 Hit = INDEX_NONE;
	TestTrue(TEXT("a ray at the picture meets the screen"), Cameras->MonitorAt(Monitor->GetPictureCenter() + FVector(120.f, 0.f, 0.f), FVector(-1.f, 0.f, 0.f), Distance, Hit) == Monitor);
	TestEqual(TEXT("120 cm away"), Distance, 120.f, 1.f);
	TestTrue(TEXT("a ray past the screen meets nothing"), Cameras->MonitorAt(Monitor->GetPictureCenter() + FVector(120.f, 60.f, 0.f), FVector(-1.f, 0.f, 0.f), Distance, Hit) == nullptr);
	Monitor->SetFocused(true);
	const FVector Big = Monitor->GetButtonLocation(1);
	TestTrue(TEXT("big buttons lie in the top of the picture"), Big.Z > Monitor->GetPictureCenter().Z + Picture.Y * 0.25f);
	TestEqual(TEXT("a hand pointing 3 cm beside the middle of CAM> still hits it"), Monitor->ButtonAt(Big + FVector(100.f, 3.f, 1.f), FVector(-1.f, 0.f, 0.f), Distance), 1);
	TestEqual(TEXT("the leftmost key is <CAM"), Monitor->ButtonAt(Monitor->GetButtonLocation(0) + FVector(100.f, 0.f, 0.f), FVector(-1.f, 0.f, 0.f), Distance), 0);
	Monitor->SetFocused(false);
	TestTrue(TEXT("not pointed at: small in the label strip again"), Monitor->GetButtonLocation(1).Z < Monitor->GetPictureCenter().Z - Picture.Y * 0.5f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCStripPanelTest, "ATCSim.Aircraft.StripPanel", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The strip panel on the tower desk (user 30-11-2026): every aircraft that taxis gets a strip. A fingertip on its STOP
 * button stops it at once and it stands, also when a clearance comes; GO lets it taxi on; ALL STOP stops them all and
 * then lets them all go. A finger 5 cm in front of a button does not press it yet.
 */
bool FATCStripPanelTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimStripWorld"));
	ATaxiRoute* Long = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(250000, 0, 0) });
	ATaxiRoute* Other = ATCTest::MakeTaxiway(World, { FVector(0, 30000, 0), FVector(250000, 30000, 0) });
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* One = ATCTest::StartOnRoute(World, Type, TEXT("KLM1"), Long, 0.f);
	AATCAircraft* Two = ATCTest::StartOnRoute(World, Type, TEXT("TRA2"), Other, 0.f);
	ATowerStripPanel* Panel = World->SpawnActor<ATowerStripPanel>(FVector(0.f, 0.f, 5000.f), FRotator::ZeroRotator);
	ATCTest::Advance(World, 20.f);
	Panel->RefreshStrips();
	int32 Strip = INDEX_NONE;
	bool bTwoShown = false;
	for (int32 Index = 0; Index < ATowerStripPanel::NumStrips; ++Index)
	{
		Strip = Panel->GetStripAircraft(Index) == One ? Index : Strip;
		bTwoShown |= Panel->GetStripAircraft(Index) == Two;
	}
	TestTrue(TEXT("both taxiing aircraft have a strip"), Strip != INDEX_NONE && bTwoShown);
	if (Strip == INDEX_NONE)
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	const FVector Button = Panel->GetButtonLocation(Strip);
	TestEqual(TEXT("a fingertip 5 cm in front of STOP: no press yet"), Panel->ButtonAtPoint(Button + FVector(5.f, 0.f, 0.f)), INDEX_NONE);
	TestEqual(TEXT("1 cm in front of it: that button"), Panel->ButtonAtPoint(Button + FVector(1.f, 0.f, 0.f)), Strip);
	TestEqual(TEXT("ALL STOP has its own button"), Panel->ButtonAtPoint(Panel->GetButtonLocation(ATowerStripPanel::AllButton)), int32(ATowerStripPanel::AllButton));

	TestTrue(TEXT("KLM1 taxis"), One->Movement->Speed > 300.f);
	const float PressedAt = One->Movement->Distance;
	TestTrue(TEXT("STOP pressed"), Panel->PressButton(Strip));
	TestTrue(TEXT("KLM1 is held"), One->IsTowerHeld());
	ATCTest::Advance(World, 15.f);
	TestTrue(TEXT("it stands within 15 s"), One->Movement->Speed < 1.f);
	const float StoodAt = One->Movement->Distance;
	AddInfo(FString::Printf(TEXT("Stopped %.0f m after the touch"), (StoodAt - PressedAt) / 100.f));
	TestTrue(TEXT("within 60 m"), StoodAt - PressedAt < 6000.f);
	One->TaxiController->ContinueTaxi();
	ATCTest::Advance(World, 20.f);
	TestEqual(TEXT("a clearance does not let it go"), One->Movement->Distance, StoodAt, 5.f);
	TestTrue(TEXT("still on its strip"), Panel->GetStripAircraft(Strip) == One);
	TestTrue(TEXT("TRA2 taxis on"), Two->Movement->Speed > 300.f);

	TestTrue(TEXT("GO pressed"), Panel->PressButton(Strip));
	ATCTest::Advance(World, 15.f);
	TestTrue(TEXT("GO: it taxis again"), !One->IsTowerHeld() && One->Movement->Distance > StoodAt + 2000.f);

	TestTrue(TEXT("ALL STOP pressed"), Panel->PressButton(ATowerStripPanel::AllButton));
	TestTrue(TEXT("ALL STOP holds both"), One->IsTowerHeld() && Two->IsTowerHeld());
	ATCTest::Advance(World, 15.f);
	TestTrue(TEXT("both stand"), One->Movement->Speed < 1.f && Two->Movement->Speed < 1.f);
	TestTrue(TEXT("ALL GO pressed"), Panel->PressButton(ATowerStripPanel::AllButton));
	TestTrue(TEXT("ALL GO lets both go"), !One->IsTowerHeld() && !Two->IsTowerHeld());
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCClearancesTest, "ATCSim.Aircraft.Clearances", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The trainee gives the clearances (user 30-11-2026: buttons on the strips, AUTO off). A departure waits at the holding
 * point for LINE UP, lines up and waits on the runway until TAKE OFF. A landing without LAND goes around at 1 km to
 * touchdown; with AUTO the colleague clears it at 4 km and it lands.
 */
bool FATCClearancesTest::RunTest(const FString& Parameters)
{
	auto MakeDirector = [](UWorld* World, bool bAuto)
	{
		ATrafficDirector* Director = World->SpawnActorDeferred<ATrafficDirector>(ATrafficDirector::StaticClass(), FTransform::Identity);
		Director->bStartOnBeginPlay = false;
		Director->bAutoClearances = bAuto;
		Director->FinishSpawning(FTransform::Identity);
		return Director;
	};
	{
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimClearanceWorld"));
		ATrafficDirector* Director = MakeDirector(World, false);
		ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(50000, 0, 0) });
		FTaxiStop Hold;
		Hold.Name = TEXT("Holding point 27");
		Hold.Distance = 20000.f;
		Hold.bRequiresClearance = true;
		Route->Stops.Add(Hold);
		Route->Rebuild();
		AATCAircraft* One = ATCTest::StartOnRoute(World, ATCTest::MakeNarrowBody(), TEXT("KLM1"), Route, 0.f);
		One->Identity->bRemoveAtRouteEnd = true;
		One->Identity->RemoveDelaySeconds = 5.f;
		One->Identity->bWaitForTakeoffClearance = true;
		ATCTest::Advance(World, 60.f);
		TestTrue(TEXT("waits at the holding point for LINE UP"), ATrafficDirector::PendingClearance(One) == EATCClearance::LineUp);
		TestEqual(TEXT("the button says LINE UP"), ATrafficDirector::ClearanceLabel(ATrafficDirector::PendingClearance(One)), FString(TEXT("LINE UP")));
		TestTrue(TEXT("LINE UP given"), Director->GiveClearance(One));
		ATCTest::Advance(World, 60.f);
		TestTrue(TEXT("lined up and waiting"), One->IsLinedUpWaiting());
		TestTrue(TEXT("now it waits for TAKE OFF"), ATrafficDirector::PendingClearance(One) == EATCClearance::Takeoff);
		ATCTest::Advance(World, 30.f);
		TestFalse(TEXT("no takeoff without TAKE OFF"), One->IsTakingOff());
		TestTrue(TEXT("TAKE OFF given"), Director->GiveClearance(One));
		ATCTest::Advance(World, 10.f);
		TestTrue(TEXT("it takes off"), One->IsTakingOff());
		TestFalse(TEXT("nothing more to clear"), Director->GiveClearance(One));
		ATCTest::DestroyPlayWorld(World);
	}
	for (const bool bAuto : { false, true })
	{
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimClearanceWorld"));
		ATrafficDirector* Director = MakeDirector(World, bAuto);
		ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(30000, 0, 0), FVector(42000, 12000, 0), FVector(42000, 60000, 0) });
		Route->SmoothEnds();
		Route->RunwayBeforeStartCm = 200000.f;
		Route->TouchdownFromEndCm = 40000.f;
		AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
		Aircraft->AircraftType = ATCTest::MakeNarrowBody();
		Aircraft->Identity->Callsign = bAuto ? TEXT("KLM3") : TEXT("KLM2");
		Aircraft->FinishSpawning(FTransform::Identity);
		TWeakObjectPtr<AATCAircraft> Weak = Aircraft;
		Aircraft->StartLanding(Route, 0.f, -1.f, 30.f);
		TestTrue(TEXT("on final it waits for LAND"), ATrafficDirector::PendingClearance(Aircraft) == EATCClearance::Land);
		bool bWentAround = false, bLanded = false, bClearedFar = false;
		float SinceCheck = 0.f;
		for (float Time = 0.f; Time < 300.f && Weak.IsValid() && !bWentAround && !bLanded; Time += 1.f / 30.f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 1.f / 30.f);
			SinceCheck += 1.f / 30.f;
			if (SinceCheck >= 0.5f && Weak.IsValid())
			{
				SinceCheck = 0.f;
				Director->UpdateClearances();
				bClearedFar |= Aircraft->IsClearedToLand() && Aircraft->GetLandingToGoM() > 3000.f;
			}
			bWentAround = Weak.IsValid() && Aircraft->IsGoingAround();
			bLanded = Weak.IsValid() && Aircraft->IsOnRunway();
		}
		if (bAuto)
		{
			TestTrue(TEXT("AUTO: cleared to land before 3 km"), bClearedFar);
			TestTrue(TEXT("AUTO: it lands"), bLanded);
		}
		else
		{
			TestTrue(TEXT("without LAND it goes around"), bWentAround);
			TestFalse(TEXT("and does not land"), bLanded);
		}
		ATCTest::DestroyPlayWorld(World);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCCargoGateTest, "ATCSim.Aircraft.CargoGates", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Two wide-body stands far apart, the first on the cargo platform: freighters only stand there, passenger aircraft only on the other. */
bool FATCCargoGateTest::RunTest(const FString& Parameters)
{
	UAircraftTypeData* Freighter = NewObject<UAircraftTypeData>();
	Freighter->ICAOType = TEXT("B744");
	UAircraftTypeData* Passenger = NewObject<UAircraftTypeData>();
	Passenger->ICAOType = TEXT("B789");
	UTrafficMixData* Mix = NewObject<UTrafficMixData>();
	Mix->AircraftClass = AATCAircraft::StaticClass();
	for (UAircraftTypeData* Type : { Freighter, Passenger })
	{
		Type->AerodromeCode = EAerodromeCode::E;
		FTrafficMixEntry& Entry = Mix->Entries.AddDefaulted_GetRef();
		Entry.Type = Type;
		Entry.Airlines = { TEXT("KLM") };
	}
	TestTrue(TEXT("the 747-400F is a freighter"), Freighter->IsFreighter());
	TestFalse(TEXT("the 787-9 is not"), Passenger->IsFreighter());

	// Once with almost only freighters in the mix, once with almost none: the stand decides, not the mix
	for (const float FreighterWeight : { 1000.f, 0.001f })
	{
		Mix->Entries[0].Weight = FreighterWeight;
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimCargoWorld"));
		ATaxiRoute* Taxi = ATCTest::MakeRoute(World, { FVector(-6000, 0, 0), FVector(-6000, 50000, 0) });
		Taxi->RouteTag = FGameplayTag::RequestGameplayTag(TEXT("Route.Showcase.S1.Runway"));
		ATrafficDirector* Director = World->SpawnActor<ATrafficDirector>();
		Director->TrafficMix = Mix;
		Director->CargoStands = { TEXT("Stand.Showcase.S1") };
		Director->InitialOccupancy = 1.f;
		Director->bDeparturesAtStart = false;
		Director->ArrivalsPerHour = 0.f;
		TArray<AStand*> Stands;
		for (const TCHAR* StandTag : { TEXT("Stand.Showcase.S1"), TEXT("Stand.Showcase.S2") })
		{
			AStand* Stand = World->SpawnActor<AStand>(FVector(0.0, Stands.Num() * 20000.0, 0.0), FRotator::ZeroRotator);
			Stand->StandTag = FGameplayTag::RequestGameplayTag(StandTag);
			Stands.Add(Stand);
			FTrafficGate& Gate = Director->Gates.AddDefaulted_GetRef();
			Gate.Stand = Stand->StandTag;
			Gate.DepartureRoute = Taxi->RouteTag;
			Gate.bWideBody = true;
		}
		Director->StartTraffic();
		const AATCAircraft* AtCargo = Cast<AATCAircraft>(Stands[0]->GetOccupant());
		const AATCAircraft* AtGate = Cast<AATCAircraft>(Stands[1]->GetOccupant());
		TestTrue(TEXT("a freighter on the cargo stand"), AtCargo && AtCargo->AircraftType == Freighter);
		TestTrue(TEXT("a passenger aircraft at the gate"), AtGate && AtGate->AircraftType == Passenger);
		Director->StopTraffic();
		ATCTest::DestroyPlayWorld(World);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCLiveryTest, "ATCSim.Aircraft.Liveries", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A special livery is on one in so many flights of the airline, the others have the normal one; an airline without a livery gets none. */
bool FATCLiveryTest::RunTest(const FString& Parameters)
{
	UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
	Type->Liveries.SetNum(2);
	Type->Liveries[0].Airline = TEXT("KLM");
	Type->Liveries[0].OneIn = 4;
	Type->Liveries[1].Airline = TEXT("KLM");
	TestTrue(TEXT("KLM644 has the special livery"), Type->FindLivery(TEXT("KLM644")) == &Type->Liveries[0]);
	TestTrue(TEXT("KLM643 has the normal one"), Type->FindLivery(TEXT("KLM643")) == &Type->Liveries[1]);
	TestTrue(TEXT("Delta has none"), Type->FindLivery(TEXT("DAL644")) == nullptr);

	// Every airline of the Schiphol traffic has a model that is really there
	if (const UTrafficMixData* Mix = LoadObject<UTrafficMixData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TrafficMix_EHAM.DA_TrafficMix_EHAM")))
	{
		for (const FTrafficMixEntry& Entry : Mix->Entries)
		{
			const UAircraftTypeData* EntryType = Entry.Type.LoadSynchronous();
			if (!TestNotNull(TEXT("aircraft type of the traffic mix"), EntryType))
			{
				continue;
			}
			for (const FString& Airline : Entry.Airlines)
			{
				const FAircraftLivery* Livery = EntryType->FindLivery(FName(*(Airline + TEXT("643"))));
				const UStaticMesh* Mesh = Livery ? Livery->Mesh.LoadSynchronous() : EntryType->Mesh.LoadSynchronous();
				TestNotNull(*FString::Printf(TEXT("model of %s %s"), *Airline, *EntryType->GetName()), Mesh);
				if (Livery && !Livery->Paint.IsNull())
				{
					TestNotNull(*FString::Printf(TEXT("paint of %s %s"), *Airline, *EntryType->GetName()), Livery->Paint.LoadSynchronous());
					TestTrue(*FString::Printf(TEXT("%s has a PAINT slot"), *GetNameSafe(Mesh)), Mesh && Mesh->GetMaterialIndex(TEXT("PAINT")) != INDEX_NONE);
				}
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCScreenCycleTest, "ATCSim.Camera.ScreenCycle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Screens that go round the bays: every 20 s each shows the next camera that is on no other screen, back at its first
 * preset. A camera the viewer chooses stays for 60 s, then the screen goes round again.
 */
bool FATCScreenCycleTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimCycleWorld"));
	TArray<TObjectPtr<AGMICamera>> Bays;
	for (const TCHAR* Id : { TEXT("GMI-A"), TEXT("GMI-B"), TEXT("GMI-C"), TEXT("GMI-D") })
	{
		FCameraPreset Whole;
		Whole.PanDeg = 0.f;
		FCameraPreset Left;
		Left.PanDeg = -20.f;
		AGMICamera* Camera = World->SpawnActorDeferred<AGMICamera>(AGMICamera::StaticClass(), FTransform::Identity);
		Camera->CameraId = Id;
		Camera->PTZ->Presets = { Whole, Left };
		Camera->FinishSpawning(FTransform::Identity);
		Bays.Add(Camera);
	}
	TArray<AMonitorDisplay*> Screens;
	for (int32 Index = 0; Index < 3; ++Index)
	{
		AMonitorDisplay* Screen = World->SpawnActorDeferred<AMonitorDisplay>(AMonitorDisplay::StaticClass(), FTransform::Identity);
		Screen->SourceCamera = Bays[Index];
		Screen->CycleCameras = Bays;
		Screen->FinishSpawning(FTransform::Identity);
		Screens.Add(Screen);
	}
	auto AllDifferent = [&Screens]()
	{
		return Screens[0]->SourceCamera != Screens[1]->SourceCamera && Screens[0]->SourceCamera != Screens[2]->SourceCamera && Screens[1]->SourceCamera != Screens[2]->SourceCamera;
	};

	ATCTest::Advance(World, 19.f);
	TestTrue(TEXT("19 s: still the first bay"), Screens[0]->SourceCamera == Bays[0]);
	ATCTest::Advance(World, 2.f);
	TestTrue(TEXT("20 s: the bay that was on no screen"), Screens[0]->SourceCamera == Bays[3]);
	TestTrue(TEXT("the second screen moved on too"), Screens[1]->SourceCamera != Bays[1]);
	TestTrue(TEXT("the third screen moved on too"), Screens[2]->SourceCamera != Bays[2]);
	TestTrue(TEXT("every screen another bay"), AllDifferent());
	ATCTest::Advance(World, 21.f);   // the steps of 0.25 s make each round a little longer
	TestTrue(TEXT("20 s later the next one"), Screens[0]->SourceCamera != Bays[3]);
	TestTrue(TEXT("again every screen another bay"), AllDifferent());

	// The viewer picks a camera and turns it: it stays, then the round goes on and that camera comes back at its first preset
	Screens[0]->PressButton(1);
	Screens[0]->PressButton(3);
	AGMICamera* Chosen = Screens[0]->SourceCamera;
	ATCTest::Advance(World, 55.f);
	TestTrue(TEXT("the chosen camera stays"), Screens[0]->SourceCamera == Chosen);
	TestEqual(TEXT("where the viewer turned it"), Chosen->PTZ->PanDeg, -20.f, 0.5f);
	ATCTest::Advance(World, 10.f);
	TestTrue(TEXT("after a minute the screen goes round again"), Screens[0]->SourceCamera != Chosen);

	// A screen without a list stays on its camera
	AMonitorDisplay* Fixed = World->SpawnActorDeferred<AMonitorDisplay>(AMonitorDisplay::StaticClass(), FTransform::Identity);
	Fixed->SourceCamera = Bays[0];
	Fixed->FinishSpawning(FTransform::Identity);
	ATCTest::Advance(World, 45.f);
	TestTrue(TEXT("no list: no switching"), Fixed->SourceCamera == Bays[0]);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCScoreTest, "ATCSim.Aircraft.SessionScore", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The session score: 100 without mistakes, minus 10 per go-around, 20 per conflict, 5 per deadlock and 1 per 5 s that
 * the average stop-bar wait is over 30 s. The events of the traffic count landings, takeoffs, go-arounds and waits.
 */
bool FATCScoreTest::RunTest(const FString& Parameters)
{
	FATCSessionScore Clean;
	Clean.Landings = 5;
	TestEqual(TEXT("no mistakes: 100"), Clean.GetScore(), 100);
	FATCSessionScore Bad;
	Bad.GoArounds = 2;
	Bad.Conflicts = 1;
	Bad.Deadlocks = 1;
	Bad.StopBarWaits = 2;
	Bad.StopBarWaitSeconds = 120.f;
	TestEqual(TEXT("100 - 20 - 20 - 5 - 6 (60 s average wait)"), Bad.GetScore(), 49);

	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimScoreWorld"));
	UATCScoreSubsystem* Score = World->GetSubsystem<UATCScoreSubsystem>();
	TestNotNull(TEXT("score subsystem in a game world"), Score);
	if (Score)
	{
		Score->HandleAircraftEvent(nullptr, TEXT("KLM1"), TAG_ATC_Event_Traffic_Landed, TEXT("Route.EHAM.Arr36C"));
		Score->HandleAircraftEvent(nullptr, TEXT("KLM2"), TAG_ATC_Event_Traffic_Takeoff, TEXT("Route.EHAM.Dep24"));
		Score->HandleAircraftEvent(nullptr, TEXT("KLM3"), TAG_ATC_Event_Traffic_Removed, TEXT("went around"));
		Score->HandleAircraftEvent(nullptr, TEXT("KLM2"), TAG_ATC_Event_Traffic_Removed, TEXT("departed"));
		Score->HandleAircraftEvent(nullptr, TEXT("KLM4"), TAG_ATC_Event_Taxi_StopReached, TEXT("Holding point 24 (waiting for clearance)"));
		ATCTest::Advance(World, 2.f);
		Score->HandleAircraftEvent(nullptr, TEXT("KLM4"), TAG_ATC_Event_Taxi_State, TEXT("Taxiing"));
		// Moving again without a stop bar first is no wait
		Score->HandleAircraftEvent(nullptr, TEXT("KLM5"), TAG_ATC_Event_Taxi_State, TEXT("Taxiing"));

		const FATCSessionScore Now = Score->GetScore();
		TestEqual(TEXT("landings"), Now.Landings, 1);
		TestEqual(TEXT("takeoffs"), Now.Takeoffs, 1);
		TestEqual(TEXT("go-arounds (a normal departure is none)"), Now.GoArounds, 1);
		TestEqual(TEXT("one stop-bar wait"), Now.StopBarWaits, 1);
		TestEqual(TEXT("of about 2 s"), Now.StopBarWaitSeconds, 2.f, 0.5f);
		TestEqual(TEXT("score 90"), Now.GetScore(), 90);
		TestTrue(TEXT("line for the tower screen"), Now.ToLine().StartsWith(TEXT("SCORE 90")));

		Score->ResetScore();
		TestEqual(TEXT("reset: no landings"), Score->GetScore().Landings, 0);
	}
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCSoundTest, "ATCSim.Aircraft.EngineSound", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Sound made in code: an engine is silent when off, louder, brighter and higher with more power; the wind on the cab
 * grows with the wind speed. An aircraft at its stand has its engines off; the cab sound is there in a game world.
 */
bool FATCSoundTest::RunTest(const FString& Parameters)
{
	const FATCSoundParams Off = UATCSoundComponent::EngineParams(0.f);
	const FATCSoundParams Idle = UATCSoundComponent::EngineParams(0.3f);
	const FATCSoundParams Takeoff = UATCSoundComponent::EngineParams(1.f);
	TestTrue(TEXT("engines off: silent"), Off.IsSilent());
	TestFalse(TEXT("idle: audible"), Idle.IsSilent());
	TestTrue(TEXT("takeoff louder than idle"), Takeoff.NoiseLevel > Idle.NoiseLevel);
	TestTrue(TEXT("takeoff brighter (roar, not rumble)"), Takeoff.NoiseCutoffHz > Idle.NoiseCutoffHz);
	TestTrue(TEXT("the whine climbs with the power"), Takeoff.ToneHz > Idle.ToneHz);
	TestTrue(TEXT("stronger wind is louder"), UATCAmbienceSubsystem::WindParams(30.f).NoiseLevel > UATCAmbienceSubsystem::WindParams(8.f).NoiseLevel);
	TestTrue(TEXT("no wind is almost silent"), UATCAmbienceSubsystem::WindParams(0.f).NoiseLevel < 0.02f);

	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimSoundWorld"));
	AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
	TestNotNull(TEXT("aircraft has an engine sound"), Aircraft ? Aircraft->EngineSound.Get() : nullptr);
	TestEqual(TEXT("at the stand: engines off"), Aircraft ? Aircraft->GetEngineThrust() : -1.f, 0.f);
	if (Aircraft && Aircraft->EngineSound)
	{
		Aircraft->EngineSound->SetThrust(1.f);
		TestEqual(TEXT("thrust is kept"), Aircraft->EngineSound->GetThrust(), 1.f);
		TestEqual(TEXT("and gives takeoff sound"), Aircraft->EngineSound->GetParams().NoiseLevel, Takeoff.NoiseLevel);
	}
	const UATCAmbienceSubsystem* Ambience = World->GetSubsystem<UATCAmbienceSubsystem>();
	TestTrue(TEXT("cab sound in a game world"), Ambience && Ambience->GetWind() != nullptr);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCNetworkAddRouteTest, "ATCSim.Aircraft.NetworkAddRoute", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A route made during play (step 3): the reservation network learns it without building everything again. What it
 * knows then is the same as after a full build with that route; taking the route away gives back exactly what it knew
 * before. An aircraft that holds taxiway meanwhile keeps its claim.
 */
bool FATCNetworkAddRouteTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimAddRouteWorld"));
	UTaxiNetworkSubsystem* Network = World->GetSubsystem<UTaxiNetworkSubsystem>();
	// East and west over one taxiway, a crossing taxiway, and a short one along part of the first
	TArray<ATaxiRoute*> Base = {
		ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(200000, 0, 0) }),
		ATCTest::MakeTaxiway(World, { FVector(200000, 0, 0), FVector(0, 0, 0) }),
		ATCTest::MakeTaxiway(World, { FVector(100000, -50000, 0), FVector(100000, 50000, 0) }),
		ATCTest::MakeTaxiway(World, { FVector(50000, 0, 0), FVector(150000, 0, 0) }) };
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	AATCAircraft* Holder = ATCTest::StartOnRoute(World, Type, TEXT("HOLD1"), Base[0], 30000.f);
	ATCTest::FWatch Watch;
	for (int32 Frame = 0; Frame < 5; ++Frame)
	{
		Watch.Step(World, { Holder });
	}
	auto Prints = [Network](const TArray<ATaxiRoute*>& Routes)
	{
		TArray<FString> Result;
		for (const ATaxiRoute* Route : Routes)
		{
			Result.Add(Network->Fingerprint(Route));
		}
		return Result;
	};
	const TArray<FString> Before = Prints(Base);
	ATaxiRoute* ClaimRoute = nullptr;
	float ClaimFrom = 0.f, ClaimTo = 0.f;
	TestTrue(TEXT("the aircraft holds taxiway"), Network->GetClaim(Holder, ClaimRoute, ClaimFrom, ClaimTo));

	// A route 40 m beside the first the other way, over the crossing taxiway: two-way with it, a crossing with the other
	const TArray<FVector> Beside = { FVector(180000, 4000, 0), FVector(20000, 4000, 0) };
	ATaxiRoute* Added = ATCTest::MakeTaxiway(World, Beside);
	TArray<ATaxiRoute*> All = Base;
	All.Add(Added);
	const TArray<FString> Learned = Prints(All);
	TestTrue(TEXT("the new route is two-way and crosses"), Learned.Last().Contains(TEXT("\n w")) && Learned.Last().Contains(TEXT("\n x")));
	TestTrue(TEXT("the first taxiway knows it"), Learned[0] != Before[0] && Learned[0].Contains(Added->GetName()));
	ATaxiRoute* ClaimRouteAfter = nullptr;
	float ClaimFromAfter = 0.f, ClaimToAfter = 0.f;
	TestTrue(TEXT("the claim stays"), Network->GetClaim(Holder, ClaimRouteAfter, ClaimFromAfter, ClaimToAfter) && ClaimRouteAfter == ClaimRoute
		&& ClaimFromAfter == ClaimFrom && ClaimToAfter == ClaimTo);

	// Taken away: everything as before
	Added->Destroy();
	const TArray<FString> After = Prints(Base);
	for (int32 Index = 0; Index < Base.Num(); ++Index)
	{
		TestEqual(FString::Printf(TEXT("route %d as before after the new one is gone"), Index), After[Index], Before[Index]);
	}

	// Once more, and then a full build of the same routes: the same
	ATaxiRoute* Again = ATCTest::MakeTaxiway(World, Beside);
	All.Last() = Again;
	const TArray<FString> Incremental = Prints(All);
	Network->MarkDirty();
	const TArray<FString> Full = Prints(All);
	for (int32 Index = 0; Index < All.Num(); ++Index)
	{
		TestEqual(FString::Printf(TEXT("route %d the same as after a full build"), Index), Incremental[Index], Full[Index]);
	}
	TestTrue(TEXT("still no claim lost"), Network->HasClaim(Holder));

	// A little per frame, as at a big airport (here a tiny budget): not known before it is done, nothing else changes
	// meanwhile, and then the same as all at once
	const FString AgainName = Again->GetName();
	Again->Destroy();
	TestFalse(TEXT("taking away a route of the full build (Again) did not build everything again"), Network->IsDirty());
	Prints(Base);
	IConsoleVariable* Budget = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.NetworkAddMs"));
	const float OldBudget = Budget ? Budget->GetFloat() : 1.5f;
	if (Budget)
	{
		Budget->Set(0.0001f, ECVF_SetByCode);
	}
	ATaxiRoute* Slow = ATCTest::MakeTaxiway(World, Beside);
	int32 Ticks = 0;
	for (; Ticks < 100000 && Network->IsPending(Slow); ++Ticks)
	{
		Network->Tick(0.02f);
	}
	if (Budget)
	{
		Budget->Set(OldBudget, ECVF_SetByCode);
	}
	TestTrue(FString::Printf(TEXT("learnt a little per frame (%d frames)"), Ticks), Ticks > 10 && !Network->IsPending(Slow));
	TestTrue(TEXT("the claim stays while it learns"), Network->GetClaim(Holder, ClaimRouteAfter, ClaimFromAfter, ClaimToAfter) && ClaimRouteAfter == ClaimRoute
		&& ClaimFromAfter == ClaimFrom && ClaimToAfter == ClaimTo);
	All.Last() = Slow;
	const TArray<FString> Spread = Prints(All);
	for (int32 Index = 0; Index < All.Num(); ++Index)
	{
		TestEqual(FString::Printf(TEXT("route %d the same as when learnt at once"), Index), Spread[Index], Incremental[Index].Replace(*AgainName, *Slow->GetName()));
	}

	// The crossing taxiway (a route of the full build) taken away: learnt off without building everything again (until
	// 23-12-2026 that froze the picture 1-3.6 s at Schiphol), also what the route added during play (Slow) knew about it,
	// and then the same as a full build without it
	ATaxiRoute* Crossing = Base[2];
	All.Remove(Crossing);
	Crossing->Destroy();
	TestFalse(TEXT("no full build after taking away a route of the full build"), Network->IsDirty());
	const TArray<FString> WithoutIt = Prints(All);
	TestTrue(TEXT("the first taxiway does not cross any more"), !WithoutIt[0].Contains(TEXT("\n x")));
	Network->MarkDirty();
	const TArray<FString> FullWithout = Prints(All);
	for (int32 Index = 0; Index < All.Num(); ++Index)
	{
		TestEqual(FString::Printf(TEXT("route %d the same as a full build without the crossing taxiway"), Index), WithoutIt[Index], FullWithout[Index]);
	}
	TestTrue(TEXT("no claim lost"), Network->HasClaim(Holder));
	ATCTest::DestroyPlayWorld(World);
	return true;
}

namespace ATCTest
{
	/** An arc from From going In to the point where it goes Out (2D, unit, 90 degrees apart), as a line of points. */
	TArray<FVector> Arc(const FVector& From, const FVector2D& In, const FVector2D& Out, float RadiusCm)
	{
		const FVector Center = From + FVector(Out, 0.0) * RadiusCm;
		TArray<FVector> Points;
		for (int32 Step = 0; Step <= 18; ++Step)
		{
			const float T = HALF_PI * Step / 18.f;
			Points.Add(Center - FVector(Out, 0.0) * RadiusCm * FMath::Cos(T) + FVector(In, 0.0) * RadiusCm * FMath::Sin(T));
		}
		return Points;
	}

	/**
	 * A small airport as a taxi network: runway 09/27 (3 km along X), a taxiway 200 m south of it going west, a turn north
	 * into an entry with a holding point 90 m from the centre line, a curve onto the runway 240 m from threshold 09.
	 */
	UTaxiGraphData* MakeSmallAirport()
	{
		UTaxiGraphData* Graph = NewObject<UTaxiGraphData>();
		FTaxiGraphRunway& Runway = Graph->Runways.AddDefaulted_GetRef();
		Runway.Ref = TEXT("09/27");
		Runway.EndA = TEXT("09");
		Runway.EndB = TEXT("27");
		Runway.A = FVector(0, 0, 0);
		Runway.B = FVector(300000, 0, 0);
		auto Node = [Graph](const FVector& Location)
		{
			FTaxiGraphNode& Added = Graph->Nodes.AddDefaulted_GetRef();
			Added.Location = Location;
			return Graph->Nodes.Num() - 1;
		};
		auto Edge = [Graph](int32 A, int32 B, const TArray<FVector>& Points, ETaxiEdgeKind Kind)
		{
			FTaxiGraphEdge& Added = Graph->Edges.AddDefaulted_GetRef();
			Added.A = A;
			Added.B = B;
			Added.Points = Points;
			Added.Kind = Kind;
			Added.Runway = Kind == ETaxiEdgeKind::Runway || Kind == ETaxiEdgeKind::Exit ? FName(TEXT("09/27")) : NAME_None;
			for (int32 Index = 1; Index < Points.Num(); ++Index)
			{
				Added.LengthCm += FVector::Dist(Points[Index - 1], Points[Index]);
			}
			Added.TangentA = FVector2D(Points[1] - Points[0]).GetSafeNormal();
			Added.TangentB = FVector2D(Points.Last() - Points[Points.Num() - 2]).GetSafeNormal();
			Graph->Nodes[A].Edges.Add(Graph->Edges.Num() - 1);
			Graph->Nodes[B].Edges.Add(Graph->Edges.Num() - 1);
		};
		const int32 Gate = Node(FVector(120000, -20000, 0));
		const int32 Corner = Node(FVector(25000, -20000, 0));
		const int32 North = Node(FVector(20000, -15000, 0));
		const int32 Hold = Node(FVector(20000, -9000, 0));
		const int32 Entry = Node(FVector(20000, -4000, 0));
		const int32 OnRunway = Node(FVector(24000, 0, 0));
		const int32 End09 = Node(FVector(0, 0, 0));
		const int32 End27 = Node(FVector(300000, 0, 0));
		Graph->Nodes[Hold].bHoldingPoint = true;
		Graph->Nodes[Hold].Runway = TEXT("09/27");
		for (const int32 Each : { OnRunway, End09, End27 })
		{
			Graph->Nodes[Each].bOnRunway = true;
			Graph->Nodes[Each].Runway = TEXT("09/27");
		}
		Graph->Nodes[End09].bRunwayEnd = Graph->Nodes[End27].bRunwayEnd = true;
		Edge(Gate, Corner, { Graph->Nodes[Gate].Location, FVector(60000, -20000, 0), Graph->Nodes[Corner].Location }, ETaxiEdgeKind::Taxiway);
		Edge(Corner, North, Arc(Graph->Nodes[Corner].Location, FVector2D(-1, 0), FVector2D(0, 1), 5000.f), ETaxiEdgeKind::Taxiway);
		Edge(North, Hold, { Graph->Nodes[North].Location, Graph->Nodes[Hold].Location }, ETaxiEdgeKind::Taxiway);
		Edge(Hold, Entry, { Graph->Nodes[Hold].Location, Graph->Nodes[Entry].Location }, ETaxiEdgeKind::Exit);
		Edge(Entry, OnRunway, Arc(Graph->Nodes[Entry].Location, FVector2D(0, 1), FVector2D(1, 0), 4000.f), ETaxiEdgeKind::Exit);
		Edge(End09, OnRunway, { Graph->Nodes[End09].Location, Graph->Nodes[OnRunway].Location }, ETaxiEdgeKind::Runway);
		Edge(OnRunway, End27, { Graph->Nodes[OnRunway].Location, Graph->Nodes[End27].Location }, ETaxiEdgeKind::Runway);
		return Graph;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPlannedRouteTest, "ATCSim.Aircraft.PlannedRoute", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Step 3: a departure route worked out over a taxi network during play and made into a route that was not there
 * before: from where the aircraft stands, round the corner, stopped with its nose behind the holding point, after the
 * clearance lined up on the runway centre line. The reservation network learns it and forgets it again.
 */
bool FATCPlannedRouteTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimPlannedWorld"));
	UTaxiNetworkSubsystem* Network = World->GetSubsystem<UTaxiNetworkSubsystem>();
	UTaxiGraphData* Graph = ATCTest::MakeSmallAirport();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();

	// Somebody taxiing east over the same taxiway: the network is built and in use
	ATaxiRoute* Eastbound = ATCTest::MakeTaxiway(World, { FVector(30000, -20000, 0), FVector(150000, -20000, 0) });
	AATCAircraft* Other = ATCTest::StartOnRoute(World, Type, TEXT("EAST1"), Eastbound, 100000.f);
	ATCTest::FWatch Watch;
	Watch.Step(World, { Other });
	const FString EastBefore = Network->Fingerprint(Eastbound);

	FTaxiPlanRequest Request;
	Request.WingspanM = Type->WingspanM;
	const FVector From(110000, -20000, 0);
	const FTaxiPlan Plan = ATCTaxiPlanner::PlanDeparture(*Graph, Request, From, FVector2D(-1, 0), TEXT("09"));
	TestEqual(TEXT("planned over the taxiway, the turn, the entry and onto the runway"), Plan.Edges.Num(), 5);
	FTaxiRouteSpec Spec;
	Spec.Type = Type;
	Spec.From = From;
	Spec.TakeoffEnd = TEXT("09");
	ATaxiRoute* Route = ATCTaxiPlanner::SpawnRoute(World, *Graph, Plan, Spec);
	if (!TestNotNull(TEXT("a route was made"), Route))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	TestTrue(TEXT("it starts where the aircraft stands"), FVector::Dist2D(Route->GetLocationAt(0.f), From) < 10.f);
	const FVector End = Route->GetLocationAt(Route->GetLength());
	TestTrue(TEXT("it ends lined up 100 m on the centre line"), FMath::Abs(End.Y) < 10.f && FMath::Abs(End.X - 34000.f) < 100.f);
	TestTrue(TEXT("the lineup is straight along the runway"), (Route->GetDirectionAt(Route->GetLength() - 3000.f) | FVector(1, 0, 0)) > 0.9999f);
	TestTrue(TEXT("takeoff line on the centre line"), Route->TakeoffDirection.Equals(FVector(1, 0, 0), 1e-3) && FMath::Abs(Route->TakeoffLinePoint.Y) < 1.f);
	const TArray<FTaxiStop>& Stops = Route->GetAllStops();
	TestTrue(TEXT("one stop: the holding point, with clearance"), Stops.Num() == 1 && Stops[0].Name == FName(TEXT("Holding point 09")) && Stops[0].bRequiresClearance);
	float Tightest = BIG_NUMBER;
	for (float Distance = 1000.f; Distance < Route->GetLength() - 1000.f; Distance += 200.f)
	{
		const FVector A = Route->GetLocationAt(Distance - 1000.f), B = Route->GetLocationAt(Distance), C = Route->GetLocationAt(Distance + 1000.f);
		const double Cross = FMath::Abs(FVector2D::CrossProduct(FVector2D(B - A), FVector2D(C - A)));
		Tightest = Cross < 1.0 ? Tightest : FMath::Min(Tightest, float(FVector2D::Distance(FVector2D(A), FVector2D(B)) * FVector2D::Distance(FVector2D(B), FVector2D(C))
			* FVector2D::Distance(FVector2D(A), FVector2D(C)) / (2.0 * Cross)));
	}
	TestTrue(FString::Printf(TEXT("no bend under 20 m (tightest %.0f m)"), Tightest / 100.f), Tightest > 2000.f);

	// The network knows it at the next request: two-way with the eastbound taxiway
	AATCAircraft* Departure = ATCTest::StartOnRoute(World, Type, TEXT("PLAN1"), Route, 0.f);
	Departure->TaxiController->SetTemporaryRoute(Route);
	TestTrue(TEXT("the network learned it (two-way with the eastbound one)"), Network->Fingerprint(Route).Contains(Eastbound->GetName()));

	// It taxies to the holding point and waits there for its clearance, its nose behind the holding position
	ATCTest::FWatch Drive;
	while (Drive.Seconds < 300.f && Departure->TaxiController->GetWaitingStopName().IsEmpty())
	{
		Drive.Step(World, { Departure, Other });
	}
	TestEqual(TEXT("waits at the holding point"), Departure->TaxiController->GetWaitingStopName(), FString(TEXT("Holding point 09")));
	const FVector Nose = Departure->GetActorLocation() + Departure->GetActorForwardVector() * Type->GetNoseOffsetCm();
	TestTrue(FString::Printf(TEXT("nose behind the holding position (%.1f m from the centre line)"), -Nose.Y / 100.f), Nose.Y < -9000.f + 100.f);
	Departure->TaxiController->ContinueTaxi();
	while (Drive.Seconds < 600.f && Departure->TaxiController->GetState() != ETaxiState::Arrived)
	{
		Drive.Step(World, { Departure, Other });
	}
	TestTrue(TEXT("lined up at the end of the route"), Departure->TaxiController->GetState() == ETaxiState::Arrived && FMath::Abs(Departure->GetActorLocation().Y) < 50.f);
	TestTrue(TEXT("nose along the runway"), (Departure->GetActorForwardVector() | FVector(1, 0, 0)) > 0.999f);
	TestTrue(TEXT("on its route all the way (within 1 cm)"), Drive.MaxOffLineCm < 1.f);
	TestEqual(TEXT("no overlap"), Drive.Overlaps, 0);

	// The aircraft goes, and its route with it: the network forgets it
	TWeakObjectPtr<ATaxiRoute> Weak = Route;
	Departure->Destroy();
	TestFalse(TEXT("the route went with the aircraft"), Weak.IsValid() && !Weak->IsActorBeingDestroyed());
	TestEqual(TEXT("the eastbound taxiway as before"), Network->Fingerprint(Eastbound), EastBefore);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTowToPlaceTest, "ATCSim.Aircraft.TowToPlace", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A tow to a hangar place (UHangarTowSubsystem, 21-12-2026): from the end of a pushback over the network to the point of
 * the taxiway nearest the place, off it and straight onto the place, the main gear on it and the nose away from the
 * taxiway. The way is checked against parked aircraft: one whose wing hangs over the taxiway blocks it, one 60 m away
 * does not. No turboprop, no A380.
 */
bool FATCTowToPlaceTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimTowWorld"));
	UTaxiGraphData* Graph = ATCTest::MakeSmallAirport();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	const TStrongObjectPtr<UTaxiGraphData> KeepGraph(Graph);
	const TStrongObjectPtr<UAircraftTypeData> KeepType(Type);

	// From 110 m along the taxiway, nose west; the place 100 m off the taxiway at 700 m
	FTaxiPlanRequest Request;
	Request.WingspanM = Type->WingspanM;
	const FVector From(110000, -20000, 0);
	const FVector Place(70000, -30000, 0);
	TArray<FVector> Joins;
	const TArray<FTaxiPlan> Plans = ATCTaxiPlanner::PlansToPlace(*Graph, Request, From, FVector2D(-1, 0), Place, Joins);
	if (!TestTrue(TEXT("a way to the place"), Plans.Num() >= 1 && Joins.Num() == Plans.Num()))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	TestTrue(FString::Printf(TEXT("off the taxiway at its point nearest the place (%.1f, %.1f m)"), Joins[0].X / 100.f, Joins[0].Y / 100.f),
		FVector::Dist2D(Joins[0], FVector(70000, -20000, 0)) < 100.f);
	TestTrue(FString::Printf(TEXT("the network part ends there (%.1f m long)"), Plans[0].LengthCm / 100.f), FMath::Abs(Plans[0].LengthCm - 40000.f) < 200.f);
	const TArray<FVector> Points = Plans[0].Points(*Graph);
	TestTrue(TEXT("its points stop at the join"), Points.Num() > 0 && FVector::Dist2D(Points.Last(), Joins[0]) < 100.f);

	FTaxiRouteSpec Spec;
	Spec.Type = Type;
	Spec.From = From;
	Spec.FromHeading = FVector2D(-1, 0);
	Spec.Then = { Place };
	ATaxiRoute* Route = ATCTaxiPlanner::SpawnRoute(World, *Graph, Plans[0], Spec);
	if (!TestNotNull(TEXT("a route was made"), Route))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	TestTrue(TEXT("it starts where the tow starts"), FVector::Dist2D(Route->GetLocationAt(0.f), From) < 10.f);
	TestTrue(TEXT("it ends on the place"), FVector::Dist2D(Route->GetLocationAt(Route->GetLength()), Place) < 10.f);
	TestTrue(TEXT("it ends nose away from the taxiway"), (Route->GetDirectionAt(Route->GetLength() - 100.f) | FVector(0, -1, 0)) > 0.99f);
	float Tightest = BIG_NUMBER;
	for (float Distance = 1000.f; Distance < Route->GetLength() - 1000.f; Distance += 200.f)
	{
		const FVector A = Route->GetLocationAt(Distance - 1000.f), B = Route->GetLocationAt(Distance), C = Route->GetLocationAt(Distance + 1000.f);
		const double Cross = FMath::Abs(FVector2D::CrossProduct(FVector2D(B - A), FVector2D(C - A)));
		Tightest = Cross < 1.0 ? Tightest : FMath::Min(Tightest, float(FVector2D::Distance(FVector2D(A), FVector2D(B)) * FVector2D::Distance(FVector2D(B), FVector2D(C))
			* FVector2D::Distance(FVector2D(A), FVector2D(C)) / (2.0 * Cross)));
	}
	TestTrue(FString::Printf(TEXT("no bend under 15 m (tightest %.0f m)"), Tightest / 100.f), Tightest > 1500.f);

	// Towed over it: on the place, nose away from the taxiway, on its line all the way
	AATCAircraft* Towed = ATCTest::StartOnRoute(World, Type, TEXT("TOW1"), Route, 0.f);
	Towed->TaxiController->SetTemporaryRoute(Route);
	ATCTest::FWatch Drive;
	while (Drive.Seconds < 400.f && Towed->TaxiController->GetState() != ETaxiState::Arrived)
	{
		Drive.Step(World, { Towed });
	}
	TestTrue(FString::Printf(TEXT("on the place (%.2f m off)"), FVector::Dist2D(Towed->GetActorLocation(), Place) / 100.f),
		Towed->TaxiController->GetState() == ETaxiState::Arrived && FVector::Dist2D(Towed->GetActorLocation(), Place) < 50.f);
	TestTrue(TEXT("nose away from the taxiway"), (Towed->GetActorForwardVector() | FVector(0, -1, 0)) > 0.99f);
	TestTrue(TEXT("on its route all the way (within 1 cm)"), Drive.MaxOffLineCm < 1.f);

	// The check of the way: a parked aircraft whose wing hangs over the taxiway is hit by a tow past it, one 120 m off
	// the taxiway is not
	const FHangarTowShape Passing = FHangarTowShape::OfAircraft(FVector2D(90000, -20000), FVector2D(-1, 0), Type);
	const FHangarTowShape WingOver = FHangarTowShape::OfAircraft(FVector2D(90000, -21500), FVector2D(1, 0), Type);   // 15 m beside it, along it
	const FHangarTowShape Away = FHangarTowShape::OfAircraft(FVector2D(90000, -32000), FVector2D(0, -1), Type);      // 120 m off, nose away
	const float Half = Type->GetHalfSpanCm();
	TestTrue(FString::Printf(TEXT("the wing over the taxiway is hit (%.1f m)"), Passing.Clearance(WingOver) / 100.f), Passing.Clearance(WingOver) < 750.f);
	TestTrue(FString::Printf(TEXT("one 120 m off the taxiway is clear (%.1f m)"), Passing.Clearance(Away) / 100.f), Passing.Clearance(Away) > 750.f);
	const FHangarTowShape Here = FHangarTowShape::OfAircraft(FVector2D(0, 0), FVector2D(1, 0), Type);
	TestTrue(TEXT("two side by side, the wingtips 1 m over each other, touch"), Here.Clearance(FHangarTowShape::OfAircraft(FVector2D(0, 2.f * Half - 100.f), FVector2D(1, 0), Type)) < 1.f);
	TestTrue(TEXT("9 m apart they are 9 m clear"), FMath::Abs(Here.Clearance(FHangarTowShape::OfAircraft(FVector2D(0, 2.f * Half + 900.f), FVector2D(1, 0), Type)) - 900.f) < 1.f);

	// Who may be towed
	UAircraftTypeData* Atr = ATCTest::MakeNarrowBody();
	Atr->ICAOType = TEXT("AT76");
	UAircraftTypeData* Super = ATCTest::MakeNarrowBody();
	Super->ICAOType = TEXT("A388");
	Super->WakeCategory = EWakeCategory::Super;
	TestTrue(TEXT("an airliner may"), UHangarTowSubsystem::CanTow(Type));
	TestFalse(TEXT("an ATR 72 not"), UHangarTowSubsystem::CanTow(Atr));
	TestFalse(TEXT("an A380 not"), UHangarTowSubsystem::CanTow(Super));
	Towed->Destroy();
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPlannedArrivalTest, "ATCSim.Aircraft.PlannedArrival", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Step 4: an arrival's way in over the taxi network. Its fixed route lands on 27, turns off and makes a detour 100 m
 * south before its stand; the planned way keeps the rollout and the runway exit exactly, goes straight along the
 * taxiway instead of the detour, and ends on the stand exactly as the fixed route does. A fixed route that already goes
 * that way (corners rounded a little differently) is kept.
 */
bool FATCPlannedArrivalTest::RunTest(const FString& Parameters)
{
	// A fixed arrival route (step 7: by default they are left out at Play, atc.FixedArrivalRoutes 0): kept for this test
	IConsoleVariable* FixedArrivals = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.FixedArrivalRoutes"));
	const int32 FixedArrivalsWere = FixedArrivals ? FixedArrivals->GetInt() : 0;
	if (FixedArrivals)
	{
		FixedArrivals->Set(1, ECVF_SetByCode);
	}
	ON_SCOPE_EXIT
	{
		if (FixedArrivals)
		{
			FixedArrivals->Set(FixedArrivalsWere, ECVF_SetByCode);
		}
	};
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimPlannedArrivalWorld"));
	UTaxiNetworkSubsystem* Network = World->GetSubsystem<UTaxiNetworkSubsystem>();
	UTaxiGraphData* Graph = ATCTest::MakeSmallAirport();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	const TStrongObjectPtr<UTaxiGraphData> KeepGraph(Graph);   // past the garbage collection while it taxies
	const TStrongObjectPtr<UAircraftTypeData> KeepType(Type);
	const FGameplayTag Tag = FGameplayTag::RequestGameplayTag(TEXT("Route.EHAM.A31.Arr27"));
	// Fixed routes as the route builder makes them: 30 m arcs in the corners, the tangents of ATCTaxiShape::SetSplinePoints
	auto MakeFixed = [World, &Tag](const TArray<FVector>& Corners)
	{
		ATaxiRoute* Made = World->SpawnActor<ATaxiRoute>(FVector::ZeroVector, FRotator::ZeroRotator);
		Made->bShowCenterline = false;
		Made->RouteTag = Tag;
		ATCTaxiShape::SetSplinePoints(Made->Spline, ATCMapSurvey::RoundCorners(Corners, 3000.f));
		Made->SmoothEnds();   // as at Play
		Made->Rebuild();
		return Made;
	};
	ATaxiRoute* Fixed = MakeFixed({ FVector(80000, 0, 0), FVector(20000, 0, 0), FVector(20000, -20000, 0), FVector(45000, -20000, 0),
		FVector(45000, -30000, 0), FVector(85000, -30000, 0), FVector(85000, -20000, 0), FVector(120000, -20000, 0) });

	// Its stand is not in the network yet: no planned way
	FString Why;
	TestNull(TEXT("no stand in the network: no planned way"), ATCTaxiPlanner::SpawnArrivalRoute(World, *Graph, Fixed, Type, &Why));
	TestTrue(FString::Printf(TEXT("and it says why (%s)"), *Why), Why.Contains(TEXT("stand")));
	Graph->Nodes[0].Stand = TEXT("Stand.EHAM.A31");   // the gate at the east end of the taxiway

	ATaxiRoute* Route = ATCTaxiPlanner::SpawnArrivalRoute(World, *Graph, Fixed, Type, &Why);
	if (!TestNotNull(FString::Printf(TEXT("a planned way was made (%s)"), *Why), Route))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}
	AddInfo(Why);
	TestTrue(TEXT("temporary, with the fixed route's tag"), Route->bTemporary && Route->RouteTag == Tag);
	TestTrue(TEXT("looking the tag up gives the fixed route"), World->GetSubsystem<UTrafficSubsystem>()->FindRoute(Tag) == Fixed);
	const float HeadCm = Fixed->GetRunwayVacatedCm() + 3000.f;
	// To the side of the fixed route's line (along it a spline's distance table is off by up to a metre or so, in each
	// route its own way)
	auto Sideways = [Route, Fixed](float OnRoute, float OnFixed)
	{
		const FVector2D Along = FVector2D(Fixed->Spline->GetDirectionAtDistanceAlongSpline(OnFixed, ESplineCoordinateSpace::World)).GetSafeNormal();
		return float(FMath::Abs(FVector2D::CrossProduct(Along, FVector2D(Route->GetLocationAt(OnRoute) - Fixed->GetLocationAt(OnFixed)))));
	};
	float HeadOff = 0.f, TailOff = 0.f;
	for (float Distance = 0.f; Distance <= HeadCm; Distance += 100.f)
	{
		HeadOff = FMath::Max(HeadOff, Sideways(Distance, Distance));
	}
	for (float Back = 0.f; Back <= 3000.f; Back += 100.f)
	{
		TailOff = FMath::Max(TailOff, Sideways(Route->GetLength() - Back, Fixed->GetLength() - Back));
	}
	TestTrue(FString::Printf(TEXT("rollout and runway exit on the fixed route's line (%.2f cm to the side)"), HeadOff), HeadOff < 5.f);
	TestTrue(FString::Printf(TEXT("the last 30 m onto the stand on the fixed route's line (%.2f cm to the side)"), TailOff), TailOff < 5.f);
	TestEqual(TEXT("it vacates the runway at the same place"), Route->GetRunwayVacatedCm(), Fixed->GetRunwayVacatedCm());
	float Southmost = 0.f;
	for (float Distance = 0.f; Distance <= Route->GetLength(); Distance += 200.f)
	{
		Southmost = FMath::Min(Southmost, float(Route->GetLocationAt(Distance).Y));
	}
	TestTrue(FString::Printf(TEXT("no detour: along the taxiway (southmost %.1f m)"), Southmost / 100.f), Southmost > -20300.f);
	TestTrue(FString::Printf(TEXT("shorter (%.0f m instead of %.0f m)"), Route->GetLength() / 100.f, Fixed->GetLength() / 100.f), Route->GetLength() < Fixed->GetLength() - 15000.f);
	TestEqual(TEXT("no stops (no runway to cross)"), Route->GetAllStops().Num(), 0);
	float Tightest = BIG_NUMBER;
	for (float Distance = 1000.f; Distance < Route->GetLength() - 1000.f; Distance += 200.f)
	{
		const FVector A = Route->GetLocationAt(Distance - 1000.f), B = Route->GetLocationAt(Distance), C = Route->GetLocationAt(Distance + 1000.f);
		const double Cross = FMath::Abs(FVector2D::CrossProduct(FVector2D(B - A), FVector2D(C - A)));
		Tightest = Cross < 1.0 ? Tightest : FMath::Min(Tightest, float(FVector2D::Distance(FVector2D(A), FVector2D(B)) * FVector2D::Distance(FVector2D(B), FVector2D(C))
			* FVector2D::Distance(FVector2D(A), FVector2D(C)) / (2.0 * Cross)));
	}
	TestTrue(FString::Printf(TEXT("no bend under 20 m (tightest %.0f m)"), Tightest / 100.f), Tightest > 2000.f);

	// An aircraft taxies it from the runway exit onto the stand, on the line all the way
	AATCAircraft* Arrival = ATCTest::StartOnRoute(World, Type, TEXT("ARR1"), Route, HeadCm - 5000.f);
	Arrival->TaxiController->SetTemporaryRoute(Route);
	const TWeakObjectPtr<ATaxiRoute> WeakRoute(Route);
	ATCTest::FWatch Drive;
	bool bLearned = false;
	while (Drive.Seconds < 600.f && Arrival->TaxiController->GetState() != ETaxiState::Arrived)
	{
		Drive.Step(World, { Arrival });
		bLearned = bLearned || (WeakRoute.IsValid() && !Network->Fingerprint(WeakRoute.Get()).IsEmpty());
	}
	TestTrue(TEXT("on its stand"), Arrival->TaxiController->GetState() == ETaxiState::Arrived);
	TestTrue(TEXT("on its route all the way (within 1 cm)"), Drive.MaxOffLineCm < 1.f);
	TestTrue(TEXT("the network learned it"), bLearned);
	// On its stand its planned route goes (no pile of old routes), the aircraft stays
	TestFalse(TEXT("its route is gone once it is on its stand"), WeakRoute.IsValid());
	TestNull(TEXT("and it has no route any more"), Arrival->TaxiController->Route.Get());
	Arrival->Destroy();

	// A fixed route along the taxiway itself (its corner 30 m round, the network's 50 m): kept
	ATaxiRoute* Straight = MakeFixed({ FVector(80000, 0, 0), FVector(20000, 0, 0), FVector(20000, -20000, 0), FVector(120000, -20000, 0) });
	TestNull(TEXT("the same way as the fixed route: no planned way"), ATCTaxiPlanner::SpawnArrivalRoute(World, *Graph, Straight, Type, &Why));
	TestTrue(FString::Printf(TEXT("and it says why (%s)"), *Why), Why.Contains(TEXT("same way")));
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRoadNetworkTest, "ATCSim.Roads.Network", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCRoadNetworkTest::RunTest(const FString& Parameters)
{
	// A square of four roads: 0 -> 1 a main road, 1 -> 2 one way only, 2 -> 3 -> 0 slow service roads
	URoadNetworkData* Roads = NewObject<URoadNetworkData>();
	for (const FVector& Location : { FVector(0, 0, 0), FVector(1000, 0, 0), FVector(1000, 1000, 0), FVector(0, 1000, 0) })
	{
		Roads->Nodes.AddDefaulted_GetRef().Location = Location;
	}
	auto Road = [Roads](int32 A, int32 B, const TCHAR* Kind, float Kmh, bool bOneWay)
	{
		FRoadEdge& Edge = Roads->Edges.AddDefaulted_GetRef();
		Edge.A = A;
		Edge.B = B;
		Edge.Kind = Kind;
		Edge.SpeedKmh = Kmh;
		Edge.bOneWay = bOneWay;
		Edge.Points = { Roads->Nodes[A].Location, FMath::Lerp(Roads->Nodes[A].Location, Roads->Nodes[B].Location, 0.5), Roads->Nodes[B].Location };
	};
	Road(0, 1, TEXT("primary"), 50.f, false);
	Road(1, 2, TEXT("tertiary"), 50.f, true);
	Road(2, 3, TEXT("service"), 20.f, false);
	Road(3, 0, TEXT("service"), 20.f, false);
	Roads->Link();
	TestEqual(TEXT("an edge knows its length"), Roads->Edges[0].LengthCm, 1000.f);
	TestEqual(TEXT("two roads meet at every corner"), Roads->Nodes[0].Edges.Num(), 2);

	// The quick way round: over the main road and the one-way road
	const TArray<FRoadStep> There = Roads->FindRoute(0, 2);
	TestTrue(TEXT("0 to 2 over 1 (quicker than the service roads)"), There.Num() == 2 && There[0].Edge == 0 && There[0].bForward && There[1].Edge == 1 && There[1].bForward);
	// Back: not against the one-way road, so over the slow service roads
	const TArray<FRoadStep> Back = Roads->FindRoute(2, 0);
	TestTrue(TEXT("2 to 0 not back over the one-way road"), Back.Num() == 2 && Back[0].Edge == 2 && Back[0].bForward && Back[1].Edge == 3 && Back[1].bForward);
	// Not straight back over the road it came on
	const TArray<FRoadStep> Around = Roads->FindRoute(1, 0, 0);
	TestTrue(TEXT("1 to 0 without the road it came over: all the way round"), Around.Num() == 3 && Around[0].Edge == 1);
	TestEqual(TEXT("no route to itself"), Roads->FindRoute(1, 1).Num(), 0);

	// Keep to the right (map axes: X east, Y south, so right of east is south = +Y)
	const TArray<FVector> East = Roads->LanePoints({ 0, true }, 170.f);
	const TArray<FVector> West = Roads->LanePoints({ 0, false }, 170.f);
	TestTrue(TEXT("east: on the south side"), FMath::IsNearlyEqual(East[1].Y, 170.0, 1.0));
	TestTrue(TEXT("west: on the north side, from 1 to 0"), FMath::IsNearlyEqual(West[1].Y, -170.0, 1.0) && West[0].X > West[2].X);
	TestTrue(TEXT("one-way road: in the middle"), FMath::IsNearlyEqual(Roads->LanePoints({ 1, true }, 170.f)[1].X, 1000.0, 1.0));
	TestTrue(TEXT("narrow service road: closer to the middle"), FMath::IsNearlyEqual(Roads->LanePoints({ 2, true }, 170.f)[1].Y, 1000.0 - 170.0 * 0.65, 1.0));
	// Seen in the map: the middle of the right half, at least 1 m from the middle; an apron (15 m and wider): the normal lane
	Roads->Edges[2].WidthCm = 500.f;
	TestTrue(TEXT("a 5 m road: 1.25 m right"), FMath::IsNearlyEqual(Roads->LanePoints({ 2, true }, 170.f)[1].Y, 1000.0 - 125.0, 1.0));
	Roads->Edges[2].WidthCm = 300.f;
	TestTrue(TEXT("a 3 m road: 1 m right"), FMath::IsNearlyEqual(Roads->LanePoints({ 2, true }, 170.f)[1].Y, 1000.0 - 100.0, 1.0));
	Roads->Edges[2].WidthCm = 900.f;
	TestTrue(TEXT("a painted apron road of 9 m: 2.25 m right, between its paint"), FMath::IsNearlyEqual(Roads->LanePoints({ 2, true }, 170.f)[1].Y, 1000.0 - 225.0, 1.0));
	Roads->Edges[2].WidthCm = 2000.f;
	TestTrue(TEXT("on an apron: the normal lane"), FMath::IsNearlyEqual(Roads->LanePoints({ 2, true }, 170.f)[1].Y, 1000.0 - 170.0, 1.0));
	Roads->Edges[2].WidthCm = 0.f;
	TestTrue(TEXT("a service road gives way to a main road"), URoadNetworkData::Rank(TEXT("service")) < URoadNetworkData::Rank(TEXT("primary")));

	// Joining the roads (21-12-2026): not into a tunnel under the ground from above it, but on from it for one that is in it
	FRoadEdge& Tunnel = Roads->Edges[3];
	Tunnel.bTunnel = true;
	Tunnel.Points = { FVector(0, 1000, 0), FVector(0, 500, -600), FVector(0, 0, 0) };
	Roads->AtGround.Init(false, Roads->Edges.Num());
	int32 Edge = INDEX_NONE;
	float Along = 0.f;
	TestTrue(TEXT("above the tunnel: onto another road"), Roads->FindNearest(FVector(50, 500, 0), Edge, Along, [](int32) { return true; }) && Edge != 3);
	TestTrue(TEXT("in the tunnel: on from the tunnel road itself"), Roads->FindNearest(FVector(50, 500, -600), Edge, Along, [](int32) { return true; }) && Edge == 3
		&& FMath::IsNearlyEqual(Along, float(FVector::Dist(Tunnel.Points[0], Tunnel.Points[1])), 5.f));
	Roads->AtGround[3] = true;
	TestTrue(TEXT("a covered road at ground level: on and off there too"), Roads->FindNearest(FVector(50, 500, 0), Edge, Along, [](int32) { return true; }) && Edge == 3);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPlatformBusTest, "ATCSim.Roads.PlatformBus", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCPlatformBusTest::RunTest(const FString& Parameters)
{
	// Seats: by type, none for a freighter, a guess by size for an unknown one
	UAircraftTypeData* Narrow = NewObject<UAircraftTypeData>();
	Narrow->ICAOType = TEXT("A320");
	Narrow->LengthM = 37.6f;
	Narrow->WingspanM = 35.8f;
	Narrow->WheelbaseM = 12.6f;
	UAircraftTypeData* Freighter = NewObject<UAircraftTypeData>();
	Freighter->ICAOType = TEXT("B744");
	UAircraftTypeData* Unknown = NewObject<UAircraftTypeData>();
	Unknown->ICAOType = TEXT("ZZZZ");
	TestEqual(TEXT("an A320: 180 seats"), UPlatformBusSubsystem::SeatsOf(Narrow), 180);
	TestEqual(TEXT("a freighter: no passengers, no bus"), UPlatformBusSubsystem::SeatsOf(Freighter), 0);
	TestTrue(TEXT("an unknown type: a guess by its size"), UPlatformBusSubsystem::SeatsOf(Unknown) >= 50 && UPlatformBusSubsystem::SeatsOf(Unknown) <= 520);

	// Beside the front door on the left (no equipment there), ahead of the wing, its nose to the tail; the next one 4.5 m further out
	const float Nose = Narrow->GetNoseOffsetCm();
	const float Side = UPlatformBusSubsystem::DefaultSide(Narrow, 0);
	const FTransform Spot = UPlatformBusSubsystem::BusSpot(Narrow, Side);
	TestTrue(TEXT("the bus is on the left, clear of the fuselage"), Spot.GetLocation().Y < -1000.0);
	TestTrue(TEXT("by the front door: behind the nose, ahead of the main gear"), Spot.GetLocation().X < Nose && Spot.GetLocation().X - 690.0 > 0.0);
	TestTrue(TEXT("its nose to the tail"), FMath::IsNearlyEqual(FMath::Abs(Spot.Rotator().Yaw), 180.0, 1.0));
	TestTrue(TEXT("slot 1: 4.5 m further out"), FMath::IsNearlyEqual(UPlatformBusSubsystem::DefaultSide(Narrow, 1), Side - 450.f, 1.f));
	UAircraftTypeData* Wide = NewObject<UAircraftTypeData>();
	Wide->ICAOType = TEXT("B77W");
	Wide->AerodromeCode = EAerodromeCode::E;
	TestTrue(TEXT("a wide-body: further out (its engines)"), UPlatformBusSubsystem::DefaultSide(Wide, 0) < Side - 100.f);

	// In from ahead of the nose along its own line; out backwards until its front is past the nose, then swinging in, away forward
	const TArray<FVector> Approach = UPlatformBusSubsystem::ApproachTo(Narrow, Side);
	TestTrue(TEXT("the way in starts ahead of the nose and ends at the spot"), Approach.Num() == 2 && Approach[0].X > Nose && Approach[1].Equals(Spot.GetLocation()));
	const TArray<FVector> Back = UPlatformBusSubsystem::BackOut(Narrow, Side);
	TestTrue(TEXT("backing out: its front past the nose before it turns"), Back.Num() == 2 && Back[0].X - 690.0 > Nose && Back[1].Y > Back[0].Y);
	TestTrue(TEXT("then forward from the turn"), UPlatformBusSubsystem::LeaveFrom(Narrow, Side)[0].Equals(Back[0]));

	// Onto the road where it is nearest (an errand joins between two nodes)
	URoadNetworkData* Roads = NewObject<URoadNetworkData>();
	for (const FVector& Location : { FVector(0, 0, 0), FVector(1000, 0, 0), FVector(1000, 1000, 0) })
	{
		Roads->Nodes.AddDefaulted_GetRef().Location = Location;
	}
	for (int32 Index = 0; Index < 2; ++Index)
	{
		FRoadEdge& Edge = Roads->Edges.AddDefaulted_GetRef();
		Edge.A = Index;
		Edge.B = Index + 1;
		Edge.Kind = TEXT("service");
		Edge.SpeedKmh = 30.f;
		Edge.Points = { Roads->Nodes[Index].Location, Roads->Nodes[Index + 1].Location };
	}
	Roads->Link();
	int32 Edge = INDEX_NONE;
	float Along = 0.f;
	TestTrue(TEXT("nearest to (400, 300): the first road, 4 m along"), Roads->FindNearest(FVector(400, 300, 0), Edge, Along, [](int32) { return true; }) && Edge == 0
		&& FMath::IsNearlyEqual(Along, 400.f, 1.f));
	TestTrue(TEXT("without the first road: the second, at its start"), Roads->FindNearest(FVector(400, 300, 0), Edge, Along, [](int32 Each) { return Each != 0; }) && Edge == 1
		&& FMath::IsNearlyEqual(Along, 300.f, 1.f));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCParkedCarTest, "ATCSim.Roads.ParkedCars", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCParkedCarTest::RunTest(const FString& Parameters)
{
	// The baked car parks of Schiphol (ATC.BakeParking): full, on the ground, a body and paint that exist, no car on another
	const UParkedCarData* Data = LoadObject<UParkedCarData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_Parking_EHAM.DA_Parking_EHAM"));
	if (!Data)
	{
		AddWarning(TEXT("DA_Parking_EHAM is not baked yet (ATC.BakeParking)"));
		return true;
	}
	TestTrue(TEXT("more than 20000 parked cars"), Data->Cars.Num() > 20000);
	int32 BadKind = 0, BadZ = 0, OnTop = 0;
	TMap<FIntPoint, TArray<FVector2f>> Cells;
	for (const FParkedCar& Car : Data->Cars)
	{
		BadKind += Car.Kind > 2 || Car.Colour > 8 ? 1 : 0;
		BadZ += Car.Location.Z < -1000.f || Car.Location.Z > 3000.f ? 1 : 0;
		const FVector2f At(Car.Location.X, Car.Location.Y);
		const FIntPoint Cell(FMath::FloorToInt(At.X / 500.f), FMath::FloorToInt(At.Y / 500.f));
		for (int32 DY = -1; DY <= 1; ++DY)
		{
			for (int32 DX = -1; DX <= 1; ++DX)
			{
				for (const FVector2f& Other : Cells.FindRef(Cell + FIntPoint(DX, DY)))
				{
					OnTop += FVector2f::Distance(At, Other) < 120.f ? 1 : 0;
				}
			}
		}
		Cells.FindOrAdd(Cell).Add(At);
	}
	TestEqual(TEXT("every car a body (0..2) and paint (0..8)"), BadKind, 0);
	TestEqual(TEXT("every car between -10 and +30 m"), BadZ, 0);
	TestEqual(TEXT("no car on another (centres 1.2 m apart at least)"), OnTop, 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTaxiRulesTest, "ATCSim.Aircraft.TaxiRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The standard taxi routing of the Schiphol chart in the planner: against the one-way of A or B it takes a way four times
 * as long rather than the short one (against keep right only on a dual taxiway it takes the short one), the check finds
 * it, and an arrival takes the way into its apron that the chart gives (H3 by A19E, not by A17).
 */
bool FATCTaxiRulesTest::RunTest(const FString& Parameters)
{
	// From the east end of a short stub two ways to G: straight on (1 km) or round to the north (about 4 km)
	UTaxiGraphData* Graph = NewObject<UTaxiGraphData>();
	auto Node = [Graph](const FVector& Location)
	{
		Graph->Nodes.AddDefaulted_GetRef().Location = Location;
		return Graph->Nodes.Num() - 1;
	};
	auto Edge = [Graph](int32 A, int32 B, const TArray<FVector>& Points, const TCHAR* Name)
	{
		FTaxiGraphEdge& Added = Graph->Edges.AddDefaulted_GetRef();
		Added.A = A;
		Added.B = B;
		Added.Points = Points;
		Added.Taxiway = Name;
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			Added.LengthCm += FVector::Dist(Points[Index - 1], Points[Index]);
		}
		Added.TangentA = FVector2D(Points[1] - Points[0]).GetSafeNormal();
		Added.TangentB = FVector2D(Points.Last() - Points[Points.Num() - 2]).GetSafeNormal();
		Graph->Nodes[A].Edges.Add(Graph->Edges.Num() - 1);
		Graph->Nodes[B].Edges.Add(Graph->Edges.Num() - 1);
		return Graph->Edges.Num() - 1;
	};
	const int32 P = Node(FVector(-20000, 0, 0)), S = Node(FVector(0, 0, 0)), G = Node(FVector(100000, 0, 0));
	const int32 Stub = Edge(P, S, { FVector(-20000, 0, 0), FVector(0, 0, 0) }, TEXT("A16"));
	const int32 Short = Edge(S, G, { FVector(0, 0, 0), FVector(100000, 0, 0) }, TEXT("A"));
	const int32 Long = Edge(S, G, { FVector(0, 0, 0), FVector(10000, -2000, 0), FVector(10000, -150000, 0), FVector(90000, -150000, 0), FVector(90000, -2000, 0),
		FVector(100000, 0, 0) }, TEXT("B"));
	FTaxiPlanRequest Request;
	Request.Start.Edge = Stub;
	Request.Start.DistanceCm = 10000.f;
	Request.GoalNodes = { G };
	auto Takes = [&]() { const FTaxiPlan Plan = ATCTaxiPlanner::FindRoute(*Graph, Request); return Plan.Edges.Num() == 2 ? Plan.Edges[1] : INDEX_NONE; };

	// The data: 1 / -1 keep right, 2 / -2 one-way
	Graph->Edges[Short].KeepRight = -2;
	TestTrue(TEXT("one-way from B to A: driven from A to B is against it"), Graph->Edges[Short].IsOneWay() && Graph->Edges[Short].IsAgainst(false) && !Graph->Edges[Short].IsAgainst(true));
	Graph->Edges[Short].KeepRight = 2;
	TestTrue(TEXT("one-way from A to B: driven that way is fine"), !Graph->Edges[Short].IsAgainst(false) && Graph->Edges[Short].IsAgainst(true));

	// Keep right only: the short way, a metre on it counts double
	Graph->Edges[Short].KeepRight = -1;
	TestEqual(TEXT("keep right only: straight on"), Takes(), Short);
	// One-way the other way (A round the terminal): round to the north, and the check has nothing to say
	Graph->Edges[Short].KeepRight = -2;
	TestEqual(TEXT("one-way against it: round by B"), Takes(), Long);
	const FTaxiPlan Round = ATCTaxiPlanner::FindRoute(*Graph, Request);
	TestTrue(TEXT("by the chart"), ATCTaxiRules::Check(*Graph, Round, TEXT("D7"), 36.f, false).IsEmpty());
	// Forced against it: the check finds it
	FTaxiPlan Against = Round;
	Against.Edges[1] = Short;
	const TArray<FString> Breaks = ATCTaxiRules::Check(*Graph, Against, TEXT("D7"), 36.f, false);
	TestTrue(TEXT("against A found"), Breaks.Num() == 1 && Breaks[0].StartsWith(TEXT("against the one-way direction of A (1000 m)")));
	Graph->Edges[Short].KeepRight = -1;
	TestTrue(TEXT("our own keep right is no rule of the chart"), ATCTaxiRules::Check(*Graph, Against, TEXT("D7"), 36.f, false).IsEmpty());

	// The ways into the aprons (note 7)
	TestEqual(TEXT("H3: A19E"), ATCTaxiRules::WayInTo(TEXT("H3"), 36.f).ToString(), FString(TEXT("A19E")));
	TestEqual(TEXT("G76 up to 36 m: A19W"), ATCTaxiRules::WayInTo(TEXT("G76"), 34.f).ToString(), FString(TEXT("A19W")));
	TestEqual(TEXT("G6 over 36 m: A19C"), ATCTaxiRules::WayInTo(TEXT("G6"), 60.f).ToString(), FString(TEXT("A19C")));
	TestEqual(TEXT("C7: A4E"), ATCTaxiRules::WayInTo(TEXT("C7"), 36.f).ToString(), FString(TEXT("A4E")));
	TestEqual(TEXT("B20: A4W"), ATCTaxiRules::WayInTo(TEXT("B20"), 0.f).ToString(), FString(TEXT("A4W")));
	TestTrue(TEXT("D3: any"), ATCTaxiRules::WayInTo(TEXT("D3"), 36.f).IsNone());
	TestTrue(TEXT("A17 is another way in to the G/H apron, A4E and the way itself are not"), ATCTaxiRules::IsOtherWayIn(TEXT("A17"), TEXT("A19E"))
		&& !ATCTaxiRules::IsOtherWayIn(TEXT("A19E"), TEXT("A19E")) && !ATCTaxiRules::IsOtherWayIn(TEXT("A4E"), TEXT("A19E")));

	// An arrival for H3: the long way by A19E rather than the short one by A17
	Graph->Edges[Short].KeepRight = 0;
	Graph->Edges[Short].Taxiway = TEXT("A17");
	Graph->Edges[Long].Taxiway = TEXT("A19E");
	TestEqual(TEXT("any way in: the short one"), Takes(), Short);
	Request.WayIn = ATCTaxiRules::WayInTo(TEXT("H3"), 36.f);
	TestEqual(TEXT("to H3: by A19E"), Takes(), Long);
	const FTaxiPlan In = ATCTaxiPlanner::FindRoute(*Graph, Request);
	TestTrue(TEXT("the check agrees"), ATCTaxiRules::Check(*Graph, In, TEXT("H3"), 36.f, true).IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCGeneralAviationTest, "ATCSim.Airports.GeneralAviation", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * General aviation at Schiphol-Oost (UGeneralAviationSubsystem, 22-12-2026; no ATR 72): the eleven types are in the fleet with
 * their wake (Light, the business jets Medium), code A or B and Oostbaan-sized performance; the runway goes with the wind and
 * the length (a small prop never gets another runway); the K stands do not overlap at their widest aircraft, and the small
 * stands only take small props. Every prop has a turning propeller in its model, and the right fuel truck comes (Avgas or Jet A-1).
 */
bool FATCGeneralAviationTest::RunTest(const FString& Parameters)
{
	struct FExpect
	{
		const TCHAR* ICAO;
		EGAClass Class;
		EWakeCategory Wake;
	};
	const FExpect Types[] = {
		{ TEXT("SR22"), EGAClass::SmallProp, EWakeCategory::Light }, { TEXT("P28A"), EGAClass::SmallProp, EWakeCategory::Light },
		{ TEXT("DA42"), EGAClass::SmallProp, EWakeCategory::Light }, { TEXT("P06T"), EGAClass::SmallProp, EWakeCategory::Light },
		{ TEXT("TBM9"), EGAClass::Turboprop, EWakeCategory::Light }, { TEXT("C208"), EGAClass::Turboprop, EWakeCategory::Light },
		{ TEXT("PC12"), EGAClass::Turboprop, EWakeCategory::Light }, { TEXT("B350"), EGAClass::Turboprop, EWakeCategory::Light },
		{ TEXT("PC24"), EGAClass::BusinessJet, EWakeCategory::Medium }, { TEXT("FA50"), EGAClass::BusinessJet, EWakeCategory::Medium },
		{ TEXT("C750"), EGAClass::BusinessJet, EWakeCategory::Medium },
	};
	TestTrue(TEXT("an A320 is no general aviation"), UGeneralAviationSubsystem::ClassOf(TEXT("A320")) == EGAClass::None);
	TestTrue(TEXT("neither is an ATR 72 (not in the fleet)"), UGeneralAviationSubsystem::ClassOf(TEXT("AT76")) == EGAClass::None);
	const float Oostbaan = 2014.f;
	for (const FExpect& Expect : Types)
	{
		TestTrue(FString::Printf(TEXT("%s: its kind"), Expect.ICAO), UGeneralAviationSubsystem::ClassOf(Expect.ICAO) == Expect.Class);
		const FString Path = FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), Expect.ICAO, Expect.ICAO, Expect.ICAO);
		const UAircraftTypeData* Type = LoadObject<UAircraftTypeData>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!TestNotNull(FString::Printf(TEXT("%s is in the fleet (ATC.SetupFleet)"), Expect.ICAO), Type))
		{
			continue;
		}
		TestTrue(FString::Printf(TEXT("%s: wake"), Expect.ICAO), Type->WakeCategory == Expect.Wake);
		TestTrue(FString::Printf(TEXT("%s: code A or B (%.1f m)"), Expect.ICAO, Type->WingspanM),
			(Type->AerodromeCode == EAerodromeCode::A || Type->AerodromeCode == EAerodromeCode::B) && Type->WingspanM < 24.f);
		TestTrue(FString::Printf(TEXT("%s: liveries with a registration"), Expect.ICAO), Type->Liveries.Num() >= 2 && Type->Liveries[0].Airline.Len() >= 4);
		TestTrue(FString::Printf(TEXT("%s: an approach speed of its own (%.0f kt)"), Expect.ICAO, Type->ApproachSpeedKt), Type->ApproachSpeedKt >= 60.f && Type->ApproachSpeedKt <= 140.f);
		TestTrue(FString::Printf(TEXT("%s: takeoff and landing fit the Oostbaan (%.0f m, %.0f m)"), Expect.ICAO, UGeneralAviationSubsystem::RequiredRunwayM(Type, false),
			UGeneralAviationSubsystem::RequiredRunwayM(Type, true)), UGeneralAviationSubsystem::RequiredRunwayM(Type, false) < Oostbaan && UGeneralAviationSubsystem::RequiredRunwayM(Type, true) < Oostbaan);
		TestEqual(FString::Printf(TEXT("%s: wind from 240 -> 22"), Expect.ICAO), UGeneralAviationSubsystem::PickRunway(Type, false, 240.f, Oostbaan), FName(TEXT("22")));
		TestEqual(FString::Printf(TEXT("%s: wind from 060 -> 04"), Expect.ICAO), UGeneralAviationSubsystem::PickRunway(Type, true, 60.f, Oostbaan), FName(TEXT("04")));
		FString Why;
		TestTrue(FString::Printf(TEXT("%s: not on 400 m of runway"), Expect.ICAO), UGeneralAviationSubsystem::PickRunway(Type, false, 240.f, 400.f, &Why).IsNone() && Why.Contains(TEXT("too short")));
		if (Expect.Class == EGAClass::SmallProp)
		{
			TestTrue(TEXT("a small prop only uses the Oostbaan"), Why.Contains(TEXT("only uses the Oostbaan")));
		}
		// Propellers (22-12-2026): a "spin <rpm>" socket on the model with the blades as a mesh of their own beside it
		if (Expect.Class != EGAClass::BusinessJet)
		{
			const UStaticMesh* Model = Type->Liveries[0].Mesh.LoadSynchronous();
			int32 Props = 0;
			if (TestNotNull(FString::Printf(TEXT("%s: model"), Expect.ICAO), Model))
			{
				for (const UStaticMeshSocket* Socket : Model->Sockets)
				{
					if (Socket && Socket->Tag.StartsWith(TEXT("spin ")))
					{
						const FString Name = Socket->SocketName.ToString();
						const FString Part = FString::Printf(TEXT("%s_%s.%s_%s"), *Model->GetPackage()->GetName(), *Name, *Model->GetName(), *Name);
						Props += LoadObject<UStaticMesh>(nullptr, *Part, nullptr, LOAD_NoWarn | LOAD_Quiet) ? 1 : 0;
					}
				}
			}
			TestTrue(FString::Printf(TEXT("%s: a propeller that turns (%d)"), Expect.ICAO, Props), Props >= 1);
		}
	}
	// Fuel (22-12-2026): Avgas 100LL for the piston engines, Jet A-1 for the rest (the DA42 has Jet A-1 diesels)
	TestTrue(TEXT("SR22, PA-28 and Tecnam get Avgas"), UGeneralAviationSubsystem::UsesAvgas(TEXT("SR22")) && UGeneralAviationSubsystem::UsesAvgas(TEXT("P28A"))
		&& UGeneralAviationSubsystem::UsesAvgas(TEXT("P06T")));
	TestTrue(TEXT("DA42, turboprops and jets get Jet A-1"), !UGeneralAviationSubsystem::UsesAvgas(TEXT("DA42")) && !UGeneralAviationSubsystem::UsesAvgas(TEXT("TBM9"))
		&& !UGeneralAviationSubsystem::UsesAvgas(TEXT("C750")));
	// Small props need less runway than turboprops, and those less than the jets
	const UAircraftTypeData* SR22 = LoadObject<UAircraftTypeData>(nullptr, TEXT("/Game/Aircraft/SR22/DA_AircraftType_SR22.DA_AircraftType_SR22"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	const UAircraftTypeData* PC12 = LoadObject<UAircraftTypeData>(nullptr, TEXT("/Game/Aircraft/PC12/DA_AircraftType_PC12.DA_AircraftType_PC12"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	const UAircraftTypeData* C750 = LoadObject<UAircraftTypeData>(nullptr, TEXT("/Game/Aircraft/C750/DA_AircraftType_C750.DA_AircraftType_C750"), nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (SR22 && PC12 && C750)
	{
		TestTrue(TEXT("landing: SR22 < PC12 < C750"), UGeneralAviationSubsystem::RequiredRunwayM(SR22, true) < UGeneralAviationSubsystem::RequiredRunwayM(PC12, true)
			&& UGeneralAviationSubsystem::RequiredRunwayM(PC12, true) < UGeneralAviationSubsystem::RequiredRunwayM(C750, true));
	}

	// The stands in a map of Schiphol (north along -Y, as in EHAM)
	UAirportData* Airport = NewObject<UAirportData>();
	const TStrongObjectPtr<UAirportData> KeepAirport(Airport);
	Airport->Latitude = 52.3105;
	Airport->Longitude = 4.8050;
	Airport->NorthOffsetDeg = -90.f;
	const TArray<UGeneralAviationSubsystem::FPlace> Places = UGeneralAviationSubsystem::PlacesAt(*Airport);
	TestEqual(TEXT("19 K stands"), Places.Num(), 19);
	int32 Small = 0;
	for (int32 A = 0; A < Places.Num(); ++A)
	{
		Small += Places[A].bSmallOnly ? 1 : 0;
		for (int32 B = A + 1; B < Places.Num(); ++B)
		{
			const float Apart = FVector::Dist2D(Places[A].Gear, Places[B].Gear) / 100.f;
			const float Needed = (Places[A].MaxSpanM + Places[B].MaxSpanM) / 2.f + 2.5f;
			if (Apart < Needed)
			{
				AddError(FString::Printf(TEXT("%s and %s are %.1f m apart, their widest need %.1f m"), *Places[A].Name, *Places[B].Name, Apart, Needed));
			}
		}
	}
	TestEqual(TEXT("six small stands along the grass (K11-K16)"), Small, 6);
	const UGeneralAviationSubsystem::FPlace* K11 = Places.FindByPredicate([](const UGeneralAviationSubsystem::FPlace& Place) { return Place.Name == TEXT("K11"); });
	const UGeneralAviationSubsystem::FPlace* K21 = Places.FindByPredicate([](const UGeneralAviationSubsystem::FPlace& Place) { return Place.Name == TEXT("K21"); });
	if (TestNotNull(TEXT("K11"), K11) && TestNotNull(TEXT("K21"), K21))
	{
		// K11 north-west (bearing 311: -90 + 311 = 221 yaw), K21 the other way
		TestTrue(FString::Printf(TEXT("K11 points north-west (yaw %.0f)"), K11->Yaw), FMath::Abs(FRotator::NormalizeAxis(K11->Yaw - 221.f)) < 1.f);
		TestTrue(FString::Printf(TEXT("K21 points south-east (yaw %.0f)"), K21->Yaw), FMath::Abs(FRotator::NormalizeAxis(K21->Yaw - 41.f)) < 1.f);
		if (SR22 && PC12 && C750)
		{
			TestTrue(TEXT("an SR22 fits K11"), UGeneralAviationSubsystem::Fits(*K11, SR22));
			TestFalse(TEXT("a PC-12 does not fit K11 (small props only)"), UGeneralAviationSubsystem::Fits(*K11, PC12));
			TestTrue(TEXT("a Citation X fits K21"), UGeneralAviationSubsystem::Fits(*K21, C750));
		}
	}
	return true;
}
