#include "ATCAircraft.h"
#include "AircraftIdentityComponent.h"
#include "AircraftLightsComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCGameplayTags.h"
#include "ATCSoundComponent.h"
#include "ATCUnits.h"
#include "PushbackControllerComponent.h"
#include "Stand.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Algo/BinarySearch.h"
#include "Engine/World.h"
#include "TimerManager.h"
#include "UObject/ConstructorHelpers.h"
#include "HAL/IConsoleManager.h"

static TAutoConsoleVariable<int32> CVarAircraftAnimation(TEXT("atc.AircraftAnimation"), 1,
	TEXT("Gear folding and spinning fans (world position offset on the aircraft): 1 = on, 0 = off (gear always down, fans still). ")
	TEXT("The render profiles set it on (VR and desktop; off on the desktop 23-12-2026 for a GPU hang that came with odd view sizes, see UATCSimSettings)"));

static TAutoConsoleVariable<float> CVarGearOverride(TEXT("atc.GearOverride"), -1.f,
	TEXT("Check the gear animation: 0..1 = every aircraft's gear that far up (1 = folded away), -1 = normal (up after takeoff)"));

static TAutoConsoleVariable<float> CVarCrosswindShare(TEXT("atc.CrosswindShare"), 0.25f,
	TEXT("Share of landings that come in with a gusty crosswind (wings rocking, a bigger wander); 1 = all, for tests"));

AATCAircraft::AATCAircraft()
{
	// Ticks only during the takeoff: on the ground the components move the aircraft
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	// Traffic is spawned at runtime and moves around: never streamed out by World Partition (an editor-only setting)
#if WITH_EDITORONLY_DATA
	bIsSpatiallyLoaded = false;
#endif

	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("MainGear"));
	RootComponent->SetMobility(EComponentMobility::Movable);

	Body = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Body"));
	Body->SetupAttachment(RootComponent);
	Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	// The gear and the fans move by world position offset (TickAnimation): the shadow follows the aircraft, not the fan blades
	Body->ShadowCacheInvalidationBehavior = EShadowCacheInvalidationBehavior::Rigid;

	Wings = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("Wings"));
	Wings->SetupAttachment(RootComponent);
	Wings->SetCollisionEnabled(ECollisionEnabled::NoCollision);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> Cube(TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (Cube.Succeeded())
	{
		Body->SetStaticMesh(Cube.Object);
		Wings->SetStaticMesh(Cube.Object);
	}

	NoseGear = CreateDefaultSubobject<USceneComponent>(TEXT("NoseGear"));
	NoseGear->SetupAttachment(RootComponent);

	Movement = CreateDefaultSubobject<UAircraftMovementComponent>(TEXT("Movement"));
	TaxiController = CreateDefaultSubobject<UTaxiControllerComponent>(TEXT("TaxiController"));
	PushbackController = CreateDefaultSubobject<UPushbackControllerComponent>(TEXT("PushbackController"));
	Identity = CreateDefaultSubobject<UAircraftIdentityComponent>(TEXT("Identity"));

	EngineSound = CreateDefaultSubobject<UATCSoundComponent>(TEXT("EngineSound"));
	EngineSound->SetupAttachment(RootComponent);

	AircraftLights = CreateDefaultSubobject<UAircraftLightsComponent>(TEXT("AircraftLights"));
	AircraftLights->SetupAttachment(RootComponent);
}

float AATCAircraft::GetEngineThrust() const
{
	if (bTakingOff || bGoingAround)
	{
		return 1.f;
	}
	if (bLanding)
	{
		return LandingToGoCm < 0.f ? 0.7f : 0.45f;   // reversers on the rollout, approach power before
	}
	const ETaxiState Taxi = TaxiController->GetState();
	const EPushbackState Push = PushbackController->GetState();
	// Towed to a hangar: the engines stay off, the tug does the work
	if (PushbackController->GetRequest().bTow && Push != EPushbackState::Parked)
	{
		return 0.f;
	}
	if (Taxi == ETaxiState::Taxiing || Taxi == ETaxiState::Braking || Taxi == ETaxiState::Holding)
	{
		return 0.3f;
	}
	if (Push == EPushbackState::Pushing || Push == EPushbackState::Stopping || Push == EPushbackState::TugDisconnecting
		|| (Push == EPushbackState::Completed && (Taxi == ETaxiState::Idle || Taxi == ETaxiState::Arrived)))
	{
		// The engines start during the push, one after the other
		const float Seconds = Push == EPushbackState::Pushing || Push == EPushbackState::Stopping ? PushbackController->GetPushSeconds() : 99.f;
		return Seconds < 12.f ? 0.f : Seconds < 35.f ? 0.12f : 0.22f;
	}
	return 0.f;   // at the stand: engines off
}

void AATCAircraft::UpdateEngineSound()
{
	UpdateEngineNow();
	UpdateLights();
}

void AATCAircraft::UpdateEngineNow()
{
	const float Thrust = GetEngineThrust();
	if (EngineSound && !FMath::IsNearlyEqual(Thrust, EngineSound->GetThrust()))
	{
		EngineSound->SetThrust(Thrust);
	}
}

FATCDestination AATCAircraft::GetDestination() const
{
	return FATCFlightPlan::Destination(Identity->Callsign.ToString(), AircraftType);
}

void AATCAircraft::UpdateLights()
{
	if (!AircraftLights || !HasActorBegunPlay())
	{
		return;
	}
	const ETaxiState Taxi = TaxiController->GetState();
	const EPushbackState Push = PushbackController->GetState();
	const float Now = GetWorld()->GetTimeSeconds();
	ArrivedAt = Taxi == ETaxiState::Arrived ? (ArrivedAt < 0.f ? Now : ArrivedAt) : -1.f;
	const bool bFlying = bTakingOff || bLanding;
	const bool bTaxiing = Taxi == ETaxiState::Taxiing || Taxi == ETaxiState::Braking || Taxi == ETaxiState::Holding;
	const bool bPushing = Push != EPushbackState::Parked && Push != EPushbackState::Requested && Push != EPushbackState::Completed;
	// Just off the runway: until the tail is clear of it
	const bool bVacating = bTaxiing && TaxiController->bPriority && Movement->Distance - LandingStartCm < 15000.f;
	// Lined up at the end of its departure route (not: parked after the taxi-in of its arrival)
	const bool bLinedUp = Taxi == ETaxiState::Arrived && Identity->bRemoveAtRouteEnd && TaxiController->Route && TaxiController->Route->RouteTag.ToString().Contains(TEXT(".Rwy"));
	const bool bRunway = bFlying || bVacating || bLinedUp || (bTaxiing && TaxiController->IsPastHoldingPoint());
	FAircraftLightSwitches On;
	// Dark while it stands still (user 22-12-2026: "the lights stay off until they start moving, then they switch on"): the
	// navigation lights come on when the pushback is asked for, the beacon when the tug connects, the rest on the way out.
	// After the taxi-in the beacon goes out with the engines, the navigation lights a little later.
	const bool bWaking = Push == EPushbackState::Requested || bPushing || (Push == EPushbackState::Completed && (Taxi == ETaxiState::Idle || Taxi == ETaxiState::Arrived));
	On.bNavigation = bFlying || bTaxiing || bWaking || bRunway || (ArrivedAt >= 0.f && Now - ArrivedAt < 45.f);
	// From before the push (the tug connects) until the engines have run down on the stand
	UpdateEngineNow();
	On.bBeacon = bFlying || bTaxiing || bPushing || (Push == EPushbackState::Completed && (Taxi == ETaxiState::Idle || Taxi == ETaxiState::Arrived)) || (ArrivedAt >= 0.f && (Now - ArrivedAt < 25.f || bRunway));
	On.bStrobe = bRunway || (bTaxiing && TaxiController->IsCrossingRunway());
	On.bLanding = bRunway;
	// The taxi light goes out when it holds, and for the marshaller on the last metres
	On.bTaxi = bFlying || bVacating || (bTaxiing && Taxi != ETaxiState::Holding && TaxiController->GetEndDistance() - Movement->Distance > 2000.f) || bRunway;
	// Towed: beacon and navigation lights only (the tow crew in the cockpit)
	if (PushbackController->GetRequest().bTow && Push != EPushbackState::Parked)
	{
		On.bBeacon = true;
		On.bStrobe = On.bLanding = On.bTaxi = false;
	}
	AircraftLights->Switch(On);
}

void AATCAircraft::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	ApplyType();

	// Dragged in the editor along a route: stay on the line
	if (PlacedOnRoute && GetWorld() && !GetWorld()->IsGameWorld())
	{
		PlaceOnRoute(PlacedOnRoute, UAircraftMovementComponent::GetDistanceClosestTo(PlacedOnRoute->Spline, GetActorLocation()));
	}
}

float AATCAircraft::GetNoseOffsetCm() const
{
	return AircraftType ? AircraftType->GetNoseOffsetCm() : 1560.f + 0.12f * 3950.f;
}

void AATCAircraft::LeaveTaxiNetwork()
{
	if (UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr)
	{
		Network->ReleaseClaim(this);
	}
}

void AATCAircraft::GetFootprint(FVector& OutTail, FVector& OutNose, float& OutHalfSpan) const
{
	const float Length = (AircraftType ? AircraftType->LengthM : 39.5f) * ATCUnits::MetersToCm;
	const FVector Forward = GetActorForwardVector();
	OutNose = GetActorLocation() + Forward * GetNoseOffsetCm();
	OutTail = OutNose - Forward * Length;
	OutHalfSpan = (AircraftType ? AircraftType->WingspanM : 35.8f) * ATCUnits::MetersToCm * 0.5f;
}

void AATCAircraft::PlaceOnRoute(ATaxiRoute* Route, float DistanceCm)
{
	if (!Route)
	{
		return;
	}
	const float Wheelbase = AircraftType ? AircraftType->GetWheelbaseCm() : 1560.f;
	const float Length = Route->GetLength();
	const FVector MainGear = Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Clamp(DistanceCm, 0.f, Length), ESplineCoordinateSpace::World);
	FVector Heading = Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(DistanceCm + Wheelbase, Length), ESplineCoordinateSpace::World) - MainGear;
	if (Heading.SizeSquared() < 1.f)
	{
		Heading = Route->GetDirectionAt(DistanceCm);
	}
	SetActorLocationAndRotation(MainGear, Heading.Rotation());
}

void AATCAircraft::SetAircraftType(UAircraftTypeData* NewType)
{
	AircraftType = NewType;
	ApplyType();
}

void AATCAircraft::ApplyType()
{
	Movement->ApplyAircraftType(AircraftType);
	TaxiController->AircraftType = AircraftType;
	PushbackController->AircraftType = AircraftType;

	const float Wheelbase = AircraftType ? AircraftType->GetWheelbaseCm() : 1560.f;
	NoseGear->SetRelativeLocation(FVector(Wheelbase, 0.f, 0.f));

	// The airline's own model when the type has one (KLM1427 -> the KLM livery), else the type's model
	UStaticMesh* Model = nullptr;
	UMaterialInterface* Paint = nullptr;
	FTransform Offset;
	if (const FAircraftLivery* Livery = AircraftType ? AircraftType->FindLivery(Identity->Callsign) : nullptr)
	{
		Model = Livery->Mesh.LoadSynchronous();
		Paint = Livery->Paint.LoadSynchronous();
		Offset = Livery->MeshOffset;
	}
	if (!Model && AircraftType)
	{
		Model = AircraftType->Mesh.LoadSynchronous();
		Offset = AircraftType->MeshOffset;
	}
	if (Model)
	{
		Body->SetStaticMesh(Model);
		Body->EmptyOverrideMaterials();
		if (Paint)
		{
			Body->SetMaterialByName(TEXT("PAINT"), Paint);
		}
		Body->SetRelativeTransform(Offset);
		Wings->SetVisibility(false);
		const FAircraftLivery* Own = AircraftType->FindLivery(Identity->Callsign);
		// Airbus and Embraer strobes flash twice, Boeing and the small ones once
		const FString Icao = AircraftType->ICAOType.ToString();
		AircraftLights->Setup(Own && Own->Lights.IsSet() ? Own->Lights : AircraftType->Lights, Icao.StartsWith(TEXT("A3")) || Icao.StartsWith(TEXT("E1")));
		SetupPropellers(Model);
		return;
	}
	SetupPropellers(nullptr);

	// Placeholder: a fuselage box and a wing box with the real length and span, so types are recognisable
	const float Length = (AircraftType ? AircraftType->LengthM : 39.5f) * ATCUnits::MetersToCm;
	const float Span = (AircraftType ? AircraftType->WingspanM : 35.8f) * ATCUnits::MetersToCm;
	const float NoseTip = Wheelbase + 0.12f * Length;
	const float Fuselage = FMath::Max(Span * 0.11f, 380.f);

	if (UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")))
	{
		Body->SetStaticMesh(Cube);
	}
	Body->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(NoseTip - Length * 0.5f, 0.f, Fuselage * 0.5f + 150.f),
		FVector(Length, Fuselage, Fuselage) / 100.f));
	Wings->SetVisibility(true);
	Wings->SetRelativeTransform(FTransform(FRotator::ZeroRotator, FVector(Length * 0.05f, 0.f, 260.f),
		FVector(Length * 0.16f, Span, 40.f) / 100.f));
}

TArray<UStaticMeshComponent*> AATCAircraft::AddSpinParts(UStaticMeshComponent* Parent, TArray<FVector>* OutAxes, TArray<float>* OutRpm)
{
	TArray<UStaticMeshComponent*> Parts;
	const UStaticMesh* Mesh = Parent ? Parent->GetStaticMesh() : nullptr;
	AActor* Owner = Parent ? Parent->GetOwner() : nullptr;
	if (!Mesh || !Owner)
	{
		return Parts;
	}
	const FString Package = Mesh->GetPackage()->GetName();
	for (const UStaticMeshSocket* Socket : Mesh->Sockets)
	{
		if (!Socket || !Socket->Tag.StartsWith(TEXT("spin ")))
		{
			continue;
		}
		const FString Name = Socket->SocketName.ToString();
		UStaticMesh* PartMesh = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s_%s.%s_%s"), *Package, *Name, *Mesh->GetName(), *Name));
		if (!PartMesh)
		{
			UE_LOG(LogATC, Warning, TEXT("%s: socket %s without its mesh %s_%s (Art/GA/import_ga.py)"), *Owner->GetName(), *Name, *Package, *Name);
			continue;
		}
		UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(Owner, MakeUniqueObjectName(Owner, UStaticMeshComponent::StaticClass(), FName(*(TEXT("Spin_") + Name))));
		Part->SetMobility(EComponentMobility::Movable);
		Part->SetStaticMesh(PartMesh);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetCastShadow(Parent->CastShadow);
		Part->SetupAttachment(Parent);
		Part->SetRelativeLocation(Socket->RelativeLocation);
		Part->RegisterComponent();
		Owner->AddInstanceComponent(Part);
		Parts.Add(Part);
		if (OutAxes)
		{
			OutAxes->Add(Socket->RelativeRotation.Quaternion().GetAxisX());
		}
		if (OutRpm)
		{
			OutRpm->Add(FCString::Atof(*Socket->Tag.Mid(5)));
		}
	}
	return Parts;
}

