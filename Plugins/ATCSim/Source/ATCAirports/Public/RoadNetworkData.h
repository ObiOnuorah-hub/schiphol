#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "Templates/Function.h"
#include "RoadNetworkData.generated.h"

/** A stretch of road between two junctions or ends, drawn from A to B (cm, map coordinates, on the ground). */
USTRUCT()
struct ATCAIRPORTS_API FRoadEdge
{
	GENERATED_BODY()

	UPROPERTY()
	int32 A = 0;

	UPROPERTY()
	int32 B = 0;

	/** The OSM kind: service, unclassified, tertiary, secondary, primary, residential. */
	UPROPERTY()
	FName Kind;

	/** Only from A to B. */
	UPROPERTY()
	bool bOneWay = false;

	/** Under a taxiway: a vehicle is not seen there. */
	UPROPERTY()
	bool bTunnel = false;

	UPROPERTY()
	float SpeedKmh = 30.f;

	UPROPERTY()
	TArray<FVector> Points;

	UPROPERTY()
	float LengthCm = 0.f;

	/** Where it crosses a line of the taxi network (cm from A): a vehicle gives way to aircraft there. */
	UPROPERTY()
	TArray<float> Crossings;

	/** How wide the road looks in the map (cm; 2000 = that or wider, on an apron); 0 = not seen. The lanes depend on it. */
	UPROPERTY()
	float WidthCm = 0.f;

	/** Share of its points with white road paint beside them in the map (ATC.BakeRoads); below 0 = not looked at. Where there
	 * is (almost) none, URoadTrafficSubsystem paints a centre line itself. */
	UPROPERTY()
	float PaintShare = -1.f;
};

USTRUCT()
struct ATCAIRPORTS_API FRoadNode
{
	GENERATED_BODY()

	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	/** The edges that meet here. */
	UPROPERTY()
	TArray<int32> Edges;
};

/** One step of a route: an edge, driven from A to B (forward) or back. */
struct FRoadStep
{
	int32 Edge = INDEX_NONE;
	bool bForward = true;
};

/**
 * The roads of an airport for the traffic on the road (URoadTrafficSubsystem): from OpenStreetMap, only inside the airport
 * fence (Tools/Roads/roads.js -> Data/OSM/<airport>_wegen.txt -> editor ATC.BakeRoads -> /Game/Airports/<map>/Data/DA_Roads_<map>).
 */
UCLASS(BlueprintType)
class ATCAIRPORTS_API URoadNetworkData : public UDataAsset
{
	GENERATED_BODY()

public:
	UPROPERTY(VisibleAnywhere, Category = "ATC|Roads")
	FString Summary;

	UPROPERTY()
	TArray<FRoadNode> Nodes;

	UPROPERTY()
	TArray<FRoadEdge> Edges;

	/** /Game/Airports/<map>/Data/DA_Roads_<map> of this world, or null. */
	static const URoadNetworkData* ForWorld(const UWorld* World);

	/** Fill the edge lists of the nodes and the lengths (after reading). */
	void Link();

	/**
	 * The quickest way from one node to another: time at the speed of each road plus a little per junction. NotFirst: an edge
	 * the route may not start with (the one it came over: no U-turn on a junction). bBright: a bright vehicle (havendienst,
	 * follow-me, LVNL) that may cross a taxiway (TaxiwayRoad). Empty if there is none.
	 */
	TArray<FRoadStep> FindRoute(int32 From, int32 To, int32 NotFirst = INDEX_NONE, bool bBright = false) const;

	/**
	 * Per edge: the road crosses a taxiway or a runway with a name, where only a bright vehicle may go (user 16-12-2026: "only
	 * bright colored vehicles are allowed to cross on to the taxiway"). The road traffic sets it at the start of play (empty or
	 * all false with atc.BrightOnTaxiways 0). Not saved.
	 */
	TArray<bool> TaxiwayRoad;

	/**
	 * Extra seconds per edge on top of its driving time (the road traffic sets it at the start of play: the taxiways a road
	 * crosses), so a route keeps to the roads round the buildings; empty = none. Not saved.
	 */
	TArray<float> ExtraSeconds;
	/**
	 * Per edge: a "tunnel" of OpenStreetMap that is a covered road at ground level (along or under a pier, under a jetway: less
	 * than 2.5 m below the apron beside it), where a vehicle may join or leave the network (FindNearest), as on any road. The road
	 * traffic sets it at the start of play (21-12-2026: no tunnels any more, the user: "just let them drive through"). Not saved.
	 */
	TArray<bool> AtGround;

	/** The node a step ends at, and starts at. */
	int32 EndOf(const FRoadStep& Step) const { return Step.bForward ? Edges[Step.Edge].B : Edges[Step.Edge].A; }
	int32 StartOf(const FRoadStep& Step) const { return Step.bForward ? Edges[Step.Edge].A : Edges[Step.Edge].B; }

	/** How important a road is; a smaller one gives way: service 0, residential/unclassified 1, tertiary 2, secondary 3, primary 4. */
	static int32 Rank(FName Kind);

	/** The points of a step in driving order, moved to the right-hand side of the road on two-way roads (cm; on a narrow service road 0.65 of it). */
	TArray<FVector> LanePoints(const FRoadStep& Step, float LaneOffsetCm) const;

	/**
	 * The place on the network nearest to Point (Allowed may leave edges out): the edge and how far along it from A (cm). Not in a
	 * tunnel under the ground, unless Point is in it itself (within 1.5 m of its height there): a vehicle that gets a new drive while
	 * it drives through the Kaagbaan tunnel goes on from there (21-12-2026: it went straight through the ground to the nearest road).
	 */
	bool FindNearest(const FVector& Point, int32& OutEdge, float& OutAlong, TFunctionRef<bool(int32 Edge)> Allowed) const;

	/** A point moved sideways: to the right of the direction (map axes: X east, Y south, so right of +X is +Y). */
	static FVector RightOf(const FVector& Point, const FVector& Direction, float Cm);
};
