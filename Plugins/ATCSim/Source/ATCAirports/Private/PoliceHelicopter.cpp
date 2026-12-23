#include "PoliceHelicopter.h"
#include "AircraftIdentityComponent.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCSoundComponent.h"
#include "ATCUnits.h"
#include "GroundObstacles.h"
#include "RadioSubsystem.h"
#include "TaxiGraphData.h"
#include "TimeOfDaySubsystem.h"
#include "TrafficDirector.h"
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
		TEXT("Minutes after the start of a session on Schiphol that the police EC135 goes on its first patrol; afterwards every 5 to 10 minutes (0 = only with ATC.Heli patrol)"));
	TAutoConsoleVariable<float> CVarHeliSpecialMinutes(TEXT("atc.HeliSpecialMinutes"), 30.f,
		TEXT("Minutes (about, 2/3 to 4/3 of it) after the start of a session on Schiphol that the police AW139 flies a DSI support flight; afterwards every 20 to 40 minutes; one session in five not at all (0 = only with ATC.Heli dsi)"));
	TAutoConsoleVariable<float> CVarHeliRunwayDepartures(TEXT("atc.HeliRunwayDepartures"), 1.f,
		TEXT("Share of the police helicopter departures from Oostbaan 04/22 (the rest straight from the H at Schiphol-Oost); the arrivals always come in over Oostbaan"));
	TAutoConsoleVariable<int32> CVarHeliLook(TEXT("atc.HeliLook"), 0,
		TEXT("The desktop view follows police helicopter 1 (EC135) or 2 (AW139) from the cab; -1/-2 zoomed in from just outside the glass; 0 = off"));
	TAutoConsoleVariable<float> CVarHeliLookMeters(TEXT("atc.HeliLookMeters"), 40.f,
		TEXT("How much is in the picture across with atc.HeliLook -1/-2 (m): 40 the helicopter, a few hundred its searchlight on the ground too"));

	constexpr double HeliGravity = 981.0;
	constexpr double HoverCheckCm = 150.0;     // the hover check just after lifting
	constexpr double TaxiHeightCm = 700.0;     // hover taxi over the strip (over the other helicopter's spot)
	constexpr double ClimbHoverCm = 1500.0;    // straight up from the H before it goes forward (buildings around)
	constexpr double RunwayHoverCm = 500.0;    // the hover over the runway
	constexpr double RunwayEntryM = 1600.0;    // the entry point on the runway's extended centreline
	constexpr double EntryHeightCm = 500.0 * ATCUnits::FeetToCm;
	constexpr double ApproachKt = 60.0;
	constexpr double GlideDeg = 7.0;
	constexpr double EngineAt = 3.0;           // startup: lights on at 0 s, turbines from 3 s, rotor from 9 s, at speed 38 s later
	constexpr double RotorAt = 9.0;
	constexpr double RotorUpSeconds = 38.0;
	constexpr float SpoolDownSeconds = 50.f;
	// The H at Schiphol-Oost (Google satellite: the H in a triangle at the north-east end of the strip) and the strip's heading (deg true)
	constexpr double PadLat = 52.313717;
	constexpr double PadLon = 4.806002;
	constexpr double StripBearing = 37.0;
	// Their spots: the concrete apron in front of the police hangar (the grey hangar with the green door) just east of the H,
	// along its white line (user 22-12-2026: "the helis must be parked here"). The AW139 on the open part, the EC135 by the door.
	constexpr double SpotLat[2] = { 52.313985, 52.314277 };   // EC135, AW139
	constexpr double SpotLon[2] = { 4.806984, 4.806653 };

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
		/** How far the skids / wheels go in under its weight (cm). */
		float RestSquashCm;
		/** Rotor radius (cm). */
		double RotorCm;
	};

	const FKindData& Data(EPoliceHeli Kind)
	{
		static const FKindData Kinds[2] = {
			{ TEXT("EC135_Politie"), TEXT("Police PXD"), TEXT("police patrol"), 100.0, 700.0 * ATCUnits::FeetToCm, 65.0, 395.f, 4, 150.0, 1.f, 1.5f, 510.0 },
			{ TEXT("AW139_Politie"), TEXT("Police PXZ"), TEXT("DSI support flight"), 140.0, 1500.0 * ATCUnits::FeetToCm, 140.0, 296.f, 5, 170.0, 0.9f, 6.f, 690.0 } };
		return Kinds[Kind == EPoliceHeli::AW139 ? 1 : 0];
	}

	/** Places round Schiphol for the patrols (user 21-12-2026: "Schiphol-Oost, airport perimeter, Polderbaan surroundings,
	 * Kaagbaan surroundings, cargo areas, nearby roads and highways, Hoofddorp, Badhoevedorp, Amstelveen"). */
	struct FHeliArea
	{
		const TCHAR* Name;
		double Lat;
		double Lon;
		/** A town: a circle or a hover fits; a road: along it. */
		bool bTown;
	};

	const FHeliArea HeliAreas[] = {
		{ TEXT("the perimeter north of the airport"), 52.3270, 4.7600, false },
		{ TEXT("the Polderbaan surroundings"), 52.3480, 4.6950, false },
		{ TEXT("the Kaagbaan surroundings"), 52.2870, 4.7600, false },
		{ TEXT("the cargo area"), 52.2970, 4.7700, true },
		{ TEXT("the A4 motorway"), 52.2920, 4.7950, false },
		{ TEXT("the A9 at Badhoevedorp junction"), 52.3330, 4.7900, false },
		{ TEXT("Hoofddorp"), 52.3030, 4.6900, true },
		{ TEXT("Badhoevedorp"), 52.3390, 4.7780, true },
		{ TEXT("Amstelveen"), 52.3020, 4.8580, true } };

	/** Far out, beyond the visible map: bearing (deg true) and distance (km) from the H. */
	struct FHeliAway
	{
		const TCHAR* Name;
		double Bearing;
		double Km;
	};

	const FHeliAway PatrolAways[] = { { TEXT("towards Haarlem"), 300.0, 15.0 }, { TEXT("towards Amsterdam-Zuidoost"), 80.0, 15.0 }, { TEXT("towards Leiden"), 230.0, 16.0 } };
	const FHeliAway DsiAways[] = { { TEXT("Amsterdam"), 60.0, 16.0 }, { TEXT("towards The Hague"), 225.0, 20.0 }, { TEXT("towards Utrecht"), 120.0, 20.0 },
		{ TEXT("IJmuiden"), 315.0, 18.0 } };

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

	/** True bearing of a map direction. */
	double BearingOf(const FVector& Direction)
	{
		const double Deg = FMath::RadiansToDegrees(FMath::Atan2(Direction.X, -Direction.Y));
		return Deg < 0.0 ? Deg + 360.0 : Deg;
	}

	/** Distance between two segments on the map (cm, flat). */
	double SegmentGap(const FVector& A1, const FVector& A2, const FVector& B1, const FVector& B2)
	{
		const FVector2D P(A1), R = FVector2D(A2) - FVector2D(A1), Q(B1), S = FVector2D(B2) - FVector2D(B1);
		const double Cross = R ^ S;
		if (FMath::Abs(Cross) > 1e-6)
		{
			const double T = ((Q - P) ^ S) / Cross, U = ((Q - P) ^ R) / Cross;
			if (T >= 0.0 && T <= 1.0 && U >= 0.0 && U <= 1.0)
			{
				return 0.0;
			}
		}
		auto Flat3 = [](const FVector& V) { return FVector(V.X, V.Y, 0.0); };
		return FMath::Min(FMath::Min(FMath::PointDistToSegment(Flat3(A1), Flat3(B1), Flat3(B2)), FMath::PointDistToSegment(Flat3(A2), Flat3(B1), Flat3(B2))),
			FMath::Min(FMath::PointDistToSegment(Flat3(B1), Flat3(A1), Flat3(A2)), FMath::PointDistToSegment(Flat3(B2), Flat3(A1), Flat3(A2))));
	}

	ATrafficDirector* FindTrafficDirector(UWorld* World)
	{
		for (TActorIterator<ATrafficDirector> It(World); World && It; ++It)
		{
			return *It;
		}
		return nullptr;
	}

	/**
	 * Room for an observation circle round Centre (user 21-12-2026: "Do not allow helicopters to circle directly over active
	 * runways", "avoid active aircraft approach paths"): the distance from it to the nearest runway (1 km past its ends) and to
	 * the approach (15 km) and climb-out (10 km) of the runways in use. Big when there is no taxi graph (tests).
	 */
	double CircleRoom(UWorld* World, const FVector& Centre)
	{
		const UTaxiGraphData* Graph = World ? UTaxiGraphData::ForWorld(World) : nullptr;
		if (!Graph)
		{
			return 1e9;
		}
		double Room = 1e9;
		const FVector C(Centre.X, Centre.Y, 0.0);
		for (const FTaxiGraphRunway& Runway : Graph->Runways)
		{
			const FVector Along = FVector(Runway.B - Runway.A).GetSafeNormal2D();
			Room = FMath::Min(Room, FMath::PointDistToSegment(C, FVector(Runway.A.X, Runway.A.Y, 0.0) - Along * 100000.0, FVector(Runway.B.X, Runway.B.Y, 0.0) + Along * 100000.0));
		}
		TArray<FString> Arrivals, Departures;
		if (const ATrafficDirector* Director = FindTrafficDirector(World))
		{
			Arrivals.Add(Director->GetArrivalRunway());
			Arrivals.Add(Director->GetSecondArrivalRunway());
			if (const FRunwayCombination* Combination = Director->GetRunwayCombination())
			{
				for (const TPair<FString, FString>& Pair : Combination->Departures)
				{
					Departures.AddUnique(Pair.Value);
				}
			}
		}
		if (Departures.Num() == 0)
		{
			Departures = { TEXT("24"), TEXT("36L") };
		}
		auto Corridor = [&](const FString& End, bool bArrival) {
			const FTaxiGraphRunway* Runway = End.IsEmpty() ? nullptr : ATrafficDirector::FindGraphRunway(Graph, End);
			if (!Runway)
			{
				return;
			}
			const bool bAtA = Runway->EndA.ToString() == End;
			const FVector From = bAtA ? Runway->A : Runway->B, To = bAtA ? Runway->B : Runway->A;
			const FVector Dir = (To - From).GetSafeNormal2D();
			const FVector Start = bArrival ? From : To;
			const FVector Out = bArrival ? Start - Dir * 1500000.0 : Start + Dir * 1000000.0;
			Room = FMath::Min(Room, FMath::PointDistToSegment(C, FVector(Start.X, Start.Y, 0.0), FVector(Out.X, Out.Y, 0.0)));
		};
		for (const FString& End : Arrivals)
		{
			Corridor(End, true);
		}
		for (const FString& End : Departures)
		{
			Corridor(End, false);
		}
		return Room;
	}

	void HeliCommand(const TArray<FString>& Args, UWorld* World)
	{
		UHelicopterSubsystem* Helis = World ? World->GetSubsystem<UHelicopterSubsystem>() : nullptr;
		if (!Helis)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Heli: not in a game world"));
			return;
		}
		FString What = Args.Num() > 0 ? Args[0].ToLower() : TEXT("list");
		FString Which = Args.Num() > 1 ? Args[1].ToLower() : FString();
		// Short forms: "ec135" / "patrol" = a patrol now, "aw139" / "dsi" = a DSI flight now
		if (What == TEXT("ec135") || What == TEXT("patrol"))
		{
			What = TEXT("start-sortie");
			Which = TEXT("ec135");
		}
		else if (What == TEXT("aw139") || What == TEXT("dsi"))
		{
			What = TEXT("start-sortie");
			Which = TEXT("aw139");
		}
		if (What == TEXT("stop"))
		{
			Helis->StopPatrols();
			return;
		}
		if (What == TEXT("start"))
		{
			Helis->ResumePatrols();
			return;
		}
		if (What == TEXT("list") || What == TEXT("info"))
		{
			for (EPoliceHeli Kind : { EPoliceHeli::EC135, EPoliceHeli::AW139 })
			{
				const APoliceHelicopter* Heli = Helis->GetHelicopter(Kind);
				UE_LOG(LogATC, Display, TEXT("ATC.Heli: %s"), Heli ? *Heli->Describe() : (Kind == EPoliceHeli::AW139 ? TEXT("no AW139 here") : TEXT("no EC135 here")));
			}
			UE_LOG(LogATC, Display, TEXT("ATC.Heli: patrols by the schedule %s"), Helis->ArePatrolsOn() ? TEXT("on") : TEXT("stopped (ATC.Heli start)"));
			return;
		}
		const EPoliceHeli Kind = Which == TEXT("aw139") ? EPoliceHeli::AW139 : EPoliceHeli::EC135;
		if (!Helis->GetHelicopter(Kind))
		{
			Helis->SpawnFleet();
		}
		APoliceHelicopter* Heli = Helis->GetHelicopter(Kind);
		if (!Heli)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Heli %s: no helicopter (Schiphol and the models from Art/GA/import_ga.py are needed)"), *What);
			return;
		}
		bool bDone = false;
		if (What == TEXT("start-sortie"))
		{
			bDone = Heli->StartSortie(FMath::FRand() < CVarHeliRunwayDepartures.GetValueOnGameThread());
		}
		else if (What == TEXT("runway") || What == TEXT("pad"))
		{
			bDone = Heli->StartSortie(What == TEXT("runway"));
		}
		else if (What == TEXT("circle"))
		{
			bDone = Heli->StartCircle();
		}
		else if (What == TEXT("return"))
		{
			bDone = Heli->ReturnToBase();
		}
		else if (What == TEXT("land"))
		{
			// A landing to watch: home now when it is out, else a short flight round and in over Oostbaan
			bDone = Heli->ReturnToBase();
			if (!bDone && Heli->GetPhase() == APoliceHelicopter::EPhase::Parked)
			{
				FHeliLeg Leg;
				Leg.Name = TEXT("a short circuit east of Schiphol-Oost");
				Leg.Point = Toward(Heli->GetPad(), 100.0, 2500.0);
				Leg.HeightCm = 600.0 * ATCUnits::FeetToCm;
				Heli->SetLegs({ Leg });
				bDone = Heli->StartSortie(true);
			}
		}
		else
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Heli: patrol | dsi | runway <ec135|aw139> | pad <..> | circle <..> | return <..> | land <..> | stop | start | list"));
			return;
		}
		UE_LOG(LogATC, Display, TEXT("ATC.Heli %s %s: %s"), *What, *Heli->GetCallsign().ToString(), bDone ? *Heli->Describe() : TEXT("not now (see ATC.Heli list)"));
	}

	FAutoConsoleCommandWithWorldAndArgs HeliCommandObject(TEXT("ATC.Heli"),
		TEXT("ATC.Heli patrol (EC135) | dsi (AW139) | runway <ec135|aw139> (departure from Oostbaan) | pad <..> (from the H) | circle <..> (observation circle) | return <..> | land <..> | stop | start | list"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&HeliCommand));
}