void AATCAircraft::SetupPropellers(UStaticMesh* Model)
{
	// Only in play (the editor and the construction script keep the model as it is)
	if (!HasActorBegunPlay() && !IsActorBeginningPlay())
	{
		return;
	}
	if (Model && Propellers.Num() > 0 && Propellers[0] && Propellers[0]->GetAttachParent() == Body && Body->GetStaticMesh() == Model)
	{
		return;   // the same model: keep them (and how fast they turn)
	}
	for (UStaticMeshComponent* Old : Propellers)
	{
		if (Old)
		{
			Old->DestroyComponent();
		}
	}
	Propellers.Reset();
	PropellerAxes.Reset();
	PropellerRpm.Reset();
	PropellerAngles.Reset();
	if (Model)
	{
		for (UStaticMeshComponent* Part : AddSpinParts(Body, &PropellerAxes, &PropellerRpm))
		{
			Propellers.Add(Part);
			// Each blade stands somewhere else when it stops
			PropellerAngles.Add(FMath::FRandRange(0.0, 360.0));
			Part->SetRelativeRotation(FQuat(PropellerAxes.Last(), FMath::DegreesToRadians(PropellerAngles.Last())));
		}
	}
	if (Propellers.Num() > 0)
	{
		SetActorTickEnabled(true);
	}
}

void AATCAircraft::TickPropellers(float DeltaSeconds)
{
	// Runs with the engine: idle from the start-up on (GetEngineThrust > 0), more with power; a turbine or piston spins up in a
	// few seconds and runs down slower
	const float Thrust = GetEngineThrust();
	const float Target = Thrust > 0.f ? 0.4f + 0.6f * FMath::Min(Thrust, 1.f) : 0.f;
	PropellerSpool = FMath::FInterpConstantTo(PropellerSpool, Target, DeltaSeconds, Target > PropellerSpool ? 0.5f : 0.15f);
	if (PropellerSpool <= 0.f)
	{
		return;
	}
	// On screen: real rpm (1700-2700) gives a blade in the same place every frame; this turns visibly instead, never more than
	// 20 degrees a frame (so a five-blade prop never seems to turn backwards at a low frame rate)
	const double Step = FMath::Min(2400.0 * PropellerSpool * DeltaSeconds, 20.0);
	for (int32 i = 0; i < Propellers.Num(); ++i)
	{
		if (!Propellers[i])
		{
			continue;
		}
		PropellerAngles[i] = FMath::Fmod(PropellerAngles[i] + FMath::Sign(PropellerRpm[i]) * Step, 360.0);
		Propellers[i]->SetRelativeRotation(FQuat(PropellerAxes[i], FMath::DegreesToRadians(PropellerAngles[i])));
	}
}

void AATCAircraft::BeginPlay()
{
	Super::BeginPlay();
	ApplyType();

	TaxiController->OnTaxiStateChanged.AddDynamic(this, &AATCAircraft::HandleTaxiState);
	TaxiController->OnStopReached.AddDynamic(this, &AATCAircraft::HandleStopReached);
	TaxiController->OnWaypointPassed.AddDynamic(this, &AATCAircraft::HandleWaypoint);
	TaxiController->OnSpeedZoneEntered.AddDynamic(this, &AATCAircraft::HandleSpeedZone);
	TaxiController->OnRouteFinished.AddDynamic(this, &AATCAircraft::HandleRouteFinished);
	TaxiController->OnTrafficAhead.AddDynamic(this, &AATCAircraft::HandleTrafficAhead);
	PushbackController->OnPushbackStateChanged.AddDynamic(this, &AATCAircraft::HandlePushbackState);

	Pilot = FATCPilot::For(Identity->Callsign.ToString());
	TaxiController->PilotTaxi = Pilot.Taxi;
	TaxiController->PilotTurn = Pilot.Turn;
	GetWorldTimerManager().SetTimer(LightsTimer, this, &AATCAircraft::UpdateLights, 1.f, true, FMath::FRandRange(0.1f, 1.f));

	if (UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		Traffic->RegisterAircraft(this);
	}

	// Placed by hand: start next frame, when the route has resolved its stops in its own BeginPlay
	if (PlacedOnRoute)
	{
		GetWorldTimerManager().SetTimerForNextTick(this, &AATCAircraft::StartPlacedTaxi);
	}
}

void AATCAircraft::StartPlacedTaxi()
{
	if (!PlacedOnRoute)
	{
		return;
	}
	const float Start = UAircraftMovementComponent::GetDistanceClosestTo(PlacedOnRoute->Spline, GetActorLocation());
	Identity->AssignedTaxiRoute = PlacedOnRoute->RouteTag;
	Movement->SetPath(PlacedOnRoute->Spline, ETravelDirection::Forward, true, Start, true);
	if (bTaxiOnBeginPlay)
	{
		TaxiController->StartTaxiBetween(PlacedOnRoute, Start, PlacedEndStop.IsNone() ? -1.f : PlacedOnRoute->FindNamedDistance(PlacedEndStop));
	}
}

void AATCAircraft::HandleTrafficAhead(AActor* Blocker)
{
	const FName Other = Blocker && Blocker->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(Blocker) : NAME_None;
	Report(TAG_ATC_Event_Taxi_Traffic, Blocker ? FString::Printf(TEXT("waiting for %s"), *Other.ToString()) : FString(TEXT("clear")));
}

void AATCAircraft::Remove()
{
	Report(TAG_ATC_Event_Traffic_Removed, bGoingAround ? FString(TEXT("went around")) : bTakingOff ? FString(TEXT("departed")) : FString(TEXT("removed")));
	Destroy();
}

void AATCAircraft::StandInFor(const TArray<TObjectPtr<AActor>>& Models)
{
	for (AActor* Model : Models)
	{
		if (Model)
		{
			Model->SetActorHiddenInGame(true);
			StoodInFor.Add(Model);
		}
	}
}

void AATCAircraft::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr)
	{
		Traffic->UnregisterAircraft(this);
	}
	LeaveTaxiNetwork();
	DropPlannedTaxiIn();
	DropOtherExits(nullptr);
	// Removed while still parked (a scenario clears the airport): the map's own model stands there again
	for (const TWeakObjectPtr<AActor>& Model : StoodInFor)
	{
		if (Model.IsValid() && PushbackController->GetState() == EPushbackState::Parked)
		{
			Model->SetActorHiddenInGame(false);
		}
	}
	Super::EndPlay(EndPlayReason);
}

void AATCAircraft::Report(const FGameplayTag& EventTag, const FString& Detail)
{
	UE_LOG(LogATC, Display, TEXT("%s %s %s"), *Identity->Callsign.ToString(), *EventTag.ToString(), *Detail);
	UpdateEngineSound();
	if (UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr)
	{
		Traffic->BroadcastAircraftEvent(this, EventTag, Detail);
	}
}

void AATCAircraft::HandleTaxiState(ETaxiState OldState, ETaxiState NewState)
{
	if (NewState == ETaxiState::Arrived || NewState == ETaxiState::Idle)
	{
		TaxiController->bPriority = false;   // on its stand: an ordinary aircraft again
	}
	Report(TAG_ATC_Event_Taxi_State, StaticEnum<ETaxiState>()->GetNameStringByValue(static_cast<int64>(NewState)));
}

void AATCAircraft::HandleStopReached(const FTaxiStop& Stop)
{
	Report(TAG_ATC_Event_Taxi_StopReached, FString::Printf(TEXT("%s%s"), *Stop.Name.ToString(), Stop.bRequiresClearance ? TEXT(" (waiting for clearance)") : TEXT("")));
}

void AATCAircraft::HandleWaypoint(FName Waypoint)
{
	Report(TAG_ATC_Event_Taxi_Waypoint, Waypoint.ToString());
}

void AATCAircraft::HandleSpeedZone(float MaxSpeedKt)
{
	Report(TAG_ATC_Event_Taxi_SpeedZone, FString::Printf(TEXT("%.0f kt"), MaxSpeedKt));
}

void AATCAircraft::HandleRouteFinished()
{
	Report(TAG_ATC_Event_Taxi_Arrived, TaxiController->Route ? TaxiController->Route->RouteTag.ToString() : FString());
	if (Identity->bRemoveAtRouteEnd && Identity->bWaitForTakeoffClearance)
	{
		// Line up and wait: it stands on the runway until the trainee clears it for takeoff
		bLinedUpWaiting = true;
	}
	else if (Identity->bRemoveAtRouteEnd)
	{
		// Lined up: wait for the gap, then go; one crew is ready sooner than another, a heavy one takes a little longer
		const bool bHeavy = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy;
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, this, &AATCAircraft::StartTakeoff, FMath::Max(Identity->RemoveDelaySeconds * Pilot.LineUp * (bHeavy ? 1.2f : 1.f), 0.01f));
	}
	else
	{
		LeaveTaxiNetwork();   // parked on its stand, clear of the taxiways
		TaxiController->DropFinishedRoute();   // and its planned route goes (user 08-12-2026: no pile of old routes)
	}
}

bool AATCAircraft::ClearForTakeoff()
{
	if (!bLinedUpWaiting)
	{
		return false;
	}
	bLinedUpWaiting = false;
	Report(TAG_ATC_Event_Clearance, TEXT("Takeoff"));
	// The crew reads it back and sets takeoff power
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, this, &AATCAircraft::StartTakeoff, FMath::Max(4.f * Pilot.LineUp, 1.f));
	return true;
}

bool AATCAircraft::ClearToLand()
{
	if (!bLanding || bClearedToLand || IsOnRunway())
	{
		return false;
	}
	bClearedToLand = true;
	Report(TAG_ATC_Event_Clearance, TEXT("Land"));
	return true;
}

bool AATCAircraft::GoAround(const FString& Reason)
{
	if (!bLanding || IsOnRunway())
	{
		return false;
	}
	GoAroundReason = Reason;
	StartGoAround();
	return true;
}

void AATCAircraft::StartTakeoff()
{
	if (bTakingOff)
	{
		return;
	}
	bTakingOff = true;
	TakeoffSpeedCms = Movement->Speed;
	TakeoffSeconds = 0.f;
	PitchDeg = 0.f;
	FlightPathDeg = 0.f;
	bLiftedOff = false;
	// Heavier flights roll longer and rotate later, at a higher speed; the crew has its own way of rotating. Same callsign,
	// same takeoff; no two flights at the same place on the runway
	const FAircraftHandling Handling = AircraftType ? AircraftType->Handling : FAircraftHandling();
	FRandomStream Flight(int32(GetTypeHash(Identity->Callsign.ToString())) ^ 0x7A4E);
	const float Load = Flight.FRand();
	RotateSpeedKt = FMath::Clamp(FMath::Lerp(float(Handling.RotateSpeedKt.X), float(Handling.RotateSpeedKt.Y), Load) + Flight.FRandRange(-2.f, 2.f),
		float(Handling.RotateSpeedKt.X), float(Handling.RotateSpeedKt.Y));
	const float RollM = FMath::Lerp(float(Handling.TakeoffRollM.X), float(Handling.TakeoffRollM.Y), FMath::Clamp(Load + Flight.FRandRange(-0.2f, 0.2f), 0.f, 1.f));
	// 15 % more than v^2 / 2s: the engines spool up, and the drag takes some of it away near Vr (TickTakeoff)
	TakeoffAccelCms2 = 1.15f * FMath::Square(RotateSpeedKt * ATCUnits::KnotsToCms) / (2.f * RollM * ATCUnits::MetersToCm);
	RotateGoalDeg = Flight.FRandRange(float(Handling.RotatePitchDeg.X), float(Handling.RotatePitchDeg.Y));
	RotateRateDeg = Handling.RotateRateDeg * Pilot.Rotate;
	ClimbGoalDeg = Handling.ClimbDeg * Pilot.Climb * FMath::Lerp(1.06f, 0.93f, Load);
	RollRateMaxDeg = Handling.RollRateDeg;
	GroundEffect = Handling.GroundEffect;
	PitchRateDeg = PathRateDeg = RollRateDeg = RollDeg = 0.f;
	// The runway centre line from the lineup straight (the route's last 60 m lie on the painted centre line): the roll and
	// the climb-out stay on it (user 18-11-2026; the nose direction alone drifted metres off over 2 km)
	bTakeoffOnLine = false;
	if (const ATaxiRoute* Route = TaxiController->Route)
	{
		const float Length = Route->GetLength();
		if (!Route->TakeoffDirection.IsNearlyZero())
		{
			// The painted runway centre line, stored on the route by ATC.CheckRoutes
			TakeoffLineDir = Route->TakeoffDirection.GetSafeNormal2D();
			TakeoffLineStart = FVector(Route->TakeoffLinePoint.X, Route->TakeoffLinePoint.Y, GetActorLocation().Z);
			bTakeoffOnLine = (TakeoffLineDir | GetActorForwardVector().GetSafeNormal2D()) > 0.98f;
		}
		else if (Length > 7000.f)
		{
			TakeoffLineStart = Route->GetLocationAt(Length);
			// The chord of the last two spline points: both lie on the centre line, the curve between them does not quite
			// (its start tangent is the bisector of the turn onto the runway: 0.46 degrees off on 24, 4 m off after 600 m)
			const int32 Points = Route->Spline->GetNumberOfSplinePoints();
			const FVector Before = Points >= 2 ? Route->Spline->GetLocationAtSplinePoint(Points - 2, ESplineCoordinateSpace::World) : FVector::ZeroVector;
			TakeoffLineDir = Points >= 2 && FVector::Dist2D(Before, TakeoffLineStart) > 3000.f ? (TakeoffLineStart - Before).GetSafeNormal2D()
				: (TakeoffLineStart - Route->GetLocationAt(Length - 6000.f)).GetSafeNormal2D();
			bTakeoffOnLine = !TakeoffLineDir.IsNearlyZero() && (TakeoffLineDir | GetActorForwardVector().GetSafeNormal2D()) > 0.98f;
		}
	}
	// The departure: towards its destination, over the world (FATCFlightPlan)
	const FString RouteTag = TaxiController->Route ? TaxiController->Route->RouteTag.ToString() : FString();
	const FString Runway = RouteTag.Contains(TEXT(".Rwy")) ? RouteTag.RightChop(RouteTag.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4) : FString();
	const float LineYaw = bTakeoffOnLine ? TakeoffLineDir.Rotation().Yaw : GetActorRotation().Yaw;
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	// Without a geo-referenced map: the runway's number is its direction
	const float NorthYaw = Traffic && Traffic->NorthYawDeg.IsSet() ? Traffic->NorthYawDeg.GetValue() : LineYaw - 10.f * FCString::Atof(*Runway);
	Departure = FATCFlightPlan::Departure(Identity->Callsign.ToString(), AircraftType, Runway, LineYaw - NorthYaw);
	for (FATCDepartureLeg& Leg : Departure.Legs)
	{
		Leg.TrackDeg += NorthYaw;   // from here a yaw in the map
	}
	DepartureLeg = 0;
	bInLeg = false;
	FlownCm = 0.f;
	HoldYawDeg = LineYaw;
	const FATCDestination To = GetDestination();
	if (IsVfr())
	{
		// VFR: not a SID but over the reporting points (SetVfrRoute)
		FString Names;
		for (const FName& Name : VfrNames)
		{
			Names += TEXT(" ") + Name.ToString();
		}
		UE_LOG(LogATC, Display, TEXT("%s takeoff %s %s VFR over%s, not above %.0f m, Vr %.0f kt after %.0f m, pitch %.1f at %.1f deg/s, %s crew"), *Identity->Callsign.ToString(),
			Runway.IsEmpty() ? TEXT("-") : *Runway, AircraftType ? *AircraftType->ICAOType.ToString() : TEXT("?"), *Names, VfrTopCm / 100.f, RotateSpeedKt, RollM, RotateGoalDeg,
			RotateRateDeg, Pilot.Style);
	}
	else
	{
		UE_LOG(LogATC, Display, TEXT("%s takeoff %s %s to %s (%s, course %.0f): %s departure %.0f%s, Vr %.0f kt after %.0f m, pitch %.1f at %.1f deg/s, %s crew"), *Identity->Callsign.ToString(),
			Runway.IsEmpty() ? TEXT("-") : *Runway, AircraftType ? *AircraftType->ICAOType.ToString() : TEXT("?"), *To.City, *FATCFlightPlan::RegionName(To.Region), To.CourseDeg,
			*Departure.Exit, Departure.OutboundDeg, Departure.bAlternative ? TEXT(" (alternative)") : TEXT(""), RotateSpeedKt, RollM, RotateGoalDeg, RotateRateDeg, Pilot.Style);
	}
	Movement->ClearPath();   // off the taxi network: from here the aircraft flies itself
	LeaveTaxiNetwork();
	SetActorTickEnabled(true);
	Report(TAG_ATC_Event_Traffic_Takeoff, TaxiController->Route ? TaxiController->Route->RouteTag.ToString() : FString());
}

