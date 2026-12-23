#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "Components/SplineComponent.h"
#include "GameFramework/Actor.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarNoseGearTracking(TEXT("atc.NoseGearTracking"), 0,
	TEXT("1 (Phase 2 B9): taxiing nose first, the nose gear rolls on the line and the main gear trails behind it (cuts inside a turn). "
		"0 (default): the main gear on the line and the nose swinging out, the main gear the pivot (user 25-11-2026; the tests expect it, "
		"so 1 waits for the user's choice)"));

UAircraftMovementComponent::FSteerStats& UAircraftMovementComponent::SteerStats()
{
	static FSteerStats Stats;
	return Stats;
}

bool UAircraftMovementComponent::TracksNoseGear()
{
	return CVarNoseGearTracking.GetValueOnGameThread() > 0;
}

void UAircraftMovementComponent::TrailGear(const FVector& Nose, FVector& Gear, float WheelbaseCm)
{
	const FVector Back = FVector(Gear.X - Nose.X, Gear.Y - Nose.Y, 0.0);
	if (Back.SizeSquared() < 1.0)
	{
		return;
	}
	const FVector Placed = FVector(Nose.X, Nose.Y, 0.0) + Back.GetSafeNormal() * WheelbaseCm;
	Gear = FVector(Placed.X, Placed.Y, Gear.Z);
}

void UAircraftMovementComponent::TrackPoses(const USplineComponent* Spline, float FromCm, float ToCm, float StepCm, float WheelbaseCm, TArray<FTransform>& OutPoses)
{
	if (!Spline || ToCm < FromCm)
	{
		return;
	}
	FVector Gear = PointOn(Spline, FromCm);
	float Next = FromCm;
	// Small steps (a tractrix needs steps much shorter than the wheelbase), a pose every StepCm
	for (float Distance = FromCm; ; Distance = FMath::Min(Distance + 50.f, ToCm))
	{
		const FVector Nose = PointOn(Spline, Distance + WheelbaseCm);
		TrailGear(Nose, Gear, WheelbaseCm);
		Gear.Z = PointOn(Spline, Distance).Z;
		if (Distance >= Next - 1.f || Distance >= ToCm)
		{
			const FVector Heading = (Nose - Gear).GetSafeNormal();
			if (!Heading.IsNearlyZero())
			{
				OutPoses.Add(FTransform(Heading.Rotation(), Gear));
			}
			Next += StepCm;
		}
		if (Distance >= ToCm)
		{
			break;
		}
	}
}

UAircraftMovementComponent::UAircraftMovementComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UAircraftMovementComponent::ApplyAircraftType(const UAircraftTypeData* Type)
{
	if (Type)
	{
		AccelerationCms2 = Type->GetAccelerationCms2();
		DecelerationCms2 = Type->GetDecelerationCms2();
		WheelbaseCm = Type->GetWheelbaseCm();
		SteeringSeconds = Type->Handling.SteeringSeconds;
		JerkCms3 = Type->Handling.JerkMs3 * 100.f;
	}
}

float UAircraftMovementComponent::GetDistanceClosestTo(const USplineComponent* Spline, const FVector& WorldLocation)
{
	if (!Spline)
	{
		return 0.f;
	}
	const float Key = Spline->FindInputKeyClosestToWorldLocation(WorldLocation);
	return Spline->GetDistanceAlongSplineAtSplineInputKey(Key);
}

