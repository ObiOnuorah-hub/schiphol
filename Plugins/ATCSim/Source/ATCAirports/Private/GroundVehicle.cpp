#include "GroundVehicle.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "GroundObstacles.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "Algo/BinarySearch.h"

AGroundVehicle::AGroundVehicle()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif
	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	RootComponent = Body;
	Body->SetMobility(EComponentMobility::Movable);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
}

void AGroundVehicle::SetModels(UStaticMesh* Driving, UStaticMesh* Working)
{
	DrivingMesh = Driving;
	WorkingMesh = Working ? Working : Driving;
	Body->SetStaticMesh(DrivingMesh);
	// Aircraft look ahead for it (Phase 2 B10): its size from the larger of its two models (a raised catering box is higher)
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		FBox Box(ForceInit);
		for (const UStaticMesh* Mesh : { DrivingMesh.Get(), WorkingMesh.Get() })
		{
			Box += Mesh ? Mesh->GetBoundingBox() : FBox(FVector(-300.f, -120.f, 0.f), FVector(300.f, 120.f, 300.f));
		}
		const FVector Scale = GetActorScale3D();
		Obstacles->Register(this, EGroundObstacleKind::Vehicle, 0.5f * float(Box.GetSize().X * Scale.X), 0.5f * float(Box.GetSize().Y * Scale.Y), float(Box.Max.Z * Scale.Z));
	}
}

void AGroundVehicle::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->Unregister(this);
	}
	Super::EndPlay(EndPlayReason);
}

void AGroundVehicle::SetWorking(bool bWorking)
{
	Body->SetStaticMesh(bWorking ? WorkingMesh : DrivingMesh);
}

TArray<FVector> AGroundVehicle::RoundedPath(const TArray<FVector>& Corners, float RadiusCm)
{
	TArray<FVector> Result;
	for (int32 Index = 0; Index < Corners.Num(); ++Index)
	{
		if (Index == 0 || Index == Corners.Num() - 1)
		{
			Result.Add(Corners[Index]);
			continue;
		}
		const FVector In = Corners[Index - 1] - Corners[Index], Out = Corners[Index + 1] - Corners[Index];
		if ((In.GetSafeNormal() | Out.GetSafeNormal()) < -0.9986f)
		{
			Result.Add(Corners[Index]);   // almost straight on (less than 3 degrees): no curve needed
			continue;
		}
		const float Cut = FMath::Min3(RadiusCm, 0.5f * float(In.Size()), 0.5f * float(Out.Size()));
		const FVector A = Corners[Index] + In.GetSafeNormal() * Cut, B = Corners[Index] + Out.GetSafeNormal() * Cut;
		for (int32 Step = 0; Step <= 8; ++Step)
		{
			const float T = Step / 8.f;
			Result.Add(FMath::Square(1.f - T) * A + 2.f * T * (1.f - T) * Corners[Index] + T * T * B);
		}
	}
	// No two points on one place
	for (int32 Index = Result.Num() - 1; Index > 0; --Index)
	{
		if (FVector::DistSquared(Result[Index], Result[Index - 1]) < 25.f)
		{
			Result.RemoveAt(Index);
		}
	}
	return Result;
}

void AGroundVehicle::Drive(const TArray<FVector>& Points, float MaxSpeedKt, bool bReverse, TFunction<void()> OnArrived)
{
	TArray<FVector> Corners = { GetActorLocation() };
	Corners.Append(Points);
	Path = RoundedPath(Corners, 600.f);
	Arrived = MoveTemp(OnArrived);
	bBackwards = bReverse;
	MaxSpeed = MaxSpeedKt * ATCUnits::KnotsToCms;
	Distance = 0.f;
	StopAt = TNumericLimits<float>::Max();
	Along.Reset();
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->SetMoving(this, true);
	}
	float Total = 0.f;
	for (int32 Index = 0; Index < Path.Num(); ++Index)
	{
		Total += Index > 0 ? float(FVector::Dist(Path[Index], Path[Index - 1])) : 0.f;
		Along.Add(Total);
	}
	if (Path.Num() < 2)
	{
		StopDriving();
		if (Arrived)
		{
			TFunction<void()> Call = MoveTemp(Arrived);
			Arrived = nullptr;
			Call();
		}
		return;
	}
	SetActorTickEnabled(true);
}

