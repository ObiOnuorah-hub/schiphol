#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "TaxiGraphData.h"

class ATaxiRoute;
class UAircraftTypeData;
class UWorld;

/** What a taxi route has to do (step 2 of Docs/Plan_Knooppuntennetwerk.md). */
struct ATCAIRCRAFT_API FTaxiPlanRequest
{
	/** Where it starts, going one way (Locate). */
	FTaxiGraphPosition Start;

	/** Where it may end: any of these nodes. */
	TArray<int32> GoalNodes;

	/** Arriving at the goal going this way (within 35 degrees); zero: any way. */
	FVector2D GoalHeading = FVector2D::ZeroVector;

	/** Arriving at the goal over this edge (a place partway along it, PlansToPlace); INDEX_NONE: over any. */
	int32 GoalEdge = INDEX_NONE;

	/** Its own stand: the lead-in lines of the other stands are parking places (100 times the cost). */
	FName OwnStand;

	/** Wingspan (m): a taxiway too narrow for it (ICAO, by its width) costs 10 times as much. 0 = no rule. */
	float WingspanM = 0.f;

	/** The runway it lands on or takes off from: only its centreline and exits may be used; crossing others is allowed. */
	FName Runway;

	/** Extra cost of crossing a runway (cm): taxiing round its end is better unless that is much longer. */
	float CrossingCostCm = 100000.f;

	/** The runway in use for landings (its Ref, for example 09/27): crossing it costs LandingCrossingCostCm more, the wait for a gap between the landings. */
	FName LandingRunway;
	float LandingCrossingCostCm = 500000.f;

	/** The curves the network made up from a runway centreline to the end of the paint (ETaxiEdgeShape::Connector) cost this many times their length. Departures: 5, so a painted line onto the runway wins where there is one (at 24: up to 300 m more taxiing to the line at the threshold). */
	float ConnectorFactor = 1.f;

	/** An arrival to a stand with its own way in (ATCTaxiRules::WayInTo): the other ways into that apron cost 20 times as much. */
	FName WayIn;

	/** Keep right on dual taxiways: a metre on the wrong one of a pair counts double. */
	bool bKeepRight = true;

	/** Leaving the runway (an arrival): after the edge it starts on, no centre line or exit of any runway (no rolling back along it). */
	bool bLeaveRunway = false;

	/** Extra cost factor per edge (for example a closed taxiway: a large number); empty = none. */
	const TArray<float>* EdgeCost = nullptr;
};

/** A route over the network: the edges in order, each driven one way. */
struct ATCAIRCRAFT_API FTaxiPlan
{
	TArray<int32> Edges;
	TArray<bool> Reverse;
	/** Where it starts on the first edge (cm along the way it is driven). */
	float StartCm = 0.f;
	/** Where it ends on the last edge (cm along the way it is driven); 0: at its end. */
	float EndCm = 0.f;
	float LengthCm = 0.f;
	float Cost = 0.f;

	bool IsValid() const { return Edges.Num() > 0; }

	/** The nodes it passes, in order (the first: where the first edge ends). */
	TArray<int32> Nodes(const UTaxiGraphData& Graph) const;

	/** All points of the route in order (cm), from the start position on. */
	TArray<FVector> Points(const UTaxiGraphData& Graph) const;
};

/** What a planned route is made into (step 3): a temporary taxi route, gone again with the aircraft that drives it. */
struct ATCAIRCRAFT_API FTaxiRouteSpec
{
	/** Tag of the new route: that of the fixed route it stands in for (the traffic reads the gate and the runway from it). */
	FGameplayTag Tag;

	/** Its size: at a stop the nose stays behind the holding position marking. */
	const UAircraftTypeData* Type = nullptr;

	/** Where the aircraft stands (main gear): the route starts exactly there, for example at the end of its pushback. */
	FVector From = FVector::ZeroVector;

	/** The way its nose points there: the route starts straight along it. Zero: any way. */
	FVector2D FromHeading = FVector2D::ZeroVector;

	/** A departure: the runway end it takes off from (for example 24). The route ends lined up on the centre line. */
	FName TakeoffEnd;

	/** A landing (SpawnLandingRoute): where landings touch down, from the threshold (cm); 0 = the ICAO aiming point. */
	float TouchdownFromEndCm = 0.f;

	/** Where it ends (the main gear on its stand); zero: where the plan ends. */
	FVector To = FVector::ZeroVector;

	/**
	 * The way the nose points at To (a stand): the last 35 m straight in along it, as a lead-in line ends (user 23-12-2026:
	 * 9 stands met their stand 5 to 17 degrees off, their node beside the stand's line or the gap in the paint bridged in a
	 * curve). Zero: as the network goes.
	 */
	FVector2D ToHeading = FVector2D::ZeroVector;

	/** After the network straight on to these (SpawnRoute): a parking place beside it, the main gear on the last one. */
	TArray<FVector> Then;
};

/** A way off a runway for a landing: an exit edge from its centre line, going the landing way. */
struct ATCAIRCRAFT_API FTaxiRunwayExit
{
	int32 Edge = INDEX_NONE;
	bool bReverse = false;

