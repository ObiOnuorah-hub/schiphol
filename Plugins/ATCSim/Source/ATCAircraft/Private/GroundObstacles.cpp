#include "GroundObstacles.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "Misc/ScopeExit.h"

void UGroundObstacleSubsystem::BodyParts(const UAircraftTypeData* Type, const FTransform& Pose, TArray<FAircraftBodyPart, TInlineAllocator<8>>& Out)
{
	const float Length = (Type ? Type->LengthM : 39.5f) * ATCUnits::MetersToCm;
	const float Span = (Type ? Type->WingspanM : 35.8f) * ATCUnits::MetersToCm;
	const FVector Forward = Pose.GetRotation().GetForwardVector().GetSafeNormal2D();
	const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
	const FVector Gear = Pose.GetLocation();
	const FVector Nose = Gear + Forward * (Type ? Type->GetNoseOffsetCm() : 1560.f + 0.12f * 3950.f);
	const FVector Tail = Nose - Forward * Length;
	// The same flat outline as UTaxiNetworkSubsystem::Overlap (aircraft against aircraft), with heights
	const FVector Root = Gear + Forward * (0.1f * Length);
	const FVector Tips = Gear - Forward * (0.12f * Span);
	const FVector Stabilizer = Tail + Forward * (0.08f * Length);
	const float WingBottom = 200.f + 0.03f * Span;
	Out.Add({ Tail, Nose, 0.05f * Length, 0.f, TEXT("fuselage") });
	Out.Add({ Root, Tips + Right * (Span * 0.5f), 0.04f * Span, WingBottom, TEXT("right wing") });
	Out.Add({ Root, Tips - Right * (Span * 0.5f), 0.04f * Span, WingBottom, TEXT("left wing") });
	Out.Add({ Stabilizer - Right * (Span * 0.18f), Stabilizer + Right * (Span * 0.18f), 0.03f * Span, 400.f + 0.04f * Length, TEXT("tailplane") });
	// Engines under the wings (not the small ones, whose engine is in the nose): low, the first thing to hit a sign or a cart
	if (Span >= 2400.f)
	{
		const FString Code = Type ? Type->ICAOType.ToString() : FString();
		const bool bFour = Code.StartsWith(TEXT("B74")) || Code.StartsWith(TEXT("A38")) || Code.StartsWith(TEXT("A34"));
		const float Nacelle = 0.028f * Span;
		const FVector Centre = Gear + Forward * (0.12f * Length);
		for (const float Side : bFour ? TArray<float>{ -0.32f, -0.17f, 0.17f, 0.32f } : TArray<float>{ -0.18f, 0.18f })
		{
			const FVector At = Centre + Right * (Side * Span) - Forward * (FMath::Abs(Side) * 0.15f * Span);
			Out.Add({ At - Forward * (0.04f * Span), At + Forward * (0.04f * Span), Nacelle, 50.f, Side < 0.f ? TEXT("left engine") : TEXT("right engine") });
		}
	}
}

void UGroundObstacleSubsystem::PushbackPoses(const TArray<FVector>& Points, float WheelbaseCm, float StepCm, TArray<FTransform>& Out)
{
	TArray<float> Along = { 0.f };
	for (int32 Index = 1; Index < Points.Num(); ++Index)
	{
		Along.Add(Along.Last() + float(FVector::Dist2D(Points[Index - 1], Points[Index])));
	}
	if (Points.Num() < 2 || Along.Last() < 1.f)
	{
		return;
	}
	// Before the start (the stand) straight on, back the way it came
	auto At = [&Points, &Along](float Distance)
	{
		if (Distance <= 0.f)
		{
			return Points[0] + (Points[0] - Points[1]).GetSafeNormal2D() * -Distance;
		}
		for (int32 Index = 1; Index < Points.Num(); ++Index)
		{
			if (Distance <= Along[Index] || Index == Points.Num() - 1)
			{
				const float Segment = FMath::Max(Along[Index] - Along[Index - 1], 1.f);
				return FMath::Lerp(Points[Index - 1], Points[Index], FMath::Clamp((Distance - Along[Index - 1]) / Segment, 0.f, 1.5f));
			}
		}
		return Points.Last();
	};
	for (float Distance = 0.f; ; Distance = FMath::Min(Distance + StepCm, Along.Last()))
	{
		const FVector Gear = At(Distance);
		const FVector Heading = (At(Distance - WheelbaseCm) - Gear).GetSafeNormal2D();
		if (!Heading.IsNearlyZero())
		{
			Out.Add(FTransform(Heading.Rotation(), Gear));
		}
		if (Distance >= Along.Last())
		{
			break;
		}
	}
}