void AATCAircraft::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (Propellers.Num() > 0)
	{
		TickPropellers(DeltaSeconds);
	}
	if (bLanding)
	{
		TickLanding(DeltaSeconds);
	}
	else if (bTakingOff)
	{
		TickTakeoff(DeltaSeconds);
	}
	TickAnimation(DeltaSeconds);
}

void AATCAircraft::TickAnimation(float DeltaSeconds)
{
	// Gear: up 3 s after liftoff (also on a go-around), in 8 s; down again for a landing
	AirborneSeconds = bTakingOff && bLiftedOff ? AirborneSeconds + DeltaSeconds : 0.f;
	const float GearOverride = CVarGearOverride.GetValueOnGameThread();
	GearUp = FMath::FInterpConstantTo(GearUp, GearOverride >= 0.f ? FMath::Min(GearOverride, 1.f) : AirborneSeconds > 3.f ? 1.f : 0.f, DeltaSeconds, 1.f / 8.f);
	if (FMath::Abs(GearUp - GearSent) > 0.002f)
	{
		GearSent = GearUp;
		Body->SetCustomPrimitiveDataFloat(0, GearUp);
	}
	// Fans: idle 3 turns a second, takeoff 8 (slower than real: faster turns into a standing or backward wheel at 90 Hz);
	// up in some 4 s, down in some 10 s
	const float Thrust = GetEngineThrust();
	const float Want = Thrust <= 0.f ? 0.f : FMath::GetMappedRangeValueClamped(FVector2D(0.3, 1.0), FVector2D(3.0, 8.0), Thrust);
	FanRate = FMath::FInterpTo(FanRate, Want, DeltaSeconds, Want > FanRate ? 0.6f : 0.25f);
	const float Send = Want <= 0.f && FanRate < 0.05f ? 0.f : FanRate;
	if (FMath::Abs(Send - FanRateSent) > 0.05f || (Send == 0.f && FanRateSent != 0.f))
	{
		// The angle (time x rate + phase) goes on where it was
		FanPhase = FMath::Frac(FanPhase + GetWorld()->GetTimeSeconds() * double(FanRateSent - Send));
		FanRateSent = Send;
		Body->SetCustomPrimitiveDataFloat(1, FanRateSent);
		Body->SetCustomPrimitiveDataFloat(2, float(FanPhase));
	}
	const bool bOffset = CVarAircraftAnimation.GetValueOnGameThread() > 0 && (FanRateSent > 0.f || GearUp > 0.f);
	if (bOffset != bOffsetOn)
	{
		bOffsetOn = bOffset;
		Body->SetEvaluateWorldPositionOffset(bOffset);
	}
}

bool AATCAircraft::PlanSidestep(const ATaxiRoute* ApproachRoute)
{
	// The two finals: the one it flies first (the approach route's runway) and the landing one, through the touchdown point
	const FVector2D FirstStart(ApproachRoute->Spline->GetLocationAtDistanceAlongSpline(0.f, ESplineCoordinateSpace::World));
	FirstFinal = (FVector2D(ApproachRoute->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(2000.f, ApproachRoute->GetLength()), ESplineCoordinateSpace::World))
		- FirstStart).GetSafeNormal();
	const FVector2D Touchdown(TouchdownPoint);
	const FVector2D Landing = FVector2D(LandingDirection).GetSafeNormal();
	const float Cross = FirstFinal.X * Landing.Y - FirstFinal.Y * Landing.X;
	SidestepTurnRad = FMath::Acos(FMath::Clamp(FirstFinal | Landing, -1.f, 1.f));
	if (FirstFinal.IsZero() || SidestepTurnRad < FMath::DegreesToRadians(10.f) || SidestepTurnRad > FMath::DegreesToRadians(90.f))
	{
		return false;
	}
	SidestepTurnSign = Cross > 0.f ? 1.f : -1.f;   // towards +Y (right, seen from above with X forward)

	// Where the finals cross: Touchdown - Landing * Back = FirstStart - FirstFinal * Along
	const FVector2D Delta = Touchdown - FirstStart;
	const float Det = -Landing.X * FirstFinal.Y + Landing.Y * FirstFinal.X;
	if (FMath::Abs(Det) < KINDA_SMALL_NUMBER)
	{
		return false;
	}
	const float Back = (FirstFinal.X * Delta.Y - FirstFinal.Y * Delta.X) / Det;   // touchdown back to the crossing
	// A visual sidestep: about a 1.2 km turn (some 22 degrees of bank), at least 300 m straight before touchdown
	const float Tangent = FMath::Tan(0.5f * SidestepTurnRad);
	SidestepRadius = FMath::Min(120000.f, (Back - 30000.f) / Tangent);
	if (SidestepRadius < 40000.f)
	{
		UE_LOG(LogATC, Display, TEXT("%s: no sidestep, the finals cross %.0f m before touchdown (too close for a turn)"), *Identity->Callsign.ToString(), Back / 100.f);
		return false;
	}
	const FVector2D Crossing = Touchdown - Landing * Back;
	SidestepArcStart = Crossing - FirstFinal * (SidestepRadius * Tangent);
	SidestepCenter = SidestepArcStart + SidestepTurnSign * FVector2D(-FirstFinal.Y, FirstFinal.X) * SidestepRadius;
	BackStraight = Back - SidestepRadius * Tangent;
	BackArc = SidestepRadius * SidestepTurnRad;
	return true;
}

void AATCAircraft::SetVfrRoute(const TArray<FVector>& Points, const TArray<FName>& Names, float TopM)
{
	VfrPoints.Reset();
	VfrNames.Reset();
	for (int32 Index = 0; Index < Points.Num(); ++Index)
	{
		VfrPoints.Add(FVector2D(Points[Index]));
		VfrNames.Add(Names.IsValidIndex(Index) ? Names[Index] : NAME_None);
	}
	VfrTopCm = FMath::Max(TopM, 100.f) * ATCUnits::MetersToCm;
	VfrNext = 0;
	bVfrApproach = false;
}

float AATCAircraft::PlanVfrApproach()
{
	bVfrApproach = false;
	VfrPathPoint.Reset();
	VfrPathHeading.Reset();
	VfrPathCurvature.Reset();
	VfrPathDist.Reset();
	VfrPointToGo.Reset();
	VfrPathLength = 0.f;
	if (VfrPoints.Num() == 0)
	{
		return 0.f;
	}
	// After the last reporting point a base leg on its side of the runway (1.5 km beside the extended centre line, 3 km out),
	// then a short final from 1.6 km: the eAIP's short pattern ("threshold base leg")
	const FVector2D Dir = FVector2D(LandingDirection).GetSafeNormal();
	const FVector2D Right(-Dir.Y, Dir.X);
	const FVector2D Touch(TouchdownPoint);
	const float Side = FVector2D::CrossProduct(Dir, VfrPoints.Last() - Touch) >= 0.f ? 1.f : -1.f;
	TArray<FVector2D> V;
	TArray<int32> Named;   // index in V of each reporting point
	for (const FVector2D& Point : VfrPoints)
	{
		Named.Add(V.Num());
		V.Add(Point);
	}
	V.Add(Touch - Dir * 300000.f + Right * Side * 150000.f);
	V.Add(Touch - Dir * 160000.f);
	V.Add(Touch);
	const int32 N = V.Num();
	// The corners: an arc of at most 800 m radius (a rate-one turn at 90 kt), smaller where the legs are short; the last 800 m straight
	TArray<float> Tangent, Radius, TurnSign, Turn;
	Tangent.Init(0.f, N);
	Radius.Init(0.f, N);
	TurnSign.Init(1.f, N);
	Turn.Init(0.f, N);
	for (int32 Index = 1; Index < N - 1; ++Index)
	{
		const FVector2D In = (V[Index] - V[Index - 1]).GetSafeNormal();
		const FVector2D Out = (V[Index + 1] - V[Index]).GetSafeNormal();
		const float Angle = FMath::Acos(FMath::Clamp(FVector2D::DotProduct(In, Out), -1.f, 1.f));
		if (Angle < FMath::DegreesToRadians(1.f) || Angle > FMath::DegreesToRadians(175.f))
		{
			continue;
		}
		const float InLength = FVector2D::Distance(V[Index - 1], V[Index]) * (Index == 1 ? 1.f : 0.5f);
		const float OutLength = Index + 1 == N - 1 ? FVector2D::Distance(V[Index], V[Index + 1]) - 80000.f : 0.5f * FVector2D::Distance(V[Index], V[Index + 1]);
		const float Half = FMath::Tan(0.5f * Angle);
		Radius[Index] = FMath::Max(FMath::Min(80000.f, FMath::Min(InLength, OutLength) / Half), 1000.f);
		Tangent[Index] = Radius[Index] * Half;
		TurnSign[Index] = FVector2D::CrossProduct(In, Out) >= 0.f ? 1.f : -1.f;
		Turn[Index] = Angle;
	}
	// Sampled every 20 m (and the end of each piece)
	float Dist = 0.f;
	TArray<float> CornerDist;
	CornerDist.Init(0.f, N);
	auto Add = [this, &Dist](const FVector2D& Point, const FVector2D& Heading, float Curvature)
	{
		if (VfrPathPoint.Num() > 0)
		{
			Dist += FVector2D::Distance(VfrPathPoint.Last(), Point);
		}
		VfrPathPoint.Add(Point);
		VfrPathHeading.Add(Heading);
		VfrPathCurvature.Add(Curvature);
		VfrPathDist.Add(Dist);
	};
	Add(V[0], (V[1] - V[0]).GetSafeNormal(), 0.f);
	for (int32 Index = 0; Index < N - 1; ++Index)
	{
		const FVector2D D = (V[Index + 1] - V[Index]).GetSafeNormal();
		const FVector2D From = V[Index] + D * Tangent[Index];
		const FVector2D To = V[Index + 1] - D * Tangent[Index + 1];
		const float Length = FVector2D::Distance(From, To);
		const int32 Steps = FMath::Max(1, FMath::CeilToInt(Length / 2000.f));
		for (int32 Step = 1; Step <= Steps; ++Step)
		{
			Add(From + (To - From) * (float(Step) / Steps), D, 0.f);
		}
		if (Index + 1 < N - 1 && Tangent[Index + 1] > 0.f)
		{
			const float R = Radius[Index + 1], Sign = TurnSign[Index + 1], Angle = Turn[Index + 1];
			const FVector2D Center = To + FVector2D(-D.Y, D.X) * Sign * R;
			const FVector2D Radial = To - Center;
			const int32 ArcSteps = FMath::Max(2, FMath::CeilToInt(R * Angle / 2000.f));
			for (int32 Step = 1; Step <= ArcSteps; ++Step)
			{
				const float A = Sign * Angle * Step / ArcSteps;
				const float C = FMath::Cos(A), S = FMath::Sin(A);
				Add(Center + FVector2D(Radial.X * C - Radial.Y * S, Radial.X * S + Radial.Y * C), FVector2D(D.X * C - D.Y * S, D.X * S + D.Y * C), Sign / R);
				if (Step == ArcSteps / 2)
				{
					CornerDist[Index + 1] = Dist;
				}
			}
		}
		else
		{
			CornerDist[Index + 1] = Dist;
		}
	}
	VfrPathLength = Dist;
	for (int32 Index : Named)
	{
		VfrPointToGo.Add(VfrPathLength - CornerDist[Index]);
	}
	bVfrApproach = VfrPathLength > 0.f;
	return VfrPathLength;
}

