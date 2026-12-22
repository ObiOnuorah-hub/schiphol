#include "FormationFlyby.h"
#include "AirportData.h"
#include "AirportSubsystem.h"
#include "ATCSoundComponent.h"
#include "ATCUnits.h"
#include "TaxiGraphData.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/GameInstance.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameplayTagContainer.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarFlybyMinutes(TEXT("atc.FlybyMinutes"), 5.f,
		TEXT("Minutes after the start of a session on Schiphol that four F-16s fly low along runway 27 (0 = not by itself; ATC.Flyby starts it now)"));
	TAutoConsoleVariable<int32> CVarFlybyLook(TEXT("atc.FlybyLook"), 0,
		TEXT("The desktop view follows F-16 number 1..4 of the flyby; 0 = off (for checks and pictures)"));

	const TCHAR* F16Mesh = TEXT("/Game/f16e/general_dynamics_f-16d_block_60/StaticMeshes/general_dynamics_f-16d_block_60_GearUp.general_dynamics_f-16d_block_60_GearUp");

	constexpr double Gravity = 981.0;
	constexpr double FormationKt = 410.0;
	constexpr double LowCm = 9144.0;              // 300 ft over the runway
	constexpr double ApproachCm = 33000.0;        // 1080 ft far out
	constexpr double ClimbOutCm = 45000.0;        // 1500 ft when it is gone
	constexpr double StartBeforeCm = 1400000.0;   // appears 14 km before the threshold: a dot on the horizon
	constexpr double EndAfterCm = 3000000.0;      // gone 30 km past the runway
	constexpr double TowerPassCm = 6500.0;        // number 3 passes the middle of the tower at 65 m
	constexpr double MinTowerCm = 4500.0;         // and never closer than 45 m
	constexpr double PassAboveEyeCm = 600.0;      // a little above the eyes in the cab: over the console screens, in the glass
	constexpr double DipCm = 1200.0;              // number 3 dips this much on its way to the tower
	constexpr double ShowRollDeg = 75.0;          // and rolls its cockpit towards the cab as it passes
	constexpr double BreakBeforeTowerCm = 460000.0;
	constexpr double PassAheadSeconds = 1.5;      // number 3 is at the tower just before the others are abeam of it
	constexpr double F16LengthCm = 1503.0;

	/** Places in the diamond: back, right, up of the leader (cm). Number 3 flies on the tower side (left, south). */
	const FVector Slots[4] = { FVector(0.0, 0.0, 0.0), FVector(-1200.0, 1300.0, -100.0), FVector(-1200.0, -1300.0, -100.0), FVector(-2400.0, 0.0, -300.0) };

	double Smooth(double X)
	{
		X = FMath::Clamp(X, 0.0, 1.0);
		return X * X * (3.0 - 2.0 * X);
	}

	/** Ornstein-Uhlenbeck: drifts at random and is always pulled back to 0; Sigma is how much, Tau how slowly (s). */
	float Wander(float Value, float Sigma, float Tau, float Dt, FRandomStream& Random)
	{
		const float U1 = FMath::Max(Random.FRand(), 1e-6f);
		const float Gauss = FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * PI * Random.FRand());
		return Value - Value * Dt / Tau + Sigma * FMath::Sqrt(2.f * Dt / Tau) * Gauss;
	}

	/** Wing rock: right, left, right, left in 2.6 s, softly in and out (deg). */
	float WingRock(float T)
	{
		return T >= 0.f && T <= 2.6f ? 20.f * FMath::Sin(2.f * PI * T / 1.3f) * FMath::Sin(PI * T / 2.6f) : 0.f;
	}

	void StartFlybyCommand(const TArray<FString>& Args, UWorld* World)
	{
		UFlybySubsystem* Flybys = World ? World->GetSubsystem<UFlybySubsystem>() : nullptr;
		if (!Flybys || !Flybys->StartFlyby())
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Flyby: no flyby here (a game world with runway 09/27 is needed)"));
		}
	}

	FAutoConsoleCommandWithWorldAndArgs FlybyCommand(TEXT("ATC.Flyby"), TEXT("ATC.Flyby: four F-16s low along runway 27 now (atc.FlybyLook 1..4 follows one)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&StartFlybyCommand));
}

AFormationFlyby::AFormationFlyby()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	BreakPath = CreateDefaultSubobject<USplineComponent>(TEXT("BreakPath"));
	BreakPath->SetupAttachment(RootComponent);
}

