#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "AircraftMovementComponent.generated.h"

class USplineComponent;
class UAircraftTypeData;

UENUM(BlueprintType)
enum class ETravelDirection : uint8
{
	/** Distance along the spline increases. */
	Forward,
	/** Distance along the spline decreases. */
	Reverse
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE(FOnPathEndReached);

/**
 * The only component that moves the aircraft. It follows a spline at a target speed and knows nothing about
 * stops or turns: the taxi and pushback controllers decide which spline and which speed.
 * The actor origin is the main gear, and the aircraft turns about it. Taxiing nose first (atc.NoseGearTracking 1,
 * Phase 2 B9): the nose gear rolls on the line a wheelbase ahead (Distance + wheelbase) and the main gear trails behind
 * it without sliding sideways (a tractrix), so in a turn the main gear cuts inside, as on a real aircraft. Distance stays
 * the main gear's place along the line (exact on straights, a few metres inside it in a turn). A pushback keeps the main
 * gear on the line (the tug steers). Speed has inertia (AircraftTypeData::Handling). Nothing moves an aircraft off its
 * line: other traffic only changes its speed.
 */
UCLASS(ClassGroup = (ATC), meta = (BlueprintSpawnableComponent))
class ATCAIRCRAFT_API UAircraftMovementComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UAircraftMovementComponent();

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/** Follow a spline. bInNoseAlongTravel false = pushback: the nose points against the travel direction. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Movement")
	void SetPath(USplineComponent* NewPath, ETravelDirection NewDirection, bool bInNoseAlongTravel, float StartDistance, bool bSnap = false);

	UFUNCTION(BlueprintCallable, Category = "ATC|Movement")
	void ClearPath();

	UFUNCTION(BlueprintCallable, Category = "ATC|Movement")
	void SetTargetSpeed(float NewTargetSpeedCms) { TargetSpeed = FMath::Max(NewTargetSpeedCms, 0.f); }

	/** Speed and target speed to zero at once (end of a stop, emergency). */
	UFUNCTION(BlueprintCallable, Category = "ATC|Movement")
	void StopImmediately() { Speed = 0.f; TargetSpeed = 0.f; Accel = 0.f; }

	/** Rolling on from something that moved the aircraft itself (the landing): its speed and braking, without a jerk. */
	void TakeOver(float SpeedCms, float AccelCms2) { Speed = SpeedCms; Accel = AccelCms2; MovedInFrame = GFrameCounter; }

	/** Speed change now, cm/s2 (braking negative). */
	UFUNCTION(BlueprintPure, Category = "ATC|Movement")
	float GetAccel() const { return Accel; }

	/**
	 * The heading of an aircraft with its main gear at Distance on the spline: towards the point SteerPointShare of the
	 * wheelbase further (nose first), or with the nose gear on the line a wheelbase back (a pushback).
	 */
	static FVector HeadingOn(const USplineComponent* Spline, float Distance, float WheelbaseCm, bool bNoseAhead, bool bNoseAlongTravel);

	/** Share of the wheelbase between the main gear and the point on the line the nose steers for. */
	static constexpr float SteerPointShare = 0.16f;

	/** Point on the line; past its ends straight on. */
	static FVector PointOn(const USplineComponent* Spline, float AtDistance);

	/** One step of the main gear behind a nose gear that moved to Nose: it rolls towards it and stays a wheelbase back (no sideways slide). */
	static void TrailGear(const FVector& Nose, FVector& Gear, float WheelbaseCm);

	/**
	 * The poses (main gear, heading) of an aircraft taxiing nose first along Spline from FromCm to ToCm, every StepCm, with
	 * its nose gear on the line as the movement has it (atc.NoseGearTracking): the main gear starts on the line at FromCm.
	 */
	static void TrackPoses(const USplineComponent* Spline, float FromCm, float ToCm, float StepCm, float WheelbaseCm, TArray<FTransform>& OutPoses);

	/** Is the nose gear on the line when taxiing nose first (atc.NoseGearTracking 1, the default)? */
	static bool TracksNoseGear();

