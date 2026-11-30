#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameplayTagContainer.h"
#include "GroundServiceSubsystem.generated.h"

class AATCAircraft;
class AGroundVehicle;
class AStand;
class UStaticMesh;

/** What a vehicle does at the stand. */
enum class EGroundJob : uint8 { Tug, Fuel, Catering, CateringAft, Baggage, Belt, Loader, Follow, Extra, Deice };

/** One vehicle of a stand: where it waits and where it works, in the axes of the parked aircraft (cm, nose along +X, right +Y). */
struct FGroundUnit
{
	EGroundJob Job = EGroundJob::Fuel;
	TWeakObjectPtr<AGroundVehicle> Vehicle;
	FVector Wait = FVector::ZeroVector;
	float WaitYaw = 0.f;
	FVector Work = FVector::ZeroVector;
	float WorkYaw = 0.f;
	/** Places it drives over on its way to work, from the waiting place; backwards on the way back. */
	TArray<FVector> Way;
	bool bAtWork = false;
};

/** The vehicles of one stand and the aircraft they serve. */
struct FGroundCrew
{
	TWeakObjectPtr<AStand> Stand;
	TWeakObjectPtr<AATCAircraft> Aircraft;
	FTransform Origin;
	TArray<FGroundUnit> Units;
};

/**
 * The ground handling: every stand the traffic uses has its vehicles on the equipment area beside the nose: a pushback
 * tug, fuel, catering, baggage and belt loader; for wide-bodies and freighters container loaders. When an aircraft has parked
 * and its engines have run down they come to it, when its doors close they drive off; the tug connects, pushes and comes
 * back. A follow-me car leads the biggest arrivals in. In snow the de-icing trucks come before the push.
 * They drive smoothly, keep out of the way of moving aircraft (AGroundVehicle) and never through a parked one: their lines go
 * around it. atc.GroundVehicles 0 = none.
 */
UCLASS()
class ATCAIRPORTS_API UGroundServiceSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** The vehicles for an aircraft at a stand, placed in its axes; the models still to be spawned (tests). */
	static TArray<FGroundUnit> PlanUnits(const class UAircraftTypeData* Type, bool bCargo, int32 Seed, bool bWinter);

	int32 GetNumVehicles() const;

private:
	UFUNCTION()
	void HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	UStaticMesh* Model(const TCHAR* Name);
	AGroundVehicle* Spawn(EGroundJob Job, bool bWide, int32 Seed, const FVector& Place, float Yaw);
	/** The stand's crew, made when an aircraft first stands there. bAtWork: the vehicles already stand around it. */
	void Serve(AATCAircraft* Aircraft, bool bAtWork);
	void Leave(AATCAircraft* Aircraft);
	void SendToWork(FGroundCrew& Crew, int32 Unit);
	void SendToWait(FGroundCrew& Crew, int32 Unit);
	void Place(FGroundCrew& Crew, int32 Unit, bool bAtWork);
	FGroundCrew* CrewOf(const AATCAircraft* Aircraft);
	void ConnectTug(AATCAircraft* Aircraft);
	void ReleaseTug(AATCAircraft* Aircraft);
	void StartFollowMe(AATCAircraft* Aircraft);
	void UpdateFollowMe(float DeltaTime);
	bool IsWinter() const;

	TArray<FGroundCrew> Crews;

	struct FFollowMe
	{
		TWeakObjectPtr<AATCAircraft> Aircraft;
		TWeakObjectPtr<AGroundVehicle> Car;
		float Lead = 0.f;
		bool bDone = false;
		float DoneAt = 0.f;
	};
	TArray<FFollowMe> FollowMes;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UStaticMesh>> Models;

	TMap<TWeakObjectPtr<AATCAircraft>, TWeakObjectPtr<AGroundVehicle>> Tugs;
	float CheckTimer = 0.f;
};
