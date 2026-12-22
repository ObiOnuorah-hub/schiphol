// The instructor's events (section 20 of the spec): something unexpected the trainee has to deal with. Each one can be
// started, stopped, reset and repeated. Nothing stays stuck: a held aircraft is let go after its time (at most 10 minutes)
// and when the event stops; an aircraft on a runway is never held there (it is held once it is off it).

#include "OperatorSubsystem.h"
#include "ATCUnits.h"
#include "ATCGameplayTags.h"
#include "ATCAircraft.h"
#include "AircraftIdentityComponent.h"
#include "PushbackControllerComponent.h"
#include "RoadTrafficSubsystem.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiPlanner.h"
#include "TrafficDirector.h"
#include "TrafficSubsystem.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TimerManager.h"

namespace
{
	float DefaultSeconds(EOperatorEvent Event)
	{
		switch (Event)
		{
		case EOperatorEvent::TechnicalIssue: return 180.f;
		case EOperatorEvent::PushbackDelay: return 90.f;
		case EOperatorEvent::RunwayClosure: return 300.f;
		case EOperatorEvent::AlternativeTaxiRoute: return 0.f;
		case EOperatorEvent::BlockedServiceRoad: return 300.f;
		case EOperatorEvent::GoAround: return 300.f;
		case EOperatorEvent::CrossingTraffic: return 45.f;
		default: return 40.f;
		}
	}

	/** Held on the ground where it does not stand in anyone's runway. */
	bool CanHoldSafely(const AATCAircraft* Aircraft)
	{
		return Aircraft && Aircraft->CanBeHeldFromTower() && !Aircraft->TaxiController->IsCrossingRunway() && !Aircraft->IsOnRunway()
			&& !(Aircraft->TaxiController->IsPastHoldingPoint() && Aircraft->IsLinedUpWaiting());
	}

	bool IsTaxiing(const AATCAircraft* Aircraft)
	{
		const ETaxiState State = Aircraft->TaxiController->GetState();
		return (State == ETaxiState::Taxiing || State == ETaxiState::Braking) && !Aircraft->IsLanding() && !Aircraft->IsTakingOff();
	}

	bool IsParkedDeparture(const AATCAircraft* Aircraft)
	{
		return Aircraft->Identity->bRemoveAtRouteEnd && Aircraft->PushbackController->GetState() == EPushbackState::Parked && !Aircraft->IsLanding();
	}
}

bool UOperatorSubsystem::IsEventActive(EOperatorEvent Event) const
{
	return Events[int32(Event)].bActive;
}

FString UOperatorSubsystem::DescribeEvent(EOperatorEvent Event) const
{
	const FEventRun& Run = Events[int32(Event)];
	if (!Run.bActive)
	{
		return FString::Printf(TEXT("%s: off%s"), ATCOperator::EventName(Event), Run.Count > 0 ? *FString::Printf(TEXT(" (%dx so far)"), Run.Count) : TEXT(""));
	}
	const UWorld* World = GetWorld();
	const double Left = Run.Seconds > 0.f && World ? Run.Seconds - (World->GetTimeSeconds() - Run.StartedAt) : -1.0;
	return FString::Printf(TEXT("%s: %s%s%s"), ATCOperator::EventName(Event), Run.bArmed ? TEXT("waiting for its moment, ") : TEXT(""), *Run.Detail,
		Left >= 0.0 ? *FString::Printf(TEXT(" (%.0f s left)"), Left) : TEXT(""));
}

AATCAircraft* UOperatorSubsystem::PickEventAircraft(const FString& Target, TFunctionRef<bool(const AATCAircraft*)> Fits) const
{
	if (!Target.IsEmpty())
	{
		AATCAircraft* Named = FindAircraft(FName(*Target.ToUpper()));
		return Named && Fits(Named) ? Named : nullptr;
	}
	// Not one another event holds already (22-12-2026: a technical issue and a taxi stop took the same aircraft)
	auto Free = [this](const AATCAircraft* Aircraft)
	{
		for (const FEventRun& Run : Events)
		{
			if (Run.bActive && Run.Held.Contains(Aircraft->Identity->Callsign))
			{
				return false;
			}
		}
		return true;
	};
	if (AATCAircraft* Chosen = FindAircraft(Selected); Chosen && Fits(Chosen) && Free(Chosen))
	{
		return Chosen;
	}
	TArray<AATCAircraft*> Candidates;
	for (AATCAircraft* Aircraft : TActorRange<AATCAircraft>(GetWorld()))
	{
		if (Aircraft->Identity && Fits(Aircraft) && Free(Aircraft))
		{
			Candidates.Add(Aircraft);
		}
	}
	return Candidates.Num() > 0 ? Candidates[FMath::RandRange(0, Candidates.Num() - 1)] : nullptr;
}