void AATCAircraft::VfrApproachAt(float ToGoCm, FVector2D& OutPoint, FVector2D& OutHeading, float& OutCurvature) const
{
	const float Dist = FMath::Clamp(VfrPathLength - ToGoCm, 0.f, VfrPathLength);
	int32 Index = Algo::UpperBound(VfrPathDist, Dist);
	Index = FMath::Clamp(Index, 1, VfrPathDist.Num() - 1);
	const float Span = FMath::Max(VfrPathDist[Index] - VfrPathDist[Index - 1], 1.f);
	const float U = FMath::Clamp((Dist - VfrPathDist[Index - 1]) / Span, 0.f, 1.f);
	OutPoint = FMath::Lerp(VfrPathPoint[Index - 1], VfrPathPoint[Index], U);
	OutHeading = FMath::Lerp(VfrPathHeading[Index - 1], VfrPathHeading[Index], U).GetSafeNormal();
	OutCurvature = VfrPathCurvature[Index];
}

void AATCAircraft::SidestepAt(float ToGoCm, FVector2D& OutPoint, FVector2D& OutHeading, float& OutCurvature) const
{
	const FVector2D Landing = FVector2D(LandingDirection).GetSafeNormal();
	OutCurvature = 0.f;
	if (ToGoCm <= BackStraight)
	{
		OutHeading = Landing;
		OutPoint = FVector2D(TouchdownPoint) - Landing * ToGoCm;
	}
	else if (ToGoCm <= BackStraight + BackArc)
	{
		// Fraction of the turn done; heading and radius turn together
		const float Angle = SidestepTurnSign * SidestepTurnRad * (1.f - (ToGoCm - BackStraight) / BackArc);
		const FVector2D Radial = SidestepArcStart - SidestepCenter;
		const float C = FMath::Cos(Angle), S = FMath::Sin(Angle);
		OutPoint = SidestepCenter + FVector2D(Radial.X * C - Radial.Y * S, Radial.X * S + Radial.Y * C);
		OutHeading = FVector2D(FirstFinal.X * C - FirstFinal.Y * S, FirstFinal.X * S + FirstFinal.Y * C);
		OutCurvature = SidestepTurnSign / SidestepRadius;
	}
	else
	{
		OutHeading = FirstFinal;
		OutPoint = SidestepArcStart - FirstFinal * (ToGoCm - BackStraight - BackArc);
	}
}

void AATCAircraft::StartLanding(ATaxiRoute* Route, float StartCm, float EndCm, float RolloutEndSpeedKt, const ATaxiRoute* ApproachRoute)
{
	if (!Route)
	{
		return;
	}
	bExitReserved = false;
	bTaxiInReserved = false;
	TaxiInRetrySeconds = 0.f;
	bGoingAround = false;
	LandingRoute = Route;
	ExitLane = Route;
	DropPlannedTaxiIn();
	PlannedTaxiInFor = nullptr;
	LandingStartCm = StartCm;
	LandingEndCm = EndCm;
	// Direction from two points on the rollout: the spline tangent at its very first point can be zero
	const FVector Start = Route->Spline->GetLocationAtDistanceAlongSpline(StartCm, ESplineCoordinateSpace::World);
	LandingDirection = (Route->Spline->GetLocationAtDistanceAlongSpline(FMath::Min(StartCm + 2000.f, Route->GetLength()), ESplineCoordinateSpace::World) - Start).GetSafeNormal2D();
	if (LandingDirection.IsNearlyZero())
	{
		LandingDirection = GetActorForwardVector().GetSafeNormal2D();
	}

	// Touchdown on the aiming point markings (the white blocks; else 450 m past the runway end); with a short runway behind
	// the start the braking is harder
	const float TouchdownFromEnd = Route->TouchdownFromEndCm > 0.f ? Route->TouchdownFromEndCm : 45000.f;
	RolloutCm = Route->RunwayBeforeStartCm > 0.f ? FMath::Clamp(Route->RunwayBeforeStartCm - TouchdownFromEnd, 40000.f, 250000.f) : 90000.f;
	TouchdownPoint = Start - LandingDirection * RolloutCm;
	// Every flight its own: the type's approach speed a few knots either side, now and then a gusty crosswind (half
	// the gust is flown on top), and the way the pilot hand-flies the final. From the callsign, so a run repeats
	const bool bHeavy = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy;
	// Which landings get wind: one series for the whole session (from the callsigns the share came out 1 in 8, not 1 in 4)
	static FRandomStream WindDraws(2026);
	// With a weather that has wind: its crosswind on this runway. Otherwise now and then a gusty one
	const UTrafficSubsystem* Weather = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const float FromDeg = Weather && Weather->NorthYawDeg.IsSet() ? Weather->WindFromDeg - (float(LandingDirection.Rotation().Yaw) - Weather->NorthYawDeg.GetValue()) : 0.f;
	const float WeatherCross = Weather ? Weather->WindSpeedKt * FMath::Sin(FMath::DegreesToRadians(FromDeg)) : 0.f;
	const bool bWet = Weather && Weather->bWetRunway;
	const bool bRealWind = Weather && Weather->WindSpeedKt >= 14.f;
	const bool bWindy = WindDraws.FRand() < CVarCrosswindShare.GetValueOnGameThread() || (bRealWind && FMath::Abs(WeatherCross) > 7.f);
	const int32 FlightSeed = int32((GetTypeHash(Identity->Callsign.ToString()) ^ 0x5EEDu) * 2654435761u >> 1);
	FRandomStream Flight(FlightSeed);
	CrosswindKt = bWindy ? Flight.FRandRange(10.f, 25.f) * (Flight.FRand() < 0.5f ? -1.f : 1.f) : Flight.FRandRange(-4.f, 4.f);
	const float GustKt = bRealWind ? Weather->WindSpeedKt * Flight.FRandRange(0.2f, 0.5f) : bWindy ? Flight.FRandRange(4.f, 10.f) : 0.f;
	CrosswindKt = bRealWind ? FMath::Clamp(WeatherCross + Flight.FRandRange(-3.f, 3.f), -35.f, 35.f) : CrosswindKt;
	const float TypeKt = AircraftType && AircraftType->ApproachSpeedKt > 0.f ? AircraftType->ApproachSpeedKt : (bHeavy ? 145.f : 135.f);
	ApproachSpeedCms = (TypeKt + Flight.FRandRange(-5.f, 5.f) + 0.5f * GustKt) * ATCUnits::KnotsToCms;
	WanderLateralCm = FMath::Min(Flight.FRandRange(500.f, 1300.f) * (1.f + FMath::Abs(CrosswindKt) / 15.f), 2500.f);
	WanderVerticalCm = Flight.FRandRange(150.f, 450.f) * (1.f + FMath::Abs(CrosswindKt) / 25.f);
	for (float& Phase : WanderPhase)
	{
		Phase = Flight.FRandRange(0.f, 2.f * PI);
	}
	FinalSeconds = 0.f;
	// The pilot: picks up the final a little off the centre line and the glide path (more in wind), corrects from there.
	// Its own random series, so the other per-flight values stay as they were
	PilotRandom.Initialize(FlightSeed ^ 0x2B1D);
	LatCm = PilotRandom.FRandRange(0.4f, 1.f) * WanderLateralCm * (PilotRandom.FRand() < 0.5f ? -1.f : 1.f);
	LatVelCms = PilotRandom.FRandRange(-60.f, 60.f);
	VertCm = PilotRandom.FRandRange(-1.5f, 1.5f) * WanderVerticalCm;
	VertVelCms = 0.f;
	BankCmdDeg = BankDeg = PitchCmdDeg = PitchAdjDeg = LatGustCms2 = VertGustCms2 = 0.f;
	PilotGain = PilotRandom.FRandRange(0.7f, 1.3f);
	PilotDelay = PilotRandom.FRandRange(0.7f, 1.8f);
	LatInputTimer = PilotRandom.FRandRange(0.f, PilotDelay);
	VertInputTimer = PilotRandom.FRandRange(0.f, 2.f * PilotDelay);
	// Not every touchdown on the same spot: a little short or a long float, within the touchdown zone of the white blocks.
	// Wide-bodies float further on the cushion of air under their wings. Never more than 150 m past the blocks (user 09-12-2026:
	// no long float)
	const FAircraftHandling Handling = AircraftType ? AircraftType->Handling : FAircraftHandling();
	const float MostFloat = 15000.f;
	float Float = Flight.FRandRange(-2500.f, 4000.f) + Flight.FRandRange(Handling.FloatM.X, Handling.FloatM.Y) * 100.f;
	Float = FMath::Min3(Float, MostFloat, FMath::Max(RolloutCm - FMath::Square(ApproachSpeedCms) / (2.f * 220.f), 2000.f));
	TouchdownPoint += LandingDirection * Float;
	RolloutCm = FMath::Max(RolloutCm - Float, 30000.f);
	TouchdownSpeedCms = ApproachSpeedCms - 5.f * ATCUnits::KnotsToCms;
	RolloutEndSpeedCms = FMath::Max(RolloutEndSpeedKt * FMath::Min(Pilot.Exit, 1.05f), 5.f) * ATCUnits::KnotsToCms;
	// After the first braking a pilot keeps rolling at 50 to 60 kt (wide-bodies a bit slower) and brakes for the exit late
	RollSpeedCms = FMath::Max((AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy ? 52.f : 58.f) * Pilot.Exit * ATCUnits::KnotsToCms, RolloutEndSpeedCms);

	// How this pilot puts it down (user 23-11-2026: "some butter it and float a little, some land hard like cargo").
	// Freighters are flown onto the runway, heavy and on the numbers; low-cost and short-haul crews land firm to make the
	// early exit; wide-body passenger flights (the A380 and 787 best of all) are greased on; in a gusty crosswind every
	// pilot puts it down firmly instead of floating
	const FString Airline = Identity->Callsign.ToString().Left(3);
	const FString TypeCode = AircraftType ? AircraftType->ICAOType.ToString() : FString();
	static const TArray<FString> Freighters = { TEXT("FDX"), TEXT("UPS"), TEXT("NCA"), TEXT("CLX"), TEXT("GTI"), TEXT("ABW"), TEXT("MPH"), TEXT("CKS"), TEXT("BOX"), TEXT("GEC") };
	static const TArray<FString> LowCost = { TEXT("EZY"), TEXT("EJU"), TEXT("RYR"), TEXT("VLG"), TEXT("TRA"), TEXT("IBS"), TEXT("TFL"), TEXT("WZZ") };
	float ButterChance = 0.2f, FirmChance = 0.2f;
	if (Freighters.Contains(Airline) || (AircraftType && AircraftType->IsFreighter()))
	{
		ButterChance = 0.05f;
		FirmChance = 0.6f;
	}
	else if (LowCost.Contains(Airline))
	{
		ButterChance = 0.15f;
		FirmChance = 0.35f;
	}
	else if (TypeCode == TEXT("A388") || TypeCode.StartsWith(TEXT("B78")) || TypeCode == TEXT("A359"))
	{
		ButterChance = 0.4f;
		FirmChance = 0.1f;
	}
	else if (bHeavy)
	{
		ButterChance = 0.3f;
		FirmChance = 0.15f;
	}
	if (bWindy)
	{
		ButterChance *= 0.4f;
		FirmChance = FMath::Min(FirmChance + 0.25f, 0.9f);
	}
	if (bWet)
	{
		// On a wet runway a positive landing, not a float: the tyres must get through the water
		ButterChance *= 0.5f;
		FirmChance = FMath::Min(FirmChance + 0.15f, 0.9f);
	}
	ButterChance *= Pilot.Soft;
	FirmChance *= Pilot.Firm;
	const float Draw = PilotRandom.FRand();
	LandingStyle = Draw < ButterChance ? ELandingStyle::Butter : Draw < ButterChance + FirmChance ? ELandingStyle::Firm : ELandingStyle::Normal;
	switch (LandingStyle)
	{
	case ELandingStyle::Butter:
	{
		// Flare from higher up, held off just above the runway: floats 30 to 100 m further, bleeds a few knots, touches
		// at about 60 ft/min and keeps the nose up for a few seconds. Not past the point where it could still brake for its exit
		FlareHeightCm = Handling.FlareHeightM * PilotRandom.FRandRange(118.f, 135.f);
		TouchdownSinkShare = PilotRandom.FRandRange(0.06f, 0.14f);
		FlarePitchDeg = PilotRandom.FRandRange(6.2f, 7.f);
		NoseHoldSeconds = Handling.NoseHoldSeconds * PilotRandom.FRandRange(1.2f, 1.5f);
		NoseDownRate = 0.85f * Handling.NoseDownRate;
		ThumpCm = 0.f;
		TouchdownSpeedCms = ApproachSpeedCms - 8.f * ATCUnits::KnotsToCms;
		const float Needed = (FMath::Square(TouchdownSpeedCms) - FMath::Square(RolloutEndSpeedCms)) / (2.f * 250.f);
		const float Extra = FMath::Min(PilotRandom.FRandRange(3000.f, 7000.f) * (1.f + 0.5f * Handling.GroundEffect), FMath::Max(FMath::Min(RolloutCm - Needed, MostFloat - Float), 0.f));
		TouchdownPoint += LandingDirection * Extra;
		RolloutCm -= Extra;
		Float += Extra;
		break;
	}
	case ELandingStyle::Firm:
		// Short flare, on the aiming point at 300 to 500 ft/min: the gear takes a thump, the nose comes down right away
		FlareHeightCm = Handling.FlareHeightM * PilotRandom.FRandRange(74.f, 88.f);
		TouchdownSinkShare = PilotRandom.FRandRange(0.4f, 0.55f);
		FlarePitchDeg = PilotRandom.FRandRange(4.5f, 5.2f);
		NoseHoldSeconds = Handling.NoseHoldSeconds * PilotRandom.FRandRange(0.5f, 0.75f);
		NoseDownRate = 1.35f * Handling.NoseDownRate;
		ThumpCm = PilotRandom.FRandRange(12.f, 20.f);
		TouchdownSpeedCms = ApproachSpeedCms - 3.f * ATCUnits::KnotsToCms;
		{
			// On the numbers, or a few metres past them
			const float Most = PilotRandom.FRandRange(-1500.f, 2600.f);
			if (Float > Most)
			{
				TouchdownPoint -= LandingDirection * (Float - Most);
				RolloutCm += Float - Most;
				Float = Most;
			}
		}
		break;
	default:
		FlareHeightCm = Handling.FlareHeightM * PilotRandom.FRandRange(93.f, 110.f);
		TouchdownSinkShare = PilotRandom.FRandRange(0.2f, 0.34f);
		FlarePitchDeg = PilotRandom.FRandRange(5.4f, 6.3f);
		NoseHoldSeconds = Handling.NoseHoldSeconds * PilotRandom.FRandRange(0.85f, 1.25f);
		NoseDownRate = Handling.NoseDownRate;
		ThumpCm = PilotRandom.FRandRange(4.f, 8.f);
		break;
	}
	RolloutDecelCms2 = FMath::Clamp((FMath::Square(TouchdownSpeedCms) - FMath::Square(RolloutEndSpeedCms)) / (2.f * RolloutCm), 100.f, 350.f);
	LandingToGoCm = ApproachDistanceM * ATCUnits::MetersToCm;
	LandingSpeedCms = ApproachSpeedCms;
	PitchDeg = 2.5f;
	RollDeg = 0.f;
	SinceTouchdown = -1.f;
	NoseRateDeg = 0.f;
	BrakeCms2 = 0.f;
	bSidestep = !IsVfr() && ApproachRoute && PlanSidestep(ApproachRoute);
	// VFR (small aircraft): in over the reporting points at 1,000 ft, then a base leg onto a short final, at up to 120 kt
	// before the final (eAIP short pattern: max TAS 120 kt)
	if (IsVfr() && PlanVfrApproach() > 0.f)
	{
		LandingToGoCm = VfrPathLength;
		LandingSpeedCms = FMath::Min(1.4f * ApproachSpeedCms, 120.f * ATCUnits::KnotsToCms);
		VfrNext = 0;
		FString Names;
		for (const FName& Name : VfrNames)
		{
			Names += Name.ToString() + TEXT(" ");
		}
		UE_LOG(LogATC, Display, TEXT("%s VFR arrival over %sto %s: %.1f km, base leg on the %s"), *Identity->Callsign.ToString(), *Names, *Route->RouteTag.ToString(),
			VfrPathLength / 100000.f, FVector2D::CrossProduct(FVector2D(LandingDirection), VfrPoints.Last() - FVector2D(TouchdownPoint)) >= 0.f ? TEXT("right") : TEXT("left"));
	}
	if (bSidestep)
	{
		// At least 1.5 km on the first final before the turn, so it is seen lined up for that runway
		LandingToGoCm = FMath::Max(LandingToGoCm, BackStraight + BackArc + 150000.f);
		UE_LOG(LogATC, Display, TEXT("%s on final for %s, sidesteps to %s: %.0f degree turn of %.0f m radius, %.0f m before touchdown"),
			*Identity->Callsign.ToString(), *ApproachRoute->RouteTag.ToString(), *Route->RouteTag.ToString(), FMath::RadiansToDegrees(SidestepTurnRad),
			SidestepRadius / 100.f, (BackStraight + BackArc) / 100.f);
	}

	// In the air nobody taxis behind it: no path until it joins the route. Its runway exit stays reserved (spawn manager)
	Movement->ClearPath();
	bLanding = true;
	SetActorTickEnabled(true);
	TickLanding(0.f);
	UpdateEngineSound();
	const float SinkFpm = TouchdownSinkShare * TouchdownSpeedCms * FMath::Tan(FMath::DegreesToRadians(3.f)) * 60.f / 30.48f;
	UE_LOG(LogATC, Display, TEXT("%s on final for %s, touchdown %.0f m past the threshold (aiming point %.0f m), %.0f m before the exit route, %.0f kt, %s, %s landing (%.0f m float, %.0f ft/min)"),
		*Identity->Callsign.ToString(), *Route->RouteTag.ToString(), Route->RunwayBeforeStartCm > 0.f ? (Route->RunwayBeforeStartCm - RolloutCm) / 100.f : -1.f,
		TouchdownFromEnd / 100.f, RolloutCm / 100.f, ApproachSpeedCms / ATCUnits::KnotsToCms, FMath::Abs(CrosswindKt) >= 9.f
		? *FString::Printf(TEXT("crosswind %.0f kt from the %s, gusts %.0f kt"), FMath::Abs(CrosswindKt), CrosswindKt > 0.f ? TEXT("right") : TEXT("left"), GustKt) : TEXT("calm"),
		LandingStyle == ELandingStyle::Butter ? TEXT("butter") : LandingStyle == ELandingStyle::Firm ? TEXT("firm") : TEXT("normal"), Float / 100.f, SinkFpm);
}