UGroundObstacleSubsystem::FObstacle* UGroundObstacleSubsystem::Find(const AActor* Actor)
{
	return Obstacles.FindByPredicate([Actor](const FObstacle& Each) { return Each.Actor.Get() == Actor; });
}

void UGroundObstacleSubsystem::Register(AActor* Actor, EGroundObstacleKind Kind, float HalfLengthCm, float HalfWidthCm, float HeightCm)
{
	if (!Actor)
	{
		return;
	}
	Obstacles.RemoveAll([](const FObstacle& Each) { return !Each.Actor.IsValid(); });
	FObstacle* Entry = Find(Actor);
	if (!Entry)
	{
		Entry = &Obstacles.AddDefaulted_GetRef();
		Entry->Actor = Actor;
	}
	Entry->Kind = Kind;
	Entry->HalfLengthCm = FMath::Max(HalfLengthCm, 50.f);
	Entry->HalfWidthCm = FMath::Max(HalfWidthCm, 50.f);
	Entry->HeightCm = FMath::Max(HeightCm, 50.f);
}

void UGroundObstacleSubsystem::Unregister(AActor* Actor)
{
	Obstacles.RemoveAll([Actor](const FObstacle& Each) { return !Each.Actor.IsValid() || Each.Actor.Get() == Actor; });
}

void UGroundObstacleSubsystem::SetWith(AActor* Obstacle, const AActor* Aircraft)
{
	if (FObstacle* Entry = Find(Obstacle))
	{
		Entry->With = Aircraft;
	}
}

void UGroundObstacleSubsystem::SetMoving(AActor* Obstacle, bool bMoving)
{
	if (FObstacle* Entry = Find(Obstacle))
	{
		Entry->bMoving = bMoving;
	}
}

