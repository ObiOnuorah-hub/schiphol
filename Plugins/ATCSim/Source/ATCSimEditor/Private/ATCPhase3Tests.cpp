// Automation tests for Phase 3 (22-12-2026): runway management and weather operations. Wind on a runway, Schiphol's
// preference table in the Training mode (wind, time of day, visibility, peaks), the hard wind limits per runway condition
// and RESTRICTED, Training's stability (waiting times), visibility and LVP phases, rain and snow (braking, landing gap,
// taxi speed), the braking distance of the exit choice (B6) and a wet rollout. Same run as ATCSimTests.cpp.

#include "AircraftIdentityComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "RunwayOps.h"
#include "TaxiGraphData.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

namespace ATCTest
{
	// ATCSimTests.cpp
	UWorld* MakePlayWorld(const TCHAR* Name);
	void DestroyPlayWorld(UWorld* World);
	ATaxiRoute* MakeTaxiway(UWorld* World, const TArray<FVector>& Corners);
	// ATCFlightTests.cpp
	UAircraftTypeData* FleetType(const TCHAR* ICAO);
}

namespace ATCPhase3Test
{
	FRunwayChoiceInput Day(float WindFromDeg, float WindKt)
	{
		FRunwayChoiceInput In;
		In.WindFromDeg = WindFromDeg;
		In.WindKt = WindKt;
		return In;
	}

	FString PreferenceName(const FRunwayChoice& Choice)
	{
		const TArray<FRunwayPreference>& Table = GetDefault<UATCRunwayOpsSettings>()->Preferences;
		return Table.IsValidIndex(Choice.Preference) ? Table[Choice.Preference].Name : FString(TEXT("none"));
	}

