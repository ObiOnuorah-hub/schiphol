#include "PushbackControllerComponent.h"
#include "AircraftCommands.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCUnits.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiRoute.h"
#include "Engine/World.h"
#include "TimerManager.h"

UPushbackControllerComponent::UPushbackControllerComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

void UPushbackControllerComponent::BeginPlay()
{
	Super::BeginPlay();

	Movement = GetOwner()->FindComponentByClass<UAircraftMovementComponent>();
	if (Movement)
	{
		Movement->AddTickPrerequisiteComponent(this);
		Movement->OnPathEndReached.AddDynamic(this, &UPushbackControllerComponent::HandlePathEnd);
	}
}

void UPushbackControllerComponent::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	// Also called when the world is already gone (garbage collection after a level change): then there is no timer to clear
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(Timer);
	}
	if (IsValid(Tug))
	{
		Tug->Destroy();
	}
	// Its own planned pushback goes with it
	if (ATaxiRoute* Planned = PlannedPush.Get(); Planned && Planned->bTemporary && GetWorld())
	{
		Planned->Destroy();
	}
	Super::EndPlay(EndPlayReason);
}

float UPushbackControllerComponent::GetPushSpeedCms() const
{
	return AircraftType ? AircraftType->GetPushbackSpeedCms() : 3.f * ATCUnits::KnotsToCms;
}

float UPushbackControllerComponent::GetPushSeconds() const
{
	return PushStartedAt >= 0.f && GetWorld() ? GetWorld()->GetTimeSeconds() - PushStartedAt : 0.f;
}

float UPushbackControllerComponent::CrewTime(float Seconds) const
{
	const EWakeCategory Wake = AircraftType ? AircraftType->WakeCategory : EWakeCategory::Medium;
	return FMath::Max(Seconds * (Wake == EWakeCategory::Super ? 1.6f : Wake == EWakeCategory::Heavy ? 1.3f : 1.f) * FMath::FRandRange(0.85f, 1.2f), 0.01f);
}

void UPushbackControllerComponent::SetPlannedPushback(ATaxiRoute* Route, const FString& Face)
{
	ATaxiRoute* Old = PlannedPush.Get();
	PlannedPush = Route;
	PlannedFace = Route ? Face : FString();
	if (Old && Old != Route && Old->bTemporary && Old != PushRoute.Get())
	{
		Old->Destroy();
	}
}

FString UPushbackControllerComponent::GetFace() const
{
	if (PlannedPush.IsValid() && !PlannedFace.IsEmpty())
	{
		return PlannedFace;
	}
	const AStand* Own = Stand.IsValid() ? Stand.Get() : nullptr;
	if (!Own)
	{
		const UAircraftIdentityComponent* Identity = GetOwner() ? GetOwner()->FindComponentByClass<UAircraftIdentityComponent>() : nullptr;
		Own = Identity ? Identity->Stand.Get() : nullptr;
	}
	FString Face = Own && Own->PushbackOptions.Num() > 0 ? Own->PushbackOptions[0].OptionTag.ToString() : FString();
	Face.RemoveFromStart(TEXT("Pushback.Face"));
	return Face;
}

void UPushbackControllerComponent::SetState(EPushbackState NewState)
{
	if (NewState != State)
	{
		const EPushbackState OldState = State;
		State = NewState;
		OnPushbackStateChanged.Broadcast(OldState, NewState);
	}
}

bool UPushbackControllerComponent::RequestPushback(const FPushbackRequest& Request, AStand* FromStand)
{
	if (State != EPushbackState::Parked && State != EPushbackState::Completed)
	{
		return false;
	}

	// The one the planner made for it (its nose towards its runway), else the stand's own
	ATaxiRoute* Route = PlannedPush.IsValid() ? PlannedPush.Get() : FromStand ? FromStand->FindPushbackRoute(Request.OptionTag) : nullptr;
	if (!Route || !Movement)
	{
		UE_LOG(LogATC, Warning, TEXT("%s: no pushback route %s at stand %s."), *GetOwner()->GetName(),
			*Request.OptionTag.ToString(), FromStand ? *FromStand->StandTag.ToString() : TEXT("none"));
		return false;
	}

	ActiveRequest = Request;
	Stand = FromStand;
	PushRoute = Route;
	State = EPushbackState::Parked;
	SetState(EPushbackState::Requested);

	if (!Request.bRequiresApproval)
	{
		StartTugConnect();
	}
	return true;
}

