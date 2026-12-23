#include "TaxiPlanner.h"
#include "Algo/Reverse.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCUnits.h"
#include "TaxiRoute.h"
#include "TaxiRules.h"
#include "TaxiShape.h"
#include "TaxiControllerComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<float> CVarEmptyApronFactor(TEXT("atc.EmptyApronFactor"), 4.f,
	TEXT("A metre over a platform without stands (the de-icing pads south of 36C) costs the taxi planner this many metres. 1 = like any other line."));

static TAutoConsoleVariable<int32> CVarTypeTurns(TEXT("atc.TypeTurns"), 1,
	TEXT("Phase 2 B9: planned routes bend no tighter than the aircraft type taxies (its normal turn where there is room, never past its nose wheel "
		"steering limit); a route that still bends tighter than the type can follow is not used (the planner takes another). 0: 21 m for every type"));

namespace ATCTaxiPlanner
{
	FTurnCount& TurnCount()
	{
		static FTurnCount Count;
		return Count;
	}

	FDiagnosis& Diagnosis()
	{
		static FDiagnosis Flags;
		return Flags;
	}

	TArray<int32> LeadInGoals(const UTaxiGraphData& Graph, int32 Goal, const FTransform& Park)
	{
		TArray<int32> Result;
		if (!Graph.Nodes.IsValidIndex(Goal))
		{
			return Result;
		}
		const FVector2D Forward(Park.GetRotation().GetForwardVector());
		auto Behind = [&Graph, &Park, &Forward](int32 Node) { return -FVector2D::DotProduct(FVector2D(Graph.Nodes[Node].Location - Park.GetLocation()), Forward); };
		const double GoalBehind = Behind(Goal);
		TSet<int32> Seen = { Goal };
		TArray<int32> Open = { Goal };
		while (Open.Num() > 0 && Seen.Num() < 40)
		{
			const int32 Node = Open.Pop();
			for (const int32 Edge : Graph.Nodes[Node].Edges)
			{
				if (Graph.Edges[Edge].Kind != ETaxiEdgeKind::LeadIn)
				{
					continue;
				}
				const int32 Other = Graph.Edges[Edge].A == Node ? Graph.Edges[Edge].B : Graph.Edges[Edge].A;
				const double OtherBehind = Behind(Other);
				if (!Seen.Contains(Other) && OtherBehind > 1500.0 && OtherBehind < GoalBehind - 100.0 && (Graph.Nodes[Other].Stand.IsNone() || Graph.Nodes[Other].Stand == Graph.Nodes[Goal].Stand))
				{
					Seen.Add(Other);
					Open.Add(Other);
					Result.Add(Other);
				}
			}
		}
		return Result;
	}

	TArray<FVector> SmoothFor(const TArray<FVector>& Line, const UAircraftTypeData* Type, bool* bOutSmooth, float KeepEndCm)
	{
		if (!Type || CVarTypeTurns.GetValueOnGameThread() <= 0)
		{
			return ATCTaxiShape::SmoothBends(Line, 2100.f, bOutSmooth, KeepEndCm);
		}
		float Used = 0.f;
		TArray<FVector> Shape = ATCTaxiShape::SmoothForType(Line, Type->GetTaxiTurnRadiusCm(), Type->GetMinTurnRadiusCm(), bOutSmooth, KeepEndCm, &Used);
		(Used >= Type->GetTaxiTurnRadiusCm() - 1.f ? TurnCount().Preferred : TurnCount().Least)++;
		return Shape;
	}

	bool CanTaxi(const ATaxiRoute* Route, const UAircraftTypeData* Type, FString* OutWhy)
	{
		if (!Route || !Route->Spline || !Type || CVarTypeTurns.GetValueOnGameThread() <= 0)
		{
			return true;
		}
		// Over half a wheelbase on each side, as the steering itself is worked out (UAircraftMovementComponent: the main gear on
		// the line, the nose half a wheelbase ahead): a kink of the spline over 2 m is no bend the nose wheel has to follow.
		// (22-12-2026: over 2 m chords 5867 routes of a 60-minute run were refused for "bends" of 0 to 20 m, 67 landings
		// without a way and up to 95 s planning in one frame.) 5 % slack
		float At = 0.f;
		const float Chord = FMath::Max(0.5f * Type->WheelbaseM * 100.f, 200.f);
		const float Tightest = ATCTaxiShape::TightestBendCm(Route->Spline, 0.f, Route->Spline->GetSplineLength(), Chord, &At);
		const float Least = Type->GetMinTurnRadiusCm();
		if (Tightest >= 0.95f * Least)
		{
			return true;
		}
		++TurnCount().Rejected;
		const FVector Where = Route->Spline->GetLocationAtDistanceAlongSpline(At, ESplineCoordinateSpace::World);
		const FString Why = FString::Printf(TEXT("%s: a %.0f m bend at (%.0f %.0f) m, %.0f m along it; a %s steers no tighter than %.0f m (wheelbase %.1f m, %.0f deg)"),
			*Route->RouteTag.ToString(), Tightest / 100.f, Where.X / 100.f, Where.Y / 100.f, At / 100.f, *Type->ICAOType.ToString(), Least / 100.f, Type->WheelbaseM,
			Type->GetMaxNoseSteeringDeg());
		UE_LOG(LogATC, Display, TEXT("Taxi planner: route not used, %s"), *Why);
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	}
}

namespace ATCTaxiPlanner
{
	namespace
	{
		/** cos 35 degrees: the most two edges may differ in direction where one goes on into the other. */
		constexpr double MinTurnCos = 0.8191520442889918;
	}

	TSet<int32> OwnLeadInEdges(const UTaxiGraphData& Graph, FName Stand)
	{
		TSet<int32> Result;
		const int32 First = Stand.IsNone() ? INDEX_NONE : Graph.FindStand(Stand);
		if (First == INDEX_NONE)
		{
			return Result;
		}
		TArray<int32> Todo = { First };
		TSet<int32> Seen = { First };
		while (Todo.Num() > 0)
		{
			const int32 Here = Todo.Pop();
			for (const int32 Edge : Graph.Nodes[Here].Edges)
			{
				if (Graph.Edges[Edge].Kind != ETaxiEdgeKind::LeadIn)
				{
					continue;
				}
				Result.Add(Edge);
				const int32 Other = Graph.OtherEnd(Edge, Here);
				if (!Seen.Contains(Other))
				{
					Seen.Add(Other);
					Todo.Add(Other);
				}
			}
		}
		return Result;
	}

	/** Whether this node joins the centre line of that runway (where a painted line meets it). */
	bool JoinsRunway(const UTaxiGraphData& Graph, int32 Node, FName Runway)
	{
		for (const int32 Each : Graph.Nodes[Node].Edges)
		{
			const FTaxiGraphEdge& Edge = Graph.Edges[Each];
			if (Edge.Kind == ETaxiEdgeKind::Exit && Edge.Shape == ETaxiEdgeShape::Join && Edge.Runway == Runway)
			{
				return true;
			}
		}
		return false;
	}

	/** The taxiway between Z and the de-icing pads south of 36C. */
	const FName DeIcingLink(TEXT("W"));

	TSet<FName>& AvoidedTaxiways()
	{
		static TSet<FName> Avoided;
		return Avoided;
	}

	float StepCost(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request, int32 EdgeIndex, bool bReverse, const TSet<int32>& OwnLeadIn)
	{
		const FTaxiGraphEdge& Edge = Graph.Edges[EdgeIndex];
		// Runways: only the own one (its centreline and its exits); straight across another is a crossing
		if ((Edge.Kind == ETaxiEdgeKind::Runway || Edge.Kind == ETaxiEdgeKind::Exit) && (Request.Runway.IsNone() || Edge.Runway != Request.Runway))
		{
			return -1.f;
		}
		float Factor = 1.f, Extra = 0.f;
		switch (Edge.Shape)
		{
		case ETaxiEdgeShape::Osm:
			Factor = 2.f;   // an OSM taxiway where the map has no paint
			break;
		case ETaxiEdgeShape::Turn:
			Extra = 500.f;   // a turn without paint: a little more than following a painted curve
			break;
		case ETaxiEdgeShape::Gap:
			Extra = 200.f;
			break;
		case ETaxiEdgeShape::Join:
			return 50.f;   // a hop between two lines that touch
		default:
			break;
		}
		// Taxiing along its own runway to the threshold (a backtrack) only where no taxiway goes there: 4 times (22-12-2026:
		// the GA departures for 04 backtracked 1 km over the Oostbaan from G3 instead of taking G to G5, and a VFR landing
		// went around behind them)
		if (Edge.Kind == ETaxiEdgeKind::Runway && !Request.Runway.IsNone() && !Request.bLeaveRunway)
		{
			Factor *= 4.f;
		}
		// A curve the network made up onto the runway (no paint): dearer, so the painted line wins where there is one
		// (09-12-2026: at 24 the departures cut straight over the platform onto the centre line, next to the paint)
		if (Edge.Shape == ETaxiEdgeShape::Connector)
		{
			Factor *= Request.ConnectorFactor;
		}
		// Onto another runway: a crossing, also where the network calls the stretch taxiway (exit lines of 27, the gaps
		// between them along it: 08-12-2026 the 36L departures went diagonally across 27 there, without the crossing's cost).
		// Not a painted line that ends on the centre line of its own runway: that is the line to line up on (S7E at 24)
		const FName OnRunway = Graph.RunwayUnder(EdgeIndex);
		const bool bLineUp = Edge.Kind == ETaxiEdgeKind::Crossing && !Request.Runway.IsNone() && OnRunway == Request.Runway
			&& JoinsRunway(Graph, Graph.ToNode(EdgeIndex, bReverse), Request.Runway);
		if ((Edge.Kind == ETaxiEdgeKind::Crossing && !bLineUp) || (!OnRunway.IsNone() && OnRunway != Request.Runway))
		{
			Factor *= 1.5f;
			Extra += Request.CrossingCostCm + (!Request.LandingRunway.IsNone() && OnRunway == Request.LandingRunway ? Request.LandingCrossingCostCm : 0.f);
		}
		// Parking places: another stand's lead-in line only when there is no other way (100 times, like the route builder)
		if (Edge.Kind == ETaxiEdgeKind::LeadIn && !OwnLeadIn.Contains(EdgeIndex))
		{
			Factor *= 100.f;
		}
		// A platform without stands (the de-icing pads south of 36C): round it over the taxiway (09-12-2026: the landings
		// taxied diagonally over the pads instead of along the outer taxiway)
		if (Graph.OnEmptyApron(EdgeIndex))
		{
			Factor *= FMath::Max(1.f, CVarEmptyApronFactor.GetValueOnAnyThread());
		}
		// W south of 36C is the way to and from the de-icing pads; through traffic follows Z round the outer bend (user
		// 16-12-2026, with a photo: "this line behind runway 36C like this"; the 18R landings cut through over W)
		else if (Edge.Taxiway == DeIcingLink && Graph.NearEmptyApron(EdgeIndex))
		{
			Factor *= 3.f;
		}
		// Closed for planning by the instructor: only when there is no other way
		if (AvoidedTaxiways().Num() > 0 && AvoidedTaxiways().Contains(Edge.Taxiway))
		{
			Factor *= 25.f;
		}
		// Keep right: on the wrong one of a pair of taxiways a metre counts double. Against the one-way of A and B (the
		// chart's standard routing; 11-12-2026 the A-apron departures drove up to 270 m against A to reach B): 20 times
		if (Request.bKeepRight && Edge.IsAgainst(bReverse))
		{
			Factor *= Edge.IsOneWay() ? 20.f : 2.f;
		}
		// Into the apron of its stand by the way the chart gives (note 7: H3 by A19E, not by A17 or A19C)
		if (ATCTaxiRules::IsOtherWayIn(Edge.Taxiway, Request.WayIn))
		{
			Factor *= 20.f;
		}
		// Too narrow for its wings
		const float MaxSpan = UTaxiGraphData::MaxWingspanM(Edge.WidthM);
		if (Request.WingspanM > 0.f && MaxSpan > 0.f && Request.WingspanM > MaxSpan)
		{
			Factor *= 10.f;
		}
		if (Request.EdgeCost && Request.EdgeCost->IsValidIndex(EdgeIndex))
		{
			Factor *= (*Request.EdgeCost)[EdgeIndex];
		}
		return Edge.LengthCm * Factor + Extra;
	}

