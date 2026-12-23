// ATC.CheckAllGates (Phase 2, 22-12-2026): every gate of the traffic checked for the aircraft that may come there. Per gate:
// the types of the traffic mix that fit it (as PickType chooses), its landing planned from each landing runway, its departure
// planned to each departure runway with the pushback it takes, that pushback's swept area against buildings, jet bridges,
// masts, vehicles and parked aircraft, how the arrival lines up with its parking place and stop marks, and whether the
// parked aircraft has room there. The largest type that fits is checked (the hardest). Made and removed again; it costs a
// few seconds of the game thread (a diagnostic, not for during a session).

#include "CoreMinimal.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "EngineUtils.h"
#include "GroundObstacles.h"
#include "HAL/IConsoleManager.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TaxiShape.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"

namespace
{
	FString TypeName(const UAircraftTypeData* Type)
	{
		return Type ? (Type->ICAOType.IsNone() ? Type->GetName() : Type->ICAOType.ToString()) : FString(TEXT("?"));
	}

	/** Shortest 2D distance between two parked bodies, minus their parts' radii (negative: they overlap). */
	float BodyGapCm(const UAircraftTypeData* A, const FTransform& PoseA, const UAircraftTypeData* B, const FTransform& PoseB, FString& OutParts)
	{
		TArray<FAircraftBodyPart, TInlineAllocator<8>> PartsA, PartsB;
		UGroundObstacleSubsystem::BodyParts(A, PoseA, PartsA);
		UGroundObstacleSubsystem::BodyParts(B, PoseB, PartsB);
		float Best = BIG_NUMBER;
		for (const FAircraftBodyPart& One : PartsA)
		{
			for (const FAircraftBodyPart& Two : PartsB)
			{
				FVector P1, P2;
				FMath::SegmentDistToSegmentSafe(FVector(One.From.X, One.From.Y, 0.0), FVector(One.To.X, One.To.Y, 0.0), FVector(Two.From.X, Two.From.Y, 0.0),
					FVector(Two.To.X, Two.To.Y, 0.0), P1, P2);
				const float Gap = float(FVector::Dist(P1, P2)) - One.RadiusCm - Two.RadiusCm;
				if (Gap < Best)
				{
					Best = Gap;
					OutParts = FString::Printf(TEXT("%s to %s"), One.Name, Two.Name);
				}
			}
		}
		return Best;
	}

	/** Where the main gear of Type ends up on this stand, heading in: its parking place moved onto the stop mark (as when it parks). */
	FTransform ParkedPose(UWorld* World, const AStand* Stand, const UAircraftTypeData* Type, int32* OutMarks = nullptr)
	{
		const FTransform Park = Stand->GetParkingTransform();
		const FVector Forward = Park.GetRotation().GetForwardVector().GetSafeNormal2D();
		const float Extra = UTaxiControllerComponent::ParkingExtraCm(World, Park.GetLocation(), Forward, Type);
		if (OutMarks)
		{
			const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
			*OutMarks = Graph ? Graph->FindStopMarks(Park.GetLocation(), Forward).Num() : 0;
		}
		return FTransform(Forward.Rotation(), Park.GetLocation() + Forward * Extra);
	}

