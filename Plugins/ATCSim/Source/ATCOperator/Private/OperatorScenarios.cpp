// The operator's scenarios (section 5 of the spec): one exercise at a time, its aircraft followed step by step through their
// own events. Every aircraft is the traffic director's own (spawned on its gate or on final the same way as the rest of the
// traffic), so it moves, taxis and gives way like all others. Nothing is teleported: a scenario aircraft that is not wanted
// any more is removed, not moved.

#include "OperatorSubsystem.h"
#include "ATCUnits.h"
#include "ATCGameplayTags.h"
#include "ATCAircraft.h"
#include "AircraftIdentityComponent.h"
#include "AircraftTypeData.h"
#include "HangarTowSubsystem.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiPlanner.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "TrafficSubsystem.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "OperatorSettings.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace
{
	/** The steps a plan goes through, the last one is "done". */
	const TArray<FString>& StepsOf(const FString& Plan)
	{
		static const TArray<FString> Pushback = { TEXT("Parked, doors closing"), TEXT("Pushback requested"), TEXT("Pushing back"), TEXT("Pushback complete") };
		static const TArray<FString> Taxi = { TEXT("Parked, doors closing"), TEXT("Pushback requested"), TEXT("Pushing back"), TEXT("Pushback complete"), TEXT("Taxiing"),
			TEXT("At the holding point, waiting for the trainee's line-up clearance") };
		static const TArray<FString> Crossing = { TEXT("Parked, doors closing"), TEXT("Pushback requested"), TEXT("Pushing back"), TEXT("Pushback complete"), TEXT("Taxiing"),
			TEXT("Holding short of the runway, waiting for the crossing clearance"), TEXT("Crossing the runway"), TEXT("Crossed") };
		static const TArray<FString> Depart = { TEXT("Parked, doors closing"), TEXT("Pushback requested"), TEXT("Pushing back"), TEXT("Pushback complete"), TEXT("Taxiing"),
			TEXT("At the holding point"), TEXT("Cleared for takeoff"), TEXT("Airborne") };
		static const TArray<FString> Tow = { TEXT("Parked, tow planned"), TEXT("Tug connecting"), TEXT("Towing to the hangar"), TEXT("Parked at the hangar") };
		static const TArray<FString> Arrive = { TEXT("On final"), TEXT("Landed"), TEXT("Taxiing in"), TEXT("On blocks") };
		static const TArray<FString> Emergency = { TEXT("MAYDAY, on final"), TEXT("Landed"), TEXT("Vacated, runway inspection"), TEXT("On blocks") };
		static const TArray<FString> None = { TEXT("-") };
		return Plan == TEXT("Pushback") ? Pushback : Plan == TEXT("Taxi") ? Taxi : Plan == TEXT("Crossing") ? Crossing : Plan == TEXT("Depart") ? Depart
			: Plan == TEXT("Tow") ? Tow : Plan == TEXT("Arrive") ? Arrive : Plan == TEXT("Emergency") ? Emergency : None;
	}

	TSet<FName> ParseTaxiways(const FString& List)
	{
		TArray<FString> Parts;
		List.ParseIntoArray(Parts, TEXT(","));
		TSet<FName> Out;
		for (FString& Part : Parts)
		{
			Part.TrimStartAndEndInline();
			if (!Part.IsEmpty())
			{
				Out.Add(FName(*Part.ToUpper()));
			}
		}
		return Out;
	}
}

FOperatorScenarioConfig& UOperatorSubsystem::EditScenario(EOperatorScenario Scenario)
{
	if (!Configs.Contains(Scenario))
	{
		Configs.Add(Scenario, ATCOperator::DefaultScenario(Scenario));
	}
	return Configs[Scenario];
}

TArray<FName> UOperatorSubsystem::GetScenarioAircraft() const
{
	TArray<FName> Out;
	for (const FFlight& Flight : Flights)
	{
		if (Flight.bScenario)
		{
			Out.Add(Flight.Callsign);
		}
	}
	return Out;
}

UOperatorSubsystem::FFlight* UOperatorSubsystem::FindFlight(FName Callsign)
{
	return Flights.FindByPredicate([Callsign](const FFlight& Flight) { return Flight.Callsign == Callsign; });
}

UAircraftTypeData* UOperatorSubsystem::LoadType(const FString& ICAO) const
{
	const FString Code = ICAO.TrimStartAndEnd().ToUpper();
	if (Code.IsEmpty())
	{
		return nullptr;
	}
	if (const ATrafficDirector* Director = FindDirector(); Director && Director->TrafficMix)
	{
		for (const FTrafficMixEntry& Entry : Director->TrafficMix->Entries)
		{
			UAircraftTypeData* Type = Entry.Type.LoadSynchronous();
			if (Type && Type->ICAOType.ToString() == Code)
			{
				return Type;
			}
		}
	}
	return LoadObject<UAircraftTypeData>(nullptr, *FString::Printf(TEXT("/Game/Aircraft/%s/DA_AircraftType_%s.DA_AircraftType_%s"), *Code, *Code, *Code), nullptr, LOAD_NoWarn | LOAD_Quiet);
}

TArray<FString> UOperatorSubsystem::GetAircraftTypes() const
{
	TArray<FString> Types;
	if (const ATrafficDirector* Director = FindDirector(); Director && Director->TrafficMix)
	{
		for (const FTrafficMixEntry& Entry : Director->TrafficMix->Entries)
		{
			if (const UAircraftTypeData* Type = Entry.Type.LoadSynchronous())
			{
				Types.AddUnique(Type->ICAOType.ToString());
			}
		}
	}
	Types.Sort();
	return Types;
}

