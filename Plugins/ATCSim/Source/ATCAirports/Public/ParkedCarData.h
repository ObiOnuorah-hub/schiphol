#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "ParkedCarData.generated.h"

/** A parked car: where it stands (cm, on the surface of the map), which way its nose points, its body and its paint. */
USTRUCT()
struct ATCAIRPORTS_API FParkedCar
{
	GENERATED_BODY()

	UPROPERTY()
	FVector3f Location = FVector3f::ZeroVector;

	UPROPERTY()
	float Yaw = 0.f;

	/** 0 car, 1 small car, 2 SUV (the bodies in ParkedCarSubsystem.cpp). */
	UPROPERTY()
	uint8 Kind = 0;

	/** The paint (the colours in ParkedCarSubsystem.cpp). */
	UPROPERTY()
	uint8 Colour = 0;
};

/** The parked cars on the car parks around an airport (editor: ATC.BakeParking, from Data/OSM/<map>_parkeren.txt). */
UCLASS()
class ATCAIRPORTS_API UParkedCarData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** /Game/Airports/<map>/Data/DA_Parking_<map>, or null. */
	static const UParkedCarData* ForWorld(const UWorld* World);

	UPROPERTY(VisibleAnywhere, Category = "Parking")
	TArray<FParkedCar> Cars;
};
