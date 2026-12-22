#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameplayTagContainer.h"
#include "PushbackControllerComponent.generated.h"

class AStand;
class ATaxiRoute;
class UAircraftMovementComponent;
class UAircraftTypeData;

UENUM(BlueprintType)
enum class EPushbackState : uint8
{
	Parked,
	/** Waiting for approval (only when the request asks for it). */
	Requested,
	TugConnecting,
	Pushing,
	/** Braking for the end of the pushback route. */
	Stopping,
	TugDisconnecting,
	Completed
};

/** What the controller asks for: which way to push and what to do after. */
USTRUCT(BlueprintType)
struct ATCAIRCRAFT_API FPushbackRequest
{
	GENERATED_BODY()

	/** Pushback option of the stand, for example Pushback.FaceNorth. Empty = first option. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pushback")
	FGameplayTag OptionTag;

	/** Route to start taxiing on when the tug is disconnected. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pushback")
	TObjectPtr<ATaxiRoute> TaxiRouteAfter;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pushback")
	bool bAutoTaxi = true;

	/** Wait in Requested until ApprovePushback is called. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pushback")
	bool bRequiresApproval = false;

	/**
	 * A tow to a hangar (UHangarTowSubsystem, 21-12-2026): the tug stays on the nose gear after the push. It stops, the driver
	 * changes direction (a few seconds, no disconnecting) and it pulls the aircraft over TaxiRouteAfter, gently (a tug pulls
	 * slowly away: 0.25 m/s2, 0.15 with a heavy).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Pushback")
	bool bTow = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnPushbackStateChanged, EPushbackState, OldState, EPushbackState, NewState);

/**
 * Pushes the aircraft backwards from its stand over the stand's pushback route, then hands over to the taxi
 * controller. Uses the same movement component as taxiing; the nose points against the travel direction.
 * The push only starts when the taxi network has reserved the whole pushback path; until then the tug waits.
 */
UCLASS(ClassGroup = (ATC), meta = (BlueprintSpawnableComponent))
class ATCAIRCRAFT_API UPushbackControllerComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	UPushbackControllerComponent();

	virtual void BeginPlay() override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	UFUNCTION(BlueprintCallable, Category = "ATC|Pushback")
	bool RequestPushback(const FPushbackRequest& Request, AStand* FromStand);

	UFUNCTION(BlueprintCallable, Category = "ATC|Pushback")
	void ApprovePushback(bool bApproved);

	UFUNCTION(BlueprintPure, Category = "ATC|Pushback")
	EPushbackState GetState() const { return State; }

	/** The pushback it was asked for last: whether it waits for approval, whether it taxis by itself after it. */
	const FPushbackRequest& GetRequest() const { return ActiveRequest; }

	/**
	 * A pushback the planner made for this aircraft (step C): used instead of the stand's own when it asks for its pushback.
	 * Face: the way the nose points after it (North, East, South, West). Its own: destroyed when it gets another or is gone.
	 */
	void SetPlannedPushback(ATaxiRoute* Route, const FString& Face);
	ATaxiRoute* GetPlannedPushback() const { return PlannedPush.Get(); }
	/** Towed onto a stand (from a hangar, 22-12-2026): parked there like any other; its next pushback is a new one. */
	void ResetAfterTow();

	/** The way the nose points after its pushback (Pushback.FaceNorth -> North): the planned one, else the stand's first option. */
	FString GetFace() const;

	/** Stopped from the tower (the strip panel): the tug stops and waits until it is let go. */
	void SetTowerHold(bool bHold) { bTowerHold = bHold; }
	bool IsTowerHeld() const { return bTowerHold; }

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback")
	TObjectPtr<const UAircraftTypeData> AircraftType;

	/** Realistic is 20-60 s; shorter for demos. A heavy aircraft takes a third longer, the A380 more; every push its own time. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback")
	float TugConnectTime = 18.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback")
	float TugDisconnectTime = 14.f;

	/** After the tug is gone: checklist and taxi clearance before it rolls, shortest and longest. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback")
	FVector2D TaxiClearanceSeconds = FVector2D(4.f, 12.f);

	/** Seconds since the push began (0 when not pushing): the engines start during the push. */
	float GetPushSeconds() const;

	/**
	 * When the push starts, nobody may come the other way on the two-way stretches of the taxi route this far after it
	 * (whole stretches): a pier taxilane is the departure's until it has passed, so it never meets an arrival head-on there.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback", meta = (Units = "m"))
	float ReserveAheadM = 700.f;

	/** Optional tug model, attached to the nose gear while pushing. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Pushback")
	TSubclassOf<AActor> TugClass;

	UPROPERTY(BlueprintAssignable, Category = "ATC|Pushback")
	FOnPushbackStateChanged OnPushbackStateChanged;

private:
	bool bTowerHold = false;

	void SetState(EPushbackState NewState);
	void StartTugConnect();
	void StartPushing();
	void Finish();

	UFUNCTION()
	void HandlePathEnd();

	float GetPushSpeedCms() const;
	float CrewTime(float Seconds) const;

	float PushStartedAt = -1.f;

	UPROPERTY(Transient)
	TObjectPtr<UAircraftMovementComponent> Movement;

	UPROPERTY(Transient)
	TObjectPtr<AActor> Tug;

	EPushbackState State = EPushbackState::Parked;
	FPushbackRequest ActiveRequest;
	TWeakObjectPtr<AStand> Stand;
	TWeakObjectPtr<ATaxiRoute> PushRoute;
	TWeakObjectPtr<ATaxiRoute> PlannedPush;
	FString PlannedFace;
	/** Holds the pushback path, logged once per aircraft it waits for. */
	TWeakObjectPtr<AActor> WaitingFor;
	FTimerHandle Timer;
};