void UOperatorSubsystem::HoldForEvent(EOperatorEvent Event, AATCAircraft* Aircraft, const FString& Radio)
{
	FEventRun& Run = Events[int32(Event)];
	if (!Aircraft)
	{
		return;
	}
	const FName Callsign = Aircraft->Identity->Callsign;
	Aircraft->SetTowerHold(true);
	Run.Held.AddUnique(Callsign);
	Run.bArmed = false;
	Run.Detail = FString::Printf(TEXT("%s holds"), *Callsign.ToString());
	SayRadio(Callsign, true, Radio);
	// Let go after its time, at most 10 minutes (never stuck)
	const float Hold = FMath::Clamp(Run.Seconds > 0.f ? Run.Seconds : 600.f, 5.f, 600.f);
	Run.StartedAt = GetWorld()->GetTimeSeconds();
	Run.Seconds = Hold;
	GetWorld()->GetTimerManager().SetTimer(Run.Timer, FTimerDelegate::CreateWeakLambda(this, [this, Event]() { EndEvent(Event, TEXT("time up")); }), Hold, false);
	Message(FString::Printf(TEXT("Event %s: %s held for %.0f s"), ATCOperator::EventName(Event), *Callsign.ToString(), Hold));
}

bool UOperatorSubsystem::StartEvent(EOperatorEvent Event, const FString& InTarget, float Seconds, FString* OutWhy)
{
	UWorld* World = GetWorld();
	ATrafficDirector* Director = FindDirector();
	auto Fail = [this, OutWhy, Event](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		Message(FString::Printf(TEXT("Event %s: %s"), ATCOperator::EventName(Event), *Why), true);
		return false;
	};
	if (!World || !Director)
	{
		return Fail(TEXT("no traffic"));
	}
	if (Events[int32(Event)].bActive)
	{
		EndEvent(Event, TEXT("started again"));
	}
	FEventRun& Run = Events[int32(Event)];
	const FString Target = InTarget.TrimStartAndEnd();
	Run.Target = Target;
	Run.Seconds = Seconds >= 0.f ? Seconds : DefaultSeconds(Event);
	Run.StartedAt = World->GetTimeSeconds();
	Run.Held.Reset();
	Run.Detail.Reset();
	Run.bArmed = false;
	switch (Event)
	{
	case EOperatorEvent::TechnicalIssue:
	case EOperatorEvent::TaxiStop:
	{
		const bool bTech = Event == EOperatorEvent::TechnicalIssue;
		AATCAircraft* Aircraft = PickEventAircraft(Target, [](const AATCAircraft* Each) { return IsTaxiing(Each) && CanHoldSafely(Each); });
		if (Aircraft)
		{
			HoldForEvent(Event, Aircraft, bTech ? TEXT("Schiphol Tower, {cs}, we have a hydraulic warning, stopping here, we need a few minutes, will call you back")
				: TEXT("{cs}, stopping on the taxiway, we have a warning light, standby"));
		}
		else if (bTech)
		{
			// A parked one: its pushback waits (held when the tug comes)
			const AATCAircraft* Parked = PickEventAircraft(Target, [](const AATCAircraft* Each) { return IsParkedDeparture(Each); });
			if (!Parked)
			{
				return Fail(Target.IsEmpty() ? TEXT("no aircraft taxiing or parked for it") : FString::Printf(TEXT("%s is not taxiing or parked"), *Target));
			}
			Run.Target = Parked->Identity->Callsign.ToString();
			Run.bArmed = true;
			Run.Detail = FString::Printf(TEXT("%s: technical problem before its pushback"), *Run.Target);
		}
		else
		{
			return Fail(Target.IsEmpty() ? TEXT("no aircraft taxiing (off the runways) now") : FString::Printf(TEXT("%s is not taxiing (or is on a runway)"), *Target));
		}
		break;
	}
	case EOperatorEvent::PushbackDelay:
	{
		// The next pushback (or this aircraft's): held when its tug connects
		if (!Target.IsEmpty() && !FindAircraft(FName(*Target.ToUpper())))
		{
			return Fail(FString::Printf(TEXT("no aircraft %s"), *Target));
		}
		AATCAircraft* Now = PickEventAircraft(Target, [](const AATCAircraft* Each)
		{
			const EPushbackState State = Each->PushbackController->GetState();
			return State == EPushbackState::TugConnecting || State == EPushbackState::Pushing;
		});
		if (Now && (!Target.IsEmpty() || Now->PushbackController->GetState() == EPushbackState::TugConnecting))
		{
			HoldForEvent(Event, Now, TEXT("{cs}, the tug has a problem, our pushback is delayed, standby"));
		}
		else
		{
			Run.bArmed = true;
			Run.Detail = Target.IsEmpty() ? TEXT("the next pushback is delayed") : FString::Printf(TEXT("%s's pushback is delayed"), *Target.ToUpper());
		}
		break;
	}
	case EOperatorEvent::RunwayClosure:
	{
		const FString Runway = Target.IsEmpty() ? Director->GetArrivalRunway() : Target.ToUpper();
		if (Runway.IsEmpty())
		{
			return Fail(TEXT("no runway"));
		}
		if (IsRunwayClosed(Runway))
		{
			return Fail(FString::Printf(TEXT("%s is closed already"), *Runway));
		}
		SetRunwayClosed(Runway, true);
		Run.Target = Runway;
		Run.Detail = FString::Printf(TEXT("runway %s closed (debris on the runway)"), *Runway);
		break;
	}
	case EOperatorEvent::AlternativeTaxiRoute:
	{
		const FString Taxiways = Target.IsEmpty() ? FString(TEXT("A")) : Target.ToUpper();
		TArray<FString> Parts;
		Taxiways.ParseIntoArray(Parts, TEXT(","));
		for (FString& Part : Parts)
		{
			ATCTaxiPlanner::AvoidedTaxiways().Add(FName(*Part.TrimStartAndEnd()));
		}
		Run.Target = Taxiways;
		Run.Detail = FString::Printf(TEXT("taxiway %s closed for new routes (works), aircraft already on their way keep it"), *Taxiways);
		break;
	}
	case EOperatorEvent::BlockedServiceRoad:
	{
		URoadTrafficSubsystem* Roads = World->GetSubsystem<URoadTrafficSubsystem>();
		if (!Roads || !Roads->GetRoads())
		{
			return Fail(TEXT("no road traffic on this map"));
		}
		// Where: an aircraft's or a stand's place, else the selected aircraft's, else D57
		FVector Point = FVector::ZeroVector;
		bool bPoint = false;
		const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
		if (const AATCAircraft* Aircraft = !Target.IsEmpty() ? FindAircraft(FName(*Target.ToUpper())) : FindAircraft(Selected))
		{
			Point = Aircraft->GetActorLocation();
			bPoint = true;
		}
		const FString StandName = Target.IsEmpty() ? FString(TEXT("D57")) : Target;
		const AStand* Stand = !bPoint && Traffic ? Traffic->FindStand(FGameplayTag::RequestGameplayTag(FName(*ATCOperator::StandTagName(StandName)), false)) : nullptr;
		if (Stand)
		{
			Point = Stand->GetParkingTransform().GetLocation();
			bPoint = true;
		}
		FVector Where;
		if (!bPoint || !Roads->BlockRoadNear(Point, 2500.f, Where))
		{
			return Fail(bPoint ? TEXT("no service road within 300 m") : FString::Printf(TEXT("no aircraft or stand %s"), *Target));
		}
		// Traffic cones on it, for the trainee to see
		UStaticMesh* Cone = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cone.Cone"));
		UMaterialInterface* Base = LoadObject<UMaterialInterface>(nullptr, TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial"));
		for (int32 Index = 0; Cone && Index < 5; ++Index)
		{
			const float Angle = Index * 72.f;
			const FVector At = Where + FVector(FMath::Cos(FMath::DegreesToRadians(Angle)), FMath::Sin(FMath::DegreesToRadians(Angle)), 0.f) * 350.f + FVector(0.f, 0.f, 35.f);
			FActorSpawnParameters Params;
			Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			Params.ObjectFlags |= RF_Transient;
			AStaticMeshActor* Prop = World->SpawnActor<AStaticMeshActor>(At, FRotator::ZeroRotator, Params);
			if (!Prop)
			{
				continue;
			}
			Prop->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
			Prop->GetStaticMeshComponent()->SetStaticMesh(Cone);
			Prop->GetStaticMeshComponent()->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Prop->SetActorScale3D(FVector(0.45f, 0.45f, 0.7f));
			if (UMaterialInstanceDynamic* Orange = Base ? UMaterialInstanceDynamic::Create(Base, Prop) : nullptr)
			{
				Orange->SetVectorParameterValue(TEXT("Color"), FLinearColor(1.f, 0.25f, 0.f));
				Prop->GetStaticMeshComponent()->SetMaterial(0, Orange);
			}
			Run.Props.Add(Prop);
		}
		Run.Detail = FString::Printf(TEXT("service road blocked at %.0f %.0f m, vehicles wait"), Where.X / 100.0, Where.Y / 100.0);
		break;
	}
	case EOperatorEvent::GoAround:
	{
		Run.bArmed = true;
		Run.Detail = Target.IsEmpty() ? TEXT("the next landing within 4 km goes around") : FString::Printf(TEXT("%s goes around"), *Target.ToUpper());
		// Looked at every second until it has happened
		World->GetTimerManager().SetTimer(Run.Poll, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			FEventRun& Going = Events[int32(EOperatorEvent::GoAround)];
			AATCAircraft* Landing = PickEventAircraft(Going.Target, [](const AATCAircraft* Each)
			{
				return Each->IsLanding() && !Each->IsOnRunway() && Each->GetLandingToGoM() > 300.f && Each->GetLandingToGoM() < 4000.f;
			});
			if (Landing && Landing->GoAround(TEXT("instructor: go-around (runway not clear)")))
			{
				const FName Callsign = Landing->Identity->Callsign;
				SayRadio(Callsign, false, TEXT("{cs}, go around, I say again, go around, runway not clear"));
				SayRadio(Callsign, true, TEXT("Going around, {cs}"));
				Message(FString::Printf(TEXT("Event Go-around: %s goes around"), *Callsign.ToString()));
				EndEvent(EOperatorEvent::GoAround, TEXT("done"));
			}
		}), 1.f, true, 0.f);
		break;
	}
	case EOperatorEvent::CrossingTraffic:
	{
		// A taxiing aircraft now (give way), else the next one that reaches a runway crossing waits longer there
		AATCAircraft* Aircraft = !Target.IsEmpty() ? PickEventAircraft(Target, [](const AATCAircraft* Each) { return IsTaxiing(Each) && CanHoldSafely(Each); }) : nullptr;
		if (Aircraft)
		{
			HoldForEvent(Event, Aircraft, TEXT("{cs}, holding position, giving way to the crossing traffic"));
		}
		else
		{
			Run.bArmed = true;
			Run.Detail = TEXT("the next aircraft at a runway crossing waits for crossing traffic");
		}
		break;
	}
	default:
		return Fail(TEXT("unknown event"));
	}
	Run.bActive = true;
	++Run.Count;
	// Its time (not for the holds: HoldForEvent sets theirs when the hold starts; an armed one waits at most its time too)
	if (Run.Seconds > 0.f && !World->GetTimerManager().IsTimerActive(Run.Timer))
	{
		World->GetTimerManager().SetTimer(Run.Timer, FTimerDelegate::CreateWeakLambda(this, [this, Event]() { EndEvent(Event, TEXT("time up")); }), Run.Seconds, false);
	}
	if (!Run.Detail.IsEmpty())
	{
		Message(FString::Printf(TEXT("Event %s: %s"), ATCOperator::EventName(Event), *Run.Detail));
	}
	return true;
}