FName UOperatorSubsystem::MakeCallsign(const FString& Airline, const FString& Wanted) const
{
	const FString Name = Wanted.TrimStartAndEnd().ToUpper().Replace(TEXT(" "), TEXT(""));
	return Name.IsEmpty() || FindAircraft(FName(*Name)) ? FName(NAME_None) : FName(*Name);
}

void UOperatorSubsystem::SayRadio(FName Callsign, bool bPilot, const FString& Text)
{
	URadioSubsystem* Radio = GetWorld() && !bShuttingDown ? GetWorld()->GetSubsystem<URadioSubsystem>() : nullptr;
	if (!Radio)
	{
		return;
	}
	FString Spoken;
	const TArray<FName> Tokens = Radio->SpellCallsign(Callsign, Spoken);
	Radio->Say(bPilot, Tokens, Text.Replace(TEXT("{cs}"), *Spoken), 0.4f);
}

bool UOperatorSubsystem::StartScenario(EOperatorScenario Scenario, FString* OutWhy)
{
	if (Scenario == EOperatorScenario::None)
	{
		return false;
	}
	// What can be checked before anything changes: then the one running stays (22-12-2026: an A380 for D57 stopped the running
	// scenario, then it was refused)
	const FOperatorScenarioConfig Config = EditScenario(Scenario);
	FString Early;
	const ATrafficDirector* Director = FindDirector();
	const FGameplayTag Stand = FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(Config.Stand)), false);
	const UAircraftTypeData* Type = LoadType(Config.AircraftType);
	if (!Director || !Director->IsRunning())
	{
		Early = TEXT("the traffic does not run (ATC.TrafficDirector start)");
	}
	else if (Scenario != EOperatorScenario::PeakHour && !Config.Stand.IsEmpty() && (!Stand.IsValid() || Director->FindGate(Stand) == INDEX_NONE))
	{
		Early = FString::Printf(TEXT("%s is not a gate of the traffic"), *Config.Stand);
	}
	else if (Scenario != EOperatorScenario::PeakHour && Type && Stand.IsValid() && Type->WingspanM > Director->GetLargestSpanOnStand(Stand))
	{
		Early = FString::Printf(TEXT("a %s (%.0f m wing) does not fit on %s (%.0f m)"), *Type->ICAOType.ToString(), Type->WingspanM, *Config.Stand,
			Director->GetLargestSpanOnStand(Stand));
	}
	if (!Early.IsEmpty())
	{
		if (OutWhy)
		{
			*OutWhy = Early;
		}
		Message(FString::Printf(TEXT("%s not started: %s"), ATCOperator::ScenarioName(Scenario), *Early), true);
		return false;
	}
	// One at a time: the one running goes first, its aircraft with it (no duplicates)
	if (Active != EOperatorScenario::None)
	{
		StopScenario(true);
	}
	FString Why;
	const bool bOk = SetupScenario(Config, false, Why);
	if (!bOk)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(FString::Printf(TEXT("%s: %s"), ATCOperator::ScenarioName(Scenario), *Why), true);
	}
	return bOk;
}