void AGroundVehicle::StopDriving()
{
	Path.Reset();
	Along.Reset();
	Speed = 0.f;
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->SetMoving(this, false);
	}
	SetActorTickEnabled(Towed.IsValid());
}

FVector AGroundVehicle::At(float AtDistance) const
{
	if (AtDistance <= 0.f)
	{
		return Path[0];
	}
	// The first point at or past the distance (long road routes have thousands of points)
	const int32 Index = Algo::LowerBound(Along, AtDistance);
	if (Index <= 0 || Index >= Path.Num())
	{
		return Index <= 0 ? Path[0] : Path.Last();
	}
	const float Length = FMath::Max(Along[Index] - Along[Index - 1], 1.f);
	return FMath::Lerp(Path[Index - 1], Path[Index], (AtDistance - Along[Index - 1]) / Length);
}

float AGroundVehicle::FindAlong(const FVector& Location, float From, float To) const
{
	if (Path.Num() < 2)
	{
		return 0.f;
	}
	From = FMath::Max(From, 0.f);
	To = FMath::Min(To, Along.Last());
	float Best = From;
	double BestDist = TNumericLimits<double>::Max();
	for (int32 Index = FMath::Max(Algo::LowerBound(Along, From), 1); Index < Path.Num() && Along[Index - 1] <= To; ++Index)
	{
		const FVector Closest = FMath::ClosestPointOnSegment(Location, Path[Index - 1], Path[Index]);
		const double Dist = FVector::DistSquared2D(Closest, Location);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			Best = FMath::Clamp(Along[Index - 1] + float(FVector::Dist(Path[Index - 1], Closest)), From, To);
		}
	}
	return Best;
}

bool FAircraftWay::Make(const AATCAircraft* Aircraft, float AheadCm)
{
	Ahead.Reset();
	if (!Aircraft || !Aircraft->Movement || Aircraft->IsTakingOff() || Aircraft->Movement->Speed < 25.f)
	{
		return false;
	}
	Aircraft->GetFootprint(Tail, Nose, HalfSpan);
	if (HalfSpan <= 0.f)
	{
		return false;
	}
	const UAircraftMovementComponent* Movement = Aircraft->Movement;
	const FVector Lead = Movement->bNoseAlongTravel ? Nose : Tail;
	const USplineComponent* Spline = Movement->Path;
	if (!Spline)
	{
		// No line: straight on
		Ahead = { Lead, Lead + (Movement->bNoseAlongTravel ? Nose - Tail : Tail - Nose).GetSafeNormal2D() * AheadCm };
		return true;
	}
	// Its line from the front end (nose, or tail when pushed) on: the main gear is at Distance
	const float Sign = Movement->Direction == ETravelDirection::Forward ? 1.f : -1.f;
	const float Length = Spline->GetSplineLength();
	const float From = float(FVector::Dist2D(Lead, UAircraftMovementComponent::PointOn(Spline, Movement->Distance)));
	Ahead.Add(Lead);
	for (float Step = From; Step <= From + AheadCm; Step += 500.f)
	{
		const float At = Movement->Distance + Sign * Step;
		if (At < 0.f || At > Length)
		{
			break;   // the end of its line (a stand, a hold): no further
		}
		Ahead.Add(UAircraftMovementComponent::PointOn(Spline, At));
	}
	return true;
}

