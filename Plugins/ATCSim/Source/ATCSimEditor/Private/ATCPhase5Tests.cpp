// Phase 5 (23-12-2026): tests of the visual improvements. What they cost is measured in -game runs (Saved/Audit/Phase5_report),
// how they look in the screenshots of those runs.

#include "AirportLightsSubsystem.h"
#include "AirportSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "ATCSimSettings.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRunwayLightsEaipTest, "ATCSim.Visual.RunwayLightsEAIP", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCRunwayLightsEaipTest::RunTest(const FString& Parameters)
{
	// EHAM AD 2.14 (AIRAC AMDT 12-2026): approach lights, touchdown zone, PAPI and centreline per runway end; the displaced
	// thresholds from the coordinates of AD 2.12; the edge light spacing of AD 2.14
	const TPair<const TCHAR*, const TCHAR*> Expected[] = {
		{ TEXT("04"), TEXT("ALS 450 SALS, PAPI L 3.0, no CL, edge 50") },
		{ TEXT("22"), TEXT("ALS 450 SALS, PAPI L 3.1, no CL, edge 50") },
		{ TEXT("06"), TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, DTHR 244, CL 15, edge 60") },
		{ TEXT("24"), TEXT("no ALS, PAPI LR 3.0, CL 15, edge 60") },
		{ TEXT("09"), TEXT("no ALS, PAPI L 3.0, DTHR 90, CL 15, edge 30") },
		{ TEXT("27"), TEXT("ALS 750 CAT, TDZ, PAPI L 3.0, CL 30, edge 30") },
		{ TEXT("18C"), TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, CL 15, edge 30") },
		{ TEXT("36C"), TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, DTHR 451, CL 15, edge 30") },
		{ TEXT("18L"), TEXT("no ALS, no PAPI, DTHR 578, CL 15, edge 30") },
		{ TEXT("36R"), TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, ends 578 short, CL 15, edge 30") },
		{ TEXT("18R"), TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, DTHR 270, CL 15, edge 60") },
		{ TEXT("36L"), TEXT("no ALS, no PAPI, CL 15, edge 60") },
	};
	for (const TPair<const TCHAR*, const TCHAR*>& End : Expected)
	{
		TestEqual(FString::Printf(TEXT("runway end %s"), End.Key), UAirportLightsSubsystem::DescribeEnd(End.Key), FString(End.Value));
	}
	// An end that is not in the table (another airport): the old rule
	TestEqual(TEXT("unknown long runway"), UAirportLightsSubsystem::DescribeEnd(TEXT("01"), 300000.f), FString(TEXT("ALS 900 CAT, TDZ, PAPI L 3.0, CL 15, edge 60")));
	TestEqual(TEXT("unknown short runway"), UAirportLightsSubsystem::DescribeEnd(TEXT("01"), 150000.f), FString(TEXT("no ALS, PAPI L 3.0, no CL, edge 60")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCAircraftAnimationProfileTest, "ATCSim.Visual.AircraftAnimationProfile", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCAircraftAnimationProfileTest::RunTest(const FString& Parameters)
{
	// The gear and fan animation: on in VR and on the desktop (off on the desktop 23-12-2026 for the GPU hang; that came
	// with odd view sizes, see FixedScreenPercentage)
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	TestNotNull(TEXT("atc.AircraftAnimation exists"), IConsoleManager::Get().FindConsoleVariable(TEXT("atc.AircraftAnimation")));
	TestEqual(TEXT("on in VR BALANCED"), Settings->VRProfile.FindRef(TEXT("atc.AircraftAnimation")), FString(TEXT("1")));
	TestEqual(TEXT("on on the desktop"), Settings->DesktopProfile.FindRef(TEXT("atc.AircraftAnimation")), FString(TEXT("1")));
	TestFalse(TEXT("HIGH and PERFORMANCE leave it to BALANCED"), Settings->VRHighProfile.Contains(TEXT("atc.AircraftAnimation")) || Settings->VRPerformanceProfile.Contains(TEXT("atc.AircraftAnimation")));
	return true;
}

namespace ATCTest
{
	ATaxiRoute* MakeRoute(UWorld* World, const TArray<FVector>& Points);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCStopBarClearanceTest, "ATCSim.Visual.StopBarFollowsClearance", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCStopBarClearanceTest::RunTest(const FString& Parameters)
{
	// Phase 5 §4: the bar goes off only for an aircraft that has its clearance over it. A B738 taxis up to a holding point
	// (bar 30 m past the stop), waits there, is cleared after 3 s and goes over; a second bar beside its way stays on.
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false, TEXT("ATCStopBarTestWorld"));
	FWorldContext& Context = GEngine->CreateNewWorldContext(EWorldType::Game);
	Context.SetCurrentWorld(World);
	World->InitializeActorsForPlay(FURL());
	World->BeginPlay();
	if (!World->HasBegunPlay())
	{
		World->GetWorldSettings()->NotifyBeginPlay();
	}

	ATaxiRoute* Route = ATCTest::MakeRoute(World, { FVector(0, 0, 0), FVector(40000, 0, 0) });
	FTaxiStop HoldingPoint;
	HoldingPoint.Name = TEXT("Holding point 24");
	HoldingPoint.Distance = 20000.f;
	HoldingPoint.bRequiresClearance = true;
	Route->Stops = { HoldingPoint };
	Route->Rebuild();
	const FVector Bar(23000, 0, 0);
	const FVector Beside(23000, 6000, 0);

	UAircraftTypeData* Type = NewObject<UAircraftTypeData>();
	Type->WingspanM = 35.8f;
	Type->LengthM = 39.5f;
	Type->WheelbaseM = 15.6f;
	AATCAircraft* Aircraft = World->SpawnActor<AATCAircraft>(FVector::ZeroVector, FRotator::ZeroRotator);
	Aircraft->SetAircraftType(Type);
	Aircraft->Identity->Callsign = TEXT("TEST05");
	Aircraft->TaxiController->bKeepSeparation = false;
	Aircraft->PlaceOnRoute(Route, 0.f);
	TestTrue(TEXT("taxi starts"), Aircraft->TaxiController->StartTaxiBetween(Route, 0.f, -1.f));

	bool bOffBefore = false, bOffWaiting = false, bOffAfter = false, bBesideOff = false, bOnAgain = false, bHeld = false;
	float HeldFor = 0.f;
	const float Step = 1.f / 30.f;
	for (float Time = 0.f; Time < 300.f; Time += Step)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, Step);
		UTaxiControllerComponent* Taxi = Aircraft->TaxiController;
		const bool bOff = Taxi->IsClearedOver(Bar, 15000.f);
		bBesideOff |= Taxi->IsClearedOver(Beside, 15000.f);
		if (!bHeld)
		{
			if (Taxi->GetState() == ETaxiState::Holding)
			{
				bOffWaiting |= bOff;
				HeldFor += Step;
				if (HeldFor > 3.f)
				{
					bHeld = true;
					TestTrue(TEXT("clearance accepted"), Taxi->ContinueTaxi());
				}
			}
			else
			{
				bOffBefore |= bOff;
			}
		}
		else
		{
			bOffAfter |= bOff;
			// Its reference point more than 45 m past the bar (30 m, plus the 15 m it may be off): the bar no longer counts it
			if (Aircraft->Movement->Distance > 28500.f)
			{
				bOnAgain = !bOff;
				break;
			}
		}
	}
	TestFalse(TEXT("bar stays on while it taxis up to it without a clearance"), bOffBefore);
	TestFalse(TEXT("bar stays on while it waits at the holding point"), bOffWaiting);
	TestTrue(TEXT("bar goes off after the clearance"), bOffAfter);
	TestTrue(TEXT("bar counts it no more once it is 45 m past"), bOnAgain);
	TestFalse(TEXT("a bar beside its way stays on"), bBesideOff);

	GEngine->DestroyWorldContext(World);
	World->DestroyWorld(false);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCFixedScreenPercentageTest, "ATCSim.Visual.FixedScreenPercentage", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCFixedScreenPercentageTest::RunTest(const FString& Parameters)
{
	// Every render profile sets a fixed r.ScreenPercentage: the engine's automatic one (r.ScreenPercentage <= 0) went with
	// the desktop GPU hang in Nanite culling (6 of 14 runs, 0 of 32 with a fixed one; Phase 5 follow-up, 24-12-2026)
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	for (const TPair<const TCHAR*, const TMap<FString, FString>*>& Profile : { TPair<const TCHAR*, const TMap<FString, FString>*>(TEXT("desktop"), &Settings->DesktopProfile),
		TPair<const TCHAR*, const TMap<FString, FString>*>(TEXT("VR"), &Settings->VRProfile) })
	{
		const FString* Value = Profile.Value->Find(TEXT("r.ScreenPercentage"));
		TestTrue(FString::Printf(TEXT("%s profile sets r.ScreenPercentage"), Profile.Key), Value != nullptr);
		TestTrue(FString::Printf(TEXT("%s profile: fixed, between 50 and 100"), Profile.Key), Value && FCString::Atof(**Value) >= 50.f && FCString::Atof(**Value) <= 100.f);
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCEvenScreenPercentageTest, "ATCSim.Visual.EvenScreenPercentage", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCEvenScreenPercentageTest::RunTest(const FString& Parameters)
{
	// The desktop screen percentage gives an even view size on the usual screens (the engine: size * fraction in float,
	// rounded up): 62.5 % where that is even, else the nearest n/16 that is (1920x1080: 75 %); none for odd window sizes
	struct FCase { int32 Width, Height; float Expected; };
	for (const FCase& Case : { FCase{ 2560, 1440, 62.5f }, FCase{ 1920, 1080, 75.f }, FCase{ 3840, 2160, 62.5f }, FCase{ 3440, 1440, 62.5f }, FCase{ 1920, 1200, 62.5f }, FCase{ 1001, 999, 0.f } })
	{
		const float Percent = UAirportSubsystem::EvenScreenPercentage(Case.Width, Case.Height, 62.5f);
		TestEqual(FString::Printf(TEXT("%dx%d"), Case.Width, Case.Height), Percent, Case.Expected);
		if (Percent > 0.f)
		{
			// What the engine makes of it (FSceneRenderer::ApplyResolutionFraction)
			const float Fraction = Percent / 100.f;
			const int32 W = FMath::CeilToInt(Case.Width * Fraction), H = FMath::CeilToInt(Case.Height * Fraction);
			TestTrue(FString::Printf(TEXT("%dx%d renders at an even %dx%d"), Case.Width, Case.Height, W, H), W % 2 == 0 && H % 2 == 0);
		}
	}
	return true;
}