bool UOperatorSubsystem::SetupScenario(const FOperatorScenarioConfig& Config, bool bRestart, FString& OutWhy)
{
	UWorld* World = GetWorld();
	ATrafficDirector* Director = FindDirector();
	if (!World || !Director || !Director->IsRunning())
	{
		OutWhy = TEXT("the traffic does not run (ATC.TrafficDirector start)");
		return false;
	}
	// The start conditions first: weather, time, density
	if (Config.bSetWeather)
	{
		ApplyWeatherPreset(Config.Weather);
	}
	if (Config.bSetTime)
	{
		SetLocalTime(Config.LocalHour, false);
	}
	if (Config.Density != EOperatorDensity::Keep && !ApplyDensity(Config.Density, OutWhy))
	{
		return false;
	}
	Active = Config.Scenario;
	ActiveConfig = Config;
	ActiveState = TEXT("Running");
	ActiveSince = World->GetTimeSeconds();
	PeakLandings = PeakTakeoffs = 0;
	Flights.Reset();
	// The trainee gives the clearances: the simulated colleague stops giving them
	if (Config.bTraineeClearances && Director->bAutoClearances)
	{
		bDirectorChanged = true;
		bAutoBefore = true;
		Director->SetAutoClearances(false);
	}
	// Taxiways to avoid for the scenario's routes
	ATCTaxiPlanner::AvoidedTaxiways() = ParseTaxiways(Config.AvoidTaxiways);
	if (Events[int32(EOperatorEvent::AlternativeTaxiRoute)].bActive)
	{
		ATCTaxiPlanner::AvoidedTaxiways().Append(ParseTaxiways(Events[int32(EOperatorEvent::AlternativeTaxiRoute)].Target));
	}

	const FGameplayTag Stand = FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(Config.Stand)), false);
	UAircraftTypeData* Type = LoadType(Config.AircraftType);
	if (!Config.AircraftType.IsEmpty() && !Type)
	{
		Message(FString::Printf(TEXT("Type %s not found, the traffic picks one"), *Config.AircraftType), true);
	}
	const FName Wanted = MakeCallsign(Config.Airline, Config.Callsign);
	auto AddFlight = [this](FName Callsign, const FString& Plan, const FGameplayTag& OnStand, const FString& Runway) -> FFlight&
	{
		FFlight& Flight = Flights.AddDefaulted_GetRef();
		Flight.Callsign = Callsign;
		Flight.Plan = Plan;
		Flight.Stand = OnStand;
		Flight.Runway = Runway;
		Flight.Steps = StepsOf(Plan).Num() - 1;
		Flight.Step = StepsOf(Plan)[0];
		return Flight;
	};
	bool bOk = true;
	switch (Config.Scenario)
	{
	case EOperatorScenario::PushbackDemo:
	case EOperatorScenario::TaxiDemo:
	case EOperatorScenario::RunwayCrossing:
	case EOperatorScenario::Departure:
	case EOperatorScenario::Towing:
	{
		AATCAircraft* Aircraft = SpawnParked(Config, OutWhy);
		if (!Aircraft)
		{
			bOk = false;
			break;
		}
		const FName Callsign = Aircraft->Identity->Callsign;
		const FString Plan = Config.Scenario == EOperatorScenario::PushbackDemo ? TEXT("Pushback") : Config.Scenario == EOperatorScenario::TaxiDemo ? TEXT("Taxi")
			: Config.Scenario == EOperatorScenario::RunwayCrossing ? TEXT("Crossing") : Config.Scenario == EOperatorScenario::Towing ? TEXT("Tow") : TEXT("Depart");
		FString Runway = Config.Runway;
		if (Plan == TEXT("Crossing") && Runway.IsEmpty())
		{
			FString Tried;
			Runway = PickCrossingRunway(Aircraft, Tried);
			if (Runway.IsEmpty())
			{
				OutWhy = FString::Printf(TEXT("no runway that may be used now has a way from %s across a runway (tried %s); pick another stand"), *Config.Stand, *Tried);
				bOk = false;
				break;
			}
			Message(FString::Printf(TEXT("%s departs %s, crossing %s (picked: %s)"), *Callsign.ToString(), *Runway,
				*RouteCrossings(Aircraft->TaxiController->GetTemporaryRoute()), *Tried));
		}
		FFlight& Flight = AddFlight(Callsign, Plan, Stand, Runway);
		if (!Runway.IsEmpty() && Plan != TEXT("Tow"))
		{
			Director->SetDepartureRunway(Callsign, Runway);
		}
		// The taxi demo ends at the holding point: no automatic line-up there
		if (Plan == TEXT("Taxi"))
		{
			Director->SetHoldAtHoldingPoint(Callsign, true);
		}
		World->GetTimerManager().SetTimer(Flight.Timer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { StartDepartureFlight(Callsign); }),
			FMath::Max(Config.StartDelaySeconds, 0.5f), false);
		break;
	}
	case EOperatorScenario::Arrival:
	case EOperatorScenario::Emergency:
	{
		// The stand is made free first when a parked aircraft stands on it
		FString Why;
		if (Stand.IsValid())
		{
			const int32 Gate = Director->FindGate(Stand);
			const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
			AStand* StandActor = Traffic ? Traffic->FindStand(Stand) : nullptr;
			AATCAircraft* Occupant = StandActor ? Cast<AATCAircraft>(StandActor->GetOccupant()) : nullptr;
			if (Occupant && Gate != INDEX_NONE && Occupant->PushbackController->GetState() == EPushbackState::Parked && !Occupant->IsLanding()
				&& FVector::Dist2D(Occupant->GetActorLocation(), StandActor->GetParkingTransform().GetLocation()) < 1500.f)
			{
				Message(FString::Printf(TEXT("%s: %s removed to make room for the scenario"), *Config.Stand, *Occupant->Identity->Callsign.ToString()));
				Occupant->Remove();
			}
		}
		FName Callsign;
		// A MAYDAY goes first: before the landings that wait to appear (22-12-2026: it waited 8 minutes behind them)
		const bool bEmergency = Config.Scenario == EOperatorScenario::Emergency;
		FGameplayTag LandTo = Stand;
		if (!Director->SpawnArrivalNow(Stand, Config.Runway, Type, Config.Airline, Wanted, &Callsign, &Why, bEmergency))
		{
			// Its stand cannot be reached now (a departure comes the other way over the platform, no way from that runway): it
			// lands all the same, for a free gate (22-12-2026: the MAYDAY was refused for D57)
			const FString StandWhy = Why;
			if (!Stand.IsValid() || !Director->SpawnArrivalNow(FGameplayTag(), Config.Runway, Type, Config.Airline, Wanted, &Callsign, &Why, bEmergency))
			{
				OutWhy = Why;
				bOk = false;
				break;
			}
			LandTo = FGameplayTag();
			Message(FString::Printf(TEXT("%s cannot be reached now (%s): %s lands for a free gate"), *Config.Stand, *StandWhy, *Callsign.ToString()), true);
		}
		FFlight& Flight = AddFlight(Callsign, bEmergency ? TEXT("Emergency") : TEXT("Arrive"), LandTo, Config.Runway.IsEmpty() ? Director->GetArrivalRunway() : Config.Runway);
		Flight.bEmergency = bEmergency;
		if (bEmergency)
		{
			SayRadio(Callsign, true, FString::Printf(TEXT("MAYDAY MAYDAY MAYDAY, Schiphol Tower, {cs}, engine failure, request landing runway %s, 140 souls on board"), *Flight.Runway));
			SayRadio(Callsign, false, FString::Printf(TEXT("{cs}, MAYDAY acknowledged, runway %s cleared to land, emergency services are alerted"), *Flight.Runway));
		}
		// Polled: taxiing in, vacated (it has no event of its own)
		World->GetTimerManager().SetTimer(Flight.Timer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]()
		{
			FFlight* Followed = FindFlight(Callsign);
			AATCAircraft* Aircraft = FindAircraft(Callsign);
			if (!Followed || Followed->bDone || !Aircraft)
			{
				return;
			}
			if (Followed->StepIndex >= 1 && !Aircraft->IsLanding() && !Aircraft->IsOnRunway() && Followed->StepIndex < 2)
			{
				FlightStep(*Followed, 2, StepsOf(Followed->Plan)[2]);
				// After an emergency landing the runway is checked before the next one uses it: closed 3 minutes
				if (Followed->bEmergency && !IsRunwayClosed(Followed->Runway))
				{
					SetRunwayClosed(Followed->Runway, true);
					const FString Runway = Followed->Runway;
					FTimerHandle Reopen;
					GetWorld()->GetTimerManager().SetTimer(Reopen, FTimerDelegate::CreateWeakLambda(this, [this, Runway]()
					{
						if (IsRunwayClosed(Runway))
						{
							SetRunwayClosed(Runway, false, false);
							Message(FString::Printf(TEXT("Runway %s inspected after the emergency landing, open again"), *Runway));
						}
					}), 180.f, false);
				}
			}
		}), 1.f, true);
		break;
	}
	case EOperatorScenario::PeakHour:
	{
		// Phase 3: in Training the table's peak (second runways where the wind allows), in Showcase the fixed 18R + 18C
		PresetBeforePeak = GetRunwayPreset();
		ApplyRunwayPreset(ATrafficDirector::GetRunwayMode() == ERunwayMode::Training ? TEXT("Training peak") : TEXT("Peak"));
		break;
	}
	default:
		bOk = false;
		OutWhy = TEXT("unknown scenario");
		break;
	}
	if (!bOk)
	{
		StopScenario(false);
		return false;
	}
	Message(FString::Printf(TEXT("%s %s%s"), bRestart ? TEXT("Restarted:") : TEXT("Started:"), ATCOperator::ScenarioName(Config.Scenario),
		Flights.Num() > 0 ? *FString::Printf(TEXT(" (%s)"), *Flights[0].Callsign.ToString()) : TEXT("")));
	return true;
}