bool UGroundObstacleSubsystem::FindInSweep(const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self, FGroundObstacleHit& Out,
	const TSet<const AActor*>* Ignore) const
{
	if (Poses.Num() == 0 || Obstacles.Num() == 0)
	{
		return false;
	}
	const double Start = FPlatformTime::Seconds();
	ON_SCOPE_EXIT
	{
		UGroundObstacleSubsystem* Mutable = const_cast<UGroundObstacleSubsystem*>(this);
		++Mutable->Stats.SweepChecks;
		Mutable->Stats.SweepCheckMs += (FPlatformTime::Seconds() - Start) * 1000.0;
	};
	// Only what is near the swept area at all
	FBox2D Area(ForceInit);
	for (const FTransform& Pose : Poses)
	{
		Area += FVector2D(Pose.GetLocation());
	}
	const float Reach = (Type ? FMath::Max(Type->LengthM, Type->WingspanM) : 40.f) * ATCUnits::MetersToCm + MarginCm;
	Area = Area.ExpandBy(Reach);
	TArray<const FObstacle*, TInlineAllocator<16>> Near;
	for (const FObstacle& Each : Obstacles)
	{
		const AActor* Actor = Each.Actor.Get();
		if (!Actor || Actor == Self || (Self && Each.With.Get() == Self) || Actor->IsHidden() || (Ignore && Ignore->Contains(Actor)))
		{
			continue;
		}
		const FVector At = Actor->GetActorLocation();
		// A helicopter in the air (above 15 m) is no obstacle on the ground
		if (Each.Kind == EGroundObstacleKind::Helicopter && At.Z - Poses[0].GetLocation().Z > 1500.f)
		{
			continue;
		}
		if (Area.ExpandBy(Each.HalfLengthCm).IsInside(FVector2D(At)))
		{
			Near.Add(&Each);
		}
	}
	if (Near.Num() == 0)
	{
		return false;
	}
	TArray<FAircraftBodyPart, TInlineAllocator<8>> Parts;
	for (int32 Index = 0; Index < Poses.Num(); ++Index)
	{
		Parts.Reset();
		BodyParts(Type, Poses[Index], Parts);
		const float Ground = Poses[Index].GetLocation().Z;
		for (const FObstacle* Each : Near)
		{
			const AActor* Actor = Each->Actor.Get();
			const FVector At = Actor->GetActorLocation();
			const FVector Along = Actor->GetActorForwardVector().GetSafeNormal2D() * FMath::Max(Each->HalfLengthCm - Each->HalfWidthCm, 0.f);
			const FVector A = FVector(At.X, At.Y, 0.0) - Along, B = FVector(At.X, At.Y, 0.0) + Along;
			const float Top = At.Z + Each->HeightCm - Ground;
			for (const FAircraftBodyPart& Part : Parts)
			{
				if (Top <= Part.BottomCm)
				{
					continue;   // under the wing (or the tailplane)
				}
				FVector OnPart, OnObstacle;
				FMath::SegmentDistToSegmentSafe(FVector(Part.From.X, Part.From.Y, 0.0), FVector(Part.To.X, Part.To.Y, 0.0), A, B, OnPart, OnObstacle);
				if (FVector::Dist(OnPart, OnObstacle) < Part.RadiusCm + Each->HalfWidthCm + MarginCm)
				{
					Out.Pose = Index;
					Out.Actor = const_cast<AActor*>(Actor);
					Out.Kind = Each->Kind;
					Out.bStatic = false;
					Out.bMoving = Each->bMoving;
					Out.Part = Part.Name;
					Out.What = FString::Printf(TEXT("%s %s (%.1f m high)"), Each->Kind == EGroundObstacleKind::Helicopter ? TEXT("helicopter") : TEXT("vehicle"),
						*Actor->GetName(), Each->HeightCm / 100.f);
					return true;
				}
			}
		}
	}
	return false;
}

namespace
{
	/** The top of what an overlap found (cm, world): one instance of an instanced mesh (a building of the map), else the component. */
	double TopOf(const FOverlapResult& Overlap)
	{
		const UPrimitiveComponent* Component = Overlap.GetComponent();
		if (const UInstancedStaticMeshComponent* Instances = Cast<UInstancedStaticMeshComponent>(Component))
		{
			FTransform Instance;
			if (Overlap.ItemIndex != INDEX_NONE && Instances->GetStaticMesh() && Instances->GetInstanceTransform(Overlap.ItemIndex, Instance, true))
			{
				return Instances->GetStaticMesh()->GetBounds().GetBox().TransformBy(Instance).Max.Z;
			}
		}
		return Component ? Component->Bounds.GetBox().Max.Z : 0.0;
	}
}

