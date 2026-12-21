#include "PoliceHelicopter.h"
#include "AircraftIdentityComponent.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCSoundComponent.h"
#include "ATCUnits.h"
#include "RadioSubsystem.h"
#include "TimeOfDaySubsystem.h"
#include "WeatherSubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshSocket.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameplayTagContainer.h"
#include "HAL/IConsoleManager.h"
#include "TimerManager.h"

namespace
{
	TAutoConsoleVariable<float> CVarHeliPatrolMinutes(TEXT("atc.HeliPatrolMinutes"), 4.f,
		TEXT("Minutes after the start of a session on Schiphol that the police EC135 goes on patrol; afterwards every 3 to 5 times as long (0 = only with ATC.Heli ec135)"));
	TAutoConsoleVariable<float> CVarHeliSpecialMinutes(TEXT("atc.HeliSpecialMinutes"), 9.f,
		TEXT("Minutes after the start of a session on Schiphol that the police AW139 flies a special operation; afterwards every 3 to 5 times as long (0 = only with ATC.Heli aw139)"));
	TAutoConsoleVariable<int32> CVarHeliLook(TEXT("atc.HeliLook"), 0,
		TEXT("The desktop view follows police helicopter 1 (EC135) or 2 (AW139) from the cab; -1/-2 zoomed in from just outside the glass; 0 = off"));
	TAutoConsoleVariable<float> CVarHeliLookMeters(TEXT("atc.HeliLookMeters"), 40.f,
		TEXT("How much is in the picture across with atc.HeliLook -1/-2 (m): 40 the helicopter, a few hundred its searchlight on the ground too"));

	constexpr double HeliGravity = 981.0;
	constexpr double HoverCheckCm = 150.0;     // the hover check just after lifting
	constexpr double TaxiHeightCm = 700.0;     // hover taxi over the strip (over the other helicopter's spot)
	constexpr double ClimbHoverCm = 1500.0;    // straight up from the H before it goes forward (buildings around)
	constexpr double EntryHeightCm = 500.0 * ATCUnits::FeetToCm;
	constexpr double ApproachKt = 60.0;
	constexpr double GlideDeg = 7.0;
	constexpr float SpoolUpSeconds = 45.f;
	constexpr float SpoolDownSeconds = 50.f;
	// The H at Schiphol-Oost (Google satellite: the H in a triangle at the north-east end of the strip) and the strip's heading (deg true)
	constexpr double PadLat = 52.313717;
	constexpr double PadLon = 4.806002;
	constexpr double StripBearing = 37.0;

	struct FKindData
	{
		const TCHAR* Model;
		const TCHAR* Callsign;
		const TCHAR* Task;
		double CruiseKt;
		double MissionHeightCm;
		double MissionKt;
		float RotorRpm;
		int32 Blades;
		double CgCm;
		float Firmness;
	};

	const FKindData& Data(EPoliceHeli Kind)
	{
		static const FKindData Kinds[2] = {
			{ TEXT("EC135_Politie"), TEXT("Police PXD"), TEXT("patrol south-east"), 100.0, 700.0 * ATCUnits::FeetToCm, 65.0, 395.f, 4, 150.0, 1.f },
			{ TEXT("AW139_Politie"), TEXT("Police PXZ"), TEXT("special operations to the east"), 140.0, 1500.0 * ATCUnits::FeetToCm, 140.0, 296.f, 5, 170.0, 0.9f } };
		return Kinds[Kind == EPoliceHeli::AW139 ? 1 : 0];
	}

	double HeliSmooth(double X)
	{
		X = FMath::Clamp(X, 0.0, 1.0);
		return X * X * (3.0 - 2.0 * X);
	}

	/** Ornstein-Uhlenbeck, like the flyby: drifts at random and is always pulled back to 0. */
	float HeliWander(float Value, float Sigma, float Tau, float Dt, FRandomStream& Random)
	{
		const float U1 = FMath::Max(Random.FRand(), 1e-6f);
		const float Gauss = FMath::Sqrt(-2.f * FMath::Loge(U1)) * FMath::Cos(2.f * PI * Random.FRand());
		return Value - Value * Dt / Tau + Sigma * FMath::Sqrt(2.f * Dt / Tau) * Gauss;
	}

	float YawTo(const FVector& From, const FVector& To)
	{
		return float(FMath::RadiansToDegrees(FMath::Atan2(To.Y - From.Y, To.X - From.X)));
	}

	double Flat(const FVector& A, const FVector& B)
	{
		return FVector::Dist2D(A, B);
	}

	/** A point Meters from From on a true bearing (the map: north along -Y). */
	FVector Toward(const FVector& From, double BearingDeg, double Meters)
	{
		return From + FRotator(0.0, BearingDeg - 90.0, 0.0).Vector() * Meters * 100.0;
	}