void UPushbackControllerComponent::ApprovePushback(bool bApproved)
{
	if (State != EPushbackState::Requested)
	{
		return;
	}
	if (bApproved)
	{
		StartTugConnect();
	}
	else
	{
		SetState(EPushbackState::Parked);
	}
}

void UPushbackControllerComponent::StartTugConnect()
{
	SetState(EPushbackState::TugConnecting);

	if (TugClass)
	{
		USceneComponent* AttachTo = GetOwner()->GetRootComponent();
		TInlineComponentArray<USceneComponent*> Components(GetOwner());
		for (USceneComponent* Component : Components)
		{
			if (Component->GetFName() == TEXT("NoseGear"))
			{
				AttachTo = Component;
			}
		}
		Tug = GetWorld()->SpawnActor<AActor>(TugClass, AttachTo->GetComponentTransform());
		if (Tug)
		{
			Tug->AttachToComponent(AttachTo, FAttachmentTransformRules::KeepWorldTransform);
		}
	}

	GetWorld()->GetTimerManager().SetTimer(Timer, this, &UPushbackControllerComponent::StartPushing, CrewTime(TugConnectTime));
}

void UPushbackControllerComponent::StartPushing()
{
	ATaxiRoute* Route = PushRoute.Get();
	if (!Route)
	{
		SetState(EPushbackState::Parked);
		return;
	}

	// The route starts at the stand: the aircraft drives it forward along the spline, nose pointing back to the gate
	const float StartDistance = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, GetOwner()->GetActorLocation());

	// The whole path must be free, from the nose at the gate to the tail at the end of the push, and nobody may come
	// towards the aircraft on the taxi route it takes afterwards: otherwise the tug stays connected and asks again every second
	if (UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>())
	{
		FTaxiClaimRequest Request;
		Request.Route = Route;
		Request.LengthCm = AircraftType ? AircraftType->GetLengthCm() : 3950.f;
		Request.NoseOffsetCm = AircraftType ? AircraftType->GetNoseOffsetCm() : 2034.f;
		Request.HalfSpanCm = AircraftType ? AircraftType->GetHalfSpanCm() : 1790.f;
		Request.bTailFirst = true;
		Request.RearCm = StartDistance - Request.NoseOffsetCm - 1000.f;
		Request.FrontCm = Route->GetLength() + Request.LengthCm - Request.NoseOffsetCm + 1000.f;
		FTaxiClaimRequest After = Request;
		After.Route = ActiveRequest.TaxiRouteAfter;
		After.bTailFirst = false;
		if (After.Route)
		{
			const float TaxiStart = UAircraftMovementComponent::GetDistanceClosestTo(After.Route->Spline, Route->GetLocationAt(Route->GetLength()));
			After.RearCm = TaxiStart - After.LengthCm;
			After.FrontCm = TaxiStart + After.NoseOffsetCm + FMath::Max(ReserveAheadM * ATCUnits::MetersToCm, 5000.f);
		}
		AActor* Blocker = nullptr;
		const bool bAfterFree = !After.Route || Network->ReserveTwoWay(GetOwner(), After, Blocker);
		const bool bFree = bAfterFree && Network->ClaimStretch(GetOwner(), Request, Blocker);
		if (!bFree)
		{
			Network->CancelReservations(GetOwner());
			if (Blocker && Blocker != WaitingFor.Get())
			{
				const FString Self = GetOwner()->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(GetOwner()).ToString() : GetOwner()->GetName();
				const FString Other = Blocker->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(Blocker).ToString() : Blocker->GetName();
				UE_LOG(LogATC, Display, TEXT("%s: pushback waits for %s"), *Self, *Other);
			}
			WaitingFor = Blocker;
			GetWorld()->GetTimerManager().SetTimer(Timer, this, &UPushbackControllerComponent::StartPushing, 1.f);
			return;
		}
	}
	WaitingFor = nullptr;
	Movement->SetPath(Route->Spline, ETravelDirection::Forward, false, StartDistance);
	// A tug gets two hundred tonnes going slowly
	Movement->AccelerationCms2 = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy ? 12.f : 20.f;
	Movement->SetTargetSpeed(GetPushSpeedCms());
	PushStartedAt = GetWorld()->GetTimeSeconds();
	SetState(EPushbackState::Pushing);

	if (AStand* FromStand = Stand.Get())
	{
		FromStand->Vacate();
	}
}

void UPushbackControllerComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	if (State != EPushbackState::Pushing && State != EPushbackState::Stopping)
	{
		return;
	}

	const float Decel = AircraftType ? AircraftType->GetDecelerationCms2() * 0.25f : 25.f;  // gentle with a tug
	Movement->bUrgent = false;
	if (bTowerHold)
	{
		Movement->SetTargetSpeed(0.f);
		return;
	}
	const float Remaining = Movement->GetRemainingDistance();
	float Target = FMath::Min(GetPushSpeedCms(), FMath::Sqrt(2.f * Decel * Remaining));
	Target = FMath::Max(Target, FMath::Min(15.f, Remaining / FMath::Max(DeltaTime, 0.001f)));
	Movement->SetTargetSpeed(Target);

	if (State == EPushbackState::Pushing && Remaining <= Movement->GetBrakingDistance() + 300.f)
	{
		SetState(EPushbackState::Stopping);
	}
}

void UPushbackControllerComponent::HandlePathEnd()
{
	if (State != EPushbackState::Pushing && State != EPushbackState::Stopping)
	{
		return;
	}

	Movement->StopImmediately();
	SetState(EPushbackState::TugDisconnecting);
	// A tow: the tug stays on, the driver only changes direction
	GetWorld()->GetTimerManager().SetTimer(Timer, this, &UPushbackControllerComponent::Finish, ActiveRequest.bTow ? FMath::FRandRange(5.f, 8.f) : CrewTime(TugDisconnectTime));
}

void UPushbackControllerComponent::Finish()
{
	if (Tug)
	{
		Tug->Destroy();
		Tug = nullptr;
	}
	PushStartedAt = -1.f;
	Movement->ApplyAircraftType(AircraftType);
	const bool bHeavy = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy;
	if (ActiveRequest.bTow)
	{
		Movement->AccelerationCms2 = FMath::Min(Movement->AccelerationCms2, bHeavy ? 15.f : 25.f);   // pulled by the tug
	}
	SetState(EPushbackState::Completed);

	// The flight deck runs its after-start checklist and asks for taxi; then it rolls
	if (ActiveRequest.bAutoTaxi && ActiveRequest.TaxiRouteAfter)
	{
		GetWorld()->GetTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			UTaxiControllerComponent* Taxi = GetOwner() ? GetOwner()->FindComponentByClass<UTaxiControllerComponent>() : nullptr;
			// (Arrived: the taxi-in of its arrival; not when it is on its way already, sent by a controller)
			if (Taxi && State == EPushbackState::Completed && (Taxi->GetState() == ETaxiState::Idle || Taxi->GetState() == ETaxiState::Arrived) && ActiveRequest.TaxiRouteAfter)
			{
				Taxi->StartTaxi(ActiveRequest.TaxiRouteAfter);
			}
		}), ActiveRequest.bTow ? FMath::FRandRange(1.f, 3.f) : FMath::Max(FMath::FRandRange(float(TaxiClearanceSeconds.X), float(TaxiClearanceSeconds.Y)), 0.01f), false);
	}
}

void UPushbackControllerComponent::ResetAfterTow()
{
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearTimer(Timer);
	}
	PushRoute = nullptr;
	SetPlannedPushback(nullptr, FString());
	Stand = nullptr;
	PushStartedAt = -1.f;
	State = EPushbackState::Parked;
}