	FTaxiPlan FindRoute(const UTaxiGraphData& Graph, const FTaxiPlanRequest& Request)
	{
		FTaxiPlan Plan;
		if (!Request.Start.IsValid() || !Graph.Edges.IsValidIndex(Request.Start.Edge) || Request.GoalNodes.Num() == 0)
		{
			return Plan;
		}
		const TSet<int32> OwnLeadIn = OwnLeadInEdges(Graph, Request.OwnStand);
		const TSet<int32> Goals(Request.GoalNodes);
		const FVector2D GoalHeading = Request.GoalHeading.GetSafeNormal();
		// Heuristic: straight to the nearest goal (slightly less, a hop between lines costs less than its length)
		auto Heuristic = [&](int32 Node)
		{
			double Best = TNumericLimits<double>::Max();
			for (const int32 Goal : Request.GoalNodes)
			{
				Best = FMath::Min(Best, FVector::Dist2D(Graph.Nodes[Node].Location, Graph.Nodes[Goal].Location));
			}
			return float(Best * 0.9);
		};

		// State: an edge driven one way (index * 2 + reverse), its cost up to the end of that edge
		struct FOpen
		{
			float Estimate;
			int32 State;
			bool operator<(const FOpen& Other) const { return Estimate < Other.Estimate; }
		};
		const int32 NumStates = Graph.Edges.Num() * 2;
		TArray<float> Cost;
		Cost.Init(TNumericLimits<float>::Max(), NumStates);
		TArray<int32> From;
		From.Init(INDEX_NONE, NumStates);
		TArray<FOpen> Open;

		const int32 StartState = Request.Start.Edge * 2 + (Request.Start.bReverse ? 1 : 0);
		{
			const float Whole = StepCost(Graph, Request, Request.Start.Edge, Request.Start.bReverse, OwnLeadIn);
			const float Length = Graph.Edges[Request.Start.Edge].LengthCm;
			const float Share = Length > 0.f ? FMath::Clamp((Length - Request.Start.DistanceCm) / Length, 0.f, 1.f) : 0.f;
			Cost[StartState] = FMath::Max(Whole, 0.f) * Share;   // the edge it is on may always be driven to its end
			Open.HeapPush({ Cost[StartState] + Heuristic(Graph.ToNode(Request.Start.Edge, Request.Start.bReverse)), StartState });
		}
		int32 Found = INDEX_NONE;
		while (Open.Num() > 0)
		{
			FOpen Current;
			Open.HeapPop(Current);
			const int32 Edge = Current.State / 2;
			const bool bReverse = (Current.State & 1) != 0;
			const int32 Here = Graph.ToNode(Edge, bReverse);
			if (Current.Estimate > Cost[Current.State] + Heuristic(Here) + 1.f)
			{
				continue;   // an older, dearer entry
			}
			const FVector2D Arrive = Graph.EndTangent(Edge, bReverse);
			if (Goals.Contains(Here) && (Request.GoalEdge == INDEX_NONE || Edge == Request.GoalEdge)
				&& (GoalHeading.IsZero() || Arrive.IsZero() || Diagnosis().bIgnoreGoalHeading || FVector2D::DotProduct(Arrive, GoalHeading) >= MinTurnCos))
			{
				Found = Current.State;
				break;
			}
			for (const int32 Next : Graph.Nodes[Here].Edges)
			{
				for (const bool bNextReverse : { false, true })
				{
					if (Graph.FromNode(Next, bNextReverse) != Here)
					{
						continue;
					}
					if (Request.bLeaveRunway && (Graph.Edges[Next].Kind == ETaxiEdgeKind::Runway || Graph.Edges[Next].Kind == ETaxiEdgeKind::Exit))
					{
						continue;
					}
					const FVector2D Leave = Graph.StartTangent(Next, bNextReverse);
					if (!Arrive.IsZero() && !Leave.IsZero() && FVector2D::DotProduct(Arrive, Leave) < MinTurnCos && !Diagnosis().bIgnoreKinks)
					{
						continue;   // a kink or turning back
					}
					const float Step = StepCost(Graph, Request, Next, bNextReverse, OwnLeadIn);
					if (Step < 0.f)
					{
						continue;
					}
					const int32 State = Next * 2 + (bNextReverse ? 1 : 0);
					const float NewCost = Cost[Current.State] + Step;
					if (NewCost < Cost[State])
					{
						Cost[State] = NewCost;
						From[State] = Current.State;
						Open.HeapPush({ NewCost + Heuristic(Graph.ToNode(Next, bNextReverse)), State });
					}
				}
			}
		}
		if (Found == INDEX_NONE)
		{
			return Plan;
		}
		TArray<int32> States;
		for (int32 State = Found; State != INDEX_NONE; State = From[State])
		{
			States.Add(State);
			if (State == StartState)
			{
				break;
			}
		}
		Algo::Reverse(States);
		Plan.StartCm = Request.Start.DistanceCm;
		Plan.Cost = Cost[Found];
		for (const int32 State : States)
		{
			Plan.Edges.Add(State / 2);
			Plan.Reverse.Add((State & 1) != 0);
			Plan.LengthCm += Graph.Edges[State / 2].LengthCm;
		}
		Plan.LengthCm -= Plan.StartCm;
		return Plan;
	}
}

TArray<int32> FTaxiPlan::Nodes(const UTaxiGraphData& Graph) const
{
	TArray<int32> Result;
	for (int32 Index = 0; Index < Edges.Num(); ++Index)
	{
		Result.Add(Graph.ToNode(Edges[Index], Reverse[Index]));
	}
	return Result;
}

TArray<FVector> FTaxiPlan::Points(const UTaxiGraphData& Graph) const
{
	TArray<FVector> Result;
	for (int32 Index = 0; Index < Edges.Num(); ++Index)
	{
		const TArray<FVector>& Points = Graph.Edges[Edges[Index]].Points;
		const int32 Num = Points.Num();
		float Along = 0.f;
		for (int32 Step = 0; Step < Num; ++Step)
		{
			const FVector& Point = Reverse[Index] ? Points[Num - 1 - Step] : Points[Step];
			if (Step > 0)
			{
				Along += FVector::Dist(Point, Reverse[Index] ? Points[Num - Step] : Points[Step - 1]);
			}
			if (Index == 0 && Along < StartCm)
			{
				continue;
			}
			if (Index == 0 && Result.Num() == 0 && StartCm > 0.f)
			{
				Result.Add(Graph.PointAlong(Edges[0], Reverse[0], StartCm));
			}
			// It ends partway along its last edge (EndCm): there, not at the edge's end
			if (Index == Edges.Num() - 1 && EndCm > 0.f && Along >= EndCm)
			{
				const FVector End = Graph.PointAlong(Edges[Index], Reverse[Index], EndCm);
				if (Result.Num() == 0 || !Result.Last().Equals(End, 1.f))
				{
					Result.Add(End);
				}
				break;
			}
			if (Result.Num() == 0 || !Result.Last().Equals(Point, 1.f))
			{
				Result.Add(Point);
			}
		}
	}
	return Result;
}

namespace ATCTaxiPlanner
{
	/**
	 * A stop with clearance before every runway the route enters between FromCm and ToCm (Nodes: those of its plan, for the
	 * painted holding positions). TakeoffEnd: the runway it lines up on at its end, whose stop is its holding point.
	 */
	void AddRunwayStops(ATaxiRoute* Route, const UTaxiGraphData& Graph, const TArray<int32>& Nodes, const UAircraftTypeData* Type, FName TakeoffEnd, float FromCm, float ToCm);

	/**
	 * The end of a way onto a stand: To, where the main gear parks. The node of a stand made from the map's data (ATC.AddAllStands)
	 * lies at the nose, a wheelbase ahead of To: where the way passes To (within 8 m, in its last 80 m) it ends there, not on
	 * to the node and back. The network's line can lie a metre or two beside To: the way moves over to it over its last 40 m
	 * (a step sideways at the very end is a kink).
	 */
	void EndAt(TArray<FVector>& Points, const FVector& To)
	{
		double Back = 0.0;
		for (int32 Index = Points.Num() - 1; Index >= 1 && Back < 8000.0; --Index)
		{
			const FVector2D Closest = FMath::ClosestPointOnSegment2D(FVector2D(To), FVector2D(Points[Index - 1]), FVector2D(Points[Index]));
			if (FVector2D::Distance(Closest, FVector2D(To)) < 800.0 && FVector2D::Distance(Closest, FVector2D(Points[Index])) > 100.0)
			{
				const FVector2D Offset = FVector2D(To) - Closest;
				Points.SetNum(Index);
				double Along = FVector2D::Distance(Closest, FVector2D(Points.Last()));
				for (int32 Shift = Points.Num() - 1; Shift >= 0 && Along < 4000.0; --Shift)
				{
					const double Weight = 1.0 - Along / 4000.0;
					if (Shift > 0)
					{
						Along += FVector::Dist2D(Points[Shift - 1], Points[Shift]);
					}
					Points[Shift] += FVector(Offset * Weight, 0.0);
				}
				break;
			}
			Back += FVector::Dist2D(Points[Index - 1], Points[Index]);
		}
		if (Points.Num() == 0 || FVector::Dist2D(To, Points.Last()) > 100.0)
		{
			Points.Add(To);
		}
	}

	/** The point Back cm before the end of a polyline (its first point when it is shorter), and the way it goes there. */
	FVector PointBack(const TArray<FVector>& Points, double Back, FVector2D* OutWay = nullptr)
	{
		for (int32 Index = Points.Num() - 1; Index >= 1; --Index)
		{
			const double Piece = FVector::Dist2D(Points[Index - 1], Points[Index]);
			if (Piece >= Back || Index == 1)
			{
				if (OutWay)
				{
					*OutWay = FVector2D(Points[Index] - Points[Index - 1]).GetSafeNormal();
				}
				return FMath::Lerp(Points[Index], Points[Index - 1], Piece > 0.0 ? FMath::Min(Back / Piece, 1.0) : 0.0);
			}
			Back -= Piece;
		}
		return Points.Num() > 0 ? Points[0] : FVector::ZeroVector;
	}

