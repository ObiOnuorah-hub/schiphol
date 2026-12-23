// ATC.GroundCheck: measures how realistically the aircraft stop and go on the ground (16-12-2026, the user's spec
// "realistic aircraft stopping & runway crossing"): the nose gear on the stand's painted stop mark, the nose at a holding
// point's stop line, hard braking or pulling away while taxiing, shaking while standing still, two aircraft on one runway
// while one of them is fast, and long waits at a stop bar.
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCUnits.h"
#include "PushbackControllerComponent.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "EngineUtils.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace
{
	/** Running sum of a measurement: how many, mean of the size, the biggest. */
	struct FTally
	{
		int32 Count = 0;
		double SumAbs = 0.0;
		float Max = 0.f;
		void Add(float Value)
		{
			++Count;
			SumAbs += FMath::Abs(Value);
			Max = FMath::Abs(Value) > FMath::Abs(Max) ? Value : Max;
		}
		FString Text(float Scale = 1.f) const
		{
			return Count ? FString::Printf(TEXT("%d, mean %.2f, worst %.2f"), Count, SumAbs / Count / Scale, Max / Scale) : TEXT("none");
		}
	};

	/** What it remembers of one aircraft between two samples. */
	struct FSeen
	{
		float Speed = 0.f;
		FVector Location = FVector::ZeroVector;
		float Yaw = 0.f;
		ETaxiState State = ETaxiState::Idle;
		FString WaitingAt;
		float WaitSince = 0.f;
		float Time = 0.f;
		bool bTaxiing = false;
		/** Landing: when it touched down (-1: not yet), and whether its time on the runway was counted. */
		float TouchdownAt = -1.f;
		/** Phase 3 (B6): the runway it landed on ("06"), and when its body was off that one (runway occupancy; -1: not yet). */
		FString LandedOn;
		float OffLandingRunwayAt = -1.f;
		/** Phase 3 (B6): the slow-vacate line logged (once per landing). */
		bool bVacateLogged = false;
		/** Another runway it was over before it was off every runway (crossing it, or a taxiway close to it). */
		FString AlsoOver;
		bool bParkMeasured = false;
		TSet<FString> HoldsMeasured;
		bool bValid = false;
	};

	struct FGroundCheck
	{
		FTimerHandle Timer;
		float Interval = 0.25f;
		int32 Samples = 0;
		TMap<FName, FSeen> Seen;
		/** Nose gear past (+) or short of (-) its stop mark (m), per type; stands without marks. */
		TMap<FString, FTally> Parking;
		int32 ParkedWithoutMarks = 0;
		/** Main gear past (+) or short of (-) its holding stop (m): the nose past the stop line. */
		FTally Holds;
		int32 HardBrakes = 0, HardPulls = 0, Shakes = 0;
		/** Of HardBrakes: aircraft of aerodrome code A/B (light general aviation; ICAO wingspan classes, no new limit). */
		int32 HardBrakesSmall = 0;
		/** Phase 3: who (callsign and type), so a count can be put down to someone (the lines are cut off after 15). */
		TMap<FString, int32> HardBrakesBy, HardPullsBy;
		/** Lines logged per kind (each kind at most 15). */
		TMap<FString, int32> Logged;
		/** From touchdown until its whole body is off every runway (s): as the audit measured it (crossings of other runways count). */
		FTally RunwayTimes;
		/** Phase 3 (B6): runway occupancy, from touchdown until its whole body is off the runway it landed on (s). */
		FTally LandingRunwayTimes;
		/** Phase 3 (B6): per type, touchdown speed (kt), time to 60 kt, to the turn-off, turn-off speed (kt), touchdown to exit (m). */
		struct FRollout { FTally Occupied, TouchdownKt, To60, ToTurnOff, TurnOffKt, ToExitM; };
		TMap<FString, FRollout> Rollouts;
		/** Two on one runway while one of them is fast, or one on it with a landing under 1 km out. */
		TSet<FString> Conflicts;
		FTally Waits;
		int32 LongWaits = 0;
	};
	FGroundCheck Check;

	void LogOnce(const FString& Kind, const FString& Text)
	{
		if (Check.Logged.FindOrAdd(Kind)++ < 15)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: %s"), *Text);
		}
	}

	bool IsMoving(const AATCAircraft* Aircraft)
	{
		return Aircraft->Movement->Speed > 1.f;
	}

	/** On its own wheels in a taxi (not landing, taking off or behind a tug). */
	bool IsTaxiing(const AATCAircraft* Aircraft)
	{
		const EPushbackState Push = Aircraft->PushbackController->GetState();
		return !Aircraft->IsLanding() && !Aircraft->IsTakingOff() && !Aircraft->IsGoingAround()
			&& (Push == EPushbackState::Parked || Push == EPushbackState::Completed)
			&& (Aircraft->TaxiController->GetState() == ETaxiState::Taxiing || Aircraft->TaxiController->GetState() == ETaxiState::Braking
				|| Aircraft->TaxiController->GetState() == ETaxiState::Holding);
	}

	void MeasureParking(const UTaxiGraphData* Graph, const AATCAircraft* Aircraft)
	{
		const UAircraftTypeData* Type = Aircraft->AircraftType;
		if (!Type)
		{
			return;
		}
		// Seen from its nose gear (a wheelbase ahead of the origin, the main gear)
		const FVector Forward = Aircraft->GetActorForwardVector();
		const TArray<float> Marks = Graph ? Graph->FindStopMarks(Aircraft->GetActorLocation() + Forward * Type->GetWheelbaseCm(), Forward) : TArray<float>();
		const float NoseGear = 0.f;
		if (Marks.Num() == 0)
		{
			++Check.ParkedWithoutMarks;
			return;
		}
		int32 Best = 0;
		for (int32 Index = 1; Index < Marks.Num(); ++Index)
		{
			Best = FMath::Abs(Marks[Index] - NoseGear) < FMath::Abs(Marks[Best] - NoseGear) ? Index : Best;
		}
		const float Error = NoseGear - Marks[Best];
		const FString TypeName = Type->GetName().Replace(TEXT("DA_AircraftType_"), TEXT(""));
		Check.Parking.FindOrAdd(TypeName).Add(Error / 100.f);
		if (FMath::Abs(Error) > 30.f)
		{
			LogOnce(TEXT("parking"), FString::Printf(TEXT("%s (%s) parked with its nose gear %.2f m %s mark %d of %d at %s"), *Aircraft->Identity->Callsign.ToString(), *TypeName,
				FMath::Abs(Error) / 100.f, Error > 0.f ? TEXT("past") : TEXT("short of"), Best + 1, Marks.Num(), *GetNameSafe(Aircraft->Identity->Stand)));
		}
	}

	void Sample(TWeakObjectPtr<UWorld> WeakWorld)
	{
		UWorld* World = WeakWorld.Get();
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
		if (!Traffic)
		{
			return;
		}
		++Check.Samples;
		const float Now = World->GetTimeSeconds();
		TArray<const AATCAircraft*> All;
		for (AActor* Actor : Traffic->GetAllAircraft())
		{
			if (const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor))
			{
				All.Add(Aircraft);
			}
		}
		for (const AATCAircraft* Aircraft : All)
		{
			const FName Callsign = Aircraft->Identity->Callsign;
			FSeen& Seen = Check.Seen.FindOrAdd(Callsign);
			const float Speed = Aircraft->Movement->Speed;
			const ETaxiState State = Aircraft->TaxiController->GetState();
			const FVector Location = Aircraft->GetActorLocation();
			const float Yaw = Aircraft->GetActorRotation().Yaw;

			const bool bTaxiing = IsTaxiing(Aircraft);
			const float Dt = Now - Seen.Time;
			if (Seen.bValid && bTaxiing && Seen.bTaxiing && Dt > 0.05f && FMath::Max(Speed, Seen.Speed) < 25.f * ATCUnits::KnotsToCms)
			{
				// Braking or pulling away harder than 1.5 m/s2 at taxi speeds (a firm but normal taxi stop is under 1 m/s2)
				const float Change = (Speed - Seen.Speed) / Dt;
				if (Change < -150.f)
				{
					++Check.HardBrakes;
					Check.HardBrakesSmall += Aircraft->AircraftType && Aircraft->AircraftType->AerodromeCode <= EAerodromeCode::B ? 1 : 0;
					++Check.HardBrakesBy.FindOrAdd(Callsign.ToString() + TEXT(" ") + (Aircraft->AircraftType ? Aircraft->AircraftType->GetName().Replace(TEXT("DA_AircraftType_"), TEXT("")) : FString(TEXT("?"))));
					// What it stops for: the traffic ahead, or the end of its reservation (and who holds the next piece)
					AActor* Ahead = nullptr;
					AActor* Holder = nullptr;
					float TrafficRoom = BIG_NUMBER, ReservedRoom = BIG_NUMBER;
					Aircraft->TaxiController->GetStopReason(Ahead, TrafficRoom, Holder, ReservedRoom);
					auto Who = [](AActor* Actor)
					{
						const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
						return Other ? Other->Identity->Callsign.ToString() : GetNameSafe(Actor);
					};
					auto Meters = [](float Cm) { return Cm < BIG_NUMBER ? FString::Printf(TEXT("%.1f"), Cm / 100.f) : FString(TEXT("-")); };
					LogOnce(TEXT("braking"), FString::Printf(TEXT("%s brakes %.1f m/s2 from %.0f kt at (%.0f, %.0f) m; traffic %s room %s m, reservation room %s m (next piece %s)"),
						*Callsign.ToString(), -Change / 100.f, Seen.Speed / ATCUnits::KnotsToCms, Location.X / 100.f, Location.Y / 100.f,
						*Who(Ahead), *Meters(TrafficRoom), *Meters(ReservedRoom), *Who(Holder)));
				}
				else if (Change > 150.f)
				{
					++Check.HardPulls;
					++Check.HardPullsBy.FindOrAdd(Callsign.ToString() + TEXT(" ") + (Aircraft->AircraftType ? Aircraft->AircraftType->GetName().Replace(TEXT("DA_AircraftType_"), TEXT("")) : FString(TEXT("?"))));
					LogOnce(TEXT("pulling"), FString::Printf(TEXT("%s pulls away %.1f m/s2 at %.0f kt at (%.0f, %.0f) m"), *Callsign.ToString(), Change / 100.f, Speed / ATCUnits::KnotsToCms,
						Location.X / 100.f, Location.Y / 100.f));
				}
				// Shaking while it stands: moved or turned while its speed stayed zero
				if (Speed < 1.f && Seen.Speed < 1.f && (FVector::Dist2D(Location, Seen.Location) > 3.f || FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, Seen.Yaw)) > 0.2f))
				{
					++Check.Shakes;
					LogOnce(TEXT("shaking"), FString::Printf(TEXT("%s shakes while standing: %.0f cm, %.2f deg"), *Callsign.ToString(), FVector::Dist2D(Location, Seen.Location),
						FMath::FindDeltaAngleDegrees(Yaw, Seen.Yaw)));
				}
			}

			// At a stop bar: where the nose stopped, how long it waits
			const FString WaitingAt = Aircraft->TaxiController->GetWaitingStopName();
			if (!WaitingAt.IsEmpty() && Speed < 1.f && !Seen.HoldsMeasured.Contains(WaitingAt))
			{
				Seen.HoldsMeasured.Add(WaitingAt);
				const ATaxiRoute* Route = Aircraft->TaxiController->Route.Get();
				const FTaxiStop* Stop = nullptr;
				static const TArray<FTaxiStop> NoStops;
				for (const FTaxiStop& Each : Route ? Route->GetAllStops() : NoStops)
				{
					if (Each.Name.ToString() == WaitingAt && (!Stop || FMath::Abs(Each.Distance - Aircraft->Movement->Distance) < FMath::Abs(Stop->Distance - Aircraft->Movement->Distance)))
					{
						Stop = &Each;
					}
				}
				if (Stop && Route && Aircraft->Movement->Path == Route->Spline)
				{
					const float Error = Aircraft->Movement->Distance - Stop->Distance;
					Check.Holds.Add(Error / 100.f);
					if (Error > 50.f)
					{
						LogOnce(TEXT("hold"), FString::Printf(TEXT("%s stopped %.2f m past %s"), *Callsign.ToString(), Error / 100.f, *WaitingAt));
					}
				}
			}
			if (WaitingAt != Seen.WaitingAt)
			{
				if (!Seen.WaitingAt.IsEmpty())
				{
					const float Waited = Now - Seen.WaitSince;
					Check.Waits.Add(Waited);
					if (Waited > 240.f)
					{
						++Check.LongWaits;
						LogOnce(TEXT("wait"), FString::Printf(TEXT("%s waited %.0f s at %s"), *Callsign.ToString(), Waited, *Seen.WaitingAt));
					}
				}
				Seen.WaitSince = Now;
			}
			Seen.WaitingAt = WaitingAt;

			// On its stand: the nose gear on its stop mark (arrived over an arrival route, or parked from the start)
			const ATaxiRoute* Route = Aircraft->TaxiController->Route.Get();
			const bool bArrived = State == ETaxiState::Arrived && Route && Route->RouteTag.ToString().Contains(TEXT(".Arr"));
			const bool bParked = !Seen.bValid && State == ETaxiState::Idle && Aircraft->PushbackController->GetState() == EPushbackState::Parked
				&& !Aircraft->IsLanding() && Speed < 1.f;
			if (!Seen.bParkMeasured && Speed < 1.f && (bArrived || bParked))
			{
				Seen.bParkMeasured = true;
				MeasureParking(Graph, Aircraft);
			}
			if (State != ETaxiState::Arrived && State != ETaxiState::Idle)
			{
				Seen.bParkMeasured = false;
			}

			// A landing: from touchdown until its whole body is off the runway strip
			if (Aircraft->IsOnRunway() && Seen.TouchdownAt < 0.f)
			{
				Seen.TouchdownAt = Now;
				Seen.OffLandingRunwayAt = -1.f;
				Seen.AlsoOver.Reset();
				const FString Tag = Aircraft->GetLandingRoute() ? Aircraft->GetLandingRoute()->RouteTag.ToString() : FString();
				const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				Seen.LandedOn = Arr != INDEX_NONE ? Tag.Mid(Arr + 4) : FString();
			}
			else if (Seen.TouchdownAt >= 0.f && Seen.TouchdownAt < BIG_NUMBER && !Aircraft->IsGoingAround())
			{
				bool bOver = false;
				FString OverWhich;
				for (const FTaxiGraphRunway& Runway : Graph ? Graph->Runways : TArray<FTaxiGraphRunway>())
				{
					const bool bThis = ATrafficDirector::IsOverRunway(Aircraft, Runway);
					bOver |= bThis;
					const bool bLandedOn = Runway.EndA.ToString() == Seen.LandedOn || Runway.EndB.ToString() == Seen.LandedOn;
					if (bThis && !bLandedOn)
					{
						OverWhich = Runway.EndA.ToString() + TEXT("/") + Runway.EndB.ToString();
					}
					// Off the runway it landed on: its runway occupancy
					if (bLandedOn && !bThis && Seen.OffLandingRunwayAt < 0.f)
					{
						Seen.OffLandingRunwayAt = Now;
						Check.LandingRunwayTimes.Add(Now - Seen.TouchdownAt);
					}
				}
				// Phase 3 (B6) diagnosis: off the rollout (turned off) 20 s ago but still over its own runway: how fast, how far out,
				// what it waits for (once per landing)
				const float SinceTurnOff = Now - Seen.TouchdownAt - (Aircraft->RolloutStats.TurnOffAt - Aircraft->RolloutStats.TouchdownAt);
				if (!Aircraft->IsLanding() && Seen.OffLandingRunwayAt < 0.f && Graph && !Seen.bVacateLogged && Aircraft->RolloutStats.TurnOffAt >= 0.f && SinceTurnOff >= 20.f)
				{
					Seen.bVacateLogged = true;
					AActor* Ahead = nullptr;
					AActor* Claim = nullptr;
					float TrafficRoom = BIG_NUMBER, ClaimRoom = BIG_NUMBER;
					Aircraft->TaxiController->GetStopReason(Ahead, TrafficRoom, Claim, ClaimRoom);
					const AATCAircraft* TrafficPlane = Cast<AATCAircraft>(Ahead);
					const AATCAircraft* ClaimPlane = Cast<AATCAircraft>(Claim);
					for (const FTaxiGraphRunway& Runway : Graph->Runways)
					{
						if (Runway.EndA.ToString() == Seen.LandedOn || Runway.EndB.ToString() == Seen.LandedOn)
						{
							const FVector2D Along = FVector2D(Runway.B - Runway.A).GetSafeNormal();
							const float Out = float(FMath::Abs((FVector2D(Location) - FVector2D(Runway.A)) ^ Along)) / 100.f;
							UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: slow vacate %s (%s): turned off %.0f s ago, still over %s: %.0f kt, centre %.0f m from the centreline (half width %.0f m), taxi state %d, heading off the runway %.0f deg, %.0f m along its route; traffic ahead %s (%.0f m), reservation held by %s (%.0f m)"),
								*Callsign.ToString(), Aircraft->AircraftType ? *Aircraft->AircraftType->GetName() : TEXT("?"), SinceTurnOff, *Seen.LandedOn, Speed / ATCUnits::KnotsToCms,
								Out, Runway.HalfWidthCm / 100.f, int32(Aircraft->TaxiController->GetState()),
								FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(float(FVector2D(Aircraft->GetActorForwardVector()) ^ Along), -1.f, 1.f))),
								Aircraft->Movement->Distance / 100.f, TrafficPlane ? *TrafficPlane->Identity->Callsign.ToString() : Ahead ? *Ahead->GetName() : TEXT("none"),
								TrafficRoom < BIG_NUMBER ? TrafficRoom / 100.f : -1.f, ClaimPlane ? *ClaimPlane->Identity->Callsign.ToString() : Claim ? *Claim->GetName() : TEXT("none"),
								ClaimRoom < BIG_NUMBER ? ClaimRoom / 100.f : -1.f);
						}
					}
				}
				if (bOver && !OverWhich.IsEmpty() && Seen.AlsoOver.IsEmpty())
				{
					Seen.AlsoOver = OverWhich;
				}
				if (!bOver)
				{
					const float Occupied = Now - Seen.TouchdownAt;
					const float OnOwn = Seen.OffLandingRunwayAt >= 0.f ? Seen.OffLandingRunwayAt - Seen.TouchdownAt : Occupied;
					Check.RunwayTimes.Add(Occupied);
					// Phase 3 (B6): the rollout, per type
					const FRolloutStats& Roll = Aircraft->RolloutStats;
					FGroundCheck::FRollout& PerType = Check.Rollouts.FindOrAdd(Aircraft->AircraftType ? Aircraft->AircraftType->GetName() : TEXT("?"));
					PerType.Occupied.Add(OnOwn);
					if (Roll.TouchdownAt >= 0.f)
					{
						PerType.TouchdownKt.Add(Roll.TouchdownKt);
						PerType.ToExitM.Add(Roll.ToExitM);
						if (Roll.At60Kt >= 0.f)
						{
							PerType.To60.Add(Roll.At60Kt - Roll.TouchdownAt);
						}
						if (Roll.TurnOffAt >= 0.f)
						{
							PerType.ToTurnOff.Add(Roll.TurnOffAt - Roll.TouchdownAt);
							PerType.TurnOffKt.Add(Roll.TurnOffKt);
						}
						UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: rollout %s (%s) on %s: touchdown %.0f kt, 80 kt after %.0f s, 60 kt after %.0f s, turn-off after %.0f s at %.0f kt, exit %.0f m after touchdown, off its runway after %.0f s, off every runway after %.0f s, braking x%.2f"),
							*Callsign.ToString(), Aircraft->AircraftType ? *Aircraft->AircraftType->GetName() : TEXT("?"),
							*(Seen.LandedOn + (Seen.AlsoOver.IsEmpty() ? FString() : TEXT(" (then over ") + Seen.AlsoOver + TEXT(")"))), Roll.TouchdownKt,
							Roll.At80Kt >= 0.f ? Roll.At80Kt - Roll.TouchdownAt : -1.f, Roll.At60Kt >= 0.f ? Roll.At60Kt - Roll.TouchdownAt : -1.f,
							Roll.TurnOffAt >= 0.f ? Roll.TurnOffAt - Roll.TouchdownAt : -1.f, Roll.TurnOffKt, Roll.ToExitM, OnOwn, Occupied, Roll.BrakingFactor);
					}
					if (Occupied > 75.f)
					{
						LogOnce(TEXT("rot"), FString::Printf(TEXT("%s (%s) was %.0f s on the runway after touchdown, off at (%.0f, %.0f) m"), *Callsign.ToString(),
							Aircraft->AircraftType ? *Aircraft->AircraftType->GetName() : TEXT("?"), Occupied, Location.X / 100.f, Location.Y / 100.f));
					}
					Seen.TouchdownAt = BIG_NUMBER;
				}
			}

			Seen.Time = Now;
			Seen.bTaxiing = bTaxiing;
			Seen.Speed = Speed;
			Seen.Location = Location;
			Seen.Yaw = Yaw;
			Seen.State = State;
			Seen.bValid = true;
		}

		// Runway conflicts
		for (const FTaxiGraphRunway& Runway : Graph ? Graph->Runways : TArray<FTaxiGraphRunway>())
		{
			TArray<const AATCAircraft*> On;
			for (const AATCAircraft* Aircraft : All)
			{
				if (!Aircraft->IsGoingAround() && ATrafficDirector::IsOverRunway(Aircraft, Runway))
				{
					On.Add(Aircraft);
				}
			}
			for (int32 I = 0; I < On.Num(); ++I)
			{
				for (int32 J = I + 1; J < On.Num(); ++J)
				{
					const bool bFast = On[I]->Movement->Speed > 30.f * ATCUnits::KnotsToCms || On[J]->Movement->Speed > 30.f * ATCUnits::KnotsToCms
						|| On[I]->IsTakingOff() || On[J]->IsTakingOff();
					const FString A = On[I]->Identity->Callsign.ToString(), B = On[J]->Identity->Callsign.ToString();
					const FString Key = Runway.Ref.ToString() + TEXT(" ") + (A < B ? A + TEXT(" ") + B : B + TEXT(" ") + A);
					if (bFast && !Check.Conflicts.Contains(Key))
					{
						Check.Conflicts.Add(Key);
						// Phase 3: how far apart along the runway, for the report (a crossing behind a landing that rolls away counts too)
						const FVector2D Along = FVector2D(Runway.B - Runway.A).GetSafeNormal();
						const float Apart = float(FMath::Abs((FVector2D(On[I]->GetActorLocation() - On[J]->GetActorLocation())) | Along)) / 100.f;
						LogOnce(TEXT("runway"), FString::Printf(TEXT("runway %s, %.0f m apart along it:"), *Runway.Ref.ToString(), Apart));
						LogOnce(TEXT("runway"), FString::Printf(TEXT("runway %s: %s (%.0f kt) and %s (%.0f kt) on it together"), *Runway.Ref.ToString(), *A, On[I]->Movement->Speed / ATCUnits::KnotsToCms,
							*B, On[J]->Movement->Speed / ATCUnits::KnotsToCms));
					}
				}
			}
			// One on it while a landing for it is under 1 km out
			for (const AATCAircraft* Landing : All)
			{
				const ATaxiRoute* Route = Landing->IsLanding() && !Landing->IsOnRunway() && !Landing->IsGoingAround() ? Landing->GetLandingRoute() : nullptr;
				const FString Tag = Route ? Route->RouteTag.ToString() : FString();
				const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				const FString End = Arr != INDEX_NONE ? Tag.Mid(Arr + 4) : FString();
				if (End.IsEmpty() || (Runway.EndA.ToString() != End && Runway.EndB.ToString() != End) || Landing->GetLandingToGoM() > 1000.f)
				{
					continue;
				}
				for (const AATCAircraft* Aircraft : On)
				{
					const FString Key = Runway.Ref.ToString() + TEXT(" final ") + Landing->Identity->Callsign.ToString() + TEXT(" ") + Aircraft->Identity->Callsign.ToString();
					if (Aircraft != Landing && !Check.Conflicts.Contains(Key))
					{
						Check.Conflicts.Add(Key);
						LogOnce(TEXT("runway"), FString::Printf(TEXT("runway %s: %s on it while %s is %.0f m out on final"), *Runway.Ref.ToString(), *Aircraft->Identity->Callsign.ToString(),
							*Landing->Identity->Callsign.ToString(), Landing->GetLandingToGoM()));
					}
				}
			}
		}
	}

	FAutoConsoleCommandWithWorldAndArgs GroundCheckCommand(TEXT("ATC.GroundCheck"),
		TEXT("ATC.GroundCheck [start | stop]: nose gear on the stand's stop mark, nose at the holding stop line, hard braking, shaking while standing, runway conflicts, long waits; without arguments the result so far"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (!World)
			{
				return;
			}
			if (Args.Num() > 0)
			{
				World->GetTimerManager().ClearTimer(Check.Timer);
				Check = FGroundCheck();
				if (Args[0] == TEXT("start"))
				{
					World->GetTimerManager().SetTimer(Check.Timer, FTimerDelegate::CreateStatic(&Sample, TWeakObjectPtr<UWorld>(World)), Check.Interval, true);
					UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: measuring every %.2f s"), Check.Interval);
				}
				return;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: %d samples (%.0f s)"), Check.Samples, Check.Samples * Check.Interval);
			FTally AllParking;
			for (const TPair<FString, FTally>& Pair : Check.Parking)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck:   parked %-5s nose gear to its mark (m): %s"), *Pair.Key, *Pair.Value.Text());
				AllParking.Count += Pair.Value.Count;
				AllParking.SumAbs += Pair.Value.SumAbs;
				AllParking.Max = FMath::Abs(Pair.Value.Max) > FMath::Abs(AllParking.Max) ? Pair.Value.Max : AllParking.Max;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: parked on a stop mark (m): %s; on a stand without marks: %d"), *AllParking.Text(), Check.ParkedWithoutMarks);
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: at a stop bar, past (+) its stop (m): %s"), *Check.Holds.Text());
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: taxiing: %d hard brakings (airliners and code C+ %d, light aircraft code A/B %d), %d hard pull-aways (over 1.5 m/s2), %d shakes while standing"),
				Check.HardBrakes, Check.HardBrakes - Check.HardBrakesSmall, Check.HardBrakesSmall, Check.HardPulls, Check.Shakes);
			for (const TPair<const TCHAR*, const TMap<FString, int32>*>& By : { TPair<const TCHAR*, const TMap<FString, int32>*>(TEXT("hard brakings"), &Check.HardBrakesBy), TPair<const TCHAR*, const TMap<FString, int32>*>(TEXT("hard pull-aways"), &Check.HardPullsBy) })
			{
				TArray<TPair<FString, int32>> Sorted;
				for (const TPair<FString, int32>& Each : *By.Value)
				{
					Sorted.Emplace(Each.Key, Each.Value);
				}
				Sorted.Sort([](const TPair<FString, int32>& A, const TPair<FString, int32>& B) { return A.Value > B.Value; });
				FString Text;
				for (int32 Index = 0; Index < FMath::Min(Sorted.Num(), 12); ++Index)
				{
					Text += FString::Printf(TEXT("%s%s %d"), Index > 0 ? TEXT(", ") : TEXT(""), *Sorted[Index].Key, Sorted[Index].Value);
				}
				UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: %s by: %s"), By.Key, Text.IsEmpty() ? TEXT("none") : *Text);
			}
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: runway conflicts: %d%s%s"), Check.Conflicts.Num(), Check.Conflicts.Num() ? TEXT(": ") : TEXT(""),
				*FString::Join(Check.Conflicts.Array(), TEXT("; ")));
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: landings on the runway after touchdown (s): %s"), *Check.RunwayTimes.Text());
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: runway occupancy, touchdown until off the runway it landed on (s): %s"), *Check.LandingRunwayTimes.Text());
			for (const TPair<FString, FGroundCheck::FRollout>& Pair : Check.Rollouts)
			{
				UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck:   rollout %-6s occupancy (s) %s | touchdown (kt) %s | to 60 kt (s) %s | to turn-off (s) %s | turn-off (kt) %s | to exit (m) %s"),
					*Pair.Key, *Pair.Value.Occupied.Text(), *Pair.Value.TouchdownKt.Text(), *Pair.Value.To60.Text(), *Pair.Value.ToTurnOff.Text(),
					*Pair.Value.TurnOffKt.Text(), *Pair.Value.ToExitM.Text());
			}
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: waits at a stop bar (s): %s; over 4 minutes: %d"), *Check.Waits.Text(), Check.LongWaits);
			// Phase 2: crossings (B5), steering and turns (B9)
			for (TActorIterator<ATrafficDirector> It(World); It; ++It)
			{
				const ATrafficDirector::FCrossingStats& Cross = It->GetCrossingStats();
				TArray<FString> Reasons;
				for (const TPair<FString, int32>& Pair : Cross.Reasons)
				{
					Reasons.Add(FString::Printf(TEXT("%s %d"), *Pair.Key, Pair.Value));
				}
				UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: runway crossings cleared: %d, %d waited, mean %.0f s, worst %.0f s (%s), over 4 minutes %d; %d crossed while another crossed elsewhere; gap requests %d (arrivals moved %d, delayed %d), for general aviation %d; wait reasons: %s"),
					Cross.Cleared, Cross.Waited, Cross.Cleared ? Cross.WaitSum / Cross.Cleared : 0.0, Cross.WaitMax, *Cross.WaitMaxWho, Cross.Over4Min, Cross.AtOnce,
					Cross.GapRequests, Cross.ArrivalsMoved, Cross.ArrivalsDelayed, Cross.GAGapRequests, *FString::Join(Reasons, TEXT(", ")));
				break;
			}
			const UAircraftMovementComponent::FSteerStats& Steer = UAircraftMovementComponent::SteerStats();
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: nose wheel steering: at most %.0f %% of a type's limit (%.0f deg, %s); %.1f s past the limit"), 100.f * Steer.MaxShare,
				Steer.MaxDeg, Steer.Worst.IsEmpty() ? TEXT("-") : *Steer.Worst, Steer.SecondsOver);
			const ATCTaxiPlanner::FTurnCount& Turns = ATCTaxiPlanner::TurnCount();
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: planned routes smoothed on the type's normal turn %d, on its steering limit %d; not used (a bend too tight for the type) %d"),
				Turns.Preferred, Turns.Least, Turns.Rejected);
		}));
}
