// Automation tests for Phase 2 (22-12-2026): ground routing and safety. A stand whose node lies behind where the taxilane
// joins its lead-in line (B7, Y74), type-specific turning (B9), the crossing slot before a landing (B5), vehicles,
// helicopters and buildings in an aircraft's swept area and an aircraft that stops for them (B10), the types a gate takes
// (ATC.CheckAllGates). Same run as ATCSimTests.cpp (Automation RunTests ATCSim).

#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "GroundObstacles.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "Components/SplineComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Components/StaticMeshComponent.h"
#include "Misc/AutomationTest.h"

namespace ATCTest
{
	// ATCSimTests.cpp
	UWorld* MakePlayWorld(const TCHAR* Name);
	void DestroyPlayWorld(UWorld* World);
	ATaxiRoute* MakeTaxiway(UWorld* World, const TArray<FVector>& Corners);
	UAircraftTypeData* MakeNarrowBody();
	AATCAircraft* StartOnRoute(UWorld* World, UAircraftTypeData* Type, const TCHAR* Callsign, ATaxiRoute* Route, float StartCm, float EndCm);
	TArray<FVector> Arc(const FVector& From, const FVector2D& In, const FVector2D& Out, float RadiusCm);
	// ATCFlightTests.cpp
	UAircraftTypeData* FleetType(const TCHAR* ICAO);
}

namespace ATCPhase2Test
{
	int32 AddNode(UTaxiGraphData* Graph, const FVector& Location)
	{
		FTaxiGraphNode& Added = Graph->Nodes.AddDefaulted_GetRef();
		Added.Location = Location;
		return Graph->Nodes.Num() - 1;
	}