FVector AFormationFlyby::Frame(double AlongCm, double LeftCm, double UpCm) const
{
	return Threshold + Along * AlongCm + Left * LeftCm + FVector(0.0, 0.0, UpCm);
}

double AFormationFlyby::AlongOf(const FVector& Location) const
{
	return FVector::DotProduct(FVector(Location.X - Threshold.X, Location.Y - Threshold.Y, 0.0), Along);
}

double AFormationFlyby::LeaderHeight(double AlongCm) const
{
	// Down from far out to 300 ft before the threshold, level over the runway, then a slow climb into the distance
	const double Down = Smooth((AlongCm + 900000.0) / 600000.0);
	const double Up = Smooth((AlongCm - RunwayLengthCm - 80000.0) / 800000.0);
	return FMath::Lerp(ApproachCm, LowCm, Down) + (ClimbOutCm - LowCm) * Up;
}

FVector AFormationFlyby::LeaderPlan(double Time) const
{
	const double AlongCm = StartAlongCm + SpeedCms * Time;
	return Frame(AlongCm, 0.0, LeaderHeight(AlongCm));
}

FVector AFormationFlyby::SlotOf(int32 Index) const
{
	const FJet& Lead = Jets[0];
	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Lead.Velocity.Y, Lead.Velocity.X));
	return Lead.Location + FRotator(0.0, Yaw, 0.0).RotateVector(Slots[Index]);
}

FVector AFormationFlyby::GetJetLocation(int32 Index) const
{
	return Jets.IsValidIndex(Index) ? Jets[Index].Location : FVector::ZeroVector;
}