	void HeliCommand(const TArray<FString>& Args, UWorld* World)
	{
		UHelicopterSubsystem* Helis = World ? World->GetSubsystem<UHelicopterSubsystem>() : nullptr;
		if (!Helis)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Heli: not in a game world"));
			return;
		}
		const FString What = Args.Num() > 0 ? Args[0].ToLower() : TEXT("list");
		if (What == TEXT("ec135") || What == TEXT("aw139"))
		{
			const EPoliceHeli Kind = What == TEXT("aw139") ? EPoliceHeli::AW139 : EPoliceHeli::EC135;
			if (!Helis->GetHelicopter(Kind))
			{
				Helis->SpawnFleet();
			}
			APoliceHelicopter* Heli = Helis->GetHelicopter(Kind);
			if (!Heli || !Heli->StartSortie())
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Heli %s: %s"), *What, Heli ? TEXT("already out") : TEXT("no helicopter (Schiphol and the models from Art/GA/import_ga.py are needed)"));
			}
			return;
		}
		for (EPoliceHeli Kind : { EPoliceHeli::EC135, EPoliceHeli::AW139 })
		{
			if (const APoliceHelicopter* Heli = Helis->GetHelicopter(Kind))
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Heli: %s (%s) %s, %.0f m from the H, %.0f m up, %.0f kt, rotor %.0f %%, held %.0f s"), *Heli->GetCallsign().ToString(),
					Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135"), Heli->GetPhaseName(), FVector::Dist2D(Heli->GetHeliLocation(), Heli->GetPad()) / 100.0,
					(Heli->GetHeliLocation().Z - Heli->GetPad().Z) / 100.0, Heli->GetHeliVelocity().Size() / ATCUnits::KnotsToCms, Heli->GetSpool() * 100.f, Heli->GetHeldSeconds());
			}
			else
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Heli: no %s here"), Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135"));
			}
		}
	}

	FAutoConsoleCommandWithWorldAndArgs HeliCommandObject(TEXT("ATC.Heli"),
		TEXT("ATC.Heli list | ec135 | aw139: where the police helicopters of Schiphol-Oost are, or a sortie now (atc.HeliLook 1..2 follows one)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HeliCommand));
}

APoliceHelicopter::APoliceHelicopter()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

const TCHAR* APoliceHelicopter::GetPhaseName() const
{
	static const TCHAR* Names[] = { TEXT("parked"), TEXT("starting up"), TEXT("waiting for the tower"), TEXT("lifting off"), TEXT("hover taxi to the H"), TEXT("departing"),
		TEXT("on its mission"), TEXT("out of sight"), TEXT("on the way back"), TEXT("held inbound"), TEXT("on approach"), TEXT("hover taxi to its spot"), TEXT("landing"),
		TEXT("shutting down") };
	return Names[uint8(Phase)];
}

bool APoliceHelicopter::IsOnGround() const
{
	return Phase == EPhase::Parked || Phase == EPhase::Startup || Phase == EPhase::HoldOnGround || Phase == EPhase::Shutdown;
}

bool APoliceHelicopter::IsUsingPad() const
{
	return Phase == EPhase::LiftOff || Phase == EPhase::HoverTaxiOut || Phase == EPhase::Departure || Phase == EPhase::Approach || Phase == EPhase::HoverTaxiIn
		|| Phase == EPhase::Landing;
}

bool APoliceHelicopter::IsSearchlightOn() const
{
	return Searchlight && Searchlight->IsVisible();
}

bool APoliceHelicopter::IsNight() const
{
	if (NightOverride.IsSet())
	{
		return NightOverride.GetValue();
	}
	const UTimeOfDaySubsystem* Time = GetWorld() ? GetWorld()->GetSubsystem<UTimeOfDaySubsystem>() : nullptr;
	return Time && Time->GetSunElevation() < -3.f;
}

double APoliceHelicopter::GroundZ(const FVector& At) const
{
	FHitResult Hit;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(PoliceHeliGround), false, this);
	if (GetWorld() && GetWorld()->LineTraceSingleByChannel(Hit, FVector(At.X, At.Y, At.Z + 30000.0), FVector(At.X, At.Y, At.Z - 30000.0), ECC_WorldStatic, Params))
	{
		return Hit.ImpactPoint.Z;
	}
	return TNumericLimits<double>::Lowest();
}

bool APoliceHelicopter::Setup(EPoliceHeli InKind, const FVector& InSpot, float InSpotYaw, const FVector& InPad, const FVector& InMission, const FVector& InEntry, float InMissionSeconds)
{
	Kind = InKind;
	const FKindData& D = Data(Kind);
	const FString Base = FString::Printf(TEXT("/Game/Airports/GA/%s/SM_%s"), D.Model, D.Model);
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s.SM_%s"), *Base, D.Model));
	if (!Mesh)
	{
		UE_LOG(LogATC, Warning, TEXT("Police helicopter: no model %s (import it with Art/GA/import_ga.py)"), *Base);
		return false;
	}
	Callsign = D.Callsign;
	Spot = InSpot;
	SpotYaw = InSpotYaw;
	Pad = InPad;
	Mission = InMission;
	Entry = FVector(InEntry.X, InEntry.Y, InPad.Z + EntryHeightCm);
	MissionSeconds = InMissionSeconds;
	Random.Initialize(int32(GetTypeHash(Callsign.ToString())) ^ FMath::Rand());
	Reaction = Random.FRandRange(0.3f, 0.45f);
	Firmness = D.Firmness * Random.FRandRange(0.9f, 1.1f);

	auto MakeMesh = [this](UStaticMesh* With, const FName Name, USceneComponent* Parent) {
		UStaticMeshComponent* Part = NewObject<UStaticMeshComponent>(this, Name);
		Part->SetStaticMesh(With);
		Part->SetMobility(EComponentMobility::Movable);
		Part->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Part->SetupAttachment(Parent);
		// Seen from the tower however far it is (user: "Remain visible from the control tower when nearby")
		Part->bNeverDistanceCull = true;
		Part->LDMaxDrawDistance = 0.f;
		Part->SetCastShadow(true);
		return Part;
	};
	Body = MakeMesh(Mesh, TEXT("Body"), RootComponent);
	Body->SetUsingAbsoluteLocation(true);
	Body->SetUsingAbsoluteRotation(true);
	Body->RegisterComponent();

	// The moving parts on the sockets of the body: "spin <rpm>" (rotors), "gear <deg>" (wheels up), "light" (searchlight)
	for (const UStaticMeshSocket* Socket : Mesh->Sockets)
	{
		if (!Socket)
		{
			continue;
		}
		const FString Name = Socket->SocketName.ToString();
		if (Socket->Tag == TEXT("light"))
		{
			SearchlightSocket = Socket->RelativeLocation;
			continue;
		}
		const bool bSpin = Socket->Tag.StartsWith(TEXT("spin "));
		const bool bGear = Socket->Tag.StartsWith(TEXT("gear "));
		UStaticMesh* PartMesh = LoadObject<UStaticMesh>(nullptr, *FString::Printf(TEXT("%s_%s.SM_%s_%s"), *Base, *Name, D.Model, *Name));
		if (!(bSpin || bGear) || !PartMesh)
		{
			UE_LOG(LogATC, Warning, TEXT("Police helicopter %s: part %s without a model or a tag (%s)"), D.Model, *Name, *Socket->Tag);
			continue;
		}
		FPart Part;
		Part.Mesh = MakeMesh(PartMesh, *Name, Body);
		Part.Socket = Socket->RelativeLocation;
		// The main rotor turns about the Z of its socket, the tail rotor and the wheels about its X
		const FQuat SocketRotation = Socket->RelativeRotation.Quaternion();
		Part.Axis = Name == TEXT("Rotor") ? SocketRotation.GetAxisZ() : SocketRotation.GetAxisX();
		Part.Value = FCString::Atof(*Socket->Tag.Mid(5));
		Part.bGear = bGear;
		Part.Angle = bSpin ? Random.FRandRange(0.f, 360.f) : 0.0;
		Part.Mesh->SetRelativeLocation(Part.Socket);
		Part.Mesh->RegisterComponent();
		PartMeshes.Add(Part.Mesh);
		Parts.Add(Part);
	}

	// Searchlight (SX-16 type): a narrow, very bright beam, aimed where the crew wants it; at night only
	Searchlight = NewObject<USpotLightComponent>(this, TEXT("Searchlight"));
	Searchlight->SetupAttachment(Body);
	Searchlight->SetRelativeLocation(SearchlightSocket);
	Searchlight->SetUsingAbsoluteRotation(true);
	Searchlight->SetIntensityUnits(ELightUnits::Candelas);
	Searchlight->SetIntensity(4000000.f);
	Searchlight->SetInnerConeAngle(2.5f);
	Searchlight->SetOuterConeAngle(5.f);
	Searchlight->SetAttenuationRadius(90000.f);
	Searchlight->SetLightColor(FLinearColor(1.f, 0.96f, 0.9f));
	Searchlight->SetCastShadows(false);
	Searchlight->SetVisibility(false);
	Searchlight->RegisterComponent();

	// The red anti-collision light on top, flashing while the rotor turns
	Beacon = NewObject<UPointLightComponent>(this, TEXT("Beacon"));
	Beacon->SetupAttachment(Body);
	const FPart* Rotor = Parts.FindByPredicate([](const FPart& Part) { return !Part.bGear && Part.Axis.Z > 0.7; });
	Beacon->SetRelativeLocation(Rotor ? FVector(Rotor->Socket.X - 150.0, Rotor->Socket.Y, Rotor->Socket.Z - 70.0) : FVector(0.0, 0.0, 250.0));
	Beacon->SetIntensityUnits(ELightUnits::Candelas);
	Beacon->SetIntensity(400.f);
	Beacon->SetAttenuationRadius(2500.f);
	Beacon->SetLightColor(FLinearColor(1.f, 0.05f, 0.02f));
	Beacon->SetCastShadows(false);
	Beacon->SetVisibility(false);
	Beacon->RegisterComponent();

	Sound = NewObject<UATCSoundComponent>(this, TEXT("RotorSound"));
	Sound->SetupAttachment(Body);
	Sound->RegisterComponent();

	// On its spot, rotor still
	const double Ground = GroundZ(Spot);
	bGroundKnown = Ground > -1e30;
	if (bGroundKnown)
	{
		Spot.Z = Ground;
		const double PadGround = GroundZ(Pad);
		Pad.Z = PadGround > -1e30 ? PadGround : Ground;
	}
	Location = SeenLocation = Spot;
	Yaw = SpotYaw;
	Phase = EPhase::Parked;
	SetActorLocation(Spot);
	UpdatePose(0.f);
	UpdateSound();
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s (%s) on its spot at Schiphol-Oost, %.0f m from the H, %d moving parts"), *Callsign.ToString(), D.Model,
		Flat(Spot, Pad) / 100.0, Parts.Num());
	return true;
}