void AATCAircraft::TickLanding(float DeltaSeconds)
{
	ATaxiRoute* Route = LandingRoute.Get();
	if (!Route)
	{
		Remove();
		return;
	}

	// Landing clearance: on final it asks for its runway exit (and so joins the queue for it, with a head start over the
	// ground); still not free 1.5 km before touchdown, it goes around. Unless the one holding the exit is the landing
	// before it, rolling out or taxiing off: that one is gone by the time this one gets there (its own rollout takes
	// another half a minute), so it decides just before the threshold (150 m), like a pilot who sees the runway being vacated
	// (From 6 km out, as before the final got longer on 21-12-2026: the exit is not held for the ground any longer than it was)
	if (!bExitReserved && LandingToGoCm < 600000.f)
	{
		bExitReserved = ReserveRunwayExit();
		const AATCAircraft* Ahead = Cast<AATCAircraft>(ExitBlocker.Get());
		// (on the rollout the landing moves itself, not through Movement; in the turn off the runway it is down to ~6 kt)
		// One that is moving off the runway (taxiing in, or a departure passing behind the exit) only holds the taxiway behind
		// the exit, half a minute of rollout away, like traffic a controller clears a landing behind: decide 50 m before
		// touchdown (17-11-2026: two wide-bodies went around behind one taxiing in at 12 kt and one passing at 7 kt)
		const bool bMovingOff = Ahead && !Ahead->IsLanding() && Ahead->Movement->Speed > 50.f;
		// Rolling at 5 kt or more it is off long before this one, with half a minute of rollout to come, needs the exit: it
		// lands behind it, and waits a moment on the rollout if it must (25-11-2026: 4 go-arounds behind traffic at 5 to 11 kt)
		const bool bRollingOff = bMovingOff && Ahead->Movement->Speed > 230.f;
		const float DecideCm = Ahead && Ahead->IsLanding() ? 15000.f : bRollingOff ? 0.f : bMovingOff ? 5000.f : 150000.f;
		// Taken: on to the next exit down the runway, or an earlier one. Those taken too: it goes around (user 24-11-2026)
		if (!bExitReserved && LandingToGoCm > 0.f && LandingToGoCm < DecideCm && !TryOtherExit())
		{
			StartGoAround();
			return;
		}
		Route = LandingRoute.Get();
	}
	// Its exit known: its way in over the network for that lane (nothing when it has it already)
	if (bExitReserved)
	{
		PlanTaxiIn();
	}
	// Nobody else down on this runway any more when it crosses the threshold: no landing still rolling out, and nothing
	// standing on the part it will roll over (30-11-2026: a landing that had just turned onto its exit stood still on 06,
	// the next one landed on it). The real rule: no landing clearance before the runway is free
	if (LandingToGoCm > 0.f && LandingToGoCm < 15000.f)
	{
		UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
		for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
		{
			const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
			if (!Other || Other == this)
			{
				continue;
			}
			const FVector Offset = Other->GetActorLocation() - TouchdownPoint;
			const float Along = FVector::DotProduct(Offset, LandingDirection);
			const float Side = FMath::Abs(FVector::CrossProduct(LandingDirection, Offset).Z);
			const bool bRollingOut = Other->IsOnRunway() && (Other->LandingDirection | LandingDirection) > 0.98f && Side < 9000.f;
			// Standing still with its wings over the runway, or slow on the middle of it (one turning off at walking pace is
			// gone in time)
			const bool bStandingThere = !Other->IsLanding() && Offset.Z < 3000.f && Along > -30000.f && Along < RolloutCm + 10000.f
				&& ((Side < 4000.f && Other->Movement->Speed < 100.f) || (Side < 2000.f && Other->Movement->Speed < 520.f));
			if (bRollingOut || bStandingThere)
			{
				ExitBlocker = const_cast<AATCAircraft*>(Other);
				StartGoAround();
				return;
			}
		}
	}
	// With the exit, the first part of the way in: nobody pushes back or taxis into it the other way any more, so the
	// arrival never stops on its exit for a departure with the next landing behind it (23-11-2026: arrivals stood on the 27
	// exits for minutes for departures that had pushed back into their way, 4 go-arounds in 40 minutes)
	if (bExitReserved && !bTaxiInReserved)
	{
		TaxiInRetrySeconds -= DeltaSeconds;
		if (TaxiInRetrySeconds <= 0.f)
		{
			TaxiInRetrySeconds = 0.5f;
			bTaxiInReserved = ReserveTaxiIn(ExitLane.IsValid() ? ExitLane.Get() : Route);
		}
	}

	// Approach: a little slower towards the threshold. Rollout: braking down to taxi speed
	const float Approach = ApproachDistanceM * ATCUnits::MetersToCm;
	if (LandingToGoCm > 0.f)
	{
		// The last 6 km: a little slower towards the threshold
		const float Slowing = FMath::Min(Approach, 600000.f);
		float Target = FMath::Lerp(TouchdownSpeedCms, ApproachSpeedCms, FMath::Clamp(LandingToGoCm / Slowing, 0.f, 1.f));
		if (bVfrApproach)
		{
			// VFR: up to 120 kt over the reporting points, slowing to the approach speed from 5 km before touchdown
			const float Cruise = FMath::Min(1.4f * ApproachSpeedCms, 120.f * ATCUnits::KnotsToCms);
			Target = FMath::Lerp(Target, FMath::Max(Cruise, Target), FMath::Clamp((LandingToGoCm - 300000.f) / 200000.f, 0.f, 1.f));
		}
		// No catching up on final (user 21-12-2026): less than half a mile more than the least landing gap (atc.MinLandingGapNM,
		// 5 NM; at least 3.5 NM) behind a slower one on the same final, it flies that one's speed (never slower than its own
		// touchdown speed), like a controller asking for speed control
		UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
		static const IConsoleVariable* GapNM = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.MinLandingGapNM"));
		// Phase 3 (B11): in LVP and on snow the weather's larger gap (UTrafficSubsystem::WeatherLandingGapNM)
		const float SpeedControlCm = FMath::Max3(3.5f, (GapNM ? GapNM->GetFloat() : 5.f) + 0.5f, Traffic ? Traffic->WeatherLandingGapNM + 0.5f : 0.f) * 185200.f;
		for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
		{
			const AATCAircraft* Ahead = Cast<AATCAircraft>(Actor);
			if (Ahead && Ahead != this && Ahead->bLanding && !Ahead->bGoingAround && Ahead->LandingToGoCm > 0.f && Ahead->LandingToGoCm < LandingToGoCm
				&& (Ahead->LandingDirection | LandingDirection) > 0.98f
				&& FMath::Abs(FVector::CrossProduct(LandingDirection, Ahead->TouchdownPoint - TouchdownPoint).Z) < 10000.f
				&& LandingToGoCm - Ahead->LandingToGoCm < SpeedControlCm)
			{
				Target = FMath::Min(Target, FMath::Max(Ahead->LandingSpeedCms, TouchdownSpeedCms));
			}
		}
		// Smoothly, at most 1 m/s2 (the first call sets it)
		LandingSpeedCms = DeltaSeconds > 0.f ? FMath::FInterpConstantTo(LandingSpeedCms, Target, DeltaSeconds, 100.f) : Target;
	}
	else
	{
		// The rollout (user 25-11-2026: roll out first, then slow down gradually; 01-12-2026: "keep the speed up on the ground
		// but realistic"): drag and spoilers while the nose is still up, then autobrake and reversers down to the rollout speed
		// (50 to 60 kt), which it keeps; the last braking (about 1.4 m/s2) starts just in time to make its exit at exit speed.
		// One that is slow already with far still to go (it rolled on to a later exit or to the end) speeds up to about 30 kt
		const float Left = FMath::Max(RolloutCm + LandingToGoCm, 500.f);
		const float ExitNeed = FMath::Max((FMath::Square(LandingSpeedCms) - FMath::Square(RolloutEndSpeedCms)) / (2.f * Left), 0.f);
		const bool bHeavy = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy;
		// Phase 3 (B11): a wet or snowy runway brakes less (UTrafficSubsystem::BrakingFactor, from the weather)
		const UTrafficSubsystem* Surface = GetWorld()->GetSubsystem<UTrafficSubsystem>();
		const float Grip = Surface ? Surface->BrakingFactor : 1.f;
		const float ExitBrake = 140.f * Grip;
		const float Autobrake = (bHeavy ? 150.f : 180.f) * Grip * (LandingStyle == ELandingStyle::Firm ? 1.25f : LandingStyle == ELandingStyle::Butter ? 0.85f : 1.f);
		const bool bLastBraking = ExitNeed >= ExitBrake;
		const float Target = bLastBraking ? FMath::Min(ExitNeed, 380.f * Grip) : LandingSpeedCms > RollSpeedCms ? FMath::Max(ExitNeed, Autobrake) : 0.f;
		const float First = PitchDeg > 0.6f ? FMath::Max(FMath::Min(Target, 70.f), 0.6f * Target) : Target;
		BrakeCms2 = FMath::FInterpConstantTo(BrakeCms2, First, DeltaSeconds, (bHeavy ? 60.f : 90.f) + 0.5f * FMath::Max(Target - 200.f, 0.f));
		const float Floor = bLastBraking ? RolloutEndSpeedCms : FMath::Min(RollSpeedCms, LandingSpeedCms);
		LandingSpeedCms = FMath::Max(LandingSpeedCms - BrakeCms2 * DeltaSeconds, Floor);
		// Phase 3 (B6): when it is through 80 and 60 kt
		const float Time = GetWorld()->GetTimeSeconds();
		RolloutStats.At80Kt = RolloutStats.At80Kt < 0.f && LandingSpeedCms < 80.f * ATCUnits::KnotsToCms ? Time : RolloutStats.At80Kt;
		RolloutStats.At60Kt = RolloutStats.At60Kt < 0.f && LandingSpeedCms < 60.f * ATCUnits::KnotsToCms ? Time : RolloutStats.At60Kt;
		const float Pickup = FMath::Max(30.f * ATCUnits::KnotsToCms, RolloutEndSpeedCms);
		if (!bLastBraking && LandingSpeedCms < Pickup && Left > (FMath::Square(Pickup) - FMath::Square(RolloutEndSpeedCms)) / (2.f * ExitBrake) + 30000.f)
		{
			LandingSpeedCms = FMath::Min(LandingSpeedCms + 60.f * DeltaSeconds, Pickup);
		}
	}
	const bool bWasInTheAir = LandingToGoCm > 0.f;
	LandingToGoCm -= LandingSpeedCms * DeltaSeconds;
	while (bVfrApproach && VfrPointToGo.IsValidIndex(VfrNext) && LandingToGoCm <= VfrPointToGo[VfrNext])
	{
		Report(TAG_ATC_Event_Taxi_Waypoint, FString::Printf(TEXT("VFR %s"), *VfrNames[VfrNext].ToString()));
		++VfrNext;
	}
	// At touchdown: how far behind the next one on this final is (the landing gap, atc.MinLandingGapNM)
	if (bWasInTheAir && LandingToGoCm <= 0.f)
	{
		const AATCAircraft* Next = nullptr;
		UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
		for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
		{
			const AATCAircraft* Behind = Cast<AATCAircraft>(Actor);
			if (Behind && Behind != this && Behind->bLanding && !Behind->bGoingAround && Behind->LandingToGoCm > 0.f
				&& (Behind->LandingDirection | LandingDirection) > 0.98f
				&& FMath::Abs(FVector::CrossProduct(LandingDirection, Behind->TouchdownPoint - TouchdownPoint).Z) < 10000.f
				&& (!Next || Behind->LandingToGoCm < Next->LandingToGoCm))
			{
				Next = Behind;
			}
		}
		RolloutStats = FRolloutStats();
		RolloutStats.TouchdownAt = GetWorld()->GetTimeSeconds();
		RolloutStats.TouchdownKt = LandingSpeedCms / ATCUnits::KnotsToCms;
		RolloutStats.ToExitM = (RolloutCm + FMath::Max(LandingToGoCm, 0.f)) / 100.f;
		RolloutStats.BrakingFactor = Traffic ? Traffic->BrakingFactor : 1.f;
		UE_LOG(LogATC, Display, TEXT("%s touchdown, landing gap: %s"), *Identity->Callsign.ToString(),
			Next ? *FString::Printf(TEXT("%s %.1f NM behind"), *Next->Identity->Callsign.ToString(), Next->LandingToGoCm / 185200.f) : TEXT("nobody behind on this final"));
	}
	// Touchdown: the reversers roar
	if (LandingToGoCm < 0.f && EngineSound && EngineSound->GetThrust() < 0.6f)
	{
		UpdateEngineSound();
	}

	// 3 degree glide path, nose 2.5 degrees up; then the flare (from 9, 12 or 15 m by the landing style): the sink rate
	// drops to TouchdownSinkShare of the glide path's at touchdown (smooth cubic, the same slope as the glide path where
	// it starts) while the nose comes up to FlarePitchDeg. On the main gear first: the nose is held up NoseHoldSeconds,
	// then comes down at NoseDownRate degrees a second. A firm touchdown compresses the gear for a moment (thump)
	const float Glide = FMath::Tan(FMath::DegreesToRadians(3.f));
	const float FlareCm = FlareHeightCm / Glide;
	float Height = 0.f;
	float ThumpPitch = 0.f, ThumpRoll = 0.f;
	if (LandingToGoCm > FlareCm)
	{
		Height = bVfrApproach ? FMath::Min(LandingToGoCm * Glide, VfrTopCm) : LandingToGoCm * Glide;
		PitchDeg = 2.5f;
	}
	else if (LandingToGoCm > 0.f)
	{
		const float U = LandingToGoCm / FlareCm;
		const float S = TouchdownSinkShare;
		Height = FlareHeightCm * (S * U + 2.f * (1.f - S) * U * U - (1.f - S) * U * U * U);
		PitchDeg = FMath::Lerp(FlarePitchDeg, 2.5f, FMath::SmoothStep(0.f, 1.f, U));
	}
	else
	{
		SinceTouchdown = SinceTouchdown < 0.f ? 0.f : SinceTouchdown + DeltaSeconds;
		// The nose is held up, dips a moment when the spoilers come up, and is then let down slowly onto the nose gear
		const bool bLetDown = SinceTouchdown > NoseHoldSeconds;
		const float WantRate = bLetDown ? -FMath::Min(NoseDownRate, 0.2f + 1.4f * PitchDeg) : 0.f;
		NoseRateDeg = FMath::FInterpConstantTo(NoseRateDeg, WantRate, DeltaSeconds, 1.6f);
		PitchDeg = FMath::Max(PitchDeg + NoseRateDeg * DeltaSeconds, 0.f);
		if (SinceTouchdown > 0.5f && SinceTouchdown < 1.7f && PitchDeg > 1.f)
		{
			ThumpPitch -= 0.5f * FMath::Sin(PI * (SinceTouchdown - 0.5f) / 1.2f);
		}
		// The gear compresses (the model is rigid: it sinks a few cm), springs back and lifts the aircraft a little, then it
		// settles; the nose dips with it and the wings rock once
		const float ThumpSeconds = 0.6f;
		if (ThumpCm > 0.f && SinceTouchdown < ThumpSeconds)
		{
			const float Phase = SinceTouchdown / ThumpSeconds;
			const float Bounce = Phase < 0.35f ? -0.3f * FMath::Sin(PI * Phase / 0.35f) : 0.6f * FMath::Sin(PI * (Phase - 0.35f) / 0.65f);
			Height += ThumpCm * Bounce;
			ThumpPitch -= 0.04f * ThumpCm * FMath::Sin(PI * Phase) * (1.f - Phase);
			ThumpRoll = 0.02f * ThumpCm * FMath::Sin(2.f * PI * 1.5f * Phase) * (1.f - Phase);
		}
	}

	// On the final (or the sidestep turn); banked in a turn as an aircraft is: tan(bank) = v^2 * curvature / g
	FVector2D Ground = FVector2D(TouchdownPoint - LandingDirection * LandingToGoCm);
	FVector2D Heading = FVector2D(LandingDirection);
	float Curvature = 0.f;
	if (bSidestep && LandingToGoCm > 0.f)
	{
		SidestepAt(LandingToGoCm, Ground, Heading, Curvature);
	}
	else if (bVfrApproach && LandingToGoCm > 0.f)
	{
		VfrApproachAt(LandingToGoCm, Ground, Heading, Curvature);
	}

	// Hand flown: the pilot's small corrections around the centre line and the glide path (FlyPilot), lined up and on the
	// path by the flare. In a crosswind more gusts to correct, and they rock the wings. No crab (user 18-11-2026: "haal de
	// crabwalking weg"): the nose stays along the way it flies
	FinalSeconds += DeltaSeconds;
	float LateralCm = 0.f, LateralRate = 0.f, PilotBank = 0.f, PitchAdj = 0.f, WindRoll = 0.f, PitchWobble = 0.f;
	if (LandingToGoCm > 0.f)
	{
		const float T = FinalSeconds;
		const float Far = FMath::Clamp(LandingToGoCm / 600000.f, 0.f, 1.f);
		const float BeforeFlare = FMath::Clamp((LandingToGoCm - FlareCm) / 100000.f, 0.f, 1.f);
		FlyPilot(DeltaSeconds, Far);
		// What is left of the offset goes in the last 800 m before the middle of the flare, with the heading that makes it
		const float AlignLength = 80000.f;
		const float U = FMath::Clamp((LandingToGoCm - 0.5f * FlareCm) / AlignLength, 0.f, 1.f);
		const float Align = U * U * (3.f - 2.f * U);
		const float AlignSlope = U > 0.f && U < 1.f ? 6.f * U * (1.f - U) / AlignLength : 0.f;   // d Align / d to go
		LateralCm = LatCm * Align;
		LateralRate = LatVelCms * Align - LatCm * AlignSlope * LandingSpeedCms;   // the distance to go shrinks at the speed
		PilotBank = BankDeg * Align;
		Height += VertCm * BeforeFlare;
		PitchAdj = PitchAdjDeg * BeforeFlare;
		const float Turbulence = FMath::Abs(CrosswindKt) / 20.f;
		WindRoll = Turbulence * BeforeFlare * 1.5f * (0.6f * FMath::Sin(1.1f * T + WanderPhase[4]) + 0.4f * FMath::Sin(2.3f * T + WanderPhase[5]));
		PitchWobble = 0.3f * Turbulence * BeforeFlare * FMath::Sin(0.9f * T + WanderPhase[5]);
	}
	const FVector2D Side(-Heading.Y, Heading.X);
	Ground += Side * LateralCm;
	const float TrackYaw = FVector(Heading, 0.f).Rotation().Yaw + FMath::RadiansToDegrees(FMath::Atan2(LateralRate, FMath::Max(LandingSpeedCms, 1.f)));
	const float TurnBank = FMath::RadiansToDegrees(FMath::Atan(FMath::Square(LandingSpeedCms) * Curvature / 981.f));
	const float TargetRoll = FMath::Clamp(TurnBank + PilotBank + WindRoll, -30.f, 30.f);
	RollDeg = FMath::FInterpConstantTo(RollDeg, TargetRoll, DeltaSeconds, 12.f);
	const FVector Location(Ground.X, Ground.Y, TouchdownPoint.Z + Height);
	SetActorLocationAndRotation(Location, FRotator(PitchDeg + PitchAdj + PitchWobble + ThumpPitch, TrackYaw, RollDeg + ThumpRoll));

	// At the start of the arrival route: from here the taxi controller drives (exit, taxi in, stand)
	if (-LandingToGoCm >= RolloutCm)
	{
		bLanding = false;
		SetActorTickEnabled(Propellers.Num() > 0);
		// On the lane its exit is reserved on. That was picked from the air, before departures now on the taxiways had left
		// their gates: choose again with the traffic of now (the parallel taxiway when somebody comes the other way, keep
		// right), and take it if its exit is free (23-11-2026: an arrival met a departure head-on south of the H pier, both
		// on the same taxiway, and blocked the 27 exits for the rest of the session)
		ATaxiRoute* Lane = ExitLane.IsValid() ? ExitLane.Get() : Route;
		if (UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>())
		{
			FString Reason;
			ATaxiRoute* Better = Network->ChooseLane(this, Route, Route->GetLocationAt(LandingStartCm), &Reason);
			for (const FTaxiClaimRequest& Exit : UTaxiNetworkSubsystem::RunwayExitRequests(Route, LandingStartCm, AircraftType))
			{
				AActor* Blocker = nullptr;
				if (Better && Better != Lane && Exit.Route == Better && Network->ClaimStretch(this, Exit, Blocker, true) && ReserveTaxiIn(Better, true)
					&& Network->ClaimStretch(this, Exit, Blocker))
				{
					UE_LOG(LogATC, Display, TEXT("%s leaves the runway onto %s instead of %s: %s"), *Identity->Callsign.ToString(), *Better->RouteTag.ToString(),
						*Lane->RouteTag.ToString(), *Reason);
					Lane = Better;
					ExitLane = Better;
					// The way in reserved on the new lane instead of the old one
					Network->CancelReservations(this);
					bTaxiInReserved = ReserveTaxiIn(Better);
				}
			}
			// Its way in planned over the network (atc.DynamicRoutes), when it is for this lane and the network knows it
			// already (else the fixed lane: learning it now would cost tens of milliseconds in this frame)
			ATaxiRoute* Planned = PlannedTaxiIn.Get();
			if (Planned && PlannedTaxiInFor.Get() == Lane && !Network->IsPending(Planned))
			{
				Network->CancelReservations(this);
				bTaxiInReserved = ReserveTaxiIn(Planned);
				TaxiController->SetTemporaryRoute(Planned);   // gone again when it is done with it
				PlannedTaxiIn = nullptr;
				UE_LOG(LogATC, Display, TEXT("%s taxis in over its planned way (%.0f m instead of %.0f m)"), *Identity->Callsign.ToString(),
					Planned->GetLength() / 100.f, Lane->GetLength() / 100.f);
				Lane = Planned;
			}
			else if (Planned)
			{
				UE_LOG(LogATC, Display, TEXT("%s taxis in over the fixed route %s: its planned way is %s"), *Identity->Callsign.ToString(), *Lane->RouteTag.ToString(),
					PlannedTaxiInFor.Get() != Lane ? TEXT("for another lane") : TEXT("not known to the taxi network yet"));
			}
		}
		DropPlannedTaxiIn();
		// A landing route planned for it alone is its taxi controller's from now on; the other exits it did not take go
		if (Lane->bTemporary)
		{
			TaxiController->SetTemporaryRoute(Lane);
		}
		DropOtherExits(Lane);
		// No jump: it keeps its place and heading and joins the line of the exit as it rolls
		Movement->SetPath(Route->Spline, ETravelDirection::Forward, true, LandingStartCm, false);
		// Off the runway first: until it is on its stand it goes before ground traffic, or it blocks its runway's exits
		TaxiController->bPriority = true;
		TaxiController->StartTaxiOnLane(Route, Lane, LandingStartCm, LandingEndCm);
		Movement->TakeOver(LandingSpeedCms, -BrakeCms2);
		RolloutStats.TurnOffAt = GetWorld()->GetTimeSeconds();
		RolloutStats.TurnOffKt = LandingSpeedCms / ATCUnits::KnotsToCms;
		UE_LOG(LogATC, Display, TEXT("%s landed, rolling out at %.0f kt onto %s"), *Identity->Callsign.ToString(),
			LandingSpeedCms / ATCUnits::KnotsToCms, *Lane->RouteTag.ToString());
		Report(TAG_ATC_Event_Traffic_Landed, Lane->RouteTag.ToString());
	}
}