FString UOperatorSubsystem::PickCrossingRunway(AATCAircraft* Aircraft, FString& OutTried)
{
	ATrafficDirector* Director = FindDirector();
	UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	AStand* Stand = Aircraft ? Aircraft->Identity->Stand.Get() : nullptr;
	const int32 Gate = Director && Stand ? Director->FindGate(Stand->StandTag) : INDEX_NONE;
	if (!Traffic || Gate == INDEX_NONE)
	{
		return FString();
	}
	ATaxiRoute* Push = Stand->FindPushbackRoute(Director->Gates[Gate].PushbackOption);
	TArray<FString> Candidates;
	if (const FRunwayCombination* Now = Director->GetRunwayCombination())
	{
		for (const TPair<FString, FString>& Pair : Now->Departures)
		{
			Candidates.AddUnique(Pair.Value);
		}
	}
	for (const TCHAR* End : { TEXT("24"), TEXT("36L"), TEXT("18L"), TEXT("36C"), TEXT("09"), TEXT("27"), TEXT("18C"), TEXT("22"), TEXT("04"), TEXT("06"), TEXT("36R"), TEXT("18R") })
	{
		Candidates.AddUnique(End);
	}
	const FString Landing = Director->GetArrivalRunway();
	const FString Second = Director->GetSecondArrivalRunway();
	FString Picked;
	for (const FString& End : Candidates)
	{
		const FGameplayTag Tag = ATrafficDirector::ForRunway(Director->Gates[Gate].DepartureRoute, End);
		if (!Tag.IsValid() || End == Landing || End == Second || ATrafficDirector::IsSameRunwayOtherWay(End, Landing)
			|| ATrafficDirector::IsSameRunwayOtherWay(End, Second) || IsRunwayClosed(End))
		{
			continue;
		}
		// Planned for it as its own departure would be (the pushback that suits the runway): the one that crosses stays
		Traffic->PrepareDepartureRoute(Aircraft, Push, Tag);
		const FString Crosses = RouteCrossings(Aircraft->TaxiController->GetTemporaryRoute());
		OutTried += (OutTried.IsEmpty() ? TEXT("") : TEXT(", ")) + End + (Crosses.IsEmpty() ? FString(TEXT(" no")) : TEXT(" yes"));
		if (!Crosses.IsEmpty())
		{
			Picked = End;
			break;
		}
	}
	// None: its way to its own runway again
	if (Picked.IsEmpty())
	{
		Traffic->PrepareDepartureRoute(Aircraft, Push, Director->Gates[Gate].DepartureRoute);
	}
	return Picked;
}

AATCAircraft* UOperatorSubsystem::SpawnParked(const FOperatorScenarioConfig& Config, FString& OutWhy)
{
	UWorld* World = GetWorld();
	ATrafficDirector* Director = FindDirector();
	UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
	const FGameplayTag Stand = FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(Config.Stand)), false);
	if (!Director || !Traffic)
	{
		OutWhy = TEXT("no traffic");
		return nullptr;
	}
	if (!Stand.IsValid() || Director->FindGate(Stand) == INDEX_NONE)
	{
		OutWhy = FString::Printf(TEXT("%s is not a gate of the traffic"), *Config.Stand);
		return nullptr;
	}
	// Too big for the stand: said before anyone is taken away for it
	if (const UAircraftTypeData* Type = LoadType(Config.AircraftType))
	{
		const float Largest = Director->GetLargestSpanOnStand(Stand);
		if (Type->WingspanM > Largest)
		{
			OutWhy = FString::Printf(TEXT("a %s (%.0f m wing) does not fit on %s (%.0f m)"), *Type->ICAOType.ToString(), Type->WingspanM, *Config.Stand, Largest);
			return nullptr;
		}
	}
	// Whoever is parked there goes (removed, not moved); one that is moving there or away: try again in a moment
	AStand* StandActor = Traffic->FindStand(Stand);
	if (AATCAircraft* Occupant = StandActor ? Cast<AATCAircraft>(StandActor->GetOccupant()) : nullptr)
	{
		const bool bParked = Occupant->PushbackController->GetState() == EPushbackState::Parked && !Occupant->IsLanding()
			&& FVector::Dist2D(Occupant->GetActorLocation(), StandActor->GetParkingTransform().GetLocation()) < 1500.f
			&& (Occupant->TaxiController->GetState() == ETaxiState::Idle || Occupant->TaxiController->GetState() == ETaxiState::Arrived);
		if (!bParked)
		{
			OutWhy = FString::Printf(TEXT("%s is in use by %s (moving); try again in a moment"), *Config.Stand, *Occupant->Identity->Callsign.ToString());
			return nullptr;
		}
		Message(FString::Printf(TEXT("%s: %s removed to make room for the scenario"), *Config.Stand, *Occupant->Identity->Callsign.ToString()));
		Occupant->Remove();
	}
	FName Callsign;
	if (!Director->SpawnParkedNow(Stand, LoadType(Config.AircraftType), Config.Airline, MakeCallsign(Config.Airline, Config.Callsign), -1.f, &Callsign, &OutWhy))
	{
		return nullptr;
	}
	AATCAircraft* Aircraft = FindAircraft(Callsign);
	if (!Aircraft)
	{
		OutWhy = TEXT("the aircraft did not appear");
	}
	return Aircraft;
}