bool APoliceHelicopter::StartSortie()
{
	if (Phase != EPhase::Parked)
	{
		return false;
	}
	bCleared = false;
	bHoldSaid = false;
	WaitForLine.Reset();
	HeldSeconds = 0.f;
	TaxiStage = 0;
	OrbitSign = Random.FRand() < 0.5f ? -1.f : 1.f;
	SetPhase(EPhase::Startup);
	return true;
}

void APoliceHelicopter::SetPhase(EPhase New)
{
	Phase = New;
	PhaseStart = Seconds;
	TaxiStage = 0;
	bHoldSaid = false;
	NextTrafficCheck = Seconds;
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: %s (%.0f m from the H, %.0f m up, %.0f kt)"), *Callsign.ToString(), GetPhaseName(), Flat(Location, Pad) / 100.0,
		(Location.Z - Pad.Z) / 100.0, Velocity.Size2D() / ATCUnits::KnotsToCms);
}

FString APoliceHelicopter::Radio(bool bPilot, const FString& Text, float PauseBefore) const
{
	const FString Line = FString::Printf(TEXT("[%s] %s"), bPilot ? *Callsign.ToString() : TEXT("Tower"), *Text);
	if (URadioSubsystem* RadioSystem = GetWorld() ? GetWorld()->GetSubsystem<URadioSubsystem>() : nullptr)
	{
		RadioSystem->Say(bPilot, TArray<FName>(), Line, PauseBefore);
	}
	else
	{
		UE_LOG(LogATC, Display, TEXT("%s"), *Line);
	}
	return Line;
}

bool APoliceHelicopter::HasBeenSaid() const
{
	const URadioSubsystem* RadioSystem = GetWorld() ? GetWorld()->GetSubsystem<URadioSubsystem>() : nullptr;
	return WaitForLine.IsEmpty() || !RadioSystem || !RadioSystem->IsEnabled() || Seconds - WaitSince > 45.0 || RadioSystem->GetRecentLines().Contains(WaitForLine);
}

FString APoliceHelicopter::WindText() const
{
	const UWeatherSubsystem* Weather = GetWorld() ? GetWorld()->GetSubsystem<UWeatherSubsystem>() : nullptr;
	if (!Weather)
	{
		return TEXT("wind calm");
	}
	const FWeatherState Now = Weather->GetCurrentWeather();
	const int32 Direction = FMath::RoundToInt(Now.WindDirectionDeg / 10.f) * 10;
	return Now.WindSpeedKt < 2.f ? FString(TEXT("wind calm")) : FString::Printf(TEXT("wind %03d degrees %d knots"), Direction == 0 ? 360 : Direction, FMath::RoundToInt(Now.WindSpeedKt));
}

bool APoliceHelicopter::TrafficInTheWay(FString& OutWhy) const
{
	UWorld* World = GetWorld();
	const UHelicopterSubsystem* Helis = World ? World->GetSubsystem<UHelicopterSubsystem>() : nullptr;
	if (Helis && Helis->IsPadBusyFor(this))
	{
		OutWhy = TEXT("helicopter traffic at Schiphol-Oost");
		return true;
	}
	if (!World)
	{
		return false;
	}
	// Airliners in the air near the H or the way in (27 final passes 500 m north of it): where they are, and where they
	// will be in the next 40 s
	for (TActorIterator<AATCAircraft> It(World); It; ++It)
	{
		const AATCAircraft* Aircraft = *It;
		const bool bLanding = Aircraft->IsLanding() && !Aircraft->IsOnRunway();
		if (!(bLanding || Aircraft->IsTakingOff() || Aircraft->IsGoingAround()))
		{
			continue;
		}
		const FVector Where = Aircraft->GetActorLocation();
		if (Where.Z - Pad.Z > 1500.0 * ATCUnits::FeetToCm)
		{
			continue;
		}
		const FVector Ahead = Where + Aircraft->GetActorForwardVector().GetSafeNormal2D() * (70.0 * 100.0 * 40.0);
		const double Near = FMath::Min(FMath::PointDistToSegment(FVector(Pad.X, Pad.Y, 0.0), FVector(Where.X, Where.Y, 0.0), FVector(Ahead.X, Ahead.Y, 0.0)),
			FMath::PointDistToSegment(FVector(Location.X, Location.Y, 0.0), FVector(Where.X, Where.Y, 0.0), FVector(Ahead.X, Ahead.Y, 0.0)));
		if (Near < 120000.0)
		{
			const FName Other = Aircraft->Identity ? Aircraft->Identity->Callsign : NAME_None;
			OutWhy = FString::Printf(TEXT("%s traffic %s"), Aircraft->IsGoingAround() ? TEXT("go-around") : bLanding ? TEXT("landing") : TEXT("departing"), *Other.ToString());
			return true;
		}
	}
	return false;
}

