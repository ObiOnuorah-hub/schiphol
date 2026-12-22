#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Engine/TimerHandle.h"
#include "Subsystems/WorldSubsystem.h"
#include "HangarTowSubsystem.generated.h"

class AATCAircraft;
class AActor;
class AStand;
class ATaxiRoute;
class ATrafficDirector;
class UAircraftTypeData;

/** The shape of a parked or moving aircraft seen from above, as a few lines (map cm): fuselage, wings, tailplane. */
struct ATCAIRPORTS_API FHangarTowShape
{
	TArray<FVector2D> From;
	TArray<FVector2D> To;
	FVector2D Middle = FVector2D::ZeroVector;
	float Radius = 0.f;
	/** What it is, for the log: the model actor (with its place in m), or the aircraft a place is kept for. */
	FString Name;

	/** An aircraft of Type with its main gear on Gear, the nose towards Ahead (unit). */
	static FHangarTowShape OfAircraft(const FVector2D& Gear, const FVector2D& Ahead, const UAircraftTypeData* Type);
	/** A parked model (a static mesh actor): from its bounds, the fuselage along the longer side, the wings round the middle. */
	static FHangarTowShape OfModel(const AActor* Model);
	/** The least distance between the two (0: they touch). */
	float Clearance(const FHangarTowShape& Other) const;
};

/**
 * Tows from a stand to a maintenance hangar (21-12-2026; user: "now and then an aircraft is taken from a terminal to a
 * hangar, as at Schiphol when it will not fly for a long time or needs maintenance; almost any airliner, but no prop").
 *
 * Four places on the hangar platforms of Schiphol-Oost, by the satellite picture: C1 and C2 at Hangar 10, A1 and A2 on the
 * platform of building 410 by Hangar 14. All of them nose to the south-east, beside taxiway G.
 *
 * Now and then (atc.TowChance) an airliner that parks on its stand is picked: no turboprop (ATR, Dash 8, Fokker 50), no
 * A380, nothing light. A place that fits it is kept for it. When its turnaround is over the director hands it over
 * (UTrafficSubsystem::TowHandler): the way is planned over the taxi network (UTrafficSubsystem::PlanTowFromStand: pushback,
 * the network, off it at the nearest point of the taxiway and straight onto the place), each way checked against the parked
 * models at the hangars and the places taken (wings, tail, fuselage at least 7.5 m clear: the 787 at Hangar 10 whose wing
 * hangs over taxiway G), the shortest clear one taken. The tug pushes it back, stays on the nose gear and tows it over the
 * route at atc.TowSpeedKt (slower on the last 60 m), engines off, beacon on. At the place it stops; the tug lets go
 * (UGroundServiceSubsystem::ReleaseTowTug) and drives back over the service roads; the aircraft stays there as a parked
 * model (tag Hangars.Parked) and the place stays taken. No way, no place: it departs as usual.
 *
 * Back (22-12-2026, user: "Alles doen" after the spec's "first ask me"): after atc.TowBackMinutes in its place (0.6 to 1.4
 * times) the aircraft is towed back to a free gate of its kind (ATrafficDirector::KeepGateForTow), its airline's own pier
 * first: one of the hangar's tugs comes to the nose (UGroundServiceSubsystem::BringHangarTug), pushes it out tail first onto
 * taxiway G and tows it over the network nose first onto the stand (UTrafficSubsystem::PlanTowToStand). There the tug lets go
 * and drives off to the side and back to the hangar; the aircraft gets its crew and turnaround and departs later like any other.
 *
 * ATC.Tow lists the places and the tows; ATC.Tow <callsign>|any [place] starts one now (also StartAircraftTow); ATC.Tow back
 * [place|callsign|any] tows one back to a gate now.
 */
UCLASS()
class ATCAIRPORTS_API UHangarTowSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	struct FSpot
	{
		FString Name;
		FString Hangar;
		/** The main gear and the way the nose points. */
		FVector Place = FVector::ZeroVector;
		float Yaw = 0.f;
		/** Kept for, or parked there. */
		TWeakObjectPtr<AATCAircraft> For;
		const UAircraftTypeData* ForType = nullptr;
		TWeakObjectPtr<AActor> Parked;
		FName ParkedCallsign;
		/** Towed there and parked: its type and where it stands (main gear, nose), and when it is towed back (game seconds; < 0: not). */
		TWeakObjectPtr<UAircraftTypeData> ParkedType;
		FTransform ParkedTransform;
		double BackAt = -1.0;
		bool IsFree() const { return !For.IsValid() && !Parked.IsValid(); }
	};

	struct FTow
	{
		TWeakObjectPtr<AATCAircraft> Aircraft;
		FName Callsign;
		FString Type;
		int32 Spot = INDEX_NONE;
		FString State;
		FString Note;
		float RouteM = 0.f;
		double Since = 0.0;
		/** Back from the hangar place Spot to the gate of this stand. */
		bool bBack = false;
		FGameplayTag ToStand;
	};

	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

	/** Standing still on its stand (parked from the start, or arrived): not an arrival still landing or taxiing in. */
	static bool IsParkedOnStand(const AATCAircraft* Aircraft);

	/** Whether an aircraft of this type may be towed to a hangar here (an airliner without propellers, no A380). */
	static bool CanTow(const UAircraftTypeData* Type, FString* OutWhy = nullptr);

	/** Picks it for a tow and keeps a place for it (SpotName: that one; empty: a free one that fits). */
	bool Pick(AATCAircraft* Aircraft, const FString& SpotName, FString& OutWhy);
	/** Its tow starts: planned, checked, pushback requested. False: not possible (its place is free again). */
	bool StartTow(AATCAircraft* Aircraft, FString* OutWhy = nullptr);
	/** The aircraft parked on the place is towed back to a free gate now. False: not possible now (OutWhy). */
	bool StartTowBack(int32 SpotIndex, FString* OutWhy = nullptr);
	/** The places and the tows, for the log (ATC.Tow). */
	FString Describe() const;

	const TArray<FSpot>& GetSpots() const { return Spots; }
	const TArray<FTow>& GetTows() const { return Tows; }
	int32 GetParkedCount() const;

private:
	UFUNCTION()
	void HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail);

	bool MakeSpots();
	/** The shapes it must keep clear of: the parked models at the hangars, the places kept for others (not Except). */
	TArray<FHangarTowShape> Obstacles(int32 ExceptSpot) const;
	/** Whether this type fits on the place: clear of the parked ones and 40 m from every taxiway centreline. */
	bool Fits(int32 SpotIndex, const UAircraftTypeData* Type, FString* OutWhy = nullptr) const;
	/** Its way (pushback first, PushPoints of them) clear of everything parked by Margin. */
	bool IsWayClear(const TArray<FVector>& Way, int32 PushPoints, const UAircraftTypeData* Type, const TArray<FHangarTowShape>& Avoid, FString* OutWhy = nullptr) const;
	void Arrived(AATCAircraft* Aircraft);
	void ArrivedAtGate(AATCAircraft* Aircraft);
	/** Every 20 s: the ones whose time in the hangar is over are towed back. */
	void CheckTowBacks();
	ATrafficDirector* FindDirector() const;
	void ParkAsModel(AATCAircraft* Aircraft);
	FTow* TowOf(const AATCAircraft* Aircraft);
	void Free(const AATCAircraft* Aircraft, const TCHAR* Why);

	TArray<FSpot> Spots;
	TArray<FTow> Tows;
	bool bSchiphol = false;
	FGameplayTag TowTag;
	FTimerHandle BackTimer;
};