	/**
	 * Onto To straight along Heading (FTaxiRouteSpec::ToHeading), as a painted lead-in line: back along the route the first
	 * point from where the way it goes meets the stand's line 30 to 150 m before To (ahead of it, 10 to 120 degrees off the
	 * stand's way), then that corner and To; RoundCorners makes the corner the lead-in's curve. Unchanged when the way 5 and
	 * 15 m before the end is within 2 degrees of Heading already, or when no such point is in its last 200 m.
	 */
	void StraightIn(TArray<FVector>& Points, const FVector& To, const FVector2D& Heading)
	{
		const FVector2D Way = Heading.GetSafeNormal();
		if (Way.IsZero() || Points.Num() < 3 || FVector::Dist2D(Points.Last(), To) > 100.0)
		{
			return;
		}
		bool bStraight = true;
		for (const double Back : { 500.0, 1500.0 })
		{
			FVector2D There;
			PointBack(Points, Back, &There);
			bStraight &= FVector2D::DotProduct(There, Way) > FMath::Cos(FMath::DegreesToRadians(2.f));
		}
		if (bStraight)
		{
			return;
		}
		double Back = 0.0;
		for (int32 Index = Points.Num() - 2; Index >= 1 && Back < 20000.0; --Index)
		{
			Back += FVector::Dist2D(Points[Index], Points[Index + 1]);
			const FVector2D Here(Points[Index]);
			const FVector2D Going = FVector2D(Points[Index] - Points[Index - 1]).GetSafeNormal();
			const double Cross = FVector2D::CrossProduct(Going, Way);
			if (Going.IsZero() || FMath::Abs(Cross) < 0.17 || FVector2D::DotProduct(Going, Way) < -0.5)
			{
				continue;
			}
			// Here + Going u = To - Way s
			const FVector2D Rel = FVector2D(To) - Here;
			const double U = FVector2D::CrossProduct(Rel, Way) / Cross;
			const double S = FVector2D::CrossProduct(Going, Rel) / Cross;
			if (U >= -1.0 && S >= 3000.0 && S <= 15000.0)
			{
				const double Z = Points[Index].Z;
				Points.SetNum(Index + 1);
				Points.Add(FVector(FVector2D(To) - Way * S, Z));
				Points.Add(To);
				return;
			}
		}
	}

	const FTaxiGraphRunway* FindRunwayEnd(const UTaxiGraphData& Graph, FName End, FVector2D* OutWay)
	{
		const FTaxiGraphRunway* Runway = Graph.Runways.FindByPredicate([End](const FTaxiGraphRunway& Each) { return Each.EndA == End || Each.EndB == End; });
		if (Runway && OutWay)
		{
			*OutWay = FVector2D(Runway->EndA == End ? Runway->B - Runway->A : Runway->A - Runway->B).GetSafeNormal();
		}
		return Runway;
	}

	FTaxiPlan PlanDeparture(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, const FVector& Location, const FVector2D& Heading, FName TakeoffEnd,
		const FVector& LineupNear)
	{
		FVector2D Way;
		const FTaxiGraphRunway* Runway = FindRunwayEnd(Graph, TakeoffEnd, &Way);
		if (!Runway)
		{
			return FTaxiPlan();
		}
		Request.Runway = Runway->Ref;
		Request.GoalHeading = Way;
		Request.ConnectorFactor = 5.f;
		Request.GoalNodes.Reset();
		// Lined up: the runway node nearest to LineupNear (within 200 m), or any in the first 400 m from the threshold
		const FVector Threshold = Runway->EndA == TakeoffEnd ? Runway->A : Runway->B;
		double Nearest = 20000.0;
		for (int32 Node = 0; Node < Graph.Nodes.Num(); ++Node)
		{
			const FTaxiGraphNode& Each = Graph.Nodes[Node];
			if (!Each.bOnRunway || Each.Runway != Runway->Ref)
			{
				continue;
			}
			if (!LineupNear.IsZero())
			{
				const double Distance = FVector::Dist2D(Each.Location, LineupNear);
				if (Distance < Nearest)
				{
					Nearest = Distance;
					Request.GoalNodes = { Node };
				}
			}
			else if (FVector2D::DotProduct(FVector2D(Each.Location - Threshold), Way) < 40000.0)
			{
				Request.GoalNodes.Add(Node);
			}
		}
		if (Request.GoalNodes.IsEmpty())
		{
			return FTaxiPlan();
		}
		// From the first place straight ahead with a way (where a pushback ends, a short stub can lead nowhere that way)
		const FVector2D Ahead = Heading.GetSafeNormal();
		for (float Metres = 0.f; Metres <= 60.f; Metres += 5.f)
		{
			Request.Start = Graph.Locate(Location + FVector(Ahead, 0.0) * Metres * 100.f, Ahead, 400.f);
			if (Request.Start.IsValid())
			{
				FTaxiPlan Plan = FindRoute(Graph, Request);
				if (Plan.IsValid())
				{
					return Plan;
				}
			}
		}
		return FTaxiPlan();
	}

	TArray<FTaxiPlan> PlansToPlace(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, const FVector& Location, const FVector2D& Heading,
		const FVector& Place, TArray<FVector>& OutJoin, float MaxOffCm)
	{
		TArray<FTaxiPlan> Plans;
		TArray<FVector> Joins;
		OutJoin.Reset();
		// Where it leaves the network: the nearest point of a taxiway or apron line (not a runway, an exit, the lead-in of a
		// stand or a hop between two lines)
		int32 JoinEdge = INDEX_NONE;
		float JoinAlong = 0.f;
		double Nearest = MaxOffCm;
		const FVector2D Here(Place);
		for (int32 EdgeIndex = 0; EdgeIndex < Graph.Edges.Num(); ++EdgeIndex)
		{
			const FTaxiGraphEdge& Edge = Graph.Edges[EdgeIndex];
			if ((Edge.Kind != ETaxiEdgeKind::Taxiway && Edge.Kind != ETaxiEdgeKind::Apron) || Edge.Shape == ETaxiEdgeShape::Join)
			{
				continue;
			}
			double Along = 0.0;
			for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
			{
				const FVector2D P0(Edge.Points[Index - 1]), P1(Edge.Points[Index]);
				const double Flat = FVector2D::Distance(P0, P1);
				const double Length = FVector::Dist(Edge.Points[Index - 1], Edge.Points[Index]);
				if (Flat >= 1.0)
				{
					const FVector2D Direction = (P1 - P0) / Flat;
					const double T = FMath::Clamp(FVector2D::DotProduct(Here - P0, Direction), 0.0, Flat);
					const double Distance = FVector2D::Distance(Here, P0 + Direction * T);
					if (Distance < Nearest)
					{
						Nearest = Distance;
						JoinEdge = EdgeIndex;
						JoinAlong = float(Along + T * Length / Flat);
					}
				}
				Along += Length;
			}
		}
		if (JoinEdge == INDEX_NONE)
		{
			return Plans;
		}
		// Along that line either way, up to the join point (the rest of the line is not driven)
		const FTaxiGraphEdge& Join = Graph.Edges[JoinEdge];
		const FVector2D Ahead = Heading.GetSafeNormal();
		for (const bool bReverse : { false, true })
		{
			const float EndCm = bReverse ? Join.LengthCm - JoinAlong : JoinAlong;
			if (EndCm < 100.f || (Join.IsOneWay() && Join.IsAgainst(bReverse)))
			{
				continue;
			}
			FTaxiPlanRequest Each = Request;
			Each.GoalNodes = { Graph.ToNode(JoinEdge, bReverse) };
			Each.GoalEdge = JoinEdge;
			Each.GoalHeading = FVector2D::ZeroVector;
			// From the first place straight ahead with a way, as a departure (PlanDeparture)
			for (float Metres = 0.f; Metres <= 60.f; Metres += 5.f)
			{
				Each.Start = Graph.Locate(Location + FVector(Ahead, 0.0) * Metres * 100.f, Ahead, 400.f);
				if (!Each.Start.IsValid())
				{
					continue;
				}
				FTaxiPlan Plan = FindRoute(Graph, Each);
				if (!Plan.IsValid())
				{
					continue;
				}
				if (Plan.Edges.Num() == 1 && Plan.StartCm >= EndCm - 100.f)
				{
					break;   // on that line already, past the join point: not this way
				}
				const float Beyond = Join.LengthCm - EndCm;
				Plan.EndCm = EndCm;
				Plan.LengthCm -= Beyond;
				Plan.Cost -= Beyond;
				Plans.Add(Plan);
				Joins.Add(Graph.PointAlong(JoinEdge, bReverse, EndCm));
				break;
			}
		}
		if (Plans.Num() == 2 && Plans[1].Cost < Plans[0].Cost)
		{
			Plans.Swap(0, 1);
			Joins.Swap(0, 1);
		}
		OutJoin = MoveTemp(Joins);
		return Plans;
	}

	ATaxiRoute* SpawnRoute(UWorld* World, const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FTaxiRouteSpec& Spec)
	{
		if (!World || !Plan.IsValid())
		{
			return nullptr;
		}
		// From where the aircraft stands onto the network and along it. Where its nose points (the end of a pushback): its
		// first point of the network at least 15 m ahead (the network's line can lie a few metres beside it: a point right
		// next to it turned the route 25-50 degrees in its first metre). Only at the start: later the way may turn back
		// (08-12-2026: every point behind the nose was left out, and the route cut straight across runway 27)
		const FVector2D Nose = Spec.FromHeading.GetSafeNormal();
		TArray<FVector> Points = { Spec.From };
		for (const FVector& Point : Plan.Points(Graph))
		{
			if (!Nose.IsZero() && Points.Num() == 1 && FVector2D::DotProduct(FVector2D(Point - Spec.From), Nose) < 1500.0)
			{
				continue;
			}
			if (FVector::Dist2D(Point, Points.Last()) > 100.f)
			{
				Points.Add(Point);
			}
		}
		// Off the network onto a parking place beside it (a hangar apron): straight on from where it leaves the line
		for (const FVector& Point : Spec.Then)
		{
			if (FVector::Dist2D(Point, Points.Last()) > 100.f)
			{
				Points.Add(Point);
			}
		}
		// The same smoothing as the fixed routes (ATC.SetupEHAM): no bend tighter than an airliner taxies (21 m), zigzags
		// over gaps in the paint one smooth line. Along the nose it first goes 5 m straight on, a point every metre (put in
		// after the simplifying, which would take a single point out again and leave one long line at an angle to the
		// nose): the turn onto the network's line is a bend like every other one. A departure ends with a straight on the
		// runway centre line that is kept exactly there: 60 m after 40 m to finish the turn in, else more room for the turn
		auto Shaped = [&Spec, Nose](const TArray<FVector>& Line)
		{
			TArray<FVector> Result = ATCTaxiShape::RoundCorners(ATCTaxiShape::Simplify(Line, 80.f), 3500.f);
			if (!Nose.IsZero())
			{
				while (Result.Num() > 1 && FVector2D::DotProduct(FVector2D(Result[0] - Spec.From), Nose) < 600.0)
				{
					Result.RemoveAt(0);
				}
				for (int32 Metre = 5; Metre >= 0; --Metre)
				{
					Result.Insert(Spec.From + FVector(Nose, 0.0) * (Metre * 100.0), 0);
				}
			}
			return Result;
		};
		FVector2D Way = FVector2D::ZeroVector;
		const FTaxiGraphRunway* Runway = Spec.TakeoffEnd.IsNone() ? nullptr : FindRunwayEnd(Graph, Spec.TakeoffEnd, &Way);
		const FVector Lineup = Graph.Nodes[Graph.ToNode(Plan.Edges.Last(), Plan.Reverse.Last())].Location;
		TArray<FVector> Shape;
		bool bSmooth = false;
		if (Runway)
		{
			for (const TPair<double, double>& Straight : { TPair<double, double>(10000.0, 6000.0), TPair<double, double>(16000.0, 8000.0), TPair<double, double>(25000.0, 10000.0) })
			{
				TArray<FVector> Line = Points;
				Line.Add(Lineup + FVector(Way, 0.0) * Straight.Key);
				bSmooth = true;
				Shape = SmoothFor(Shaped(Line), Spec.Type, &bSmooth, Straight.Value);
				if (bSmooth)
				{
					break;
				}
			}
		}
		else
		{
			Shape = SmoothFor(Shaped(Points), Spec.Type, &bSmooth);
		}
		if (Shape.Num() < 2)
		{
			return nullptr;
		}

		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.bDeferConstruction = true;
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(ATaxiRoute::StaticClass(), FTransform::Identity, Params);
		if (!Route)
		{
			return nullptr;
		}
		Route->RouteTag = Spec.Tag;
		Route->bTemporary = true;
		Route->bShowCenterline = false;   // the map has its own paint
		Route->bDrawDebug = false;
		ATCTaxiShape::SetSplinePoints(Route->Spline, Shape);
		USplineComponent* Spline = Route->Spline;
		if (!Nose.IsZero())
		{
			// It rolls off exactly the way its nose points
			const FVector Tangent = FVector(Nose, 0.0) * Spline->GetLeaveTangentAtSplinePoint(0, ESplineCoordinateSpace::World).Size();
			Spline->SetTangentsAtSplinePoint(0, Tangent, Tangent, ESplineCoordinateSpace::World);
		}
		const float Length = Spline->GetSplineLength();

		// 10 kt on the apron: up to where it leaves the lines of the stands and the aprons
		int32 Apron = 0;
		while (Apron < Plan.Edges.Num() && (Graph.Edges[Plan.Edges[Apron]].Kind == ETaxiEdgeKind::Apron || Graph.Edges[Plan.Edges[Apron]].Kind == ETaxiEdgeKind::LeadIn))
		{
			++Apron;
		}
		FSpeedZone ApronZone;
		ApronZone.StartDistance = 0.f;
		ApronZone.EndDistance = Apron < Plan.Edges.Num()
			? UAircraftMovementComponent::GetDistanceClosestTo(Spline, Graph.Nodes[Graph.FromNode(Plan.Edges[Apron], Plan.Reverse[Apron])].Location) : Length;
		ApronZone.MaxSpeedKt = 10.f;
		Route->SpeedZones = { ApronZone };

		// A stop with clearance before every runway it enters
		AddRunwayStops(Route, Graph, Plan.Nodes(Graph), Spec.Type, Spec.TakeoffEnd, 0.f, Length);

		// The takeoff roll and the climb-out stay on the centre line
		if (Runway)
		{
			Route->TakeoffLinePoint = Lineup;
			Route->TakeoffDirection = FVector(Way, 0.0);
		}
		Route->FinishSpawning(FTransform::Identity);
		if (!bSmooth)
		{
			UE_LOG(LogATC, Warning, TEXT("Planned route %s: a bend stays tighter than 21 m"), *Spec.Tag.ToString());
		}
		// A bend its nose wheel cannot follow: not this route (the caller tries another way)
		if (!CanTaxi(Route, Spec.Type, nullptr))
		{
			Route->Destroy();
			return nullptr;
		}
		ATCTaxiRules::Note(Graph, Plan, Spec.Tag.ToString(), Spec.Type ? Spec.Type->WingspanM : 0.f, false);
		return Route;
	}