APoliceHelicopter::APoliceHelicopter()
{
	PrimaryActorTick.bCanEverTick = true;
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

const TCHAR* APoliceHelicopter::GetPhaseName() const
{
	static const TCHAR* Names[] = { TEXT("parked"), TEXT("starting up"), TEXT("waiting for the tower"), TEXT("taxiing to the H"), TEXT("lifting off"), TEXT("hover taxi out"),
		TEXT("lining up over the runway"), TEXT("departing"), TEXT("on its mission"), TEXT("out of sight"), TEXT("on the way back"), TEXT("held inbound"), TEXT("on approach"),
		TEXT("hovering over the runway"), TEXT("hover taxi to its spot"), TEXT("landing"), TEXT("shutting down") };
	return Names[uint8(Phase)];
}

FString APoliceHelicopter::Describe() const
{
	FString Leg;
	if (Phase == EPhase::Mission && Legs.IsValidIndex(LegIndex))
	{
		static const TCHAR* Doing[] = { TEXT("passing"), TEXT("circling over"), TEXT("hovering over"), TEXT("out to") };
		Leg = FString::Printf(TEXT(", %s %s (leg %d of %d)%s"), Doing[uint8(Legs[LegIndex].Action)], *Legs[LegIndex].Name, LegIndex + 1, Legs.Num(), bAirHold ? TEXT(", holding for traffic") : TEXT(""));
	}
	return FString::Printf(TEXT("%s (%s) %s%s, %.1f km from the H, %.0f ft, %.0f kt, rotor %.0f %%, gear %s, held %.0f s by the tower and %.0f s in the air%s"), *Callsign.ToString(),
		Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135"), GetPhaseName(), *Leg, Flat(Location, Pad) / 100000.0, (Location.Z - Pad.Z) / ATCUnits::FeetToCm,
		Velocity.Size2D() / ATCUnits::KnotsToCms, Spool * 100.f, Kind == EPoliceHeli::EC135 ? TEXT("skids") : Gear > 0.5f ? TEXT("up") : TEXT("down"), HeldSeconds, AirHoldSeconds,
		RunwayInUse.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(", runway %s%s"), *RunwayInUse, bRunwayClaimed ? TEXT(" (claimed)") : TEXT("")));
}

bool APoliceHelicopter::IsOnGround() const
{
	return Phase == EPhase::Parked || Phase == EPhase::Startup || Phase == EPhase::HoldOnGround || Phase == EPhase::GroundTaxiOut || Phase == EPhase::Shutdown;
}

bool APoliceHelicopter::IsUsingPad() const
{
	return Phase == EPhase::GroundTaxiOut || Phase == EPhase::LiftOff || Phase == EPhase::HoverTaxiOut || Phase == EPhase::RunwayLineUp || Phase == EPhase::Departure
		|| Phase == EPhase::Approach || Phase == EPhase::RunwayHover || Phase == EPhase::HoverTaxiIn || Phase == EPhase::Landing;
}

bool APoliceHelicopter::IsSearchlightOn() const
{
	return Searchlight && Searchlight->IsVisible();
}

bool APoliceHelicopter::AreNavLightsOn() const
{
	return NavLights.Num() > 0 && NavLights[0] && NavLights[0]->IsVisible();
}

bool APoliceHelicopter::IsLandingLightOn() const
{
	return LandingLight && LandingLight->IsVisible();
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
	Entry = PadEntry = FVector(InEntry.X, InEntry.Y, InPad.Z + EntryHeightCm);
	MissionSeconds = InMissionSeconds;
	Random.Initialize(int32(GetTypeHash(Callsign.ToString())) ^ FMath::Rand());
	// Each pilot a little different: how late he sees it, how firmly he corrects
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
		// The main rotor turns about the Z of its socket, the tail rotor and the wheels about its X; the tail rotor is geared
		// to the main rotor (it starts and stops with it)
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

	// The red anti-collision light on top, flashing from the start of the startup until the rotor has stopped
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

	// Navigation lights (red left, green right on the stabiliser ends, white on the tail) and the landing light under the nose,
	// placed by the size of the body
	const FBox Box = Mesh->GetBoundingBox();
	const FVector Size = Box.GetSize();
	auto MakeLight = [this](const TCHAR* Name, const FVector& At, const FLinearColor& Colour) {
		UPointLightComponent* Light = NewObject<UPointLightComponent>(this, Name);
		Light->SetupAttachment(Body);
		Light->SetRelativeLocation(At);
		Light->SetIntensityUnits(ELightUnits::Candelas);
		Light->SetIntensity(40.f);
		Light->SetAttenuationRadius(500.f);
		Light->SetLightColor(Colour);
		Light->SetCastShadows(false);
		Light->SetVisibility(false);
		Light->RegisterComponent();
		NavLights.Add(Light);
	};
	const double StabiliserX = Box.Min.X + 0.22 * Size.X, StabiliserZ = Box.Min.Z + 0.4 * Size.Z;
	MakeLight(TEXT("NavRed"), FVector(StabiliserX, Box.Min.Y * 0.95, StabiliserZ), FLinearColor(1.f, 0.02f, 0.02f));
	MakeLight(TEXT("NavGreen"), FVector(StabiliserX, Box.Max.Y * 0.95, StabiliserZ), FLinearColor(0.02f, 1.f, 0.1f));
	MakeLight(TEXT("NavWhite"), FVector(Box.Min.X + 20.0, 0.0, Box.Min.Z + 0.55 * Size.Z), FLinearColor(1.f, 1.f, 0.95f));
	LandingLight = NewObject<USpotLightComponent>(this, TEXT("LandingLight"));
	LandingLight->SetupAttachment(Body);
	LandingLight->SetRelativeLocation(FVector(Box.Max.X - 0.15 * Size.X, 0.0, Box.Min.Z + 0.25 * Size.Z));
	LandingLight->SetRelativeRotation(FRotator(-14.0, 0.0, 0.0));
	LandingLight->SetIntensityUnits(ELightUnits::Candelas);
	LandingLight->SetIntensity(40000.f);
	LandingLight->SetInnerConeAngle(6.f);
	LandingLight->SetOuterConeAngle(12.f);
	LandingLight->SetAttenuationRadius(30000.f);
	LandingLight->SetLightColor(FLinearColor(1.f, 0.97f, 0.92f));
	LandingLight->SetCastShadows(false);
	LandingLight->SetVisibility(false);
	LandingLight->RegisterComponent();

	Sound = NewObject<UATCSoundComponent>(this, TEXT("RotorSound"));
	Sound->SetupAttachment(Body);
	Sound->RegisterComponent();

	// On its spot, engines off, rotor still, settled on its skids / wheels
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
	Squash = D.RestSquashCm;
	Phase = EPhase::Parked;
	SetActorLocation(Spot);
	UpdatePose(0.f);
	UpdateSound();
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s (%s) on its spot at Schiphol-Oost, %.0f m from the H, %d moving parts"), *Callsign.ToString(), D.Model,
		Flat(Spot, Pad) / 100.0, Parts.Num());
	// Aircraft taxiing past see it (Phase 2 B10): its rotor disc, 4.5 m high
	if (UGroundObstacleSubsystem* Obstacles = GetWorld() ? GetWorld()->GetSubsystem<UGroundObstacleSubsystem>() : nullptr)
	{
		Obstacles->Register(this, EGroundObstacleKind::Helicopter, float(D.RotorCm), float(D.RotorCm), 450.f);
	}
	return true;
}