bool UGroundObstacleSubsystem::FindStaticInSweep(UWorld* World, const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self,
	FGroundObstacleHit& Out, bool bSkipFuselage)
{
	if (!World || Poses.Num() == 0)
	{
		return false;
	}
	const double Start = FPlatformTime::Seconds();
	UGroundObstacleSubsystem* Registry = World->GetSubsystem<UGroundObstacleSubsystem>();
	ON_SCOPE_EXIT
	{
		if (Registry)
		{
			++Registry->Stats.StaticChecks;
			Registry->Stats.StaticCheckMs += (FPlatformTime::Seconds() - Start) * 1000.0;
		}
	};
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ATCStaticSweep), false, Self);
	const FCollisionObjectQueryParams Objects(ECC_WorldStatic);
	TSet<TPair<const UPrimitiveComponent*, int32>> Touching;
	TArray<FAircraftBodyPart, TInlineAllocator<8>> Parts;
	TArray<FOverlapResult> Overlaps;
	for (int32 Index = 0; Index < Poses.Num(); ++Index)
	{
		Parts.Reset();
		BodyParts(Type, Poses[Index], Parts);
		const double Ground = Poses[Index].GetLocation().Z;
		for (const FAircraftBodyPart& Part : Parts)
		{
			if (bSkipFuselage && FCString::Strcmp(Part.Name, TEXT("fuselage")) == 0)
			{
				continue;   // parked: its jet bridge docks at the fuselage
			}
			// A capsule lying along the part, its underside at the part's (the fuselage from 1 m: not the ground)
			const float Radius = Part.RadiusCm + MarginCm;
			const float Bottom = FMath::Max(Part.BottomCm, 100.f);
			const FVector Axis = FVector(Part.To - Part.From).GetSafeNormal2D();
			const float Half = 0.5f * float(FVector::Dist2D(Part.From, Part.To));
			if (Axis.IsNearlyZero())
			{
				continue;
			}
			FVector Centre = 0.5f * (Part.From + Part.To);
			Centre.Z = Ground + Bottom + Radius;
			const FQuat Rotation = FQuat::FindBetweenNormals(FVector::UpVector, Axis);
			Overlaps.Reset();
			World->OverlapMultiByObjectType(Overlaps, Centre, Rotation, Objects, FCollisionShape::MakeCapsule(Radius, Half + Radius), Params);
			for (const FOverlapResult& Overlap : Overlaps)
			{
				const UPrimitiveComponent* Component = Overlap.GetComponent();
				const AActor* Owner = Component ? Component->GetOwner() : nullptr;
				if (!Component || Component->Mobility == EComponentMobility::Movable || (Owner && (Owner->IsA<AATCAircraft>()
					|| Owner->GetClass()->GetName().Contains(TEXT("Landscape")))))
				{
					continue;
				}
				const TPair<const UPrimitiveComponent*, int32> Key(Component, Overlap.ItemIndex);
				if (Index == 0)
				{
					Touching.Add(Key);   // touches it where it stands: a docked jet bridge, stairs (they move away first)
					continue;
				}
				if (Touching.Contains(Key) || TopOf(Overlap) < Ground + Bottom)
				{
					continue;
				}
				Out.Pose = Index;
				Out.Actor = const_cast<AActor*>(Owner);
				Out.Kind = EGroundObstacleKind::Equipment;
				Out.bStatic = true;
				Out.Part = Part.Name;
				Out.What = FString::Printf(TEXT("%s (%s%s, %.1f m high)"), Owner ? *Owner->GetName() : TEXT("?"), *Component->GetName(),
					Overlap.ItemIndex != INDEX_NONE ? *FString::Printf(TEXT(" #%d"), Overlap.ItemIndex) : TEXT(""), (TopOf(Overlap) - Ground) / 100.0);
				return true;
			}
		}
	}
	return false;
}

bool UGroundObstacleSubsystem::FindBlockingInSweep(const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self,
	FGroundObstacleHit& Out, FGroundObstacleHit* OutStanding) const
{
	TSet<const AActor*> Standing;
	FGroundObstacleHit Hit;
	while (Standing.Num() < 32 && FindInSweep(Type, Poses, MarginCm, Self, Hit, &Standing))
	{
		if (Hit.bMoving || Hit.Kind == EGroundObstacleKind::Helicopter)
		{
			Out = Hit;
			return true;
		}
		if (OutStanding && Standing.Num() == 0)
		{
			*OutStanding = Hit;
		}
		if (!Hit.Actor.IsValid())
		{
			break;
		}
		Standing.Add(Hit.Actor.Get());
	}
	return false;
}