	/** Nose gear steering angle now (deg, 0 = straight on): how far the nose wheel is turned to keep on the line. */
	float GetSteeringDeg() const { return SteeringDeg; }

	/** Steering of all aircraft since the start: the largest share of a type's steering limit, seconds past it (ATC.GroundCheck). */
	struct FSteerStats
	{
		float MaxShare = 0.f;
		float MaxDeg = 0.f;
		float SecondsOver = 0.f;
		FString Worst;
	};
	static FSteerStats& SteerStats();

	/** Distance left to the end of the spline in the travel direction. */
	UFUNCTION(BlueprintPure, Category = "ATC|Movement")
	float GetRemainingDistance() const;

	/** Distance needed to stop from the current speed. */
	UFUNCTION(BlueprintPure, Category = "ATC|Movement")
	float GetBrakingDistance() const { return Speed * Speed / (2.f * FMath::Max(DecelerationCms2, 1.f)); }

	UFUNCTION(BlueprintPure, Category = "ATC|Movement")
	bool HasPath() const { return Path != nullptr; }

	/** Takes acceleration, braking and wheelbase from the aircraft type. */
	void ApplyAircraftType(const UAircraftTypeData* Type);

	/** Distance along a spline closest to a world location. */
	static float GetDistanceClosestTo(const USplineComponent* Spline, const FVector& WorldLocation);

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Transient, Category = "ATC|Movement")
	TObjectPtr<USplineComponent> Path;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Movement")
	float Distance = 0.f;

	/** cm/s, always >= 0. */
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Movement")
	float Speed = 0.f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Movement")
	float TargetSpeed = 0.f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Movement")
	ETravelDirection Direction = ETravelDirection::Forward;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "ATC|Movement")
	bool bNoseAlongTravel = true;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Movement")
	float AccelerationCms2 = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Movement")
	float DecelerationCms2 = 100.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Movement")
	float WheelbaseCm = 1500.f;

	/** How long the nose takes to follow the steering (s): heavy aircraft are slower. 0 = exact. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Movement")
	float SteeringSeconds = 0.45f;

	/** How quickly power and brakes come in (cm/s3). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Movement")
	float JerkCms3 = 50.f;

	/** Straight on past the end of the spline by this much before the path ends (onto a stand, see GetParkingShiftCm). */
	float EndExtraCm = 0.f;

	/** Braking for something close by: the brakes come in at once (the taxi controller sets it). */
	bool bUrgent = false;

	/** Fired once when the end (Forward) or start (Reverse) of the spline is reached. */
	UPROPERTY(BlueprintAssignable, Category = "ATC|Movement")
	FOnPathEndReached OnPathEndReached;

private:
	void UpdateSpeed(float DeltaTime);
	void UpdateTransform(float DeltaTime, bool bSnap);

	float Accel = 0.f;
	/** Something else moved the aircraft in this frame already (TakeOver): not a second time. */
	uint64 MovedInFrame = 0;
	float YawDeg = 0.f;
	float YawRateDeg = 0.f;
	float PitchDeg = 0.f;
	/** Nose dip on the nose gear while braking, and how fast it changes: a small nod when the aircraft stops. */
	float DipDeg = 0.f;
	float DipRateDeg = 0.f;
	/** Body roll on the gear in a turn (outwards): small, the wheels of the model do not move in their struts. */
	float LeanDeg = 0.f;
	/**
	 * Nose gear tracking: where the main gear rolled to (while bTracking), how far the nose gear was beside the line when
	 * the path began (goes away over NoseBlendLengthCm as it rolls, so the nose does not jump onto the line), the steering.
	 */
	FVector TrackGear = FVector::ZeroVector;
	float TrackDistance = 0.f;
	bool bTracking = false;
	FVector NoseBlend = FVector::ZeroVector;
	float NoseBlendLeftCm = 0.f;
	float NoseBlendLengthCm = 1.f;
	float SteeringDeg = 0.f;
	/** Where the aircraft was beside the line when the path began (a landing onto its exit): goes away over BlendLengthCm. */
	FVector BlendOffset = FVector::ZeroVector;
	float BlendLeftCm = 0.f;
	float BlendLengthCm = 1.f;
	bool bEndReported = false;
};
