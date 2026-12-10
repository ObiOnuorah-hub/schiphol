#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "ParkedCarSubsystem.generated.h"

/**
 * The parked cars on the car parks around the airport (DA_Parking_<map>): put down at the start of play, one instanced mesh per
 * body and paint, no collision. atc.ParkedCars 0 = none.
 */
UCLASS()
class ATCAIRPORTS_API UParkedCarSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;

	/** How many parked cars are shown. */
	int32 Count() const { return Shown; }

private:
	UPROPERTY()
	TObjectPtr<AActor> Holder;

	int32 Shown = 0;
};
