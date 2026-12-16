#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "TaxiGraphData.generated.h"

/** What a stretch of the taxi network is. */
UENUM(BlueprintType)
enum class ETaxiEdgeKind : uint8
{
	Taxiway,
	/** Taxilane over an apron. */
	Apron,
	/** Lead-in line of a stand. */
	LeadIn,
	/** Between a runway centreline and the paint of a taxiway: an exit, or an entry when driven the other way. */
	Exit,
	Runway,
	/** A taxiway straight across a runway. */
	Crossing
};

/** How a stretch was made. */
UENUM(BlueprintType)
enum class ETaxiEdgeShape : uint8
{
	/** Along a painted yellow line. */
	Line,
	/** A curve where two lines cross or meet without a painted curve (radius at least 20 m). */
	Turn,
	/** Straight on, or a smooth curve, over a gap in the paint. */
	Gap,
	/** Two lines that touch or run together. */
	Join,
	/** An OSM taxiway where there is no paint. */
	Osm,
	/** Curve from a runway centreline to the paint of an exit (radius at least 25 m). */
	Connector,
	/** Along a runway centreline. */
	Centreline
};

/** A node of the taxi network: a junction, the start of a curve, a holding point, a stand, a point on a runway. */
USTRUCT(BlueprintType)
struct FTaxiGraphNode
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector Location = FVector::ZeroVector;

	/** The edges that start or end here. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<int32> Edges;

	/** On a painted runway-holding position marking. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	bool bHoldingPoint = false;

	/** On a runway centreline. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	bool bOnRunway = false;

	/** At the end of a runway (its threshold). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	bool bRunwayEnd = false;

	/** The runway of a holding point or a runway node (for example 09/27). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Runway;

	/** The stand whose lead-in line this is on (Stand.EHAM.<ref>). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Stand;

	/** One of the map's stands that the traffic uses. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	bool bTrafficGate = false;
};

/**
 * A two-way stretch between two nodes. Which way it may be driven and which turn is allowed follows from the direction
 * at its ends: no sharp kink, no turning back (like on the painted lines).
 */
USTRUCT(BlueprintType)
struct FTaxiGraphEdge
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	int32 A = INDEX_NONE;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	int32 B = INDEX_NONE;

	/** The line from A to B (cm, on the ground). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<FVector> Points;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	float LengthCm = 0.f;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	ETaxiEdgeKind Kind = ETaxiEdgeKind::Taxiway;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	ETaxiEdgeShape Shape = ETaxiEdgeShape::Line;

	/** Name of the taxiway (OSM), for example A or N5. None = not known. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Taxiway;

	/** Width of the taxiway (OSM, m); 0 = not known. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	float WidthM = 0.f;

	/**
	 * Which way: 1 = from A to B, -1 = from B to A, 0 = both. 1 / -1: keep right on a dual taxiway (the other one 40-115 m
	 * beside it). 2 / -2: one-way by the ground movement chart (A round the terminal clockwise, B the other way round).
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	int32 KeepRight = 0;

	/** The runway of a runway, exit or crossing stretch. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Runway;

	/**
	 * Direction of travel from A to B where it leaves A, and where it arrives at B (2D, unit): that of the painted line,
	 * also on a short hop between two lines that touch. Driven from B to A both turn round.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector2D TangentA = FVector2D::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector2D TangentB = FVector2D::ZeroVector;

	/** Driven the wrong way (from B to A when bReverse): against its keep right or one-way. */
	bool IsAgainst(bool bReverse) const { return KeepRight != 0 && (KeepRight > 0) == bReverse; }

	/** One-way by the chart, not only keep right. */
	bool IsOneWay() const { return KeepRight >= 2 || KeepRight <= -2; }
};

/** A place on the network: on an edge, going one way, some distance from where that way starts. */
USTRUCT(BlueprintType)
struct FTaxiGraphPosition
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	int32 Edge = INDEX_NONE;

	/** Going from B to A. */
	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	bool bReverse = false;

	/** From the node it comes from (A, or B when reversed), along the edge (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	float DistanceCm = 0.f;

	/** How far the location was from the edge (cm). */
	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	float OffsetCm = 0.f;

	bool IsValid() const { return Edge != INDEX_NONE; }
};

USTRUCT(BlueprintType)
struct FTaxiGraphRunway
{
	GENERATED_BODY()

	/** For example 09/27. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Ref;

	/** The threshold at A (for example 09) and at B (27). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName EndA;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName EndB;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector A = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector B = FVector::ZeroVector;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	float HalfWidthCm = 2250.f;
};

/**
 * A painted nose-gear stop mark of a stand (Tools/Lines/stopmarks.js, ATC.BakeStopMarks): where a short bar crosses its
 * lead-in line. A stand has one per aircraft size (user 16-12-2026: "the nose gear must stop exactly at the stop marking").
 */
USTRUCT(BlueprintType)
struct FTaxiStopMark
{
	GENERATED_BODY()

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Stand;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FVector Location = FVector::ZeroVector;
};

/**
 * A painted lead-off line from a runway's centre line onto an exit (Tools/Lines/leadoffs.js, ATC.BakeLeadOffs): where the
 * network made up a curve from the centre line to the yellow line (the line stopped at the runway edge in the bake) and the
 * paint goes on all the way to the centre line. Landings follow it instead of the made-up curve (user 09-12-2026).
 */
USTRUCT(BlueprintType)
struct FTaxiLeadOff
{
	GENERATED_BODY()