	int32 Row(const TCHAR* Name)
	{
		return GetDefault<UATCRunwayOpsSettings>()->Preferences.IndexOfByPredicate([Name](const FRunwayPreference& Each) { return Each.Name == Name; });
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCWindComponentsTest, "ATCSim.Phase3.WindComponents", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Head-, tail- and crosswind on a runway; the true heading from the map when known, else its number x 10. */
bool FATCWindComponentsTest::RunTest(const FString& Parameters)
{
	const FRunwayWind Head = ATCRunwayOps::WindOn(270.f, 270.f, 10.f);
	TestTrue(TEXT("straight down 27: 10 kt headwind"), FMath::IsNearlyEqual(Head.HeadKt, 10.f, 0.01f) && Head.CrossKt < 0.01f);
	const FRunwayWind Tail = ATCRunwayOps::WindOn(270.f, 90.f, 10.f);
	TestTrue(TEXT("from 090 on 27: 10 kt tailwind"), FMath::IsNearlyEqual(Tail.TailKt, 10.f, 0.01f));
	const FRunwayWind Cross = ATCRunwayOps::WindOn(270.f, 360.f, 10.f);
	TestTrue(TEXT("from 360 on 27: 10 kt crosswind"), FMath::IsNearlyEqual(Cross.CrossKt, 10.f, 0.01f) && FMath::Abs(Cross.HeadKt) < 0.01f);
	const FRunwayWind Sixty = ATCRunwayOps::WindOn(180.f, 240.f, 12.f);
	TestTrue(TEXT("240/12 on 18R: 6 kt head, 10.4 kt cross"), FMath::IsNearlyEqual(Sixty.HeadKt, 6.f, 0.05f) && FMath::IsNearlyEqual(Sixty.CrossKt, 10.39f, 0.05f));

	FRunwayChoiceInput In;
	TestEqual(TEXT("no heading from the map: the number x 10"), ATCRunwayOps::HeadingOf(In, TEXT("18R")), 180.f);
	In.HeadingDeg.Add(TEXT("18R"), 183.2f);
	TestEqual(TEXT("the map's true heading"), ATCRunwayOps::HeadingOf(In, TEXT("18R")), 183.2f);
	TestTrue(TEXT("18R and 18C are parallel"), ATCRunwayOps::IsParallel(In, TEXT("18R"), TEXT("18C")));
	TestFalse(TEXT("18R and 36C are not (opposite ways)"), ATCRunwayOps::IsParallel(In, TEXT("18R"), TEXT("36C")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTrainingSelectionTest, "ATCSim.Phase3.TrainingSelection", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Training: the first preference of Schiphol's table (Aldersadvies 2010) that fits the period and visibility, within the
 * table's criteria (L1/S1 crosswind 15 kt, no tailwind).
 */
bool FATCTrainingSelectionTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase3Test;
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	const TArray<FRunwayPreference>& Table = Settings.Preferences;
	TestEqual(TEXT("the table: 8 day rows and 4 night rows"), Table.Num(), 12);

	// Calm: preference 1 (land 06, take off 36L)
	TestEqual(TEXT("calm: preference 1"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Day(0.f, 0.f), Settings)), FString(TEXT("1")));
	// South-west: 06 has tailwind, preference 2 (18R, 24)
	const FRunwayChoice SouthWest = ATCRunwayOps::ChooseTraining(Table, Day(240.f, 12.f), Settings);
	TestEqual(TEXT("240/12: preference 2"), PreferenceName(SouthWest), FString(TEXT("2")));
	TestTrue(TEXT("240/12: in the table"), SouthWest.bInTable && SouthWest.bWithinLimits);
	// North-east: preference 1 (06 headwind, 36L 13 kt crosswind)
	TestEqual(TEXT("060/15: preference 1"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Day(60.f, 15.f), Settings)), FString(TEXT("1")));
	// Strong west: 18R 25 kt crosswind, preference 4 (27, 24)
	TestEqual(TEXT("270/25: preference 4"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Day(270.f, 25.f), Settings)), FString(TEXT("4")));
	// Outside the daylight period: 1-4 are skipped, 5b (18R, 18L)
	FRunwayChoiceInput Dusk = Day(200.f, 10.f);
	Dusk.bDaylight = false;
	TestEqual(TEXT("200/10 outside daylight: preference 5b"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Dusk, Settings)), FString(TEXT("5b")));
	// Marginal visibility: 6a / 6b only
	FRunwayChoiceInput Marginal = Day(200.f, 10.f);
	Marginal.Visibility = EVisibilityClass::Marginal;
	TestEqual(TEXT("200/10 marginal visibility: preference 6b"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Marginal, Settings)), FString(TEXT("6b")));
	// Night (23-06): one runway each, table B
	FRunwayChoiceInput Night = Day(240.f, 12.f);
	Night.bNight = true;
	TestEqual(TEXT("240/12 at night: N2 (18R, 24)"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Night, Settings)), FString(TEXT("N2")));
	// A runway out of use: the next preference
	FRunwayChoiceInput Closed = Day(240.f, 12.f);
	Closed.Unavailable.Add(TEXT("24"));
	TestEqual(TEXT("240/12, 24 closed: preference 5b"), PreferenceName(ATCRunwayOps::ChooseTraining(Table, Closed, Settings)), FString(TEXT("5b")));

	// The local hour of the night table (CET / CEST)
	TestEqual(TEXT("1 July 12:00 UTC is 14:00 CEST"), ATCRunwayOps::LocalHour(FDateTime(2026, 7, 1, 12, 0, 0)), 14.f);
	TestEqual(TEXT("15 January 12:00 UTC is 13:00 CET"), ATCRunwayOps::LocalHour(FDateTime(2026, 1, 15, 12, 0, 0)), 13.f);
	TestEqual(TEXT("29 March 2026 00:30 UTC still CET"), ATCRunwayOps::LocalHour(FDateTime(2026, 3, 29, 0, 30, 0)), 1.5f);
	TestEqual(TEXT("29 March 2026 01:30 UTC CEST"), ATCRunwayOps::LocalHour(FDateTime(2026, 3, 29, 1, 30, 0)), 3.5f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCWindLimitsTest, "ATCSim.Phase3.WindLimits", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The hard limits per runway condition (assumptions, UATCRunwayOpsSettings), outside the table and RESTRICTED. */
bool FATCWindLimitsTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase3Test;
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	auto Within = [&Settings](float FromDeg, float Kt, ERunwayCondition Condition)
	{
		FRunwayChoiceInput In = Day(FromDeg, Kt);
		In.Condition = Condition;
		return ATCRunwayOps::WithinLimits({ TEXT("27") }, In, Settings);
	};
	TestTrue(TEXT("dry: 7 kt tailwind is within"), Within(90.f, 7.f, ERunwayCondition::Dry));
	TestFalse(TEXT("dry: 9 kt tailwind is not"), Within(90.f, 9.f, ERunwayCondition::Dry));
	TestFalse(TEXT("wet: 7 kt tailwind is not"), Within(90.f, 7.f, ERunwayCondition::Wet));
	TestFalse(TEXT("snow: 2 kt tailwind is not"), Within(90.f, 2.f, ERunwayCondition::Snow));
	TestTrue(TEXT("dry: 20 kt crosswind is within"), Within(360.f, 20.f, ERunwayCondition::Dry));
	TestFalse(TEXT("wet: 18 kt crosswind is not"), Within(360.f, 18.f, ERunwayCondition::Wet));
	TestFalse(TEXT("snow: 12 kt crosswind is not"), Within(360.f, 12.f, ERunwayCondition::Snow));

	// 18 kt from 120: no runway pair of the table within its criteria, the best within the hard limits (outside the table)
	const FRunwayChoice Outside = ATCRunwayOps::ChooseTraining(Settings.Preferences, Day(120.f, 18.f), Settings);
	TestTrue(TEXT("120/18: a choice"), Outside.Preference != INDEX_NONE);
	TestTrue(FString::Printf(TEXT("120/18: outside the table but within the limits (%s)"), *Outside.Why), !Outside.bInTable && Outside.bWithinLimits);
	// 45 kt from 315: nothing within the hard limits, RESTRICTED
	const FRunwayChoice Storm = ATCRunwayOps::ChooseTraining(Settings.Preferences, Day(315.f, 45.f), Settings);
	TestTrue(FString::Printf(TEXT("315/45: RESTRICTED (%s)"), *Storm.Why), Storm.Why.StartsWith(TEXT("RESTRICTED")) && !Storm.bWithinLimits);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPeakRunwaysTest, "ATCSim.Phase3.PeakRunways", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A peak: the row's second landing / takeoff runway where the wind allows; in LVP only parallel, in LVP D none. */
bool FATCPeakRunwaysTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase3Test;
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	FRunwayChoiceInput Peak = Day(200.f, 10.f);
	Peak.bArrivalPeak = Peak.bDeparturePeak = true;
	const FRunwayChoice Both = ATCRunwayOps::ChooseTraining(Settings.Preferences, Peak, Settings);
	TestEqual(TEXT("200/10 peak: preference 2"), PreferenceName(Both), FString(TEXT("2")));
	TestTrue(TEXT("200/10 peak: 18C lands too, 18L takes off too"), Both.bSecondArrival && Both.bSecondDeparture);
	// Off-peak: none of the second runways
	const FRunwayChoice Calm = ATCRunwayOps::ChooseTraining(Settings.Preferences, Day(200.f, 10.f), Settings);
	TestTrue(TEXT("200/10 off-peak: one landing and one takeoff runway"), !Calm.bSecondArrival && !Calm.bSecondDeparture);
	// LVP B (parallel only): 18R + 18C stays; LVP D: one each
	FRunwayChoiceInput Fog = Peak;
	Fog.Visibility = EVisibilityClass::Poor;
	Fog.Lvp = ELvpPhase::B;
	const FRunwayChoice LvpB = ATCRunwayOps::ChooseTraining(Settings.Preferences, Fog, Settings);
	TestTrue(FString::Printf(TEXT("LVP B peak: two parallel landing runways (%s)"), *LvpB.Why), LvpB.bSecondArrival);
	Fog.Lvp = ELvpPhase::D;
	const FRunwayChoice LvpD = ATCRunwayOps::ChooseTraining(Settings.Preferences, Fog, Settings);
	TestTrue(FString::Printf(TEXT("LVP D peak: one landing and one takeoff runway (%s)"), *LvpD.Why), LvpD.Preference != INDEX_NONE && !LvpD.bSecondArrival && !LvpD.bSecondDeparture);
	// The second landing runway only within its criteria (20 kt crosswind, no tailwind): 24 closed for 2 and 4 out of the way
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTrainingStabilityTest, "ATCSim.Phase3.TrainingStability", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Training does not flip: a better preference only after it has been better for BetterForMinutes and the one in use has had
 * KeepMinutes; out at once beyond the hard limits; outside the table's criteria for OutsideForMinutes: the table's best.
 */
bool FATCTrainingStabilityTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase3Test;
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	const TArray<FRunwayPreference>& Table = Settings.Preferences;
	const int32 Two = Row(TEXT("2"));
	const int32 One = Row(TEXT("1"));
	FRunwayHold Hold;
	Hold.Current = Two;
	Hold.Since = 0.f;

	// Calm from minute 1: preference 1 is better, but 2 stays for 30 minutes (and 1 must stay better 15 minutes)
	const FRunwayChoiceInput Calm = Day(0.f, 0.f);
	auto Step = [&](float Minute, const FRunwayChoiceInput& In)
	{
		const FRunwayChoice Best = ATCRunwayOps::ChooseTraining(Table, In, Settings);
		const FRunwayChoice Still = ATCRunwayOps::Check(Table, Hold.Current, In, Settings);
		return ATCRunwayOps::Stabilize(Table, Best, Still, Minute * 60.f, Hold, Settings);
	};
	TestEqual(TEXT("minute 1: 2 stays"), PreferenceName(Step(1.f, Calm)), FString(TEXT("2")));
	TestEqual(TEXT("minute 20: 2 stays (in use under 30 minutes)"), PreferenceName(Step(20.f, Calm)), FString(TEXT("2")));
	TestEqual(TEXT("minute 29: 2 stays"), PreferenceName(Step(29.f, Calm)), FString(TEXT("2")));
	const FRunwayChoice Changed = Step(30.5f, Calm);
	TestEqual(FString::Printf(TEXT("minute 30.5: preference 1 (%s)"), *Changed.Why), PreferenceName(Changed), FString(TEXT("1")));
	TestEqual(TEXT("the new one counts from now"), Hold.Since, 30.5f * 60.f);
	// A short calm spell does not count: better for less than 15 minutes, then the wind back
	Hold = FRunwayHold();
	Hold.Current = Two;
	Hold.Since = -3600.f;
	TestEqual(TEXT("calm 10 minutes: 2 stays"), PreferenceName(Step(10.f, Calm)), FString(TEXT("2")));
	TestEqual(TEXT("calm 20 minutes: 2 stays"), PreferenceName(Step(20.f, Calm)), FString(TEXT("2")));
	TestEqual(TEXT("south-west again: 2"), PreferenceName(Step(22.f, Day(240.f, 12.f))), FString(TEXT("2")));
	TestEqual(TEXT("the better one forgotten"), Hold.Better, int32(INDEX_NONE));
	// Beyond the hard limits: out at once (preference 1 with 15 kt from 240: 06 has 15 kt tailwind)
	Hold = FRunwayHold();
	Hold.Current = One;
	Hold.Since = 0.f;
	const FRunwayChoice Away = Step(1.f, Day(240.f, 15.f));
	TestEqual(FString::Printf(TEXT("06 with 15 kt tailwind: away at once (%s)"), *Away.Why), PreferenceName(Away), FString(TEXT("2")));
	// Outside the table's criteria (2 kt tailwind on 06, within the hard limits): it stays 5 minutes, then the table's best
	Hold = FRunwayHold();
	Hold.Current = One;
	Hold.Since = -3600.f;
	const FRunwayChoiceInput LightTail = Day(220.f, 3.f);
	TestEqual(TEXT("light tailwind: 1 stays for now"), PreferenceName(Step(0.f, LightTail)), FString(TEXT("1")));
	TestEqual(TEXT("light tailwind 4 minutes: 1 stays"), PreferenceName(Step(4.f, LightTail)), FString(TEXT("1")));
	TestEqual(TEXT("light tailwind 5.5 minutes: preference 2"), PreferenceName(Step(5.5f, LightTail)), FString(TEXT("2")));

	// A wobbling wind across a boundary of the table (a new value every 10 s for 2 hours: the first hour mostly south-west
	// 12 kt with calm spells, the second mostly calm with south-west gusts): the table's best on its own flips all the time,
	// the choice in use does not (at most one change per 30 minutes)
	Hold = FRunwayHold();
	FRandomStream Gusts(2212);
	int32 Changes = 0, RawChanges = 0;
	int32 Last = INDEX_NONE, LastRaw = INDEX_NONE;
	float LastChange = -1e6f, Shortest = 1e6f;
	for (float Minute = 0.f; Minute < 120.f; Minute += 1.f / 6.f)
	{
		const bool bSouthWest = Gusts.FRand() < (Minute < 60.f ? 0.75f : 0.25f);
		const FRunwayChoiceInput In = bSouthWest ? Day(Gusts.FRandRange(230.f, 250.f), Gusts.FRandRange(10.f, 14.f)) : Day(0.f, 0.f);
		const int32 Raw = ATCRunwayOps::ChooseTraining(Table, In, Settings).Preference;
		RawChanges += LastRaw != INDEX_NONE && Raw != LastRaw ? 1 : 0;
		LastRaw = Raw;
		const FRunwayChoice Use = Step(Minute, In);
		if (Use.Preference != Last)
		{
			if (Last != INDEX_NONE)
			{
				++Changes;
				Shortest = FMath::Min(Shortest, Minute - LastChange);
			}
			Last = Use.Preference;
			LastChange = Minute;
		}
	}
	AddInfo(FString::Printf(TEXT("wobbling wind, 2 hours: the table's best changed %d times, the one in use %d times (the shortest %.0f min apart)"), RawChanges, Changes, Changes > 1 ? Shortest : 0.f));
	TestTrue(FString::Printf(TEXT("the wobble crosses the boundary (%d)"), RawChanges), RawChanges >= 20);
	TestTrue(FString::Printf(TEXT("wobbling wind: at most 4 changes in 2 hours (%d)"), Changes), Changes <= 4);
	TestTrue(TEXT("wobbling wind: never two changes within 30 minutes"), Changes < 2 || Shortest >= 30.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCVisibilityPhasesTest, "ATCSim.Phase3.VisibilityPhases", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Visibility and LVP phases (Schiphol: reduced visibility under 5 km or a cloud base under 1000 ft; LVP under 1500 m and
 * 300 ft; phase B under 550 m, C 350 m, D 200 m), and fog in the traffic: LVP, a larger landing gap, slower taxiing.
 */
bool FATCVisibilityPhasesTest::RunTest(const FString& Parameters)
{
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	TestEqual(TEXT("10 km, 3000 ft: good"), ATCRunwayOps::VisibilityClass(10000.f, 3000.f, Settings), EVisibilityClass::Good);
	TestEqual(TEXT("4 km: marginal"), ATCRunwayOps::VisibilityClass(4000.f, 3000.f, Settings), EVisibilityClass::Marginal);
	TestEqual(TEXT("cloud base 800 ft: marginal"), ATCRunwayOps::VisibilityClass(10000.f, 800.f, Settings), EVisibilityClass::Marginal);
	TestEqual(TEXT("1 km: poor"), ATCRunwayOps::VisibilityClass(1000.f, 3000.f, Settings), EVisibilityClass::Poor);
	TestEqual(TEXT("5 km: no LVP"), ATCRunwayOps::LvpPhase(5000.f, 3000.f, Settings), ELvpPhase::None);
	TestEqual(TEXT("1200 m: LVP A"), ATCRunwayOps::LvpPhase(1200.f, 3000.f, Settings), ELvpPhase::A);
	TestEqual(TEXT("3 km under 250 ft: LVP A"), ATCRunwayOps::LvpPhase(3000.f, 250.f, Settings), ELvpPhase::A);
	TestEqual(TEXT("500 m: LVP B"), ATCRunwayOps::LvpPhase(500.f, 3000.f, Settings), ELvpPhase::B);
	TestEqual(TEXT("300 m: LVP C"), ATCRunwayOps::LvpPhase(300.f, 3000.f, Settings), ELvpPhase::C);
	TestEqual(TEXT("150 m: LVP D"), ATCRunwayOps::LvpPhase(150.f, 100.f, Settings), ELvpPhase::D);

	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimFogWorld"));
	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	if (TestNotNull(TEXT("traffic"), Traffic))
	{
		Traffic->UpdateWeatherOps();
		TestEqual(TEXT("clear: no LVP"), Traffic->Lvp, ELvpPhase::None);
		TestEqual(TEXT("clear: normal landing gap"), Traffic->WeatherLandingGapNM, 0.f);
		Traffic->VisibilityM = 300.f;
		Traffic->CloudBaseFt = 100.f;
		Traffic->UpdateWeatherOps();
		TestEqual(TEXT("fog 300 m: LVP C"), Traffic->Lvp, ELvpPhase::C);
		TestTrue(TEXT("fog 300 m: a larger landing gap than 5 NM"), Traffic->WeatherLandingGapNM > 5.f);
		TestTrue(TEXT("fog 300 m: taxiing slower"), Traffic->WeatherTaxiCapKt > 0.f && Traffic->WeatherTaxiCapKt < 20.f);
		Traffic->VisibilityM = 10000.f;
		Traffic->CloudBaseFt = 3000.f;
		Traffic->UpdateWeatherOps();
		TestEqual(TEXT("fog gone: no LVP"), Traffic->Lvp, ELvpPhase::None);
		TestEqual(TEXT("fog gone: taxiing normal"), Traffic->WeatherTaxiCapKt, 0.f);
	}
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRainSnowTest, "ATCSim.Phase3.RainSnow", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Rain makes the runways wet (less braking, lower wind limits), snow more so (larger landing gap). */
bool FATCRainSnowTest::RunTest(const FString& Parameters)
{
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	TestEqual(TEXT("dry"), ATCRunwayOps::Condition(false, 0.f, 0.f, 0.f, Settings), ERunwayCondition::Dry);
	TestEqual(TEXT("raining: wet"), ATCRunwayOps::Condition(false, 0.f, 0.f, 0.6f, Settings), ERunwayCondition::Wet);
	TestEqual(TEXT("puddles after the rain: wet"), ATCRunwayOps::Condition(false, 0.f, 0.5f, 0.f, Settings), ERunwayCondition::Wet);
	TestEqual(TEXT("snow lying: snow"), ATCRunwayOps::Condition(true, 0.3f, 0.f, 0.f, Settings), ERunwayCondition::Snow);
	TestTrue(TEXT("wet brakes less than dry, snow less than wet"), ATCRunwayOps::BrakingFactor(ERunwayCondition::Wet, Settings) < 1.f
		&& ATCRunwayOps::BrakingFactor(ERunwayCondition::Snow, Settings) < ATCRunwayOps::BrakingFactor(ERunwayCondition::Wet, Settings));
	TestTrue(TEXT("snow: a larger landing gap"), ATCRunwayOps::LandingGapNM(ELvpPhase::None, ERunwayCondition::Snow, Settings) > 5.f);
	TestEqual(TEXT("rain: no larger landing gap"), ATCRunwayOps::LandingGapNM(ELvpPhase::None, ERunwayCondition::Wet, Settings), 0.f);

	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimRainWorld"));
	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	if (TestNotNull(TEXT("traffic"), Traffic))
	{
		Traffic->RainRate = 0.7f;
		Traffic->UpdateWeatherOps();
		TestTrue(TEXT("rain: the runways wet"), Traffic->bWetRunway && Traffic->RunwayCondition == ERunwayCondition::Wet);
		TestTrue(TEXT("rain: braking down"), Traffic->BrakingFactor < 1.f);
		Traffic->RainRate = 0.f;
		Traffic->bSnowing = true;
		Traffic->SnowCover = 0.5f;
		Traffic->UpdateWeatherOps();
		TestEqual(TEXT("snow: snow"), Traffic->RunwayCondition, ERunwayCondition::Snow);
		TestTrue(TEXT("snow: landing gap up"), Traffic->WeatherLandingGapNM > 5.f);
	}
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCExitBrakingTest, "ATCSim.Phase3.ExitBraking", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * B6: the exit choice's braking distance (touchdown speed, braking for the type times the runway's grip, a few seconds
 * before the brakes work) and a wet rollout that needs more runway than a dry one, without harder braking.
 */
bool FATCExitBrakingTest::RunTest(const FString& Parameters)
{
	// 130 kt to 30 kt at 1.8 m/s2, 4 s first: 267.6 m + 1176.3 m
	const float Dry = ATCRunwayOps::StoppingDistanceCm(130.f, 30.f, 1.8f);
	TestTrue(FString::Printf(TEXT("130 to 30 kt at 1.8 m/s2: about 1444 m (%.0f)"), Dry / 100.f), FMath::IsNearlyEqual(Dry / 100.f, 1444.f, 3.f));
	const float Heavy = ATCRunwayOps::StoppingDistanceCm(145.f, 30.f, ATCRunwayOps::PlannedDecelMs2(true));
	TestTrue(TEXT("a heavy one at 145 kt needs more"), Heavy > Dry);
	const float Wet = ATCRunwayOps::StoppingDistanceCm(130.f, 30.f, 1.8f * GetDefault<UATCRunwayOpsSettings>()->WetBrakingFactor);
	TestTrue(TEXT("wet needs more"), Wet > Dry * 1.15f);
	TestTrue(TEXT("a right-angle exit (15 kt) needs more than a high-speed one (30 kt)"), ATCRunwayOps::StoppingDistanceCm(130.f, 15.f, 1.8f) > Dry);

	// A rollout on a long runway, dry and wet: where it gets below 80 kt, and the most braking felt
	UAircraftTypeData* Type = ATCTest::FleetType(TEXT("A320"));
	if (!TestNotNull(TEXT("A320"), Type))
	{
		return true;
	}
	IConsoleVariable* CrosswindShare = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.CrosswindShare"));
	const float SessionShare = CrosswindShare ? CrosswindShare->GetFloat() : 0.f;
	if (CrosswindShare)
	{
		CrosswindShare->Set(0.f);
	}
	float Below80[2] = { 0.f, 0.f };
	float MostBraking[2] = { 0.f, 0.f };
	for (int32 Wetness = 0; Wetness < 2; ++Wetness)
	{
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimWetRolloutWorld"));
		UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
		Traffic->RainRate = Wetness ? 0.8f : 0.f;
		Traffic->UpdateWeatherOps();
		ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(30000, 0, 0), FVector(42000, 12000, 0), FVector(42000, 60000, 0) });
		Route->SmoothEnds();
		Route->RunwayBeforeStartCm = 300000.f;
		Route->TouchdownFromEndCm = 40000.f;
		AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
		Aircraft->AircraftType = Type;
		Aircraft->Identity->Callsign = TEXT("KLM1234");
		Aircraft->FinishSpawning(FTransform::Identity);
		TWeakObjectPtr<AATCAircraft> Weak = Aircraft;
		Aircraft->StartLanding(Route, 0.f, -1.f, 30.f);
		const float Step = 1.f / 30.f;
		FVector Last = Aircraft->GetActorLocation(), DownAt = FVector::ZeroVector;
		float LastSpeed = 0.f, WindowSpeed = 0.f;
		bool bDown = false;
		for (float Time = 0.f; Time < 300.f && Weak.IsValid() && Aircraft->IsLanding(); Time += Step)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, Step);
			if (!Weak.IsValid())
			{
				break;
			}
			const FVector Place = Aircraft->GetActorLocation();
			const float Speed = FVector::Dist2D(Place, Last) / Step;
			Last = Place;
			if (!bDown && Aircraft->IsOnRunway())
			{
				bDown = true;
				DownAt = Place;
				WindowSpeed = Speed;
			}
			if (bDown)
			{
				if (FMath::Fmod(Time, 0.5f) < Step)
				{
					MostBraking[Wetness] = FMath::Max(MostBraking[Wetness], (WindowSpeed - Speed) / 0.5f);
					WindowSpeed = Speed;
				}
				if (Below80[Wetness] <= 0.f && Speed < 80.f * ATCUnits::KnotsToCms && LastSpeed >= 80.f * ATCUnits::KnotsToCms)
				{
					Below80[Wetness] = FVector::Dist2D(Place, DownAt) / 100.f;
				}
			}
			LastSpeed = Speed;
		}
		if (Weak.IsValid())
		{
			const FRolloutStats& Roll = Aircraft->RolloutStats;
			AddInfo(FString::Printf(TEXT("%s: touchdown %.0f kt, 80 kt after %.0f m (%.0f s), turn-off after %.0f s at %.0f kt, braking x%.2f, most %.2f m/s2"),
				Wetness ? TEXT("wet") : TEXT("dry"), Roll.TouchdownKt, Below80[Wetness], Roll.At80Kt - Roll.TouchdownAt, Roll.TurnOffAt - Roll.TouchdownAt,
				Roll.TurnOffKt, Roll.BrakingFactor, MostBraking[Wetness] / 100.f));
		}
		ATCTest::DestroyPlayWorld(World);
	}
	if (CrosswindShare)
	{
		CrosswindShare->Set(SessionShare);
	}
	TestTrue(TEXT("both through 80 kt"), Below80[0] > 0.f && Below80[1] > 0.f);
	TestTrue(FString::Printf(TEXT("wet: more runway to 80 kt (%.0f m dry, %.0f m wet)"), Below80[0], Below80[1]), Below80[1] > Below80[0] * 1.1f);
	TestTrue(FString::Printf(TEXT("wet: no harder braking (%.2f dry, %.2f wet m/s2)"), MostBraking[0] / 100.f, MostBraking[1] / 100.f), MostBraking[1] <= MostBraking[0] + 10.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCDualArrivalSafetyTest, "ATCSim.Phase3.DualArrivalSafety", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The dual-arrival demonstration (land 18R + 36C, depart 24 + 18L): a departure whose climb-out comes within 2 km of a final
 * waits while a landing is on that final (ATrafficDirector::DeparturePathToFinalM). 18L's climb-out (south) runs 1.5 km from
 * the 36C final (from the south); with 18C landing (from the north) there is no such conflict.
 */
bool FATCDualArrivalSafetyTest::RunTest(const FString& Parameters)
{
	UTaxiGraphData* Graph = NewObject<UTaxiGraphData>();
	auto AddRunway = [Graph](const TCHAR* A, const TCHAR* B, const FVector& From, const FVector& To)
	{
		FTaxiGraphRunway& Runway = Graph->Runways.AddDefaulted_GetRef();
		Runway.EndA = A;
		Runway.EndB = B;
		Runway.A = From;
		Runway.B = To;
	};
	// Y north, X east: 36C/18C at x 0, 36R/18L 1.5 km east, both 3.3 km long; 09/27 far to the north-east
	AddRunway(TEXT("36C"), TEXT("18C"), FVector(0, 0, 0), FVector(0, 330000, 0));
	AddRunway(TEXT("36R"), TEXT("18L"), FVector(150000, 0, 0), FVector(150000, 330000, 0));
	AddRunway(TEXT("09"), TEXT("27"), FVector(800000, 900000, 0), FVector(1140000, 900000, 0));
	const float Opposite = ATrafficDirector::DeparturePathToFinalM(Graph, TEXT("18L"), TEXT("36C"));
	TestTrue(FString::Printf(TEXT("18L climb-out against the 36C final: %.0f m, under 2 km"), Opposite), Opposite < 2000.f);
	const float SameWay = ATrafficDirector::DeparturePathToFinalM(Graph, TEXT("18L"), TEXT("18C"));
	TestTrue(FString::Printf(TEXT("18L climb-out with 18C landing: %.0f m, no conflict"), SameWay), SameWay > 2000.f);
	TestTrue(TEXT("a runway far away: no conflict"), ATrafficDirector::DeparturePathToFinalM(Graph, TEXT("27"), TEXT("36C")) > 2000.f);
	TestTrue(TEXT("its own runway: not this check"), ATrafficDirector::DeparturePathToFinalM(Graph, TEXT("18C"), TEXT("36C")) > 1e6f);

	// The demonstration is offered with a warning and the safer alternative (preference 2, land 18R + 18C)
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	FRunwayChoiceInput Calm;
	Calm.WindKt = 0.f;
	Calm.bArrivalPeak = Calm.bDeparturePeak = true;
	const int32 Two = Settings.Preferences.IndexOfByPredicate([](const FRunwayPreference& Each) { return Each.Name == TEXT("2"); });
	const FRunwayChoice Safer = ATCRunwayOps::Check(Settings.Preferences, Two, Calm, Settings);
	TestTrue(TEXT("the safer alternative (preference 2 peak) is in the table in calm wind"), Safer.bInTable && Safer.bSecondArrival);
	return true;
}