void UOperatorSubsystem::StartDepartureFlight(FName Callsign)
{
	FFlight* Flight = FindFlight(Callsign);
	AATCAircraft* Aircraft = FindAircraft(Callsign);
	ATrafficDirector* Director = FindDirector();
	UWorld* World = GetWorld();
	if (!Flight || !World)
	{
		return;
	}
	if (!Aircraft || !Director)
	{
		FinishFlight(*Flight, true, TEXT("the aircraft is gone"));
		return;
	}
	// A tow: the hangar tow takes it (its own checks of the way)
	if (Flight->Plan == TEXT("Tow"))
	{
		UHangarTowSubsystem* Tows = World->GetSubsystem<UHangarTowSubsystem>();
		FString Why;
		if (!Tows || (!Aircraft->Identity->bTowToHangar && !Tows->Pick(Aircraft, FString(), Why)) || !Tows->StartTow(Aircraft, &Why))
		{
			FinishFlight(*Flight, true, Tows ? Why : FString(TEXT("no hangar tows on this map")));
			return;
		}
		FlightStep(*Flight, 1, StepsOf(Flight->Plan)[1]);
		World->GetTimerManager().SetTimer(Flight->Timer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]()
		{
			FFlight* Followed = FindFlight(Callsign);
			const UHangarTowSubsystem* LaterTows = GetWorld() ? GetWorld()->GetSubsystem<UHangarTowSubsystem>() : nullptr;
			if (!Followed || Followed->bDone || !LaterTows)
			{
				return;
			}
			const UHangarTowSubsystem::FTow* Tow = LaterTows->GetTows().FindByPredicate([Callsign](const UHangarTowSubsystem::FTow& Each) { return Each.Callsign == Callsign; });
			const bool bParkedThere = LaterTows->GetSpots().ContainsByPredicate([Callsign](const UHangarTowSubsystem::FSpot& Spot) { return Spot.ParkedCallsign == Callsign; });
			if ((Tow && (Tow->State == TEXT("Parked") || Tow->State == TEXT("Done"))) || (!Tow && bParkedThere))
			{
				FinishFlight(*Followed, false, FString());
			}
			else if (Tow && Tow->State == TEXT("Failed"))
			{
				FinishFlight(*Followed, true, Tow->Note.IsEmpty() ? FString(TEXT("the tow failed")) : Tow->Note);
			}
			else if (Tow && (Tow->State == TEXT("Towing") || Tow->State == TEXT("Parking")))
			{
				FlightStep(*Followed, 2, StepsOf(Followed->Plan)[2]);
			}
			else if (!Tow && !bParkedThere)
			{
				FinishFlight(*Followed, true, TEXT("the tow was dropped"));
			}
		}), 1.f, true);
		return;
	}
	// The clearance check (section 24): nothing in the swept area of the pushback, with room to spare
	AStand* Stand = Aircraft->Identity->Stand;
	const int32 Gate = Director->FindGate(Flight->Stand);
	const ATaxiRoute* Push = Stand && Gate != INDEX_NONE ? Stand->FindPushbackRoute(Director->Gates[Gate].PushbackOption) : nullptr;
	const FString Blocked = Director->CheckPushbackClearance(Aircraft, Push, GetDefault<UATCOperatorSettings>()->PushbackClearanceCm);
	if (!Blocked.IsEmpty())
	{
		if (++Flight->Tries > 24)
		{
			FinishFlight(*Flight, true, TEXT("pushback not safe for 2 minutes: ") + Blocked);
			return;
		}
		if (Flight->Tries == 1 || Flight->Tries % 6 == 0)
		{
			Message(FString::Printf(TEXT("%s: pushback held, not safe: %s"), *Callsign.ToString(), *Blocked), true);
		}
		World->GetTimerManager().SetTimer(Flight->Timer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { StartDepartureFlight(Callsign); }), 5.f, false);
		return;
	}
	// A runway without a departure route from this stand (the traffic then takes the one in use), or a crossing scenario whose
	// way crosses no runway: said at once, so the operator can pick another
	const ATaxiRoute* Planned = Flight->Tries == 0 ? Aircraft->TaxiController->GetTemporaryRoute() : nullptr;
	if (Planned && !Flight->Runway.IsEmpty() && !Planned->RouteTag.ToString().EndsWith(TEXT(".Rwy") + Flight->Runway))
	{
		Message(FString::Printf(TEXT("%s: no departure route from %s to %s, it goes by %s"), *Callsign.ToString(),
			*Flight->Stand.ToString().Replace(TEXT("Stand.EHAM."), TEXT("")), *Flight->Runway, *Planned->RouteTag.ToString().Replace(TEXT("Route.EHAM."), TEXT(""))), true);
	}
	if (Flight->Plan == TEXT("Crossing") && Flight->Tries == 0)
	{
		if (Planned && RouteCrossings(Planned).IsEmpty())
		{
			Message(FString::Printf(TEXT("%s: its way from %s to %s crosses no runway; for a crossing pick another runway or stand"), *Callsign.ToString(),
				*Flight->Stand.ToString().Replace(TEXT("Stand.EHAM."), TEXT("")), Flight->Runway.IsEmpty() ? TEXT("the runway in use") : *Flight->Runway), true);
		}
	}
	FString Why;
	if (!Director->DepartNow(Callsign, &Why))
	{
		FinishFlight(*Flight, true, TEXT("could not depart: ") + Why);
		return;
	}
	// Still at its gate after 2 minutes: the operator hears it (22-12-2026: the crossing scenario stood 15 minutes without a
	// word); after 6 minutes the scenario has failed
	World->GetTimerManager().SetTimer(Flight->GateTimer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]()
	{
		FFlight* Followed = FindFlight(Callsign);
		const AATCAircraft* Waiting = FindAircraft(Callsign);
		if (!Followed || Followed->bDone || !Waiting || Waiting->PushbackController->GetState() != EPushbackState::Parked)
		{
			if (Followed && GetWorld())
			{
				GetWorld()->GetTimerManager().ClearTimer(Followed->GateTimer);
			}
			return;
		}
		if (++Followed->GateLooks >= 3)
		{
			FinishFlight(*Followed, true, TEXT("the traffic kept it at its gate for 6 minutes (pushback path or way not free)"));
			return;
		}
		Message(FString::Printf(TEXT("%s: still at its gate after %d min, its pushback path or way is not free"), *Callsign.ToString(), Followed->GateLooks * 2), true);
	}), 120.f, true);
	// The way out is polled for the runway crossing (the crossing itself has no event)
	if (Flight->Plan == TEXT("Crossing"))
	{
		World->GetTimerManager().SetTimer(Flight->Timer, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]()
		{
			FFlight* Followed = FindFlight(Callsign);
			const AATCAircraft* Crossing = FindAircraft(Callsign);
			if (!Followed || Followed->bDone || !Crossing)
			{
				return;
			}
			if (Crossing->TaxiController->IsCrossingRunway())
			{
				FlightStep(*Followed, 6, StepsOf(Followed->Plan)[6]);
			}
			else if (Followed->StepIndex == 6)
			{
				FinishFlight(*Followed, false, FString());
			}
			else if (Followed->StepIndex >= 4 && Crossing->TaxiController->IsPastHoldingPoint())
			{
				FinishFlight(*Followed, true, TEXT("its way crossed no runway (pick another runway or stand for this scenario)"));
			}
		}), 0.5f, true);
	}
}