	/** From the threshold to where the aircraft turns off the centre line (cm). */
	float TurnOffCm = 0.f;

	/** From the threshold to where it is 90 m from the centre line, clear of the runway (cm). */
	float VacatedCm = 0.f;
};

/** A pushback the planner made: tail first out of the stand and onto the taxilane behind it. */
struct ATCAIRCRAFT_API FTaxiPushback
{
	/** The main gear's way, from the stand to where the tug lets go (world, cm). */
	TArray<FVector> Points;

	/** The way the nose points when the tug lets go: the way it taxis on. */
	FVector2D TaxiHeading = FVector2D::ZeroVector;
};

namespace ATCTaxiPlanner
{
	/**
	 * The pushbacks a tug can do from a stand (step C, 09-12-2026), as the stands were built (ATC.AddAllStands): straight
	 * back from Park (the parked main gear, X = the nose) to the taxilane line behind it, one turn of 6 to 20 m radius onto
	 * that line and along it until the aircraft stands straight on it. One with the nose each way along the line, where the
	 * line goes on that far; the main gear within 12 m of a taxi line and 20 m from the main gear of every other stand
	 * (OtherStands). Empty when there is no taxilane straight behind the stand: then the stand's own pushback stays.
	 * bOpenApron: a place on an open platform without a lead-in line (a hangar place, 22-12-2026): the way need not stay near a
	 * taxi line before it reaches the taxilane (the caller checks it against the parked aircraft).
	 */
	ATCAIRCRAFT_API TArray<FTaxiPushback> Pushbacks(const UTaxiGraphData& Graph, const FTransform& Park, float WheelbaseCm, const TArray<FVector>& OtherStands, bool bOpenApron = false);

	/** A pushback as a route (transient, Tag): from the stand to where the tug lets go, like the stands' own. */
	ATCAIRCRAFT_API ATaxiRoute* SpawnPushbackRoute(UWorld* World, const FTaxiPushback& Push, FGameplayTag Tag);

	/** The runway with this threshold (for example 24) and the way one takes off or lands from it; null when there is none. */
	ATCAIRCRAFT_API const FTaxiGraphRunway* FindRunwayEnd(const UTaxiGraphData& Graph, FName End, FVector2D* OutWay = nullptr);

	/**
	 * A departure from Location going Heading (the end of a pushback) onto the centre line of runway end TakeoffEnd, going
	 * the takeoff way: lined up nearest to LineupNear (zero: anywhere in the first 400 m from the threshold). Request gives
	 * the rest (own stand, wingspan, keep right). It starts on the network within 60 m straight ahead, at the first place
	 * from where there is a way. Not valid when there is none.
	 */
	ATCAIRCRAFT_API FTaxiPlan PlanDeparture(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, const FVector& Location, const FVector2D& Heading,
		FName TakeoffEnd, const FVector& LineupNear = FVector::ZeroVector);

	/**
	 * Ways from Location going Heading (the end of a pushback) to Place, a parking place beside the network (a hangar apron,
	 * UHangarTowSubsystem): over the network to the point of a taxiway or apron line nearest to Place (within MaxOffCm), then
	 * straight onto Place (FTaxiRouteSpec::Then): it parks with its nose pointing away from that line. One way for each
	 * direction it can come along that line, the cheapest first; OutJoin: where each leaves the network. Empty when there is none.
	 */
	ATCAIRCRAFT_API TArray<FTaxiPlan> PlansToPlace(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, const FVector& Location, const FVector2D& Heading,
		const FVector& Place, TArray<FVector>& OutJoin, float MaxOffCm = 20000.f);

	/**
	 * The plan as a new taxi route (transient, never saved), smooth like the fixed routes (no bend under 21 m, the
	 * lineup straight kept exactly on the centre line): 10 kt on the apron, a stop with clearance before every runway it
	 * enters (on the painted holding position, else 90 m from the centre line), the takeoff line for a departure. The
	 * taxi network learns it at the next request. Null when the plan is empty.
	 */
	ATCAIRCRAFT_API ATaxiRoute* SpawnRoute(UWorld* World, const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FTaxiRouteSpec& Spec);

	/**
	 * An arrival's way in over the network (step 4): the arrival route Fixed (one lane of it) exactly as it is up to 30 m
	 * past where it has left the runway (the same rollout, runway exit and claims), then the cheapest way over the network
	 * to its stand (the gate in its tag), then Fixed again from 20 m past where that way has joined it for good (the same
	 * lead-in and parking). A new temporary route with Fixed's tag. Null when there is no such way or it is Fixed's own;
	 * OutWhy: why, or what it is made of.
	 */
	ATCAIRCRAFT_API ATaxiRoute* SpawnArrivalRoute(UWorld* World, const UTaxiGraphData& Graph, const ATaxiRoute* Fixed, const UAircraftTypeData* Type, FString* OutWhy = nullptr);

	/** Where landings on runway end End touch down, from its threshold (cm): TouchdownFromEndCm, else the ICAO aiming point (400 m, 300 m under 2.4 km). */
	ATCAIRCRAFT_API float TouchdownFromEnd(const UTaxiGraphData& Graph, FName End, float TouchdownFromEndCm = 0.f);