	/** Its runway (ref, for example 18R/36L). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FName Runway;

	/** The node of the network where it ends on the yellow line. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	int32 PaintNode = INDEX_NONE;

	/** From the centre line (the first point is on it) to that node (the last), every 2 m (cm). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<FVector> Points;
};

/**
 * The taxi network of an airport for routes worked out during play (Docs/Plan_Knooppuntennetwerk.md): nodes and
 * stretches over the painted yellow lines, the runways with a curve to every exit, holding points and stands. Made by
 * Tools/Lines/bake.js and the editor command ATC.BakeTaxiGraph.
 */
UCLASS(BlueprintType)
class ATCAIRCRAFT_API UTaxiGraphData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** ICAO code, for example EHAM. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FString Airport;

	/** What is in it, in words. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	FString Summary;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<FTaxiGraphRunway> Runways;

	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	TArray<FTaxiGraphNode> Nodes;

	UPROPERTY(BlueprintReadOnly, Category = "Taxi graph")
	TArray<FTaxiGraphEdge> Edges;

	/** The painted lead-off lines of the exits (FTaxiLeadOff). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<FTaxiLeadOff> LeadOffs;

	/** The painted nose-gear stop marks of the stands (FTaxiStopMark). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Taxi graph")
	TArray<FTaxiStopMark> StopMarks;

	/**
	 * The painted stop marks on a stand's lead-in line through End along Direction (from 40 m before to 25 m past End,
	 * within 1.5 m of it), only the row around End (at most 8 m apart): cm from End along Direction, the outermost first.
	 * Empty: the stand has none.
	 */
	TArray<float> FindStopMarks(const FVector& End, const FVector& Direction) const;

	/** The painted lead-off line of an exit edge driven that way (off the centre line of its runway); null when it has none. */
	const FTaxiLeadOff* FindLeadOff(int32 Edge, bool bReverse) const;

	/** The node of a stand (Stand.EHAM.<ref>); INDEX_NONE when it has none. */
	int32 FindStand(FName Stand) const;

	/** The nearest node (2D); INDEX_NONE when none is within MaxDistanceCm. */
	int32 NearestNode(const FVector& Location, float MaxDistanceCm = 5000.f) const;

	/** The other end of an edge. */
	int32 OtherEnd(int32 Edge, int32 Node) const;

	/** Direction of travel (2D, unit) along an edge where it leaves Node. */
	FVector2D DirectionFrom(int32 Edge, int32 Node) const;

	/** Direction of travel (2D, unit) along an edge where it arrives at Node, coming from its other end. */
	FVector2D DirectionInto(int32 Edge, int32 Node) const;

	/**
	 * The place on the network nearest to Location (2D, within MaxDistanceCm) where an aircraft going Heading fits: the
	 * edge's direction there within 35 degrees of it (zero Heading: any direction). OnlyKind: only edges of that kind.
	 */
	FTaxiGraphPosition Locate(const FVector& Location, const FVector2D& Heading, float MaxDistanceCm = 3000.f, TOptional<ETaxiEdgeKind> OnlyKind = {}) const;

	/** The node an edge is driven from / to. */
	int32 FromNode(int32 Edge, bool bReverse) const { return bReverse ? Edges[Edge].B : Edges[Edge].A; }
	int32 ToNode(int32 Edge, bool bReverse) const { return bReverse ? Edges[Edge].A : Edges[Edge].B; }

	/** Direction of travel where an edge is left from its start / arrived at its end, driven that way. */
	FVector2D StartTangent(int32 Edge, bool bReverse) const { return bReverse ? -Edges[Edge].TangentB : Edges[Edge].TangentA; }
	FVector2D EndTangent(int32 Edge, bool bReverse) const { return bReverse ? -Edges[Edge].TangentA : Edges[Edge].TangentB; }

	/** Point and direction at a distance along an edge driven that way. */
	FVector PointAlong(int32 Edge, bool bReverse, float DistanceCm, FVector2D* OutDirection = nullptr) const;

	/** The widest wingspan for a taxiway of that width (ICAO 23 m: code E, 65 m); 0 = no limit known. */
	static float MaxWingspanM(float WidthM);

	/** The network of the map that is played: /Game/Airports/<map>/Data/DA_TaxiGraph_<map>; null when it has none. */
	static const UTaxiGraphData* ForWorld(const UWorld* World);

	/**
	 * The runway an edge goes onto (its Ref): that of a runway, exit or crossing stretch, and for any other the runway whose
	 * pavement it reaches (the network calls some exit lines of 27, and the gaps between them along it, taxiway). None: none.
	 */
	FName RunwayUnder(int32 Edge) const;

	/**
	 * Whether an edge lies on a platform without stands, like the de-icing pads south of 36C: within 30 m of an apron line
	 * that is more than 120 m from every stand. The planner takes it only when there is no other way.
	 */
	bool OnEmptyApron(int32 Edge) const;

	/** Whether the middle of an edge lies within 250 m of such a platform (worked out with OnEmptyApron). */
	bool NearEmptyApron(int32 Edge) const;

private:
	/** RunwayUnder of every edge, worked out on first use. */
	mutable TArray<FName> EdgeRunways;

	/** OnEmptyApron of every edge, worked out on first use. */
	mutable TArray<bool> EdgeOnEmptyApron;

	/** NearEmptyApron of every edge, worked out with EdgeOnEmptyApron. */
	mutable TArray<bool> EdgeNearEmptyApron;
};