void UOperatorSubsystem::EventAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
	if (!Aircraft)
	{
		Aircraft = FindAircraft(Callsign);
	}
	if (!Aircraft)
	{
		return;
	}
	auto Matches = [&Callsign](const FEventRun& Run) { return Run.Target.IsEmpty() || FName(*Run.Target.ToUpper()) == Callsign; };
	// The pushback delayed, or the technical problem before it: when the tug connects
	if (EventTag == TAG_ATC_Event_Pushback_State && Detail == TEXT("TugConnecting"))
	{
		for (const EOperatorEvent Event : { EOperatorEvent::PushbackDelay, EOperatorEvent::TechnicalIssue })
		{
			FEventRun& Run = Events[int32(Event)];
			if (Run.bActive && Run.bArmed && Matches(Run))
			{
				HoldForEvent(Event, Aircraft, Event == EOperatorEvent::PushbackDelay ? TEXT("{cs}, the tug has a problem, our pushback is delayed, standby")
					: TEXT("Schiphol Tower, {cs}, we have a hydraulic warning, we stay on the stand a few minutes"));
				return;
			}
		}
	}
	// At a runway crossing: it gives way to crossing traffic (held where it waits, short of the runway)
	FEventRun& Crossing = Events[int32(EOperatorEvent::CrossingTraffic)];
	if (EventTag == TAG_ATC_Event_Taxi_StopReached && Detail.StartsWith(TEXT("Runway crossing")) && Crossing.bActive && Crossing.bArmed && Matches(Crossing))
	{
		HoldForEvent(EOperatorEvent::CrossingTraffic, Aircraft, TEXT("{cs}, holding short, we see the crossing traffic"));
	}
	// A held aircraft that is gone: nothing to let go any more
	if (EventTag == TAG_ATC_Event_Traffic_Removed)
	{
		for (FEventRun& Run : Events)
		{
			Run.Held.Remove(Callsign);
		}
	}
}