FVector APoliceHelicopter::Towards(const FVector& Target, float MaxSpeed, float Decel, bool bStop, float MaxClimb, float MaxSink) const
{
	const FVector To = Target - SeenLocation;
	const double Distance = FVector(To.X, To.Y, 0.0).Size();
	double Speed = MaxSpeed;
	if (bStop)
	{
		Speed = FMath::Min3(double(MaxSpeed), FMath::Sqrt(2.0 * Decel * Distance), 0.6 * Distance);
	}
	const FVector Direction = Distance > 1.0 ? FVector(To.X, To.Y, 0.0) / Distance : FVector::ZeroVector;
	return Direction * Speed + FVector(0.0, 0.0, FMath::Clamp(To.Z * 0.5, -double(MaxSink), double(MaxClimb)));
}

void APoliceHelicopter::Fly(const FVector& DesiredVelocity, float MaxAccelH, float Dt)
{
	// Gusty air: stronger with speed and height, little near the ground
	const float Air = float(0.4 + 0.6 * HeliSmooth((Location.Z - Pad.Z) / 3000.0));
	Gust.X = HeliWander(Gust.X, 30.f * Air, 1.5f, Dt, Random);
	Gust.Y = HeliWander(Gust.Y, 30.f * Air, 1.3f, Dt, Random);
	Gust.Z = HeliWander(Gust.Z, 22.f * Air, 1.1f, Dt, Random);

	// He sees where he is and how fast he goes a moment late, and corrects towards what he wants
	const float Late = FMath::Min(Dt / Reaction, 1.f);
	SeenLocation += (Location - SeenLocation) * Late;
	SeenVelocity += (Velocity - SeenVelocity) * Late;
	// At speed he turns (banks round) instead of braking: the way he wants to go at most 20 degrees off the way he goes
	FVector Desired = DesiredVelocity;
	const FVector2D Going(SeenVelocity.X, SeenVelocity.Y), Wanted(Desired.X, Desired.Y);
	if (Going.Size() > 800.0 && Wanted.Size() > 800.0)
	{
		const double Off = FMath::Atan2(Going.X * Wanted.Y - Going.Y * Wanted.X, Going.X * Wanted.X + Going.Y * Wanted.Y);
		const double MaxOff = FMath::DegreesToRadians(20.0);
		if (FMath::Abs(Off) > MaxOff)
		{
			const double Turn = FMath::Atan2(Going.Y, Going.X) + FMath::Sign(Off) * MaxOff;
			Desired.X = FMath::Cos(Turn) * Wanted.Size();
			Desired.Y = FMath::Sin(Turn) * Wanted.Size();
		}
	}
	FVector Accel = (Desired - SeenVelocity) * (0.9f * Firmness) + Gust;
	const FVector2D Flat2(Accel.X, Accel.Y);
	const FVector2D Limited = Flat2.GetClampedToMaxSize(MaxAccelH);
	Accel = FVector(Limited.X, Limited.Y, FMath::Clamp(Accel.Z, -250.0, 300.0));
	Velocity += Accel * Dt;
	Location += Velocity * Dt;
	SmoothAccel += (Accel - SmoothAccel) * FMath::Min(Dt / 0.3f, 1.f);
	Collective += (float(FMath::Clamp(0.55 + Accel.Z / 600.0 + Velocity.Size2D() / 20000.0, 0.0, 1.0)) - Collective) * FMath::Min(Dt / 0.5f, 1.f);
}

void APoliceHelicopter::TurnTowards(float GoalYaw, float RatePerSecond, float Dt)
{
	const float Error = FMath::FindDeltaAngleDegrees(Yaw, GoalYaw);
	const float Want = FMath::Clamp(Error * 0.9f, -RatePerSecond, RatePerSecond);
	YawRate += (Want - YawRate) * FMath::Min(Dt / 0.6f, 1.f);
	Yaw = FRotator::NormalizeAxis(Yaw + YawRate * Dt);
}

