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

	/** Keep right on dual taxiways: a metre on the wrong one of a pair counts double. */
	bool bKeepRight = true;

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
};

namespace ATCTaxiPlanner
{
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

	/**
	 * The cheapest route (A*) over the network. A route goes on from an edge to the next only where their directions meet
	 * (within 35 degrees): the curves of the network are its turns, it never turns back or cuts a corner.
	 */
	ATCAIRCRAFT_API FTaxiPlan FindRoute(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request);

	/** Cost (cm) of driving a whole edge that way for this request; below zero: not allowed. OwnLeadIn: OwnLeadInEdges. */
	ATCAIRCRAFT_API float StepCost(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request, int32 Edge, bool bReverse, const TSet<int32>& OwnLeadIn);

	/** The lead-in edges of a stand: from its node over lead-in edges. */
	ATCAIRCRAFT_API TSet<int32> OwnLeadInEdges(const UTaxiGraphData& Graph, FName Stand);
}