void UOperatorSubsystem::FlightStep(FFlight& Flight, int32 Index, const FString& Step)
{
	if (Flight.bDone || Index < Flight.StepIndex || (Index == Flight.StepIndex && Step == Flight.Step))
	{
		return;
	}
	Flight.StepIndex = Index;
	Flight.Step = Step;
	if (Flight.bScenario)
	{
		Message(FString::Printf(TEXT("%s: %s"), *Flight.Callsign.ToString(), *Step));
	}
	if (Index >= Flight.Steps)
	{
		FinishFlight(Flight, false, FString());
	}
}

void UOperatorSubsystem::FinishFlight(FFlight& Flight, bool bFailed, const FString& Why)
{
	if (Flight.bDone)
	{
		return;
	}
	Flight.bDone = true;
	Flight.bFailed = bFailed;
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(Flight.Timer);
		World->GetTimerManager().ClearTimer(Flight.GateTimer);
	}
	if (!bFailed)
	{
		Flight.StepIndex = Flight.Steps;
		Flight.Step = StepsOf(Flight.Plan).Last();
	}
	else
	{
		Flight.Step = TEXT("Failed: ") + Why;
	}
	if (!Flight.bScenario)
	{
		return;
	}
	Message(FString::Printf(TEXT("%s: %s"), *Flight.Callsign.ToString(), bFailed ? *(TEXT("FAILED, ") + Why) : TEXT("done")), bFailed);
	// The scenario: done when all its aircraft are (the peak hour by its clock)
	if (Active != EOperatorScenario::None && Active != EOperatorScenario::PeakHour)
	{
		bool bAll = true, bAnyFailed = false;
		for (const FFlight& Each : Flights)
		{
			bAll &= !Each.bScenario || Each.bDone;
			bAnyFailed |= Each.bScenario && Each.bFailed;
		}
		if (bAll)
		{
			ActiveState = bAnyFailed ? TEXT("Failed") : TEXT("Completed");
			Message(FString::Printf(TEXT("Scenario %s %s"), ATCOperator::ScenarioName(Active), bAnyFailed ? TEXT("FAILED") : TEXT("completed")), bAnyFailed);
		}
	}
}