bool AFormationFlyby::Setup()
{
	UWorld* World = GetWorld();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
	const FTaxiGraphRunway* Runway = Graph ? Graph->Runways.FindByPredicate([](const FTaxiGraphRunway& Candidate) { return Candidate.Ref == FName(TEXT("09/27")); }) : nullptr;
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, F16Mesh);
	if (!Runway || !Mesh)
	{
		UE_LOG(LogATC, Warning, TEXT("F-16 flyby: %s"), !Runway ? TEXT("no runway 09/27 in this map") : TEXT("no F-16 model (/Game/f16e, gear up)"));
		return false;
	}

	// Runway 27 starts at end B and runs west to A; heights are over its threshold
	Along = (Runway->A - Runway->B).GetSafeNormal2D();
	Left = FVector(Along.Y, -Along.X, 0.0);
	RunwayLengthCm = FVector::Dist2D(Runway->A, Runway->B);
	Threshold = Runway->B;
	FHitResult Hit;
	if (World->LineTraceSingleByChannel(Hit, Threshold + FVector(0.0, 0.0, 50000.0), Threshold - FVector(0.0, 0.0, 50000.0), ECC_WorldStatic))
	{
		Threshold.Z = Hit.ImpactPoint.Z;
	}
	TowerEye = FVector(0.0, 0.0, Threshold.Z + 9400.0);
	const UAirportData* Airport = UAirportData::FindForWorld(World);
	if (const FTowerPosition* Tower = Airport ? Airport->FindTower(FGameplayTag::RequestGameplayTag(TEXT("Tower.EHAM.Centrum"), false)) : nullptr)
	{
		TowerEye = Tower->Transform.GetLocation() + FVector(0.0, 0.0, Tower->EyeHeightM * ATCUnits::MetersToCm);
	}

	SpeedCms = FormationKt * ATCUnits::KnotsToCms;
	StartAlongCm = -StartBeforeCm;
	BreakAlongCm = AlongOf(TowerEye) - BreakBeforeTowerCm;

	// The model is 15 m long, nose along -Y: turned a quarter so the nose is along the flight
	const FVector Extent = Mesh->GetBounds().BoxExtent;
	const double Scale = Extent.Y > 1.0 ? F16LengthCm / (2.0 * Extent.Y) : 1.0;
	FATCSoundParams Roar;
	Roar.NoiseLevel = 1.f;
	Roar.NoiseCutoffHz = 3200.f;
	Roar.Gusts = 0.15f;
	Roar.ToneHz = 2400.f;
	Roar.ToneLevel = 0.04f;
	Roar.GlideSeconds = 0.5f;

	Jets.SetNum(4);
	const double H = 0.25;
	const FVector LeadStart = LeaderPlan(0.0);
	const FVector LeadVelocity = (LeaderPlan(H) - LeaderPlan(-H)) / (2.0 * H);
	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Along.Y, Along.X));
	for (int32 Index = 0; Index < 4; ++Index)
	{
		FJet& Jet = Jets[Index];
		Jet.Random.Initialize(int32(0xF16) + 977 * Index + FMath::Rand());
		// Each pilot his own hands: the leader flies smooth and steady, the others correct a little firmer or a little later
		Jet.Omega = Index == 0 ? 0.55f : Jet.Random.FRandRange(0.75f, 0.95f);
		Jet.Damping = Jet.Random.FRandRange(0.6f, 0.8f);
		Jet.Reaction = Jet.Random.FRandRange(0.3f, 0.5f);
		Jet.Location = LeadStart + FRotator(0.0, Yaw, 0.0).RotateVector(Slots[Index]);
		Jet.Velocity = LeadVelocity;

		UStaticMeshComponent* Body = NewObject<UStaticMeshComponent>(this, *FString::Printf(TEXT("F16_%d"), Index + 1));
		Body->SetStaticMesh(Mesh);
		Body->SetMobility(EComponentMobility::Movable);
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Body->SetupAttachment(RootComponent);
		Body->SetUsingAbsoluteLocation(true);
		Body->SetUsingAbsoluteRotation(true);
		Body->SetWorldScale3D(FVector(Scale));
		Body->RegisterComponent();
		Meshes.Add(Body);

		UATCSoundComponent* Sound = NewObject<UATCSoundComponent>(this, *FString::Printf(TEXT("F16_%d_Sound"), Index + 1));
		Sound->SetupAttachment(Body);
		Sound->RegisterComponent();
		Sound->SetParams(Roar);
		Sounds.Add(Sound);
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		UpdateAttitude(Index, 0.f);
	}
	UE_LOG(LogATC, Display, TEXT("F-16 flyby: four F-16s %.0f km out on runway 27, %.0f kt; the tower is %.0f m along the runway and %.0f m to the side, its eyes %.0f m up (model scale %.2f)"),
		StartBeforeCm / 100000.0, FormationKt, AlongOf(TowerEye) / 100.0, FVector::DotProduct(TowerEye - Threshold, Left) / 100.0, (TowerEye.Z - Threshold.Z) / 100.0, Scale);
	return true;
}