void APoliceHelicopter::Step(float Dt)
{
	Seconds += Dt;
	const FKindData& D = Data(Kind);
	const double InPhase = Seconds - PhaseStart;
	const double Speed = Velocity.Size2D();
	const float Track = Speed > 1.0 ? float(FMath::RadiansToDegrees(FMath::Atan2(Velocity.Y, Velocity.X))) : Yaw;
	// The nose: where the pilot wants it in a hover, along the way it flies when it goes forward
	auto Heading = [&](float HoverYaw) {
		const float W = float(HeliSmooth((Speed - 600.0) / 1200.0));
		TurnTowards(HoverYaw + FMath::FindDeltaAngleDegrees(HoverYaw, Track) * W, 25.f, Dt);
	};
	auto Clear = [&](const TCHAR* Holding) -> bool {
		if (Seconds < NextTrafficCheck)
		{
			return false;
		}
		NextTrafficCheck = Seconds + 2.0;
		FString Why;
		if (TrafficInTheWay(Why))
		{
			if (!bHoldSaid)
			{
				bHoldSaid = true;
				Radio(false, FString::Printf(TEXT("%s, %s, %s."), *Callsign.ToString(), Holding, *Why), 0.4f);
				Radio(true, FString::Printf(TEXT("%s, %s."), Phase == EPhase::Startup || Phase == EPhase::HoldOnGround ? TEXT("Holding") : TEXT("Holding present position"), *Callsign.ToString()));
			}
			return false;
		}
		return true;
	};
	bLightWanted = false;

	switch (Phase)
	{
	case EPhase::Parked:
		Spool = 0.f;
		Location = SeenLocation = Spot;
		Velocity = SeenVelocity = FVector::ZeroVector;
		break;

	case EPhase::Startup:
	case EPhase::HoldOnGround:
		// Engines one after the other, the rotor comes up to speed; then the request to the tower
		Spool = FMath::Min(Spool + Dt / SpoolUpSeconds, 1.f);
		if (Phase == EPhase::Startup && Spool >= 1.f)
		{
			Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, Schiphol-Oost, ready for departure, %s."), *Callsign.ToString(), D.Task));
			SetPhase(EPhase::HoldOnGround);
			NextTrafficCheck = Seconds + 3.0;
		}
		else if (Phase == EPhase::HoldOnGround)
		{
			if (!WaitForLine.IsEmpty())
			{
				// Cleared: it goes once the readback is out (the frequency can be busy)
				if (HasBeenSaid())
				{
					WaitForLine.Reset();
					SetPhase(EPhase::LiftOff);
				}
			}
			else if (InPhase > 3.0 && Clear(TEXT("hold position")))
			{
				Radio(false, FString::Printf(TEXT("%s, %s, cleared for takeoff Schiphol-Oost, %s."), *Callsign.ToString(), *WindText(), D.Task), bHoldSaid ? 0.4f : 1.2f);
				WaitForLine = Radio(true, FString::Printf(TEXT("Cleared for takeoff, %s."), *Callsign.ToString()));
				WaitSince = Seconds;
			}
			else if (InPhase > 3.0)
			{
				HeldSeconds += Dt;
			}
		}
		break;

	case EPhase::LiftOff:
	{
		// Light on the skids, up to a low hover, a few seconds still: the hover check
		const FVector Target = Spot + FVector(0.0, 0.0, HoverCheckCm);
		Fly(Towards(Target, 100.f, 50.f, true, 60.f, 60.f), 80.f, Dt);
		Heading(SpotYaw);
		if (InPhase > 6.0 && FVector::Dist(Location, Target) < 30.0 && Velocity.Size() < 30.0)
		{
			SetPhase(EPhase::HoverTaxiOut);
		}
		break;
	}

	case EPhase::HoverTaxiOut:
	{
		bLightWanted = true;
		LightTarget = Pad;
		const float OutYaw = YawTo(Pad, Mission);
		if (TaxiStage == 0)
		{
			// Up to taxi height over its spot, then forward along the strip to the H, nose first
			const FVector Up = Spot + FVector(0.0, 0.0, TaxiHeightCm);
			Fly(Towards(Up, 100.f, 60.f, true, 80.f, 60.f), 80.f, Dt);
			TurnTowards(YawTo(Spot, Pad), 20.f, Dt);
			TaxiStage = FMath::Abs(Location.Z - Up.Z) < 60.0 ? 1 : 0;
		}
		else if (TaxiStage == 1)
		{
			const FVector Over = Pad + FVector(0.0, 0.0, TaxiHeightCm);
			Fly(Towards(Over, 400.f, 60.f, true, 80.f, 60.f), 90.f, Dt);
			TurnTowards(YawTo(Spot, Pad), 20.f, Dt);
			if (Flat(Location, Pad) < 60.0 && Speed < 40.0)
			{
				TaxiStage = 2;
			}
		}
		else
		{
			// Over the H: a pedal turn to the way out and straight up, clear of the buildings
			const FVector Up = Pad + FVector(0.0, 0.0, ClimbHoverCm);
			Fly(Towards(Up, 100.f, 60.f, true, 150.f, 60.f), 90.f, Dt);
			TurnTowards(OutYaw, 20.f, Dt);
			if (FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, OutYaw)) < 6.f && Location.Z > Up.Z - 100.0)
			{
				SetPhase(EPhase::Departure);
			}
		}
		break;
	}

	case EPhase::Departure:
	case EPhase::Mission:
	{
		// Nose down, faster and faster, climbing out to the mission
		const bool bPatrol = Kind == EPoliceHeli::EC135;
		bLightWanted = bPatrol;
		const double Height = Pad.Z + D.MissionHeightCm;
		FVector Desired;
		if (bPatrol && Flat(Location, Mission) < 150000.0)
		{
			// The patrol: round and round over the area, the searchlight (at night) and the camera on the middle
			const FVector2D Out = FVector2D(SeenLocation.X - Mission.X, SeenLocation.Y - Mission.Y);
			const double R = FMath::Max(Out.Size(), 1.0);
			const FVector2D U = Out / R;
			const FVector2D T = FVector2D(-U.Y, U.X) * OrbitSign;
			const double V = D.MissionKt * ATCUnits::KnotsToCms;
			const FVector2D Want = (T * V + U * FMath::Clamp((80000.0 - R) * 0.25, -V, V)).GetClampedToMaxSize(V * 1.1);
			Desired = FVector(Want.X, Want.Y, FMath::Clamp((Height - SeenLocation.Z) * 0.4, -300.0, 400.0));
			LightTarget = FVector(Mission.X, Mission.Y, Pad.Z);
			if (Phase == EPhase::Mission && TaxiStage == 0 && FMath::Abs(R - 80000.0) < 15000.0)
			{
				TaxiStage = 1;
				PhaseStart = Seconds;
				UE_LOG(LogATC, Display, TEXT("Police helicopter %s: patrolling over the area south-east of the airport"), *Callsign.ToString());
			}
		}
		else
		{
			const FVector Goal(Mission.X, Mission.Y, Height);
			Desired = Towards(Goal, float(D.CruiseKt * ATCUnits::KnotsToCms), 100.f, false, 500.f, 300.f);
			LightTarget = Location + FRotator(0.0, Yaw, 0.0).Vector() * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		}
		// Speed builds up as it climbs away from the H
		const float MaxAccel = Phase == EPhase::Departure ? float(120.0 + 120.0 * HeliSmooth(InPhase / 10.0)) : 250.f;
		Fly(Desired, MaxAccel, Dt);
		Heading(YawTo(Location, Mission));
		if (!bPatrol && Speed > 3000.0)
		{
			Gear = FMath::Min(Gear + Dt / 6.f, 1.f);   // wheels up once it flies
		}
		if (Phase == EPhase::Departure && Flat(Location, Pad) > 50000.0)
		{
			Radio(true, FString::Printf(TEXT("%s, airborne, %s."), *Callsign.ToString(), bPatrol ? TEXT("leaving for the patrol area") : TEXT("leaving the zone to the east")));
			SetPhase(EPhase::Mission);
		}
		else if (Phase == EPhase::Mission && bPatrol && TaxiStage == 1 && InPhase > MissionSeconds)
		{
			Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, patrol complete, inbound Schiphol-Oost for landing."), *Callsign.ToString()));
			Radio(false, FString::Printf(TEXT("%s, report at the entry point, 500 feet."), *Callsign.ToString()));
			SetPhase(EPhase::Return);
		}
		else if (Phase == EPhase::Mission && !bPatrol && Flat(Location, Mission) < 80000.0)
		{
			// Far out to the east: out of sight for a while
			SetActorHiddenInGame(true);
			SetPhase(EPhase::Away);
		}
		break;
	}

	case EPhase::Away:
		Spool = 1.f;
		if (InPhase > MissionSeconds)
		{
			// Back from the operation, from the east at speed
			SetActorHiddenInGame(false);
			Location = SeenLocation = FVector(Mission.X, Mission.Y, Pad.Z + D.MissionHeightCm);
			Velocity = SeenVelocity = (Entry - Location).GetSafeNormal2D() * D.CruiseKt * ATCUnits::KnotsToCms;
			Yaw = YawTo(Location, Entry);
			Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, operation complete, inbound Schiphol-Oost for landing."), *Callsign.ToString()));
			Radio(false, FString::Printf(TEXT("%s, report at the entry point, 500 feet."), *Callsign.ToString()));
			SetPhase(EPhase::Return);
		}
		break;

	case EPhase::Return:
	{
		// Back to the entry point, slowing to the approach speed on the way
		const double Distance = Flat(Location, Entry);
		const double V = FMath::Min(D.CruiseKt * ATCUnits::KnotsToCms, ApproachKt * ATCUnits::KnotsToCms + FMath::Sqrt(2.0 * 60.0 * FMath::Max(Distance - 30000.0, 0.0)));
		Fly(Towards(Entry, float(V), 100.f, false, 300.f, 350.f), 200.f, Dt);
		Heading(YawTo(Location, Entry));
		bLightWanted = Kind == EPoliceHeli::EC135;
		LightTarget = Location + FRotator(0.0, Yaw, 0.0).Vector() * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		if (Distance < 30000.0)
		{
			Radio(true, FString::Printf(TEXT("%s, at the entry point, 500 feet."), *Callsign.ToString()));
			SetPhase(EPhase::HoldInbound);
		}
		break;
	}

	case EPhase::HoldInbound:
	{
		// Waits in a hover at the entry point until the way to the H is free
		Fly(Towards(Entry, float(ApproachKt * ATCUnits::KnotsToCms), 60.f, true, 200.f, 200.f), 150.f, Dt);
		Heading(YawTo(Entry, Pad));
		if (!WaitForLine.IsEmpty())
		{
			if (HasBeenSaid())
			{
				WaitForLine.Reset();
				SetPhase(EPhase::Approach);
			}
		}
		else if (Clear(TEXT("hold at the entry point")))
		{
			Radio(false, FString::Printf(TEXT("%s, %s, cleared to land Schiphol-Oost."), *Callsign.ToString(), *WindText()), bHoldSaid ? 0.4f : 0.8f);
			WaitForLine = Radio(true, FString::Printf(TEXT("Cleared to land, %s."), *Callsign.ToString()));
			WaitSince = Seconds;
		}
		else if (InPhase > 2.0)
		{
			HeldSeconds += Dt;
		}
		break;
	}

	case EPhase::Approach:
	{
		// A steady descent to a hover over the H, slowing all the way in, the searchlight on the H at night
		bLightWanted = true;
		LightTarget = Pad;
		const double Distance = Flat(SeenLocation, Pad);
		const double V = FMath::Min3(ApproachKt * ATCUnits::KnotsToCms, FMath::Sqrt(2.0 * 90.0 * Distance), 0.5 * Distance);
		const double GoalZ = FMath::Min(Pad.Z + TaxiHeightCm + Distance * FMath::Tan(FMath::DegreesToRadians(GlideDeg)), Entry.Z);
		const FVector To = (FVector(Pad.X, Pad.Y, 0.0) - FVector(SeenLocation.X, SeenLocation.Y, 0.0)).GetSafeNormal();
		const FVector Desired = To * V + FVector(0.0, 0.0, FMath::Clamp((GoalZ - SeenLocation.Z) * 0.6, -350.0, 150.0));
		Fly(Desired, 160.f, Dt);
		Heading(YawTo(Entry, Pad));
		if (Distance < 250000.0)
		{
			Gear = FMath::Max(Gear - Dt / 6.f, 0.f);   // wheels down
		}
		if (Flat(Location, Pad) < 150.0 && Velocity.Size() < 80.0)
		{
			SetPhase(EPhase::HoverTaxiIn);
		}
		break;
	}

	case EPhase::HoverTaxiIn:
	{
		bLightWanted = true;
		LightTarget = Spot;
		Gear = FMath::Max(Gear - Dt / 6.f, 0.f);
		const float ToSpot = YawTo(Pad, Spot);
		if (TaxiStage == 0)
		{
			// Over the H: turn to the spot
			Fly(Towards(Pad + FVector(0.0, 0.0, TaxiHeightCm), 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(ToSpot, 20.f, Dt);
			TaxiStage = FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, ToSpot)) < 6.f ? 1 : 0;
		}
		else if (TaxiStage == 1)
		{
			Fly(Towards(Spot + FVector(0.0, 0.0, TaxiHeightCm), 400.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(ToSpot, 20.f, Dt);
			if (Flat(Location, Spot) < 40.0 && Speed < 25.0)
			{
				TaxiStage = 2;
			}
		}
		else
		{
			// A pedal turn: nose the way it stands on the spot. Down only from a steady hover right over it (21-12-2026: it went
			// down as soon as the nose was round, wherever the gusts had pushed it, and once touched down 0.74 m off)
			Fly(Towards(Spot + FVector(0.0, 0.0, TaxiHeightCm), 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(SpotYaw, 20.f, Dt);
			if (FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, SpotYaw)) < 2.f && FMath::Abs(YawRate) < 2.f && Flat(Location, Spot) < 20.0 && Speed < 25.0)
			{
				SetPhase(EPhase::Landing);
			}
		}
		break;
	}

	case EPhase::Landing:
	{
		// Slowly down, slower still the last metre: a soft touchdown on its spot. Pushed off it by a gust, he stops going down
		// (all the way from 20 cm off to 35 cm off) until he is back over it
		const double Up = Location.Z - Spot.Z;
		const FVector Over = Towards(Spot, 60.f, 40.f, true, 0.f, 0.f);
		const double Centred = FMath::Clamp(1.0 - (Flat(Location, Spot) - 20.0) / 15.0, 0.0, 1.0);
		const double Sink = -FMath::Clamp(Up * 0.35, 25.0, 120.0) * Centred;
		Fly(FVector(Over.X, Over.Y, Sink), 60.f, Dt);
		TurnTowards(SpotYaw, 10.f, Dt);
		bLightWanted = true;
		LightTarget = Spot;
		if (Location.Z <= Spot.Z)
		{
			LastTouchdownCms = float(-Velocity.Z);
			LastTouchdownMissCm = float(Flat(Location, Spot));
			Location = FVector(Location.X, Location.Y, Spot.Z);
			Velocity = SeenVelocity = FVector::ZeroVector;
			SmoothAccel = FVector::ZeroVector;
			YawRate = 0.f;
			Radio(true, FString::Printf(TEXT("%s, landed Schiphol-Oost."), *Callsign.ToString()));
			UE_LOG(LogATC, Display, TEXT("Police helicopter %s: down on its spot at %.2f m/s, %.2f m off, nose %.1f deg off; held %.0f s by the tower"), *Callsign.ToString(),
				LastTouchdownCms / 100.f, LastTouchdownMissCm / 100.f, FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, SpotYaw)), HeldSeconds);
			SetPhase(EPhase::Shutdown);
		}
		break;
	}

	case EPhase::Shutdown:
		// Engines off, the rotor runs down slowly; then the next sortie
		Spool = FMath::Max(Spool - Dt / SpoolDownSeconds, 0.f);
		if (Spool <= 0.f)
		{
			Location = Spot;
			SetPhase(EPhase::Parked);
			if (UHelicopterSubsystem* Helis = GetWorld() ? GetWorld()->GetSubsystem<UHelicopterSubsystem>() : nullptr)
			{
				const float Minutes = Kind == EPoliceHeli::AW139 ? CVarHeliSpecialMinutes.GetValueOnGameThread() : CVarHeliPatrolMinutes.GetValueOnGameThread();
				Helis->Schedule(Kind, Minutes * Random.FRandRange(3.f, 5.f));
			}
		}
		break;
	}
	if (!IsOnGround() && Phase != EPhase::Away)
	{
		Spool = 1.f;
	}
}