	void CheckAllGates(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It && !Director; ++It)
		{
			Director = *It;
		}
		if (!Traffic || !Director || !UTaxiGraphData::ForWorld(World))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.CheckAllGates: no traffic, traffic director or taxi network here"));
			return;
		}
		// [gate+gate | all] [land=36R+36C] [dep=09+18C] (Phase 3: the runway ends of the preference table the map did not use yet)
		TArray<FString> Only;
		TArray<FString> LandingEnds = { TEXT("27"), TEXT("06"), TEXT("18C"), TEXT("18R") };
		TArray<FString> DepartureRunways = { TEXT("24"), TEXT("36L"), TEXT("36C"), TEXT("18L") };
		for (const FString& Arg : Args)
		{
			if (Arg.StartsWith(TEXT("land=")))
			{
				Arg.RightChop(5).Replace(TEXT(","), TEXT("+")).ParseIntoArray(LandingEnds, TEXT("+"));
			}
			else if (Arg.StartsWith(TEXT("dep=")))
			{
				Arg.RightChop(4).Replace(TEXT(","), TEXT("+")).ParseIntoArray(DepartureRunways, TEXT("+"));
			}
			else if (!Arg.Equals(TEXT("all"), ESearchCase::IgnoreCase))
			{
				Arg.ParseIntoArray(Only, TEXT("+"));
			}
		}
		const double Start = FPlatformTime::Seconds();
		const int32 LeadInBefore = UTrafficSubsystem::LeadInGoalsUsed;
		int32 Checked = 0, AllGood = 0, NoTypes = 0, NoArrival = 0, NoDeparture = 0, PushBlocked = 0, PushTrafficNow = 0, Misaligned = 0, NoRoom = 0;
		int32 ArrivalPlans = 0, ArrivalFails = 0, DeparturePlans = 0, DepartureFails = 0;
		TArray<FString> Failed;
		for (int32 GateIndex = 0; GateIndex < Director->Gates.Num(); ++GateIndex)
		{
			const FTrafficGate& Gate = Director->Gates[GateIndex];
			const FString GateName = Gate.Stand.ToString().RightChop(11);
			if (Only.Num() > 0 && !Only.Contains(GateName))
			{
				continue;
			}
			++Checked;
			TArray<FString> Reasons;
			const AStand* Stand = Traffic->FindStand(Gate.Stand);
			const TArray<UAircraftTypeData*> Types = Director->GetGateTypes(GateIndex);
			FString TypeList;
			const UAircraftTypeData* Largest = nullptr;
			for (const UAircraftTypeData* Type : Types)
			{
				TypeList += (TypeList.IsEmpty() ? TEXT("") : TEXT(" ")) + TypeName(Type);
				Largest = !Largest || Type->WingspanM > Largest->WingspanM ? Type : Largest;
			}
			if (!Stand || !Largest)
			{
				++NoTypes;
				const FString Why = !Stand ? TEXT("its stand is not in the map") : TEXT("no type of the traffic mix fits it");
				UE_LOG(LogATC, Display, TEXT("CheckAllGates %s: FAIL, %s"), *GateName, *Why);
				Failed.Add(FString::Printf(TEXT("%s (%s)"), *GateName, *Why));
				continue;
			}

			// Arrival: its landing from every landing runway, planned over the network
			FString Arrival;
			int32 ArrivalsOk = 0, ArrivalsTried = 0;
			float WorstAlignDeg = 0.f;
			FString WorstAlignWhat;
			FString WorstAlignPts;
			bool bDiagnosed = false;
			const FTransform Park = Stand->GetParkingTransform();
			const FVector2D ParkForward = FVector2D(Park.GetRotation().GetForwardVector()).GetSafeNormal();
			for (const FString& End : LandingEnds)
			{
				const FGameplayTag RouteTag = ATrafficDirector::ForRunway(Gate.ArrivalRoute, End);
				if (!RouteTag.IsValid())
				{
					Arrival += FString::Printf(TEXT(" %s -"), *End);
					continue;
				}
				++ArrivalsTried;
				++ArrivalPlans;
				const int32 LeadInNow = UTrafficSubsystem::LeadInGoalsUsed;
				FString What;
				TArray<ATaxiRoute*> Routes = Traffic->PlanLandingRoutes(RouteTag, Largest, Gate.Stand, FName(*End), Director->TouchdownFromEndM.FindRef(End), false, &What);
				if (Routes.Num() > 0)
				{
					++ArrivalsOk;
					// How it lines up with its parking place: the last 10 m of the route against the stand's heading
					const ATaxiRoute* Own = Routes[0];
					const FVector Dir = Own->GetDirectionAt(FMath::Max(Own->GetLength() - 500.f, 0.f));
					const float AlignDeg = FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(float(FVector2D::DotProduct(FVector2D(Dir).GetSafeNormal(), ParkForward)), -1.f, 1.f)));
					if (AlignDeg > WorstAlignDeg)
					{
						// Where it ends and how it comes there: the heading 5, 15, 30 and 60 m before its end, against the stand's
						auto YawAt = [Own](float BackM) { return FVector2D(Own->GetDirectionAt(FMath::Max(Own->GetLength() - BackM * 100.f, 0.f))).GetSafeNormal(); };
						auto Deg = [](const FVector2D& V) { return FMath::RadiansToDegrees(FMath::Atan2(V.Y, V.X)); };
						const FVector RouteEnd = Own->GetLocationAt(Own->GetLength());
						WorstAlignWhat = FString::Printf(TEXT("from %s: ends %.1f m from the parking point (%.1f m beside its line); heading 5/15/30/60 m before the end %.0f/%.0f/%.0f/%.0f, stand %.0f"),
							*End, FVector::Dist2D(RouteEnd, Park.GetLocation()) / 100.0, FMath::Abs(FVector2D::CrossProduct(ParkForward, FVector2D(RouteEnd - Park.GetLocation()))) / 100.0,
							Deg(YawAt(5.f)), Deg(YawAt(15.f)), Deg(YawAt(30.f)), Deg(YawAt(60.f)), Deg(ParkForward));
						WorstAlignPts.Reset();
						for (const float Back : { 80.f, 60.f, 40.f, 20.f, 10.f, 0.f })
						{
							const FVector2D Rel(Own->GetLocationAt(FMath::Max(Own->GetLength() - Back * 100.f, 0.f)) - Park.GetLocation());
							WorstAlignPts += FString::Printf(TEXT(" %.0f:(%.1f,%.1f)"), Back, FVector2D::DotProduct(Rel, ParkForward) / 100.0, FVector2D::CrossProduct(ParkForward, Rel) / 100.0);
						}
					}
					WorstAlignDeg = FMath::Max(WorstAlignDeg, AlignDeg);
					Arrival += FString::Printf(TEXT(" %s ok%s"), *End, UTrafficSubsystem::LeadInGoalsUsed > LeadInNow ? TEXT(" (onto its lead-in line further on)") : TEXT(""));
				}
				else
				{
					++ArrivalFails;
					FString Diagnosis;
					if (!bDiagnosed)
					{
						// Why: would it find a way facing any way at its stand, or with a kink over 35 degrees?
						bDiagnosed = true;
						ATCTaxiPlanner::Diagnosis().bIgnoreGoalHeading = true;
						TArray<ATaxiRoute*> Facing = Traffic->PlanLandingRoutes(RouteTag, Largest, Gate.Stand, FName(*End), Director->TouchdownFromEndM.FindRef(End), false, nullptr);
						ATCTaxiPlanner::Diagnosis().bIgnoreGoalHeading = false;
						ATCTaxiPlanner::Diagnosis().bIgnoreKinks = true;
						TArray<ATaxiRoute*> Kinked = Facing.Num() > 0 ? TArray<ATaxiRoute*>() : Traffic->PlanLandingRoutes(RouteTag, Largest, Gate.Stand, FName(*End), Director->TouchdownFromEndM.FindRef(End), false, nullptr);
						ATCTaxiPlanner::Diagnosis().bIgnoreKinks = false;
						Diagnosis = Facing.Num() > 0 ? TEXT("; a way exists only arriving at its stand facing the wrong way")
							: Kinked.Num() > 0 ? TEXT("; a way exists only with a kink of more than 35 degrees") : TEXT("; no way even facing any way or with kinks");
						for (ATaxiRoute* Each : Facing)
						{
							Each->Destroy();
						}
						for (ATaxiRoute* Each : Kinked)
						{
							Each->Destroy();
						}
					}
					Arrival += FString::Printf(TEXT(" %s NO"), *End);
					Reasons.Add(FString::Printf(TEXT("no landing from %s: %s%s"), *End, *What, *Diagnosis));
				}
				for (ATaxiRoute* Each : Routes)
				{
					Each->Destroy();
				}
			}
			if (ArrivalsTried > 0 && ArrivalsOk == 0)
			{
				++NoArrival;
			}

			// Departure: to every departure runway with the pushback it takes; that pushback's swept area
			FString Departure;
			int32 DeparturesOk = 0;
			FString PushStatus;
			for (const FString& Runway : DepartureRunways)
			{
				const FGameplayTag RouteTag = ATrafficDirector::ForRunway(Gate.DepartureRoute, Runway);
				if (!RouteTag.IsValid())
				{
					Departure += FString::Printf(TEXT(" %s -"), *Runway);
					continue;
				}
				++DeparturePlans;
				const FPlannedDeparture Planned = Traffic->PlanDepartureFromStand(Stand, Stand->FindPushbackRoute(Gate.PushbackOption), RouteTag, Largest);
				if (Planned.Taxi)
				{
					++DeparturesOk;
					Departure += FString::Printf(TEXT(" %s ok"), *Runway);
				}
				else
				{
					++DepartureFails;
					Departure += FString::Printf(TEXT(" %s NO"), *Runway);
					Reasons.Add(FString::Printf(TEXT("no departure to %s"), *Runway));
				}
				if (Planned.Push && PushStatus.IsEmpty())
				{
					// A FAIL only for what stays there (buildings, jet bridges, masts). Vehicles, helicopters and aircraft there now
					// are the traffic of the moment, not the stand: a note (the pushback itself waits for them, ATrafficDirector::Depart)
					const FString Blocked = Director->CheckPushbackClearanceFor(Largest, Planned.Push, nullptr, 100.f, true);
					const FString Now = Blocked.IsEmpty() ? Director->CheckPushbackClearanceFor(Largest, Planned.Push, nullptr, 100.f) : FString();
					PushTrafficNow += Now.IsEmpty() ? 0 : 1;
					PushStatus = Blocked.IsEmpty() ? FString::Printf(TEXT("clear (%s)%s"), Planned.bOwnPush ? *FString::Printf(TEXT("planned, facing %s"), *Planned.Face) : TEXT("the stand's own"),
						Now.IsEmpty() ? TEXT("") : *FString::Printf(TEXT("; now in its way (traffic of the moment, not the stand): %s"), *Now))
						: FString::Printf(TEXT("BLOCKED: %s"), *Blocked);
					if (!Blocked.IsEmpty())
					{
						++PushBlocked;
						Reasons.Add(FString::Printf(TEXT("pushback: %s"), *Blocked));
					}
				}
				if (Planned.Taxi)
				{
					Planned.Taxi->Destroy();
				}
				if (Planned.bOwnPush && Planned.Push)
				{
					Planned.Push->Destroy();
				}
			}
			if (DeparturesOk == 0)
			{
				++NoDeparture;
			}
			if (PushStatus.IsEmpty())
			{
				PushStatus = TEXT("none (no pushback planned)");
			}

			// Parking: lined up with its arrival, the nose gear on a stop mark, room for wings, tail and engines
			int32 Marks = 0;
			const FTransform Parked = ParkedPose(World, Stand, Largest, &Marks);
			const bool bAligned = ArrivalsOk == 0 || WorstAlignDeg <= 5.f;
			if (!bAligned)
			{
				++Misaligned;
				Reasons.Add(FString::Printf(TEXT("its arrival meets the stand %.0f degrees off its heading"), WorstAlignDeg));
				UE_LOG(LogATC, Display, TEXT("CheckAllGates %s misaligned: arrival %s"), *Gate.Stand.ToString().RightChop(11), *WorstAlignWhat);
				{
					// Where it parks, the network's node of the stand and the route's last 80 m (m, map)
					const UTaxiGraphData* Net = UTaxiGraphData::ForWorld(World);
					const int32 StandNode = Net ? Net->FindStand(Gate.Stand.GetTagName()) : INDEX_NONE;
					const FVector2D Fwd(Stand->GetParkingTransform().GetRotation().GetForwardVector());
					FString Nodes;
					if (StandNode != INDEX_NONE)
					{
						const FVector2D Rel(Net->Nodes[StandNode].Location - Stand->GetParkingTransform().GetLocation());
						Nodes = FString::Printf(TEXT("node %.1f m ahead %.1f m beside;"), FVector2D::DotProduct(Rel, Fwd) / 100.0, FVector2D::CrossProduct(Fwd, Rel) / 100.0);
						for (const int32 E : Net->Nodes[StandNode].Edges)
						{
							const FTaxiGraphEdge& Edge = Net->Edges[E];
							Nodes += FString::Printf(TEXT(" edge kind %d shape %d %.0f m %d pts"), int32(Edge.Kind), int32(Edge.Shape), Edge.LengthCm / 100.0, Edge.Points.Num());
						}
					}
					const FVector Here = Stand->GetParkingTransform().GetLocation();
					UE_LOG(LogATC, Display, TEXT("CheckAllGates %s parks at %.0f %.0f m; %s route m before the end (ahead, beside):%s"), *Gate.Stand.ToString().RightChop(11),
						Here.X / 100.0, Here.Y / 100.0, *Nodes, *WorstAlignPts);
				}
			}
			FString Room = TEXT("ok");
			{
				// Buildings, masts and the like (not its fuselage: the jet bridge docks there); the first pose high above, so
				// nothing counts as already touching
				TArray<FTransform> Poses = { FTransform(Parked.GetRotation(), Parked.GetLocation() + FVector(0.0, 0.0, 1.0e6)), Parked };
				FGroundObstacleHit Hit;
				if (UGroundObstacleSubsystem::FindStaticInSweep(World, Largest, Poses, 0.f, nullptr, Hit, true))
				{
					Room = FString::Printf(TEXT("its %s touches %s"), *Hit.Part, *Hit.What);
				}
				// The largest type of every neighbouring gate parked there too
				for (int32 Other = 0; Other < Director->Gates.Num() && Room == TEXT("ok"); ++Other)
				{
					const AStand* OtherStand = Other != GateIndex ? Traffic->FindStand(Director->Gates[Other].Stand) : nullptr;
					if (!OtherStand || FVector::Dist2D(OtherStand->GetActorLocation(), Stand->GetActorLocation()) > 12000.f)
					{
						continue;
					}
					const UAircraftTypeData* OtherLargest = nullptr;
					for (const UAircraftTypeData* Type : Director->GetGateTypes(Other))
					{
						OtherLargest = !OtherLargest || Type->WingspanM > OtherLargest->WingspanM ? Type : OtherLargest;
					}
					FString Parts;
					const float Gap = OtherLargest ? BodyGapCm(Largest, Parked, OtherLargest, ParkedPose(World, OtherStand, OtherLargest), Parts) : BIG_NUMBER;
					if (Gap < 0.f)
					{
						Room = FString::Printf(TEXT("overlaps a %s on %s (%s, %.1f m)"), *TypeName(OtherLargest), *Director->Gates[Other].Stand.ToString().RightChop(11), *Parts, Gap / 100.f);
					}
				}
			}
			if (Room != TEXT("ok"))
			{
				++NoRoom;
				Reasons.Add(FString::Printf(TEXT("parked: %s"), *Room));
			}

			const bool bGood = Reasons.Num() == 0;
			AllGood += bGood ? 1 : 0;
			UE_LOG(LogATC, Display, TEXT("CheckAllGates %s (%s%s) types %s; checked as %s | arrival%s | departure%s | pushback %s | parking: aligned within %.1f deg, %s | room: %s | %s%s"),
				*GateName, Gate.bWideBody ? TEXT("wide") : TEXT("narrow"), Director->IsCargoGate(GateIndex) ? TEXT(", cargo") : TEXT(""), *TypeList, *TypeName(Largest),
				*Arrival, *Departure, *PushStatus, WorstAlignDeg, Marks > 0 ? *FString::Printf(TEXT("%d stop marks"), Marks) : TEXT("no stop marks (main gear on the parking point)"),
				*Room, bGood ? TEXT("OK") : TEXT("FAIL: "), *FString::Join(Reasons, TEXT("; ")));
			if (!bGood)
			{
				Failed.Add(FString::Printf(TEXT("%s (%s)"), *GateName, *FString::Join(Reasons, TEXT("; "))));
			}
		}
		UE_LOG(LogATC, Display, TEXT("CheckAllGates: %d gates, %d OK; without a fitting type %d, without any landing %d, without any departure %d, pushback blocked %d (and %d with traffic of the moment in its way, not counted), arrival misaligned %d, no room parked %d; landings %d planned / %d failed, departures %d planned / %d failed; %d found only onto the lead-in line further on; %.1f s"),
			Checked, AllGood, NoTypes, NoArrival, NoDeparture, PushBlocked, PushTrafficNow, Misaligned, NoRoom, ArrivalPlans, ArrivalFails, DeparturePlans, DepartureFails,
			UTrafficSubsystem::LeadInGoalsUsed - LeadInBefore, FPlatformTime::Seconds() - Start);
		for (const FString& Each : Failed)
		{
			UE_LOG(LogATC, Display, TEXT("CheckAllGates failed: %s"), *Each);
		}
	}

	FAutoConsoleCommandWithWorldAndArgs CheckAllGatesCommand(TEXT("ATC.CheckAllGates"),
		TEXT("ATC.CheckAllGates [<gate>+<gate> | all] [land=36R+36C] [dep=09+18C]: every gate checked for the largest type that may come there: its landing from 27, 06, 18C and 18R (or land=), its departure to 24, 36L, 36C and 18L (or dep=), the pushback's swept area, how the arrival lines up with the stand, room parked; the reason when one fails"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CheckAllGates));
}