void AFormationFlyby::StartBreak()
{
	// Number 3 banks away from the others, down a little and faster, towards a pass just beside the tower at the
	// height of the cab windows; then a climbing turn back towards the formation, and its place again (Rejoin)
	FJet& Three = Jets[2];
	BreakStart = Seconds;
	const FVector PassDir = Along * FMath::Cos(FMath::DegreesToRadians(12.0)) + Left * FMath::Sin(FMath::DegreesToRadians(12.0));
	const FVector PassRight(-PassDir.Y, PassDir.X, 0.0);
	const FVector Pass = FVector(TowerEye.X, TowerEye.Y, TowerEye.Z + PassAboveEyeCm) + PassRight * TowerPassCm;
	const double PassAlong = AlongOf(Pass);
	const double PassLeft = FVector::DotProduct(Pass - Threshold, Left);
	const FVector Climb = Frame(PassAlong + 180000.0, PassLeft + 15000.0, 30000.0);
	const FVector ClimbDir = Along * FMath::Cos(FMath::DegreesToRadians(35.0)) - Left * FMath::Sin(FMath::DegreesToRadians(35.0));
	const double JoinAlong = PassAlong + 420000.0;
	const FVector Join = Frame(JoinAlong, 30000.0, LeaderHeight(JoinAlong) + 6000.0);
	const FVector Points[4] = { Three.Location, Pass, Climb, Join };
	const FVector Dirs[4] = { Along, PassDir, ClimbDir, Along };

	BreakPath->ClearSplinePoints(false);
	for (const FVector& Point : Points)
	{
		BreakPath->AddSplinePoint(Point, ESplineCoordinateSpace::World, false);
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		const double In = FVector::Dist(Points[FMath::Max(Index - 1, 0)], Points[FMath::Max(Index, 1)]);
		const double Out = FVector::Dist(Points[FMath::Min(Index, 2)], Points[FMath::Min(Index + 1, 3)]);
		BreakPath->SetTangentsAtSplinePoint(Index, Dirs[Index] * In, Dirs[Index] * Out, ESplineCoordinateSpace::World, false);
	}
	BreakPath->UpdateSpline();
	BreakDistance = 0.0;
	PassDistance = BreakPath->GetDistanceAlongSplineAtSplinePoint(1);

	// Fast enough to be at the tower just before the leader is abeam of it (5 s to get the speed)
	const double ToPass = FMath::Max((AlongOf(TowerEye) - AlongOf(Jets[0].Location)) / SpeedCms - PassAheadSeconds, 8.0);
	PassBoostCms = FMath::Clamp((PassDistance - SpeedCms * ToPass) / (ToPass - 2.5), 10.0 * ATCUnits::KnotsToCms, 80.0 * ATCUnits::KnotsToCms);
	Three.Mode = EMode::Break;
	UE_LOG(LogATC, Display, TEXT("F-16 flyby: number 3 breaks away towards the tower, %.1f km to go at %.0f kt"),
		PassDistance / 100000.0, (SpeedCms + PassBoostCms) / ATCUnits::KnotsToCms);
}

void AFormationFlyby::StepJet(int32 Index, const FVector& Target, const FVector& TargetVelocity, const FVector& TargetAccel, float Dt)
{
	FJet& Jet = Jets[Index];
	// Gusty air and the pilot's own small unsteadiness: along (throttle), to the right, up
	Jet.Gust.X = Wander(Jet.Gust.X, 25.f, 1.6f, Dt, Jet.Random);
	Jet.Gust.Y = Wander(Jet.Gust.Y, 45.f, 1.4f, Dt, Jet.Random);
	Jet.Gust.Z = Wander(Jet.Gust.Z, 40.f, 1.2f, Dt, Jet.Random);
	const FVector Forward = Jet.Velocity.GetSafeNormal2D();
	const FVector Right(-Forward.Y, Forward.X, 0.0);
	const FVector Air = Forward * Jet.Gust.X + Right * Jet.Gust.Y + FVector(0.0, 0.0, Jet.Gust.Z);

	// He sees how far he is off a moment late, and corrects for it: sometimes a little late, sometimes a little much
	const float Late = FMath::Min(Dt / Jet.Reaction, 1.f);
	Jet.SeenError += (Target - Jet.Location - Jet.SeenError) * Late;
	Jet.SeenRate += (TargetVelocity - Jet.Velocity - Jet.SeenRate) * Late;
	const FVector Accel = (TargetAccel + Jet.SeenError * (Jet.Omega * Jet.Omega) + Jet.SeenRate * (2.f * Jet.Damping * Jet.Omega) + Air).GetClampedToMaxSize(5.0 * Gravity);
	Jet.Velocity += Accel * Dt;
	Jet.Location += Jet.Velocity * Dt;
	Jet.Accel = Accel;
	Jet.SmoothAccel += (Accel - Jet.SmoothAccel) * FMath::Min(Dt / 0.12f, 1.f);
}