	/**
	 * The exits of runway end End for a landing (step 7 part 2): exit edges that leave its centre line the landing way, in
	 * the order the runway is vacated. An exit edge is a curve of the network from the centre line to the painted exit line
	 * (where the paint stops at the runway edge), or a hop onto a painted lead-off line that starts on the centre line.
	 * MinDot: how far ahead the exit must point (0.5: at most 60 degrees off the landing way, the airliners; about 0: right-angle
	 * exits too, for a small aircraft that has slowed to a walk, general aviation on the Oostbaan 22-12-2026).
	 */
	ATCAIRCRAFT_API TArray<FTaxiRunwayExit> RunwayExits(const UTaxiGraphData& Graph, FName End, double MinDot = 0.5);

	/**
	 * A landing on End that leaves it by Exit and taxis to Request's goal (its stand; Request also gives the own stand and
	 * wingspan). Never back onto its runway, also not across it. Not valid when there is no such way.
	 */
	ATCAIRCRAFT_API FTaxiPlan PlanArrival(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, FName End, const FTaxiRunwayExit& Exit);

	/**
	 * A plan of PlanArrival as a landing route (transient, Spec.Tag): it starts on the centre line 350 m before the turn
	 * off (where the landing hands over to taxiing, at least 400 m past the touchdown), turns off along an arc of up to 500 m
	 * radius onto the painted exit line (as a rapid exit is driven; the network's own curve there is tight), then the way
	 * smoothed like a departure, onto Spec.To. 10 kt on the apron, a stop before every runway it crosses.
	 */
	ATCAIRCRAFT_API ATaxiRoute* SpawnLandingRoute(UWorld* World, const UTaxiGraphData& Graph, const FTaxiPlan& Plan, FName End, const FTaxiRouteSpec& Spec);

	/**
	 * The cheapest route (A*) over the network. A route goes on from an edge to the next only where their directions meet
	 * (within 35 degrees): the curves of the network are its turns, it never turns back or cuts a corner.
	 */
	ATCAIRCRAFT_API FTaxiPlan FindRoute(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request);

	/**
	 * Taxiways closed for planning by the instructor ("alternative taxi route", UOperatorSubsystem, 22-12-2026): a route planned
	 * from now on takes them only when there is no other way (25 times the cost, never a dead end). Routes planned before stay.
	 */
	ATCAIRCRAFT_API TSet<FName>& AvoidedTaxiways();

	/** Cost (cm) of driving a whole edge that way for this request; below zero: not allowed. OwnLeadIn: OwnLeadInEdges. */
	ATCAIRCRAFT_API float StepCost(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request, int32 Edge, bool bReverse, const TSet<int32>& OwnLeadIn);

	/** The lead-in edges of a stand: from its node over lead-in edges. */
	ATCAIRCRAFT_API TSet<int32> OwnLeadInEdges(const UTaxiGraphData& Graph, FName Stand);

	/**
	 * Phase 2 B9 (atc.TypeTurns): a line of points smoothed for this type (ATCTaxiShape::SmoothForType with its normal taxi
	 * turn and its steering limit); 21 m for all without a type or with atc.TypeTurns 0.
	 */
	ATCAIRCRAFT_API TArray<FVector> SmoothFor(const TArray<FVector>& Line, const UAircraftTypeData* Type, bool* bOutSmooth, float KeepEndCm = 0.f);

	/** Can this type follow the route: no bend (over 4 m) tighter than 95 % of the tightest its nose wheel steers? OutWhy: where not. */
	ATCAIRCRAFT_API bool CanTaxi(const ATaxiRoute* Route, const UAircraftTypeData* Type, FString* OutWhy);

	/** How the planned routes were smoothed since the start: on the type's normal turn, on its steering limit, not used (too tight). */
	struct FTurnCount
	{
		int32 Preferred = 0;
		int32 Least = 0;
		int32 Rejected = 0;
	};
	ATCAIRCRAFT_API FTurnCount& TurnCount();

	/**
	 * Only for finding out why a way cannot be planned (ATC.CheckAllGates, Phase 2): the goal may be reached facing any way,
	 * or edges may follow each other at any angle. Never set during the traffic; ATC.CheckAllGates resets both.
	 */
	struct FDiagnosis
	{
		bool bIgnoreGoalHeading = false;
		bool bIgnoreKinks = false;
	};
	ATCAIRCRAFT_API FDiagnosis& Diagnosis();

	/**
	 * Further goals for a stand whose node lies at the taxilane end of its lead-in line, behind the place where the turn from
	 * the taxilane joins that line (Phase 2 B7: Y74). The nodes of its own lead-in line between Goal and the parking place
	 * (at least 15 m behind where the main gear parks), nearer to it than Goal. Asked only when no way to Goal was found.
	 */
	ATCAIRCRAFT_API TArray<int32> LeadInGoals(const UTaxiGraphData& Graph, int32 Goal, const FTransform& Park);
}