void UAircraftMovementComponent::SetPath(USplineComponent* NewPath, ETravelDirection NewDirection, bool bInNoseAlongTravel, float StartDistance, bool bSnap)
{
	Path = NewPath;
	Direction = NewDirection;
	bNoseAlongTravel = bInNoseAlongTravel;
	bEndReported = false;
	const FRotator Rotation = GetOwner()->GetActorRotation();
	YawDeg = Rotation.Yaw;
	PitchDeg = Rotation.Pitch;
	YawRateDeg = 0.f;
	BlendOffset = FVector::ZeroVector;
	BlendLeftCm = 0.f;
	EndExtraCm = 0.f;
	bTracking = false;
	NoseBlend = FVector::ZeroVector;
	NoseBlendLeftCm = 0.f;
	SteeringDeg = 0.f;

	if (Path)
	{
		Distance = FMath::Clamp(StartDistance, 0.f, Path->GetSplineLength());
		// Beside the line at the start (up to 20 m): not a jump onto it, the aircraft joins it as it rolls
		const FVector Offset = GetOwner()->GetActorLocation() - PointOn(Path, Distance);
		const bool bTrack = bNoseAlongTravel && TracksNoseGear() && WheelbaseCm > 100.f;
		if (bTrack && !bSnap && Offset.Size() < 2000.f)
		{
			// Nose gear tracking: the main gear stays where it is and the nose gear goes from where it is now onto the line
			// as it rolls; with the old heading, so nothing turns at once
			const float Ahead = Direction == ETravelDirection::Forward ? 1.f : -1.f;
			TrackGear = GetOwner()->GetActorLocation();
			TrackDistance = Distance;
			bTracking = true;
			const FVector NoseNow = TrackGear + GetOwner()->GetActorForwardVector().GetSafeNormal2D() * WheelbaseCm;
			NoseBlend = NoseNow - PointOn(Path, Distance + Ahead * WheelbaseCm);
			NoseBlend.Z = 0.f;
			if (NoseBlend.Size() > 2.f)
			{
				NoseBlendLengthCm = FMath::Max(4000.f, 12.f * float(NoseBlend.Size2D()));
				NoseBlendLeftCm = NoseBlendLengthCm;
			}
		}
		else if (!bSnap && Offset.Size() > 2.f && Offset.Size() < 2000.f)
		{
			BlendOffset = Offset;
			BlendLengthCm = FMath::Max(4000.f, 12.f * float(Offset.Size2D()));
			BlendLeftCm = BlendLengthCm;
		}
		UpdateTransform(0.f, bSnap);
	}
}

void UAircraftMovementComponent::ClearPath()
{
	Path = nullptr;
	StopImmediately();
}

float UAircraftMovementComponent::GetRemainingDistance() const
{
	if (!Path)
	{
		return 0.f;
	}
	return Direction == ETravelDirection::Forward ? Path->GetSplineLength() + EndExtraCm - Distance : Distance;
}

void UAircraftMovementComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (!Path || MovedInFrame == GFrameCounter)
	{
		return;
	}

	UpdateSpeed(DeltaTime);

	const float Length = Path->GetSplineLength() + EndExtraCm;
	const float Sign = Direction == ETravelDirection::Forward ? 1.f : -1.f;
	// The distance along a spline is only exact at a few places of every segment; on a long straight one it ran up to 12 %
	// too fast here and too slow there. Step so that the aircraft itself covers its speed
	const float Wanted = Speed * DeltaTime;
	float Step = Wanted;
	if (Wanted > 0.05f)
	{
		const FVector From = PointOn(Path, Distance);
		for (int32 Pass = 0; Pass < 2; ++Pass)
		{
			const float Real = FVector::Dist(From, PointOn(Path, Distance + Sign * Step));
			Step = FMath::Clamp(Step * Wanted / FMath::Max(Real, 0.01f), 0.4f * Wanted, 2.5f * Wanted);
		}
	}
	Distance += Sign * Step;

	const bool bAtEnd = Direction == ETravelDirection::Forward ? Distance >= Length : Distance <= 0.f;
	if (bAtEnd)
	{
		Distance = FMath::Clamp(Distance, 0.f, Length);
		StopImmediately();
	}

	UpdateTransform(DeltaTime, false);

	if (bAtEnd && !bEndReported)
	{
		bEndReported = true;
		OnPathEndReached.Broadcast();
	}
}