void AFormationFlyby::Step(float Dt)
{
	Seconds += Dt;

	// The leader flies the planned line
	const double H = 0.25;
	const FVector Before = LeaderPlan(Seconds - H), Now = LeaderPlan(Seconds), After = LeaderPlan(Seconds + H);
	StepJet(0, Now, (After - Before) / (2.0 * H), (After - 2.0 * Now + Before) / (H * H), Dt);
	if (BreakStart < 0.0 && AlongOf(Jets[0].Location) >= BreakAlongCm)
	{
		StartBreak();
	}

	// The others their place beside him, as they see him fly
	const FJet& Lead = Jets[0];
	for (int32 Index = 1; Index < 4; ++Index)
	{
		FJet& Jet = Jets[Index];
		FVector Target = SlotOf(Index), Velocity = Lead.Velocity, Accel = Lead.SmoothAccel;
		if (Jet.Mode == EMode::Break)
		{
			const double Length = BreakPath->GetSplineLength();
			auto Speed = [&](double Distance, double Into)
			{
				const double After = (Distance - PassDistance) / FMath::Max(Length - PassDistance, 1.0);
				return Distance <= PassDistance ? SpeedCms + PassBoostCms * Smooth(Into / 5.0)
					: FMath::Lerp(SpeedCms + PassBoostCms, SpeedCms - 1200.0, Smooth(After));   // the climb costs speed
			};
			const double Into = Seconds - BreakStart;
			const double V = Speed(BreakDistance, Into);
			const bool bWasBefore = BreakDistance < PassDistance;
			BreakDistance += V * Dt;
			// Past the tower it rolls over with its cockpit towards the cab (user 08-12-2026): in from 2 s before, out 1 s after
			const double ToPass = (BreakDistance - PassDistance) / FMath::Max(V, 1.0);
			const FVector Heading = Jet.Velocity.GetSafeNormal2D();
			const double TowerSide = FVector::DotProduct(TowerEye - Jet.Location, FVector(-Heading.Y, Heading.X, 0.0)) >= 0.0 ? 1.0 : -1.0;
			Jet.ShowRoll = float(TowerSide * ShowRollDeg * Smooth((ToPass + 2.2) / 1.4) * (1.0 - Smooth((ToPass - 0.3) / 0.8)));
			if (bWasBefore && BreakDistance >= PassDistance)
			{
				UE_LOG(LogATC, Display, TEXT("F-16 flyby: number 3 at the tower, %.0f kt, %.0f m up"), Jet.Velocity.Size() / ATCUnits::KnotsToCms, (Jet.Location.Z - Threshold.Z) / 100.0);
			}
			if (BreakDistance < Length)
			{
				// On the way to the tower it first goes down a little, then up to the windows
				auto PathAt = [&](double Distance)
				{
					const double Dip = Distance < PassDistance ? DipCm * FMath::Sin(PI * Distance / PassDistance) : 0.0;
					return BreakPath->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World) - FVector(0.0, 0.0, Dip);
				};
				const double Step = 2000.0;
				const double Mid = FMath::Clamp(BreakDistance, Step, Length - Step);
				const FVector A = PathAt(Mid - Step), B = PathAt(Mid), C = PathAt(Mid + Step);
				const FVector Tangent = (C - A).GetSafeNormal();
				const double Faster = (Speed(BreakDistance + V * 0.1, Into + 0.1) - V) / 0.1;
				Target = PathAt(BreakDistance);
				Velocity = Tangent * V;
				Accel = (C - 2.0 * B + A) / (Step * Step) * (V * V) + Tangent * Faster;
			}
			else
			{
				// Back to the formation: from where it is, at its own speed, smoothly into its place (no jump)
				Jet.Mode = EMode::Rejoin;
				RejoinStart = Seconds;
				RejoinOffset = Jet.Location - Target;
				RejoinVelocity = Jet.Velocity - Lead.Velocity;
				RejoinSeconds = FMath::Clamp(RejoinOffset.Size() / 1800.0, 25.0, 50.0);
				UE_LOG(LogATC, Display, TEXT("F-16 flyby: number 3 joins up again, %.0f m from its place, in %.0f s"), RejoinOffset.Size() / 100.0, RejoinSeconds);
			}
		}
		if (Jet.Mode == EMode::Rejoin)
		{
			const double U = (Seconds - RejoinStart) / RejoinSeconds;
			if (U >= 1.0)
			{
				Jet.Mode = EMode::Formation;
				UE_LOG(LogATC, Display, TEXT("F-16 flyby: number 3 back in its place"));
			}
			else
			{
				// Hermite from its place and speed against the slot to the slot itself, standing still against it
				const double T = RejoinSeconds;
				const double U2 = U * U, U3 = U2 * U;
				const FVector Drift = RejoinVelocity * T;
				Target += RejoinOffset * (2.0 * U3 - 3.0 * U2 + 1.0) + Drift * (U3 - 2.0 * U2 + U);
				Velocity += (RejoinOffset * (6.0 * U2 - 6.0 * U) + Drift * (3.0 * U2 - 4.0 * U + 1.0)) / T;
				Accel += (RejoinOffset * (12.0 * U - 6.0) + Drift * (6.0 * U - 4.0)) / (T * T);
			}
		}
		StepJet(Index, Target, Velocity, Accel, Dt);
	}

	// Number 3 stays clear of the tower, whatever its pilot does
	FJet& Three = Jets[2];
	const FVector2D FromTower(Three.Location.X - TowerEye.X, Three.Location.Y - TowerEye.Y);
	const double Flat = FromTower.Size();
	if (Flat < ClosestToTowerCm)
	{
		ClosestToTowerCm = Flat;
		BelowEyeAtTowerCm = TowerEye.Z - Three.Location.Z;
	}
	if (Flat < MinTowerCm && Three.Location.Z < TowerEye.Z + 3000.0)
	{
		const FVector2D Out = FromTower.GetSafeNormal() * (MinTowerCm - Flat);
		Three.Location += FVector(Out.X, Out.Y, 0.0);
	}
}