void UOperatorSubsystem::EndEvent(EOperatorEvent Event, const FString& Why)
{
	FEventRun& Run = Events[int32(Event)];
	UWorld* World = GetWorld();
	if (World)
	{
		World->GetTimerManager().ClearTimer(Run.Timer);
		World->GetTimerManager().ClearTimer(Run.Poll);
	}
	if (!Run.bActive)
	{
		return;
	}
	Run.bActive = false;
	Run.bArmed = false;
	// Everything it did undone: holds let go, runway open, taxiway and road free, cones away
	for (const FName Callsign : Run.Held)
	{
		if (AATCAircraft* Aircraft = FindAircraft(Callsign); Aircraft && Aircraft->IsTowerHeld())
		{
			Aircraft->SetTowerHold(false);
			SayRadio(Callsign, true, Event == EOperatorEvent::PushbackDelay ? TEXT("{cs}, tug fixed, ready for pushback")
				: Event == EOperatorEvent::TechnicalIssue ? TEXT("{cs}, problem solved, ready to continue")
				: Event == EOperatorEvent::CrossingTraffic ? TEXT("{cs}, traffic passed, continuing") : TEXT("{cs}, warning gone, continuing"));
		}
	}
	Run.Held.Reset();
	if (Event == EOperatorEvent::RunwayClosure && !Run.Target.IsEmpty() && IsRunwayClosed(Run.Target))
	{
		SetRunwayClosed(Run.Target, false);
	}
	if (Event == EOperatorEvent::AlternativeTaxiRoute)
	{
		ATCTaxiPlanner::AvoidedTaxiways().Reset();
		TArray<FString> Parts;
		ActiveConfig.AvoidTaxiways.ParseIntoArray(Parts, TEXT(","));
		for (FString& Part : Parts)
		{
			if (Active != EOperatorScenario::None && !Part.TrimStartAndEnd().IsEmpty())
			{
				ATCTaxiPlanner::AvoidedTaxiways().Add(FName(*Part.TrimStartAndEnd().ToUpper()));
			}
		}
	}
	if (Event == EOperatorEvent::BlockedServiceRoad)
	{
		if (URoadTrafficSubsystem* Roads = World ? World->GetSubsystem<URoadTrafficSubsystem>() : nullptr)
		{
			Roads->ClearRoadBlocks();
		}
		for (const TWeakObjectPtr<AActor>& Prop : Run.Props)
		{
			if (AActor* Actor = Prop.Get())
			{
				Actor->Destroy();
			}
		}
		Run.Props.Reset();
	}
	Message(FString::Printf(TEXT("Event %s ended (%s)"), ATCOperator::EventName(Event), *Why));
}

void UOperatorSubsystem::StopEvent(EOperatorEvent Event)
{
	EndEvent(Event, TEXT("stopped by the operator"));
}

void UOperatorSubsystem::ResetEvents()
{
	for (int32 Index = 0; Index < NumEvents; ++Index)
	{
		EndEvent(EOperatorEvent(Index), TEXT("reset"));
		Events[Index].Count = 0;
	}
}

bool UOperatorSubsystem::RepeatEvent(EOperatorEvent Event, FString* OutWhy)
{
	const FEventRun& Run = Events[int32(Event)];
	return StartEvent(Event, Run.Target, Run.Count > 0 ? Run.Seconds : -1.f, OutWhy);
}
