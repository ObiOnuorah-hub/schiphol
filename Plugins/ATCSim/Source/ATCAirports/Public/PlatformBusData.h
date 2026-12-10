#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "PlatformBusData.generated.h"

/** A bus stop at the terminal: where the platform buses take on and let off their passengers. */
USTRUCT()
struct ATCAIRPORTS_API FBusStation
{
	GENERATED_BODY()

	/** For example "D" (under pier D). */
	UPROPERTY()
	FName Name;

	/** Where the bus stands (cm), its nose to Yaw. */
	UPROPERTY()
	FVector Location = FVector::ZeroVector;

	UPROPERTY()
	float Yaw = 0.f;
};

/** The platform buses of an airport (editor: ATC.BakeBuses): the stands without a jet bridge and the bus stops at the terminal. */
UCLASS()
class ATCAIRPORTS_API UPlatformBusData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** /Game/Airports/<map>/Data/DA_Buses_<map>, or null. */
	static const UPlatformBusData* ForWorld(const UWorld* World);

	/** The stands no jet bridge reaches (their tags): the passengers go by bus. */
	UPROPERTY(VisibleAnywhere, Category = "Buses")
	TArray<FName> RemoteStands;

	UPROPERTY(VisibleAnywhere, Category = "Buses")
	TArray<FBusStation> Stations;
};