void APoliceHelicopter::UpdatePose(float Dt)
{
	const bool bFlying = !IsOnGround() && Phase != EPhase::Away;
	const float Air = bFlying ? 1.f : 0.f;
	RollWobble = HeliWander(RollWobble, 0.7f * Air, 0.8f, FMath::Max(Dt, 1e-3f), Random);
	PitchWobble = HeliWander(PitchWobble, 0.45f * Air, 1.0f, FMath::Max(Dt, 1e-3f), Random);
	YawWobble = HeliWander(YawWobble, 0.6f * Air, 1.2f, FMath::Max(Dt, 1e-3f), Random);

	// The rotor carries it and pulls it along: it tilts with the acceleration; nose a little up in a hover, down when fast
	const FVector Forward = FRotator(0.0, Yaw, 0.0).Vector();
	const FVector Right(-Forward.Y, Forward.X, 0.0);
	const FVector Lift = SmoothAccel + FVector(0.0, 0.0, HeliGravity);
	const double Fast = HeliSmooth(Velocity.Size2D() / (110.0 * ATCUnits::KnotsToCms));
	const float PitchGoal = bFlying ? float(-0.75 * FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Lift, Forward), Lift.Z)) + 3.0 - 8.0 * Fast) + PitchWobble : 0.f;
	const float RollGoal = bFlying ? float(FMath::RadiansToDegrees(FMath::Atan2(FVector::DotProduct(Lift, Right), Lift.Z))) + RollWobble : 0.f;
	const float Ease = Dt > 0.f ? FMath::Min(Dt / 0.35f, 1.f) : 1.f;
	Pitch += (PitchGoal - Pitch) * Ease;
	Roll += (RollGoal - Roll) * Ease;

	// Turns about its centre of mass, not about the skids
	const FQuat Attitude = FRotator(Pitch, Yaw + YawWobble, Roll).Quaternion();
	const FVector Cg(0.0, 0.0, Data(Kind).CgCm);
	if (Body)
	{
		Body->SetWorldLocationAndRotation(Location + Cg - Attitude.RotateVector(Cg), Attitude);
	}
	SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);

	// Rotors around, wheels up or down
	for (FPart& Part : Parts)
	{
		if (Part.bGear)
		{
			Part.Angle = Part.Value * HeliSmooth(Gear);
		}
		else
		{
			Part.Angle = FMath::Fmod(Part.Angle + Part.Value / 60.0 * 360.0 * Spool * Dt, 360.0);
		}
		Part.Mesh->SetRelativeRotation(FQuat(Part.Axis, FMath::DegreesToRadians(Part.Angle)));
	}

	// The searchlight where the crew wants it, at night
	const bool bLight = bLightWanted && bFlying && IsNight();
	if (Searchlight)
	{
		Searchlight->SetVisibility(bLight);
		if (bLight)
		{
			const FVector From = Searchlight->GetComponentLocation();
			Searchlight->SetWorldRotation((LightTarget - From).Rotation());
		}
	}
	if (Beacon)
	{
		Beacon->SetVisibility(Spool > 0.05f && FMath::Fmod(Seconds, 1.0) < 0.12);
	}
}