void APoliceHelicopter::SetRunway(const FVector& A, const FVector& B, const FString& EndA, const FString& EndB, float HalfWidthCm)
{
	RunwayA = A;
	RunwayB = B;
	RunwayEndA = EndA;
	RunwayEndB = EndB;
	RunwayHalfWidthCm = HalfWidthCm;
	// The point on the centreline nearest the H (at least 150 m from the ends): there it hovers
	const FVector Along = FVector(B - A).GetSafeNormal2D();
	const double Length = Flat(A, B);
	const double At = FMath::Clamp(FVector::DotProduct(FVector(Pad.X - A.X, Pad.Y - A.Y, 0.0), Along), FMath::Min(15000.0, Length * 0.5), FMath::Max(Length - 15000.0, Length * 0.5));
	RunwayPoint = A + Along * At;
	RunwayPoint.Z = FMath::Lerp(A.Z, B.Z, Length > 1.0 ? At / Length : 0.0);
	const double Ground = GroundZ(RunwayPoint);
	if (Ground > -1e30)
	{
		RunwayPoint.Z = Ground;
	}
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: runway %s/%s, hover point %.0f m from the H"), *Callsign.ToString(), *EndA, *EndB, Flat(RunwayPoint, Pad) / 100.0);
}

void APoliceHelicopter::ChooseRunway()
{
	if (!HasRunway())
	{
		RunwayInUse.Reset();
		Entry = PadEntry;
		return;
	}
	// Into the wind; in calm air the A end (04)
	const FVector AlongAB = FVector(RunwayB - RunwayA).GetSafeNormal2D();
	bool bUseA = true;
	if (const UWeatherSubsystem* Weather = GetWorld() ? GetWorld()->GetSubsystem<UWeatherSubsystem>() : nullptr)
	{
		const FWeatherState Now = Weather->GetCurrentWeather();
		if (Now.WindSpeedKt >= 3.f)
		{
			bUseA = FMath::Cos(FMath::DegreesToRadians(Now.WindDirectionDeg - BearingOf(AlongAB))) >= 0.0;
		}
	}
	RunwayInUse = bUseA ? RunwayEndA : RunwayEndB;
	RunwayDir = bUseA ? AlongAB : -AlongAB;
	// The entry point on the extended centreline, 500 ft: the approach along the runway to the hover point
	Entry = RunwayPoint - RunwayDir * RunwayEntryM * 100.0;
	Entry.Z = Pad.Z + EntryHeightCm;
	TransitCm = TransitHeight();
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: runway %s, entry point %.1f km out, hover taxi between the runway and the H at %.0f m"), *Callsign.ToString(), *RunwayInUse,
		Flat(Entry, RunwayPoint) / 100000.0, TransitCm / 100.0);
}

double APoliceHelicopter::TransitHeight() const
{
	// Between the runway and the H at the hover taxi height, or higher when something stands in the way (hangars, parked
	// aircraft): never through it (user 21-12-2026, "Never allow helicopters to fly through buildings")
	UWorld* World = GetWorld();
	const double Radius = Data(Kind).RotorCm + 150.0;
	if (!World || !HasRunway())
	{
		return TaxiHeightCm;
	}
	FCollisionQueryParams Params(SCENE_QUERY_STAT(PoliceHeliTransit), false, this);
	for (double Up = FMath::Max(TaxiHeightCm, Radius + 250.0); Up <= 6000.0; Up += 500.0)
	{
		const FVector From(RunwayPoint.X, RunwayPoint.Y, RunwayPoint.Z + Up), To(Pad.X, Pad.Y, Pad.Z + Up);
		if (!World->SweepTestByChannel(From, To, FQuat::Identity, ECC_WorldStatic, FCollisionShape::MakeSphere(float(Radius)), Params))
		{
			return Up;
		}
	}
	return 6000.0;
}

void APoliceHelicopter::PlanLegs()
{
	LegIndex = 0;
	bLegWorking = false;
	bAirHold = false;
	if (bLegsGiven)
	{
		bLegsGiven = false;
		return;
	}
	Legs.Reset();
	const FKindData& D = Data(Kind);
	const UAirportData* Airport = GetWorld() ? UAirportData::FindForWorld(GetWorld()) : nullptr;
	if (!Airport)
	{
		// No map round it (tests): the mission point only
		FHeliLeg Leg;
		Leg.Name = TEXT("the mission area");
		Leg.Point = Mission;
		Leg.HeightCm = D.MissionHeightCm;
		Leg.Seconds = MissionSeconds;
		if (Kind == EPoliceHeli::EC135)
		{
			Leg.Action = FHeliLeg::EAction::Circle;
			Leg.RadiusCm = 80000.0;
			Leg.Turns = FMath::Max(0.3f, float(MissionSeconds * D.MissionKt * ATCUnits::KnotsToCms / (2.0 * PI * Leg.RadiusCm)));
		}
		else
		{
			Leg.Action = FHeliLeg::EAction::Away;
		}
		Legs.Add(Leg);
		return;
	}
	auto Area = [&](const FHeliArea& Each, double HeightFt) {
		FHeliLeg Leg;
		Leg.Name = Each.Name;
		Leg.Point = Airport->GeoToMap(Each.Lat, Each.Lon);
		Leg.HeightCm = HeightFt * ATCUnits::FeetToCm;
		const float Pick = Random.FRand();
		if (Each.bTown ? Pick < 0.55f : Pick < 0.35f)
		{
			Leg.Action = FHeliLeg::EAction::Circle;
			Leg.RadiusCm = Random.FRandRange(45000.f, 90000.f);
			Leg.Turns = Random.FRandRange(1.f, 2.f);
		}
		else if (Pick < (Each.bTown ? 0.8f : 0.5f))
		{
			Leg.Action = FHeliLeg::EAction::Hover;
			Leg.Seconds = Random.FRandRange(20.f, 45.f);
		}
		return Leg;
	};
	auto AwayLeg = [&](const FHeliAway& Each, float Seconds, double HeightFt) {
		FHeliLeg Leg;
		Leg.Name = Each.Name;
		Leg.Point = Toward(Pad, Each.Bearing, Each.Km * 1000.0);
		Leg.Action = FHeliLeg::EAction::Away;
		Leg.Seconds = Seconds;
		Leg.HeightCm = HeightFt * ATCUnits::FeetToCm;
		return Leg;
	};
	if (Kind == EPoliceHeli::EC135)
	{
		// The patrol: 3 or 4 of the areas, round the airport one way or the other, starting with the one nearest the H;
		// now and then out beyond the map for a while in between
		TArray<int32> Picks;
		for (int32 Index = 0; Index < (int32)UE_ARRAY_COUNT(HeliAreas); ++Index)
		{
			Picks.Add(Index);
		}
		for (int32 Index = Picks.Num() - 1; Index > 0; --Index)
		{
			Picks.Swap(Index, Random.RandRange(0, Index));
		}
		Picks.SetNum(Random.RandRange(3, 4));
		const FVector Ref = Airport->GeoToMap(Airport->Latitude, Airport->Longitude);
		const double PadBearing = BearingOf(Pad - Ref);
		const double Way = Random.FRand() < 0.5f ? 1.0 : -1.0;
		auto Round = [&](int32 Index) {
			const double Bearing = BearingOf(Airport->GeoToMap(HeliAreas[Index].Lat, HeliAreas[Index].Lon) - Ref);
			return FMath::Fmod(Way * (Bearing - PadBearing) + 720.0, 360.0);
		};
		Picks.Sort([&](int32 X, int32 Y) { return Round(X) < Round(Y); });
		for (const int32 Index : Picks)
		{
			Legs.Add(Area(HeliAreas[Index], Random.FRandRange(600.f, 900.f)));
		}
		if (Random.FRand() < 0.3f)
		{
			Legs.Insert(AwayLeg(PatrolAways[Random.RandRange(0, (int32)UE_ARRAY_COUNT(PatrolAways) - 1)], Random.FRandRange(120.f, 240.f), 900.0), Random.RandRange(1, Legs.Num()));
		}
	}
	else
	{
		// A DSI support flight: sometimes a wide observation circle first, then far out to the operation, out of sight for a while
		if (Random.FRand() < 0.4f)
		{
			static const int32 Towns[] = { 3, 6, 7, 8 };
			FHeliLeg Leg = Area(HeliAreas[Towns[Random.RandRange(0, (int32)UE_ARRAY_COUNT(Towns) - 1)]], 1200.0);
			Leg.Action = FHeliLeg::EAction::Circle;
			Leg.RadiusCm = Random.FRandRange(120000.f, 180000.f);
			Leg.Turns = 1.f;
			Legs.Add(Leg);
		}
		Legs.Add(AwayLeg(DsiAways[Random.RandRange(0, (int32)UE_ARRAY_COUNT(DsiAways) - 1)], MissionSeconds * Random.FRandRange(0.8f, 1.2f), 1500.0));
	}
	FString Plan;
	for (const FHeliLeg& Leg : Legs)
	{
		static const TCHAR* Doing[] = { TEXT("pass"), TEXT("circle"), TEXT("hover"), TEXT("away") };
		Plan += FString::Printf(TEXT("%s%s %s"), Plan.IsEmpty() ? TEXT("") : TEXT(", "), Doing[uint8(Leg.Action)], *Leg.Name);
	}
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: %s plan: %s"), *Callsign.ToString(), D.Task, *Plan);
}

