#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Subsystems/WorldSubsystem.h"
#include "PoliceHelicopter.generated.h"

class UATCSoundComponent;
class UPointLightComponent;
class USpotLightComponent;
class UStaticMeshComponent;

/** The two police helicopters at Schiphol-Oost (user 16-12-2026: "exactly two helicopter types", "Do not add any other helicopters"). */
UENUM()
enum class EPoliceHeli : uint8
{
	/** Airbus Helicopters EC135 P2+: the regular police patrols (every 5 to 10 minutes), skids, searchlight and FLIR camera. */
	EC135,
	/** Leonardo AW139: now and then a DSI support flight (every 20 to 40 minutes, some sessions not at all), wheels. */
	AW139
};

/** One part of a patrol or a DSI flight (user 21-12-2026, "POLICE HELICOPTER PATROL & DSI OPERATIONS"). */
struct FHeliLeg
{
	enum class EAction : uint8
	{
		/** Fly over it and on to the next. */
		Pass,
		/** Observation circles round it: Radius, Turns, the radius varies a little. */
		Circle,
		/** Slow down and hover there for Seconds. */
		Hover,
		/** Fly out there, beyond the visible map: out of sight for Seconds, then back. */
		Away
	};

	FString Name;
	FVector Point = FVector::ZeroVector;
	EAction Action = EAction::Pass;
	double RadiusCm = 60000.0;
	float Turns = 1.f;
	float Seconds = 30.f;
	/** Height over the airport (cm). */
	double HeightCm = 21000.0;
};

/**
 * A police helicopter of the Dienst Luchtvaart at Schiphol-Oost. It stands on its own spot on the helicopter strip (next to
 * the H), engines off, and now and then flies a sortie: lights on, engines and rotor up to speed, request to the tower,
 * hover taxi (EC135) or on its wheels (AW139) to the H, on to Oostbaan 04/22 and a takeoff along it (or straight from the
 * H), the patrol or DSI flight (legs: observation circles, hovers, over the areas round the airport, sometimes beyond the
 * map), back to an entry point, an approach to a hover over Oostbaan, hover taxi off the runway via the H to its spot, a
 * pedal turn, set down, rotor stop.
 *
 * Flown by a "pilot" like the F-16s of the flyby: he sees where he is a moment late, in gusty air, and corrects towards a
 * place and a speed; the helicopter's pitch and bank come from how it accelerates (the rotor tilts), with small hover
 * wobbles. The tower holds it (on the spot, at the H, or in a hover at the entry point) while an airliner lands, takes off
 * or goes around nearby, the runway is not free, or the other helicopter uses the H; out on the patrol it holds (a slow
 * circle) while an airliner on an approach or a departure comes close at its height.
 */
UCLASS(NotPlaceable)
class ATCAIRPORTS_API APoliceHelicopter : public AActor
{
	GENERATED_BODY()

public:
	APoliceHelicopter();

	virtual void Tick(float DeltaSeconds) override;

	enum class EPhase : uint8 { Parked, Startup, HoldOnGround, GroundTaxiOut, LiftOff, HoverTaxiOut, RunwayLineUp, Departure, Mission, Away, Return, HoldInbound, Approach,
		RunwayHover, HoverTaxiIn, Landing, Shutdown };

	/** Places for a sortie (cm, map): its spot and the way the nose points there (UE yaw), the H, the mission point and the
	 * entry point for the way back. MissionSeconds: how long it patrols / stays out of sight. False: no model of this kind. */
	bool Setup(EPoliceHeli InKind, const FVector& InSpot, float InSpotYaw, const FVector& InPad, const FVector& InMission, const FVector& InEntry, float InMissionSeconds);

	/** The runway it takes off from and arrives on (Oostbaan): the threshold of EndA at A, of EndB at B. Without one it uses the H only. */
	void SetRunway(const FVector& A, const FVector& B, const FString& EndA, const FString& EndB, float HalfWidthCm);
	bool HasRunway() const { return !RunwayEndA.IsEmpty(); }
	/** The point on the runway where it hovers (nearest the H) and the runway end in use this sortie ("22"). */
	FVector GetRunwayPoint() const { return RunwayPoint; }
	const FString& GetRunwayInUse() const { return RunwayInUse; }