void UOperatorSubsystem::StopScenario(bool bRemove)
{
	UWorld* World = GetWorld();
	ATrafficDirector* Director = FindDirector();
	const EOperatorScenario Was = Active;
	for (FFlight& Flight : Flights)
	{
		if (World)
		{
			World->GetTimerManager().ClearTimer(Flight.Timer);
			World->GetTimerManager().ClearTimer(Flight.GateTimer);
		}
		if (!Flight.bScenario)
		{
			continue;
		}
		if (Director)
		{
			Director->SetHoldAtHoldingPoint(Flight.Callsign, false);
			Director->SetDepartureRunway(Flight.Callsign, FString());
		}
		// Done before it goes: its own removal is not a failure of the scenario (22-12-2026: F8 said "FAILED, removed")
		Flight.bDone = true;
		if (AATCAircraft* Aircraft = bRemove ? FindAircraft(Flight.Callsign) : nullptr)
		{
			Aircraft->Remove();
		}
	}
	Flights.RemoveAll([](const FFlight& Flight) { return Flight.bScenario; });
	if (bDirectorChanged && Director)
	{
		Director->SetAutoClearances(bAutoBefore);
	}
	bDirectorChanged = false;
	// The peak hour's runways back to what they were (Phase 3; before: the rotation)
	if (Was == EOperatorScenario::PeakHour)
	{
		ApplyRunwayPreset(PresetBeforePeak.IsEmpty() || PresetBeforePeak == TEXT("Peak") || PresetBeforePeak == TEXT("Training peak")
			? (ATrafficDirector::GetRunwayMode() == ERunwayMode::Training ? TEXT("Training") : TEXT("Rotation")) : *PresetBeforePeak);
		PresetBeforePeak.Reset();
	}
	ATCTaxiPlanner::AvoidedTaxiways().Reset();
	if (Events[int32(EOperatorEvent::AlternativeTaxiRoute)].bActive)
	{
		ATCTaxiPlanner::AvoidedTaxiways().Append(ParseTaxiways(Events[int32(EOperatorEvent::AlternativeTaxiRoute)].Target));
	}
	Active = EOperatorScenario::None;
	ActiveState.Reset();
	if (Was != EOperatorScenario::None)
	{
		Message(FString::Printf(TEXT("Stopped: %s%s"), ATCOperator::ScenarioName(Was), bRemove ? TEXT(" (its aircraft removed)") : TEXT("")));
	}
}

bool UOperatorSubsystem::RestartScenario(FString* OutWhy)
{
	if (Active == EOperatorScenario::None)
	{
		if (OutWhy)
		{
			*OutWhy = TEXT("no scenario running");
		}
		return false;
	}
	// Only the scenario: its aircraft and the instructor events; the rest of the airport goes on
	const FOperatorScenarioConfig Config = ActiveConfig;
	ResetEvents();
	StopScenario(true);
	// A moment later, when the removed aircraft have left their stand
	UWorld* World = GetWorld();
	if (bPaused)
	{
		Message(TEXT("Restart: happens when the simulation runs again (F7)"));
	}
	FTimerHandle Handle;
	World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Config]()
	{
		FString Why;
		if (!SetupScenario(Config, true, Why))
		{
			Message(FString::Printf(TEXT("Restart of %s failed: %s"), ATCOperator::ScenarioName(Config.Scenario), *Why), true);
		}
	}), 0.5f, false);
	return true;
}

bool UOperatorSubsystem::SetDensity(EOperatorDensity Density, FString* OutWhy)
{
	FString Why;
	const bool bOk = ApplyDensity(Density, Why);
	if (!bOk)
	{
		Message(FString::Printf(TEXT("Density %s: %s"), ATCOperator::DensityName(Density), *Why), true);
	}
	else if (Density != EOperatorDensity::Keep)
	{
		CurrentDensity = Density;
	}
	if (OutWhy)
	{
		*OutWhy = Why;
	}
	return bOk;
}

bool UOperatorSubsystem::ApplyDensity(EOperatorDensity Density, FString& OutWhy)
{
	ATrafficDirector* Director = FindDirector();
	UWorld* World = GetWorld();
	if (!Director || !World || !Director->IsRunning())
	{
		OutWhy = TEXT("the traffic does not run");
		return false;
	}
	float PerHour = 40.f;
	int32 Parked = 60;
	switch (Density)
	{
	case EOperatorDensity::Empty: PerHour = 0.f; Parked = 0; break;
	case EOperatorDensity::Low: PerHour = 15.f; Parked = 20; break;
	case EOperatorDensity::Normal: PerHour = 40.f; Parked = 60; break;
	case EOperatorDensity::Busy: PerHour = 60.f; Parked = 110; break;
	default: return true;
	}
	Director->SetArrivalsPerHour(PerHour);
	// The aircraft parked now, not of a scenario: the ones over the number go (removed while they stand still), under it more come
	TArray<AATCAircraft*> Idle;
	const TArray<FName> Mine = GetScenarioAircraft();
	for (AATCAircraft* Aircraft : TActorRange<AATCAircraft>(World))
	{
		const bool bOnStand = Aircraft->Identity && Aircraft->Identity->Stand && !Aircraft->IsLanding() && !Aircraft->IsTakingOff()
			&& Aircraft->PushbackController->GetState() == EPushbackState::Parked
			&& (Aircraft->TaxiController->GetState() == ETaxiState::Idle || Aircraft->TaxiController->GetState() == ETaxiState::Arrived)
			&& FVector::Dist2D(Aircraft->GetActorLocation(), Aircraft->Identity->Stand->GetParkingTransform().GetLocation()) < 1500.f;
		if (bOnStand && !Mine.Contains(Aircraft->Identity->Callsign))
		{
			Idle.Add(Aircraft);
		}
	}
	int32 Removed = 0, Added = 0;
	for (int32 Index = Idle.Num() - 1; Index >= Parked; --Index)
	{
		Idle[Index]->Remove();
		++Removed;
	}
	if (Idle.Num() < Parked)
	{
		TArray<int32> Free;
		for (int32 Gate = 0; Gate < Director->Gates.Num(); ++Gate)
		{
			if (!Director->IsGateTaken(Gate))
			{
				Free.Insert(Gate, Random.RandRange(0, Free.Num()));
			}
		}
		for (int32 Index = 0; Index < Free.Num() && Idle.Num() + Added < Parked; ++Index)
		{
			FString Why;
			Added += Director->SpawnParkedNow(Director->Gates[Free[Index]].Stand, nullptr, FString(), NAME_None, Random.FRandRange(60.f, 2400.f), nullptr, &Why) ? 1 : 0;
		}
	}
	Message(FString::Printf(TEXT("Density %s: %.0f landings an hour, %d parked (%d removed, %d added)"), ATCOperator::DensityName(Density), PerHour,
		Idle.Num() - Removed + Added, Removed, Added));
	return true;
}

