#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameplayTagContainer.h"
#include "AircraftIdentityComponent.generated.h"

class AStand;

/** Who the aircraft is: callsign, home stand and the route the scenario assigned to it. */
UCLASS(ClassGroup = (ATC), meta = (BlueprintSpawnableComponent))
class ATCAIRCRAFT_API UAircraftIdentityComponent : public UActorComponent
{
	GENERATED_BODY()

public:
	/** For example KLM1023. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	FName Callsign;

	/** Route used for auto-taxi after pushback and for Cmd.Taxi without a parameter. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	FGameplayTag AssignedTaxiRoute;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	bool bAutoTaxiAfterPushback = true;

	/** Its pushback waits for the controller's approval (the trainee gives every clearance: PUSH on its strip). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	bool bPushbackNeedsApproval = false;

	/** Lined up at the end of its departure route it waits for the takeoff clearance (TAKE OFF on its strip). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	bool bWaitForTakeoffClearance = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	TObjectPtr<AStand> Stand;

	/** Remove the aircraft this long after it arrives at the end of its route (a departure has taken off). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity")
	bool bRemoveAtRouteEnd = false;

	/**
	 * Towed to a hangar instead of departing (UHangarTowSubsystem, 21-12-2026): picked when it parked, towed when its
	 * turnaround is over, and parked at the hangar after that. The tug stays on its nose gear from the pushback to the hangar.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Identity")
	bool bTowToHangar = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Identity", meta = (EditCondition = "bRemoveAtRouteEnd", Units = "s"))
	float RemoveDelaySeconds = 30.f;

	/** Its passengers still come by platform bus (a stand without a jet bridge, UPlatformBusSubsystem): the doors stay open. */
	UPROPERTY(Transient, BlueprintReadOnly, Category = "ATC|Identity")
	bool bBoarding = false;
};
