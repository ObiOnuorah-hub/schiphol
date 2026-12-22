// Automation tests for how flights leave, land and taxi: destinations and departures, rotation by type, wake separation,
// the main gear as pivot, the lights. Same run as ATCSimTests.cpp (Automation RunTests ATCSim).

#include "AircraftIdentityComponent.h"
#include "AircraftLightsComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCFlightPlan.h"
#include "GroundServiceSubsystem.h"
#include "GroundVehicle.h"
#include "PoliceHelicopter.h"
#include "ATCUnits.h"
#include "PushbackControllerComponent.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"

namespace ATCTest
{
	// ATCSimTests.cpp
	UWorld* MakePlayWorld(const TCHAR* Name);
	void DestroyPlayWorld(UWorld* World);
	ATaxiRoute* MakeTaxiway(UWorld* World, const TArray<FVector>& Corners);

	UAircraftTypeData* FleetType(const TCHAR* ICAO)
	{
		return LoadObject<UAircraftTypeData>(nullptr, *FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), ICAO, ICAO, ICAO));
	}

	bool IsBetween(float Degrees, float From, float To)
	{
		return Degrees >= From && Degrees <= To;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCDeparturesTest, "ATCSim.Aircraft.Departures", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Every airline of the traffic goes somewhere, and leaves Schiphol in the direction of that part of the world; 70 % straight
 * there, 30 % over another departure; KLM in all directions. From 24 to the east a left turn, from the Polderbaan a right one.
 */
bool FATCDeparturesTest::RunTest(const FString& Parameters)
{
	TestEqual(TEXT("great circle to New York"), FATCFlightPlan::GreatCircleCourse(52.31, 4.76, 40.64, -73.78), 291.f, 2.f);   // the shortest way
	TestEqual(TEXT("great circle to Dubai"), FATCFlightPlan::GreatCircleCourse(52.31, 4.76, 25.25, 55.36), 105.5f, 1.f);

	const UAircraftTypeData* Wide = ATCTest::FleetType(TEXT("B789"));
	const UAircraftTypeData* Narrow = ATCTest::FleetType(TEXT("A320"));
	const UAircraftTypeData* Freighter = ATCTest::FleetType(TEXT("B744"));
	if (!TestNotNull(TEXT("787-9"), Wide) || !TestNotNull(TEXT("A320"), Narrow) || !TestNotNull(TEXT("747F"), Freighter))
	{
		return false;
	}

	// The directions of the user's table
	struct FExpected
	{
		const TCHAR* Airline;
		const UAircraftTypeData* Type;
		float From, To;
	};
	const FExpected Table[] = { { TEXT("QTR"), Wide, 112.f, 145.f }, { TEXT("UAE"), Wide, 112.f, 145.f }, { TEXT("ETD"), Wide, 112.f, 145.f }, { TEXT("THY"), Narrow, 112.f, 145.f },
		{ TEXT("AAL"), Wide, 265.f, 318.f }, { TEXT("DAL"), Wide, 265.f, 318.f }, { TEXT("UAL"), Wide, 265.f, 318.f }, { TEXT("TSC"), Wide, 295.f, 318.f }, { TEXT("LAN"), Wide, 212.f, 248.f },
		{ TEXT("CPA"), Wide, 55.f, 100.f }, { TEXT("EVA"), Wide, 55.f, 100.f }, { TEXT("CAL"), Wide, 55.f, 100.f }, { TEXT("SIA"), Wide, 110.f, 135.f }, { TEXT("HVN"), Wide, 90.f, 135.f },
		{ TEXT("AZG"), Freighter, 90.f, 145.f }, { TEXT("UPS"), Freighter, 265.f, 318.f } };
	for (const FExpected& Row : Table)
	{
		for (int32 Number = 100; Number < 160; ++Number)
		{
			const FATCDestination To = FATCFlightPlan::Destination(FString::Printf(TEXT("%s%d"), Row.Airline, Number), Row.Type);
			if (!TestTrue(*FString::Printf(TEXT("%s%d to %s leaves %.0f, between %.0f and %.0f"), Row.Airline, Number, *To.City, To.OutboundDeg, Row.From, Row.To),
				ATCTest::IsBetween(To.OutboundDeg, Row.From, Row.To)))
			{
				break;
			}
		}
	}

	// Nobody in the traffic is without a destination
	if (const UTrafficMixData* Mix = LoadObject<UTrafficMixData>(nullptr, TEXT("/Game/Airports/EHAM/Data/DA_TrafficMix_EHAM.DA_TrafficMix_EHAM")))
	{
		for (const FTrafficMixEntry& Entry : Mix->Entries)
		{
			const UAircraftTypeData* Type = Entry.Type.LoadSynchronous();
			for (const FString& Airline : Entry.Airlines)
			{
				TestTrue(*FString::Printf(TEXT("%s has destinations"), *Airline), FATCFlightPlan::DestinationsOf(Airline, Type && Type->AerodromeCode >= EAerodromeCode::E).Num() > 0);
				TestFalse(*FString::Printf(TEXT("%s is found on the globe"), *Airline), FATCFlightPlan::Destination(Airline + TEXT("123"), Type).City.IsEmpty());
			}
		}
	}

	// 70 / 30, and the side it turns to
	int32 Alternatives = 0, LeftFrom24 = 0, RightFromPolderbaan = 0, LeftToAmerica = 0;
	TSet<FString> KLMExits;
	const int32 Flights = 300;
	for (int32 Number = 0; Number < Flights; ++Number)
	{
		const FString Dubai = FString::Printf(TEXT("UAE%d"), 100 + Number);
		const FATCDeparture From24 = FATCFlightPlan::Departure(Dubai, Wide, TEXT("24"), 238.f);
		const FATCDeparture Polderbaan = FATCFlightPlan::Departure(Dubai, Wide, TEXT("36L"), 3.f);
		const FATCDeparture America = FATCFlightPlan::Departure(FString::Printf(TEXT("DAL%d"), 100 + Number), Wide, TEXT("36L"), 3.f);
		Alternatives += From24.bAlternative ? 1 : 0;
		LeftFrom24 += From24.Legs.Num() > 0 && FRotator::NormalizeAxis(From24.Legs[0].TrackDeg - 238.f) < 0.f ? 1 : 0;
		RightFromPolderbaan += Polderbaan.Legs.Num() > 0 && FRotator::NormalizeAxis(Polderbaan.Legs[0].TrackDeg - 3.f) > 0.f ? 1 : 0;
		LeftToAmerica += America.Legs.Num() > 0 && FRotator::NormalizeAxis(America.Legs[0].TrackDeg - 3.f) < 0.f ? 1 : 0;
		KLMExits.Add(FATCFlightPlan::Departure(FString::Printf(TEXT("KLM%d"), 100 + Number), Wide, TEXT("24"), 238.f).Exit);
		TestTrue(TEXT("ends on the course to its destination"), From24.Legs.Num() > 0 && FMath::Abs(FRotator::NormalizeAxis(From24.Legs.Last().TrackDeg - From24.OutboundDeg)) < 1.f);
	}
	AddInfo(FString::Printf(TEXT("%d flights: %d alternative, 24 to Dubai %d left, Polderbaan to Dubai %d right, to America %d left, KLM over %d exits"),
		Flights, Alternatives, LeftFrom24, RightFromPolderbaan, LeftToAmerica, KLMExits.Num()));
	TestTrue(TEXT("about 30 % over another departure"), Alternatives > 0.22f * Flights && Alternatives < 0.38f * Flights);
	TestTrue(TEXT("24 to the Middle East: left"), LeftFrom24 > 0.95f * Flights);
	TestTrue(TEXT("Polderbaan to the Middle East: right"), RightFromPolderbaan > 0.95f * Flights);
	TestTrue(TEXT("Polderbaan to America: left"), LeftToAmerica > 0.95f * Flights);
	TestTrue(TEXT("KLM goes in all directions"), KLMExits.Num() >= 6);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTakeoffTest, "ATCSim.Aircraft.TakeoffByType", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Takeoffs of the whole fleet on a straight runway: the rotation at the type's speeds and pitch, never an abrupt change of
 * attitude, the heavy ones further down the runway than the small ones, no two at the same place, the wheels never under
 * the ground, and after the climb-out the heading of the departure.
 */
bool FATCTakeoffTest::RunTest(const FString& Parameters)
{
	TMap<FString, float> LiftOffAt;
	for (const TCHAR* ICAO : { TEXT("E190"), TEXT("A320"), TEXT("B738"), TEXT("B788"), TEXT("B789"), TEXT("B78X"), TEXT("A333"), TEXT("A359"), TEXT("B77W"), TEXT("B77L"), TEXT("B744"), TEXT("A388") })
	{
		UAircraftTypeData* Type = ATCTest::FleetType(ICAO);
		if (!TestNotNull(ICAO, Type))
		{
			continue;
		}
		const FAircraftHandling& Handling = Type->Handling;
		float Places = 0.f;
		TArray<float> Distances;
		for (const TCHAR* Callsign : { TEXT("UAE201"), TEXT("UAE317"), TEXT("UAE455") })
		{
			UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimTakeoffWorld"));
			World->GetSubsystem<UTrafficSubsystem>()->NorthYawDeg = -90.f;
			AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
			Aircraft->AircraftType = Type;
			Aircraft->Identity->Callsign = Callsign;
			Aircraft->FinishSpawning(FTransform::Identity);
			TWeakObjectPtr<AATCAircraft> Weak = Aircraft;
			Aircraft->StartTakeoff();
			const FATCDeparture Plan = FATCFlightPlan::Departure(Callsign, Type, TEXT(""), 90.f);

			const float Step = 1.f / 30.f;
			float RotateAtKt = 0.f, LiftOffM = 0.f, MaxPitch = 0.f, MaxPitchStep = 0.f, MaxPitchJerk = 0.f, LastPitch = 0.f, LastStep = 0.f, Lowest = 0.f, LastYaw = 0.f, MaxRoll = 0.f;
			for (float Time = 0.f; Time < 260.f && Weak.IsValid(); Time += Step)
			{
				++GFrameCounter;
				const FVector Before = Aircraft->GetActorLocation();
				World->Tick(LEVELTICK_All, Step);
				if (!Weak.IsValid())
				{
					break;
				}
				const FRotator Rotation = Aircraft->GetActorRotation();
				const FVector Location = Aircraft->GetActorLocation();
				const float Kt = FVector::Dist(Before, Location) / Step / ATCUnits::KnotsToCms;
				const float PitchStep = (Rotation.Pitch - LastPitch) / Step;
				RotateAtKt = RotateAtKt == 0.f && Rotation.Pitch > 0.3f ? Kt : RotateAtKt;
				LiftOffM = LiftOffM == 0.f && Location.Z > 50.f ? Location.X / 100.f : LiftOffM;
				MaxPitch = FMath::Max(MaxPitch, Rotation.Pitch);
				MaxPitchStep = FMath::Max(MaxPitchStep, FMath::Abs(PitchStep));
				MaxPitchJerk = FMath::Max(MaxPitchJerk, FMath::Abs(PitchStep - LastStep) / Step);
				MaxRoll = FMath::Max(MaxRoll, FMath::Abs(Rotation.Roll));
				Lowest = FMath::Min(Lowest, Location.Z);
				LastPitch = Rotation.Pitch;
				LastStep = PitchStep;
				LastYaw = Rotation.Yaw;
			}
			const FString Who = FString::Printf(TEXT("%s %s"), ICAO, Callsign);
			TestTrue(*FString::Printf(TEXT("%s rotates at %.0f kt"), *Who, RotateAtKt), RotateAtKt > Handling.RotateSpeedKt.X - 5.f && RotateAtKt < Handling.RotateSpeedKt.Y + 10.f);
			TestTrue(*FString::Printf(TEXT("%s pitch up to %.1f"), *Who, MaxPitch), MaxPitch > Handling.RotatePitchDeg.X && MaxPitch < Handling.RotatePitchDeg.Y + 2.2f);
			TestTrue(*FString::Printf(TEXT("%s rotates at most %.1f deg/s"), *Who, MaxPitchStep), MaxPitchStep < Handling.RotateRateDeg * 1.2f + 0.05f);
			TestTrue(*FString::Printf(TEXT("%s no jerk in the pitch (%.1f deg/s2)"), *Who, MaxPitchJerk), MaxPitchJerk < 2.5f);
			TestTrue(*FString::Printf(TEXT("%s lifts off after %.0f m"), *Who, LiftOffM), LiftOffM > Handling.TakeoffRollM.X && LiftOffM < 3400.f);
			TestTrue(*FString::Printf(TEXT("%s stays above the ground"), *Who), Lowest > -1.f);
			TestTrue(*FString::Printf(TEXT("%s banks at most 25 (%.0f)"), *Who, MaxRoll), MaxRoll < 25.6f);
			// Yaw in the map: north is -90
			const float Course = LastYaw + 90.f;
			TestTrue(*FString::Printf(TEXT("%s flies %.0f, departure %.0f"), *Who, Course, Plan.OutboundDeg), FMath::Abs(FRotator::NormalizeAxis(Course - Plan.OutboundDeg)) < 6.f);
			Places += LiftOffM;
			for (const float Other : Distances)
			{
				TestTrue(*FString::Printf(TEXT("%s not at the place of another flight"), *Who), FMath::Abs(Other - LiftOffM) > 3.f);
			}
			Distances.Add(LiftOffM);
			ATCTest::DestroyPlayWorld(World);
		}
		LiftOffAt.Add(ICAO, Places / 3.f);
		AddInfo(FString::Printf(TEXT("%s lifts off after %.0f, %.0f and %.0f m"), ICAO, Distances[0], Distances[1], Distances[2]));
	}
	TestTrue(TEXT("the E190 before an A320"), LiftOffAt.FindRef(TEXT("E190")) < LiftOffAt.FindRef(TEXT("A320")));
	TestTrue(TEXT("an A320 before a 787-9"), LiftOffAt.FindRef(TEXT("A320")) < LiftOffAt.FindRef(TEXT("B789")));
	TestTrue(TEXT("a 787-9 before a 777"), LiftOffAt.FindRef(TEXT("B789")) < LiftOffAt.FindRef(TEXT("B77W")));
	TestTrue(TEXT("a 777 before an A380"), LiftOffAt.FindRef(TEXT("B77W")) < LiftOffAt.FindRef(TEXT("A388")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPivotTest, "ATCSim.Aircraft.MainGearPivot", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Taxiing through a 90 degree turn: the main gear stays on the line and is the pivot (the nose goes wide), tight turns at
 * 3 to 6 kt, straight at 15 to 25; no jerks in speed or heading; an E190 turns its nose quicker than an A380.
 */
bool FATCPivotTest::RunTest(const FString& Parameters)
{
	float TurnSecondsSmall = 0.f, TurnSecondsBig = 0.f;
	for (const TCHAR* ICAO : { TEXT("E190"), TEXT("B77W"), TEXT("A388") })
	{
		UAircraftTypeData* Type = ATCTest::FleetType(ICAO);
		if (!TestNotNull(ICAO, Type))
		{
			continue;
		}
		UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimPivotWorld"));
		ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(60000, 0, 0), FVector(60000, 60000, 0) });
		AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
		Aircraft->AircraftType = Type;
		Aircraft->Identity->Callsign = TEXT("TEST01");
		Aircraft->FinishSpawning(FTransform::Identity);
		Aircraft->TaxiController->PilotTaxi = Aircraft->TaxiController->PilotTurn = 1.f;
		Aircraft->Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, 3000.f, true);
		Aircraft->TaxiController->StartTaxiBetween(Route, 3000.f, -1.f);

		const float Step = 1.f / 30.f;
		float TopKt = 0.f, TurnKt = 1000.f, OffLine = 0.f, NoseWide = 0.f, MaxAccel = 0.f, MaxJerk = 0.f, MaxYawStep = 0.f, LastSpeed = 0.f, LastAccel = 0.f, TurnSeconds = 0.f, Slip = 0.f;
		float LastYaw = Aircraft->GetActorRotation().Yaw;
		for (float Time = 0.f; Time < 400.f && Aircraft->TaxiController->GetState() != ETaxiState::Arrived; Time += Step)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, Step);
			const FVector Gear = Aircraft->GetActorLocation();
			const float Kt = Aircraft->Movement->Speed / ATCUnits::KnotsToCms;
			TopKt = FMath::Max(TopKt, Kt);
			const FVector OnLine = Route->Spline->FindLocationClosestToWorldLocation(Gear, ESplineCoordinateSpace::World);
			OffLine = FMath::Max(OffLine, FVector::Dist2D(Gear, OnLine));
			const float Yaw = Aircraft->GetActorRotation().Yaw;
			if (Yaw > 5.f && Yaw < 85.f)
			{
				TurnKt = FMath::Min(TurnKt, Kt);
				TurnSeconds += Step;
				const FVector Nose = Gear + Aircraft->GetActorForwardVector() * Type->GetWheelbaseCm();
				// Outside the turn: to the left of the line (the route turns right)
				const FVector NoseLine = Route->Spline->FindLocationClosestToWorldLocation(Nose, ESplineCoordinateSpace::World);
				const FVector Along = Route->Spline->FindDirectionClosestToWorldLocation(Nose, ESplineCoordinateSpace::World);
				NoseWide = FMath::Max(NoseWide, float(-FVector::CrossProduct(Along, Nose - NoseLine).Z));
				const FVector Tangent = Route->Spline->FindDirectionClosestToWorldLocation(Gear, ESplineCoordinateSpace::World);
				Slip = FMath::Max(Slip, FMath::Abs(FRotator::NormalizeAxis(Yaw - Tangent.Rotation().Yaw)));
			}
			// Every fifth of a second: what you would feel
			if (FMath::Fmod(Time, 0.2f) < Step && Aircraft->TaxiController->GetState() != ETaxiState::Arrived)
			{
				const float Accel = (Aircraft->Movement->Speed - LastSpeed) / 0.2f;
				if (Time > 1.f)
				{
					MaxAccel = FMath::Max(MaxAccel, FMath::Abs(Accel));
					MaxJerk = FMath::Max(MaxJerk, FMath::Abs(Accel - LastAccel) / 0.2f);
				}
				LastAccel = Accel;
				LastSpeed = Aircraft->Movement->Speed;
			}
			MaxYawStep = FMath::Max(MaxYawStep, FMath::Abs(FRotator::NormalizeAxis(Yaw - LastYaw)) / Step);
			LastYaw = Yaw;
		}
		AddInfo(FString::Printf(TEXT("%s: straight %.0f kt, 30 m turn %.1f kt in %.0f s, %.1f deg/s at most, nose %.1f m wide, heading off the line at the main gear %.1f deg, main gear off the line %.2f cm, %.2f m/s2, jerk %.2f m/s3"),
			ICAO, TopKt, TurnKt, TurnSeconds, MaxYawStep, NoseWide / 100.f, Slip, OffLine, MaxAccel / 100.f, MaxJerk / 100.f));
		TestTrue(TEXT("arrived"), Aircraft->TaxiController->GetState() == ETaxiState::Arrived);
		TestTrue(TEXT("main gear on the line"), OffLine < 2.f);
		TestTrue(TEXT("straight at 15 to 25 kt"), TopKt > 14.5f && TopKt < 25.5f);
		TestTrue(TEXT("a 30 m turn at 3 to 6 kt"), TurnKt > 2.8f && TurnKt < 6.2f);
		TestTrue(TEXT("the nose goes wide, the main gear is the pivot"), NoseWide > 40.f);
		TestTrue(TEXT("the body follows its main gear"), Slip < 12.f);
		TestTrue(TEXT("no hard braking or accelerating"), MaxAccel < 1.7f * Type->GetDecelerationCms2());
		TestTrue(TEXT("no jerks"), MaxJerk < 250.f);
		(FCString::Strcmp(ICAO, TEXT("E190")) == 0 ? TurnSecondsSmall : TurnSecondsBig) = TurnSeconds;
		ATCTest::DestroyPlayWorld(World);
	}
	TestTrue(TEXT("an A380 takes longer for the turn than an E190"), TurnSecondsBig > TurnSecondsSmall * 1.1f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCOperationsTest, "ATCSim.Aircraft.SchipholOperations", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Wake separation between departures, the piers of the airlines, and the crews. */
bool FATCOperationsTest::RunTest(const FString& Parameters)
{
	using W = EWakeCategory;
	TestEqual(TEXT("A320 behind an A380: 3 min"), ATrafficDirector::WakeDepartureSeconds(W::Super, W::Medium, 80.f), 180.f);
	TestEqual(TEXT("777 behind an A380: 2 min"), ATrafficDirector::WakeDepartureSeconds(W::Super, W::Heavy, 80.f), 120.f);
	TestEqual(TEXT("A320 behind a 777: 2 min"), ATrafficDirector::WakeDepartureSeconds(W::Heavy, W::Medium, 80.f), 120.f);
	TestTrue(TEXT("two heavies at least 100 s"), ATrafficDirector::WakeDepartureSeconds(W::Heavy, W::Heavy, 80.f) >= 100.f);
	TestEqual(TEXT("two A320s: the usual"), ATrafficDirector::WakeDepartureSeconds(W::Medium, W::Medium, 80.f), 80.f);

	TestTrue(TEXT("easyJet at pier H"), ATrafficDirector::PiersOf(TEXT("EZY"), false) == TEXT("H"));
	TestTrue(TEXT("Emirates at G"), ATrafficDirector::PiersOf(TEXT("UAE"), true).Contains(TEXT("G")));
	TestTrue(TEXT("Lufthansa Schengen"), ATrafficDirector::PiersOf(TEXT("DLH"), false).Contains(TEXT("B")));
	TestFalse(TEXT("Cityhopper not at G"), ATrafficDirector::PiersOf(TEXT("KLC"), false).Contains(TEXT("G")));

	int32 Calm = 0, Brisk = 0;
	for (int32 Number = 100; Number < 500; ++Number)
	{
		const FATCPilot Pilot = FATCPilot::For(FString::Printf(TEXT("KLM%d"), Number));
		Calm += FCString::Strcmp(Pilot.Style, TEXT("calm")) == 0 ? 1 : 0;
		Brisk += FCString::Strcmp(Pilot.Style, TEXT("brisk")) == 0 ? 1 : 0;
		TestTrue(TEXT("crews stay within limits"), Pilot.Taxi > 0.8f && Pilot.Taxi < 1.13f && Pilot.Rotate > 0.8f && Pilot.Rotate < 1.16f && Pilot.LineUp > 0.3f && Pilot.LineUp < 1.8f);
	}
	AddInfo(FString::Printf(TEXT("400 crews: %d calm, %d brisk"), Calm, Brisk));
	TestTrue(TEXT("calm crews"), Calm > 60 && Calm < 180);
	TestTrue(TEXT("brisk crews"), Brisk > 40 && Brisk < 140);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCLightsTest, "ATCSim.Aircraft.Lights", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Parked: only the navigation lights. Taxiing: beacon and taxi light. Taking off: strobes and landing lights too. The lamps sit on the model. */
bool FATCLightsTest::RunTest(const FString& Parameters)
{
	UAircraftTypeData* Type = ATCTest::FleetType(TEXT("B77W"));
	if (!TestNotNull(TEXT("777"), Type))
	{
		return false;
	}
	for (const TCHAR* ICAO : { TEXT("E190"), TEXT("A320"), TEXT("B738"), TEXT("B788"), TEXT("B789"), TEXT("B78X"), TEXT("A333"), TEXT("A359"), TEXT("B77W"), TEXT("B77L"), TEXT("B744"), TEXT("A388") })
	{
		const UAircraftTypeData* Each = ATCTest::FleetType(ICAO);
		if (TestNotNull(ICAO, Each))
		{
			TestTrue(*FString::Printf(TEXT("%s has its lights"), ICAO), Each->Lights.IsSet() && !Each->Lights.WingRoot.IsZero());
			TestTrue(*FString::Printf(TEXT("%s wingtip at half the span"), ICAO), FMath::Abs(Each->Lights.Wingtip.Y - Each->GetHalfSpanCm()) < 100.f);
			TestTrue(*FString::Printf(TEXT("%s tail light at the back"), ICAO), Each->Lights.Tail.X < -0.25f * Each->GetLengthCm());
			TestTrue(*FString::Printf(TEXT("%s beacon on the roof above the one under the belly"), ICAO), Each->Lights.Top.Z > Each->Lights.Belly.Z + 200.f);
			TestTrue(*FString::Printf(TEXT("%s nose close to where it was"), ICAO), FMath::Abs(Each->GetNoseOffsetCm() - (Each->GetWheelbaseCm() + 0.12f * Each->GetLengthCm())) < 700.f);
		}
	}
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimLightsWorld"));
	ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(60000, 0, 0), FVector(60000, 60000, 0) });
	AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
	Aircraft->AircraftType = Type;
	Aircraft->Identity->Callsign = TEXT("UAE201");
	Aircraft->FinishSpawning(FTransform::Identity);
	auto Run = [World](float Seconds)
	{
		for (float Time = 0.f; Time < Seconds; Time += 0.1f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 0.1f);
		}
	};
	Run(2.f);
	// Parked and not asked for a pushback: dark (user 22-12-2026: "the lights stay off until they start moving")
	TestTrue(TEXT("parked: all lights off"), !Aircraft->AircraftLights->GetState().bNavigation && !Aircraft->AircraftLights->GetState().bBeacon && !Aircraft->AircraftLights->GetState().bStrobe);
	TestTrue(TEXT("lamps on the model"), Aircraft->AircraftLights->GetNumLights() >= 11);
	Aircraft->TaxiController->StartTaxiBetween(Route, 3000.f, -1.f);
	Run(6.f);
	TestTrue(TEXT("taxiing: navigation, beacon and taxi light"), Aircraft->AircraftLights->GetState().bNavigation && Aircraft->AircraftLights->GetState().bBeacon && Aircraft->AircraftLights->GetState().bTaxi && !Aircraft->AircraftLights->GetState().bStrobe
		&& !Aircraft->AircraftLights->GetState().bLanding);
	Aircraft->TaxiController->HoldPosition();
	Run(25.f);
	TestTrue(TEXT("holding: taxi light off, beacon on"), Aircraft->AircraftLights->GetState().bBeacon && !Aircraft->AircraftLights->GetState().bTaxi);
	Aircraft->StartTakeoff();
	Run(2.f);
	TestTrue(TEXT("takeoff: everything on"), Aircraft->AircraftLights->GetState().bStrobe && Aircraft->AircraftLights->GetState().bLanding && Aircraft->AircraftLights->GetState().bBeacon);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCGroundVehiclesTest, "ATCSim.Aircraft.GroundVehicles", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The vehicles of a stand never stand in, or drive through, the fuselage of their aircraft; a vehicle drives a line smoothly
 * to its end and waits for an aircraft that taxis across.
 */
bool FATCGroundVehiclesTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* ICAO : { TEXT("E190"), TEXT("A320"), TEXT("B738"), TEXT("B788"), TEXT("B789"), TEXT("B78X"), TEXT("A333"), TEXT("A359"), TEXT("B77W"), TEXT("B77L"), TEXT("B744"), TEXT("A388") })
	{
		const UAircraftTypeData* Type = ATCTest::FleetType(ICAO);
		if (!TestNotNull(ICAO, Type))
		{
			continue;
		}
		const TArray<FGroundUnit> Units = UGroundServiceSubsystem::PlanUnits(Type, Type->IsFreighter(), 4, true);
		TestTrue(*FString::Printf(TEXT("%s has a tug, fuel and more"), ICAO), Units.Num() >= 5);
		const float Side = Type->AerodromeCode >= EAerodromeCode::E ? 300.f : 150.f;
		const float Nose = Type->GetNoseOffsetCm(), Tail = Nose - Type->GetLengthCm();
		for (const FGroundUnit& Unit : Units)
		{
			TArray<FVector> Line = { Unit.Wait };
			Line.Append(Unit.Way);
			Line.Add(Unit.Work);
			for (int32 Index = 1; Index < Line.Num(); ++Index)
			{
				for (float Share = 0.f; Share <= 1.f; Share += 0.05f)
				{
					const FVector P = FMath::Lerp(Line[Index - 1], Line[Index], Share);
					if (P.X < Nose + 50.f && P.X > Tail && FMath::Abs(P.Y) < Side + 200.f)
					{
						AddError(FString::Printf(TEXT("%s: job %d goes through the fuselage at %.0f %.0f"), ICAO, int32(Unit.Job), P.X, P.Y));
						Index = Line.Num();
						break;
					}
				}
			}
		}
		for (int32 A = 0; A < Units.Num(); ++A)
		{
			for (int32 B = A + 1; B < Units.Num(); ++B)
			{
				TestTrue(*FString::Printf(TEXT("%s: jobs %d and %d wait on their own places"), ICAO, int32(Units[A].Job), int32(Units[B].Job)), FVector::Dist2D(Units[A].Wait, Units[B].Wait) > 300.f);
				TestTrue(*FString::Printf(TEXT("%s: jobs %d and %d work on their own places (%.1f m)"), ICAO, int32(Units[A].Job), int32(Units[B].Job), FVector::Dist2D(Units[A].Work, Units[B].Work) / 100.f),
					FVector::Dist2D(Units[A].Work, Units[B].Work) > 300.f);
			}
		}
	}

	// Driving, with an aircraft taxiing across its line
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimVehicleWorld"));
	ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(5000, -20000, 0), FVector(5000, 0, 0), FVector(5000, 20000, 0) });
	AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
	Aircraft->AircraftType = ATCTest::FleetType(TEXT("B738"));
	Aircraft->Identity->Callsign = TEXT("KLM101");
	Aircraft->FinishSpawning(FTransform::Identity);
	Aircraft->Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, 11000.f, true);
	Aircraft->TaxiController->StartTaxiBetween(Route, 11000.f, -1.f);
	AGroundVehicle* Vehicle = World->SpawnActor<AGroundVehicle>(FVector(0, 0, 0), FRotator::ZeroRotator);
	bool bArrived = false;
	Vehicle->Drive({ FVector(8000, 0, 0), FVector(8000, 6000, 0) }, 12.f, false, [&bArrived]() { bArrived = true; });
	float Closest = BIG_NUMBER, MaxChange = 0.f, Last = 0.f, MaxTurn = 0.f, LastYaw = 0.f;
	bool bWaited = false;
	const float Step = 1.f / 30.f;
	for (float Time = 0.f; Time < 200.f && !bArrived; Time += Step)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, Step);
		FVector TailPoint, NosePoint;
		float HalfSpan = 0.f;
		Aircraft->GetFootprint(TailPoint, NosePoint, HalfSpan);
		Closest = FMath::Min(Closest, float(FMath::PointDistToSegment(Vehicle->GetActorLocation(), TailPoint, NosePoint)));
		bWaited |= Time > 2.f && Vehicle->IsDriving() && Vehicle->GetSpeed() < 1.f;
		MaxChange = bArrived ? MaxChange : FMath::Max(MaxChange, FMath::Abs(Vehicle->GetSpeed() - Last) / Step);
		MaxTurn = FMath::Max(MaxTurn, FMath::Abs(FRotator::NormalizeAxis(float(Vehicle->GetActorRotation().Yaw) - LastYaw)) / Step);
		Last = Vehicle->GetSpeed();
		LastYaw = Vehicle->GetActorRotation().Yaw;
	}
	AddInfo(FString::Printf(TEXT("vehicle came within %.1f m of the aircraft's axis, %.1f m/s2, %.0f deg/s"), Closest / 100.f, MaxChange / 100.f, MaxTurn));
	TestTrue(TEXT("arrived"), bArrived && FVector::Dist2D(Vehicle->GetActorLocation(), FVector(8000, 6000, 0)) < 20.f);
	TestTrue(TEXT("waited for the aircraft"), bWaited);
	TestTrue(TEXT("stayed clear of its wings"), Closest > 1790.f);
	TestTrue(TEXT("no jerks"), MaxChange < 220.f);
	TestTrue(TEXT("turns smoothly"), MaxTurn < 75.f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCLandingTest, "ATCSim.Aircraft.LandingRollout", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Landings from the final to the taxiway: on the main gear first, the nose down slowly (slower on a heavy one), braking that
 * comes in gradually, and onto the exit without a jump in place, heading or speed; no two touchdowns on one spot.
 */
bool FATCLandingTest::RunTest(const FString& Parameters)
{
	TMap<FString, float> NoseDown, OffRunway;
	// Which landing gets a gusty crosswind comes from one series for the whole session, so it depends on the tests run
	// before: the E190 that is compared lands without one (the ATR 72 is gone since 21-12-2026)
	IConsoleVariable* CrosswindShare = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.CrosswindShare"));
	const float SessionShare = CrosswindShare ? CrosswindShare->GetFloat() : 0.f;
	for (const TCHAR* ICAO : { TEXT("E190"), TEXT("B738"), TEXT("B77W"), TEXT("B744"), TEXT("A388") })
	{
		UAircraftTypeData* Type = ATCTest::FleetType(ICAO);
		if (!TestNotNull(ICAO, Type))
		{
			continue;
		}
		const bool bCompared = FCString::Strcmp(ICAO, TEXT("E190")) == 0;
		if (CrosswindShare)
		{
			CrosswindShare->Set(bCompared ? 0.f : SessionShare);
		}
		TArray<float> Touchdowns;
		float NoseSeconds = 0.f, OffSeconds = 0.f;
		for (const TCHAR* Callsign : { TEXT("UAE201"), TEXT("UAE317"), TEXT("UAE455") })
		{
			UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimLandingWorld"));
			ATaxiRoute* Route = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(30000, 0, 0), FVector(42000, 12000, 0), FVector(42000, 60000, 0) });
			Route->SmoothEnds();   // as at Play
			Route->RunwayBeforeStartCm = 200000.f;
			Route->TouchdownFromEndCm = 40000.f;
			AATCAircraft* Aircraft = World->SpawnActorDeferred<AATCAircraft>(AATCAircraft::StaticClass(), FTransform::Identity);
			Aircraft->AircraftType = Type;
			Aircraft->Identity->Callsign = Callsign;
			Aircraft->FinishSpawning(FTransform::Identity);
			TWeakObjectPtr<AATCAircraft> Weak = Aircraft;
			Aircraft->StartLanding(Route, 0.f, -1.f, 30.f);

			const float Step = 1.f / 30.f;
			float TouchdownX = 0.f, TouchdownPitch = 0.f, NoseTime = 0.f, MaxJump = 0.f, MaxYawStep = 0.f, MaxDecel = 0.f, MaxJerk = 0.f, MaxPitchRate = 0.f, Lowest = 0.f, HandoverKt = 0.f;
			float LastYaw = 0.f, LastPitch = 0.f, LastSpeed = 0.f, LastDecel = 0.f, WindowSpeed = 0.f, DownAt = 0.f, ExitAt = 0.f, OffAt = 0.f;
			bool bDown = false, bNoseDown = false, bRolling = false;
			FString JumpAt;
			FVector LastPlace = Aircraft->GetActorLocation();
			for (float Time = 0.f; Time < 400.f && Weak.IsValid(); Time += Step)
			{
				++GFrameCounter;
				World->Tick(LEVELTICK_All, Step);
				if (!Weak.IsValid() || Aircraft->IsGoingAround())
				{
					break;
				}
				const FVector Place = Aircraft->GetActorLocation();
				const FRotator Rotation = Aircraft->GetActorRotation();
				const float Speed = FVector::Dist2D(Place, LastPlace) / Step;
				if (!bDown && Aircraft->IsOnRunway())
				{
					bDown = true;
					DownAt = Time;
					TouchdownX = Place.X;
					TouchdownPitch = Rotation.Pitch;
					LastSpeed = Speed;
				}
				if (bDown)
				{
					NoseTime += bNoseDown ? 0.f : Step;
					bNoseDown |= Rotation.Pitch < 0.4f && NoseTime > 1.2f;
					Lowest = FMath::Min(Lowest, float(Place.Z));
					MaxPitchRate = FMath::Max(MaxPitchRate, FMath::Abs(Rotation.Pitch - LastPitch) / Step);
					MaxYawStep = FMath::Max(MaxYawStep, FMath::Abs(FRotator::NormalizeAxis(Rotation.Yaw - LastYaw)) / Step);
					// A jump: more way in one frame than the speed of the frame before makes
					if (FMath::Abs(Speed - LastSpeed) * Step > MaxJump)
					{
						MaxJump = FMath::Abs(Speed - LastSpeed) * Step;
						JumpAt = FString::Printf(TEXT("at %.1f m, %s, %.2f to %.2f m/s"), Place.X / 100.f, Aircraft->IsLanding() ? TEXT("rollout") : TEXT("taxiing"), LastSpeed / 100.f, Speed / 100.f);
					}
					// What you feel: the speed over a fifth of a second
					if (FMath::Fmod(Time, 0.2f) < Step)
					{
						const float Decel = WindowSpeed > 0.f ? (WindowSpeed - Speed) / 0.2f : 0.f;
						MaxDecel = FMath::Max(MaxDecel, Decel);
						MaxJerk = LastDecel > 0.f ? FMath::Max(MaxJerk, FMath::Abs(Decel - LastDecel) / 0.2f) : MaxJerk;
						LastDecel = Decel;
						WindowSpeed = Speed;
					}
					if (!bRolling && !Aircraft->IsLanding())
					{
						bRolling = true;
						ExitAt = Time;
						HandoverKt = Aircraft->Movement->Speed / ATCUnits::KnotsToCms;
					}
					if (bRolling && Aircraft->Movement->Distance > 25000.f)
					{
						OffAt = Time;
						break;
					}
				}
				LastPlace = Place;
				LastYaw = Rotation.Yaw;
				LastPitch = Rotation.Pitch;
				LastSpeed = Speed;
			}
			const FString Who = FString::Printf(TEXT("%s %s"), ICAO, Callsign);
			AddInfo(FString::Printf(TEXT("%s: touchdown at %.0f m, nose %.1f deg, nose down after %.1f s, %.1f deg/s at most, braking %.1f m/s2 (jerk %.1f m/s3), yaw %.1f deg/s, onto the exit at %.0f kt %.1f s after touchdown, 250 m down it %.1f s later, largest jump %.1f cm %s"),
				*Who, TouchdownX / 100.f, TouchdownPitch, NoseTime, MaxPitchRate, MaxDecel / 100.f, MaxJerk / 100.f, MaxYawStep, HandoverKt, ExitAt - DownAt, OffAt - ExitAt, MaxJump, *JumpAt));
			TestTrue(*FString::Printf(TEXT("%s touched down and rolled onto the exit"), *Who), bDown && bRolling);
			TestTrue(*FString::Printf(TEXT("%s on the main gear first (nose %.1f up)"), *Who, TouchdownPitch), TouchdownPitch > 3.5f);
			TestTrue(*FString::Printf(TEXT("%s nose down slowly (%.1f s)"), *Who, NoseTime), NoseTime > 2.f && NoseTime < 12.f);
			TestTrue(*FString::Printf(TEXT("%s no abrupt attitude (%.1f deg/s)"), *Who, MaxPitchRate), MaxPitchRate < 5.f);
			TestTrue(*FString::Printf(TEXT("%s brakes at most 3.9 m/s2 (%.1f)"), *Who, MaxDecel / 100.f), MaxDecel < 390.f);
			TestTrue(*FString::Printf(TEXT("%s never turns abruptly (%.1f deg/s)"), *Who, MaxYawStep), MaxYawStep < 9.f);
			TestTrue(*FString::Printf(TEXT("%s no jump (%.1f cm)"), *Who, MaxJump), MaxJump < 1.5f);
			TestTrue(*FString::Printf(TEXT("%s wheels on the runway, not under it"), *Who), Lowest > -8.f);
			for (const float Other : Touchdowns)
			{
				TestTrue(*FString::Printf(TEXT("%s not on the spot of another landing"), *Who), FMath::Abs(Other - TouchdownX) > 100.f);
			}
			Touchdowns.Add(TouchdownX);
			NoseSeconds += NoseTime / 3.f;
			OffSeconds += (OffAt - ExitAt) / 3.f;
			ATCTest::DestroyPlayWorld(World);
		}
		NoseDown.Add(ICAO, NoseSeconds);
		OffRunway.Add(ICAO, OffSeconds);
	}
	if (CrosswindShare)
	{
		CrosswindShare->Set(SessionShare);
	}
	TestTrue(TEXT("a 777 lowers its nose slower than an E190"), NoseDown.FindRef(TEXT("B77W")) > NoseDown.FindRef(TEXT("E190")));
	TestTrue(TEXT("an A380 slower than a 737"), NoseDown.FindRef(TEXT("A388")) > NoseDown.FindRef(TEXT("B738")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRunwayCombinationTest, "ATCSim.Aircraft.RunwayCombination", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCRunwayCombinationTest::RunTest(const FString& Parameters)
{
	// Schiphol's combinations of the director (user 08-12-2026): 27/24, 18R/24, 18R/18L, Mixed (18R; 24, 36C), 18R/36C, 06/36L (none lands on 18L, user 16-12-2026).
	// They rotate every few minutes; with atc.RunwayRotationMinutes 0 the wind chooses
	const ATrafficDirector* Defaults = GetDefault<ATrafficDirector>();
	const TArray<FRunwayCombination>& All = Defaults->RunwayCombinations;
	const TArray<bool> Available = { true, true, true, true, true, true, false };
	TestEqual(TEXT("six combinations and the peak hour"), All.Num(), 7);
	TestTrue(TEXT("a phase that departs from 18L"), All.ContainsByPredicate([](const FRunwayCombination& Each) { return !Each.bPeak && Each.Departures.FindRef(TEXT("24")) == TEXT("18L"); }));
	TestFalse(TEXT("nothing lands on 18L"), All.ContainsByPredicate([](const FRunwayCombination& Each) { return Each.Arrival == TEXT("18L") || Each.SecondArrival == TEXT("18L"); }));
	TestTrue(TEXT("the last one is the peak hour: land 18R and 18C"), All.Num() == 7 && All[6].bPeak && All[6].Arrival == TEXT("18R") && All[6].SecondArrival == TEXT("18C"));
	// In the rotation the landings change at once: no departures of the one before go the other way on the new landing runway
	TArray<FRunwayCombination> Rotation = All;
	Rotation.RemoveAll([](const FRunwayCombination& Combination) { return Combination.bPeak; });
	for (int32 Index = 0; Index < Rotation.Num(); ++Index)
	{
		const FRunwayCombination& Before = Rotation[Index];
		const FRunwayCombination& Next = Rotation[(Index + 1) % Rotation.Num()];
		for (const FString& Gate : { FString(TEXT("24")), FString(TEXT("36L")) })
		{
			const FString* Swap = Before.Departures.Find(Gate);
			TestFalse(FString::Printf(TEXT("%s -> %s: no departures from %s left against the landings on %s"), *Before.Name, *Next.Name,
				Swap ? **Swap : *Gate, *Next.Arrival), ATrafficDirector::IsSameRunwayOtherWay(Swap ? *Swap : Gate, Next.Arrival));
		}
	}
	for (const FRunwayCombination& Combination : All)
	{
		for (const TPair<FString, FString>& Pair : Combination.Departures)
		{
			TestFalse(FString::Printf(TEXT("%s: no departures from %s against the landings on %s"), *Combination.Name, *Pair.Value, *Combination.Arrival),
				ATrafficDirector::IsSameRunwayOtherWay(Pair.Value, Combination.Arrival) || ATrafficDirector::IsSameRunwayOtherWay(Pair.Value, Combination.SecondArrival));
		}
		for (const FString& Own : { FString(TEXT("24")), FString(TEXT("36L")) })
		{
			TestFalse(FString::Printf(TEXT("%s: a gate of %s does not depart against the landings"), *Combination.Name, *Own),
				!Combination.Departures.Contains(Own) && (ATrafficDirector::IsSameRunwayOtherWay(Own, Combination.Arrival) || ATrafficDirector::IsSameRunwayOtherWay(Own, Combination.SecondArrival)));
		}
	}
	const TArray<FString> Own = { TEXT("24"), TEXT("36L") };
	auto Choose = [&](int32 Current, float Kt, float From, const TArray<bool>& There)
	{
		const int32 Index = ATrafficDirector::ChooseRunwayCombination(All, There, Current, Kt, From, Defaults->MaxTailwindKt, Defaults->MaxCrosswindKt, Own);
		return All.IsValidIndex(Index) ? All[Index].Name : FString(TEXT("none"));
	};
	TestEqual(TEXT("calm: the first one, 27/24"), Choose(INDEX_NONE, 0.f, 240.f, Available), FString(TEXT("27/24")));
	TestEqual(TEXT("west wind 15 kt: 27/24"), Choose(INDEX_NONE, 15.f, 260.f, Available), FString(TEXT("27/24")));
	TestEqual(TEXT("north-east wind 15 kt: 06/36L"), Choose(INDEX_NONE, 15.f, 40.f, Available), FString(TEXT("06/36L")));
	TestEqual(TEXT("south wind 15 kt: 18R/24"), Choose(INDEX_NONE, 15.f, 180.f, Available), FString(TEXT("18R/24")));
	TestEqual(TEXT("27/24 stays with a light tailwind (5 kt from the east)"), Choose(0, 5.f, 90.f, Available), FString(TEXT("27/24")));
	TestEqual(TEXT("27/24 goes with 15 kt from the north-east"), Choose(0, 15.f, 40.f, Available), FString(TEXT("06/36L")));
	TestEqual(TEXT("06/36L stays when the wind turns a little (15 kt from 340)"), Choose(5, 15.f, 340.f, Available), FString(TEXT("06/36L")));
	TestEqual(TEXT("without 06 the best of the others"), Choose(INDEX_NONE, 15.f, 40.f, { true, true, true, true, true, false, false }), FString(TEXT("27/24")));
	TestEqual(TEXT("no routes at all: none"), Choose(INDEX_NONE, 15.f, 40.f, { false, false, false, false, false, false, false }), FString(TEXT("none")));
	TestEqual(TEXT("24 the other way is 06"), ATrafficDirector::OtherWay(TEXT("24")), FString(TEXT("06")));
	TestEqual(TEXT("36L the other way is 18R"), ATrafficDirector::OtherWay(TEXT("36L")), FString(TEXT("18R")));
	TestEqual(TEXT("18C the other way is 36C"), ATrafficDirector::OtherWay(TEXT("18C")), FString(TEXT("36C")));
	TestEqual(TEXT("09 the other way is 27"), ATrafficDirector::OtherWay(TEXT("09")), FString(TEXT("27")));

	// Routes by name: the same gate's route for another runway
	const FGameplayTag Arr27 = FGameplayTag::RequestGameplayTag(TEXT("Route.EHAM.D7.Arr27"), false);
	if (Arr27.IsValid())
	{
		const FGameplayTag Other = ATrafficDirector::ForRunway(Arr27, TEXT("06"));
		TestTrue(TEXT("Route.EHAM.D7.Arr27 -> .Arr06 (when the tag is there)"), !Other.IsValid() || Other.ToString() == TEXT("Route.EHAM.D7.Arr06"));
	}
	TestFalse(TEXT("a tag that does not exist gives none"), ATrafficDirector::ForRunway(Arr27, TEXT("99X")).IsValid());

	// No departures against the landings on the same runway
	TestTrue(TEXT("24 is 06 the other way"), ATrafficDirector::IsSameRunwayOtherWay(TEXT("24"), TEXT("06")));
	TestTrue(TEXT("36L is 18R the other way"), ATrafficDirector::IsSameRunwayOtherWay(TEXT("36L"), TEXT("18R")));
	TestFalse(TEXT("36L is not 18C"), ATrafficDirector::IsSameRunwayOtherWay(TEXT("36L"), TEXT("18C")));
	TestFalse(TEXT("24 is not 18C"), ATrafficDirector::IsSameRunwayOtherWay(TEXT("24"), TEXT("18C")));
	TestFalse(TEXT("27 is not 27"), ATrafficDirector::IsSameRunwayOtherWay(TEXT("27"), TEXT("27")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPoliceHelicopterTest, "ATCSim.Airports.PoliceHelicopter", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The police helicopters of Schiphol-Oost (user 16-12-2026, 21-12-2026): parked with the engines off; at the start the lights
 * come on before the rotor turns, and the rotor comes up to speed slowly. The EC135 waits on its spot while an airliner
 * departs close by, hover taxis to the H, over to Oostbaan, lines up over it and takes off along it, patrols (searchlight
 * on at night), comes back over the runway, hovers there, hover taxis off it via the H to its spot and sets down softly,
 * nose the right way, rotor stopped. The AW139 taxis to the H on its wheels, flies its DSI flight out of sight, wheels up
 * on the way and down again before it lands, and settles on its oleos.
 */
bool FATCPoliceHelicopterTest::RunTest(const FString& Parameters)
{
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimHeliWorld"));
	const FVector Pad(0.0, 0.0, 0.0);
	const float SpotYaw = -53.f;   // the strip at 37 deg true
	const FVector Along = FRotator(0.0, SpotYaw, 0.0).Vector();
	const FVector Right(-Along.Y, Along.X, 0.0);
	const FVector Back = -Along;
	const FVector Entry(103900.0, 60000.0, 0.0);
	// Oostbaan 350 m west of the H, parallel to the strip, 2 km long
	const FVector RunwayMiddle = Pad - Right * 35000.0;
	const FVector RunwayA = RunwayMiddle - Along * 100000.0, RunwayB = RunwayMiddle + Along * 100000.0;

	struct FFlight
	{
		EPoliceHeli Kind;
		double SpotM;
		FVector Mission;
		float MissionSeconds;
	};
	const FFlight Flights[] = { { EPoliceHeli::EC135, 35.0, FVector(197000.0, 152000.0, 0.0), 60.f }, { EPoliceHeli::AW139, 62.0, FVector(1315000.0, 478000.0, 0.0), 30.f } };
	for (const FFlight& Flight : Flights)
	{
		const TCHAR* Name = Flight.Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135");
		const FVector Spot = Pad + Back * Flight.SpotM * 100.0;
		APoliceHelicopter* Heli = World->SpawnActor<APoliceHelicopter>(Spot, FRotator::ZeroRotator);
		if (!TestTrue(*FString::Printf(TEXT("%s model (Art/GA/import_ga.py)"), Name), Heli && Heli->Setup(Flight.Kind, Spot, SpotYaw, Pad, Flight.Mission, Entry, Flight.MissionSeconds)))
		{
			continue;
		}
		Heli->SetRunway(RunwayA, RunwayB, TEXT("04"), TEXT("22"), 2250.f);
		Heli->NightOverride = true;
		TestTrue(TEXT("parked: rotor still, lights off"), Heli->IsOnGround() && Heli->GetSpool() == 0.f && !Heli->AreNavLightsOn());
		TestTrue(TEXT("a sortie starts"), Heli->StartSortie(true));
		TestFalse(TEXT("only one at a time"), Heli->StartSortie(true));

		// An airliner departs close by: the tower holds the helicopter on its spot
		AATCAircraft* Airliner = nullptr;
		if (Flight.Kind == EPoliceHeli::EC135)
		{
			Airliner = World->SpawnActor<AATCAircraft>(FVector(30000.0, -40000.0, 3000.0), FRotator::ZeroRotator);
			Airliner->StartTakeoff();
		}
		const float Dt = 0.05f;
		double Time = 0.0;
		bool bLightsFirst = false;
		float MaxSpoolStep = 0.f, LastSpool = 0.f;
		for (; Time < 75.0; Time += Dt)
		{
			Heli->Tick(Dt);
			bLightsFirst |= Heli->AreNavLightsOn() && Heli->GetSpool() == 0.f;
			MaxSpoolStep = FMath::Max(MaxSpoolStep, (Heli->GetSpool() - LastSpool) / Dt);
			LastSpool = Heli->GetSpool();
		}
		TestTrue(TEXT("lights on before the rotor turns"), bLightsFirst);
		TestTrue(*FString::Printf(TEXT("rotor slowly up to speed (at most %.3f a second)"), MaxSpoolStep), MaxSpoolStep > 0.f && MaxSpoolStep < 0.06f);
		if (Airliner)
		{
			TestTrue(TEXT("held on its spot for the departing airliner"), Heli->GetPhase() == APoliceHelicopter::EPhase::HoldOnGround && Heli->GetHeldSeconds() > 10.f);
			TestTrue(TEXT("rotor at speed while it waits"), Heli->GetSpool() == 1.f);
			Airliner->Destroy();
		}

		// The rest of the sortie
		bool bMission = false, bHidden = false, bLight = false, bLineUp = false, bRunwayHover = false, bRolled = false, bLandingLight = false, bHoverTaxi = false;
		double MinUp = 0.0, MaxUp = 0.0, LineUpMiss = 0.0, HoverMiss = 0.0;
		float MaxGear = 0.f, MaxBank = 0.f, MaxPitch = 0.f, MaxYawRate = 0.f, LastYaw = Heli->GetHeading();
		bool bAirborne = false, bWasHidden = false;
		for (; Time < 2400.0 && Heli->GetPhase() != APoliceHelicopter::EPhase::Parked; Time += Dt)
		{
			Heli->Tick(Dt);
			const APoliceHelicopter::EPhase Phase = Heli->GetPhase();
			const double Up = Heli->GetHeliLocation().Z - Spot.Z;
			bMission |= Phase == APoliceHelicopter::EPhase::Mission;
			bHidden |= Heli->IsHidden();
			bLight |= Heli->IsSearchlightOn() && Phase == APoliceHelicopter::EPhase::Mission;
			bHoverTaxi |= Phase == APoliceHelicopter::EPhase::HoverTaxiOut && Up > 300.0;
			if (Phase == APoliceHelicopter::EPhase::RunwayLineUp)
			{
				bLineUp = true;
				LineUpMiss = FMath::Max(LineUpMiss, FVector::Dist2D(Heli->GetHeliLocation(), Heli->GetRunwayPoint()));
			}
			if (Phase == APoliceHelicopter::EPhase::RunwayHover)
			{
				bRunwayHover = true;
				HoverMiss = FMath::Max(HoverMiss, FVector::Dist2D(Heli->GetHeliLocation(), Heli->GetRunwayPoint()));
				bLandingLight |= Heli->IsLandingLightOn();
			}
			bRolled |= Phase == APoliceHelicopter::EPhase::GroundTaxiOut && Up < 5.0 && Heli->GetHeliVelocity().Size2D() > 150.0;
			MaxGear = FMath::Max(MaxGear, Heli->GetGear());
			MaxUp = FMath::Max(MaxUp, Up);
			bAirborne |= Up > 100.0;
			if (bAirborne && Phase != APoliceHelicopter::EPhase::Shutdown)
			{
				MinUp = FMath::Min(MinUp, Up);
			}
			MaxBank = FMath::Max(MaxBank, FMath::Abs(Heli->GetAttitude().Roll));
			MaxPitch = FMath::Max(MaxPitch, FMath::Abs(Heli->GetAttitude().Pitch));
			// (not while it is out of sight: it comes back from out there facing home)
			if (!Heli->IsHidden() && !bWasHidden)
			{
				MaxYawRate = FMath::Max(MaxYawRate, FMath::Abs(FMath::FindDeltaAngleDegrees(LastYaw, Heli->GetHeading())) / Dt);
			}
			bWasHidden = Heli->IsHidden();
			LastYaw = Heli->GetHeading();
		}
		AddInfo(FString::Printf(TEXT("%s: back after %.0f s, up to %.0f m, bank up to %.0f deg, pitch up to %.0f deg, turn rate up to %.0f deg/s, touchdown %.2f m/s, %.2f m off its spot, %.1f cm on its oleos"),
			Name, Time, MaxUp / 100.0, MaxBank, MaxPitch, MaxYawRate, Heli->GetLastTouchdownCms() / 100.f, Heli->GetLastTouchdownMissCm() / 100.f, Heli->GetSquashCm()));
		TestTrue(*FString::Printf(TEXT("%s back on its spot, rotor stopped, lights off"), Name), Heli->GetPhase() == APoliceHelicopter::EPhase::Parked && Heli->GetSpool() == 0.f && !Heli->AreNavLightsOn());
		TestTrue(TEXT("lined up over the runway and took off along it"), bLineUp && LineUpMiss < 300.0);
		TestTrue(TEXT("flew its mission"), bMission);
		TestTrue(TEXT("came in over the runway and hovered there, landing light on"), bRunwayHover && HoverMiss < 300.0 && bLandingLight);
		TestTrue(TEXT("high enough out there"), MaxUp > (Flight.Kind == EPoliceHeli::AW139 ? 40000.0 : 18000.0));
		TestTrue(TEXT("soft touchdown (under 1 m/s)"), Heli->GetLastTouchdownCms() > 0.f && Heli->GetLastTouchdownCms() < 100.f);
		TestTrue(TEXT("on its spot (within 0.5 m)"), Heli->GetLastTouchdownMissCm() < 50.f);
		TestTrue(TEXT("nose the way it stands"), FMath::Abs(FMath::FindDeltaAngleDegrees(Heli->GetHeading(), SpotYaw)) < 3.f);
		TestTrue(TEXT("never through the ground"), MinUp > -1.0);
		TestTrue(TEXT("no wild attitudes (bank under 35, pitch under 25 deg)"), MaxBank < 35.f && MaxPitch < 25.f);
		TestTrue(TEXT("no sudden heading changes (under 30 deg/s)"), MaxYawRate < 30.f);
		if (Flight.Kind == EPoliceHeli::AW139)
		{
			TestTrue(TEXT("AW139 on its wheels to the H"), bRolled);
			TestTrue(TEXT("AW139 out of sight far out"), bHidden);
			TestTrue(TEXT("wheels up on the way"), MaxGear > 0.99f);
			TestTrue(TEXT("and down before it lands"), Heli->GetLastTouchdownGear() == 0.f && Heli->GetGear() == 0.f);
			TestTrue(TEXT("settled on its oleos"), Heli->GetSquashCm() > 3.f);
			TestFalse(TEXT("visible again"), Heli->IsHidden());
		}
		else
		{
			TestTrue(TEXT("EC135 hover taxi to the H"), bHoverTaxi);
			TestTrue(TEXT("EC135 searchlight on over the patrol area at night"), bLight);
			TestTrue(TEXT("held by the tower"), Heli->GetHeldSeconds() > 10.f);
			TestTrue(TEXT("on its skids"), Heli->GetSquashCm() > 0.5f);
		}
		Heli->Destroy();
	}
	ATCTest::DestroyPlayWorld(World);
	return true;
}
