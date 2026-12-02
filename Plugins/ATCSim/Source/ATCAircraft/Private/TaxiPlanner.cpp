#include "TaxiPlanner.h"
#include "Algo/Reverse.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCUnits.h"
#include "TaxiRoute.h"
#include "TaxiShape.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"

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
		if (Edge.Kind == ETaxiEdgeKind::Crossing)
		{
			Factor *= 1.5f;
			Extra += Request.CrossingCostCm;
		}
		// Parking places: another stand's lead-in line only when there is no other way (100 times, like the route builder)
		if (Edge.Kind == ETaxiEdgeKind::LeadIn && !OwnLeadIn.Contains(EdgeIndex))
		{
			Factor *= 100.f;
		}
		// Keep right: on the wrong one of a pair of taxiways a metre counts double
		if (Request.bKeepRight && Edge.KeepRight != 0 && Edge.KeepRight != (bReverse ? -1 : 1))
		{
			Factor *= 2.f;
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
			if (Goals.Contains(Here) && (GoalHeading.IsZero() || Arrive.IsZero() || FVector2D::DotProduct(Arrive, GoalHeading) >= MinTurnCos))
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
					const FVector2D Leave = Graph.StartTangent(Next, bNextReverse);
					if (!Arrive.IsZero() && !Leave.IsZero() && FVector2D::DotProduct(Arrive, Leave) < MinTurnCos)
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

	ATaxiRoute* SpawnRoute(UWorld* World, const UTaxiGraphData& Graph, const FTaxiPlan& Plan, const FTaxiRouteSpec& Spec)
	{
		if (!World || !Plan.IsValid())
		{
			return nullptr;
		}
		// From where the aircraft stands onto the network and along it
		TArray<FVector> Points = { Spec.From };
		for (const FVector& Point : Plan.Points(Graph))
		{
			if (FVector::Dist2D(Point, Points.Last()) > 100.f)
			{
				Points.Add(Point);
			}
		}
		// The same smoothing as the fixed routes (ATC.SetupEHAM): no bend tighter than an airliner taxies (21 m), zigzags
		// over gaps in the paint one smooth line. A departure ends with a straight on the runway centre line that is kept
		// exactly there: 60 m after 40 m to finish the turn in, else more room for the turn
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
				Shape = ATCTaxiShape::SmoothBends(ATCTaxiShape::RoundCorners(ATCTaxiShape::Simplify(Line, 80.f), 3500.f), 2100.f, &bSmooth, Straight.Value);
				if (bSmooth)
				{
					break;
				}
			}
		}
		else
		{
			Shape = ATCTaxiShape::SmoothBends(ATCTaxiShape::RoundCorners(ATCTaxiShape::Simplify(Points, 80.f), 3500.f), 2100.f, &bSmooth);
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
		Route->bShowCenterline = false;   // the map has its own paint
		Route->bDrawDebug = false;
		ATCTaxiShape::SetSplinePoints(Route->Spline, Shape);
		USplineComponent* Spline = Route->Spline;
		const float Length = Spline->GetSplineLength();
		auto At = [Spline](float Distance) { return Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World); };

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

		// A stop with clearance before every runway it enters: on the last painted holding position before it (the holding
		// points of the network), else where it is 90 m from the centre line. The main gear stops the nose's length before it
		const float NoseOffsetCm = Spec.Type ? (Spec.Type->WheelbaseM + 0.12f * Spec.Type->LengthM + 3.f) * ATCUnits::MetersToCm : 2500.f;
		TArray<float> Bars;
		for (const int32 Node : Plan.Nodes(Graph))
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
		for (const FTaxiGraphRunway& Each : Graph.Runways)
		{
			const double RunwayLength = FVector::Dist2D(Each.A, Each.B);
			bool bWasInside = false;
			for (float Distance = 0.f; Distance <= Length; Distance += 100.f)
			{
				double Along;
				const double Side = Locate(Each, At(Distance), Along);
				const bool bInside = Along > 0.0 && Along < RunwayLength && Side < Each.HalfWidthCm + 1000.0;
				if (bInside && !bWasInside)
				{
					Entries.Add({ Distance, &Each });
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
			Stop.Name = FName(bDeparture ? FString::Printf(TEXT("Holding point %s"), *Spec.TakeoffEnd.ToString())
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
		return Route;
	}
}