void AFormationFlyby::UpdateAttitude(int32 Index, float Dt)
{
	FJet& Jet = Jets[Index];
	Jet.RollWobble = Wander(Jet.RollWobble, 0.8f, 0.9f, Dt, Jet.Random);
	Jet.PitchWobble = Wander(Jet.PitchWobble, 0.25f, 1.2f, Dt, Jet.Random);
	Jet.YawWobble = Wander(Jet.YawWobble, 0.3f, 1.5f, Dt, Jet.Random);

	// The wings carry it and pull it round: the lift is the acceleration plus gravity, across the flight path
	const FVector Forward = Jet.Velocity.GetSafeNormal();
	const FVector Right = FVector(-Forward.Y, Forward.X, 0.0).GetSafeNormal();
	const FVector Up = (FVector::UpVector - Forward * Forward.Z).GetSafeNormal();
	FVector Lift = Jet.SmoothAccel + FVector(0.0, 0.0, Gravity);
	Lift -= Forward * FVector::DotProduct(Lift, Forward);
	const double Bank = FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Lift, Right), FVector::DotProduct(Lift, Up)));
	const double Alpha = FMath::Clamp(1.6 * Lift.Size() / Gravity, 0.0, 12.0);
	const float RockFor = Jet.WingRockAt >= 0.f ? float(Seconds) - Jet.WingRockAt : -1.f;
	const float RollGoal = float(Bank) + Jet.RollWobble + WingRock(RockFor) + (Jet.Mode == EMode::Break ? Jet.ShowRoll : 0.f);
	// The stick: quick, not instant
	Jet.Roll += Dt > 0.f ? FMath::Clamp((RollGoal - Jet.Roll) * FMath::Min(Dt / 0.15f, 1.f), -180.f * Dt, 180.f * Dt) : RollGoal - Jet.Roll;

	const double Yaw = FMath::RadiansToDegrees(FMath::Atan2(Forward.Y, Forward.X)) + Jet.YawWobble;
	const double Pitch = FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(Forward.Z, -1.0, 1.0))) + Alpha + Jet.PitchWobble;
	Meshes[Index]->SetWorldLocationAndRotation(Jet.Location, FQuat(FRotator(Pitch, Yaw, Jet.Roll)) * FQuat(FRotator(0.0, 90.0, 0.0)));
}