void UOperatorSubsystem::HandleAircraftEvent(AActor* Aircraft, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	if (Active == EOperatorScenario::PeakHour)
	{
		PeakLandings += EventTag == TAG_ATC_Event_Traffic_Landed ? 1 : 0;
		PeakTakeoffs += EventTag == TAG_ATC_Event_Traffic_Takeoff ? 1 : 0;
		if (GetWorld() && GetWorld()->GetTimeSeconds() - ActiveSince >= 3600.0 && ActiveState == TEXT("Running"))
		{
			ActiveState = TEXT("Completed");
			Message(FString::Printf(TEXT("Peak hour completed: %d landings, %d takeoffs"), PeakLandings, PeakTakeoffs));
		}
	}
	EventAircraftEvent(Aircraft, Callsign, EventTag, Detail);
	FFlight* Flight = FindFlight(Callsign);
	if (!Flight || Flight->bDone)
	{
		return;
	}
	const TArray<FString>& Steps = StepsOf(Flight->Plan);
	const bool bOut = Flight->Plan == TEXT("Pushback") || Flight->Plan == TEXT("Taxi") || Flight->Plan == TEXT("Crossing") || Flight->Plan == TEXT("Depart");
	const bool bIn = Flight->Plan == TEXT("Arrive") || Flight->Plan == TEXT("Emergency");
	if (EventTag == TAG_ATC_Event_Pushback_State && bOut)
	{
		if (Detail == TEXT("Requested") || Detail == TEXT("TugConnecting"))
		{
			FlightStep(*Flight, 1, Steps[1]);
		}
		else if (Detail == TEXT("Pushing") || Detail == TEXT("Stopping") || Detail == TEXT("TugDisconnecting"))
		{
			FlightStep(*Flight, 2, Steps[2]);
		}
	}
	else if (EventTag == TAG_ATC_Event_Pushback_Completed && bOut)
	{
		FlightStep(*Flight, 3, Steps[3]);
	}
	else if (EventTag == TAG_ATC_Event_Taxi_State && bOut && Detail == TEXT("Taxiing") && Flight->StepIndex >= 3)
	{
		FlightStep(*Flight, 4, Steps[4]);
	}
	else if (EventTag == TAG_ATC_Event_Taxi_StopReached && bOut)
	{
		if (Detail.StartsWith(TEXT("Holding point")) && (Flight->Plan == TEXT("Taxi") || Flight->Plan == TEXT("Depart")))
		{
			FlightStep(*Flight, 5, Flight->Plan == TEXT("Taxi") ? Steps[5] : Steps[5] + TEXT(" (") + Detail + TEXT(")"));
		}
		else if (Detail.StartsWith(TEXT("Runway crossing")) && Flight->Plan == TEXT("Crossing"))
		{
			FlightStep(*Flight, 5, FString::Printf(TEXT("Holding short: %s, waiting for the crossing clearance"), *Detail));
		}
	}
	else if (EventTag == TAG_ATC_Event_Clearance && Detail == TEXT("Takeoff") && Flight->Plan == TEXT("Depart"))
	{
		FlightStep(*Flight, 6, Steps[6]);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Takeoff && Flight->Plan == TEXT("Depart"))
	{
		FlightStep(*Flight, 7, Steps[7]);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Landed && bIn)
	{
		FlightStep(*Flight, 1, Steps[1]);
		if (Flight->bEmergency)
		{
			SayRadio(Callsign, true, TEXT("{cs}, landed, vacating, we need the fire services to check the left engine"));
		}
	}
	else if (EventTag == TAG_ATC_Event_Taxi_Arrived && bIn && Flight->StepIndex >= 1)
	{
		FlightStep(*Flight, 3, Steps[3]);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed)
	{
		if (Flight->Plan == TEXT("Depart") && Detail == TEXT("departed"))
		{
			FlightStep(*Flight, 7, Steps[7]);
		}
		else if (!Flight->bDone)
		{
			FinishFlight(*Flight, Flight->Plan != TEXT("Tow"), FString::Printf(TEXT("the aircraft was taken away (%s)"), *Detail));
		}
	}
}

void UOperatorSubsystem::HandleDirectorNote(FName Callsign, const FString& Text)
{
	// A pushback that waits is everyday traffic: said for the scenario's aircraft and the selected one only (22-12-2026: at Busy
	// the message bar was full of them). The same note at most once a minute
	if (Text.StartsWith(TEXT("pushback waits")) && !FindFlight(Callsign) && Callsign != GetSelected())
	{
		return;
	}
	const FString Line = FString::Printf(TEXT("%s: %s"), *Callsign.ToString(), *Text);
	const double Now = FPlatformTime::Seconds();
	if (const double* Said = NotesSaid.Find(Line); Said && Now - *Said < 60.0)
	{
		return;
	}
	if (NotesSaid.Num() > 200)
	{
		NotesSaid.Reset();
	}
	NotesSaid.Add(Line, Now);
	Message(Line, true);
}