void UAircraftMovementComponent::UpdateSpeed(float DeltaTime)
{
	// Engines and brakes do not come in at once: the acceleration itself changes at JerkCms3, and eases off as the
	// target speed comes near. It may brake 1.6 times as hard as planned to catch up with its braking curve, and far above
	// it, or for something close by, the brakes come in at once
	const float Want = TargetSpeed - Speed;
	const float Ease = FMath::Min(FMath::Abs(Want) / 0.3f, FMath::Sqrt(1.4f * JerkCms3 * FMath::Abs(Want)));
	const float TargetAccel = FMath::Clamp(Want < 0.f ? -Ease : Ease, -1.6f * DecelerationCms2, AccelerationCms2);
	const bool bHard = bUrgent || Want < -150.f;
	if (bHard && Want < 0.f)
	{
		Accel = FMath::FInterpConstantTo(Accel, FMath::Min(TargetAccel, -DecelerationCms2), DeltaTime, 6.f * JerkCms3 + 150.f);
	}
	else
	{
		Accel = FMath::FInterpConstantTo(Accel, TargetAccel, DeltaTime, (TargetAccel < Accel ? 1.6f : 1.f) * JerkCms3);
	}
	const float NewSpeed = Speed + Accel * DeltaTime;
	// Past the target from either side: there it stays
	if ((Want >= 0.f && NewSpeed > TargetSpeed && Accel > 0.f) || (Want <= 0.f && NewSpeed < TargetSpeed && Accel < 0.f))
	{
		Speed = TargetSpeed;
		Accel = FMath::FInterpConstantTo(Accel, 0.f, DeltaTime, 4.f * JerkCms3);
	}
	else
	{
		Speed = FMath::Max(NewSpeed, 0.f);
	}
	if (Speed <= 0.f && TargetSpeed <= 0.f)
	{
		Accel = 0.f;
	}
}

FVector UAircraftMovementComponent::PointOn(const USplineComponent* Spline, float AtDistance)
{
	// Outside the spline: continue in a straight line, so the nose gear has a place at the very start and end
	const float Length = Spline->GetSplineLength();
	if (AtDistance < 0.f)
	{
		return Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World)
			+ Spline->GetDirectionAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World) * AtDistance;
	}
	if (AtDistance > Length)
	{
		return Spline->GetLocationAtDistanceAlongSpline(Length, ESplineCoordinateSpace::World)
			+ Spline->GetDirectionAtDistanceAlongSpline(Length, ESplineCoordinateSpace::World) * (AtDistance - Length);
	}
	return Spline->GetLocationAtDistanceAlongSpline(AtDistance, ESplineCoordinateSpace::World);
}

FVector UAircraftMovementComponent::HeadingOn(const USplineComponent* Spline, float Distance, float WheelbaseCm, bool bNoseAhead, bool bNoseAlongTravel)
{
	const FVector MainGear = PointOn(Spline, Distance);
	const float Ahead = bNoseAhead ? 1.f : -1.f;
	if (!bNoseAlongTravel)
	{
		// Pushback: the tug keeps the nose gear on the line
		return (PointOn(Spline, Distance + Ahead * WheelbaseCm) - MainGear).GetSafeNormal();
	}
	// Nose first: the nose steers for a point on the line only a little ahead of the main gear (user 25-11-2026: the target
	// closer to the main gear, the main gear visibly the pivot). The nose runs outside the line in a turn
	const float Steer = FMath::Max(SteerPointShare * WheelbaseCm, 200.f);
	const FVector Heading = (PointOn(Spline, Distance + Ahead * Steer) - MainGear).GetSafeNormal();
	return Heading.IsNearlyZero() ? (PointOn(Spline, Distance + Ahead * WheelbaseCm) - MainGear).GetSafeNormal() : Heading;
}