void AATCAircraft::FlyPilot(float DeltaSeconds, float Far)
{
	// Gusts: a push sideways and up or down that changes over a few seconds (random, with a memory: Ornstein-Uhlenbeck)
	const float Turbulence = FMath::Abs(CrosswindKt) / 20.f;
	const float LatGustSigma = 28.f + 45.f * Turbulence;    // cm/s2
	const float VertGustSigma = 14.f + 20.f * Turbulence;
	auto Gauss = [this]()
	{
		const float U1 = FMath::Max(PilotRandom.FRand(), 1e-6f);
		return FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * PI * PilotRandom.FRand());
	};
	const float Speed = FMath::Max(LandingSpeedCms, 1000.f);
	for (float Left = DeltaSeconds; Left > 0.f; )
	{
		const float Dt = FMath::Min(Left, 0.02f);
		Left -= Dt;
		LatGustCms2 += -LatGustCms2 / 3.f * Dt + LatGustSigma * FMath::Sqrt(2.f / 3.f * Dt) * Gauss();
		VertGustCms2 += -VertGustCms2 / 2.5f * Dt + VertGustSigma * FMath::Sqrt(2.f / 2.5f * Dt) * Gauss();

		// Every second or so the pilot looks and moves the yoke: back towards the centre line, calmer when close and
		// tighter near the runway; a few degrees of bank at most, wings level again once on the line
		LatInputTimer -= Dt;
		if (LatInputTimer <= 0.f)
		{
			LatInputTimer = PilotDelay * PilotRandom.FRandRange(0.7f, 1.4f);
			const float WantVel = FMath::Clamp(-LatCm / FMath::Lerp(6.f, 14.f, Far), -250.f, 250.f);
			const float MaxBank = FMath::Lerp(4.f, 8.f, Far);
			BankCmdDeg = FMath::Abs(LatCm) < 150.f && FMath::Abs(LatVelCms) < 40.f
				? PilotRandom.FRandRange(-0.4f, 0.4f)
				: FMath::Clamp(0.03f * PilotGain * PilotRandom.FRandRange(0.8f, 1.25f) * (WantVel - LatVelCms), -MaxBank, MaxBank);
		}
		BankDeg = FMath::FInterpConstantTo(BankDeg, BankCmdDeg, Dt, 5.f);
		LatVelCms += (981.f * FMath::Tan(FMath::DegreesToRadians(BankDeg)) + LatGustCms2 - 0.05f * LatVelCms) * Dt;
		LatCm += LatVelCms * Dt;

		// Glide path: a touch of nose up or down (at most 1.2 degrees), the sink rate follows within a second or two
		VertInputTimer -= Dt;
		if (VertInputTimer <= 0.f)
		{
			VertInputTimer = PilotDelay * PilotRandom.FRandRange(1.f, 2.f);
			const float WantVel = FMath::Clamp(-VertCm / FMath::Lerp(5.f, 10.f, Far), -150.f, 150.f);
			PitchCmdDeg = FMath::Abs(VertCm) < 60.f && FMath::Abs(VertVelCms) < 20.f ? 0.f
				: FMath::Clamp(FMath::RadiansToDegrees(WantVel / Speed) * PilotGain, -1.2f, 1.2f);
		}
		PitchAdjDeg = FMath::FInterpConstantTo(PitchAdjDeg, PitchCmdDeg, Dt, 1.f);
		VertVelCms += ((Speed * FMath::DegreesToRadians(PitchAdjDeg) - VertVelCms) / 1.5f + VertGustCms2) * Dt;
		VertCm += VertVelCms * Dt;
	}
}

