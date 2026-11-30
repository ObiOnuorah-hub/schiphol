#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GroundVehicle.generated.h"

class AATCAircraft;
class UStaticMesh;
class UStaticMeshComponent;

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

	/** Attached to an aircraft (a tug at the nose gear): it turns with the steering of the push. */
	void AttachTo(AATCAircraft* Aircraft);
	void Detach();
	bool IsAttached() const { return Towed.IsValid(); }

	UPROPERTY(VisibleAnywhere, Category = "ATC|Vehicle")
	TObjectPtr<UStaticMeshComponent> Body;

	/** The line with rounded corners a vehicle drives from Start (facing Forward) over Points. */
	static TArray<FVector> RoundedPath(const TArray<FVector>& Corners, float RadiusCm);

private:
	bool MustWait() const;
	FVector At(float AtDistance) const;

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
	bool bWaiting = false;
	TFunction<void()> Arrived;

	TWeakObjectPtr<AATCAircraft> Towed;
	float LastTowYaw = 0.f;
	float TowAngle = 0.f;
};