void UAircraftMovementComponent::UpdateTransform(float DeltaTime, bool bSnap)
{
	const bool bNoseAhead = (Direction == ETravelDirection::Forward) == bNoseAlongTravel;
	FVector MainGear = PointOn(Path, Distance);
	// Nose first with the nose gear on the line: the main gear trails (Phase 2 B9)
	const bool bTrack = bNoseAlongTravel && TracksNoseGear() && WheelbaseCm > 100.f;
	FVector Heading;
	if (bTrack)
	{
		const float Ahead = bNoseAhead ? 1.f : -1.f;
		FVector BlendNow = FVector::ZeroVector;
		if (NoseBlendLeftCm > 0.f)
		{
			NoseBlendLeftCm = FMath::Max(NoseBlendLeftCm - Speed * DeltaTime, 0.f);
			const float Share = NoseBlendLeftCm / NoseBlendLengthCm;
			BlendNow = NoseBlend * (Share * Share * (3.f - 2.f * Share));
		}
		const FVector Nose = PointOn(Path, Distance + Ahead * WheelbaseCm) + BlendNow;
		if (bSnap || !bTracking)
		{
			TrackGear = MainGear;
			bTracking = true;
		}
		else
		{
			// In steps of at most a tenth of the wheelbase (a long frame would cut the bend short)
			const int32 Steps = FMath::Clamp(FMath::CeilToInt(FMath::Abs(Distance - TrackDistance) / FMath::Max(0.1f * WheelbaseCm, 50.f)), 1, 30);
			for (int32 Index = 1; Index < Steps; ++Index)
			{
				const float At = FMath::Lerp(TrackDistance, Distance, float(Index) / Steps);
				TrailGear(PointOn(Path, At + Ahead * WheelbaseCm) + BlendNow, TrackGear, WheelbaseCm);
			}
			TrailGear(Nose, TrackGear, WheelbaseCm);
		}
		TrackDistance = Distance;
		TrackGear.Z = MainGear.Z;
		MainGear = TrackGear;
		Heading = (Nose - MainGear).GetSafeNormal();
		// The nose wheel's angle: between the body and the way the line goes under the nose gear
		const FVector LineWay = (PointOn(Path, Distance + Ahead * (WheelbaseCm + 50.f)) - PointOn(Path, Distance + Ahead * (WheelbaseCm - 50.f))).GetSafeNormal2D() * Ahead;
		SteeringDeg = LineWay.IsNearlyZero() ? 0.f : FMath::RadiansToDegrees(FMath::Atan2(float(FVector::CrossProduct(Heading.GetSafeNormal2D(), LineWay).Z),
			float(FVector::DotProduct(Heading.GetSafeNormal2D(), LineWay))));
	}
	else
	{
		bTracking = false;
		Heading = HeadingOn(Path, Distance, WheelbaseCm, bNoseAhead, bNoseAlongTravel);
		// The nose wheel's angle this bend asks for (as a bicycle: tan = wheelbase / radius), for the speed in a turn and the
		// statistics (Phase 2 B9); the main gear stays on the line
		SteeringDeg = 0.f;
		if (bNoseAlongTravel && WheelbaseCm > 100.f && Path)
		{
			const float Half = FMath::Max(0.5f * WheelbaseCm, 200.f);
			const FVector2D A(PointOn(Path, Distance - Half)), B(PointOn(Path, Distance)), C(PointOn(Path, Distance + Half));
			const double Cross = FVector2D::CrossProduct(B - A, C - A);
			const double Sides = FVector2D::Distance(A, B) * FVector2D::Distance(B, C) * FVector2D::Distance(A, C);
			if (FMath::Abs(Cross) > 1.0 && Sides > 1.0)
			{
				const double Radius = Sides / (2.0 * FMath::Abs(Cross));
				SteeringDeg = FMath::RadiansToDegrees(FMath::Atan(float(WheelbaseCm / Radius))) * (Cross > 0.0 ? 1.f : -1.f) * (bNoseAhead ? 1.f : -1.f);
			}
		}
	}
	if (Heading.IsNearlyZero())
	{
		return;
	}
	if (BlendLeftCm > 0.f)
	{
		BlendLeftCm = FMath::Max(BlendLeftCm - Speed * DeltaTime, 0.f);
		const float Share = BlendLeftCm / BlendLengthCm;
		MainGear += BlendOffset * (Share * Share * (3.f - 2.f * Share));
	}

	const FRotator Target = Heading.Rotation();
	if (bTrack && !bSnap)
	{
		// The heading comes from where the gears roll (smooth by itself): no steering spring on top, that would take the
		// nose gear off the line. The body still leans and dips
		const float Turned = FRotator::NormalizeAxis(Target.Yaw - YawDeg);
		YawDeg = Target.Yaw;
		YawRateDeg = 0.f;
		PitchDeg = FMath::FInterpTo(PitchDeg, Target.Pitch, DeltaTime, 2.f);
		if (DeltaTime > KINDA_SMALL_NUMBER)
		{
			const float YawRate = FMath::DegreesToRadians(Turned) / DeltaTime;
			const float Forward = bNoseAhead ? Speed : -Speed;
			LeanDeg = FMath::FInterpTo(LeanDeg, FMath::Clamp(-Forward * YawRate / 981.f * 10.f, -0.45f, 0.45f), DeltaTime, 1.6f);
			const float WantDip = FMath::Clamp(Accel / 100.f, -1.5f, 1.5f) * 0.09f * (bNoseAhead ? 1.f : -1.f);
			for (float Left = FMath::Min(DeltaTime, 0.2f); Left > 0.f; Left -= 0.02f)
			{
				const float Dt = FMath::Min(Left, 0.02f);
				DipRateDeg += (12.f * (WantDip - DipDeg) - 2.2f * DipRateDeg) * Dt;
				DipDeg += DipRateDeg * Dt;
			}
		}
	}
	else if (bSnap || SteeringSeconds <= 0.f)
	{
		YawDeg = Target.Yaw;
		PitchDeg = Target.Pitch;
		YawRateDeg = 0.f;
		DipDeg = DipRateDeg = LeanDeg = 0.f;
	}
	else
	{
		// The heading follows the steering like something with mass: a critically damped spring. Only as far as it rolls:
		// an aircraft that stands still does not turn
		const float Rolling = DeltaTime * FMath::Clamp(Speed / 150.f, 0.f, 1.f);
		const float Omega = 2.f / SteeringSeconds;
		const float X = Omega * Rolling;
		const float Decay = 1.f / (1.f + X + 0.48f * X * X + 0.235f * X * X * X);
		const float Off = FRotator::NormalizeAxis(YawDeg - Target.Yaw);
		const float Step = (YawRateDeg + Omega * Off) * Rolling;
		YawRateDeg = (YawRateDeg - Omega * Step) * Decay;
		const float NewYaw = FRotator::NormalizeAxis(Target.Yaw + (Off + Step) * Decay);
		const float Turned = FRotator::NormalizeAxis(NewYaw - YawDeg);
		YawDeg = NewYaw;
		PitchDeg = FMath::FInterpTo(PitchDeg, Target.Pitch, DeltaTime, 2.f);
		if (DeltaTime > KINDA_SMALL_NUMBER)
		{
			// The body rolls a little outwards in a turn, and dips on the nose gear under braking, with a small nod when it
			// stops. The struts of the models are rigid, so both stay small: the wheels keep on the ground
			const float YawRate = FMath::DegreesToRadians(Turned) / DeltaTime;
			const float Forward = bNoseAhead ? Speed : -Speed;
			LeanDeg = FMath::FInterpTo(LeanDeg, FMath::Clamp(-Forward * YawRate / 981.f * 10.f, -0.45f, 0.45f), DeltaTime, 1.6f);
			const float WantDip = FMath::Clamp(Accel / 100.f, -1.5f, 1.5f) * 0.09f * (bNoseAhead ? 1.f : -1.f);
			for (float Left = FMath::Min(DeltaTime, 0.2f); Left > 0.f; Left -= 0.02f)
			{
				const float Dt = FMath::Min(Left, 0.02f);
				DipRateDeg += (12.f * (WantDip - DipDeg) - 2.2f * DipRateDeg) * Dt;
				DipDeg += DipRateDeg * Dt;
			}
		}
	}
	GetOwner()->SetActorLocationAndRotation(MainGear, FRotator(PitchDeg + DipDeg, YawDeg, LeanDeg));
}