bool AATCAircraft::ReserveRunwayExit()
{
	UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
	const TArray<FTaxiClaimRequest> Exits = UTaxiNetworkSubsystem::RunwayExitRequests(LandingRoute.Get(), LandingStartCm, AircraftType);
	if (!Network || Exits.Num() == 0)
	{
		return true;
	}
	// The exits go in the order of landing: not before a landing ahead of it on the same final has its own (30-11-2026: on 06
	// one just put on final took the shared exit while the one ahead was 144 m from the threshold, and that one went around)
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
		if (Other && Other != this && Other->bLanding && !Other->bExitReserved && Other->LandingToGoCm > 0.f && Other->LandingToGoCm < LandingToGoCm
			&& (Other->LandingDirection | LandingDirection) > 0.98f && FMath::Abs(FVector::CrossProduct(LandingDirection, Other->TouchdownPoint - TouchdownPoint).Z) < 10000.f)
		{
			ExitBlocker = const_cast<AATCAircraft*>(Other);
			return false;
		}
	}
	// The first lane whose exit and way in are free, else the first whose exit is free; none free: it queues on the landing route
	AActor* Blocker = nullptr;
	const FTaxiClaimRequest* Free = Exits.FindByPredicate([this, Network, &Blocker](const FTaxiClaimRequest& Exit)
		{ return Network->ClaimStretch(this, Exit, Blocker, true) && ReserveTaxiIn(Exit.Route, true); });
	Free = Free ? Free : Exits.FindByPredicate([this, Network, &Blocker](const FTaxiClaimRequest& Exit) { return Network->ClaimStretch(this, Exit, Blocker, true); });
	const FTaxiClaimRequest& Exit = Free ? *Free : Exits[0];
	const bool bReserved = Network->ClaimStretch(this, Exit, Blocker);
	ExitBlocker = Blocker;
	ExitLane = Exit.Route;
	return bReserved;
}

void AATCAircraft::SetOtherExits(const TArray<ATaxiRoute*>& Routes)
{
	OtherExits.Reset();
	for (ATaxiRoute* Route : Routes)
	{
		OtherExits.Add(Route);
	}
}

bool AATCAircraft::TryOtherExit()
{
	UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
	if (!Network)
	{
		return false;
	}
	// The other exits of this runway this aircraft can still make from its touchdown point: not braking harder than a firm
	// landing does (an earlier one), and at least 400 m of rollout
	struct FOption
	{
		ATaxiRoute* Route = nullptr;
		float RolloutCm = 0.f;
	};
	TArray<FOption> Options;
	for (const TWeakObjectPtr<ATaxiRoute>& Weak : OtherExits)
	{
		ATaxiRoute* Other = Weak.Get();
		if (!Other || Other == LandingRoute.Get())
		{
			continue;
		}
		const FVector Offset = Other->GetLocationAt(0.f) - TouchdownPoint;
		const float Rollout = Offset.Dot(LandingDirection);
		const float Beside = FMath::Abs(FVector::CrossProduct(LandingDirection, Offset).Z);
		if (Rollout > 40000.f && Beside < 3000.f
			&& (FMath::Square(TouchdownSpeedCms) - FMath::Square(RolloutEndSpeedCms)) / (2.f * Rollout) < 350.f)
		{
			Options.Add({ Other, Rollout });
		}
	}
	// On down the runway first, the nearest one; then the earlier ones, the nearest first
	Options.Sort([this](const FOption& A, const FOption& B)
	{
		const bool bOnA = A.RolloutCm >= RolloutCm, bOnB = B.RolloutCm >= RolloutCm;
		return bOnA != bOnB ? bOnA : FMath::Abs(A.RolloutCm - RolloutCm) < FMath::Abs(B.RolloutCm - RolloutCm);
	});
	// Exit and way in free; else the exit alone
	for (const bool bWayInToo : { true, false })
	{
		for (const FOption& Option : Options)
		{
			for (const FTaxiClaimRequest& Exit : UTaxiNetworkSubsystem::RunwayExitRequests(Option.Route, 0.f, AircraftType))
			{
				AActor* Blocker = nullptr;
				const FTaxiClaimRequest Way = UTaxiNetworkSubsystem::TaxiInRequest(Exit.Route, Exit.RearCm + Exit.LengthCm + 1000.f, AircraftType);
				if (!Network->ClaimStretch(this, Exit, Blocker, true) || (bWayInToo && !Network->ReserveTwoWay(this, Way, Blocker, true)))
				{
					continue;
				}
				const AActor* Holder = ExitBlocker.Get();
				UE_LOG(LogATC, Display, TEXT("%s %s: exit of %s taken by %s, takes %s (%.0f m of rollout instead of %.0f m)"), *Identity->Callsign.ToString(),
					Option.RolloutCm >= RolloutCm ? TEXT("rolls on") : TEXT("brakes for an earlier exit"), *LandingRoute->RouteTag.ToString(),
					Holder && Holder->Implements<UAircraftInfo>() ? *IAircraftInfo::Execute_GetCallsign(Holder).ToString() : TEXT("?"),
					*Option.Route->RouteTag.ToString(), Option.RolloutCm / 100.f, RolloutCm / 100.f);
				LeaveTaxiNetwork();
				LandingRoute = Option.Route;
				ExitLane = Option.Route;
				LandingStartCm = 0.f;
				RolloutCm = Option.RolloutCm;
				RolloutDecelCms2 = FMath::Clamp((FMath::Square(TouchdownSpeedCms) - FMath::Square(RolloutEndSpeedCms)) / (2.f * RolloutCm), 60.f, 350.f);
				bTaxiInReserved = false;
				TaxiInRetrySeconds = 0.f;
				bExitReserved = ReserveRunwayExit();
				return bExitReserved;
			}
		}
	}
	return false;
}

bool AATCAircraft::ReserveTaxiIn(ATaxiRoute* Lane, bool bCheckOnly)
{
	UTaxiNetworkSubsystem* Network = GetWorld() ? GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
	const ATaxiRoute* Route = LandingRoute.Get();
	if (!Network || !Lane || !Route || !AircraftType)
	{
		return true;
	}
	const float StartCm = Lane == Route ? LandingStartCm : UAircraftMovementComponent::GetDistanceClosestTo(Lane->Spline, Route->GetLocationAt(LandingStartCm));
	AActor* Blocker = nullptr;
	return Network->ReserveTwoWay(this, UTaxiNetworkSubsystem::TaxiInRequest(Lane, StartCm, AircraftType), Blocker, bCheckOnly);
}

void AATCAircraft::PlanTaxiIn()
{
	ATaxiRoute* Lane = ExitLane.Get();
	// A landing route planned over the network (atc.FixedArrivalRoutes 0) has its way in already
	if (!UTrafficSubsystem::UsesDynamicRoutes() || !Lane || Lane->bTemporary || PlannedTaxiInFor.Get() == Lane)
	{
		return;
	}
	DropPlannedTaxiIn();
	PlannedTaxiInFor = Lane;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Graph)
	{
		return;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	FString What;
	PlannedTaxiIn = ATCTaxiPlanner::SpawnArrivalRoute(GetWorld(), *Graph, Lane, AircraftType, &What);
	UE_LOG(LogATC, Display, TEXT("%s: way in from the exit of %s %s in %.1f ms: %s"), *Identity->Callsign.ToString(), *Lane->RouteTag.ToString(),
		PlannedTaxiIn.IsValid() ? TEXT("planned over the network") : TEXT("stays the fixed route"), (FPlatformTime::Seconds() - StartSeconds) * 1000.0, *What);
}

void AATCAircraft::DropOtherExits(const ATaxiRoute* Keep)
{
	for (const TWeakObjectPtr<ATaxiRoute>& Weak : OtherExits)
	{
		ATaxiRoute* Other = Weak.Get();
		if (Other && Other->bTemporary && Other != Keep && (!TaxiController || Other != TaxiController->GetTemporaryRoute()))
		{
			Other->Destroy();
		}
	}
	OtherExits.Reset();
}

void AATCAircraft::DropPlannedTaxiIn()
{
	if (ATaxiRoute* Planned = PlannedTaxiIn.Get())
	{
		Planned->Destroy();
	}
	PlannedTaxiIn = nullptr;
}

bool AATCAircraft::UsesRoute(const ATaxiRoute* Route) const
{
	return Route && (TaxiController->Route == Route || TaxiController->PlannedRoute == Route || TaxiController->GetTemporaryRoute() == Route
		|| LandingRoute.Get() == Route || ExitLane.Get() == Route || PlannedTaxiIn.Get() == Route || OtherExits.Contains(Route));
}

void AATCAircraft::StartGoAround()
{
	// Missed approach: full power and climb straight ahead; it leaves the circuit (it does not come back here)
	const AActor* Blocker = ExitBlocker.Get();
	const AATCAircraft* Ahead = Cast<AATCAircraft>(Blocker);
	const FString State = Ahead ? FString::Printf(TEXT(", %s, %.0f kt, %.0f m to go"), Ahead->IsLanding() ? TEXT("landing") : Ahead->TaxiController->bPriority
		? TEXT("taxiing in") : *UEnum::GetValueAsString(Ahead->TaxiController->GetState()), Ahead->Movement->Speed / ATCUnits::KnotsToCms, LandingToGoCm / 100.f) : FString();
	if (!GoAroundReason.IsEmpty())
	{
		UE_LOG(LogATC, Display, TEXT("%s goes around: %s (%s, %.0f m to go)"), *Identity->Callsign.ToString(), *GoAroundReason,
			LandingRoute.IsValid() ? *LandingRoute->RouteTag.ToString() : TEXT("?"), LandingToGoCm / 100.f);
	}
	else
	{
		UE_LOG(LogATC, Display, TEXT("%s goes around: runway exit of %s not free (%s%s)"), *Identity->Callsign.ToString(),
			LandingRoute.IsValid() ? *LandingRoute->RouteTag.ToString() : TEXT("?"), Blocker && Blocker->Implements<UAircraftInfo>()
			? *FString::Printf(TEXT("held by %s"), *IAircraftInfo::Execute_GetCallsign(Blocker).ToString()) : TEXT("held"), *State);
	}
	LeaveTaxiNetwork();
	DropPlannedTaxiIn();
	bLanding = false;
	bGoingAround = true;
	bTakeoffOnLine = false;
	bTakingOff = true;
	TakeoffSpeedCms = LandingSpeedCms;
	TakeoffSeconds = 0.f;
	// Still in the air, coming down the glide path: the nose comes up and the descent turns into a climb
	bLiftedOff = true;
	FlightPathDeg = -3.f;
	const FAircraftHandling Handling = AircraftType ? AircraftType->Handling : FAircraftHandling();
	Departure = FATCDeparture();
	DepartureLeg = 0;
	bInLeg = false;
	FlownCm = 0.f;
	HoldYawDeg = GetActorRotation().Yaw;
	TakeoffLineStart = TouchdownPoint;
	RotateSpeedKt = LandingSpeedCms / ATCUnits::KnotsToCms;
	TakeoffAccelCms2 = 120.f;
	RotateGoalDeg = FMath::Max(float(Handling.RotatePitchDeg.Y), 11.f);
	RotateRateDeg = Handling.RotateRateDeg;
	ClimbGoalDeg = 0.9f * Handling.ClimbDeg;
	RollRateMaxDeg = Handling.RollRateDeg;
	GroundEffect = Handling.GroundEffect;
	PitchRateDeg = PathRateDeg = RollRateDeg = 0.f;
	UpdateEngineSound();
}