float FAircraftWay::DistanceTo(const FVector& Point) const
{
	const FVector Flat(Point.X, Point.Y, 0.f);
	auto Segment = [&Flat](const FVector& A, const FVector& B)
	{
		return FMath::PointDistToSegment(Flat, FVector(A.X, A.Y, 0.f), FVector(B.X, B.Y, 0.f));
	};
	float Best = Segment(Tail, Nose);
	for (int32 Index = 1; Index < Ahead.Num(); ++Index)
	{
		Best = FMath::Min(Best, Segment(Ahead[Index - 1], Ahead[Index]));
	}
	return Best;
}

bool AGroundVehicle::MustWait() const
{
	// Aircraft have the right of way: nothing that moves may be on, or about to come over, the next metres of its way
	// (its own line, round the bends; user 16-12-2026: "the aircraft always has right of way over a small vehicle")
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic)
	{
		return false;
	}
	const float Reach = 1400.f + Speed * Speed / 300.f;
	FAircraftWay Way;
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		if (!Aircraft || Aircraft == Towed.Get() || FVector::DistSquared2D(Aircraft->GetActorLocation(), GetActorLocation()) > FMath::Square(20000.f)
			|| !Way.Make(Aircraft, 1500.f + Aircraft->Movement->Speed * 12.f))
		{
			continue;
		}
		for (float D = Distance; D <= FMath::Min(Distance + Reach, Along.Last()); D += 300.f)
		{
			if (Way.DistanceTo(At(D)) < Way.HalfSpan + 500.f)
			{
				// Already over the edge: then on and out of it, not stand still in front of its wing
				return Way.DistanceTo(GetActorLocation()) > Way.HalfSpan + 500.f;
			}
		}
	}
	return false;
}

