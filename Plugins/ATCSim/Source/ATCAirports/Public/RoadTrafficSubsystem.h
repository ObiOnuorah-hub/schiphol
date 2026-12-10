#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "RoadTrafficSubsystem.generated.h"

class AGroundVehicle;
class URoadNetworkData;
class UStaticMesh;
struct FRoadStep;

/**
 * The traffic on the roads of the airport (only inside the fence, DA_Roads_<map>): vans, cars, trucks, fuel and catering trucks,
 * the airport authority, the Marechaussee and maintenance drive from place to place, wait there a while and drive on.
 * They keep to the right, keep their distance to the vehicle ahead, take a junction one at a time (coming from a smaller road
 * they stop first), give way to aircraft where the road crosses a taxiway or apron line, and are not seen in tunnels.
 * atc.RoadVehicles = how many (0 = none); ATC.Roads = how they are doing.
 */
UCLASS()
class ATCAIRPORTS_API URoadTrafficSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** Take all vehicles away and put Count new ones on the road. */
	void Respawn(int32 Count);

	/** One line: how many drive, wait and stand still, and why. */
	FString Describe() const;

	/** Draw the road network for a while (green: roads, blue: tunnels, red: taxiway crossings, yellow: junctions). */
	void Show(float Seconds) const;

	int32 GetNumVehicles() const { return Cars.Num(); }

	/** A vehicle by number (ATC.Roads watch). */
	AGroundVehicle* GetVehicle(int32 Index) const;

	/** The number of a vehicle that drives into a tunnel within Metres, or INDEX_NONE. */
	int32 FindTunnelAhead(float Metres) const;

private:
	/** A junction it passes on its route: one or more nodes close together, taken one vehicle at a time. */
	struct FPass
	{
		int32 Cluster = INDEX_NONE;
		float Enter = 0.f;
		float Leave = 0.f;
		bool bStop = false;
		bool bStopped = false;
	};

	struct FCar
	{
		TWeakObjectPtr<AGroundVehicle> Vehicle;
		FName Model;
		float LengthCm = 500.f;
		float SpeedFactor = 1.f;
		/** The node its route ends at, or where it stands. */
		int32 Node = INDEX_NONE;
		/** The edge it came over to that node (no U-turn on a junction). */
		int32 LastEdge = INDEX_NONE;
		float Pause = 0.f;
		TArray<FPass> Passes;
		TArray<float> Crossings;
		TArray<FVector2f> Tunnels;
		int32 Holding = INDEX_NONE;
		float StopTimer = 0.f;
		float Stuck = 0.f;
		float Ghost = 0.f;
		bool bHidden = false;
		/** Why it stands still: 0 free, 1 vehicle ahead, 2 junction, 3 stop sign, 4 aircraft, 5 paused. */
		uint8 Reason = 0;
	};

	/** Something on the road, for keeping distance: every ground vehicle (also at the stands). */
	struct FMover
	{
		FVector Location;
		float HalfLength;
		const AGroundVehicle* Vehicle;
	};

	void Setup();
	void Clear();
	bool SpawnOne(int32 Seed);
	/** A new trip from where it stands (Node), to a dead end somewhere: a route, the points, the junctions on it. */
	bool StartTrip(FCar& Car, const TArray<FVector>& Lead);
	/** Drive the route: points on the right-hand side, and where the junctions, crossings and tunnels are on its line. */
	bool DriveRoute(FCar& Car, const TArray<FVector>& Lead, const TArray<FRoadStep>& Route);
	UStaticMesh* Model(FName Name);
	void UpdateCar(int32 Index, float DeltaTime, const TMap<FIntPoint, TArray<int32>>& Grid);
	bool AircraftNear(const FVector& Point, float Radius) const;
	void Release(FCar& Car);

	UPROPERTY(Transient)
	TObjectPtr<URoadNetworkData> Roads;

	UPROPERTY(Transient)
	TMap<FName, TObjectPtr<UStaticMesh>> Models;

	TArray<FCar> Cars;
	TArray<FMover> Movers;
	/** Per node: its junction (cluster) or INDEX_NONE; per cluster: middle, radius, who is on it. */
	TArray<int32> ClusterOf;
	TArray<FVector> ClusterMiddle;
	TArray<float> ClusterRadius;
	TArray<int32> ClusterHolder;
	/** Per node its part of the network (a road on grass in the map may have cut it in parts); per part its nodes and dead ends. */
	TArray<int32> PartOf;
	TArray<TArray<int32>> PartNodes;
	TArray<TArray<int32>> PartDeadEnds;
	FRandomStream Random;
	float OthersTimer = 0.f;
	TArray<TWeakObjectPtr<AGroundVehicle>> Others;

	struct FPlane
	{
		FVector Location;
		FVector Tail;
		FVector Nose;
		float HalfSpan;
		float Speed;
	};
	TArray<FPlane> Planes;
};