void APoliceHelicopter::UpdateSound()
{
	if (!Sound)
	{
		return;
	}
	const FKindData& D = Data(Kind);
	FATCSoundParams Params;
	if (Spool > 0.01f && Phase != EPhase::Away)
	{
		// The turbines whine, the blades beat: "wop-wop" at the blade passing rate
		Params.NoiseLevel = 0.2f + 0.55f * Spool + 0.25f * Collective * Spool;
		Params.NoiseCutoffHz = 450.f + 900.f * Spool;
		Params.Gusts = 0.1f;
		Params.ToneHz = 1800.f + 3800.f * Spool;
		Params.ToneLevel = 0.05f * Spool;
		Params.PulseHz = D.Blades * D.RotorRpm / 60.f * Spool;
		Params.PulseDepth = 0.6f * Spool;
		Params.GlideSeconds = 0.6f;
	}
	Sound->SetParams(Params);
}

void APoliceHelicopter::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (DeltaSeconds <= 0.f || !Body)
	{
		return;
	}
	// The ground under its spot and the H, once the map there is in
	if (!bGroundKnown && Phase == EPhase::Parked && FMath::Fmod(Seconds, 2.0) < DeltaSeconds)
	{
		const double Ground = GroundZ(Spot);
		if (Ground > -1e30)
		{
			bGroundKnown = true;
			Spot.Z = Ground;
			const double PadGround = GroundZ(Pad);
			Pad.Z = PadGround > -1e30 ? PadGround : Ground;
			Entry.Z = Pad.Z + EntryHeightCm;
			Location = Spot;
		}
	}
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(DeltaSeconds * 60.f), 1, 30);
	for (int32 Step = 0; Step < Steps; ++Step)
	{
		this->Step(DeltaSeconds / Steps);
	}
	UpdatePose(DeltaSeconds);
	UpdateSound();

	if (Phase != EPhase::Parked && Seconds >= NextLog)
	{
		NextLog = Seconds + 10.0;
		UE_LOG(LogATC, Display, TEXT("Police helicopter %s: %s, %.2f km from the H, %.0f m up, %.0f kt, heading %.0f, rotor %.0f %%"), *Callsign.ToString(), GetPhaseName(),
			Flat(Location, Pad) / 100000.0, (Location.Z - Pad.Z) / 100.0, Velocity.Size2D() / ATCUnits::KnotsToCms, FRotator::NormalizeAxis(Yaw + 90.f) < 0.f ? FRotator::NormalizeAxis(Yaw + 90.f) + 360.f : FRotator::NormalizeAxis(Yaw + 90.f),
			Spool * 100.f);
	}

	// For checks and pictures: the desktop view follows it (1: EC135, 2: AW139), from the cab or zoomed in from just outside the glass
	const int32 Look = CVarHeliLook.GetValueOnGameThread();
	static TWeakObjectPtr<ACameraActor> LookCamera;
	const bool bMine = Look != 0 && FMath::Abs(Look) - 1 == int32(Kind);
	APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	if (Look >= 0 && LookCamera.IsValid() && LookCamera->GetWorld() == GetWorld() && (Look == 0 || bMine))
	{
		if (Controller)
		{
			Controller->SetViewTarget(Controller->GetPawn());
		}
		LookCamera->Destroy();
		LookCamera = nullptr;
	}
	if (bMine && Controller && Controller->PlayerCameraManager && !IsHidden())
	{
		const FVector Target = Location + FVector(0.0, 0.0, 150.0);
		if (Look > 0)
		{
			const FRotator View = (Target - Controller->PlayerCameraManager->GetCameraLocation()).Rotation();
			Controller->SetControlRotation(View);
			if (APawn* Pawn = Controller->GetPawn())
			{
				Pawn->SetActorRotation(FRotator(View.Pitch, View.Yaw, 0.f));
			}
		}
		else
		{
			FVector Eye = Controller->PlayerCameraManager->GetCameraLocation();
			if (const UAirportData* Airport = UAirportData::FindForWorld(GetWorld()))
			{
				if (const FTowerPosition* Tower = Airport->FindTower(FGameplayTag::RequestGameplayTag(TEXT("Tower.EHAM.Centrum"), false)))
				{
					Eye = Tower->Transform.GetLocation() + FVector(0.0, 0.0, Tower->EyeHeightM * ATCUnits::MetersToCm);
				}
			}
			if (!LookCamera.IsValid())
			{
				FActorSpawnParameters Params;
				Params.ObjectFlags |= RF_Transient;
				LookCamera = GetWorld()->SpawnActor<ACameraActor>(Eye, FRotator::ZeroRotator, Params);
				LookCamera->GetCameraComponent()->bConstrainAspectRatio = false;
				Controller->SetViewTarget(LookCamera.Get());
			}
			const FVector Out = FVector(Target.X - Eye.X, Target.Y - Eye.Y, 0.0).GetSafeNormal() * 1200.0;
			const FVector From = Eye + Out;
			LookCamera->SetActorLocationAndRotation(From, (Target - From).Rotation());
			// About 40 m across the picture (atc.HeliLookMeters)
			const float HalfCm = FMath::Max(CVarHeliLookMeters.GetValueOnGameThread(), 5.f) * 50.f;
			LookCamera->GetCameraComponent()->SetFieldOfView(FMath::Clamp(2.f * FMath::RadiansToDegrees(FMath::Atan(HalfCm / FVector::Dist(Target, From))), 1.f, 70.f));
		}
	}
}