void APoliceHelicopter::NextLeg()
{
	++LegIndex;
	bLegWorking = false;
	LegSwept = 0.0;
	bAirHold = false;
	if (Random.FRand() < 0.35f)
	{
		OrbitSign = -OrbitSign;
	}
	if (!Legs.IsValidIndex(LegIndex))
	{
		ChooseRunway();
		Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, %s complete, inbound Schiphol-Oost for landing."), *Callsign.ToString(), Kind == EPoliceHeli::AW139 ? TEXT("operation") : TEXT("patrol")));
		Radio(false, RunwayInUse.IsEmpty() ? FString::Printf(TEXT("%s, report at the entry point, 500 feet."), *Callsign.ToString())
			: FString::Printf(TEXT("%s, report final runway %s, 500 feet."), *Callsign.ToString(), *RunwayInUse));
		SetPhase(EPhase::Return);
		return;
	}
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: on to %s (leg %d of %d)"), *Callsign.ToString(), *Legs[LegIndex].Name, LegIndex + 1, Legs.Num());
}

bool APoliceHelicopter::StartSortie(bool bViaRunway)
{
	if (Phase != EPhase::Parked)
	{
		return false;
	}
	bCleared = false;
	bHoldSaid = false;
	bTakeoffCleared = false;
	WaitForLine.Reset();
	HeldSeconds = 0.f;
	AirHoldSeconds = 0.f;
	TaxiStage = 0;
	OrbitSign = Random.FRand() < 0.5f ? -1.f : 1.f;
	PlanLegs();
	ChooseRunway();
	bViaRunwayOut = bViaRunway && HasRunway();
	SetPhase(EPhase::Startup);
	return true;
}

bool APoliceHelicopter::ReturnToBase()
{
	switch (Phase)
	{
	case EPhase::Startup:
	case EPhase::HoldOnGround:
		// Still on its spot: the flight is off, engines down again
		Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, cancelling, shutting down at Schiphol-Oost."), *Callsign.ToString()));
		ReleaseRunway();
		SetPhase(EPhase::Shutdown);
		return true;
	case EPhase::GroundTaxiOut:
	case EPhase::LiftOff:
	case EPhase::HoverTaxiOut:
	case EPhase::RunwayLineUp:
	case EPhase::Departure:
		// Off it goes, then straight home: no legs left
		Legs.Reset();
		LegIndex = 0;
		return true;
	case EPhase::Mission:
		Legs.SetNum(FMath::Min(LegIndex + 1, Legs.Num()));
		LegIndex = Legs.Num() - 1;
		NextLeg();
		return true;
	case EPhase::Away:
		// Comes back from out there now
		if (Legs.IsValidIndex(LegIndex))
		{
			Legs.SetNum(LegIndex + 1);
			Legs[LegIndex].Seconds = 0.f;
		}
		return true;
	default:
		return false;
	}
}

bool APoliceHelicopter::StartCircle()
{
	FHeliLeg Leg;
	Leg.Action = FHeliLeg::EAction::Circle;
	Leg.RadiusCm = 60000.0;
	Leg.Turns = 1.f;
	if (Phase == EPhase::Parked)
	{
		// A short flight for one: over the patrol area south-east of the airport
		Leg.Name = TEXT("the area south-east of the airport");
		Leg.Point = Mission;
		Leg.HeightCm = Data(Kind).MissionHeightCm;
		SetLegs({ Leg });
		return StartSortie(FMath::FRand() < CVarHeliRunwayDepartures.GetValueOnGameThread());
	}
	if (Phase != EPhase::Mission && Phase != EPhase::Return && Phase != EPhase::Departure)
	{
		return false;
	}
	// Where it is now, a little ahead (the operator: "Start Helicopter Observation Circle")
	Leg.Name = TEXT("the operator's observation point");
	Leg.Point = Location + FRotator(0.0, Yaw, 0.0).Vector() * 60000.0;
	Leg.HeightCm = FMath::Max(Location.Z - Pad.Z, 500.0 * ATCUnits::FeetToCm);
	if (Phase == EPhase::Mission)
	{
		Legs.Insert(Leg, FMath::Clamp(LegIndex, 0, Legs.Num()));
	}
	else
	{
		Legs.Add(Leg);
		LegIndex = Legs.Num() - 1;
		if (Phase == EPhase::Return)
		{
			SetPhase(EPhase::Mission);
		}
	}
	bLegWorking = false;
	LegSwept = 0.0;
	return true;
}

void APoliceHelicopter::SetPhase(EPhase New)
{
	Phase = New;
	PhaseStart = Seconds;
	TaxiStage = 0;
	bHoldSaid = false;
	NextTrafficCheck = Seconds;
	// Parked it needs little attention (user 21-12-2026: "Reduce AI update frequency", "Keep VR frame rates stable")
	SetActorTickInterval(New == EPhase::Parked ? 0.25f : 0.f);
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
	// Airliners in the air near the H, the runway point or the way in (27 final passes 500 m north of the H): where they are,
	// and where they will be in the next 40 s
	TArray<FVector, TInlineAllocator<3>> Places = { Pad, Location };
	if (HasRunway())
	{
		Places.Add(RunwayPoint);
	}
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
		double Near = 1e12;
		for (const FVector& Place : Places)
		{
			Near = FMath::Min(Near, FMath::PointDistToSegment(FVector(Place.X, Place.Y, 0.0), FVector(Where.X, Where.Y, 0.0), FVector(Ahead.X, Ahead.Y, 0.0)));
		}
		if (Near < 120000.0)
		{
			const FName Other = Aircraft->Identity ? Aircraft->Identity->Callsign : NAME_None;
			OutWhy = FString::Printf(TEXT("%s traffic %s"), Aircraft->IsGoingAround() ? TEXT("go-around") : bLanding ? TEXT("landing") : TEXT("departing"), *Other.ToString());
			return true;
		}
	}
	return false;
}

bool APoliceHelicopter::RunwayBusy(FString& OutWhy) const
{
	ATrafficDirector* Director = RunwayInUse.IsEmpty() ? nullptr : FindTrafficDirector(GetWorld());
	if (!Director)
	{
		return false;
	}
	const FString Why = Director->RunwayBusyForHelicopter(Callsign, RunwayInUse, 8000.f);
	if (Why.IsEmpty())
	{
		return false;
	}
	OutWhy = FString::Printf(TEXT("runway %s occupied, %s"), *RunwayInUse, *Why);
	return true;
}

void APoliceHelicopter::ClaimRunway()
{
	if (ATrafficDirector* Director = RunwayInUse.IsEmpty() ? nullptr : FindTrafficDirector(GetWorld()))
	{
		Director->ClaimRunwayForHelicopter(Callsign, RunwayInUse);
	}
	bRunwayClaimed = !RunwayInUse.IsEmpty();
}

void APoliceHelicopter::ReleaseRunway()
{
	if (!bRunwayClaimed)
	{
		return;
	}
	if (ATrafficDirector* Director = FindTrafficDirector(GetWorld()))
	{
		Director->ReleaseRunwayForHelicopter(Callsign);
	}
	bRunwayClaimed = false;
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: off runway %s, released"), *Callsign.ToString(), *RunwayInUse);
}

