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

	/** One vehicle in the traffic: why it stands still (empty if it is not in it). */
	FString DescribeVehicle(const AGroundVehicle* Vehicle) const;

	/** Draw the road network for a while (green: roads, blue: tunnels, red: taxiway crossings, yellow: junctions). */
	void Show(float Seconds) const;

	int32 GetNumVehicles() const { return Cars.Num(); }

	/** The roads it drives on (null without DA_Roads_<map>). */
	const URoadNetworkData* GetRoads() const { return Roads; }

	/**
	 * The instructor blocks a service road (UOperatorSubsystem, 22-12-2026): on the road closest to Point (within 300 m) a stretch
	 * of RadiusCm; vehicles stop before it and wait until ClearRoadBlocks (one inside it drives out). False: no road there.
	 */
	bool BlockRoadNear(const FVector& Point, float RadiusCm, FVector& OutWhere);
	void ClearRoadBlocks() { RoadBlocks.Reset(); }
	/** Centre (XYZ) and radius (W) of each blocked stretch. */
	const TArray<FVector4f>& GetRoadBlocks() const { return RoadBlocks; }

	/** How far a vehicle keeps to the right of the middle of a two-way road (cm). */
	static constexpr float LaneOffsetCm = 170.f;

	/** A vehicle by number (ATC.Roads watch). */
	AGroundVehicle* GetVehicle(int32 Index) const;

	/** The number of a vehicle that drives into a tunnel within Metres, or INDEX_NONE. */
	int32 FindTunnelAhead(float Metres) const;

	/**
	 * A vehicle with an errand of its own (a platform bus): from where it stands over Depart (points off the road) onto the
	 * nearest road, over the roads like the others (keep right, junctions, aircraft at the crossings), off the road where it is
	 * nearest to Approach[0], and over Approach to its end; then OnArrived. SpeedFactor: of the speed of the roads.
	 * bStayOnRoad: it stops on the road where it would leave it (to wait there). False when there is no way: it stays where it is.
	 */
	bool SendErrand(AGroundVehicle* Vehicle, const TArray<FVector>& Depart, const TArray<FVector>& Approach, float SpeedFactor, TFunction<void()> OnArrived,
		bool bStayOnRoad = false);

	/** The vehicle leaves the road traffic (before it is destroyed). */
	void RemoveErrand(const AGroundVehicle* Vehicle);

private:
	TArray<FVector4f> RoadBlocks;

	/** A junction it passes on its route: one or more nodes close together, taken one vehicle at a time. */
	struct FPass
	{
		int32 Cluster = INDEX_NONE;
		float Enter = 0.f;
		float Leave = 0.f;
		bool bStop = false;
		bool bStopped = false;
		/** The middle of the junction (for traffic from the right). */
		FVector Where = FVector::ZeroVector;
	};

	/** Another car comes to this junction from the right on a road as big as this one, close to its line: it goes first. */
	bool TrafficFromRight(int32 Index, const FPass& Pass) const;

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
		/** On an errand (SendErrand): no trips of its own; OnArrived when it is there. */
		bool bErrand = false;
		TFunction<void()> OnArrived;
		/** Its home (GroundDepots.h, or a car park), the places still to pass on a round, and whether it is out (it goes home next). */
		int32 Home = INDEX_NONE;
		TArray<int32> Stops;
		bool bOut = false;
	};

	/** Something on the road, for keeping distance: every ground vehicle (also at the stands). */
	struct FMover
	{
		FVector Location;
		float HalfLength;
		const AGroundVehicle* Vehicle;
	};

	void Setup();
	/** Asphalt under the roads on grass (the LVNL car's) and a dashed centre line on the roads without paint in the map. */
	void BuildRoadPaint();
	void Clear();
	bool SpawnOne(int32 Seed);
	/** A new trip from where it stands (Node), to a dead end somewhere: a route, the points, the junctions on it. */
	bool StartTrip(FCar& Car, const TArray<FVector>& Lead);
	/**
	 * Drive the route: points on the right-hand side, and where the junctions, crossings and tunnels are on its line. FirstFrom:
	 * it starts this far along the first step, LastTo: it leaves the road this far along the last one (cm, in driving order);
	 * Tail: points after that.
	 */
	bool DriveRoute(FCar& Car, const TArray<FVector>& Lead, const TArray<FRoadStep>& Route, float FirstFrom = 0.f, float LastTo = TNumericLimits<float>::Max(),
		const TArray<FVector>& Tail = TArray<FVector>());
	UStaticMesh* Model(FName Name);
	void UpdateCar(int32 Index, float DeltaTime, const TMap<FIntPoint, TArray<int32>>& Grid);
	/** The half span (cm) of a moving aircraft over or coming to Point; below 0: none. */
	float AircraftNear(const FVector& Point, float Radius) const;
	void Release(FCar& Car);
	/** The taxiways each road crosses (URoadNetworkData::ExtraSeconds, TaxiwayRoad) and the roads round the buildings (bHome). */
	void CostTaxiways();
	/** Yellow, with a beacon: havendienst, follow-me, LVNL. Only they cross a taxiway (atc.BrightOnTaxiways). */
	static bool IsBright(FName Model);
	bool MayCross(const FCar& Car) const { return !bBrightOnly || IsBright(Car.Model); }
	/** atc.BrightOnTaxiways at the start of play. */
	bool bBrightOnly = true;
	/** Per road: it crosses a taxiway or runway with a name (also with atc.BrightOnTaxiways 0, to count). */
	TArray<bool> CrossesTaxiway;
	/**
	 * Per road: a tunnel that is less than 2.5 m under a runway, the only kind where a vehicle still goes out of sight (it never
	 * drives over a runway). In the other tunnels of OpenStreetMap the vehicle stays in sight since 21-12-2026 (the user: "no
	 * tunnel, just let them drive through"): deep under a taxi line it drives under it, else it gives way there (TunnelCrossings).
	 */
	TArray<bool> UnderRunway;
	/** Per tunnel that crosses a taxi line at its level (less than 2.5 m under it): where (cm from A). */
	TMap<int32, TArray<float>> TunnelCrossings;
	/** Per model: how many routes went over a taxiway (ATC.Roads). */
	TMap<FName, int32> TaxiwayTrips;

	UPROPERTY(Transient)
	TObjectPtr<URoadNetworkData> Roads;

	UPROPERTY(Transient)
	TObjectPtr<AActor> PaintActor;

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
	/** The same, with the roads over a taxiway (only an errand to a remote stand takes one: SendErrand). */
	TArray<int32> OpenPartOf;
	TArray<TArray<int32>> PartNodes;
	TArray<TArray<int32>> PartDeadEnds;
	/** The roads round the terminal and the piers (no main taxiway crossed to get there): the trips start and end here. */
	TArray<bool> bHome;
	TArray<int32> HomeNodes;
	TArray<int32> HomeDeadEnds;
	/** Per model the homes it can have (GroundDepots.h): a dead end near the depot, or its road node. */
	TMap<FName, TArray<int32>> DepotHomes;
	/** The road nodes of the LVNL round (GroundDepots.h LvnlRadars), and of the tower at the Polderbaan; INDEX_NONE when no road is near. */
	TArray<int32> LvnlRadarNodes;
	int32 LvnlTowerNode = INDEX_NONE;
	/** The road node nearest Where within MaxCm (of network part Part, or any), or INDEX_NONE. */
	int32 NearestNode(const FVector& Where, float MaxCm, int32 Part = INDEX_NONE) const;
	FRandomStream Random;
	/** Errands that are there, called after the update of all vehicles. */
	TArray<TFunction<void()>> Arrived;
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
