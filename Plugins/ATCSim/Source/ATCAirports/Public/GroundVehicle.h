#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GroundVehicle.generated.h"

class AATCAircraft;
class UStaticMesh;
class UStaticMeshComponent;

/**
 * Where a moving aircraft is and goes: its footprint (tail to nose) and its own line ahead (the spline it follows, so round
 * the bends too). Aircraft have the right of way: no vehicle may be on this (user 16-12-2026).
 */
struct ATCAIRPORTS_API FAircraftWay
{
	FVector Tail = FVector::ZeroVector, Nose = FVector::ZeroVector;
	TArray<FVector> Ahead;
	float HalfSpan = 0.f;

	/** The way of Aircraft over the next AheadCm; false when it stands (under 25 cm/s), takes off or has no footprint. */
	bool Make(const AATCAircraft* Aircraft, float AheadCm);
	/** How far Point is from the way, sideways (cm). */
	float DistanceTo(const FVector& Point) const;
};

/**
 * A vehicle on the platform (tug, fuel truck, catering ...). Drives a line of points with rounded corners, speeds up and
 * brakes smoothly, slows down in bends and stops for moving aircraft. Standing still it costs nothing (no tick).
 */
UCLASS()
class ATCAIRPORTS_API AGroundVehicle : public AActor
{
	GENERATED_BODY()

public:
	AGroundVehicle();

	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** The model, and the one it has while it works (a catering truck with its body up); empty = the same. */
	void SetModels(UStaticMesh* Driving, UStaticMesh* Working = nullptr);

	/** Up at the door, or down again. */
	void SetWorking(bool bWorking);

	/**
	 * Drive over Points (from where it is now) and then call OnArrived. bReverse: backwards, the front pointing away from
	 * where it goes. EndYaw: the way it ends up facing.
	 */
	void Drive(const TArray<FVector>& Points, float MaxSpeedKt, bool bReverse = false, TFunction<void()> OnArrived = nullptr);

	/** Forget where it was going. */
	void StopDriving();

	bool IsDriving() const { return Path.Num() > 1; }
	float GetSpeed() const { return Speed; }

	/** Where it is on its line and how long the line is (cm); a point on the line. */
	float GetDistance() const { return Distance; }
	float GetPathLength() const { return Along.Num() > 0 ? Along.Last() : 0.f; }
	FVector PointAt(float AtDistance) const { return Path.Num() > 0 ? At(AtDistance) : GetActorLocation(); }

	/** Where on its line (cm) the point closest to Location is, looking only between From and To. */
	float FindAlong(const FVector& Location, float From, float To) const;

	/** Stop with its middle at this distance on the line (the road traffic: a car ahead, a junction, an aircraft); a big number = free. */
	void SetStopAt(float AtDistance) { StopAt = AtDistance; }

	/** Attached to an aircraft (a tug at the nose gear): it turns with the steering of the push. */
	void AttachTo(AATCAircraft* Aircraft);

	/** Towing: the wheel it holds, cm ahead of the aircraft's middle (below 0: the aircraft's NoseGear), and from that wheel to the
	 * middle of this vehicle (below 0: from its size, a towbarless tug). Set by the small tugs of general aviation (BringHangarTug):
	 * their models have the nose wheel elsewhere than the wheelbase says, and a tow bar. */
	float TowPivotCm = -1.f;
	float TowReachCm = -1.f;
	void Detach();
	bool IsAttached() const { return Towed.IsValid(); }

	UPROPERTY(VisibleAnywhere, Category = "ATC|Vehicle")
	TObjectPtr<UStaticMeshComponent> Body;

	/** The line with rounded corners a vehicle drives from Start (facing Forward) over Points. */
	static TArray<FVector> RoundedPath(const TArray<FVector>& Corners, float RadiusCm);

	/** The point at a distance along the line it drives (cm). */
	FVector At(float AtDistance) const;

private:
	bool MustWait() const;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> DrivingMesh;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> WorkingMesh;

	TArray<FVector> Path;
	TArray<float> Along;
	float Distance = 0.f;
	float Speed = 0.f;
	float MaxSpeed = 0.f;
	bool bBackwards = false;
	float WaitCheck = 0.f;
	float StopAt = TNumericLimits<float>::Max();
	bool bWaiting = false;
	TFunction<void()> Arrived;

	TWeakObjectPtr<AATCAircraft> Towed;
	/** Where the towed aircraft's nose gear was last frame: the way it rolls sets the tug's angle. */
	FVector LastGear = FVector::ZeroVector;
	FVector TowGear(const AATCAircraft* Aircraft) const;
	float TowAngle = 0.f;
};