	/** The flight plan of the next / this sortie (empty: plan one at the start). */
	void SetLegs(const TArray<FHeliLeg>& InLegs) { Legs = InLegs; bLegsGiven = Legs.Num() > 0; }
	const TArray<FHeliLeg>& GetLegs() const { return Legs; }
	int32 GetLegIndex() const { return LegIndex; }

	/** A sortie now (from the spot); false when it is already out. bViaRunway: takeoff from Oostbaan (else from the H). */
	bool StartSortie(bool bViaRunway = true);
	/** Back to base now: on the ground before it lifts it shuts down again; in the air it flies home. False: nothing to do. */
	bool ReturnToBase();
	/** An observation circle where it is now (in the air), or a short sortie for one near Schiphol-Oost (parked). */
	bool StartCircle();

	EPoliceHeli GetKind() const { return Kind; }
	EPhase GetPhase() const { return Phase; }
	const TCHAR* GetPhaseName() const;
	FName GetCallsign() const { return Callsign; }
	/** One line for the operator: where it is and what it does. */
	FString Describe() const;
	/** Rotor speed 0..1. */
	float GetSpool() const { return Spool; }
	/** Gear 0 (down) .. 1 (up); always 0 for the skids of the EC135. */
	float GetGear() const { return Gear; }
	/** How far the wheels or skids are pressed in (cm): the AW139 settles on its oleos after a touchdown. */
	float GetSquashCm() const { return Squash; }
	/** Where it is (cm) and how fast it goes (cm/s). */
	FVector GetHeliLocation() const { return Location; }
	FVector GetHeliVelocity() const { return Velocity; }
	float GetHeading() const { return Yaw; }
	/** Pitch, heading and bank now (deg, UE). */
	FRotator GetAttitude() const { return FRotator(Pitch, Yaw, Roll); }
	/** The H it flies from (cm). */
	FVector GetPad() const { return Pad; }
	/** On the ground on its spot, or on the H: the rest is the air. */
	bool IsOnGround() const;
	/** Using the H, the strip or the runway (the other helicopter waits). */
	bool IsUsingPad() const;
	/** The last touchdown: how fast down (cm/s) and how far from its spot (cm, horizontal). */
	float GetLastTouchdownCms() const { return LastTouchdownCms; }
	float GetLastTouchdownMissCm() const { return LastTouchdownMissCm; }
	/** Gear at the last touchdown (0: down). */
	float GetLastTouchdownGear() const { return LastTouchdownGear; }
	/** Seconds it has been held by the tower this sortie, and held out in the air for airliners. */
	float GetHeldSeconds() const { return HeldSeconds; }
	float GetAirHoldSeconds() const { return AirHoldSeconds; }
	/** Searchlight, navigation lights and landing light on now. */
	bool IsSearchlightOn() const;
	bool AreNavLightsOn() const;
	bool IsLandingLightOn() const;

	/** The sun under the horizon: searchlight in the dark (tests set it). */
	TOptional<bool> NightOverride;

	/** Its own clock (s, sim time). */
	double GetSeconds() const { return Seconds; }

private:
	struct FPart
	{
		TObjectPtr<UStaticMeshComponent> Mesh = nullptr;
		FVector Socket = FVector::ZeroVector;
		FVector Axis = FVector::UpVector;
		/** spin: rpm (+ is clockwise looking along the axis, UE); gear: degrees when up. */
		float Value = 0.f;
		bool bGear = false;
		double Angle = 0.0;
	};

