#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "FormationFlyby.generated.h"

class UATCSoundComponent;
class USplineComponent;
class UStaticMeshComponent;

/**
 * Four F-16s in a diamond, low along runway 27 (user 08-12-2026): from the east at 300 ft and 410 kt over the centre line,
 * past the tower. Number 3 (on the tower side) breaks away, passes the tower at the height of the cab windows, climbs
 * away in a turn and flies back into its place. At the end of the runway the leader rocks his wings, the others a moment
 * later; then the formation climbs away into the distance.
 *
 * Every jet is flown by its own "pilot": it follows its place (the leader: the planned line; the others: their place
 * next to the leader as they see him) a little late, in gusty air, with small corrections of stick, rudder and throttle.
 * Nothing is attached to anything: a jet's bank and pitch come from how it moves.
 */
UCLASS(NotPlaceable)
class ATCAIRPORTS_API AFormationFlyby : public AActor
{
	GENERATED_BODY()

public:
	AFormationFlyby();

	virtual void Tick(float DeltaSeconds) override;

	/** The way over runway 09/27 of the taxi network, past Tower Centrum; false (nothing flies) when the map has no 09/27. */
	bool Setup();

	/** Where jet 0..3 is now (cm); number 1 is jet 0. */
	FVector GetJetLocation(int32 Index) const;

	/** Closest number 3 came to the tower (horizontal, cm) and how far below the eye in the cab it was then (cm). */
	float GetClosestToTowerCm() const { return ClosestToTowerCm; }
	float GetBelowEyeAtTowerCm() const { return BelowEyeAtTowerCm; }

	/** Closest any two jets came to each other (cm). */
	float GetClosestPairCm() const { return ClosestPairCm; }

private:
	enum class EMode : uint8 { Formation, Break, Rejoin };

	struct FJet
	{
		FVector Location = FVector::ZeroVector;
		FVector Velocity = FVector::ZeroVector;
		/** What it does now, and the same smoothed: its bank and pitch come from it (cm/s2). */
		FVector Accel = FVector::ZeroVector;
		FVector SmoothAccel = FVector::ZeroVector;
		/** Gusty air and the pilot's own unsteadiness: along, right, up (cm/s2). */
		FVector Gust = FVector::ZeroVector;
		/** Its place error as the pilot sees it: a moment late. */
		FVector SeenError = FVector::ZeroVector;
		FVector SeenRate = FVector::ZeroVector;
		/** Small stick and rudder corrections (deg). */
		float RollWobble = 0.f;
		float PitchWobble = 0.f;
		float YawWobble = 0.f;
		float Roll = 0.f;
		/** Number 3 at the tower: rolled over with its cockpit towards the cab (deg). */
		float ShowRoll = 0.f;
		/** The pilot: how firmly (1/s) and how late (s) he corrects. */
		float Omega = 0.8f;
		float Damping = 0.7f;
		float Reaction = 0.4f;
		/** Flight seconds its wing rock starts (-1: not yet). */
		float WingRockAt = -1.f;
		EMode Mode = EMode::Formation;
		FRandomStream Random;
	};

	/** A point in the frame of runway 27: Along cm past its threshold (west), Left cm to the south (the tower side), Up cm above the runway. */
	FVector Frame(double AlongCm, double LeftCm, double UpCm) const;
	double AlongOf(const FVector& Location) const;

	/** The leader's planned line: height over the ground (cm) at a place along the runway. */
	double LeaderHeight(double AlongCm) const;
	FVector LeaderPlan(double Seconds) const;

	/** Where jet I belongs next to the leader as he flies now. */
	FVector SlotOf(int32 Index) const;

	void Step(float Dt);
	void StepJet(int32 Index, const FVector& Target, const FVector& TargetVelocity, const FVector& TargetAccel, float Dt);
	void StartBreak();
	void UpdateAttitude(int32 Index, float Dt);

	/** Number 3's way past the tower; its speed along it. */
	UPROPERTY()
	TObjectPtr<USplineComponent> BreakPath;

	UPROPERTY()
	TArray<TObjectPtr<UStaticMeshComponent>> Meshes;

	UPROPERTY()
	TArray<TObjectPtr<UATCSoundComponent>> Sounds;

	TArray<FJet> Jets;

	// Runway 27: threshold, the way west, the way to the tower side (south), its length, the ground
	FVector Threshold = FVector::ZeroVector;
	FVector Along = FVector::ForwardVector;
	FVector Left = FVector::RightVector;
	double RunwayLengthCm = 0.0;
	FVector TowerEye = FVector::ZeroVector;
	double TowerGroundZ = 0.0;

	double Seconds = 0.0;
	double SpeedCms = 0.0;
	double StartAlongCm = 0.0;

	// Number 3's break: when it starts, the way along BreakPath (cm), its speeds, the rejoin
	double BreakAlongCm = 0.0;
	double BreakStart = -1.0;
	double BreakDistance = 0.0;
	double PassDistance = 0.0;
	double PassBoostCms = 0.0;
	double RejoinStart = -1.0;
	double RejoinSeconds = 30.0;
	FVector RejoinOffset = FVector::ZeroVector;
	FVector RejoinVelocity = FVector::ZeroVector;

	/** atc.FlybyLook below 0: a camera just outside the cab glass. */
	TWeakObjectPtr<class ACameraActor> LookCamera;

	float ClosestToTowerCm = BIG_NUMBER;
	float BelowEyeAtTowerCm = 0.f;
	float ClosestPairCm = BIG_NUMBER;
	float NextLog = 0.f;
};

/**
 * Starts the F-16 flyby a while after a session on Schiphol starts (atc.FlybyMinutes, 5); ATC.Flyby starts it now.
 */
UCLASS()
class ATCAIRPORTS_API UFlybySubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** The flyby now; nullptr when this map has no runway 09/27. One that is still flying goes first. */
	AFormationFlyby* StartFlyby();

	AFormationFlyby* GetFlyby() const { return Flyby.Get(); }

private:
	TWeakObjectPtr<AFormationFlyby> Flyby;
	FTimerHandle Timer;
};
