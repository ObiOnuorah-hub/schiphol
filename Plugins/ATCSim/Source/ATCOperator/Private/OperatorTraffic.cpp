// The operator's aircraft list and controls (sections 10 and 19 of the spec). Everything goes through the aircraft's own
// commands and the traffic director's clearances: hold and continue are the tower's STOP/GO, never a teleport.

#include "OperatorSubsystem.h"
#include "OperatorSettings.h"
#include "ATCUnits.h"
#include "ATCAircraft.h"
#include "ATCFlightPlan.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "HangarTowSubsystem.h"
#include "PushbackControllerComponent.h"
#include "RadioSubsystem.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiRoute.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Engine/World.h"
#include "EngineUtils.h"

namespace
{
	FString RunwayOfRoute(const FString& Tag)
	{
		for (const TCHAR* Marker : { TEXT(".Rwy"), TEXT(".Arr") })
		{
			const int32 At = Tag.Find(Marker, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (At != INDEX_NONE)
			{
				FString Rest = Tag.Mid(At + 4);
				int32 Dot;
				if (Rest.FindChar(TEXT('.'), Dot))
				{
					Rest.LeftInline(Dot);
				}
				return Rest;
			}
		}
		return FString();
	}
}

void UOperatorSubsystem::RebuildInfos()
{
	AircraftInfos.Reset();
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	const ATrafficDirector* Director = FindDirector();
	for (AATCAircraft* Aircraft : TActorRange<AATCAircraft>(World))
	{
		if (!Aircraft->Identity || Aircraft->Identity->Callsign.IsNone())
		{
			continue;
		}
		FOperatorAircraftInfo& Info = AircraftInfos.AddDefaulted_GetRef();
		Info.Actor = Aircraft;
		Info.Callsign = Aircraft->Identity->Callsign;
		const FString Name = Info.Callsign.ToString();
		const UAircraftTypeData* Type = Aircraft->AircraftType;
		Info.Type = Type ? Type->ICAOType.ToString() : TEXT("?");
		Info.TypeName = Type ? Type->DisplayName.ToString() : FString();
		const bool bAirline = Name.Len() > 3 && FChar::IsDigit(Name[3]);
		Info.Airline = bAirline ? Name.Left(3) : TEXT("GA");
		const FFlight* Flight = Flights.FindByPredicate([&Info](const FFlight& Each) { return Each.Callsign == Info.Callsign; });
		Info.bScenario = Flight && Flight->bScenario;
		Info.Registration = Info.bScenario && !ActiveConfig.Registration.IsEmpty() ? ActiveConfig.Registration : ATCOperator::RegistrationFor(Info.Callsign, Type ? Type->ICAOType : NAME_None);
		Info.bArrival = Aircraft->IsLanding() || !Aircraft->Identity->bRemoveAtRouteEnd;
		if (bAirline)
		{
			const FATCDestination Destination = Aircraft->GetDestination();
			Info.Flight = Destination.Code.IsEmpty() ? FString() : FString::Printf(TEXT("%s %s %s"), Info.bArrival ? TEXT("from") : TEXT("to"), *Destination.Code, *Destination.City);
		}
		const ETaxiState Taxi = Aircraft->TaxiController->GetState();
		const EPushbackState Push = Aircraft->PushbackController->GetState();
		Info.State = FString::Printf(TEXT("%s / %s"), *StaticEnum<ETaxiState>()->GetNameStringByValue(int64(Taxi)), *StaticEnum<EPushbackState>()->GetNameStringByValue(int64(Push)));
		const bool bPushing = Push != EPushbackState::Parked && Push != EPushbackState::Completed;
		Info.Phase = Aircraft->IsTakingOff() ? TEXT("Takeoff")
			: Aircraft->IsLanding() ? (Aircraft->IsOnRunway() ? TEXT("Landing roll") : TEXT("Final"))
			: Aircraft->IsLinedUpWaiting() ? TEXT("Lined up")
			: bPushing ? TEXT("Pushback")
			// Under way behind a tug to (or from) a hangar: towed, not taxiing (22-12-2026: a tow showed "Taxi in")
			: Aircraft->Identity->bTowToHangar && (Taxi == ETaxiState::Taxiing || Taxi == ETaxiState::Braking || Taxi == ETaxiState::Holding) ? TEXT("Tow")
			: Taxi == ETaxiState::Holding ? TEXT("Holding")
			: Taxi == ETaxiState::Taxiing || Taxi == ETaxiState::Braking ? (Info.bArrival ? TEXT("Taxi in") : TEXT("Taxi out"))
			: TEXT("Parked");
		Info.Stand = Aircraft->Identity->Stand ? Aircraft->Identity->Stand->StandTag.ToString().Replace(TEXT("Stand.EHAM."), TEXT("")) : FString();
		const ATaxiRoute* Route = Aircraft->TaxiController->Route ? Aircraft->TaxiController->Route.Get() : Aircraft->TaxiController->GetTemporaryRoute();
		Info.Route = Route ? Route->RouteTag.ToString() : Aircraft->Identity->AssignedTaxiRoute.ToString();
		Info.Crossings = RouteCrossings(Route);
		Info.Runway = Aircraft->IsLanding() && Aircraft->GetLandingRoute() ? RunwayOfRoute(Aircraft->GetLandingRoute()->RouteTag.ToString()) : RunwayOfRoute(Info.Route);
		// The runway it was given, until it has a route (that runway is the one it really goes to)
		if (Director && !Director->GetDepartureRunway(Info.Callsign).IsEmpty() && !Info.bArrival && !Route)
		{
			Info.Runway = Director->GetDepartureRunway(Info.Callsign);
		}
		const FString Waiting = Aircraft->TaxiController->GetWaitingStopName();
		const EATCClearance Pending = ATrafficDirector::PendingClearance(Aircraft);
		Info.Clearance = Pending == EATCClearance::None ? FString() : ATrafficDirector::ClearanceLabel(Pending) + (Waiting.IsEmpty() || Waiting == TEXT("None") ? FString() : TEXT(" at ") + Waiting);
		Info.SpeedKt = Aircraft->Movement ? Aircraft->Movement->Speed / ATCUnits::KnotsToCms : 0.f;
		Info.Location = Aircraft->GetActorLocation();
		Info.AltitudeFt = FMath::Max(Info.Location.Z / 30.48f, 0.f);
		Info.HeadingDeg = FMath::Fmod(Aircraft->GetActorRotation().Yaw + 90.f + 360.f, 360.f);
		Info.bHeld = Aircraft->IsTowerHeld();
	}
	AircraftInfos.Sort([](const FOperatorAircraftInfo& A, const FOperatorAircraftInfo& B) { return A.Callsign.LexicalLess(B.Callsign); });
}

bool UOperatorSubsystem::FindAircraftInfo(FName Callsign, FOperatorAircraftInfo& Out) const
{
	if (const FOperatorAircraftInfo* Info = AircraftInfos.FindByPredicate([Callsign](const FOperatorAircraftInfo& Each) { return Each.Callsign == Callsign; }))
	{
		Out = *Info;
		return true;
	}
	return false;
}

void UOperatorSubsystem::Select(FName Callsign)
{
	Selected = Callsign;
	UpdateVRTools();
	Refresh();
}

bool UOperatorSubsystem::Command(FName Callsign, const FString& Verb, const FString& Arg, FString* OutWhy)
{
	auto Done = [this, OutWhy, Callsign, &Verb](bool bOk, const FString& Text)
	{
		if (OutWhy)
		{
			*OutWhy = Text;
		}
		Message(FString::Printf(TEXT("%s %s: %s"), *Callsign.ToString(), *Verb, *Text), !bOk);
		return bOk;
	};
	AATCAircraft* Aircraft = FindAircraft(Callsign);
	ATrafficDirector* Director = FindDirector();
	UWorld* World = GetWorld();
	if (!Aircraft || !World)
	{
		return Done(false, TEXT("no such aircraft"));
	}
	const FString What = Verb.ToLower();
	FString Why;
	if (What == TEXT("hold"))
	{
		if (!Aircraft->CanBeHeldFromTower())
		{
			return Done(false, TEXT("cannot be stopped now (in the air, on the runway or on a tug)"));
		}
		Aircraft->SetTowerHold(true);
		if (URadioSubsystem* Radio = World->GetSubsystem<URadioSubsystem>())
		{
			Radio->SayTowerHold(Callsign, true);
		}
		return Done(true, TEXT("holding position"));
	}
	if (What == TEXT("continue"))
	{
		if (Aircraft->IsTowerHeld())
		{
			Aircraft->SetTowerHold(false);
			if (URadioSubsystem* Radio = World->GetSubsystem<URadioSubsystem>())
			{
				Radio->SayTowerHold(Callsign, false);
			}
			return Done(true, TEXT("continues"));
		}
		// Not held: the clearance it waits for
		return Command(Callsign, TEXT("clear"), Arg, OutWhy);
	}
	if (What == TEXT("clear") || What == TEXT("taxi"))
	{
		const EATCClearance Pending = ATrafficDirector::PendingClearance(Aircraft);
		if (!Director || Pending == EATCClearance::None)
		{
			return Done(false, TEXT("waits for no clearance"));
		}
		const FString Label = ATrafficDirector::ClearanceLabel(Pending);
		return Director->GiveClearance(Aircraft) ? Done(true, Label + TEXT(" given")) : Done(false, Label + TEXT(" refused (runway closed or not ready)"));
	}
	if (What == TEXT("pushback") || What == TEXT("depart"))
	{
		if (Director && ATrafficDirector::PendingClearance(Aircraft) == EATCClearance::Pushback)
		{
			return Director->GiveClearance(Aircraft) ? Done(true, TEXT("pushback approved")) : Done(false, TEXT("pushback refused"));
		}
		if (!Director)
		{
			return Done(false, TEXT("no traffic"));
		}
		// The swept area first (section 24)
		AStand* Stand = Aircraft->Identity->Stand;
		const int32 Gate = Stand ? Director->FindGate(Stand->StandTag) : INDEX_NONE;
		const ATaxiRoute* Push = Stand && Gate != INDEX_NONE ? Stand->FindPushbackRoute(Director->Gates[Gate].PushbackOption) : nullptr;
		const FString Blocked = Push ? Director->CheckPushbackClearance(Aircraft, Push, GetDefault<UATCOperatorSettings>()->PushbackClearanceCm) : FString();
		if (!Blocked.IsEmpty())
		{
			return Done(false, TEXT("not safe: ") + Blocked);
		}
		return Director->DepartNow(Callsign, &Why) ? Done(true, TEXT("boarding done, pushes back")) : Done(false, Why);
	}
	if (What == TEXT("takeoff"))
	{
		if (Aircraft->IsLinedUpWaiting())
		{
			return Aircraft->ClearForTakeoff() ? Done(true, TEXT("cleared for takeoff")) : Done(false, TEXT("refused"));
		}
		const EATCClearance Pending = ATrafficDirector::PendingClearance(Aircraft);
		if (Director && (Pending == EATCClearance::LineUp || Pending == EATCClearance::Takeoff))
		{
			return Director->GiveClearance(Aircraft) ? Done(true, ATrafficDirector::ClearanceLabel(Pending) + TEXT(" given")) : Done(false, TEXT("refused (runway closed?)"));
		}
		return Done(false, TEXT("not at its runway yet"));
	}
	if (What == TEXT("land"))
	{
		if (Director && ATrafficDirector::PendingClearance(Aircraft) == EATCClearance::Land)
		{
			return Director->GiveClearance(Aircraft) ? Done(true, TEXT("cleared to land")) : Done(false, TEXT("refused (runway closed)"));
		}
		return Aircraft->ClearToLand() ? Done(true, TEXT("cleared to land")) : Done(false, TEXT("not on final or cleared already"));
	}
	if (What == TEXT("goaround"))
	{
		return Aircraft->GoAround(TEXT("instructed by the tower")) ? Done(true, TEXT("going around")) : Done(false, TEXT("cannot go around now (not on final)"));
	}
	if (What == TEXT("tow"))
	{
		UHangarTowSubsystem* Tows = World->GetSubsystem<UHangarTowSubsystem>();
		if (!Tows)
		{
			return Done(false, TEXT("no hangar tows on this map"));
		}
		if (!Aircraft->Identity->bTowToHangar && !Tows->Pick(Aircraft, Arg, Why))
		{
			return Done(false, Why);
		}
		return Tows->StartTow(Aircraft, &Why) ? Done(true, TEXT("tow started ") + Why) : Done(false, Why);
	}
	if (What == TEXT("remove"))
	{
		if (Aircraft->IsLanding() && !Aircraft->IsOnRunway())
		{
			Aircraft->Remove();
			return Done(true, TEXT("removed (was on final)"));
		}
		Aircraft->Remove();
		return Done(true, TEXT("removed"));
	}
	if (What == TEXT("runway"))
	{
		if (!Director || Arg.IsEmpty())
		{
			return Done(false, TEXT("runway <24|36L|18L|...>"));
		}
		Director->SetDepartureRunway(Callsign, Arg.ToUpper());
		const bool bPlanned = Aircraft->PushbackController->GetState() != EPushbackState::Parked;
		return Done(true, FString::Printf(TEXT("departs from %s%s"), *Arg.ToUpper(), bPlanned ? TEXT(" (its way is planned already: from its next departure)") : TEXT("")));
	}
	if (What == TEXT("select") || What == TEXT("follow"))
	{
		Select(Callsign);
		return Done(true, TEXT("selected"));
	}
	return Done(false, TEXT("unknown (hold, continue, clear, pushback, takeoff, land, goaround, tow, remove, runway <rwy>, select)"));
}

void UOperatorSubsystem::SetArrivalsPerHour(float PerHour)
{
	if (ATrafficDirector* Director = FindDirector())
	{
		Director->SetArrivalsPerHour(PerHour);
		Message(FString::Printf(TEXT("Landings an hour: %.0f (from the next one)"), Director->ArrivalsPerHour));
	}
}

float UOperatorSubsystem::GetArrivalsPerHour() const
{
	const ATrafficDirector* Director = FindDirector();
	return Director ? Director->ArrivalsPerHour : 0.f;
}

bool UOperatorSubsystem::GenerateArrival(const FString& Stand, const FString& Runway, const FString& Type, const FString& Airline, FString* OutWhy)
{
	ATrafficDirector* Director = FindDirector();
	FString Why;
	FName Callsign;
	const FGameplayTag StandTag = Stand.IsEmpty() ? FGameplayTag() : FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(Stand)), false);
	if (!Director || (!Stand.IsEmpty() && !StandTag.IsValid()) || !Director->SpawnArrivalNow(StandTag, Runway.ToUpper(), LoadType(Type), Airline.ToUpper(), NAME_None, &Callsign, &Why))
	{
		Why = !Director ? TEXT("no traffic") : Why.IsEmpty() ? FString::Printf(TEXT("no stand %s"), *Stand) : Why;
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(TEXT("Arrival not generated: ") + Why, true);
		return false;
	}
	FFlight& Flight = Flights.AddDefaulted_GetRef();
	Flight.Callsign = Callsign;
	Flight.Plan = TEXT("Arrive");
	Flight.bScenario = false;
	Flight.Runway = Runway;
	Message(FString::Printf(TEXT("Arrival %s generated%s"), *Callsign.ToString(), Runway.IsEmpty() ? TEXT("") : *(TEXT(" for runway ") + Runway.ToUpper())));
	return true;
}