	void Step(float Dt);
	/** The pilot: towards DesiredVelocity, a moment late, in gusty air. */
	void Fly(const FVector& DesiredVelocity, float MaxAccelH, float Dt);
	/** Velocity to get to a point and stop there (or pass through it at full speed). */
	FVector Towards(const FVector& Target, float MaxSpeed, float Decel, bool bStop, float MaxClimb, float MaxSink) const;
	/** Velocity for a circle round Centre (cm), Sign +1 / -1 the way round. */
	FVector Orbit(const FVector& Centre, double RadiusCm, double SpeedCms, double HeightZ, float Sign) const;
	void TurnTowards(float GoalYaw, float RatePerSecond, float Dt);
	void UpdatePose(float Dt);
	void UpdateSound();
	void SetPhase(EPhase New);
	/** The legs of this sortie: a patrol over the areas round Schiphol (EC135) or a DSI flight (AW139). */
	void PlanLegs();
	/** The next leg, or the way home after the last. */
	void NextLeg();
	/** The runway end into the wind, the hover point and the entry point for the way back. */
	void ChooseRunway();
	/** Height (cm over the H) to hover taxi between the H and the runway: clear of what stands in between. */
	double TransitHeight() const;
	/** An airliner landing, taking off or going around near the H, the runway or the way in, or the other helicopter on the H. */
	bool TrafficInTheWay(FString& OutWhy) const;
	/** The runway is in use (or not there: free). */
	bool RunwayBusy(FString& OutWhy) const;
	void ClaimRunway();
	void ReleaseRunway();
	/** Out on a patrol: an airliner below 3000 ft whose way crosses its way within 1.5 km and 1000 ft, or the other helicopter close. */
	bool AirspaceConflict(FString& OutWhy) const;
	FString WindText() const;
	/** One line on the frequency; gives the line as it will be written in the radio log. */
	FString Radio(bool bPilot, const FString& Text, float PauseBefore = 0.6f) const;
	/** The readback of a clearance has been said on the frequency (the radio can be busy with other traffic); it waits for it. */
	bool HasBeenSaid() const;
	bool IsNight() const;
	double GroundZ(const FVector& At) const;

	UPROPERTY()
	TObjectPtr<UStaticMeshComponent> Body;

	UPROPERTY()
	TArray<TObjectPtr<UStaticMeshComponent>> PartMeshes;

	UPROPERTY()
	TObjectPtr<UATCSoundComponent> Sound;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> Searchlight;

	UPROPERTY()
	TObjectPtr<UPointLightComponent> Beacon;

	UPROPERTY()
	TArray<TObjectPtr<UPointLightComponent>> NavLights;

	UPROPERTY()
	TObjectPtr<USpotLightComponent> LandingLight;

	TArray<FPart> Parts;
	FVector SearchlightSocket = FVector::ZeroVector;

	EPoliceHeli Kind = EPoliceHeli::EC135;
	FName Callsign;
	EPhase Phase = EPhase::Parked;
	double Seconds = 0.0;
	double PhaseStart = 0.0;

	// Places
	FVector Spot = FVector::ZeroVector;
	float SpotYaw = 0.f;
	FVector Pad = FVector::ZeroVector;
	FVector Mission = FVector::ZeroVector;
	FVector Entry = FVector::ZeroVector;
	/** The entry point of the map (Setup): the way back without a runway. */
	FVector PadEntry = FVector::ZeroVector;
	float MissionSeconds = 300.f;

	// Oostbaan
	FVector RunwayA = FVector::ZeroVector;
	FVector RunwayB = FVector::ZeroVector;
	FString RunwayEndA;
	FString RunwayEndB;
	float RunwayHalfWidthCm = 2250.f;
	FVector RunwayPoint = FVector::ZeroVector;
	/** The end it uses this sortie, and the way along the runway for it (unit, map). */
	FString RunwayInUse;
	FVector RunwayDir = FVector::ForwardVector;
	bool bRunwayClaimed = false;

	// The machine
	FVector Location = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	FVector SmoothAccel = FVector::ZeroVector;
	float Yaw = 0.f;
	float YawRate = 0.f;
	float Pitch = 0.f;
	float Roll = 0.f;
	float Spool = 0.f;
	/** The turbines (0..1): they whine before the rotor turns. */
	float Engine = 0.f;
	float Gear = 0.f;
	float Collective = 0.f;
	float Squash = 0.f;
	float SquashSpeed = 0.f;
	bool bLightsOn = false;