void AFormationFlyby::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Jets.Num() < 4 || DeltaSeconds <= 0.f)
	{
		return;
	}
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(DeltaSeconds * 120.f), 1, 60);
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		this->Step(DeltaSeconds / Steps);
	}
	for (int32 Index = 0; Index < 4; ++Index)
	{
		UpdateAttitude(Index, DeltaSeconds);
	}
	for (int32 A = 0; A < 4; ++A)
	{
		for (int32 B = A + 1; B < 4; ++B)
		{
			ClosestPairCm = FMath::Min(ClosestPairCm, float(FVector::Dist(Jets[A].Location, Jets[B].Location)));
		}
	}

	// At the end of the runway the leader rocks his wings; the others answer a moment later
	const double LeadAlong = AlongOf(Jets[0].Location);
	if (Jets[0].WingRockAt < 0.f && LeadAlong >= RunwayLengthCm - 30000.0)
	{
		Jets[0].WingRockAt = float(Seconds);
		Jets[1].WingRockAt = float(Seconds) + 1.0f;
		Jets[3].WingRockAt = float(Seconds) + 1.15f;
		Jets[2].WingRockAt = Jets[2].Mode == EMode::Formation ? float(Seconds) + 1.1f : -1.f;
		UE_LOG(LogATC, Display, TEXT("F-16 flyby: wing rock"));
	}

	// For checks and pictures: the desktop view follows one of them, from the cab (1..4) or, zoomed in, from just outside
	// the glass (-1..-4: no console in the way)
	const int32 Look = CVarFlybyLook.GetValueOnGameThread();
	APlayerController* Controller = Look != 0 && FMath::Abs(Look) <= 4 ? GetWorld()->GetFirstPlayerController() : nullptr;
	if (Look >= 0 && LookCamera.IsValid())
	{
		// Back in the cab
		if (APlayerController* Player = GetWorld()->GetFirstPlayerController())
		{
			Player->SetViewTarget(Player->GetPawn());
		}
		LookCamera->Destroy();
		LookCamera = nullptr;
	}
	if (Controller && Controller->PlayerCameraManager)
	{
		const FVector Jet = Jets[FMath::Abs(Look) - 1].Location;
		if (Look > 0)
		{
			const FRotator View = (Jet - Controller->PlayerCameraManager->GetCameraLocation()).Rotation();
			Controller->SetControlRotation(View);
			if (APawn* Pawn = Controller->GetPawn())
			{
				Pawn->SetActorRotation(FRotator(View.Pitch, View.Yaw, 0.f));
			}
		}
		else
		{
			if (!LookCamera.IsValid())
			{
				FActorSpawnParameters Params;
				Params.ObjectFlags |= RF_Transient;
				LookCamera = GetWorld()->SpawnActor<ACameraActor>(TowerEye, FRotator::ZeroRotator, Params);
				LookCamera->GetCameraComponent()->bConstrainAspectRatio = false;
				Controller->SetViewTarget(LookCamera.Get());
			}
			const FVector Out = FVector(Jet.X - TowerEye.X, Jet.Y - TowerEye.Y, 0.0).GetSafeNormal() * 1200.0;
			const FVector Eye = TowerEye + Out;
			LookCamera->SetActorLocationAndRotation(Eye, (Jet - Eye).Rotation());
			// About 60 m of sky across the picture, but never wider than 70 degrees
			LookCamera->GetCameraComponent()->SetFieldOfView(FMath::Clamp(2.f * FMath::RadiansToDegrees(FMath::Atan(3000.f / FVector::Dist(Jet, Eye))), 3.f, 70.f));
		}
	}

	if (Seconds >= NextLog)
	{
		NextLog = float(Seconds) + 10.f;
		UE_LOG(LogATC, Display, TEXT("F-16 flyby: %.0f s, leader %.1f km past the threshold, %.0f m up, %.0f kt; number 3 %s"), Seconds, LeadAlong / 100000.0,
			(Jets[0].Location.Z - Threshold.Z) / 100.0, Jets[0].Velocity.Size() / ATCUnits::KnotsToCms,
			Jets[2].Mode == EMode::Break ? TEXT("on its own") : Jets[2].Mode == EMode::Rejoin ? TEXT("joining up") : TEXT("in formation"));
	}
	if (LeadAlong > RunwayLengthCm + EndAfterCm)
	{
		UE_LOG(LogATC, Display, TEXT("F-16 flyby: gone after %.0f s. Number 3 passed the tower at %.0f m from its middle, %.0f m below the eyes; closest two jets %.1f m"),
			Seconds, ClosestToTowerCm / 100.f, BelowEyeAtTowerCm / 100.f, ClosestPairCm / 100.f);
		if (LookCamera.IsValid())
		{
			LookCamera->Destroy();
		}
		Destroy();
	}
}

