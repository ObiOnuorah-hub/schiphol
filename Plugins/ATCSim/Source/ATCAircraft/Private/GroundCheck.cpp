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
#include "TaxiRoute.h"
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
		/** Lines logged per kind (each kind at most 15). */
		TMap<FString, int32> Logged;
		/** Runway occupancy of a landing: from touchdown until its whole body is off the runway strip (s). */
		FTally RunwayTimes;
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
			}
			else if (Seen.TouchdownAt >= 0.f && Seen.TouchdownAt < BIG_NUMBER && !Aircraft->IsGoingAround())
			{
				bool bOver = false;
				for (const FTaxiGraphRunway& Runway : Graph ? Graph->Runways : TArray<FTaxiGraphRunway>())
				{
					bOver |= ATrafficDirector::IsOverRunway(Aircraft, Runway);
				}
				if (!bOver)
				{
					const float Occupied = Now - Seen.TouchdownAt;
					Check.RunwayTimes.Add(Occupied);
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
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: taxiing: %d hard brakings, %d hard pull-aways (over 1.5 m/s2), %d shakes while standing"), Check.HardBrakes, Check.HardPulls, Check.Shakes);
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: runway conflicts: %d%s%s"), Check.Conflicts.Num(), Check.Conflicts.Num() ? TEXT(": ") : TEXT(""),
				*FString::Join(Check.Conflicts.Array(), TEXT("; ")));
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: landings on the runway after touchdown (s): %s"), *Check.RunwayTimes.Text());
			UE_LOG(LogATC, Display, TEXT("ATC.GroundCheck: waits at a stop bar (s): %s; over 4 minutes: %d"), *Check.Waits.Text(), Check.LongWaits);
		}));
}
