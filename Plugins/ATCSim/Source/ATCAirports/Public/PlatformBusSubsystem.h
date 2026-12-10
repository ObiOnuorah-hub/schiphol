#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "GameplayTagContainer.h"
#include "PlatformBusSubsystem.generated.h"

class AATCAircraft;
class AGroundVehicle;
class UAircraftTypeData;
class UPlatformBusData;
class UStaticMesh;

/**
 * The platform buses: an aircraft on a stand without a jet bridge (DA_Buses_<map>, editor ATC.BakeBuses) has its passengers
 * brought and taken by bus. When it has landed, buses drive from the bus stop at the pier to its stand and wait beside its
 * front door; when it has parked the passengers get off into them, a full bus drives back to the terminal. Then the
 * boarding: buses with the new passengers drive to it and they get on; the doors close only when the last one is in
 * (UAircraftIdentityComponent::bBoarding holds the departure). The buses drive over the roads with the road traffic
 * (URoadTrafficSubsystem::SendErrand) and over the apron to the aircraft. atc.PlatformBuses = how many buses (0 = none).
 */
UCLASS()
class ATCAIRPORTS_API UPlatformBusSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Passengers in one bus (a Cobus 3000 takes about 110, most of them standing). */
	static constexpr int32 Capacity = 110;

	/** The seats of a type: by its ICAO type, else a guess by its size. */
	static int32 SeatsOf(const UAircraftTypeData* Type);

	/**
	 * Where a bus stands beside an aircraft, in its axes (cm, main gear at 0, nose to +X, right +Y): on the left (the side without
	 * equipment), Side cm from the axis (negative), by the front door, its own nose to the tail. ApproachTo: the way in, from the
	 * road ahead of the nose. BackOut: reversing out to ahead of the nose with its rear swinging in; LeaveFrom: from there
	 * forward, turning away (a three-point turn, clear of the wing).
	 */
	static FTransform BusSpot(const UAircraftTypeData* Type, float Side);
	static TArray<FVector> ApproachTo(const UAircraftTypeData* Type, float Side);
	static TArray<FVector> BackOut(const UAircraftTypeData* Type, float Side);
	static TArray<FVector> LeaveFrom(const UAircraftTypeData* Type, float Side);

	/** The usual Side of bus Slot (0, 1, 2: side by side, 4.5 m apart). */
	static float DefaultSide(const UAircraftTypeData* Type, int32 Slot);

	/** One line: buses and aircraft served by them. */
	FString Describe() const;

	/** One bus: what it does, for which aircraft, how many passengers. */
	FString DescribeBus(int32 Index) const;

	int32 GetNumBuses() const { return Buses.Num(); }
	AGroundVehicle* GetBus(int32 Index) const;

	/** As if a parked aircraft on a stand without a jet bridge just arrived (ATC.Buses turn): passengers off, then on. False if it is not on such a stand. */
	bool RestartTurn(AATCAircraft* Aircraft);

	/** A bus that is with an aircraft or on its way to one, for ATC.Buses watch; INDEX_NONE if none. */
	int32 FindBusy() const;

private:
	/** Holding: on the road near its aircraft, until a place by the door is free. */
	enum class EBus : uint8 { Idle, ToAircraft, AtAircraft, Turning, ToStation, Unloading, Holding };
	struct FBus
	{
		TWeakObjectPtr<AGroundVehicle> Vehicle;
		int32 Station = 0;
		int32 Bay = 0;
		EBus State = EBus::Idle;
		TWeakObjectPtr<AATCAircraft> Aircraft;
		int32 Slot = 0;   // INDEX_NONE: no place by the door free yet (it waits on the road nearby)
		float Side = 0.f;
		int32 Passengers = 0;
		/** It brings passengers to the aircraft (boarding), else it takes them (arrival). */
		bool bBoarding = false;
		float Timer = 0.f;
	};

	enum class ETurn : uint8 { Arriving, Deboarding, Cleaning, Boarding, Done };
	struct FTurn
	{
		TWeakObjectPtr<AATCAircraft> Aircraft;
		ETurn Phase = ETurn::Arriving;
		int32 Station = 0;
		/** Passengers in the aircraft now; still to get off; still to get on (in no bus yet); got on. */
		int32 OnBoard = 0;
		int32 ToBoard = 0;
		int32 Boarded = 0;
		int32 Total = 0;
		float ParkedAt = -1.f;
		float Since = 0.f;
		float Started = 0.f;
		float Flow = 0.f;
		/** How long a bus drives from the station to it (s). */
		float DriveSeconds = 0.f;
	};

	UFUNCTION()
	void HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	bool IsRemote(const AATCAircraft* Aircraft) const;
	/** Start the bus work for an aircraft: from its landing (deboarding first) or parked at the start (boarding only). */
	void StartTurn(AATCAircraft* Aircraft, bool bParked);
	void EndTurn(int32 Index, const TCHAR* Why);
	void UpdateTurn(int32 Index, float DeltaTime);
	/** An idle bus (nearest station first, a new one if there is room) sent to the aircraft; false if none. */
	bool Dispatch(FTurn& Turn, bool bBoarding, int32 Passengers);
	void SendToAircraft(int32 Bus);
	/** Done at the aircraft: the three-point turn out, then home over the roads. */
	void LeaveAircraft(int32 Bus);
	/** A bus that waits nearby drives into this free place by the door. */
	void DriveIntoSlot(int32 Bus, int32 Slot);
	/** The bus is by the door (or on the road nearby, when it had no place). */
	void ArrivedAtAircraft(TWeakObjectPtr<AGroundVehicle> Vehicle);
	void SendHome(int32 Bus);
	void RemoveBus(int32 Bus);
	int32 SpawnBus(int32 Station, const FTransform* Place = nullptr);
	/** The bus stop of a station: bays behind each other on the right-hand side of the road (from the road network). */
	FTransform BayOf(int32 Station, int32 Bay) const;
	int32 FreeBay(int32 Station) const;
	int32 NearestStation(const FVector& Location) const;
	/** The station with the shortest way over the roads to the road ahead of the aircraft's stand (per stand). */
	int32 StationFor(const AATCAircraft* Aircraft);
	TMap<FName, int32> StationOf;
	/** The way over the roads from that station to the stand (cm). */
	TMap<FName, float> StationDistance;
	int32 FreeSlot(const AATCAircraft* Aircraft);
	/**
	 * The Side of each slot at this aircraft: the places up to 25 m from the fuselage that keep the bus off the roads (per stand
	 * and type); none: only the first place (on the road then). Fewer places: the buses come one after another.
	 */
	const TArray<float>& SidesFor(const AATCAircraft* Aircraft);
	TMap<FString, TArray<float>> Sides;
	static FTransform OriginOf(const AATCAircraft* Aircraft);
	FTurn* TurnOf(const AATCAircraft* Aircraft);
	float Now() const;

	struct FStationBay
	{
		FVector Location;
		FVector Forward;
		/** The road it is on. */
		int32 Edge = INDEX_NONE;
	};
	/** Per station: the first bay and the way the road goes there. */
	TArray<FStationBay> StationBays;

	UPROPERTY(Transient)
	TObjectPtr<const UPlatformBusData> Data;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> BusMesh;

	TArray<FBus> Buses;
	TArray<FTurn> Turns;
	FRandomStream Random;
	float CheckTimer = 0.f;
};