bool UFlybySubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UFlybySubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	// Only in a session on Schiphol (not in tests or other airports)
	const UAirportData* Airport = UAirportData::FindForWorld(&InWorld);
	const float Minutes = CVarFlybyMinutes.GetValueOnGameThread();
	if (Minutes > 0.f && Airport && Airport->ICAO == FName(TEXT("EHAM")))
	{
		// Not while the operator is in Training mode (atc.EasterEggs 0): it looks again every minute
		FTimerDelegate Check;
		Check.BindWeakLambda(this, [this]()
		{
			if (ATCSim::AutoEasterEggsAllowed() && !Flyby.IsValid())
			{
				StartFlyby();
				return;
			}
			UE_LOG(LogATC, Display, TEXT("F-16 flyby: not now, the operator is in Training mode (atc.EasterEggs 0); again in a minute"));
			GetWorld()->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(this, [this]()
			{
				if (ATCSim::AutoEasterEggsAllowed() && !Flyby.IsValid())
				{
					GetWorld()->GetTimerManager().ClearTimer(Timer);
					StartFlyby();
				}
			}), 60.f, true);
		});
		InWorld.GetTimerManager().SetTimer(Timer, Check, Minutes * 60.f, false);
		UE_LOG(LogATC, Display, TEXT("F-16 flyby over runway 27 in %.1f minutes (atc.FlybyMinutes)"), Minutes);
	}
}

AFormationFlyby* UFlybySubsystem::StartFlyby()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return nullptr;
	}
	if (AFormationFlyby* Old = Flyby.Get())
	{
		Old->Destroy();
	}
	FActorSpawnParameters Params;
	Params.ObjectFlags |= RF_Transient;
	AFormationFlyby* New = World->SpawnActor<AFormationFlyby>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
	if (New && !New->Setup())
	{
		New->Destroy();
		New = nullptr;
	}
	Flyby = New;
	return New;
}
