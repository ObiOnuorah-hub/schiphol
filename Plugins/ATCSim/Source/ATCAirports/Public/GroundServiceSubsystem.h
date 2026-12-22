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
	FString Livery;   // the handler of the aircraft it serves (LiveryOf): its tugs, baggage and loaders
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

	/** The depots, their fuel trucks and catering, and what each one does (ATC.GroundTasks). */
	FString DescribeDepots() const;
	/** The aircraft a fuel truck or the catering works at now (State 2), for a picture. */
	TArray<FName> GetServedCallsigns(EGroundJob Job) const;

	/**
	 * A tow to a hangar (UHangarTowSubsystem): the tug that pushed the aircraft stays on its nose gear (Pushback_Completed does
	 * not let it go) and leaves its stand's crew; at the hangar this lets it go: it drives off round the wing, over the service
	 * roads back to the tug place at its stand (URoadTrafficSubsystem::SendErrand) and is that crew's tug again (or, when the
	 * crew has another one by then, it goes into the depot: gone).
	 */
	void ReleaseTowTug(AATCAircraft* Aircraft, bool bSideways = false);
	/**
	 * A tow from a hangar back to a gate (22-12-2026): one of the hangar's own tugs, beside the nose, drives past it and
	 * backwards onto the nose gear (as a stand's tug does), pushes it out and tows it to its gate; there ReleaseTowTug
	 * (bSideways: out from under the nose to the side, the building is ahead) sends it back to the hangar over the service
	 * roads. False: no ground vehicles.
	 */
	bool BringHangarTug(AATCAircraft* Aircraft);

	/** A small GA fuel truck (Avgas 100LL or Jet A-1; Art/Voertuigen TankwagenGA*, its working model with the hose out), parked
	 *  here; null with atc.GroundVehicles 0 or without the model. The general aviation drives it (UGeneralAviationSubsystem). */
	AGroundVehicle* SpawnGAFuelTruck(bool bAvgas, const FVector& Place, float Yaw);
	/** The tug on a towed aircraft's nose gear (null: none). */
	AGroundVehicle* GetTowTug(const AATCAircraft* Aircraft) const;
	/** Tugs on their way back from a tow, over the roads. */
	int32 GetReturningTugs() const { return ReturningTugs; }

private:
	UFUNCTION()
	void HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	UStaticMesh* Model(const TCHAR* Name);
	AGroundVehicle* Spawn(EGroundJob Job, bool bWide, int32 Seed, const FVector& Place, float Yaw, const FString& Livery = FString());
	UStaticMesh* Variant(const TCHAR* Name, const FString& Livery);
	static FString LiveryOf(const AATCAircraft* Aircraft, int32 Seed);
	/** The stand's crew, made when an aircraft first stands there. bAtWork: the vehicles already stand around it. */
	void Serve(AATCAircraft* Aircraft, bool bAtWork);
	void Leave(AATCAircraft* Aircraft);
	void SendToWork(FGroundCrew& Crew, int32 Unit);
	void SendToWait(FGroundCrew& Crew, int32 Unit);
	void Place(FGroundCrew& Crew, int32 Unit, bool bAtWork);
	FGroundCrew* CrewOf(const AATCAircraft* Aircraft);
	void ConnectTug(AATCAircraft* Aircraft);
	void ReleaseTug(AATCAircraft* Aircraft);
	/** Pushed back for a tow: the tug stays on and leaves its crew (TowTugs). */
	void KeepTowTug(AATCAircraft* Aircraft);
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
	struct FTowTug
	{
		TWeakObjectPtr<AGroundVehicle> Tug;
		/** Its stand and its place there (world), to go back to. */
		TWeakObjectPtr<AStand> Stand;
		FVector Home = FVector::ZeroVector;
		float HomeYaw = 0.f;
	};
	TMap<TWeakObjectPtr<AATCAircraft>, FTowTug> TowTugs;
	/** Hangar tugs (BringHangarTug): where they came from, to go back to. */
	TMap<TWeakObjectPtr<AATCAircraft>, FTransform> HangarTugHomes;
	int32 ReturningTugs = 0;
	float CheckTimer = 0.f;

	// The fuel trucks and the catering live at their depots (GroundDepots.h, GroundServiceDepots.cpp): when an aircraft has parked
	// the nearest free one comes over the roads, works, and goes back (or straight on to the next aircraft that waits for one)
	struct FDepot
	{
		FString Name;
		EGroundJob Job = EGroundJob::Fuel;
		/** Where they park: beside the road near the depot, facing along it. */
		TArray<FTransform> Slots;
		TArray<bool> Taken;
	};
	struct FDepotVehicle
	{
		TWeakObjectPtr<AGroundVehicle> Vehicle;
		EGroundJob Job = EGroundJob::Fuel;
		int32 Depot = INDEX_NONE;
		int32 Slot = INDEX_NONE;
		/** 0 parked at the depot, 1 on its way to a job, 2 at work, 3 on its way back. */
		uint8 State = 0;
		TWeakObjectPtr<AStand> Stand;
		int32 Unit = INDEX_NONE;
		FName Callsign;
		/** Counts the jobs: a timer of an old job does not end a new one. */
		int32 JobId = 0;
		/** Called when its aircraft landed: it waits on the road near the stand until the aircraft is there (game time it was called). */
		bool bStaging = false;
		double CalledAt = 0.0;
	};
	TArray<FDepot> Depots;
	TArray<FDepotVehicle> DepotVehicles;
	/** Jobs that wait for a vehicle: the stand and the unit of its crew. */
	TArray<TPair<TWeakObjectPtr<AStand>, int32>> Waiting;
	static bool IsDepotJob(EGroundJob Job) { return Job == EGroundJob::Fuel || Job == EGroundJob::Catering || Job == EGroundJob::CateringAft; }
	static EGroundJob DepotJobOf(EGroundJob Job) { return Job == EGroundJob::CateringAft ? EGroundJob::Catering : Job; }
	void SetupDepots();
	FDepotVehicle* FindDepotVehicle(const AGroundVehicle* Vehicle);
	/** The nearest free one to this unit of the crew, or the job waits. */
	void CallFromDepot(FGroundCrew& Crew, int32 Unit);
	/** Arrivals that landed and still taxi to their stand: 1.5 km from it they call ahead. */
	TArray<TWeakObjectPtr<AATCAircraft>> Inbound;
	/** An arrival is 1.5 km from its stand: a fuel truck and the catering already go to the road near it (a turnaround here is 4 to 12 minutes). */
	void CallAhead(AATCAircraft* Aircraft);
	/** Ones that wait near a stand for an aircraft that does not come (after 20 minutes): home. */
	void CheckStaging();
	void Dispatch(FDepotVehicle& Entry, FGroundCrew& Crew, int32 Unit, const TArray<FVector>& Depart);
	void ArrivedAtJob(TWeakObjectPtr<AGroundVehicle> Vehicle, int32 JobId);
	/** Done (or the aircraft goes): off the aircraft, then to the next job that waits, else home. */
	void JobDone(TWeakObjectPtr<AGroundVehicle> Vehicle, int32 JobId);
	void NextJobOrHome(TWeakObjectPtr<AGroundVehicle> Vehicle, const TArray<FVector>& Depart);
	/** At the start: a vehicle already at work at an aircraft that stood there (it goes to its depot when done). */
	AGroundVehicle* SpawnAtWork(FGroundCrew& Crew, int32 Unit, bool bWide, int32 Seed);
};
