#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "CameraPigeon.generated.h"

class AGMICamera;
class UStaticMesh;
class UStaticMeshComponent;

/**
 * "Bird on the camera" (user 09-12-2026): once per session, 30 to 180 s after the start, a pigeon walks in from one side
 * right in front of the tower's roof camera (GMI-TWR, the screen in front of the player) and stands there lost for 10 to
 * 30 s, blocking the picture: looks around, tilts its head, turns half round, shuffles a step, blinks, now and then pecks
 * the lens. Then it walks off. 10 %: a second one comes and stands beside it; 1 %: it only stares; 0.1 %: three of them and
 * the picture is gone. Only the camera pictures show it: traffic and ATC go on as always.
 *
 * The model: Art/Duif (pigeon.js makes it, import_pigeon.py puts it in /Game/Airports/Pigeon). It stands in front of the
 * lens at the distance where it fills the picture as if it walked on the housing, whatever the zoom (with a 128 mm lens that
 * is metres away; nothing else is that close to the roof).
 */
UCLASS(NotBlueprintable)
class ATCCAMERA_API ACameraPigeon : public AActor
{
	GENERATED_BODY()

public:
	enum class EVariant : uint8 { One, Two, Frozen, Three };

	ACameraPigeon();
	virtual void Tick(float DeltaSeconds) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

	/** Which visit this session gets: 0.1 % three, 1 % frozen, 10 % two, else one. */
	static EVariant RollVariant();
	static const TCHAR* VariantName(EVariant Variant);

	/** The pigeon (or pigeons) of a variant on this camera, for Seconds (<= 0: 10 to 30 s). */
	static void Visit(AGMICamera* Camera, EVariant Variant, float Seconds = 0.f);

	/** Session: the camera the pigeon goes to (GMI-TWR, else the first of the world). */
	static AGMICamera* SessionCamera(UWorld* World);

	/** atc.PigeonEvent: 1 (default) once per session, 0 never. */
	static bool IsEnabled();

private:
	/**
	 * Walks in after Delay s and is gone Seconds after the start. Side: where it stands across the picture (-1 left edge ..
	 * 1 right edge); Fill: its height as a part of the picture's height.
	 */
	void Start(AGMICamera* InCamera, float Seconds, float InDelay, float InSide, float InFill, bool bInFrozen);
	/** Its parts from the model; false when the model is not there. */
	bool Build();
	UStaticMeshComponent* AddPart(USceneComponent* Parent, UStaticMesh* Mesh, const FVector& LocationCm, float MirrorY);
	USceneComponent* AddPivot(USceneComponent* Parent, const FVector& LocationCm);
	void PickAction(float Now);
	void RestoreLens();

	TWeakObjectPtr<AGMICamera> Camera;
	float StartTime = 0.f;
	float Delay = 0.f;
	float Duration = 15.f;
	float Fill = 0.85f;
	bool bFrozen = false;
	FRandomStream Random;

	/** Across the picture in cm at its own distance: off the picture where it comes in and goes out, where it stands. */
	float InCm = 0.f;
	float StandCm = 0.f;
	float OutCm = 0.f;
	float WalkInSeconds = 2.f;
	float WalkOutSeconds = 2.f;

	UPROPERTY()
	TObjectPtr<USceneComponent> BodyPivot;
	UPROPERTY()
	TObjectPtr<USceneComponent> HeadPivot;
	UPROPERTY()
	TArray<TObjectPtr<UStaticMeshComponent>> Lids;

	enum class EAction : uint8 { Stare, TiltLeft, TiltRight, LookLeft, LookRight, TurnRound, Shuffle, Peck, Bob };
	EAction Action = EAction::Stare;
	float ActionStart = 0.f;
	float ActionEnd = 0.f;
	int32 Pecks = 0;
	float NextBlink = 0.f;
	float BlinkUntil = -1.f;
	float ShakeUntil = -1.f;

	/** Where it is now (cm across), how far it has walked (for its steps) and which way it faces (0 = the lens, 90 = right). */
	float AcrossCm = 0.f;
	float WalkedCm = 0.f;
	float BodyYaw = 0.f;
	float BodyYawGoal = 0.f;
	float ShuffleCm = 0.f;
	float ShuffleGoalCm = 0.f;
	FRotator HeadRotation = FRotator::ZeroRotator;
	float HeadForward = 0.f;
	float HeadBobCm = 0.f;
};