	int32 AddEdge(UTaxiGraphData* Graph, int32 A, int32 B, const TArray<FVector>& Points, ETaxiEdgeKind Kind)
	{
		FTaxiGraphEdge& Added = Graph->Edges.AddDefaulted_GetRef();
		Added.A = A;
		Added.B = B;
		Added.Points = Points;
		Added.Kind = Kind;
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			Added.LengthCm += FVector::Dist(Points[Index - 1], Points[Index]);
		}
		Added.TangentA = FVector2D(Points[1] - Points[0]).GetSafeNormal();
		Added.TangentB = FVector2D(Points.Last() - Points[Points.Num() - 2]).GetSafeNormal();
		Graph->Nodes[A].Edges.Add(Graph->Edges.Num() - 1);
		Graph->Nodes[B].Edges.Add(Graph->Edges.Num() - 1);
		return Graph->Edges.Num() - 1;
	}

	/** A route along these points as they are (no rounding): the bends exactly as given. */
	ATaxiRoute* MakeExactRoute(UWorld* World, const TArray<FVector>& Points)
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

	/** A box of static world (a building, a mast) SizeCm big with its foot at Foot. */
	AStaticMeshActor* MakeBox(UWorld* World, const FVector& Foot, const FVector& SizeCm)
	{
		UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		AStaticMeshActor* Box = World->SpawnActorDeferred<AStaticMeshActor>(AStaticMeshActor::StaticClass(), FTransform(Foot + FVector(0.0, 0.0, SizeCm.Z * 0.5)));
		// Stationary: not movable (what the check takes as the static world), but its mesh may be set during play
		Box->GetStaticMeshComponent()->SetMobility(EComponentMobility::Stationary);
		Box->GetStaticMeshComponent()->SetStaticMesh(Cube);
		Box->SetActorScale3D(SizeCm / 100.f);
		Box->FinishSpawning(FTransform(FRotator::ZeroRotator, Foot + FVector(0.0, 0.0, SizeCm.Z * 0.5), SizeCm / 100.f));
		// Queries see a new body once the physics scene has run a frame
		for (int32 Frame = 0; Frame < 3; ++Frame)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 1.f / 30.f);
		}
		return Box;
	}

	/** Main gear poses straight along +X from FromCm to ToCm, every StepCm. */
	TArray<FTransform> Straight(float FromCm, float ToCm, float StepCm)
	{
		TArray<FTransform> Poses;
		for (float X = FromCm; X <= ToCm; X += StepCm)
		{
			Poses.Add(FTransform(FRotator::ZeroRotator, FVector(X, 0.0, 0.0)));
		}
		return Poses;
	}

	void Tick(UWorld* World, float Seconds)
	{
		for (float Done = 0.f; Done < Seconds; Done += 1.f / 30.f)
		{
			++GFrameCounter;
			World->Tick(LEVELTICK_All, 1.f / 30.f);
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCStandLeadInGoalTest, "ATCSim.Phase2.StandLeadInGoal", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * B7 (Y74): the stand's node lies at the taxilane end of its lead-in line, and the turn from the taxilane joins that line
 * 20 m further on, facing the stand. The node itself is not reached facing the stand from anywhere; with the lead-in line's
 * nodes between it and the parking place as goals the way is found, over that turn.
 */
bool FATCStandLeadInGoalTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase2Test;
	UTaxiGraphData* Graph = NewObject<UTaxiGraphData>();
	// The lead-in line north (+Y) from the stand's node to past the parking place (70 m north of the node)
	const int32 StandNode = AddNode(Graph, FVector(0, 0, 0));
	const int32 Lead1 = AddNode(Graph, FVector(0, 1700, 0));
	const int32 Lead2 = AddNode(Graph, FVector(0, 2000, 0));
	const int32 Lead3 = AddNode(Graph, FVector(0, 8000, 0));
	Graph->Nodes[StandNode].Stand = TEXT("Stand.Test.Y74");
	AddEdge(Graph, StandNode, Lead1, { FVector(0, 0, 0), FVector(0, 1700, 0) }, ETaxiEdgeKind::LeadIn);
	AddEdge(Graph, Lead1, Lead2, { FVector(0, 1700, 0), FVector(0, 2000, 0) }, ETaxiEdgeKind::LeadIn);
	AddEdge(Graph, Lead2, Lead3, { FVector(0, 2000, 0), FVector(0, 8000, 0) }, ETaxiEdgeKind::LeadIn);
	// The taxilane 5 m south of the stand's node, going west; a 25 m turn from it north onto the lead-in line at Lead2
	const int32 West = AddNode(Graph, FVector(-30000, -500, 0));
	const int32 Join = AddNode(Graph, FVector(2500, -500, 0));
	const int32 East = AddNode(Graph, FVector(30000, -500, 0));
	AddEdge(Graph, East, Join, { FVector(30000, -500, 0), FVector(2500, -500, 0) }, ETaxiEdgeKind::Taxiway);
	AddEdge(Graph, Join, West, { FVector(2500, -500, 0), FVector(-30000, -500, 0) }, ETaxiEdgeKind::Taxiway);
	const int32 Turn = AddEdge(Graph, Join, Lead2, ATCTest::Arc(FVector(2500, -500, 0), FVector2D(-1, 0), FVector2D(0, 1), 2500.f), ETaxiEdgeKind::Taxiway);

	const FTransform Park(FRotator(0.0, 90.0, 0.0), FVector(0, 7000, 0));   // facing +Y, the main gear 70 m up the line
	FTaxiPlanRequest Request;
	Request.OwnStand = TEXT("Stand.Test.Y74");
	Request.GoalNodes = { StandNode };
	Request.GoalHeading = FVector2D(Park.GetRotation().GetForwardVector());
	Request.Start = Graph->Locate(FVector(20000, -500, 0), FVector2D(-1, 0), 400.f);
	TestTrue(TEXT("started on the taxilane going west"), Request.Start.IsValid());
	TestFalse(TEXT("its node is not reached facing the stand (as Y74 before)"), ATCTaxiPlanner::FindRoute(*Graph, Request).IsValid());

	const TArray<int32> More = ATCTaxiPlanner::LeadInGoals(*Graph, StandNode, Park);
	TestTrue(TEXT("the lead-in line's nodes before the parking place are further goals"), More.Contains(Lead1) && More.Contains(Lead2));
	TestFalse(TEXT("not the one past the parking place"), More.Contains(Lead3));
	Request.GoalNodes.Append(More);
	const FTaxiPlan Plan = ATCTaxiPlanner::FindRoute(*Graph, Request);
	TestTrue(TEXT("with them the way is found"), Plan.IsValid());
	TestTrue(TEXT("over the turn from the taxilane onto its lead-in line"), Plan.IsValid() && Plan.Edges.Last() == Turn);

	// A stand whose node is where it parks gets no further goals (the other stands keep their routes)
	const FTransform AtNode(FRotator(0.0, 90.0, 0.0), FVector(0, 0, 0));
	TestEqual(TEXT("parked on its node: no further goals"), ATCTaxiPlanner::LeadInGoals(*Graph, StandNode, AtNode).Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTypeTurningTest, "ATCSim.Phase2.TypeTurning", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * B9: every type its own nose wheel steering limit and turn radii (no single radius); a route with a bend tighter than
 * a type can make is rejected for that type and not for a smaller one; taxiing through a 30 m bend the nose wheel's angle
 * is what the bend asks of its wheelbase.
 */
bool FATCTypeTurningTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase2Test;
	UAircraftTypeData* E190 = ATCTest::FleetType(TEXT("E190"));
	UAircraftTypeData* B738 = ATCTest::FleetType(TEXT("B738"));
	UAircraftTypeData* B77W = ATCTest::FleetType(TEXT("B77W"));
	UAircraftTypeData* A388 = ATCTest::FleetType(TEXT("A388"));
	if (!TestTrue(TEXT("fleet types loaded"), E190 && B738 && B77W && A388))
	{
		return false;
	}
	for (const UAircraftTypeData* Type : { E190, B738, B77W, A388 })
	{
		AddInfo(FString::Printf(TEXT("%s: wheelbase %.1f m, steering %.0f deg, least radius %.1f m, taxi radius %.1f m"), *Type->ICAOType.ToString(), Type->WheelbaseM,
			Type->GetMaxNoseSteeringDeg(), Type->GetMinTurnRadiusCm() / 100.f, Type->GetTaxiTurnRadiusCm() / 100.f));
	}
	TestTrue(TEXT("code E/F taxi radius at least 45 m"), B77W->GetTaxiTurnRadiusCm() >= 4500.f && A388->GetTaxiTurnRadiusCm() >= 4500.f);
	TestTrue(TEXT("code C taxi radius at least 30 m"), B738->GetTaxiTurnRadiusCm() >= 3000.f && E190->GetTaxiTurnRadiusCm() >= 3000.f);
	TestTrue(TEXT("the A380 needs more room than the E190"), A388->GetMinTurnRadiusCm() > E190->GetMinTurnRadiusCm() * 1.5f);
	TestTrue(TEXT("steering limits per type"), E190->GetMaxNoseSteeringDeg() != A388->GetMaxNoseSteeringDeg());

	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimTurningWorld"));
	// A quarter bend between the least radius of the E190 and that of the A380
	const float Radius = 0.5f * (E190->GetMinTurnRadiusCm() * 1.1f + A388->GetMinTurnRadiusCm() * 0.9f);
	// (points every 2.5 m or so all along, so the spline makes no bend of its own between far and near points)
	TArray<FVector> Points;
	for (float X = -4000.f; X < 0.f; X += 250.f)
	{
		Points.Add(FVector(X, 0, 0));
	}
	Points.Append(ATCTest::Arc(FVector(0, 0, 0), FVector2D(1, 0), FVector2D(0, 1), Radius));
	const FVector ArcEnd = Points.Last();
	for (float Y = 250.f; Y <= 4000.f; Y += 250.f)
	{
		Points.Add(ArcEnd + FVector(0, Y, 0));
	}
	ATaxiRoute* Bend = MakeExactRoute(World, Points);
	FString Why;
	TestFalse(FString::Printf(TEXT("a %.0f m bend is rejected for the A380"), Radius / 100.f), ATCTaxiPlanner::CanTaxi(Bend, A388, &Why));
	TestTrue(TEXT("with the reason"), Why.Contains(TEXT("bend")) || Why.Contains(TEXT("radius")) || Why.Contains(TEXT(" m")));
	TestTrue(FString::Printf(TEXT("and taken by the E190 (%s)"), *Why), ATCTaxiPlanner::CanTaxi(Bend, E190, nullptr));

	// Taxiing a 30 m bend: tan(nose wheel) = wheelbase / radius
	UAircraftTypeData* Narrow = ATCTest::MakeNarrowBody();
	// (a 30 m arc with points every 2.5 m or so all along: a spline through few far points bends tighter at the ends of an arc)
	TArray<FVector> CornerPoints;
	for (float X = 0.f; X < 20000.f; X += 250.f)
	{
		CornerPoints.Add(FVector(X, 0, 0));
	}
	CornerPoints.Append(ATCTest::Arc(FVector(20000, 0, 0), FVector2D(1, 0), FVector2D(0, 1), 3000.f));
	const FVector CornerEnd = CornerPoints.Last();
	for (float Y = 250.f; Y <= 20000.f; Y += 250.f)
	{
		CornerPoints.Add(CornerEnd + FVector(0, Y, 0));
	}
	ATaxiRoute* Corner = MakeExactRoute(World, CornerPoints);
	AATCAircraft* Aircraft = ATCTest::StartOnRoute(World, Narrow, TEXT("TURN1"), Corner, 0.f, -1.f);
	float MaxSteer = 0.f;
	for (float Seconds = 0.f; Seconds < 120.f && Aircraft->TaxiController->GetState() != ETaxiState::Arrived; Seconds += 1.f / 30.f)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 1.f / 30.f);
		MaxSteer = FMath::Max(MaxSteer, FMath::Abs(Aircraft->Movement->GetSteeringDeg()));
	}
	const float Expected = FMath::RadiansToDegrees(FMath::Atan(Narrow->GetWheelbaseCm() / 3000.f));
	TestTrue(FString::Printf(TEXT("nose wheel %.1f deg in the 30 m bend (wheelbase %.1f m: %.1f deg)"), MaxSteer, Narrow->WheelbaseM, Expected), FMath::Abs(MaxSteer - Expected) < 5.f);
	TestTrue(TEXT("it got through"), Aircraft->TaxiController->GetState() == ETaxiState::Arrived);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCCrossingSlotTest, "ATCSim.Phase2.CrossingSlot", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * B5: a crossing goes in front of a landing when the landing's time to the threshold leaves the crossing and a margin,
 * never inside 2 NM (instead of the runway shut for every landing for 120 s from far out).
 */
bool FATCCrossingSlotTest::RunTest(const FString& Parameters)
{
	const float Speed = 140.f * ATCUnits::KnotsToCms;   // 72 m/s
	float Eta = 0.f;
	TestTrue(TEXT("12 km out: a 60 s crossing goes first"), ATrafficDirector::LeavesCrossingSlot(12000.f, Speed, 60.f, 3704.f, 30.f, &Eta));
	TestTrue(FString::Printf(TEXT("its time to the threshold about 158 s (%.0f s)"), Eta), FMath::Abs(Eta - 158.f) < 5.f);
	TestFalse(TEXT("6 km out: not for a 60 s crossing with 30 s to spare (75 s)"), ATrafficDirector::LeavesCrossingSlot(6000.f, Speed, 60.f, 3704.f, 30.f));
	TestTrue(TEXT("6 km out: a 30 s crossing does"), ATrafficDirector::LeavesCrossingSlot(6000.f, Speed, 30.f, 3704.f, 30.f));
	TestFalse(TEXT("never inside 2 NM, however short the crossing"), ATrafficDirector::LeavesCrossingSlot(3500.f, Speed, 5.f, 3704.f, 30.f));
	TestFalse(TEXT("no crossing time known: no slot"), ATrafficDirector::LeavesCrossingSlot(12000.f, Speed, 0.f, 3704.f, 30.f));
	TestTrue(TEXT("a slow approach counts as 100 kt at least"), ATrafficDirector::LeavesCrossingSlot(8000.f, 10.f, 60.f, 3704.f, 30.f, &Eta) && Eta < 160.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCObstacleSweepTest, "ATCSim.Phase2.ObstacleSweep", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * B10: vehicles and helicopters registered in an aircraft's swept area are found (not one beside it, not a helicopter in
 * the air); buildings and masts in it too, not one beside it, not something low under the wings, not what it already
 * touches where it stands (a docked jet bridge).
 */
bool FATCObstacleSweepTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase2Test;
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimObstacleWorld"));
	UGroundObstacleSubsystem* Obstacles = World->GetSubsystem<UGroundObstacleSubsystem>();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	const TArray<FTransform> Poses = Straight(0.f, 8000.f, 200.f);
	if (!TestNotNull(TEXT("the obstacle registry is there"), Obstacles))
	{
		ATCTest::DestroyPlayWorld(World);
		return false;
	}

	AActor* Van = World->SpawnActor<AActor>();
	Van->SetRootComponent(NewObject<USceneComponent>(Van));
	Van->GetRootComponent()->RegisterComponent();
	Van->SetActorLocation(FVector(6000, 0, 0));
	Obstacles->Register(Van, EGroundObstacleKind::Vehicle, 300.f, 120.f, 250.f);
	FGroundObstacleHit Hit;
	TestTrue(TEXT("a van on its way is found"), Obstacles->FindInSweep(Type, Poses, 100.f, nullptr, Hit));
	TestTrue(TEXT("as a vehicle, with the part that would hit it"), Hit.Actor == Van && Hit.Kind == EGroundObstacleKind::Vehicle && !Hit.Part.IsEmpty());
	Van->SetActorLocation(FVector(6000, 3000, 0));
	Obstacles->Register(Van, EGroundObstacleKind::Vehicle, 300.f, 120.f, 250.f);
	TestFalse(TEXT("not 30 m beside its way (wing 18 m)"), Obstacles->FindInSweep(Type, Poses, 100.f, nullptr, Hit));

	// The pushback rule: a standing van at the start (service round) is passed over, a moving one behind it is not
	Van->SetActorLocation(FVector(1000, 0, 0));
	Obstacles->Register(Van, EGroundObstacleKind::Vehicle, 300.f, 120.f, 250.f);
	Obstacles->SetMoving(Van, false);
	FGroundObstacleHit Standing;
	TestFalse(TEXT("only a standing van: no pushback hold"), Obstacles->FindBlockingInSweep(Type, Poses, 100.f, nullptr, Hit, &Standing));
	TestTrue(TEXT("but it is reported"), Standing.Actor == Van);
	AActor* Driving = World->SpawnActor<AActor>();
	Driving->SetRootComponent(NewObject<USceneComponent>(Driving));
	Driving->GetRootComponent()->RegisterComponent();
	Driving->SetActorLocation(FVector(6000, 0, 0));
	Obstacles->Register(Driving, EGroundObstacleKind::Vehicle, 300.f, 120.f, 250.f);
	Obstacles->SetMoving(Driving, true);
	TestTrue(TEXT("a moving van behind the standing one holds it"), Obstacles->FindBlockingInSweep(Type, Poses, 100.f, nullptr, Hit) && Hit.Actor == Driving);
	Obstacles->Unregister(Driving);
	Obstacles->Unregister(Van);

	AActor* Heli = World->SpawnActor<AActor>();
	Heli->SetRootComponent(NewObject<USceneComponent>(Heli));
	Heli->GetRootComponent()->RegisterComponent();
	Heli->SetActorLocation(FVector(6000, 0, 3000));
	Obstacles->Register(Heli, EGroundObstacleKind::Helicopter, 600.f, 600.f, 450.f);
	TestFalse(TEXT("a helicopter 30 m up is not in the way"), Obstacles->FindInSweep(Type, Poses, 100.f, nullptr, Hit));
	Heli->SetActorLocation(FVector(6000, 0, 0));
	Obstacles->Register(Heli, EGroundObstacleKind::Helicopter, 600.f, 600.f, 450.f);
	TestTrue(TEXT("one on the ground is"), Obstacles->FindInSweep(Type, Poses, 100.f, nullptr, Hit) && Hit.Kind == EGroundObstacleKind::Helicopter);
	Obstacles->Unregister(Heli);

	// The static world: a 10 m mast ahead, one 30 m beside, a 0.5 m block under the wing, one it touches already
	// (static: a new box each time, a static one cannot be moved during play)
	AStaticMeshActor* Mast = MakeBox(World, FVector(6000, 0, 0), FVector(300, 300, 1000));
	TestTrue(TEXT("a mast on its way is found"), UGroundObstacleSubsystem::FindStaticInSweep(World, Type, Poses, 100.f, nullptr, Hit));
	TestTrue(TEXT("that mast, as static"), Hit.Actor == Mast && Hit.bStatic);
	Mast->Destroy();
	AStaticMeshActor* Beside = MakeBox(World, FVector(6000, 3000, 0), FVector(300, 300, 1000));
	TestFalse(TEXT("not 30 m beside its way"), UGroundObstacleSubsystem::FindStaticInSweep(World, Type, Poses, 100.f, nullptr, Hit));
	Beside->Destroy();
	AStaticMeshActor* Low = MakeBox(World, FVector(6000, 1200, 0), FVector(400, 400, 50));
	TestFalse(TEXT("not a 0.5 m block under the wing"), UGroundObstacleSubsystem::FindStaticInSweep(World, Type, Poses, 100.f, nullptr, Hit));
	Low->Destroy();
	MakeBox(World, FVector(0, 0, 0), FVector(300, 300, 1000));
	TestFalse(TEXT("not what it touches where it stands (a docked jet bridge)"), UGroundObstacleSubsystem::FindStaticInSweep(World, Type, Poses, 100.f, nullptr, Hit));

	// A pushback's poses: tail first, the nose a wheelbase further along the way than the main gear
	TArray<FTransform> Push;
	UGroundObstacleSubsystem::PushbackPoses({ FVector(0, 0, 0), FVector(-6000, 0, 0) }, Type->GetWheelbaseCm(), 200.f, Push);
	TestTrue(FString::Printf(TEXT("pushback poses every 2 m (%d)"), Push.Num()), Push.Num() >= 25);
	TestTrue(TEXT("its nose points back to the stand (tail first)"), Push.Num() > 0 && (Push.Last().GetRotation().GetForwardVector() | FVector(1, 0, 0)) > 0.99f);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCTaxiLookAheadTest, "ATCSim.Phase2.TaxiLookAhead", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** B10: a taxiing aircraft stops short of a vehicle that drives across its way, braking (not at once), and goes on when it is gone. */
bool FATCTaxiLookAheadTest::RunTest(const FString& Parameters)
{
	using namespace ATCPhase2Test;
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimLookAheadWorld"));
	UGroundObstacleSubsystem* Obstacles = World->GetSubsystem<UGroundObstacleSubsystem>();
	UAircraftTypeData* Type = ATCTest::MakeNarrowBody();
	ATaxiRoute* Taxiway = ATCTest::MakeTaxiway(World, { FVector(0, 0, 0), FVector(60000, 0, 0) });
	AActor* Van = World->SpawnActor<AActor>();
	Van->SetRootComponent(NewObject<USceneComponent>(Van));
	Van->GetRootComponent()->RegisterComponent();
	Van->SetActorLocation(FVector(25000, 0, 0));
	Obstacles->Register(Van, EGroundObstacleKind::Vehicle, 300.f, 120.f, 250.f);
	Obstacles->SetMoving(Van, true);
	AATCAircraft* Aircraft = ATCTest::StartOnRoute(World, Type, TEXT("LOOK1"), Taxiway, 0.f, -1.f);

	float MaxDecel = 0.f, LastSpeed = 0.f;
	for (float Seconds = 0.f; Seconds < 60.f; Seconds += 1.f / 30.f)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 1.f / 30.f);
		const float Speed = Aircraft->Movement->Speed;
		MaxDecel = FMath::Max(MaxDecel, (LastSpeed - Speed) * 30.f);
		LastSpeed = Speed;
	}
	const float NoseX = Aircraft->GetActorLocation().X + Type->GetNoseOffsetCm();
	TestTrue(FString::Printf(TEXT("stopped short of the van (nose %.1f m before it)"), (25000.f - 300.f - NoseX) / 100.f), NoseX < 25000.f - 300.f && Aircraft->Movement->Speed < 10.f);
	TestTrue(FString::Printf(TEXT("braking at most 3 m/s2 (%.1f)"), MaxDecel / 100.f), MaxDecel < 300.f);
	TestTrue(TEXT("it did start taxiing"), Aircraft->GetActorLocation().X > 3000.f);

	Obstacles->Unregister(Van);
	Van->Destroy();
	for (float Seconds = 0.f; Seconds < 180.f && Aircraft->TaxiController->GetState() != ETaxiState::Arrived; Seconds += 1.f / 30.f)
	{
		++GFrameCounter;
		World->Tick(LEVELTICK_All, 1.f / 30.f);
	}
	TestTrue(TEXT("went on and arrived once the van was gone"), Aircraft->TaxiController->GetState() == ETaxiState::Arrived);
	ATCTest::DestroyPlayWorld(World);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCGateTypesTest, "ATCSim.Phase2.GateTypes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** ATC.CheckAllGates: the types a gate takes are the ones PickType chooses from (size, cargo, a weight above 0). */
bool FATCGateTypesTest::RunTest(const FString& Parameters)
{
	UAircraftTypeData* Freighter = NewObject<UAircraftTypeData>();
	Freighter->ICAOType = TEXT("B744");
	Freighter->AerodromeCode = EAerodromeCode::E;
	UAircraftTypeData* Wide = NewObject<UAircraftTypeData>();
	Wide->ICAOType = TEXT("B789");
	Wide->AerodromeCode = EAerodromeCode::E;
	UAircraftTypeData* Narrow = NewObject<UAircraftTypeData>();
	Narrow->ICAOType = TEXT("A320");
	UAircraftTypeData* Never = NewObject<UAircraftTypeData>();
	Never->ICAOType = TEXT("E190");
	UTrafficMixData* Mix = NewObject<UTrafficMixData>();
	Mix->AircraftClass = AATCAircraft::StaticClass();
	for (UAircraftTypeData* Type : { Freighter, Wide, Narrow, Never })
	{
		FTrafficMixEntry& Entry = Mix->Entries.AddDefaulted_GetRef();
		Entry.Type = Type;
		Entry.Airlines = { TEXT("KLM") };
		Entry.Weight = Type == Never ? 0.f : 1.f;
	}
	UWorld* World = ATCTest::MakePlayWorld(TEXT("ATCSimGateTypesWorld"));
	ATrafficDirector* Director = World->SpawnActor<ATrafficDirector>();
	Director->TrafficMix = Mix;
	Director->CargoStands = { TEXT("Stand.Showcase.S1") };
	int32 Index = 0;
	for (const TCHAR* StandTag : { TEXT("Stand.Showcase.S1"), TEXT("Stand.Showcase.S2"), TEXT("Stand.EHAM.Y72") })
	{
		AStand* Stand = World->SpawnActor<AStand>(FVector(0.0, Index * 20000.0, 0.0), FRotator::ZeroRotator);
		Stand->StandTag = FGameplayTag::RequestGameplayTag(StandTag);
		FTrafficGate& Gate = Director->Gates.AddDefaulted_GetRef();
		Gate.Stand = Stand->StandTag;
		Gate.bWideBody = Index < 2;
		++Index;
	}
	TestTrue(TEXT("the cargo stand: the freighter only"), Director->GetGateTypes(0) == TArray<UAircraftTypeData*>{ Freighter });
	TestTrue(TEXT("the wide-body gate: the 787 only"), Director->GetGateTypes(1) == TArray<UAircraftTypeData*>{ Wide });
	TestTrue(TEXT("the narrow-body gate: the A320, not a type with weight 0"), Director->GetGateTypes(2) == TArray<UAircraftTypeData*>{ Narrow });
	TestEqual(TEXT("no gate: no types"), Director->GetGateTypes(7).Num(), 0);
	ATCTest::DestroyPlayWorld(World);
	return true;
}
