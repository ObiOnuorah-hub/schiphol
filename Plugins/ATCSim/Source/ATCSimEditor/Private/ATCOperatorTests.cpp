// Tests of the operator station (ATCOperator): keys, time, weather, registrations, save files. The live parts (panel,
// scenarios, events) are tested in a -game run with ATC.Op (see Docs/OperatorQA.md).

#include "ATCOperatorTypes.h"
#include "OperatorSaveGame.h"
#include "OperatorSettings.h"
#include "TaxiPlanner.h"
#include "TaxiGraphData.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorKeysTest, "ATCSim.Operator.Keys", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorKeysTest::RunTest(const FString& Parameters)
{
	const TArray<FOperatorKeyBinding> Defaults = ATCOperator::DefaultBindings();
	TestEqual(TEXT("one key for every action"), Defaults.Num(), int32(EOperatorAction::Count));
	TestEqual(TEXT("the spec's keys have no conflicts"), ATCOperator::FindConflicts(Defaults).Num(), 0);
	auto Find = [&Defaults](EOperatorAction Action) -> FString
	{
		const FOperatorKeyBinding* Binding = Defaults.FindByPredicate([Action](const FOperatorKeyBinding& B) { return B.Action == Action; });
		return Binding ? Binding->ToText() : FString();
	};
	TestEqual(TEXT("F1 panel"), Find(EOperatorAction::TogglePanel), FString(TEXT("F1")));
	TestEqual(TEXT("F7 pause"), Find(EOperatorAction::Pause), FString(TEXT("F7")));
	TestEqual(TEXT("F11 save"), Find(EOperatorAction::Save), FString(TEXT("F11")));
	TestEqual(TEXT("CTRL+4 thunderstorm"), Find(EOperatorAction::WeatherStorm), FString(TEXT("CTRL+4")));
	TestEqual(TEXT("CTRL+R randomize"), Find(EOperatorAction::Randomize), FString(TEXT("CTRL+R")));
	TestEqual(TEXT("ALT+2 pigeon"), Find(EOperatorAction::EggPigeon), FString(TEXT("ALT+2")));

	// A duplicate chord, a missing key, a reserved key and an action without a key are all found
	TArray<FOperatorKeyBinding> Bad = Defaults;
	Bad[1].Key = Bad[0].Key;
	Bad[1].bCtrl = Bad[0].bCtrl;
	Bad[1].bAlt = Bad[0].bAlt;
	Bad[1].bShift = Bad[0].bShift;
	TestTrue(TEXT("same chord twice"), ATCOperator::FindConflicts(Bad).Num() > 0);
	Bad = Defaults;
	Bad[2].Key = EKeys::Escape;
	Bad[2].bCtrl = Bad[2].bAlt = Bad[2].bShift = false;
	TestTrue(TEXT("Escape is reserved"), ATCOperator::FindConflicts(Bad).Num() > 0);
	Bad = Defaults;
	Bad[3].Key = FKey();
	TestTrue(TEXT("no key"), ATCOperator::FindConflicts(Bad).Num() > 0);
	Bad = Defaults;
	Bad.RemoveAt(4);
	TestTrue(TEXT("an action without a key"), ATCOperator::FindConflicts(Bad).Num() > 0);
	// CTRL+1 and 1 alone are different chords (1 alone is a camera preset)
	FOperatorKeyBinding CtrlOne;
	CtrlOne.Key = EKeys::One;
	CtrlOne.bCtrl = true;
	FOperatorKeyBinding One;
	One.Key = EKeys::One;
	TestFalse(TEXT("CTRL+1 is not 1"), CtrlOne.SameChord(One));
	// The settings give the defaults when nothing is set
	TestEqual(TEXT("settings bindings"), GetDefault<UATCOperatorSettings>()->GetBindings().Num(), int32(EOperatorAction::Count));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorTimeTest, "ATCSim.Operator.LocalTime", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorTimeTest::RunTest(const FString& Parameters)
{
	// CET in winter, CEST in summer; the change at 01:00 UTC on the last Sundays of March and October (2026: 29 March, 25 October)
	TestEqual(TEXT("January CET"), ATCOperator::LocalOffsetHours(FDateTime(2026, 1, 15, 12)), 1);
	TestEqual(TEXT("July CEST"), ATCOperator::LocalOffsetHours(FDateTime(2026, 7, 15, 12)), 2);
	TestEqual(TEXT("29 March 00:59Z"), ATCOperator::LocalOffsetHours(FDateTime(2026, 3, 29, 0, 59)), 1);
	TestEqual(TEXT("29 March 01:00Z"), ATCOperator::LocalOffsetHours(FDateTime(2026, 3, 29, 1, 0)), 2);
	TestEqual(TEXT("25 October 00:59Z"), ATCOperator::LocalOffsetHours(FDateTime(2026, 10, 25, 0, 59)), 2);
	TestEqual(TEXT("25 October 01:00Z"), ATCOperator::LocalOffsetHours(FDateTime(2026, 10, 25, 1, 0)), 1);
	TestEqual(TEXT("2027: 28 March 01:00Z"), ATCOperator::LocalOffsetHours(FDateTime(2027, 3, 28, 1, 0)), 2);
	TestEqual(TEXT("22 December"), ATCOperator::LocalOffsetHours(FDateTime(2026, 12, 22, 18)), 1);
	TestEqual(TEXT("seasons"), ATCOperator::SeasonOf(1) + ATCOperator::SeasonOf(4) + ATCOperator::SeasonOf(7) + ATCOperator::SeasonOf(10) + ATCOperator::SeasonOf(12),
		FString(TEXT("WinterSpringSummerAutumnWinter")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorWeatherTest, "ATCSim.Operator.Weather", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorWeatherTest::RunTest(const FString& Parameters)
{
	FWeatherState Base;
	Base.WindDirectionDeg = 230.f;
	Base.WindSpeedKt = 12.f;
	const FWeatherState Clear = ATCOperator::MakeWeather(EOperatorWeather::Clear, Base);
	const FWeatherState Rain = ATCOperator::MakeWeather(EOperatorWeather::Rain, Base);
	const FWeatherState Fog = ATCOperator::MakeWeather(EOperatorWeather::Fog, Base);
	const FWeatherState Storm = ATCOperator::MakeWeather(EOperatorWeather::Thunderstorm, Base);
	const FWeatherState Snow = ATCOperator::MakeWeather(EOperatorWeather::Snow, Base);
	TestTrue(TEXT("clear: no precipitation, far"), Clear.Precipitation == EPrecipitationType::None && Clear.VisibilityM >= 10000.f);
	TestTrue(TEXT("rain falls"), Rain.Precipitation == EPrecipitationType::Rain && Rain.PrecipitationRate > 0.f && Rain.Wetness > 0.5f);
	TestTrue(TEXT("fog: under 1 km, light wind"), Fog.VisibilityM < 1000.f && Fog.WindSpeedKt <= 4.f);
	TestTrue(TEXT("thunderstorm: heavy rain, strong wind"), Storm.Precipitation == EPrecipitationType::Rain && Storm.PrecipitationRate >= 1.f && Storm.WindSpeedKt >= 25.f);
	TestTrue(TEXT("snow falls and lies"), Snow.Precipitation == EPrecipitationType::Snow && Snow.SnowCover > 0.f);
	TestEqual(TEXT("the wind direction stays"), Rain.WindDirectionDeg, 230.f);
	TestEqual(TEXT("the wind speed stays (rain)"), Rain.WindSpeedKt, 12.f);

	// Random weather fits the season, 2000 draws
	FRandomStream Random(42);
	int32 SnowOutOfWinter = 0, FogInAfternoon = 0, StormAtNight = 0, BadHour = 0, BadWind = 0, Snows = 0;
	for (int32 Draw = 0; Draw < 2000; ++Draw)
	{
		const FOperatorWeatherSettings W = ATCOperator::RandomWeather(Random);
		const bool bWinter = ATCOperator::SeasonOf(W.Month) == TEXT("Winter");
		SnowOutOfWinter += W.Preset == EOperatorWeather::Snow && !bWinter;
		Snows += W.Preset == EOperatorWeather::Snow;
		FogInAfternoon += W.Preset == EOperatorWeather::Fog && W.LocalHour > 11.f;
		StormAtNight += W.Preset == EOperatorWeather::Thunderstorm && (W.LocalHour < 12.f || W.LocalHour > 20.f);
		BadHour += W.LocalHour < 0.f || W.LocalHour >= 24.f;
		BadWind += W.WindFromDeg < 0.f || W.WindFromDeg > 360.f || W.WindKt < 0.f;
		if (W.Preset == EOperatorWeather::Snow && W.TemperatureC > 2.f)
		{
			AddError(FString::Printf(TEXT("snow at %.1f C"), W.TemperatureC));
		}
	}
	TestEqual(TEXT("snow only in winter"), SnowOutOfWinter, 0);
	TestTrue(TEXT("snow does happen in winter"), Snows > 0);
	TestEqual(TEXT("fog only in the morning"), FogInAfternoon, 0);
	TestEqual(TEXT("thunderstorms in the afternoon"), StormAtNight, 0);
	TestEqual(TEXT("hours 0-24"), BadHour, 0);
	TestEqual(TEXT("wind in range"), BadWind, 0);

	// The panel's sliders: rain or snow by the preset, the numbers through
	FOperatorWeatherSettings Settings;
	Settings.Preset = EOperatorWeather::Snow;
	Settings.Precipitation = 0.5f;
	Settings.VisibilityM = 1200.f;
	Settings.WindFromDeg = 270.f;
	Settings.WindKt = 18.f;
	const FWeatherState FromSliders = ATCOperator::MakeWeather(Settings);
	TestTrue(TEXT("sliders: snow"), FromSliders.Precipitation == EPrecipitationType::Snow);
	TestEqual(TEXT("sliders: visibility"), FromSliders.VisibilityM, 1200.f);
	TestEqual(TEXT("sliders: wind"), FromSliders.WindSpeedKt, 18.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorNamesTest, "ATCSim.Operator.Names", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorNamesTest::RunTest(const FString& Parameters)
{
	const FString Klm = ATCOperator::RegistrationFor(TEXT("KLM1234"), TEXT("B738"));
	TestTrue(TEXT("KLM 737 is PH-BX.") , Klm.StartsWith(TEXT("PH-BX")) && Klm.Len() == 6);
	TestEqual(TEXT("the same every time"), ATCOperator::RegistrationFor(TEXT("KLM1234"), TEXT("B738")), Klm);
	TestTrue(TEXT("Lufthansa is D-"), ATCOperator::RegistrationFor(TEXT("DLH4AB"), TEXT("A320")).StartsWith(TEXT("D-")));
	TestTrue(TEXT("Delta is N"), ATCOperator::RegistrationFor(TEXT("DAL47"), TEXT("A333")).StartsWith(TEXT("N")));
	TestEqual(TEXT("stand tag"), ATCOperator::StandTagName(TEXT("D57")), FString(TEXT("Stand.EHAM.D57")));
	TestEqual(TEXT("a full tag stays"), ATCOperator::StandTagName(TEXT("Stand.EHAM.F4")), FString(TEXT("Stand.EHAM.F4")));
	for (int32 Index = 1; Index <= 8; ++Index)
	{
		const FOperatorScenarioConfig Config = ATCOperator::DefaultScenario(EOperatorScenario(Index));
		TestTrue(FString::Printf(TEXT("scenario %d has a name"), Index), FCString::Strlen(ATCOperator::ScenarioName(EOperatorScenario(Index))) > 0);
		TestTrue(FString::Printf(TEXT("scenario %d is itself"), Index), Config.Scenario == EOperatorScenario(Index));
		TestFalse(FString::Printf(TEXT("scenario %d has a stand"), Index), Config.Stand.IsEmpty());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorSaveTest, "ATCSim.Operator.SaveVersion", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorSaveTest::RunTest(const FString& Parameters)
{
	UOperatorSaveGame* Save = NewObject<UOperatorSaveGame>();
	FString Why;
	TestTrue(TEXT("this version loads"), Save->Upgrade(Why));
	Save->Version = UOperatorSaveGame::CurrentVersion + 1;
	TestFalse(TEXT("a newer file is refused"), Save->Upgrade(Why));
	TestFalse(TEXT("with a reason"), Why.IsEmpty());
	Save->Version = 0;
	TestFalse(TEXT("version 0 is refused"), Save->Upgrade(Why));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorAvoidTest, "ATCSim.Operator.AvoidedTaxiways", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorAvoidTest::RunTest(const FString& Parameters)
{
	// The set the planner reads (an alternative route event, a scenario's "avoid taxiways"): it starts empty and can be cleared
	TSet<FName>& Avoided = ATCTaxiPlanner::AvoidedTaxiways();
	const TSet<FName> Before = Avoided;
	Avoided.Reset();
	// One straight 500 m edge of taxiway A, driven both ways
	UTaxiGraphData* Graph = NewObject<UTaxiGraphData>();
	Graph->Nodes.AddDefaulted(2);
	Graph->Nodes[0].Location = FVector(0, 0, 0);
	Graph->Nodes[1].Location = FVector(50000, 0, 0);
	FTaxiGraphEdge& Edge = Graph->Edges.AddDefaulted_GetRef();
	Edge.A = 0;
	Edge.B = 1;
	Edge.Points = { Graph->Nodes[0].Location, Graph->Nodes[1].Location };
	Edge.LengthCm = 50000.f;
	Edge.Taxiway = TEXT("A");
	Edge.TangentA = Edge.TangentB = FVector2D(1, 0);
	Graph->Nodes[0].Edges.Add(0);
	Graph->Nodes[1].Edges.Add(0);
	FTaxiPlanRequest Request;
	Request.bKeepRight = false;
	const TSet<int32> NoLeadIn;
	const float Normal = ATCTaxiPlanner::StepCost(*Graph, Request, 0, false, NoLeadIn);
	Avoided.Add(TEXT("B"));
	TestEqual(TEXT("another taxiway avoided: the same cost"), ATCTaxiPlanner::StepCost(*Graph, Request, 0, false, NoLeadIn), Normal);
	Avoided.Add(TEXT("A"));
	const float Avoiding = ATCTaxiPlanner::StepCost(*Graph, Request, 0, false, NoLeadIn);
	TestTrue(FString::Printf(TEXT("taxiway A avoided: 25 times the cost (%.0f -> %.0f)"), Normal, Avoiding), Normal > 0.f && FMath::IsNearlyEqual(Avoiding / Normal, 25.f, 0.01f));
	Avoided.Reset();
	TestEqual(TEXT("cleared: the normal cost again"), ATCTaxiPlanner::StepCost(*Graph, Request, 0, false, NoLeadIn), Normal);
	Avoided = Before;
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorScenarioDefaultsTest, "ATCSim.Operator.ScenarioDefaults", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorScenarioDefaultsTest::RunTest(const FString& Parameters)
{
	// Every scenario has a name and a set-up the panel can show; the ones with an aircraft of their own have a stand
	for (int32 Index = 1; Index <= 8; ++Index)
	{
		const EOperatorScenario Scenario = EOperatorScenario(Index);
		const FOperatorScenarioConfig Config = ATCOperator::DefaultScenario(Scenario);
		const FString Name = ATCOperator::ScenarioName(Scenario);
		TestEqual(FString::Printf(TEXT("%s: its own scenario"), *Name), int32(Config.Scenario), Index);
		TestFalse(FString::Printf(TEXT("scenario %d has a name"), Index), Name.IsEmpty() || Name == TEXT("None"));
		TestTrue(FString::Printf(TEXT("%s: start delay 0-120 s"), *Name), Config.StartDelaySeconds >= 0.f && Config.StartDelaySeconds <= 120.f);
		if (Scenario != EOperatorScenario::PeakHour)
		{
			TestEqual(FString::Printf(TEXT("%s: stand tag"), *Name), ATCOperator::StandTagName(Config.Stand), FString(TEXT("Stand.EHAM.D57")));
		}
	}
	// The crossing picks its own runway (one that may be used now and whose way crosses one); the peak hour is busy
	TestTrue(TEXT("runway crossing: runway picked by the scenario"), ATCOperator::DefaultScenario(EOperatorScenario::RunwayCrossing).Runway.IsEmpty());
	TestTrue(TEXT("peak hour: busy"), ATCOperator::DefaultScenario(EOperatorScenario::PeakHour).Density == EOperatorDensity::Busy);
	TestEqual(TEXT("emergency: 18R"), ATCOperator::DefaultScenario(EOperatorScenario::Emergency).Runway, FString(TEXT("18R")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperatorWeatherPresetsTest, "ATCSim.Operator.WeatherPresets", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCOperatorWeatherPresetsTest::RunTest(const FString& Parameters)
{
	// Every preset gives weather in range, whatever wind it starts from
	FWeatherState Base;
	for (const float Wind : { 0.f, 12.f, 40.f })
	{
		Base.WindSpeedKt = Wind;
		Base.WindDirectionDeg = 240.f;
		for (int32 Index = 0; Index < 6; ++Index)
		{
			const EOperatorWeather Preset = EOperatorWeather(Index);
			const FWeatherState W = ATCOperator::MakeWeather(Preset, Base);
			const FString Name = FString::Printf(TEXT("%s from %.0f kt"), ATCOperator::WeatherName(Preset), Wind);
			TestTrue(Name + TEXT(": visibility 50 m - 100 km"), W.VisibilityM >= 50.f && W.VisibilityM <= 100000.f);
			TestTrue(Name + TEXT(": clouds 0-1"), W.CloudCoverage >= 0.f && W.CloudCoverage <= 1.f);
			TestTrue(Name + TEXT(": wetness and snow 0-1"), W.Wetness >= 0.f && W.Wetness <= 1.f && W.SnowCover >= 0.f && W.SnowCover <= 1.f);
			TestTrue(Name + TEXT(": wind 0-60 kt"), W.WindSpeedKt >= 0.f && W.WindSpeedKt <= 60.f);
			TestTrue(Name + TEXT(": precipitation only with rain or snow"), (W.Precipitation == EPrecipitationType::None) == (W.PrecipitationRate <= 0.f));
		}
	}
	return true;
}