void AATCAircraft::TickTakeoff(float DeltaSeconds)
{
	TakeoffSeconds += DeltaSeconds;
	const bool bHeavy = AircraftType && AircraftType->WakeCategory >= EWakeCategory::Heavy;
	const float Rotate = RotateSpeedKt * ATCUnits::KnotsToCms;
	const float HeightCm = GetActorLocation().Z - TakeoffLineStart.Z;

	// Speed: the engines spool up in a few seconds, the drag grows; in the air it climbs at Vr + 20 kt and speeds up from
	// about 350 m (1,200 ft), with the nose a little lower
	// VFR (SetVfrRoute): it stays at its height (1,000 ft) and flies over the reporting points at up to 140 kt
	const bool bVfr = VfrPoints.Num() > 0 && !bGoingAround;
	const bool bSpeedUp = bLiftedOff && HeightCm > (bVfr ? 0.6f * VfrTopCm : 35000.f);
	if (!bLiftedOff)
	{
		const float Spool = FMath::SmoothStep(0.f, 1.f, TakeoffSeconds / (bHeavy ? 6.f : 4.5f));
		const float Share = TakeoffSpeedCms / FMath::Max(Rotate, 1.f);
		TakeoffSpeedCms += TakeoffAccelCms2 * Spool * (1.f - 0.25f * FMath::Min(Share * Share, 1.4f)) * (PitchDeg > 2.f ? 0.75f : 1.f) * DeltaSeconds;
	}
	else
	{
		const float Goal = bSpeedUp ? (bVfr ? FMath::Min(1.9f * RotateSpeedKt, 140.f) : bHeavy ? 235.f : 220.f) : RotateSpeedKt + 20.f;
		TakeoffSpeedCms = FMath::FInterpConstantTo(TakeoffSpeedCms, FMath::Max(Goal * ATCUnits::KnotsToCms, TakeoffSpeedCms), DeltaSeconds, bSpeedUp ? 45.f : 0.4f * TakeoffAccelCms2);
	}

	// Rotation: the nose comes up gently, at the type's rate, and eases into the attitude; a crew rotates a little late or
	// early. Once airborne a degree and a half more. A change of attitude itself has inertia: no jerks
	float PitchGoal = 0.f;
	if (TakeoffSpeedCms >= Rotate + Pilot.RotateDelay * 0.75f * TakeoffAccelCms2 || bLiftedOff)
	{
		PitchGoal = RotateGoalDeg + (bLiftedOff ? 1.5f : 0.f) - (bSpeedUp ? 2.5f : 0.f);
	}
	// VFR: levelling off at its height, the nose down to cruise
	const float VfrClimbLeft = bVfr ? FMath::Clamp((VfrTopCm - HeightCm) / 8000.f, 0.f, 1.f) : 1.f;
	if (bVfr && bLiftedOff)
	{
		PitchGoal = FMath::Lerp(1.5f, PitchGoal, VfrClimbLeft);
	}
	const float Nose = PitchGoal - PitchDeg;
	const float WantPitchRate = FMath::Clamp(Nose / 0.9f, -0.8f, bLiftedOff && !bGoingAround ? 0.7f * RotateRateDeg : RotateRateDeg);
	PitchRateDeg = FMath::FInterpConstantTo(PitchRateDeg, WantPitchRate, DeltaSeconds, bHeavy ? 1.1f : 1.8f);
	PitchDeg += PitchRateDeg * DeltaSeconds;

	// Off the ground at about three quarters of the rotation; the climb follows the nose, held back by the ground effect
	// (the cushion of air under a big wing) close to the runway
	const float LiftDeg = 0.72f * RotateGoalDeg;
	if (!bLiftedOff && PitchDeg >= LiftDeg)
	{
		bLiftedOff = true;
		UE_LOG(LogATC, Display, TEXT("%s airborne, %.0f m down the runway, %.0f kt"), *Identity->Callsign.ToString(),
			FVector::Dist2D(GetActorLocation(), TakeoffLineStart) / 100.f, TakeoffSpeedCms / ATCUnits::KnotsToCms);
	}
	if (bLiftedOff)
	{
		const float HalfSpan = AircraftType ? AircraftType->GetHalfSpanCm() : 1800.f;
		const float Cushion = 1.f - 0.6f * GroundEffect * FMath::Exp(-FMath::Max(HeightCm, 0.f) / (0.7f * HalfSpan));
		const float PathGoal = ClimbGoalDeg * FMath::Clamp((PitchDeg - 0.45f * LiftDeg) / FMath::Max(RotateGoalDeg - 0.45f * LiftDeg, 1.f), 0.f, 1.15f) * (bSpeedUp ? 0.85f : 1.f) * VfrClimbLeft;
		const float WantPathRate = FMath::Clamp((PathGoal - FlightPathDeg) / 1.2f, -1.f, (bHeavy ? 1.3f : 1.8f) * Cushion);
		PathRateDeg = FMath::FInterpConstantTo(PathRateDeg, WantPathRate, DeltaSeconds, 1.2f);
		FlightPathDeg += PathRateDeg * DeltaSeconds;
		FlightPathDeg = bGoingAround ? FlightPathDeg : FMath::Max(FlightPathDeg, 0.f);
		FlownCm += TakeoffSpeedCms * DeltaSeconds;
	}

	// The departure: straight along the runway until its first turn, then leg by leg. The bank makes the turn (g tan(bank) / v),
	// rolls in and out at the type's rate; wings level before 150 m
	FRotator Rotation = GetActorRotation();
	if (!bVfr && !bInLeg && bLiftedOff && Departure.Legs.IsValidIndex(DepartureLeg))
	{
		const FATCDepartureLeg& Leg = Departure.Legs[DepartureLeg];
		if (HeightCm > Leg.HeightM * 100.f && FlownCm > Leg.FromM * 100.f)
		{
			bInLeg = true;
			bTakeoffOnLine = false;
			LegTurnLeftDeg = FRotator::NormalizeAxis(Leg.TrackDeg - Rotation.Yaw);
			if (Leg.Turn != 0 && LegTurnLeftDeg * Leg.Turn < 0.f && FMath::Abs(LegTurnLeftDeg) > 60.f)
			{
				LegTurnLeftDeg += Leg.Turn * 360.f;   // the long way round, on the side of the departure
			}
		}
	}
	float WantRoll = 0.f;
	// VFR: from 120 m straight for the next reporting point (bank up to 25 degrees); passed within 600 m, or once it is behind
	// and within 3 km. Over the last one it has left the control zone
	if (bVfr && bLiftedOff && HeightCm > 12000.f && VfrPoints.IsValidIndex(VfrNext))
	{
		bTakeoffOnLine = false;
		const FVector2D To = VfrPoints[VfrNext] - FVector2D(GetActorLocation());
		const FVector2D Forward = FVector2D(FRotator(0.f, Rotation.Yaw, 0.f).Vector());
		if (To.Size() < 60000.f || (FVector2D::DotProduct(To, Forward) < 0.f && To.Size() < 300000.f))
		{
			Report(TAG_ATC_Event_Taxi_Waypoint, FString::Printf(TEXT("VFR %s"), *VfrNames[VfrNext].ToString()));
			++VfrNext;
			if (!VfrPoints.IsValidIndex(VfrNext))
			{
				Remove();
				return;
			}
		}
		const FVector2D Next = VfrPoints[VfrNext] - FVector2D(GetActorLocation());
		WantRoll = FMath::Clamp(1.5f * FRotator::NormalizeAxis(FVector(Next, 0.f).Rotation().Yaw - Rotation.Yaw), -25.f, 25.f);
	}
	else if (bInLeg)
	{
		const float Bank = Departure.Legs[DepartureLeg].BankDeg;
		WantRoll = FMath::Clamp(1.5f * LegTurnLeftDeg, -Bank, Bank);
	}
	else if (bLiftedOff && !bTakeoffOnLine)
	{
		WantRoll = FMath::Clamp(2.f * FRotator::NormalizeAxis(HoldYawDeg - Rotation.Yaw), -4.f, 4.f);
	}
	// Small corrections by hand in the first climb
	WantRoll += bLiftedOff && !bInLeg ? 0.5f * FMath::Sin(0.9f * TakeoffSeconds + 2.f * Pilot.Bank) : 0.f;
	const float WantRollRate = bLiftedOff ? FMath::Clamp((WantRoll - RollDeg) / 0.8f, -RollRateMaxDeg, RollRateMaxDeg) : -RollDeg;
	RollRateDeg = FMath::FInterpConstantTo(RollRateDeg, WantRollRate, DeltaSeconds, 1.6f * RollRateMaxDeg);
	RollDeg += RollRateDeg * DeltaSeconds;
	if (bTakeoffOnLine)
	{
		Rotation.Yaw = TakeoffLineDir.Rotation().Yaw;
	}
	else if (bLiftedOff)
	{
		const float Turned = FMath::RadiansToDegrees(981.f * FMath::Tan(FMath::DegreesToRadians(RollDeg)) / FMath::Max(TakeoffSpeedCms, 1.f)) * DeltaSeconds;
		Rotation.Yaw += Turned;
		LegTurnLeftDeg -= bInLeg ? Turned : 0.f;
		if (bInLeg && FMath::Abs(LegTurnLeftDeg) < 0.6f)
		{
			bInLeg = false;
			HoldYawDeg = Departure.Legs[DepartureLeg].TrackDeg;
			++DepartureLeg;
		}
	}
	Rotation.Pitch = PitchDeg;
	Rotation.Roll = RollDeg;

	const float Path = FMath::DegreesToRadians(FlightPathDeg);
	const FVector Flat = FRotator(0.f, Rotation.Yaw, 0.f).Vector();
	FVector Location = GetActorLocation() + (Flat * FMath::Cos(Path) + FVector::UpVector * FMath::Sin(Path)) * TakeoffSpeedCms * DeltaSeconds;
	if (bTakeoffOnLine)
	{
		// Any sideways offset from the centre line (a few centimetres at the lineup) goes away within a few seconds
		const FVector Side = FVector::CrossProduct(FVector::UpVector, TakeoffLineDir);
		const float Offset = FVector::DotProduct(Location - TakeoffLineStart, Side);
		Location -= Side * (Offset - FMath::FInterpTo(Offset, 0.f, DeltaSeconds, 1.5f));
	}
	SetActorLocationAndRotation(Location, Rotation);

	// Out of sight of the tower, well on its way: 2,400 m up or 18 km out (a go-around: 600 m)
	// (VFR: gone over its last reporting point, or after 15 minutes or 40 km)
	if (TakeoffSeconds > (bVfr ? 900.f : 330.f) || (bLiftedOff && (HeightCm > (bGoingAround ? 60000.f : 240000.f) || FlownCm > (bVfr ? 4000000.f : 1800000.f))))
	{
		Remove();
	}
}

void AATCAircraft::HandlePushbackState(EPushbackState OldState, EPushbackState NewState)
{
	const FString Name = StaticEnum<EPushbackState>()->GetNameStringByValue(static_cast<int64>(NewState));
	Report(NewState == EPushbackState::Completed ? TAG_ATC_Event_Pushback_Completed : TAG_ATC_Event_Pushback_State, Name);
}

bool AATCAircraft::RequestPushback_Implementation(const FPushbackRequest& Request)
{
	return PushbackController->RequestPushback(Request, Identity->Stand);
}

bool AATCAircraft::StartTaxi_Implementation(ATaxiRoute* Route)
{
	return TaxiController->StartTaxi(Route);
}

void AATCAircraft::SetTowerHold(bool bHold)
{
	TaxiController->SetTowerHold(bHold);
	PushbackController->SetTowerHold(bHold);
}

bool AATCAircraft::IsTowerHeld() const
{
	return TaxiController->IsTowerHeld() || PushbackController->IsTowerHeld();
}

bool AATCAircraft::CanBeHeldFromTower() const
{
	if (bLanding || bTakingOff)
	{
		return false;
	}
	const EPushbackState Push = PushbackController->GetState();
	const ETaxiState Taxi = TaxiController->GetState();
	return Push == EPushbackState::TugConnecting || Push == EPushbackState::Pushing || Push == EPushbackState::Stopping
		|| Push == EPushbackState::TugDisconnecting || Taxi == ETaxiState::Taxiing || Taxi == ETaxiState::Braking || Taxi == ETaxiState::Holding;
}

bool AATCAircraft::HoldPosition_Implementation()
{
	return TaxiController->HoldPosition();
}

bool AATCAircraft::ContinueTaxi_Implementation()
{
	return TaxiController->ContinueTaxi();
}

void AATCAircraft::SetSpeedLimit_Implementation(float Knots)
{
	TaxiController->SetCommandedSpeedKt(Knots);
}

FName AATCAircraft::GetCallsign_Implementation() const
{
	return Identity->Callsign;
}

UAircraftTypeData* AATCAircraft::GetAircraftType_Implementation() const
{
	return AircraftType;
}

FText AATCAircraft::GetStatusText_Implementation() const
{
	if (bGoingAround)
	{
		return FText::FromString(FString::Printf(TEXT("Go-around %.0f kt"), TakeoffSpeedCms / ATCUnits::KnotsToCms));
	}
	if (bLanding)
	{
		return FText::FromString(FString::Printf(TEXT("%s %.0f kt%s"), LandingToGoCm > 0.f ? TEXT("Final approach") : TEXT("Landing rollout"),
			LandingSpeedCms / ATCUnits::KnotsToCms, FMath::Abs(CrosswindKt) >= 9.f && LandingToGoCm > 0.f
			? *FString::Printf(TEXT(", crosswind %.0f kt from the %s"), FMath::Abs(CrosswindKt), CrosswindKt > 0.f ? TEXT("right") : TEXT("left")) : TEXT("")));
	}
	if (bTakingOff)
	{
		return FText::FromString(FString::Printf(TEXT("Takeoff %.0f kt"), TakeoffSpeedCms / ATCUnits::KnotsToCms));
	}
	const float Knots = Movement->Speed / ATCUnits::KnotsToCms;
	if (PushbackController->GetState() != EPushbackState::Parked && PushbackController->GetState() != EPushbackState::Completed)
	{
		return FText::FromString(FString::Printf(TEXT("Pushback: %s %.0f kt"),
			*StaticEnum<EPushbackState>()->GetNameStringByValue(static_cast<int64>(PushbackController->GetState())), Knots));
	}
	const AActor* Traffic = TaxiController->GetTrafficAhead();
	const FString Waiting = Traffic && Traffic->Implements<UAircraftInfo>()
		? FString::Printf(TEXT(", behind %s"), *IAircraftInfo::Execute_GetCallsign(Traffic).ToString()) : FString();
	return FText::FromString(FString::Printf(TEXT("%s %.0f kt%s"),
		*StaticEnum<ETaxiState>()->GetNameStringByValue(static_cast<int64>(TaxiController->GetState())), Knots, *Waiting));
}