	// The pilot
	FVector SeenLocation = FVector::ZeroVector;
	FVector SeenVelocity = FVector::ZeroVector;
	FVector Gust = FVector::ZeroVector;
	float RollWobble = 0.f;
	float PitchWobble = 0.f;
	float YawWobble = 0.f;
	float Reaction = 0.35f;
	float Firmness = 1.f;
	FRandomStream Random;

	// The sortie
	bool bCleared = false;
	bool bHoldSaid = false;
	bool bViaRunwayOut = true;
	bool bTakeoffCleared = false;
	bool bLegsGiven = false;
	double NextTrafficCheck = 0.0;
	float HeldSeconds = 0.f;
	float AirHoldSeconds = 0.f;
	float OrbitSign = -1.f;
	float LastTouchdownCms = 0.f;
	float LastTouchdownMissCm = 0.f;
	float LastTouchdownGear = 0.f;
	int32 TaxiStage = 0;
	double TransitCm = 700.0;
	double NextLog = 0.0;
	TArray<FHeliLeg> Legs;
	int32 LegIndex = 0;
	/** In the current leg: started circling / hovering, and how far round it has gone (deg). */
	bool bLegWorking = false;
	double LegSwept = 0.0;
	double LegStart = 0.0;
	float LastOrbitAngle = 0.f;
	float RadiusWander = 0.f;
	/** Holding out in the air for an airliner: where, and since when the way has been clear. */
	bool bAirHold = false;
	FVector AirHoldPoint = FVector::ZeroVector;
	double AirClearSince = 0.0;
	double AirHoldSince = 0.0;
	/** The last "orbit present position" on the frequency (not for every airliner). */
	double LastAirHoldCall = -1000.0;
	double NextAirCheck = 0.0;
	/** Where the searchlight looks (cm); zero: straight ahead and down. */
	FVector LightTarget = FVector::ZeroVector;
	bool bLightWanted = false;
	bool bGroundKnown = false;
	/** The readback it waits for before it goes (empty: none). */
	FString WaitForLine;
	double WaitSince = 0.0;
};

/**
 * The two police helicopters of Schiphol-Oost (in a session on Schiphol): both parked on their spots from the start; the
 * EC135 patrols every 5 to 10 minutes (atc.HeliPatrolMinutes the first), the AW139 now and then flies a DSI support flight
 * (atc.HeliSpecialMinutes, every 20 to 40 minutes; some sessions not at all). For the operator (and a later VR panel):
 * ATC.Heli patrol|dsi|runway|hover|circle|return|stop|start|list; atc.HeliLook 1..2 follows one from the cab.
 */
UCLASS()
class ATCAIRPORTS_API UHelicopterSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** Both helicopters on their spots at Schiphol-Oost; false on another airport or without the models. */
	bool SpawnFleet();

	APoliceHelicopter* GetHelicopter(EPoliceHeli Kind) const;

	/** The other helicopter uses the H, the strip or the runway. */
	bool IsPadBusyFor(const APoliceHelicopter* Asking) const;

	/** The next sortie of this one in Minutes (0: never by itself). */
	void Schedule(EPoliceHeli Kind, float Minutes);

	/** After a landing: the next sortie by the schedule (EC135 5-10 minutes, AW139 20-40), unless the operator stopped them. */
	void ScheduleNext(EPoliceHeli Kind);

	/** Operator: no more sorties by themselves, the ones out come home (Stop), or the schedule again (Resume). */
	void StopPatrols();
	void ResumePatrols();
	bool ArePatrolsOn() const { return bPatrolsOn; }

private:
	TWeakObjectPtr<APoliceHelicopter> Helicopters[2];
	FTimerHandle Timers[2];
	bool bPatrolsOn = true;
};
