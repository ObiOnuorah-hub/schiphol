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
	/** Airbus Helicopters EC135 P2+: patrols south-east of the airport, searchlight and FLIR camera. */
	EC135,
	/** Leonardo AW139: DSI support, now and then a fast special-operations departure to the east, gear up. */
	AW139
};

/**
 * A police helicopter of the Dienst Luchtvaart at Schiphol-Oost. It stands on its own spot on the helicopter strip (next to
 * the H), and now and then flies a sortie: rotor start, request to the tower, hover check, hover taxi to the H, departure,
 * the mission (EC135: orbits over the patrol area, searchlight on the ground at night; AW139: fast and high out to the
 * east, out of sight for a while), back to an entry point, approach and landing on the H, hover taxi to its spot, a pedal
 * turn, set down, rotor stop.
 *
 * Flown by a "pilot" like the F-16s of the flyby: he sees where he is a moment late, in gusty air, and corrects towards a
 * place and a speed; the helicopter's pitch and bank come from how it accelerates (the rotor tilts), with small hover
 * wobbles. The tower holds it (on the spot, or in a hover at the entry point) while an airliner lands, takes off or goes
 * around nearby, or the other helicopter uses the H.
 */
UCLASS(NotPlaceable)
class ATCAIRPORTS_API APoliceHelicopter : public AActor
{
	GENERATED_BODY()

public:
	APoliceHelicopter();

	virtual void Tick(float DeltaSeconds) override;

	enum class EPhase : uint8 { Parked, Startup, HoldOnGround, LiftOff, HoverTaxiOut, Departure, Mission, Away, Return, HoldInbound, Approach, HoverTaxiIn, Landing, Shutdown };

	/** Places for a sortie (cm, map): its spot and the way the nose points there (UE yaw), the H, the mission point and the
	 * entry point for the way back. MissionSeconds: how long it patrols / stays out of sight. False: no model of this kind. */
	bool Setup(EPoliceHeli InKind, const FVector& InSpot, float InSpotYaw, const FVector& InPad, const FVector& InMission, const FVector& InEntry, float InMissionSeconds);

	/** A sortie now (from the spot); false when it is already out. */
	bool StartSortie();

	EPoliceHeli GetKind() const { return Kind; }
	EPhase GetPhase() const { return Phase; }
	const TCHAR* GetPhaseName() const;
	FName GetCallsign() const { return Callsign; }
	/** Rotor speed 0..1. */
	float GetSpool() const { return Spool; }
	/** Gear 0 (down) .. 1 (up); always 0 for the skids of the EC135. */
	float GetGear() const { return Gear; }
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
	/** Using the H or the strip (the other helicopter waits). */
	bool IsUsingPad() const;
	/** The last touchdown: how fast down (cm/s) and how far from its spot (cm, horizontal). */
	float GetLastTouchdownCms() const { return LastTouchdownCms; }
	float GetLastTouchdownMissCm() const { return LastTouchdownMissCm; }
	/** Seconds it has been held by the tower this sortie. */
	float GetHeldSeconds() const { return HeldSeconds; }
	/** Searchlight on now. */
	bool IsSearchlightOn() const;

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
	void TurnTowards(float GoalYaw, float RatePerSecond, float Dt);
	void UpdatePose(float Dt);
	void UpdateSound();
	void SetPhase(EPhase New);
	/** An airliner landing, taking off or going around near the H or the way in, or the other helicopter on the H. */
	bool TrafficInTheWay(FString& OutWhy) const;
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
	float MissionSeconds = 300.f;

	// The machine
	FVector Location = FVector::ZeroVector;
	FVector Velocity = FVector::ZeroVector;
	FVector SmoothAccel = FVector::ZeroVector;
	float Yaw = 0.f;
	float YawRate = 0.f;
	float Pitch = 0.f;
	float Roll = 0.f;
	float Spool = 0.f;
	float Gear = 0.f;
	float Collective = 0.f;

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
	double NextTrafficCheck = 0.0;
	float HeldSeconds = 0.f;
	float OrbitSign = -1.f;
	float LastTouchdownCms = 0.f;
	float LastTouchdownMissCm = 0.f;
	FVector TaxiFrom = FVector::ZeroVector;
	FVector TaxiTo = FVector::ZeroVector;
	int32 TaxiStage = 0;
	double NextLog = 0.0;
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
 * EC135 patrols every so often (atc.HeliPatrolMinutes), the AW139 now and then flies a special operation (atc.HeliSpecialMinutes).
 * ATC.Heli ec135|aw139 starts a sortie now, ATC.Heli list says where they are; atc.HeliLook 1..2 follows one from the cab.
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

	/** The other helicopter uses the H or the strip. */
	bool IsPadBusyFor(const APoliceHelicopter* Asking) const;

	/** The next sortie of this one in Minutes (random a little; 0: never by itself). */
	void Schedule(EPoliceHeli Kind, float Minutes);

private:
	TWeakObjectPtr<APoliceHelicopter> Helicopters[2];
	FTimerHandle Timers[2];
};