	void AddRunwayStops(ATaxiRoute* Route, const UTaxiGraphData& Graph, const TArray<int32>& Nodes, const UAircraftTypeData* Type, FName TakeoffEnd, float FromCm, float ToCm)
	{
		USplineComponent* Spline = Route->Spline;
		const float Length = Spline->GetSplineLength();
		auto At = [Spline](float Distance) { return Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World); };
		const FTaxiGraphRunway* Runway = TakeoffEnd.IsNone() ? nullptr : FindRunwayEnd(Graph, TakeoffEnd);

		// On the last painted holding position before it (the holding points of the network), else where it is 90 m from the
		// centre line. The main gear stops the nose's length before it
		const float NoseOffsetCm = Type ? (Type->WheelbaseM + 0.12f * Type->LengthM + 3.f) * ATCUnits::MetersToCm : 2500.f;
		TArray<float> Bars;
		for (const int32 Node : Nodes)
		{
			if (Graph.Nodes[Node].bHoldingPoint)
			{
				const float Distance = UAircraftMovementComponent::GetDistanceClosestTo(Spline, Graph.Nodes[Node].Location);
				if (FVector::Dist2D(At(Distance), Graph.Nodes[Node].Location) < 500.f)
				{
					Bars.Add(Distance);
				}
			}
		}
		struct FEntry
		{
			float Distance;
			const FTaxiGraphRunway* Runway;
		};
		TArray<FEntry> Entries;
		auto Locate = [](const FTaxiGraphRunway& Each, const FVector& Point, double& OutAlong)
		{
			const FVector2D Direction = FVector2D(Each.B - Each.A).GetSafeNormal();
			const FVector2D Offset(Point - Each.A);
			OutAlong = FVector2D::DotProduct(Offset, Direction);
			return FMath::Abs(FVector2D::CrossProduct(Offset, Direction));
		};
		// The route a metre at a time, once for all runways
		TArray<TPair<float, FVector>> Samples;
		for (float Distance = FromCm; Distance <= ToCm; Distance += 100.f)
		{
			Samples.Add({ Distance, At(Distance) });
		}
		for (const FTaxiGraphRunway& Each : Graph.Runways)
		{
			const double RunwayLength = FVector::Dist2D(Each.A, Each.B);
			auto Inside = [&](const FVector& Point)
			{
				double Along;
				const double Side = Locate(Each, Point, Along);
				return Along > 0.0 && Along < RunwayLength && Side < Each.HalfWidthCm + 1000.0;
			};
			// Already on a runway where it starts (an arrival on the one it landed on): that is no entry
			bool bWasInside = FromCm > 0.f && Inside(At(FromCm));
			for (const TPair<float, FVector>& Sample : Samples)
			{
				const bool bInside = Inside(Sample.Value);
				if (bInside && !bWasInside)
				{
					Entries.Add({ Sample.Key, &Each });
				}
				bWasInside = bInside;
			}
		}
		Entries.Sort([](const FEntry& A, const FEntry& B) { return A.Distance < B.Distance; });
		for (const FEntry& Entry : Entries)
		{
			float StopLine = -1.f;
			for (const float Bar : Bars)
			{
				if (Bar < Entry.Distance && Bar > Entry.Distance - 25000.f)
				{
					StopLine = FMath::Max(StopLine, Bar);
				}
			}
			for (float Distance = Entry.Distance; StopLine < 0.f && Distance > 0.f; Distance -= 100.f)
			{
				double Along;
				if (Locate(*Entry.Runway, At(Distance), Along) >= 9000.0)
				{
					StopLine = Distance;
				}
			}
			const bool bDeparture = Runway && Entry.Runway == Runway && Entry.Distance > Length - 50000.f;
			FTaxiStop Stop;
			Stop.Name = FName(bDeparture ? FString::Printf(TEXT("Holding point %s"), *TakeoffEnd.ToString())
				: FString::Printf(TEXT("Runway crossing %s"), *Entry.Runway->Ref.ToString()));
			Stop.Type = ETaxiStopType::HoldingPoint;
			Stop.bRequiresClearance = true;
			Stop.HoldTime = 0.f;
			Stop.Distance = FMath::Max(StopLine - NoseOffsetCm, 0.f);
			Route->Stops.Add(Stop);
			FTaxiWaypoint Waypoint;
			Waypoint.Name = Stop.Name;
			Waypoint.Distance = FMath::Max(StopLine, 0.f);
			Route->Waypoints.Add(Waypoint);
		}
	}

	ATaxiRoute* SpawnArrivalRoute(UWorld* World, const UTaxiGraphData& Graph, const ATaxiRoute* Fixed, const UAircraftTypeData* Type, FString* OutWhy)
	{
		auto Fail = [OutWhy](const FString& Why) -> ATaxiRoute*
		{
			if (OutWhy)
			{
				*OutWhy = Why;
			}
			return nullptr;
		};
		const USplineComponent* Lane = Fixed ? Fixed->Spline.Get() : nullptr;
		if (!World || !Lane || Lane->GetNumberOfSplinePoints() < 4)
		{
			return Fail(TEXT("no fixed route"));
		}
		constexpr ESplineCoordinateSpace::Type Space = ESplineCoordinateSpace::World;
		const int32 NumPoints = Lane->GetNumberOfSplinePoints();

		// Its runway and stand from the tag: Route.<airport>.<gate>[.Early|.Late|...].Arr<runway end>
		TArray<FString> Parts;
		Fixed->RouteTag.ToString().ParseIntoArray(Parts, TEXT("."));
		const FTaxiGraphRunway* Runway = Parts.Num() > 3 && Parts.Last().StartsWith(TEXT("Arr")) ? FindRunwayEnd(Graph, FName(*Parts.Last().RightChop(3))) : nullptr;
		FTaxiPlanRequest Request;
		Request.OwnStand = Parts.Num() > 3 ? FName(*FString::Printf(TEXT("Stand.%s.%s"), *Parts[1], *Parts[2])) : FName();
		// The node of its stand's lead-in line nearest to where the fixed route ends
		const FVector LaneEnd = Lane->GetLocationAtSplinePoint(NumPoints - 1, Space);
		int32 Stand = INDEX_NONE;
		for (int32 Node = 0; Node < Graph.Nodes.Num() && !Request.OwnStand.IsNone(); ++Node)
		{
			if (Graph.Nodes[Node].Stand == Request.OwnStand
				&& (Stand == INDEX_NONE || FVector::Dist2D(Graph.Nodes[Node].Location, LaneEnd) < FVector::Dist2D(Graph.Nodes[Stand].Location, LaneEnd)))
			{
				Stand = Node;
			}
		}
		if (!Runway || Stand == INDEX_NONE)
		{
			return Fail(TEXT("its runway or stand is not in the taxi network"));
		}
		Request.Runway = Runway->Ref;   // its exits (not back onto its centre line: checked below)
		Request.GoalNodes = { Stand };
		Request.WingspanM = Type ? Type->WingspanM : 0.f;

		// The head: the fixed route exactly as it is up to 30 m past where it has left the runway (the same rollout, runway
		// exit and claims there)
		const float LaneLength = Lane->GetSplineLength();
		const float HeadCm = Fixed->GetRunwayVacatedCm() + 3000.f;
		if (HeadCm > LaneLength - 10000.f)
		{
			return Fail(TEXT("too short past its runway exit"));
		}
		const FVector From = Lane->GetLocationAtDistanceAlongSpline(HeadCm, Space);
		const FVector2D Ahead = FVector2D(Lane->GetDirectionAtDistanceAlongSpline(HeadCm, Space)).GetSafeNormal();

		// From there over the network to the stand (from the first place straight ahead from where there is a way)
		FTaxiPlan Plan;
		for (float Metres = 0.f; Metres <= 60.f && !Plan.IsValid(); Metres += 5.f)
		{
			Request.Start = Graph.Locate(From + FVector(Ahead, 0.0) * Metres * 100.f, Ahead, 400.f);
			Plan = Request.Start.IsValid() ? FindRoute(Graph, Request) : FTaxiPlan();
		}
		if (!Plan.IsValid())
		{
			return Fail(TEXT("no way over the taxi network to its stand"));
		}
		if (Plan.Edges.ContainsByPredicate([&Graph](int32 Edge) { return Graph.Edges[Edge].Kind == ETaxiEdgeKind::Runway; }))
		{
			return Fail(TEXT("the way goes back onto the runway"));
		}

		// The tail: the fixed route again from 20 m past where the way has joined it for good (within 2 m of it up to the
		// stand), so the lead-in and where it parks stay exactly as they are. The way every 10 m (a straight of the network
		// is one line of two points)
		TArray<FVector> Points;
		for (const FVector& Point : Plan.Points(Graph))
		{
			if (Points.Num() > 0)
			{
				const FVector Previous = Points.Last();
				const int32 Between = FMath::FloorToInt(FVector::Dist(Previous, Point) / 1000.f);
				for (int32 Step = 1; Step <= Between; ++Step)
				{
					Points.Add(FMath::Lerp(Previous, Point, Step / (Between + 1.0)));
				}
			}
			Points.Add(Point);
		}
		// Where a point is next to the fixed route: over a line of its points every 5 m (the closest input key of a spline is
		// off on a long segment)
		TArray<FVector2D> LanePoints;
		TArray<float> LaneAt;
		for (float Distance = 0.f;; Distance += 500.f)
		{
			const float At = FMath::Min(Distance, LaneLength);
			LanePoints.Add(FVector2D(Lane->GetLocationAtDistanceAlongSpline(At, Space)));
			LaneAt.Add(At);
			if (At >= LaneLength)
			{
				break;
			}
		}
		auto Closest = [&LanePoints, &LaneAt](const FVector& Point, float* OutAlong = nullptr)
		{
			const FVector2D Here(Point);
			double Best = TNumericLimits<double>::Max();
			for (int32 Index = 0; Index + 1 < LanePoints.Num(); ++Index)
			{
				const FVector2D Segment = LanePoints[Index + 1] - LanePoints[Index];
				const double T = FMath::Clamp(FVector2D::DotProduct(Here - LanePoints[Index], Segment) / FMath::Max(Segment.SizeSquared(), 1.0), 0.0, 1.0);
				const double Squared = FVector2D::DistSquared(Here, LanePoints[Index] + Segment * T);
				if (Squared < Best)
				{
					Best = Squared;
					if (OutAlong)
					{
						*OutAlong = FMath::Lerp(LaneAt[Index], LaneAt[Index + 1], float(T));
					}
				}
			}
			return float(FMath::Sqrt(Best));
		};
		auto OffLane = [&Closest](const FVector& Point) { return Closest(Point); };
		auto AlongLane = [&Closest](const FVector& Point)
		{
			float Along = 0.f;
			Closest(Point, &Along);
			return Along;
		};
		// Past where the fixed route ends (the lead-in line of the network can go on further): not needed
		while (Points.Num() > 1 && AlongLane(Points.Last()) >= LaneLength - 50.f && OffLane(Points.Last()) > 200.f)
		{
			Points.Pop();
		}
		int32 LastOff = Points.Num() - 1;
		while (LastOff >= 0 && OffLane(Points[LastOff]) <= 200.f)
		{
			--LastOff;
		}
		// Nowhere more than 10 m from the fixed route (a corner rounded a little differently): the same taxiways, kept
		double FurthestCm = 0.0;
		for (const FVector& Point : Plan.Points(Graph))
		{
			FurthestCm = FMath::Max(FurthestCm, OffLane(Point));
		}
		if (LastOff < 0 || FurthestCm < 1000.0)
		{
			return Fail(TEXT("the same way as the fixed route"));
		}
		if (LastOff == Points.Num() - 1)
		{
			return Fail(FString::Printf(TEXT("the way ends %.0f m from the fixed route"), OffLane(Points.Last()) / 100.0));
		}
		const float FirstJoinCm = AlongLane(Points[LastOff + 1]) + 2000.f;
		if (FirstJoinCm > LaneLength - 3000.f || FirstJoinCm < HeadCm + 5000.f)
		{
			return Fail(FString::Printf(TEXT("the way joins the fixed route only %.0f m before its end"), (LaneLength - FirstJoinCm) / 100.f));
		}

		// The middle: the way smoothed like the fixed routes (no bend under 21 m), from the head's end to the tail's start.
		// It first follows the fixed route on for 10 m and at its end it follows the fixed route for the last 10 m: the
		// change from the one line onto the other is then a bend like every other one, not a kink at the seam (the
		// network's line can lie a metre or two beside the fixed route). Points of the network next to the fixed route
		// there, behind the head's end or less than 15 m past it are left out. When a bend stays tighter, it joins the
		// fixed route further on (20 m at a time, up to 60 m), for more room
		const float AfterHeadCm = HeadCm + 1000.f;
		float JoinCm = FirstJoinCm;
		FVector Join = FVector::ZeroVector;
		TArray<FVector> Shape;
		bool bSmooth = false;
		for (float Extra = 0.f; Extra <= 6000.f && FirstJoinCm + Extra <= LaneLength - 3000.f && !bSmooth; Extra += 2000.f)
		{
			JoinCm = FirstJoinCm + Extra;
			Join = Lane->GetLocationAtDistanceAlongSpline(JoinCm, Space);
			const float BeforeJoinCm = JoinCm - 1000.f;
			TArray<FVector> Middle = { Lane->GetLocationAtDistanceAlongSpline(AfterHeadCm, Space) };
			for (int32 Index = 0; Index <= LastOff; ++Index)
			{
				float Along = 0.f;
				const float Off = Closest(Points[Index], &Along);
				if ((Middle.Num() == 1 && FVector2D::DotProduct(FVector2D(Points[Index] - From), Ahead) < 1500.0)
					|| (Off < 300.f && (Along < AfterHeadCm + 1000.f || Along > BeforeJoinCm - 1000.f)))
				{
					continue;
				}
				if (FVector::Dist2D(Points[Index], Middle.Last()) > 100.f)
				{
					Middle.Add(Points[Index]);
				}
			}
			Middle.Add(Lane->GetLocationAtDistanceAlongSpline(BeforeJoinCm, Space));
			// The 10 m along the fixed route at both ends a point every metre, put in after the simplifying (which would take
			// a single point there out again and leave one long line at an angle to the fixed route's direction). Only the last 3 m stay
			// exactly on it: the rest may give way to round off the turn onto it
			TArray<FVector> Line;
			for (float Distance = HeadCm; Distance < AfterHeadCm; Distance += 100.f)
			{
				Line.Add(Lane->GetLocationAtDistanceAlongSpline(Distance, Space));
			}
			Line.Append(ATCTaxiShape::RoundCorners(ATCTaxiShape::Simplify(Middle, 80.f), 3500.f));
			Line.Pop();
			for (float Distance = BeforeJoinCm; Distance < JoinCm - 50.f; Distance += 100.f)
			{
				Line.Add(Lane->GetLocationAtDistanceAlongSpline(Distance, Space));
			}
			Line.Add(Join);
			Shape = SmoothFor(Line, Type, &bSmooth, 300.f);
		}
		if (Shape.Num() < 2)
		{
			return Fail(TEXT("no smooth line"));
		}

		// Head, middle and tail as one line. The head and tail keep their points and tangents; where they are cut off, the
		// cubic of that segment is cut in two with its tangents scaled to the part that is kept, so the line stays exactly
		// the same. The middle's tangents from the point before to the point after, no longer than the shorter segment
		// (and 50 m), as ATCTaxiShape::SetSplinePoints
		struct FPoint
		{
			FVector Location;
			FVector Arrive = FVector::ZeroVector;
			FVector Leave = FVector::ZeroVector;
		};
		TArray<FPoint> All;
		auto AddFixed = [&All, Lane, Space](int32 Index)
		{
			All.Add({ Lane->GetLocationAtSplinePoint(Index, Space), Lane->GetArriveTangentAtSplinePoint(Index, Space), Lane->GetLeaveTangentAtSplinePoint(Index, Space) });
		};
		const float HeadKey = Lane->GetInputKeyValueAtDistanceAlongSpline(HeadCm);
		const int32 HeadSegment = FMath::Clamp(FMath::FloorToInt(HeadKey), 0, NumPoints - 2);
		const float HeadT = HeadKey - HeadSegment;
		for (int32 Index = 0; Index <= HeadSegment; ++Index)
		{
			AddFixed(Index);
		}
		if (HeadT > 1e-3f)
		{
			const FVector Tangent = Lane->GetTangentAtSplineInputKey(HeadKey, Space);
			All.Last().Leave *= HeadT;
			All.Add({ From, Tangent * HeadT, Tangent });
		}
		const int32 HeadLast = All.Num() - 1;
		for (int32 Index = 1; Index < Shape.Num() - 1; ++Index)
		{
			if (FVector::Dist(Shape[Index], All.Last().Location) > 20.f && FVector::Dist(Shape[Index], Join) > 20.f)
			{
				All.Add({ Shape[Index] });
			}
		}
		const int32 TailFirst = All.Num();
		const float TailKey = Lane->GetInputKeyValueAtDistanceAlongSpline(JoinCm);
		const int32 TailSegment = FMath::Clamp(FMath::FloorToInt(TailKey), 0, NumPoints - 2);
		const float TailT = TailKey - TailSegment;
		if (TailT < 1.f - 1e-3f)
		{
			const FVector Tangent = Lane->GetTangentAtSplineInputKey(TailKey, Space);
			All.Add({ Join, Tangent, Tangent * (1.f - TailT) });
		}
		for (int32 Index = TailSegment + 1; Index < NumPoints; ++Index)
		{
			AddFixed(Index);
			if (Index == TailSegment + 1 && TailT < 1.f - 1e-3f)
			{
				All.Last().Arrive *= 1.f - TailT;
			}
		}
		for (int32 Index = HeadLast + 1; Index < TailFirst; ++Index)
		{
			const FVector In = All[Index].Location - All[Index - 1].Location;
			const FVector Out = All[Index + 1].Location - All[Index].Location;
			const FVector Direction = (In + Out).GetSafeNormal();
			All[Index].Arrive = All[Index].Leave = Direction * FMath::Min3(In.Size(), Out.Size(), 5000.0);
		}
		// Where the middle meets the head and the tail: their direction, the tangent no longer than the new segment (a long
		// one on a short segment makes a loop)
		const double FirstOut = FVector::Dist(All[HeadLast + 1].Location, All[HeadLast].Location);
		All[HeadLast].Leave = All[HeadLast].Leave.GetSafeNormal() * FMath::Min3(All[HeadLast].Leave.Size(), FirstOut, 5000.0);
		const double LastIn = FVector::Dist(All[TailFirst].Location, All[TailFirst - 1].Location);
		All[TailFirst].Arrive = All[TailFirst].Arrive.GetSafeNormal() * FMath::Min3(All[TailFirst].Arrive.Size(), LastIn, 5000.0);

		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.bDeferConstruction = true;
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(ATaxiRoute::StaticClass(), FTransform::Identity, Params);
		if (!Route)
		{
			return Fail(TEXT("could not spawn the route"));
		}
		Route->RouteTag = Fixed->RouteTag;
		Route->bTemporary = true;
		Route->bShowCenterline = false;   // the map has its own paint
		Route->bDrawDebug = false;
		Route->RunwayBeforeStartCm = Fixed->RunwayBeforeStartCm;
		Route->TouchdownFromEndCm = Fixed->TouchdownFromEndCm;
		USplineComponent* Spline = Route->Spline;
		Spline->ClearSplinePoints(false);
		for (const FPoint& Point : All)
		{
			Spline->AddSplinePoint(Point.Location, Space, false);
		}
		for (int32 Index = 0; Index < All.Num(); ++Index)
		{
			Spline->SetTangentsAtSplinePoint(Index, All[Index].Arrive, All[Index].Leave, Space, false);
		}
		Spline->UpdateSpline();

		// Stops, waypoints and speed zones of the head and the tail as they are (the tail's further on by what the middle
		// is longer); in the middle a stop before every runway it crosses and 10 kt on the apron before the stand
		const float HeadEnd = Lane->GetDistanceAlongSplineAtSplineInputKey(HeadT > 1e-3f ? HeadKey : float(HeadSegment));
		const float TailOld = Lane->GetDistanceAlongSplineAtSplineInputKey(TailT < 1.f - 1e-3f ? TailKey : float(TailSegment + 1));
		const float TailNew = Spline->GetDistanceAlongSplineAtSplinePoint(TailFirst);
		const float Shift = TailNew - TailOld;
		const float TailLength = Spline->GetSplineLength() - TailNew;
		if (!FMath::IsNearlyEqual(Spline->GetDistanceAlongSplineAtSplinePoint(HeadLast), HeadEnd, 10.f) || !FMath::IsNearlyEqual(TailLength, LaneLength - TailOld, 10.f))
		{
			UE_LOG(LogATC, Warning, TEXT("Planned way in %s: head %.1f m instead of %.1f m, tail %.1f m instead of %.1f m"), *Fixed->RouteTag.ToString(),
				Spline->GetDistanceAlongSplineAtSplinePoint(HeadLast) / 100.f, HeadEnd / 100.f, TailLength / 100.f, (LaneLength - TailOld) / 100.f);
		}
		for (const FTaxiStop& Stop : Fixed->GetAllStops())
		{
			if (Stop.Distance <= HeadEnd || Stop.Distance >= TailOld)
			{
				Route->Stops.Add_GetRef(Stop).Distance += Stop.Distance >= TailOld ? Shift : 0.f;
			}
		}
		for (const FTaxiWaypoint& Waypoint : Fixed->Waypoints)
		{
			if (Waypoint.Distance <= HeadEnd || Waypoint.Distance >= TailOld)
			{
				Route->Waypoints.Add_GetRef(Waypoint).Distance += Waypoint.Distance >= TailOld ? Shift : 0.f;
			}
		}
		for (const FSpeedZone& Zone : Fixed->SpeedZones)
		{
			if (Zone.StartDistance < HeadEnd)
			{
				Route->SpeedZones.Add_GetRef(Zone).EndDistance = FMath::Min(Zone.EndDistance, HeadEnd);
			}
			if (Zone.EndDistance > TailOld)
			{
				FSpeedZone& Copy = Route->SpeedZones.Add_GetRef(Zone);
				Copy.StartDistance = FMath::Max(Zone.StartDistance, TailOld) + Shift;
				Copy.EndDistance = Zone.EndDistance + Shift;
			}
		}
		int32 Apron = Plan.Edges.Num();
		while (Apron > 0 && (Graph.Edges[Plan.Edges[Apron - 1]].Kind == ETaxiEdgeKind::Apron || Graph.Edges[Plan.Edges[Apron - 1]].Kind == ETaxiEdgeKind::LeadIn))
		{
			--Apron;
		}
		if (Apron < Plan.Edges.Num())
		{
			FSpeedZone ApronZone;
			ApronZone.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Spline, Graph.Nodes[Graph.FromNode(Plan.Edges[Apron], Plan.Reverse[Apron])].Location);
			ApronZone.EndDistance = TailNew;
			ApronZone.MaxSpeedKt = 10.f;
			if (ApronZone.StartDistance > HeadEnd && ApronZone.StartDistance < TailNew)
			{
				Route->SpeedZones.Add(ApronZone);
			}
		}
		AddRunwayStops(Route, Graph, Plan.Nodes(Graph), Type, NAME_None, HeadEnd, TailNew);
		Route->Stops.Sort([](const FTaxiStop& A, const FTaxiStop& B) { return A.Distance < B.Distance; });
		Route->Waypoints.Sort([](const FTaxiWaypoint& A, const FTaxiWaypoint& B) { return A.Distance < B.Distance; });
		Route->FinishSpawning(FTransform::Identity);
		if (!bSmooth)
		{
			UE_LOG(LogATC, Warning, TEXT("Planned way in %s: a bend stays tighter than 21 m"), *Fixed->RouteTag.ToString());
		}
		if (OutWhy)
		{
			*OutWhy = FString::Printf(TEXT("%.0f m of the fixed route to the runway exit, %.0f m planned (fixed %.0f m), %.0f m of the fixed route onto the stand"),
				HeadEnd / 100.f, (TailNew - HeadEnd) / 100.f, (TailOld - HeadEnd) / 100.f, (Spline->GetSplineLength() - TailNew) / 100.f);
		}
		return Route;
	}

	namespace
	{
		/** A runway end seen from its threshold: the landing way along it. */
		struct FRunwayFrame
		{
			const FTaxiGraphRunway* Runway = nullptr;
			FVector Threshold = FVector::ZeroVector;
			FVector Far = FVector::ZeroVector;
			FVector2D Way = FVector2D::ZeroVector;
			double Length = 0.0;

			FRunwayFrame(const UTaxiGraphData& Graph, FName End)
			{
				Runway = FindRunwayEnd(Graph, End, &Way);
				if (Runway)
				{
					Threshold = Runway->EndA == End ? Runway->A : Runway->B;
					Far = Runway->EndA == End ? Runway->B : Runway->A;
					Length = FVector::Dist2D(Threshold, Far);
				}
			}
			double Along(const FVector2D& Point) const { return FVector2D::DotProduct(Point - FVector2D(Threshold), Way); }
			double Side(const FVector2D& Point) const { return FVector2D::CrossProduct(Way, Point - FVector2D(Threshold)); }
			/** On the centre line (also its height), Along from the threshold. */
			FVector At(double Along) const { return Length > 0.0 ? FMath::Lerp(Threshold, Far, Along / Length) : Threshold; }
		};

		/**
		 * How an exit edge is driven off the centre line. A curve of the network (Connector) meets the painted exit line where
		 * the paint stops at the runway edge, tight (some 50 m radius, also for a rapid exit at 30 degrees): instead an arc of
		 * up to 500 m radius from the centre line onto that line, tangent to both, as the fixed routes and real rapid exits do.
		 */
		struct FTurnOff
		{
			bool bArc = false;
			/** The painted lead-off line it follows instead of a made-up curve (FTaxiLeadOff), if the exit has one. */
			const FTaxiLeadOff* LeadOff = nullptr;
			/** Where it leaves the centre line, and (with an arc) where the arc ends on the exit line. */
			FVector2D Start = FVector2D::ZeroVector;
			FVector2D End = FVector2D::ZeroVector;
			FVector2D Center = FVector2D::ZeroVector;
			FVector2D Out = FVector2D::ZeroVector;
			double Radius = 0.0;
			double TurnRad = 0.0;
			double Sign = 1.0;
			/** From the threshold to Start, and to where it is 90 m from the centre line (cm). */
			double TurnOffCm = 0.0;
			double VacatedCm = 0.0;

			/** On the arc, Angle (rad) from its start. */
			FVector2D ArcPoint(double Angle) const
			{
				const FVector2D From = Start - Center;
				const double C = FMath::Cos(Sign * Angle), S = FMath::Sin(Sign * Angle);
				return Center + FVector2D(From.X * C - From.Y * S, From.X * S + From.Y * C);
			}
		};

		FTurnOff MakeTurnOff(const UTaxiGraphData& Graph, const FRunwayFrame& Frame, int32 Edge, bool bReverse)
		{
			FTurnOff Turn;
			const FVector2D From(Graph.Nodes[Graph.FromNode(Edge, bReverse)].Location);
			Turn.Start = FVector2D(Frame.Threshold) + Frame.Way * Frame.Along(From);
			Turn.TurnOffCm = Frame.Along(From);
			const FVector2D Paint(Graph.Nodes[Graph.ToNode(Edge, bReverse)].Location);
			const FVector2D Out = Graph.EndTangent(Edge, bReverse).GetSafeNormal();
			const double Cos = FMath::Clamp(FVector2D::DotProduct(Out, Frame.Way), -1.0, 1.0);
			const double Cross = FVector2D::CrossProduct(Frame.Way, Out);
			// The paint all the way from the centre line (user 09-12-2026: off the runway over the line)
			Turn.LeadOff = Graph.FindLeadOff(Edge, bReverse);
			if (Turn.LeadOff)
			{
				Turn.Start = FVector2D(Turn.LeadOff->Points[0]);
				Turn.TurnOffCm = Frame.Along(Turn.Start);
			}
			if (!Turn.LeadOff && Graph.Edges[Edge].Shape == ETaxiEdgeShape::Connector && !Out.IsZero() && Cos > 0.0 && FMath::Abs(Cross) > 0.05)
			{
				// Where the exit line, taken back, meets the centre line; the arc as long as fits (at most 500 m radius)
				const double Back = -Frame.Side(Paint) / (FVector2D::CrossProduct(Frame.Way, Out));
				const FVector2D Corner = Paint + Out * Back;
				const double Room = FVector2D::Distance(Corner, Paint);
				Turn.TurnRad = FMath::Acos(Cos);
				const double Half = FMath::Tan(0.5 * Turn.TurnRad);
				const double Tangent = FMath::Min(Room, 50000.0 * Half);
				if (Back < 0.0 && Tangent > 1000.0)
				{
					Turn.bArc = true;
					Turn.Out = Out;
					Turn.Sign = Cross > 0.0 ? 1.0 : -1.0;
					Turn.Radius = Tangent / Half;
					Turn.Start = Corner - Frame.Way * Tangent;
					Turn.End = Corner + Out * Tangent;
					Turn.Center = Turn.Start + Turn.Sign * FVector2D(-Frame.Way.Y, Frame.Way.X) * Turn.Radius;
					Turn.TurnOffCm = Frame.Along(Turn.Start);
				}
			}
			// 90 m from the centre line: on the arc, on the exit line after it, else further along the network (the
			// straightest way on that does not go back onto the runway)
			if (Turn.bArc)
			{
				const double ArcSide = Turn.Radius * (1.0 - FMath::Cos(Turn.TurnRad));
				Turn.VacatedCm = ArcSide >= 9000.0
					? Turn.TurnOffCm + Turn.Radius * FMath::Sin(FMath::Acos(1.0 - 9000.0 / Turn.Radius))
					: Frame.Along(Turn.End) + (9000.0 - ArcSide) / FMath::Max(FMath::Sin(Turn.TurnRad), 0.05) * FMath::Cos(Turn.TurnRad);
				return Turn;
			}
			Turn.VacatedCm = -1.0;
			if (Turn.LeadOff)
			{
				for (const FVector& Point : Turn.LeadOff->Points)
				{
					if (FMath::Abs(Frame.Side(FVector2D(Point))) >= 9000.0)
					{
						Turn.VacatedCm = Frame.Along(FVector2D(Point));
						return Turn;
					}
				}
			}
			int32 At = Edge;
			bool bAtReverse = bReverse;
			for (int32 Steps = 0; Steps < 12 && Turn.VacatedCm < 0.0; ++Steps)
			{
				const TArray<FVector>& Points = Graph.Edges[At].Points;
				for (int32 Index = 0; Index < Points.Num() && Turn.VacatedCm < 0.0; ++Index)
				{
					const FVector2D Point(Points[bAtReverse ? Points.Num() - 1 - Index : Index]);
					if (FMath::Abs(Frame.Side(Point)) >= 9000.0)
					{
						Turn.VacatedCm = Frame.Along(Point);
					}
				}
				const int32 Node = Graph.ToNode(At, bAtReverse);
				const FVector2D Arrive = Graph.EndTangent(At, bAtReverse);
				int32 Next = INDEX_NONE;
				bool bNextReverse = false;
				double Best = MinTurnCos;
				for (const int32 Each : Graph.Nodes[Node].Edges)
				{
					for (const bool bEachReverse : { false, true })
					{
						const double Straight = FVector2D::DotProduct(Arrive, Graph.StartTangent(Each, bEachReverse));
						if (Each != At && Graph.FromNode(Each, bEachReverse) == Node && Graph.Edges[Each].Kind != ETaxiEdgeKind::Runway && Straight >= Best)
						{
							Best = Straight;
							Next = Each;
							bNextReverse = bEachReverse;
						}
					}
				}
				if (Next == INDEX_NONE)
				{
					break;
				}
				At = Next;
				bAtReverse = bNextReverse;
			}
			Turn.VacatedCm = Turn.VacatedCm < 0.0 ? Turn.TurnOffCm + 100000.0 : Turn.VacatedCm;
			return Turn;
		}
	}

	float TouchdownFromEnd(const UTaxiGraphData& Graph, FName End, float TouchdownFromEndCm)
	{
		if (TouchdownFromEndCm > 0.f)
		{
			return TouchdownFromEndCm;
		}
		const FRunwayFrame Frame(Graph, End);
		return Frame.Length >= 240000.0 ? 40000.f : 30000.f;
	}

	TArray<FTaxiRunwayExit> RunwayExits(const UTaxiGraphData& Graph, FName End, double MinDot)
	{
		TArray<FTaxiRunwayExit> Exits;
		const FRunwayFrame Frame(Graph, End);
		if (!Frame.Runway)
		{
			return Exits;
		}
		for (int32 Edge = 0; Edge < Graph.Edges.Num(); ++Edge)
		{
			if (Graph.Edges[Edge].Kind != ETaxiEdgeKind::Exit || Graph.Edges[Edge].Runway != Frame.Runway->Ref)
			{
				continue;
			}
			for (const bool bReverse : { false, true })
			{
				// From a node of its centre line, leaving it the landing way (not a line made for landings the other way)
				const FTaxiGraphNode& From = Graph.Nodes[Graph.FromNode(Edge, bReverse)];
				const FVector2D To(Graph.Nodes[Graph.ToNode(Edge, bReverse)].Location);
				if (!From.bOnRunway || From.Runway != Frame.Runway->Ref || FVector2D::DotProduct(Graph.StartTangent(Edge, bReverse), Frame.Way) < MinDot
					|| Frame.Along(To) < Frame.Along(FVector2D(From.Location)) - 500.0)
				{
					continue;
				}
				const FTurnOff Turn = MakeTurnOff(Graph, Frame, Edge, bReverse);
				Exits.Add({ Edge, bReverse, float(Turn.TurnOffCm), float(Turn.VacatedCm) });
			}
		}
		Exits.Sort([](const FTaxiRunwayExit& A, const FTaxiRunwayExit& B) { return A.VacatedCm < B.VacatedCm; });
		return Exits;
	}

	FTaxiPlan PlanArrival(const UTaxiGraphData& Graph, FTaxiPlanRequest Request, FName End, const FTaxiRunwayExit& Exit)
	{
		const FRunwayFrame Frame(Graph, End);
		if (!Frame.Runway || !Graph.Edges.IsValidIndex(Exit.Edge) || Request.GoalNodes.IsEmpty())
		{
			return FTaxiPlan();
		}
		// Its runway: its exits may be used; crossing it (behind the next landing) costs as much as for a departure
		Request.Runway = Frame.Runway->Ref;
		Request.LandingRunway = Frame.Runway->Ref;
		Request.bLeaveRunway = true;
		Request.Start.Edge = Exit.Edge;
		Request.Start.bReverse = Exit.bReverse;
		Request.Start.DistanceCm = 0.f;
		const FTaxiPlan Plan = FindRoute(Graph, Request);
		// Off the runway once, for good. Back over it only straight across, over a crossing of the network, behind the next landing
		// (18L: its one exit the landing way goes east, away from the gates, 08-12-2026). That costs LandingCrossingCostCm, the last choice
		bool bOff = false, bCrossing = false;
		float AgainCm = -1.f;   // on it again: how far so far (-1: not)
		for (int32 Index = 0; Index < Plan.Edges.Num(); ++Index)
		{
			const int32 Edge = Plan.Edges[Index];
			const bool bOn = Graph.Edges[Edge].Kind == ETaxiEdgeKind::Runway || Graph.RunwayUnder(Edge) == Frame.Runway->Ref;
			if (Index > 0 && Graph.Edges[Edge].Kind == ETaxiEdgeKind::Runway)
			{
				return FTaxiPlan();
			}
			if (bOff && bOn)
			{
				AgainCm = FMath::Max(AgainCm, 0.f) + Graph.Edges[Edge].LengthCm;
				bCrossing |= Graph.Edges[Edge].Kind == ETaxiEdgeKind::Crossing;
			}
			else if (AgainCm >= 0.f)
			{
				if (!bCrossing || AgainCm > 15000.f)
				{
					return FTaxiPlan();   // along it (gaps between its exit lines), not across
				}
				AgainCm = -1.f;
				bCrossing = false;
			}
			bOff |= !bOn;
		}
		return AgainCm < 0.f ? Plan : FTaxiPlan();
	}

	ATaxiRoute* SpawnLandingRoute(UWorld* World, const UTaxiGraphData& Graph, const FTaxiPlan& Plan, FName End, const FTaxiRouteSpec& Spec)
	{
		const FRunwayFrame Frame(Graph, End);
		if (!World || !Frame.Runway || !Plan.IsValid())
		{
			return nullptr;
		}
		const FTurnOff Turn = MakeTurnOff(Graph, Frame, Plan.Edges[0], Plan.Reverse[0]);
		const float Touchdown = TouchdownFromEnd(Graph, End, Spec.TouchdownFromEndCm);

		// The head, exactly so: the centre line from where taxiing takes over (at least 400 m past the touchdown), the arc onto
		// the exit line. Phase 3 (B6): taxiing took over 350 m before the turn-off, so every landing rolled 350 m down the centre
		// line at taxi speed, half a minute more on the runway (measured 22-12-2026: turned off the rollout after 27 s, off the
		// runway after 70 s). Now as far before it as slowing from the rollout's exit speed (30 kt) to the speed of the exit's
		// bend takes at 0.7 m/s2 (the taxi braking it plans with), plus 30 m: 60 m before a high-speed exit, about 190 m before a
		// right-angle one; at most 350 m.
		// atc.BrakingExits 0: 350 m, as before
		double LeadCm = 35000.0;
		static const IConsoleVariable* BrakingExits = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.BrakingExits"));
		if (!BrakingExits || BrakingExits->GetInt() != 0)
		{
			double BendRadius = Turn.bArc ? Turn.Radius : 0.0;
			if (!Turn.bArc && Turn.LeadOff && Turn.LeadOff->Points.Num() > 2)
			{
				// A painted lead-off line: its mean bend (length over the angle it turns)
				double Length = 0.0, Angle = 0.0;
				for (int32 Index = 1; Index < Turn.LeadOff->Points.Num(); ++Index)
				{
					Length += FVector::Dist2D(Turn.LeadOff->Points[Index - 1], Turn.LeadOff->Points[Index]);
				}
				const FVector2D First = FVector2D(Turn.LeadOff->Points[1] - Turn.LeadOff->Points[0]).GetSafeNormal();
				const FVector2D Last = FVector2D(Turn.LeadOff->Points.Last() - Turn.LeadOff->Points[Turn.LeadOff->Points.Num() - 2]).GetSafeNormal();
				Angle = FMath::Acos(FMath::Clamp(First | Last, -1.0, 1.0));
				BendRadius = Angle > 0.05 ? Length / Angle : 100000.0;
			}
			const float Lateral = (Spec.Type ? Spec.Type->GetMaxLateralAccelCms2() : 28.f) * UTaxiControllerComponent::LateralShare(float(BendRadius));
			const float Exit = 30.f * ATCUnits::KnotsToCms;
			const float Bend = BendRadius > 0.0 ? FMath::Min(FMath::Sqrt(Lateral * float(BendRadius)), Exit) : 12.f * ATCUnits::KnotsToCms;
			LeadCm = FMath::Clamp((FMath::Square(Exit) - FMath::Square(Bend)) / (2.0 * 70.0) + 3000.0, 6000.0, 35000.0);
		}
		const double StartCm = FMath::Min(FMath::Max(Turn.TurnOffCm - LeadCm, Touchdown + 40000.0), Turn.TurnOffCm - 5000.0);
		UE_LOG(LogATC, Verbose, TEXT("Landing route on %s: taxiing from %.0f m, the turn-off at %.0f m (%s, radius %.0f m, %.0f deg), vacated at %.0f m, lead %.0f m"),
			*End.ToString(), StartCm / 100.0, Turn.TurnOffCm / 100.0, Turn.bArc ? TEXT("arc") : Turn.LeadOff ? TEXT("painted lead-off") : TEXT("network line"),
			Turn.Radius / 100.0, FMath::RadiansToDegrees(Turn.TurnRad), Turn.VacatedCm / 100.0, LeadCm / 100.0);
		const FVector TurnOffAt = Frame.At(Turn.TurnOffCm);
		TArray<FVector> Head = { Frame.At(StartCm) };
		for (double Along = StartCm + 5000.0; Along < Turn.TurnOffCm - 100.0; Along += 5000.0)
		{
			Head.Add(Frame.At(Along));
		}
		Head.Add(TurnOffAt);
		TArray<FVector> Rest;
		FTaxiPlan After = Plan;
		if (Turn.bArc)
		{
			const int32 Steps = FMath::Max(FMath::CeilToInt(Turn.Radius * Turn.TurnRad / 300.0), 2);
			const FVector Paint = Graph.Nodes[Graph.ToNode(Plan.Edges[0], Plan.Reverse[0])].Location;
			for (int32 Step = 1; Step <= Steps; ++Step)
			{
				const double Share = double(Step) / Steps;
				Head.Add(FVector(Turn.ArcPoint(Turn.TurnRad * Share), FMath::Lerp(TurnOffAt.Z, Paint.Z, Share)));
			}
			// The painted exit line on from where the arc ends (the network's own curve is left out)
			Rest.Add(Paint);
			After.Edges.RemoveAt(0);
			After.Reverse.RemoveAt(0);
			After.StartCm = 0.f;
		}
		else if (Turn.LeadOff)
		{
			// Over the painted lead-off line to where the network's line goes on (its own curve is left out)
			for (int32 Index = 1; Index < Turn.LeadOff->Points.Num(); ++Index)
			{
				Head.Add(Turn.LeadOff->Points[Index]);
			}
			After.Edges.RemoveAt(0);
			After.Reverse.RemoveAt(0);
			After.StartCm = 0.f;
		}
		for (const FVector& Point : After.Points(Graph))
		{
			if (Rest.Num() == 0 || FVector::Dist2D(Point, Rest.Last()) > 100.f)
			{
				Rest.Add(Point);
			}
		}
		if (!Spec.To.IsZero())
		{
			EndAt(Rest, Spec.To);
			StraightIn(Rest, Spec.To, Spec.ToHeading);
		}
		// Not back past the end of the head (the arc can end beyond where the painted line starts)
		const FVector2D HeadEnd(Head.Last());
		const FVector2D HeadWay = FVector2D(Head.Last() - Head[Head.Num() - 2]).GetSafeNormal();
		while (Rest.Num() > 1 && FVector2D::DotProduct(FVector2D(Rest[0]) - HeadEnd, HeadWay) < 1000.0)
		{
			Rest.RemoveAt(0);
		}
		if (Rest.Num() < 1)
		{
			return nullptr;
		}

		// The rest smoothed like a departure; the head is kept as it is (SmoothBends keeps the end of a line: back to front),
		// all but its last 20 m: where it meets the painted line there is often a small kink, and with both sides of it
		// fixed that never gets smooth (it took 400,000 passes and 35 ms, a few metres free take a few dozen)
		double HeadLength = 0.0;
		for (int32 Index = 1; Index < Head.Num(); ++Index)
		{
			HeadLength += FVector::Dist(Head[Index - 1], Head[Index]);
		}
		TArray<FVector> Line = Head;
		Line.Append(ATCTaxiShape::RoundCorners(ATCTaxiShape::Simplify(Rest, 80.f), 3500.f));
		Algo::Reverse(Line);
		bool bSmooth = false;
		const double SmoothStart = FPlatformTime::Seconds();
		TArray<FVector> Shape = SmoothFor(Line, Spec.Type, &bSmooth, float(FMath::Max(HeadLength - 2000.0, 0.0)));
		if (FPlatformTime::Seconds() - SmoothStart > 0.2)
		{
			UE_LOG(LogATC, Display, TEXT("Landing route on %s (%s): smoothing took %.0f ms (%s)"), *End.ToString(), *Spec.Tag.ToString(),
				(FPlatformTime::Seconds() - SmoothStart) * 1000.0, bSmooth ? TEXT("smooth") : TEXT("not smooth everywhere"));
		}
		Algo::Reverse(Shape);
		if (Shape.Num() < 2)
		{
			return nullptr;
		}

		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.bDeferConstruction = true;
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(ATaxiRoute::StaticClass(), FTransform::Identity, Params);
		if (!Route)
		{
			return nullptr;
		}
		Route->RouteTag = Spec.Tag;
		Route->bTemporary = true;
		Route->bShowCenterline = false;   // the map has its own paint
		Route->bDrawDebug = false;
		Route->RunwayBeforeStartCm = float(StartCm);
		Route->TouchdownFromEndCm = Touchdown;
		ATCTaxiShape::SetSplinePoints(Route->Spline, Shape);
		USplineComponent* Spline = Route->Spline;
		const float Length = Spline->GetSplineLength();

		// 10 kt on the apron: from where its last stretch of apron and lead-in lines starts
		int32 Apron = Plan.Edges.Num();
		while (Apron > 0 && (Graph.Edges[Plan.Edges[Apron - 1]].Kind == ETaxiEdgeKind::Apron || Graph.Edges[Plan.Edges[Apron - 1]].Kind == ETaxiEdgeKind::LeadIn))
		{
			--Apron;
		}
		if (Apron < Plan.Edges.Num())
		{
			FSpeedZone ApronZone;
			ApronZone.StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Spline, Graph.Nodes[Graph.FromNode(Plan.Edges[Apron], Plan.Reverse[Apron])].Location);
			ApronZone.EndDistance = Length;
			ApronZone.MaxSpeedKt = 10.f;
			Route->SpeedZones = { ApronZone };
		}
		// A stop with clearance before every other runway it crosses (from just past its start: its own is no entry)
		AddRunwayStops(Route, Graph, Plan.Nodes(Graph), Spec.Type, NAME_None, 100.f, Length);
		Route->FinishSpawning(FTransform::Identity);
		if (!bSmooth)
		{
			UE_LOG(LogATC, Warning, TEXT("Planned landing route %s: a bend stays tighter than 21 m"), *Spec.Tag.ToString());
		}
		// A bend its nose wheel cannot follow: not this exit (the caller tries the next)
		if (!CanTaxi(Route, Spec.Type, nullptr))
		{
			Route->Destroy();
			return nullptr;
		}
		ATCTaxiRules::Note(Graph, Plan, Spec.Tag.ToString(), Spec.Type ? Spec.Type->WingspanM : 0.f, true);
		return Route;
	}

	namespace
	{
		/** Distance from P to the segment A-B (2D). */
		double DistToSegment2D(const FVector2D& P, const FVector2D& A, const FVector2D& B)
		{
			const FVector2D AB = B - A;
			const double Length2 = AB.SizeSquared();
			const double T = Length2 > 1e-6 ? FMath::Clamp(FVector2D::DotProduct(P - A, AB) / Length2, 0.0, 1.0) : 0.0;
			return FVector2D::Distance(P, A + AB * T);
		}
	}

	TArray<FTaxiPushback> Pushbacks(const UTaxiGraphData& Graph, const FTransform& Park, float WheelbaseCm, const TArray<FVector>& OtherStands, bool bOpenApron)
	{
		TArray<FTaxiPushback> Result;
		const FVector2D Gear(Park.GetLocation());
		const FVector2D Axis = -FVector2D(Park.GetRotation().GetForwardVector()).GetSafeNormal();
		if (Axis.IsNearlyZero())
		{
			return Result;
		}
		// The taxi lines within 250 m: Lines = the taxilanes it may end on (painted or OSM, no runway, no lead-in);
		// Near = everything a main gear may be close to (also the lead-ins and the curves between lines)
		struct FSegment
		{
			FVector2D A, B;
		};
		TArray<FSegment> Lines, Near;
		for (const FTaxiGraphEdge& Edge : Graph.Edges)
		{
			const bool bTaxi = Edge.Kind == ETaxiEdgeKind::Taxiway || Edge.Kind == ETaxiEdgeKind::Apron;
			if ((!bTaxi && Edge.Kind != ETaxiEdgeKind::LeadIn) || Edge.Shape == ETaxiEdgeShape::Connector)
			{
				continue;
			}
			const bool bLine = bTaxi && (Edge.Shape == ETaxiEdgeShape::Line || Edge.Shape == ETaxiEdgeShape::Osm);
			for (int32 Index = 1; Index < Edge.Points.Num(); ++Index)
			{
				const FSegment Segment = { FVector2D(Edge.Points[Index - 1]), FVector2D(Edge.Points[Index]) };
				if (DistToSegment2D(Gear, Segment.A, Segment.B) < 25000.0)
				{
					Near.Add(Segment);
					if (bLine)
					{
						Lines.Add(Segment);
					}
				}
			}
		}
		auto NearestTo = [](const TArray<FSegment>& Segments, const FVector2D& Point)
		{
			double Best = TNumericLimits<double>::Max();
			for (const FSegment& Segment : Segments)
			{
				Best = FMath::Min(Best, DistToSegment2D(Point, Segment.A, Segment.B));
			}
			return Best;
		};

		// Straight back: the first taxilane the stand's axis crosses (at more than 30 degrees), 10 to 150 m behind the gear
		double Back = TNumericLimits<double>::Max();
		FVector2D Along = FVector2D::ZeroVector;
		for (const FSegment& Segment : Lines)
		{
			const FVector2D Direction = (Segment.B - Segment.A).GetSafeNormal();
			const double Across = Axis ^ Direction;
			if (FMath::Abs(Across) < 0.5)
			{
				continue;
			}
			// Gear + Axis * T = A + Direction * U
			const FVector2D Offset = Segment.A - Gear;
			const double T = (Offset ^ Direction) / Across;
			const double U = (Offset ^ Axis) / Across;
			if (T > 1000.0 && T < 15000.0 && T < Back && U >= 0.0 && U <= FVector2D::Distance(Segment.A, Segment.B))
			{
				Back = T;
				Along = Direction;
			}
		}
		if (Along.IsNearlyZero())
		{
			return Result;
		}

		const double Z = Park.GetLocation().Z;
		for (const double Sign : { 1.0, -1.0 })
		{
			const FVector2D TaxiHeading = Along * Sign;
			const FVector2D Motion = -TaxiHeading;   // the way the tail goes along the line
			// As a tug does it: one turn of at most 20 m radius (main gear) that ends on the taxilane
			const double Turn = FMath::Acos(FMath::Clamp(FVector2D::DotProduct(Axis, Motion), -1.0, 1.0));
			if (Turn > FMath::DegreesToRadians(150.0))
			{
				continue;
			}
			const double Tan = FMath::Max(FMath::Tan(Turn * 0.5), 1e-3);
			const double Radius = FMath::Clamp((Back - 500.0) / Tan, 600.0, 2000.0);
			const double Tangent = FMath::Min(Radius * Tan, Back);
			const double Bend = Tangent / Tan;
			const FVector2D Corner = Gear + Axis * Back;
			const FVector2D ArcStart = Corner - Axis * Tangent;
			const double Side = (Axis ^ Motion) > 0.0 ? 1.0 : -1.0;
			const FVector2D Center = ArcStart + FVector2D(-Axis.Y, Axis.X) * Side * Bend;
			TArray<FVector> Arc = { FVector(Gear, Z) };
			const int32 Steps = FMath::Clamp(FMath::CeilToInt(Bend * Turn / 100.0), 4, 60);
			for (int32 Step = 0; Step <= Steps; ++Step)
			{
				Arc.Add(FVector(Center + (ArcStart - Center).GetRotated(FMath::RadiansToDegrees(Side * Turn * Step / Steps)), Z));
			}
			// Until it stands straight on the line: as far as the line goes on and the way stays clear of the other stands
			for (const double Extra : { WheelbaseCm + 3000.0, WheelbaseCm + 1500.0, WheelbaseCm + 500.0 })
			{
				const FVector2D End = Corner + Motion * FMath::Max(Extra, Tangent + 100.0);
				TArray<FVector> Points = Arc;
				Points.Add(FVector(End, Z));
				bool bGood = true;
				// On the taxilane all along the straight part
				const FVector2D ArcEnd(Arc.Last());
				const double Straight = FVector2D::Distance(ArcEnd, End);
				for (double Walked = 0.0; Walked <= Straight && bGood; Walked += 500.0)
				{
					bGood = NearestTo(Lines, ArcEnd + (End - ArcEnd).GetSafeNormal() * Walked) < 400.0;
				}
				bGood = bGood && NearestTo(Lines, End) < 400.0;
				// The whole way near the lines, and away from the other stands
				for (int32 Index = 0; Index < Points.Num() && bGood; ++Index)
				{
					const FVector2D At(Points[Index]);
					bGood = (bOpenApron || NearestTo(Near, At) < 1200.0)
						&& !OtherStands.ContainsByPredicate([&At](const FVector& Other) { return FVector2D::DistSquared(FVector2D(Other), At) < FMath::Square(2000.0); });
				}
				if (bGood)
				{
					FTaxiPushback& Push = Result.AddDefaulted_GetRef();
					Push.Points = MoveTemp(Points);
					Push.TaxiHeading = TaxiHeading;
					break;
				}
			}
		}
		return Result;
	}

	ATaxiRoute* SpawnPushbackRoute(UWorld* World, const FTaxiPushback& Push, FGameplayTag Tag)
	{
		// No bend tighter than a tug turns an airliner about its main gear (6 m), as the stands' own pushbacks
		const TArray<FVector> Shape = ATCTaxiShape::SmoothBends(ATCTaxiShape::Simplify(Push.Points, 20.f), 600.f);
		if (!World || Shape.Num() < 2)
		{
			return nullptr;
		}
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		Params.bDeferConstruction = true;
		ATaxiRoute* Route = World->SpawnActor<ATaxiRoute>(ATaxiRoute::StaticClass(), FTransform::Identity, Params);
		if (!Route)
		{
			return nullptr;
		}
		Route->RouteTag = Tag;
		Route->bTemporary = true;
		Route->bShowCenterline = false;
		Route->bShowLights = false;
		Route->bDrawDebug = false;
		ATCTaxiShape::SetSplinePoints(Route->Spline, Shape);
		Route->FinishSpawning(FTransform::Identity);
		return Route;
	}
}