bool UHelicopterSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UHelicopterSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	const UAirportData* Airport = UAirportData::FindForWorld(&InWorld);
	if (!Airport || Airport->ICAO != FName(TEXT("EHAM")) || !SpawnFleet())
	{
		return;
	}
	Schedule(EPoliceHeli::EC135, CVarHeliPatrolMinutes.GetValueOnGameThread());
	Schedule(EPoliceHeli::AW139, CVarHeliSpecialMinutes.GetValueOnGameThread());
}

bool UHelicopterSubsystem::SpawnFleet()
{
	UWorld* World = GetWorld();
	const UAirportData* Airport = World ? UAirportData::FindForWorld(World) : nullptr;
	if (!Airport || Airport->ICAO != FName(TEXT("EHAM")))
	{
		return false;
	}
	// The H at the north-east end of the helicopter strip of Schiphol-Oost (parallel to 04/22), the spots behind it on
	// the strip, noses to the H. The patrol area south-east of the airport, away from the 27 and 36R approaches; the
	// special operations far out to the east. The way back over the entry point east-south-east of the H.
	const FVector Pad = Airport->GeoToMap(PadLat, PadLon);
	const float SpotYaw = float(StripBearing - 90.0);
	const FVector Patrol = Airport->GeoToMap(52.300, 4.835);
	const FVector Entry = Toward(Pad, 120.0, 1200.0);
	bool bAny = false;
	for (EPoliceHeli Kind : { EPoliceHeli::EC135, EPoliceHeli::AW139 })
	{
		TWeakObjectPtr<APoliceHelicopter>& Slot = Helicopters[int32(Kind)];
		if (Slot.IsValid())
		{
			bAny = true;
			continue;
		}
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		const FVector Spot = Toward(Pad, StripBearing + 180.0, Kind == EPoliceHeli::EC135 ? 35.0 : 62.0);
		APoliceHelicopter* Heli = World->SpawnActor<APoliceHelicopter>(Spot, FRotator::ZeroRotator, Params);
		const FVector Mission = Kind == EPoliceHeli::EC135 ? Patrol : Toward(Pad, 110.0, 14000.0);
		FRandomStream Pick(FMath::Rand());
		const float Seconds = Kind == EPoliceHeli::EC135 ? Pick.FRandRange(240.f, 420.f) : Pick.FRandRange(360.f, 600.f);
		if (Heli && !Heli->Setup(Kind, Spot, SpotYaw, Pad, Mission, Entry, Seconds))
		{
			Heli->Destroy();
			Heli = nullptr;
		}
		Slot = Heli;
		bAny |= Heli != nullptr;
	}
	return bAny;
}

APoliceHelicopter* UHelicopterSubsystem::GetHelicopter(EPoliceHeli Kind) const
{
	return Helicopters[int32(Kind)].Get();
}

bool UHelicopterSubsystem::IsPadBusyFor(const APoliceHelicopter* Asking) const
{
	for (const TWeakObjectPtr<APoliceHelicopter>& Heli : Helicopters)
	{
		if (Heli.IsValid() && Heli.Get() != Asking && Heli->IsUsingPad())
		{
			return true;
		}
	}
	return false;
}

void UHelicopterSubsystem::Schedule(EPoliceHeli Kind, float Minutes)
{
	UWorld* World = GetWorld();
	if (!World || Minutes <= 0.f)
	{
		return;
	}
	const int32 Index = int32(Kind);
	World->GetTimerManager().SetTimer(Timers[Index], FTimerDelegate::CreateWeakLambda(this, [this, Kind]() {
		if (APoliceHelicopter* Heli = GetHelicopter(Kind))
		{
			Heli->StartSortie();
		}
	}), Minutes * 60.f, false);
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: next sortie in %.1f minutes"), Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135"), Minutes);
}