bool UOperatorSubsystem::GenerateDeparture(const FString& Stand, const FString& Runway, const FString& Type, const FString& Airline, FString* OutWhy)
{
	ATrafficDirector* Director = FindDirector();
	FString Why = TEXT("no traffic");
	FName Callsign;
	bool bOk = false;
	if (Director)
	{
		TArray<FGameplayTag> Candidates;
		if (!Stand.IsEmpty())
		{
			Candidates.Add(FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(Stand)), false));
		}
		else
		{
			for (int32 Gate = 0; Gate < Director->Gates.Num(); ++Gate)
			{
				if (!Director->IsGateTaken(Gate))
				{
					Candidates.Insert(Director->Gates[Gate].Stand, Random.RandRange(0, Candidates.Num()));
				}
			}
			Why = TEXT("no free gate");
		}
		for (int32 Index = 0; Index < FMath::Min(Candidates.Num(), 40) && !bOk; ++Index)
		{
			bOk = Candidates[Index].IsValid() && Director->SpawnParkedNow(Candidates[Index], LoadType(Type), Airline.ToUpper(), NAME_None, 30.f, &Callsign, &Why);
		}
	}
	if (!bOk)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(TEXT("Departure not generated: ") + Why, true);
		return false;
	}
	if (!Runway.IsEmpty())
	{
		Director->SetDepartureRunway(Callsign, Runway.ToUpper());
	}
	FFlight& Flight = Flights.AddDefaulted_GetRef();
	Flight.Callsign = Callsign;
	Flight.Plan = TEXT("Depart");
	Flight.bScenario = false;
	Flight.Runway = Runway;
	Message(FString::Printf(TEXT("Departure %s generated, pushes back in 30 s%s"), *Callsign.ToString(), Runway.IsEmpty() ? TEXT("") : *(TEXT(", runway ") + Runway.ToUpper())));
	return true;
}

FString UOperatorSubsystem::RouteCrossings(const ATaxiRoute* Route)
{
	TArray<FString> Runways;
	if (Route)
	{
		for (const FTaxiStop& Stop : Route->GetAllStops())
		{
			const FString Name = Stop.Name.ToString();
			if (Name.StartsWith(TEXT("Runway crossing ")))
			{
				Runways.AddUnique(Name.RightChop(16));
			}
		}
	}
	return FString::Join(Runways, TEXT(" "));
}
