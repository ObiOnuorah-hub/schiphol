// Phase 5 (23-12-2026): tests of the visual improvements. What they cost is measured in -game runs (Saved/Audit/Phase5_report),
// how they look in the screenshots of those runs.

#include "AirportLightsSubsystem.h"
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
	// The gear and fan animation: on in VR, off on the desktop (GPU crash with the desktop settings on the GTX 1080 Ti)
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	TestNotNull(TEXT("atc.AircraftAnimation exists"), IConsoleManager::Get().FindConsoleVariable(TEXT("atc.AircraftAnimation")));
	TestEqual(TEXT("on in VR BALANCED"), Settings->VRProfile.FindRef(TEXT("atc.AircraftAnimation")), FString(TEXT("1")));
	TestEqual(TEXT("off on the desktop"), Settings->DesktopProfile.FindRef(TEXT("atc.AircraftAnimation")), FString(TEXT("0")));
	TestFalse(TEXT("HIGH and PERFORMANCE leave it to BALANCED"), Settings->VRHighProfile.Contains(TEXT("atc.AircraftAnimation")) || Settings->VRPerformanceProfile.Contains(TEXT("atc.AircraftAnimation")));
	return true;
}