void AGroundVehicle::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	if (const AATCAircraft* Aircraft = Towed.Get())
	{
		// The tug holds the nose wheel (towbarless): it points the way the nose gear rolls over the ground, the wheel's
		// steering angle, and swings round the gear in the turns. Measured from where the gear went this frame, so it is
		// exact for a push as well as a tow. Before 21-12-2026 it was guessed from the turn rate without the direction of
		// travel: pushing back, the tug leaned the wrong way, and a second late (user: "let goed op hoe de trekker draait")
		const float Yaw = Aircraft->GetActorRotation().Yaw;
		const FVector Gear = TowGear(Aircraft);
		const FVector Rolled = FVector(Gear - LastGear) * FVector(1.f, 1.f, 0.f);
		LastGear = Gear;
		if (Rolled.SizeSquared() > 0.04f && Rolled.SizeSquared() < 250000.f)
		{
			// A wheel rolls either way along its own direction: the one that points ahead of the aircraft (tail first in a push)
			const FVector Forward = Aircraft->GetActorForwardVector();
			const FVector Wheel = (Rolled | Forward) < 0.f ? -Rolled : Rolled;
			const float Want = FMath::Clamp(FRotator::NormalizeAxis(Wheel.Rotation().Yaw - Yaw), -75.f, 75.f);
			// A little smoothing against the frame-to-frame noise of a slow push
			TowAngle = FMath::FInterpTo(TowAngle, Want, DeltaSeconds, 12.f);
		}
		const FRotator Rotation(0.f, Yaw + TowAngle, 0.f);
		const float Reach = TowReachCm >= 0.f ? TowReachCm
			: Body->GetStaticMesh() ? 0.5f * float(Body->GetStaticMesh()->GetBoundingBox().GetSize().X) - 130.f : 290.f;
		FVector Place = Gear + Rotation.Vector() * Reach;
		Place.Z = Aircraft->GetActorLocation().Z;
		SetActorLocationAndRotation(Place, Rotation);
		return;
	}
	if (Path.Num() < 2)
	{
		SetActorTickEnabled(false);
		return;
	}

	WaitCheck -= DeltaSeconds;
	if (WaitCheck <= 0.f)
	{
		WaitCheck = 0.3f;
		bWaiting = MustWait();
	}
	const float Total = Along.Last();
	const float Left = Total - Distance;
	// Slower in bends: the change of direction over the next four metres
	const FVector Here = At(Distance), Near = At(FMath::Min(Distance + 200.f, Total)), Far = At(FMath::Min(Distance + 400.f, Total));
	const float Bend = FMath::Acos(FMath::Clamp(float((Near - Here).GetSafeNormal2D() | (Far - Near).GetSafeNormal2D()), -1.f, 1.f));
	float Target = FMath::Min(MaxSpeed, FMath::Sqrt(2.f * 60.f * FMath::Max(Left, 0.f)) + 4.f);
	Target = Bend > 0.05f ? FMath::Min(Target, FMath::Max(FMath::Sqrt(110.f * 200.f / Bend), 120.f)) : Target;
	Target = bWaiting ? 0.f : Target;
	// The road traffic: brake smoothly (1.5 m/s2) to stand still at StopAt
	if (StopAt < Total)
	{
		Target = FMath::Min(Target, StopAt - Distance > 20.f ? FMath::Sqrt(2.f * 150.f * (StopAt - Distance)) : 0.f);
	}
	Speed = FMath::FInterpConstantTo(Speed, Target, DeltaSeconds, Target > Speed ? 90.f : 180.f);
	Distance = FMath::Min(Distance + Speed * DeltaSeconds, Total);
	if (StopAt < Total && Distance > StopAt && Distance - Speed * DeltaSeconds <= StopAt)
	{
		Distance = StopAt;
		Speed = 0.f;
	}

	const FVector Place = At(Distance);
	FVector Heading = (At(FMath::Min(Distance + 150.f, Total)) - At(FMath::Max(Distance - 150.f, 0.f))).GetSafeNormal2D();
	if (Speed > 5.f && !Heading.IsNearlyZero())
	{
		const float Yaw = (bBackwards ? -Heading : Heading).Rotation().Yaw;
		const float Now = GetActorRotation().Yaw;
		SetActorLocationAndRotation(Place, FRotator(0.f, Now + FRotator::NormalizeAxis(Yaw - Now) * FMath::Clamp(Speed * DeltaSeconds / 120.f, 0.f, 1.f), 0.f));
	}
	else
	{
		SetActorLocation(Place);
	}

	if (Distance >= Total - 1.f)
	{
		TFunction<void()> Call = MoveTemp(Arrived);
		Arrived = nullptr;
		StopDriving();
		if (Call)
		{
			Call();
		}
	}
}

FVector AGroundVehicle::TowGear(const AATCAircraft* Aircraft) const
{
	if (TowPivotCm >= 0.f)
	{
		return Aircraft->GetActorTransform().TransformPosition(FVector(TowPivotCm, 0.f, 0.f)) * FVector(1.f, 1.f, 0.f)
			+ FVector(0.f, 0.f, Aircraft->NoseGear->GetComponentLocation().Z);
	}
	return Aircraft->NoseGear->GetComponentLocation();
}

void AGroundVehicle::AttachTo(AATCAircraft* Aircraft)
{
	StopDriving();
	Towed = Aircraft;
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->SetWith(this, Aircraft);   // the tug is never in its own aircraft's way
	}
	LastGear = Aircraft ? TowGear(Aircraft) : FVector::ZeroVector;
	TowAngle = Aircraft ? FMath::Clamp(FRotator::NormalizeAxis(GetActorRotation().Yaw - Aircraft->GetActorRotation().Yaw), -75.f, 75.f) : 0.f;
	if (Aircraft)
	{
		AddTickPrerequisiteActor(Aircraft);
	}
	SetActorTickEnabled(Aircraft != nullptr);
}

void AGroundVehicle::Detach()
{
	if (AATCAircraft* Aircraft = Towed.Get())
	{
		RemoveTickPrerequisiteActor(Aircraft);
	}
	Towed = nullptr;
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->SetWith(this, nullptr);
	}
	SetActorTickEnabled(IsDriving());
}