bool APoliceHelicopter::AirspaceConflict(FString& OutWhy) const
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return false;
	}
	// Its way for the next 30 s (at least 1 km ahead)
	const FVector Here(Location.X, Location.Y, 0.0);
	const FVector Ahead = Velocity.Size2D() > 3000.0 ? Here + FVector(Velocity.X, Velocity.Y, 0.0) * 30.0 : Here + FRotator(0.0, Yaw, 0.0).Vector() * 100000.0;
	// The DSI flight goes first: the patrol keeps away from it
	if (Kind == EPoliceHeli::EC135)
	{
		const UHelicopterSubsystem* Helis = World->GetSubsystem<UHelicopterSubsystem>();
		const APoliceHelicopter* Other = Helis ? Helis->GetHelicopter(EPoliceHeli::AW139) : nullptr;
		if (Other && !Other->IsOnGround() && !Other->IsHidden() && Flat(Other->GetHeliLocation(), Location) < 100000.0 && FMath::Abs(Other->GetHeliLocation().Z - Location.Z) < 15000.0)
		{
			OutWhy = FString::Printf(TEXT("helicopter %s close by"), *Other->GetCallsign().ToString());
			return true;
		}
	}
	// Airliners low on an approach, a departure or a go-around whose next minute crosses its way, within 1000 ft of its height
	for (TActorIterator<AATCAircraft> It(World); It; ++It)
	{
		const AATCAircraft* Aircraft = *It;
		const bool bLanding = Aircraft->IsLanding() && !Aircraft->IsOnRunway();
		if (!(bLanding || Aircraft->IsTakingOff() || Aircraft->IsGoingAround()))
		{
			continue;
		}
		const FVector Where = Aircraft->GetActorLocation();
		if (Where.Z - Pad.Z > 3000.0 * ATCUnits::FeetToCm || FMath::Abs(Where.Z - Location.Z) > 1000.0 * ATCUnits::FeetToCm)
		{
			continue;
		}
		const FVector From(Where.X, Where.Y, 0.0);
		const FVector To = From + Aircraft->GetActorForwardVector().GetSafeNormal2D() * (75.0 * 100.0 * 60.0);
		if (SegmentGap(Here, Ahead, From, To) < 150000.0)
		{
			const FName Other = Aircraft->Identity ? Aircraft->Identity->Callsign : NAME_None;
			OutWhy = FString::Printf(TEXT("traffic %s %s"), *Other.ToString(), Aircraft->IsGoingAround() ? TEXT("going around") : bLanding ? TEXT("on approach") : TEXT("departing"));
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

FVector APoliceHelicopter::Orbit(const FVector& Centre, double RadiusCm, double SpeedCms, double HeightZ, float Sign) const
{
	// Round and round: along the circle, pulled in or out to its radius, smooth and banked
	const FVector2D Out = FVector2D(SeenLocation.X - Centre.X, SeenLocation.Y - Centre.Y);
	const double R = FMath::Max(Out.Size(), 1.0);
	const FVector2D U = Out / R;
	const FVector2D T = FVector2D(-U.Y, U.X) * Sign;
	const FVector2D Want = (T * SpeedCms + U * FMath::Clamp((RadiusCm - R) * 0.25, -SpeedCms, SpeedCms)).GetClampedToMaxSize(SpeedCms * 1.1);
	return FVector(Want.X, Want.Y, FMath::Clamp((HeightZ - SeenLocation.Z) * 0.4, -300.0, 400.0));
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
	const bool bRunwayOps = !RunwayInUse.IsEmpty();
	const float RunwayYaw = YawTo(FVector::ZeroVector, RunwayDir);
	// The nose: where the pilot wants it in a hover, along the way it flies when it goes forward
	auto Heading = [&](float HoverYaw) {
		const float W = float(HeliSmooth((Speed - 600.0) / 1200.0));
		TurnTowards(HoverYaw + FMath::FindDeltaAngleDegrees(HoverYaw, Track) * W, 25.f, Dt);
	};
	// The tower: traffic near the H and the way in, and (bRunway) the runway itself
	auto Clear = [&](const TCHAR* Holding, bool bRunway) -> bool {
		if (Seconds < NextTrafficCheck)
		{
			return false;
		}
		NextTrafficCheck = Seconds + 2.0;
		FString Why;
		if (TrafficInTheWay(Why) || (bRunway && RunwayBusy(Why)))
		{
			if (!bHoldSaid)
			{
				bHoldSaid = true;
				Radio(false, FString::Printf(TEXT("%s, %s, %s."), *Callsign.ToString(), Holding, *Why), 0.4f);
				Radio(true, FString::Printf(TEXT("%s, %s."), IsOnGround() ? TEXT("Holding") : TEXT("Holding present position"), *Callsign.ToString()));
			}
			return false;
		}
		return true;
	};
	// Off the runway: the strip (half width) plus its rotor
	auto OffRunway = [&]() {
		const FVector Along = FVector(RunwayB - RunwayA).GetSafeNormal2D();
		const FVector2D From(Location.X - RunwayA.X, Location.Y - RunwayA.Y);
		return FMath::Abs(From ^ FVector2D(Along)) > RunwayHalfWidthCm + D.RotorCm + 1000.0;
	};
	// Out on the patrol: holds (a slow circle where it is) while an airliner comes its way at its height
	auto AirHold = [&]() -> bool {
		if (Seconds >= NextAirCheck)
		{
			NextAirCheck = Seconds + 2.0;
			FString Why;
			if (AirspaceConflict(Why))
			{
				if (!bAirHold)
				{
					bAirHold = true;
					AirHoldPoint = Location;
					AirHoldSince = Seconds;
					if (Seconds - LastAirHoldCall > 120.0)
					{
						LastAirHoldCall = Seconds;
						Radio(false, FString::Printf(TEXT("%s, orbit present position, %s."), *Callsign.ToString(), *Why), 0.4f);
						Radio(true, FString::Printf(TEXT("Orbiting, %s."), *Callsign.ToString()));
					}
					UE_LOG(LogATC, Display, TEXT("Police helicopter %s: holding for %s"), *Callsign.ToString(), *Why);
				}
				AirClearSince = Seconds;
			}
		}
		if (bAirHold && Seconds - AirClearSince > 6.0)
		{
			bAirHold = false;
			UE_LOG(LogATC, Display, TEXT("Police helicopter %s: way clear again after %.0f s"), *Callsign.ToString(), Seconds - AirHoldSince);
		}
		if (bAirHold)
		{
			AirHoldSeconds += Dt;
			Fly(Orbit(AirHoldPoint, 30000.0, 45.0 * ATCUnits::KnotsToCms, AirHoldPoint.Z, OrbitSign), 150.f, Dt);
			Heading(Track);
		}
		return bAirHold;
	};
	bLightWanted = false;

	switch (Phase)
	{
	case EPhase::Parked:
		Spool = Engine = 0.f;
		Location = SeenLocation = Spot;
		Velocity = SeenVelocity = FVector::ZeroVector;
		break;

	case EPhase::Startup:
	case EPhase::HoldOnGround:
		// Lights on first, then the turbines one after the other, then the rotor slowly up to speed and steady; then the
		// request to the tower (user 21-12-2026: "Avoid instant full-speed rotor rotation")
		bLightsOn = true;
		if (Phase == EPhase::Startup)
		{
			if (InPhase > EngineAt)
			{
				Engine = FMath::Min(Engine + Dt / 14.f, 1.f);
			}
			if (InPhase > RotorAt)
			{
				Spool = FMath::Max(Spool, float(HeliSmooth((InPhase - RotorAt) / RotorUpSeconds)));
			}
			if (Spool >= 1.f && Engine >= 1.f)
			{
				Radio(true, FString::Printf(TEXT("Schiphol Tower, %s, Schiphol-Oost, ready for departure, %s."), *Callsign.ToString(), D.Task));
				SetPhase(EPhase::HoldOnGround);
				NextTrafficCheck = Seconds + 3.0;
			}
		}
		else
		{
			Spool = Engine = 1.f;
			if (!WaitForLine.IsEmpty())
			{
				// Cleared: it goes once the readback is out (the frequency can be busy)
				if (HasBeenSaid())
				{
					WaitForLine.Reset();
					SetPhase(Kind == EPoliceHeli::AW139 ? EPhase::GroundTaxiOut : EPhase::LiftOff);
				}
			}
			else if (InPhase > 3.0 && Clear(TEXT("hold position"), false))
			{
				const bool bWheels = Kind == EPoliceHeli::AW139;
				if (bViaRunwayOut)
				{
					Radio(false, FString::Printf(TEXT("%s, %s to the H, hold short of runway %s."), *Callsign.ToString(), bWheels ? TEXT("taxi") : TEXT("hover taxi"), *RunwayInUse),
						bHoldSaid ? 0.4f : 1.2f);
					WaitForLine = Radio(true, FString::Printf(TEXT("%s to the H, holding short runway %s, %s."), bWheels ? TEXT("Taxi") : TEXT("Hover taxi"), *RunwayInUse, *Callsign.ToString()));
				}
				else
				{
					Radio(false, FString::Printf(TEXT("%s, %s, cleared for takeoff Schiphol-Oost, %s."), *Callsign.ToString(), *WindText(), D.Task), bHoldSaid ? 0.4f : 1.2f);
					WaitForLine = Radio(true, FString::Printf(TEXT("Cleared for takeoff, %s."), *Callsign.ToString()));
					bTakeoffCleared = true;
				}
				WaitSince = Seconds;
			}
			else if (InPhase > 3.0)
			{
				HeldSeconds += Dt;
			}
		}
		break;

	case EPhase::GroundTaxiOut:
	{
		// The AW139 on its wheels along the strip to the H, nose first (user 21-12-2026: "The AW139 must not automatically use
		// the same movement behaviour as the EC135"); there it waits on the ground for its takeoff clearance
		Spool = Engine = 1.f;
		const FVector Way = (Pad - Spot).GetSafeNormal2D();
		const double Left = FVector::DotProduct(FVector(Pad.X - Location.X, Pad.Y - Location.Y, 0.0), Way);
		if (TaxiStage == 0)
		{
			const double Want = FMath::Min3(350.0, FMath::Sqrt(2.0 * 40.0 * FMath::Max(Left, 0.0)), 0.5 * FMath::Max(Left, 0.0) + 20.0);
			const double Now = FMath::Min(Velocity.Size2D() + 50.0 * Dt, Want);
			Velocity = Way * Now;
			Location += Velocity * Dt;
			const double Along = FMath::Clamp(1.0 - Left / FMath::Max(Flat(Spot, Pad), 1.0), 0.0, 1.0);
			Location.Z = FMath::Lerp(Spot.Z, Pad.Z, Along);
			SeenLocation = Location;
			SeenVelocity = Velocity;
			TurnTowards(YawTo(Spot, Pad), 10.f, Dt);
			if (Left < 5.0)
			{
				Location = FVector(Pad.X, Pad.Y, Pad.Z);
				Velocity = SeenVelocity = FVector::ZeroVector;
				TaxiStage = 1;
				NextTrafficCheck = Seconds + 2.0;
				if (bViaRunwayOut && !bTakeoffCleared)
				{
					Radio(true, FString::Printf(TEXT("%s, on the H, ready for departure runway %s."), *Callsign.ToString(), *RunwayInUse));
				}
			}
		}
		else if (!bViaRunwayOut || bTakeoffCleared)
		{
			if (HasBeenSaid())
			{
				WaitForLine.Reset();
				SetPhase(EPhase::LiftOff);
			}
		}
		else if (Clear(TEXT("hold on the H"), true))
		{
			Radio(false, FString::Printf(TEXT("%s, runway %s, cleared for takeoff, %s."), *Callsign.ToString(), *RunwayInUse, *WindText()), bHoldSaid ? 0.4f : 1.0f);
			WaitForLine = Radio(true, FString::Printf(TEXT("Cleared for takeoff runway %s, %s."), *RunwayInUse, *Callsign.ToString()));
			WaitSince = Seconds;
			bTakeoffCleared = true;
			ClaimRunway();
		}
		else
		{
			HeldSeconds += Dt;
		}
		break;
	}

	case EPhase::LiftOff:
	{
		// Light on the skids / wheels, up to a low hover, a few seconds still: the hover check
		const FVector From = Kind == EPoliceHeli::AW139 ? Pad : Spot;
		const FVector Target = From + FVector(0.0, 0.0, HoverCheckCm);
		Fly(Towards(Target, 100.f, 50.f, true, 60.f, 60.f), 80.f, Dt);
		Heading(Kind == EPoliceHeli::AW139 ? YawTo(Spot, Pad) : SpotYaw);
		if (InPhase > 6.0 && FVector::Dist(Location, Target) < 30.0 && Velocity.Size() < 30.0)
		{
			SetPhase(EPhase::HoverTaxiOut);
			TaxiStage = Kind == EPoliceHeli::AW139 ? 2 : 0;
		}
		break;
	}

	case EPhase::HoverTaxiOut:
	{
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
				NextTrafficCheck = Seconds + 2.0;
				if (bViaRunwayOut && !bTakeoffCleared)
				{
					Radio(true, FString::Printf(TEXT("%s, at the H, ready for departure runway %s."), *Callsign.ToString(), *RunwayInUse));
				}
			}
		}
		else if (TaxiStage == 2 && bViaRunwayOut)
		{
			// Over the H, holding short of the runway until it is free and the takeoff clearance is out
			const FVector Over = Pad + FVector(0.0, 0.0, TaxiHeightCm);
			Fly(Towards(Over, 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(YawTo(Pad, RunwayPoint), 15.f, Dt);
			if (bTakeoffCleared)
			{
				if (HasBeenSaid())
				{
					WaitForLine.Reset();
					TaxiStage = 3;
				}
			}
			else if (Clear(TEXT("hold at the H"), true))
			{
				Radio(false, FString::Printf(TEXT("%s, runway %s, cleared for takeoff, %s."), *Callsign.ToString(), *RunwayInUse, *WindText()), bHoldSaid ? 0.4f : 1.0f);
				WaitForLine = Radio(true, FString::Printf(TEXT("Cleared for takeoff runway %s, %s."), *RunwayInUse, *Callsign.ToString()));
				WaitSince = Seconds;
				bTakeoffCleared = true;
				ClaimRunway();
			}
			else
			{
				HeldSeconds += Dt;
			}
		}
		else if (TaxiStage == 2)
		{
			// Straight from the H: a pedal turn to the way out and straight up, clear of the buildings
			const float OutYaw = YawTo(Pad, Legs.Num() > 0 ? Legs[0].Point : PadEntry);
			const FVector Up = Pad + FVector(0.0, 0.0, ClimbHoverCm);
			Fly(Towards(Up, 100.f, 60.f, true, 150.f, 60.f), 90.f, Dt);
			TurnTowards(OutYaw, 20.f, Dt);
			if (FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, OutYaw)) < 6.f && Location.Z > Up.Z - 100.0)
			{
				SetPhase(EPhase::Departure);
			}
		}
		else
		{
			// From the H over to the runway, at a height clear of what stands in between, nose ahead
			const FVector Over = RunwayPoint + FVector(0.0, 0.0, TransitCm);
			Fly(Towards(Over, 500.f, 60.f, true, 100.f, 80.f), 90.f, Dt);
			if (Flat(Location, RunwayPoint) > 1000.0)
			{
				TurnTowards(YawTo(Location, RunwayPoint), 18.f, Dt);
			}
			if (Flat(Location, RunwayPoint) < 150.0 && Speed < 60.0)
			{
				SetPhase(EPhase::RunwayLineUp);
			}
		}
		break;
	}

	case EPhase::RunwayLineUp:
	{
		// Over the runway: down to a low hover, nose along it, steady for a moment; then forward
		Fly(Towards(RunwayPoint + FVector(0.0, 0.0, RunwayHoverCm), 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
		TurnTowards(RunwayYaw, 15.f, Dt);
		if (FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, RunwayYaw)) > 4.f || FMath::Abs(Location.Z - RunwayPoint.Z - RunwayHoverCm) > 80.0 || Speed > 60.0)
		{
			TaxiStage = 0;
			PhaseStart = Seconds;
		}
		else if (InPhase > 3.0)
		{
			SetPhase(EPhase::Departure);
			TaxiStage = 1;   // along the runway first
		}
		break;
	}

	case EPhase::Departure:
	{
		// Nose down, faster and faster, climbing out: from the runway first along it, the climb growing with the speed
		// (translational lift), then to the first leg (user 21-12-2026: "should not suddenly shoot upward", "should not
		// instantly accelerate to cruising speed")
		bLightWanted = Kind == EPoliceHeli::EC135 && TaxiStage != 1;
		const bool bAlongRunway = TaxiStage == 1 && Flat(Location, RunwayPoint) < 80000.0 && Location.Z - RunwayPoint.Z < 9000.0;
		const FVector Goal = Legs.Num() > 0 ? FVector(Legs[0].Point.X, Legs[0].Point.Y, Pad.Z + Legs[0].HeightCm) : Entry;
		FVector Desired;
		if (bAlongRunway)
		{
			const double Climb = FMath::Clamp(60.0 + Speed * 0.07, 60.0, 450.0);
			Desired = RunwayDir * D.CruiseKt * ATCUnits::KnotsToCms + FVector(0.0, 0.0, Climb);
			LightTarget = Location + RunwayDir * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		}
		else
		{
			Desired = Towards(Goal, float(D.CruiseKt * ATCUnits::KnotsToCms), 100.f, false, 500.f, 300.f);
			LightTarget = Location + FRotator(0.0, Yaw, 0.0).Vector() * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		}
		// Speed builds up as it climbs away
		const float MaxAccel = float(120.0 + 120.0 * HeliSmooth(InPhase / 10.0));
		Fly(Desired, MaxAccel, Dt);
		Heading(bAlongRunway ? RunwayYaw : YawTo(Location, Goal));
		if (Kind == EPoliceHeli::AW139 && Speed > 3000.0)
		{
			Gear = FMath::Min(Gear + Dt / 6.f, 1.f);   // wheels up once it flies
		}
		if (bRunwayClaimed && (OffRunway() || Location.Z - RunwayPoint.Z > 6000.0))
		{
			ReleaseRunway();
		}
		const bool bAway = TaxiStage == 1 ? Flat(Location, RunwayPoint) > 120000.0 : Flat(Location, Pad) > 50000.0;
		if (bAway)
		{
			ReleaseRunway();
			if (Legs.Num() == 0)
			{
				LegIndex = -1;
				NextLeg();
			}
			else
			{
				Radio(true, FString::Printf(TEXT("%s, airborne, %s."), *Callsign.ToString(), Kind == EPoliceHeli::EC135 ? TEXT("leaving for the patrol") : TEXT("leaving the zone")));
				SetPhase(EPhase::Mission);
				bLegWorking = false;
			}
		}
		break;
	}

	case EPhase::Mission:
	{
		if (!Legs.IsValidIndex(LegIndex))
		{
			LegIndex = Legs.Num() - 1;
			NextLeg();
			break;
		}
		if (AirHold())
		{
			if (Seconds - AirHoldSince > 90.0 && Legs[LegIndex].Action != FHeliLeg::EAction::Away)
			{
				// Held a long time here: on to another place (user: "Change direction")
				NextLeg();
			}
			break;
		}
		FHeliLeg& Leg = Legs[LegIndex];
		bLightWanted = Kind == EPoliceHeli::EC135;
		RadiusWander = HeliWander(RadiusWander, 1.f, 25.f, Dt, Random);
		// Height: gradually to the leg's, a few metres up and down on the way
		const double Height = Pad.Z + Leg.HeightCm + 800.0 * RadiusWander;
		const FVector Goal(Leg.Point.X, Leg.Point.Y, Height);
		const double Cruise = D.CruiseKt * ATCUnits::KnotsToCms;
		const double Slow = D.MissionKt * ATCUnits::KnotsToCms;
		const double ToGo = Flat(Location, Goal);
		LightTarget = Location + FRotator(0.0, Yaw, 0.0).Vector() * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		switch (Leg.Action)
		{
		case FHeliLeg::EAction::Pass:
			Fly(Towards(Goal, float(Cruise), 100.f, false, 300.f, 300.f), 200.f, Dt);
			Heading(YawTo(Location, Goal));
			if (ToGo < 50000.0)
			{
				NextLeg();
			}
			break;

		case FHeliLeg::EAction::Circle:
			if (!bLegWorking)
			{
				// There, slowing to the observation speed on the way in
				const double V = FMath::Min(Cruise, Slow + FMath::Sqrt(2.0 * 60.0 * FMath::Max(ToGo - Leg.RadiusCm - 20000.0, 0.0)));
				Fly(Towards(Goal, float(V), 100.f, false, 300.f, 300.f), 200.f, Dt);
				Heading(YawTo(Location, Goal));
				if (ToGo < Leg.RadiusCm + 15000.0)
				{
					// Not over a runway or an approach in use: a smaller circle, or just over it
					const double Room = CircleRoom(GetWorld(), Leg.Point);
					if (Room < Leg.RadiusCm + 60000.0)
					{
						Leg.RadiusCm = Room - 60000.0;
						if (Leg.RadiusCm < 30000.0)
						{
							UE_LOG(LogATC, Display, TEXT("Police helicopter %s: no room for a circle over %s (runway or approach %.1f km away), over it only"), *Callsign.ToString(),
								*Leg.Name, Room / 100000.0);
							Leg.Action = FHeliLeg::EAction::Pass;
							break;
						}
					}
					bLegWorking = true;
					LegSwept = 0.0;
					LastOrbitAngle = YawTo(Leg.Point, Location);
					UE_LOG(LogATC, Display, TEXT("Police helicopter %s: circling over %s, %.0f m round, %.1f times"), *Callsign.ToString(), *Leg.Name, Leg.RadiusCm / 100.0, Leg.Turns);
				}
			}
			else
			{
				// Observation circles, the radius a little different all the time, the searchlight and the camera on the middle
				const double Radius = Leg.RadiusCm * (1.0 + 0.12 * FMath::Clamp(RadiusWander, -1.5f, 1.5f));
				Fly(Orbit(Goal, Radius, Slow, Height, OrbitSign), 200.f, Dt);
				Heading(YawTo(Location, Goal));
				LightTarget = FVector(Leg.Point.X, Leg.Point.Y, Pad.Z);
				const float Angle = YawTo(Leg.Point, Location);
				LegSwept += FMath::Abs(FMath::FindDeltaAngleDegrees(LastOrbitAngle, Angle));
				LastOrbitAngle = Angle;
				if (LegSwept >= Leg.Turns * 360.0)
				{
					NextLeg();
				}
			}
			break;

		case FHeliLeg::EAction::Hover:
			if (!bLegWorking)
			{
				Fly(Towards(Goal, float(Cruise), 80.f, true, 300.f, 300.f), 200.f, Dt);
				Heading(YawTo(Location, Goal));
				if (ToGo < 3000.0 && Speed < 400.0)
				{
					bLegWorking = true;
					LegStart = Seconds;
					UE_LOG(LogATC, Display, TEXT("Police helicopter %s: hovering over %s for %.0f s"), *Callsign.ToString(), *Leg.Name, Leg.Seconds);
				}
			}
			else
			{
				// A steady hover, the nose (and the camera) slowly looking round
				Fly(Towards(Goal, 200.f, 50.f, true, 100.f, 100.f), 120.f, Dt);
				TurnTowards(Track + 35.f * FMath::Sin(float(Seconds - LegStart) * 0.12f), 6.f, Dt);
				LightTarget = FVector(Leg.Point.X, Leg.Point.Y, Pad.Z) + FRotator(0.0, Yaw, 0.0).Vector() * 15000.0;
				if (Seconds - LegStart > Leg.Seconds)
				{
					NextLeg();
				}
			}
			break;

		case FHeliLeg::EAction::Away:
			Fly(Towards(Goal, float(Cruise), 100.f, false, 500.f, 300.f), 250.f, Dt);
			Heading(YawTo(Location, Goal));
			if (Kind == EPoliceHeli::AW139 && Speed > 3000.0)
			{
				Gear = FMath::Min(Gear + Dt / 6.f, 1.f);
			}
			if (ToGo < 80000.0)
			{
				// Far out: out of sight for a while
				SetActorHiddenInGame(true);
				SetPhase(EPhase::Away);
				UE_LOG(LogATC, Display, TEXT("Police helicopter %s: out of sight %s for %.0f s"), *Callsign.ToString(), *Leg.Name, Leg.Seconds);
			}
			break;
		}
		if (Kind == EPoliceHeli::AW139 && Speed > 3000.0)
		{
			Gear = FMath::Min(Gear + Dt / 6.f, 1.f);
		}
		break;
	}

	case EPhase::Away:
	{
		Spool = Engine = 1.f;
		const float Out = Legs.IsValidIndex(LegIndex) ? Legs[LegIndex].Seconds : MissionSeconds;
		if (InPhase > Out)
		{
			// Back from out there, at speed, towards the next leg or home
			const bool bMore = Legs.IsValidIndex(LegIndex + 1);
			if (!bMore)
			{
				ChooseRunway();
			}
			const FVector Far = Legs.IsValidIndex(LegIndex) ? Legs[LegIndex].Point : Mission;
			const FVector Next = bMore ? Legs[LegIndex + 1].Point : Entry;
			SetActorHiddenInGame(false);
			Location = SeenLocation = FVector(Far.X, Far.Y, Pad.Z + (Legs.IsValidIndex(LegIndex) ? Legs[LegIndex].HeightCm : D.MissionHeightCm));
			Velocity = SeenVelocity = (Next - Location).GetSafeNormal2D() * D.CruiseKt * ATCUnits::KnotsToCms;
			Yaw = YawTo(Location, Next);
			if (bMore)
			{
				SetPhase(EPhase::Mission);
				NextLeg();
			}
			else
			{
				LegIndex = Legs.Num() - 1;
				NextLeg();
			}
		}
		break;
	}

	case EPhase::Return:
	{
		// Back to the entry point, slowing to the approach speed on the way
		if (AirHold())
		{
			break;
		}
		const double Distance = Flat(Location, Entry);
		const double V = FMath::Min(D.CruiseKt * ATCUnits::KnotsToCms, ApproachKt * ATCUnits::KnotsToCms + FMath::Sqrt(2.0 * 60.0 * FMath::Max(Distance - 30000.0, 0.0)));
		Fly(Towards(Entry, float(V), 100.f, false, 300.f, 350.f), 200.f, Dt);
		Heading(YawTo(Location, Entry));
		bLightWanted = Kind == EPoliceHeli::EC135;
		LightTarget = Location + FRotator(0.0, Yaw, 0.0).Vector() * 30000.0 - FVector(0.0, 0.0, Location.Z - Pad.Z);
		if (Distance < 30000.0)
		{
			Radio(true, bRunwayOps ? FString::Printf(TEXT("%s, final runway %s, 500 feet."), *Callsign.ToString(), *RunwayInUse)
				: FString::Printf(TEXT("%s, at the entry point, 500 feet."), *Callsign.ToString()));
			SetPhase(EPhase::HoldInbound);
		}
		break;
	}

	case EPhase::HoldInbound:
	{
		// Waits in a hover at the entry point until the way in (and the runway) is free
		const FVector Target = bRunwayOps ? RunwayPoint : Pad;
		Fly(Towards(Entry, float(ApproachKt * ATCUnits::KnotsToCms), 60.f, true, 200.f, 200.f), 150.f, Dt);
		Heading(YawTo(Entry, Target));
		if (!WaitForLine.IsEmpty())
		{
			if (HasBeenSaid())
			{
				WaitForLine.Reset();
				SetPhase(EPhase::Approach);
			}
		}
		else if (Clear(bRunwayOps ? TEXT("hold at the entry point") : TEXT("hold at the entry point"), bRunwayOps))
		{
			if (bRunwayOps)
			{
				ClaimRunway();
				Radio(false, FString::Printf(TEXT("%s, runway %s, cleared to land, %s."), *Callsign.ToString(), *RunwayInUse, *WindText()), bHoldSaid ? 0.4f : 0.8f);
				WaitForLine = Radio(true, FString::Printf(TEXT("Cleared to land runway %s, %s."), *RunwayInUse, *Callsign.ToString()));
			}
			else
			{
				Radio(false, FString::Printf(TEXT("%s, %s, cleared to land Schiphol-Oost."), *Callsign.ToString(), *WindText()), bHoldSaid ? 0.4f : 0.8f);
				WaitForLine = Radio(true, FString::Printf(TEXT("Cleared to land, %s."), *Callsign.ToString()));
			}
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
		// A steady descent to a hover over the runway (or the H), slowing all the way in, gear down, the light on where it goes
		const FVector Target = bRunwayOps ? RunwayPoint : Pad;
		const double HoverCm = bRunwayOps ? RunwayHoverCm : TaxiHeightCm;
		const double Distance = Flat(SeenLocation, Target);
		const double V = FMath::Min3(ApproachKt * ATCUnits::KnotsToCms, FMath::Sqrt(2.0 * 90.0 * Distance), 0.5 * Distance);
		const double GoalZ = FMath::Min(Target.Z + HoverCm + Distance * FMath::Tan(FMath::DegreesToRadians(GlideDeg)), Entry.Z);
		const FVector To = (FVector(Target.X, Target.Y, 0.0) - FVector(SeenLocation.X, SeenLocation.Y, 0.0)).GetSafeNormal();
		const FVector Desired = To * V + FVector(0.0, 0.0, FMath::Clamp((GoalZ - SeenLocation.Z) * 0.6, -350.0, 150.0));
		Fly(Desired, 160.f, Dt);
		Heading(bRunwayOps ? RunwayYaw : YawTo(Entry, Pad));
		if (Distance < 250000.0)
		{
			Gear = FMath::Max(Gear - Dt / 6.f, 0.f);   // wheels down
		}
		if (Flat(Location, Target) < 150.0 && Velocity.Size() < 80.0)
		{
			SetPhase(bRunwayOps ? EPhase::RunwayHover : EPhase::HoverTaxiIn);
			TaxiStage = bRunwayOps ? 0 : 1;
		}
		break;
	}

	case EPhase::RunwayHover:
	{
		// Steady over the runway, then the tower: off the runway and over to Schiphol-Oost
		Gear = FMath::Max(Gear - Dt / 6.f, 0.f);
		Fly(Towards(RunwayPoint + FVector(0.0, 0.0, RunwayHoverCm), 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
		TurnTowards(RunwayYaw, 10.f, Dt);
		if (!WaitForLine.IsEmpty())
		{
			if (HasBeenSaid())
			{
				WaitForLine.Reset();
				SetPhase(EPhase::HoverTaxiIn);
				TaxiStage = 0;
			}
		}
		else if (InPhase > 4.0 && Speed < 60.0)
		{
			Radio(false, FString::Printf(TEXT("%s, leave the runway, hover taxi to the H at Schiphol-Oost."), *Callsign.ToString()), 0.6f);
			WaitForLine = Radio(true, FString::Printf(TEXT("Leaving the runway, hover taxi to the H, %s."), *Callsign.ToString()));
			WaitSince = Seconds;
		}
		break;
	}

	case EPhase::HoverTaxiIn:
	{
		Gear = FMath::Max(Gear - Dt / 6.f, 0.f);
		const float ToSpot = YawTo(Pad, Spot);
		if (TaxiStage == 0)
		{
			// From the runway to the H, clear of what stands in between; the runway is free again once it is off it
			Fly(Towards(Pad + FVector(0.0, 0.0, TransitCm), 500.f, 60.f, true, 100.f, 80.f), 90.f, Dt);
			if (Flat(Location, Pad) > 1000.0)
			{
				TurnTowards(YawTo(Location, Pad), 18.f, Dt);
			}
			if (bRunwayClaimed && OffRunway())
			{
				ReleaseRunway();
				Radio(true, FString::Printf(TEXT("%s, runway %s vacated."), *Callsign.ToString(), *RunwayInUse));
			}
			if (Flat(Location, Pad) < 150.0 && Speed < 60.0)
			{
				ReleaseRunway();
				TaxiStage = 1;
			}
		}
		else if (TaxiStage == 1)
		{
			// Over the H: turn to the spot (and down to the strip's hover taxi height)
			Fly(Towards(Pad + FVector(0.0, 0.0, TaxiHeightCm), 100.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(ToSpot, 20.f, Dt);
			TaxiStage = FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, ToSpot)) < 6.f && FMath::Abs(Location.Z - Pad.Z - TaxiHeightCm) < 100.0 ? 2 : 1;
		}
		else if (TaxiStage == 2)
		{
			Fly(Towards(Spot + FVector(0.0, 0.0, TaxiHeightCm), 400.f, 60.f, true, 80.f, 80.f), 90.f, Dt);
			TurnTowards(ToSpot, 20.f, Dt);
			if (Flat(Location, Spot) < 40.0 && Speed < 25.0)
			{
				TaxiStage = 3;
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
		Gear = FMath::Max(Gear - Dt / 6.f, 0.f);
		if (Location.Z <= Spot.Z)
		{
			LastTouchdownCms = float(-Velocity.Z);
			LastTouchdownMissCm = float(Flat(Location, Spot));
			LastTouchdownGear = Gear;
			// The skids / wheels take its weight: the oleos go in with the touchdown and settle
			SquashSpeed += LastTouchdownCms * 0.6f;
			Location = FVector(Location.X, Location.Y, Spot.Z);
			Velocity = SeenVelocity = FVector::ZeroVector;
			SmoothAccel = FVector::ZeroVector;
			YawRate = 0.f;
			Radio(true, FString::Printf(TEXT("%s, landed Schiphol-Oost."), *Callsign.ToString()));
			UE_LOG(LogATC, Display, TEXT("Police helicopter %s: down on its spot at %.2f m/s, %.2f m off, nose %.1f deg off; held %.0f s by the tower, %.0f s in the air"),
				*Callsign.ToString(), LastTouchdownCms / 100.f, LastTouchdownMissCm / 100.f, FMath::Abs(FMath::FindDeltaAngleDegrees(Yaw, SpotYaw)), HeldSeconds, AirHoldSeconds);
			SetPhase(EPhase::Shutdown);
		}
		break;
	}

	case EPhase::Shutdown:
		// Engines off, the rotor runs down slowly, lights off when it stands still; then the next sortie
		Engine = FMath::Max(Engine - Dt / 8.f, 0.f);
		Spool = FMath::Max(Spool - Dt / SpoolDownSeconds, 0.f);
		if (Spool <= 0.f)
		{
			bLightsOn = false;
			Location = Spot;
			ReleaseRunway();
			SetPhase(EPhase::Parked);
			if (UHelicopterSubsystem* Helis = GetWorld() ? GetWorld()->GetSubsystem<UHelicopterSubsystem>() : nullptr)
			{
				Helis->ScheduleNext(Kind);
			}
		}
		break;
	}
	if (!IsOnGround() && Phase != EPhase::Away)
	{
		Spool = Engine = 1.f;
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

	// On the ground the skids / wheels carry its weight (less of it with the rotor at speed): pressed in, springing back with
	// a little bounce after a touchdown, out again once it lifts (user 21-12-2026: "Suspension compresses naturally")
	const FKindData& D = Data(Kind);
	const double Floor = FMath::Max(Flat(Location, Spot) < 600.0 ? Spot.Z : -1e30, Flat(Location, Pad) < 600.0 ? Pad.Z : -1e30);
	const bool bTouching = IsOnGround() || Location.Z - Floor < 3.0;
	const float Weight = bTouching ? 1.f - 0.3f * Spool : 0.f;
	for (float Left = Dt; Left > 1e-4f;)
	{
		const float H = FMath::Min(Left, 1.f / 120.f);
		SquashSpeed += ((Weight * D.RestSquashCm - Squash) * 60.f - SquashSpeed * 9.f) * H;
		Squash = FMath::Clamp(Squash + SquashSpeed * H, 0.f, 2.5f * D.RestSquashCm);
		Left -= H;
	}

	// Turns about its centre of mass, not about the skids
	const FQuat Attitude = FRotator(Pitch, Yaw + YawWobble, Roll).Quaternion();
	const FVector Cg(0.0, 0.0, D.CgCm);
	if (Body)
	{
		Body->SetWorldLocationAndRotation(Location + Cg - Attitude.RotateVector(Cg) - FVector(0.0, 0.0, Squash), Attitude);
	}
	SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);

	// Rotors around (the tail rotor geared to the main rotor), wheels up or down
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
	// Anti-collision and navigation lights from the start of the startup until the rotor has stopped; the landing light near
	// the ground: lifting, hover taxi, the runway, the first of the climb and the last of the approach
	if (Beacon)
	{
		Beacon->SetVisibility(bLightsOn && FMath::Fmod(Seconds, 1.0) < 0.12);
	}
	for (UPointLightComponent* Light : NavLights)
	{
		if (Light)
		{
			Light->SetVisibility(bLightsOn);
		}
	}
	if (LandingLight)
	{
		const bool bLow = Location.Z - Pad.Z < 600.0 * ATCUnits::FeetToCm;
		const bool bNear = Phase == EPhase::LiftOff || Phase == EPhase::HoverTaxiOut || Phase == EPhase::RunwayLineUp || Phase == EPhase::RunwayHover || Phase == EPhase::HoverTaxiIn
			|| Phase == EPhase::Landing || ((Phase == EPhase::Departure || Phase == EPhase::Approach || Phase == EPhase::HoldInbound) && bLow);
		LandingLight->SetVisibility(bLightsOn && bNear);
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
	if ((Spool > 0.01f || Engine > 0.01f) && Phase != EPhase::Away)
	{
		// The turbines whine (first, before the rotor turns), the blades beat: "wop-wop" at the blade passing rate
		Params.NoiseLevel = 0.1f * Engine + 0.55f * Spool + 0.25f * Collective * Spool;
		Params.NoiseCutoffHz = 450.f + 900.f * FMath::Max(Spool, 0.3f * Engine);
		Params.Gusts = 0.1f;
		Params.ToneHz = 1800.f + 3800.f * Engine;
		Params.ToneLevel = 0.05f * Engine;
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
			Entry.Z = PadEntry.Z = Pad.Z + EntryHeightCm;
			Location = Spot;
			if (HasRunway())
			{
				SetRunway(RunwayA, RunwayB, RunwayEndA, RunwayEndB, RunwayHalfWidthCm);
			}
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
	if (bMine && Phase == EPhase::Parked)
	{
		SetActorTickInterval(0.f);
	}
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
	// The EC135 soon, the AW139 in 20 to 40 minutes, and one session in five not at all (user 21-12-2026: "Sometimes remain
	// parked for an entire session")
	Schedule(EPoliceHeli::EC135, CVarHeliPatrolMinutes.GetValueOnGameThread());
	const float Special = CVarHeliSpecialMinutes.GetValueOnGameThread();
	if (FMath::FRand() < 0.2f)
	{
		UE_LOG(LogATC, Display, TEXT("Police helicopter AW139: no DSI flight by itself this session (ATC.Heli dsi starts one)"));
	}
	else
	{
		Schedule(EPoliceHeli::AW139, Special * FMath::FRandRange(0.67f, 1.33f));
	}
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
	// special operations far out to the east. The way back over the entry point east-south-east of the H (without Oostbaan).
	const FVector Pad = Airport->GeoToMap(PadLat, PadLon);
	const FVector Patrol = Airport->GeoToMap(52.300, 4.835);
	const FVector Entry = Toward(Pad, 120.0, 1200.0);
	// Oostbaan 04/22 from the taxi graph: they take off from it and come in over it
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
	const FTaxiGraphRunway* Oostbaan = Graph ? ATrafficDirector::FindGraphRunway(Graph, TEXT("22")) : nullptr;
	if (!Oostbaan)
	{
		UE_LOG(LogATC, Warning, TEXT("Police helicopters: no runway 04/22 in the taxi graph, from the H only"));
	}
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
		const int32 Which = Kind == EPoliceHeli::EC135 ? 0 : 1;
		const FVector Spot = Airport->GeoToMap(SpotLat[Which], SpotLon[Which]);
		const float SpotYaw = YawTo(Spot, Pad);   // nose out, to the H
		APoliceHelicopter* Heli = World->SpawnActor<APoliceHelicopter>(Spot, FRotator::ZeroRotator, Params);
		const FVector Mission = Kind == EPoliceHeli::EC135 ? Patrol : Toward(Pad, 110.0, 14000.0);
		FRandomStream Pick(FMath::Rand());
		const float Seconds = Kind == EPoliceHeli::EC135 ? Pick.FRandRange(240.f, 420.f) : Pick.FRandRange(360.f, 720.f);
		if (Heli && !Heli->Setup(Kind, Spot, SpotYaw, Pad, Mission, Entry, Seconds))
		{
			Heli->Destroy();
			Heli = nullptr;
		}
		if (Heli && Oostbaan)
		{
			Heli->SetRunway(Oostbaan->A, Oostbaan->B, Oostbaan->EndA.ToString(), Oostbaan->EndB.ToString(), Oostbaan->HalfWidthCm);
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
			Heli->StartSortie(FMath::FRand() < CVarHeliRunwayDepartures.GetValueOnGameThread());
		}
	}), Minutes * 60.f, false);
	UE_LOG(LogATC, Display, TEXT("Police helicopter %s: next sortie in %.1f minutes"), Kind == EPoliceHeli::AW139 ? TEXT("AW139") : TEXT("EC135"), Minutes);
}

void UHelicopterSubsystem::ScheduleNext(EPoliceHeli Kind)
{
	// User 21-12-2026: the EC135 "one patrol every 5-10 minutes", the AW139 "approximately one departure every 20-40 minutes"
	const bool bAuto = Kind == EPoliceHeli::AW139 ? CVarHeliSpecialMinutes.GetValueOnGameThread() > 0.f : CVarHeliPatrolMinutes.GetValueOnGameThread() > 0.f;
	if (bPatrolsOn && bAuto)
	{
		Schedule(Kind, Kind == EPoliceHeli::AW139 ? FMath::FRandRange(20.f, 40.f) : FMath::FRandRange(5.f, 10.f));
	}
}

void UHelicopterSubsystem::StopPatrols()
{
	bPatrolsOn = false;
	if (UWorld* World = GetWorld())
	{
		for (FTimerHandle& Timer : Timers)
		{
			World->GetTimerManager().ClearTimer(Timer);
		}
	}
	for (const TWeakObjectPtr<APoliceHelicopter>& Heli : Helicopters)
	{
		if (Heli.IsValid())
		{
			Heli->ReturnToBase();
		}
	}
	UE_LOG(LogATC, Display, TEXT("Police helicopters: patrols stopped, the ones out come home (ATC.Heli start for the schedule again)"));
}

void UHelicopterSubsystem::ResumePatrols()
{
	bPatrolsOn = true;
	for (EPoliceHeli Kind : { EPoliceHeli::EC135, EPoliceHeli::AW139 })
	{
		const APoliceHelicopter* Heli = GetHelicopter(Kind);
		if (Heli && Heli->GetPhase() == APoliceHelicopter::EPhase::Parked)
		{
			ScheduleNext(Kind);
		}
	}
}
