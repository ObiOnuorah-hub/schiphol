#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GroundObstacles.generated.h"

class UAircraftTypeData;

/** What stands or moves on the platform besides aircraft (Phase 2 B10). */
enum class EGroundObstacleKind : uint8
{
	Vehicle,
	Helicopter,
	Equipment
};

/** Something an aircraft's wings, engines or body could hit, and what it hits (ATC.CheckAllGates, the taxi look-ahead, pushbacks). */
struct ATCAIRCRAFT_API FGroundObstacleHit
{
	/** Index of the first pose that touches it; INDEX_NONE = nothing. */
	int32 Pose = INDEX_NONE;
	TWeakObjectPtr<AActor> Actor;
	EGroundObstacleKind Kind = EGroundObstacleKind::Vehicle;
	bool bStatic = false;
	/** Which part of the aircraft (fuselage, left wing, right engine, tailplane ...) and what (name, height). */
	FString Part;
	FString What;
	bool bMoving = false;
};

/**
 * The aircraft's body as capsules with the height they are at (Phase 2 B10): fuselage from the ground up, the wings from
 * their underside, the engines under them (low), the tailplane high. From the type's length and span; heights are estimates
 * by size (wing underside 2 m + 3 % of the span, engines from 0.5 m, nacelle 5.5 % of the span).
 */
struct ATCAIRCRAFT_API FAircraftBodyPart
{
	FVector From;
	FVector To;
	float RadiusCm = 0.f;
	/** Its lowest point above the ground (cm). */
	float BottomCm = 0.f;
	const TCHAR* Name = TEXT("");
};

/**
 * Vehicles and helicopters register here (AGroundVehicle, APoliceHelicopter), so aircraft can look ahead along their way
 * for them without going through every actor. Also the check against buildings, jet bridges and masts (the static world).
 */
UCLASS()
class ATCAIRCRAFT_API UGroundObstacleSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	/** In or update: its size (cm) as a box round its origin, along its forward vector. */
	void Register(AActor* Actor, EGroundObstacleKind Kind, float HalfLengthCm, float HalfWidthCm, float HeightCm);
	void Unregister(AActor* Actor);

	/** The aircraft it tows or leads (a tug, a follow-me car): never in that one's way. Null: on its own again. */
	void SetWith(AActor* Obstacle, const AActor* Aircraft);

	/** Moving (driving, flying) or standing: a standing one in the way is reported, a moving one waited for. */
	void SetMoving(AActor* Obstacle, bool bMoving);

	/**
	 * The first of Poses (main gear, heading) where Type's body comes within MarginCm of a registered vehicle or helicopter
	 * (and the obstacle is higher than that part's underside). Self and what is with it are left out.
	 */
	bool FindInSweep(const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self, FGroundObstacleHit& Out,
		const TSet<const AActor*>* Ignore = nullptr) const;

	/**
	 * A pushback's rule (ATrafficDirector::Depart, the operator's pushback): the first moving vehicle or helicopter in the
	 * swept area. Standing ones (the service round's GPU, belt loader, stairs at the stand) are passed over and the first of
	 * them given in OutStanding: they are part of the turnaround and only reported.
	 */
	bool FindBlockingInSweep(const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self, FGroundObstacleHit& Out,
		FGroundObstacleHit* OutStanding = nullptr) const;

	/**
	 * The same against the static world (collision channel WorldStatic: buildings, jet bridges, masts, parked models), not the
	 * ground. What already touches the aircraft at the first pose (a docked jet bridge, stairs) is left out: it moves away
	 * before the aircraft does. Sampled every StepCm along the poses.
	 */
	static bool FindStaticInSweep(UWorld* World, const UAircraftTypeData* Type, const TArray<FTransform>& Poses, float MarginCm, const AActor* Self,
		FGroundObstacleHit& Out, bool bSkipFuselage = false);

	/** Poses of a pushback along the main gear's way (Points, from the stand): the nose a wheelbase back along it, every StepCm. */
	static void PushbackPoses(const TArray<FVector>& Points, float WheelbaseCm, float StepCm, TArray<FTransform>& Out);

	/** The body of Type at Pose (main gear on the ground, heading). */
	static void BodyParts(const UAircraftTypeData* Type, const FTransform& Pose, TArray<FAircraftBodyPart, TInlineAllocator<8>>& Out);

	int32 Num() const { return Obstacles.Num(); }

	/** Since the start: aircraft that slowed or stopped for a vehicle or helicopter in their way (taxi look-ahead), pushbacks held. */
	struct FStats
	{
		int32 TaxiStopsVehicle = 0;
		int32 TaxiStopsHelicopter = 0;
		int32 StandingInTheWay = 0;
		int32 PushbacksHeld = 0;
		int32 StaticChecks = 0;
		double StaticCheckMs = 0.0;
		int32 SweepChecks = 0;
		double SweepCheckMs = 0.0;
	};
	FStats Stats;

private:
	struct FObstacle
	{
		TWeakObjectPtr<AActor> Actor;
		EGroundObstacleKind Kind = EGroundObstacleKind::Vehicle;
		float HalfLengthCm = 300.f;
		float HalfWidthCm = 150.f;
		float HeightCm = 300.f;
		TWeakObjectPtr<const AActor> With;
		bool bMoving = false;
	};
	TArray<FObstacle> Obstacles;
	FObstacle* Find(const AActor* Actor);
};
