#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "AirportMastData.generated.h"

/** A light mast or street lamp of the map: the top of its pole (cm, world) and how tall it is. */
USTRUCT()
struct ATCAIRPORTS_API FAirportMast
{
	GENERATED_BODY()

	UPROPERTY()
	FVector3f Top = FVector3f::ZeroVector;

	UPROPERTY()
	float HeightCm = 0.f;

	/** 0 a floodlight mast over an apron (15 m and taller), 1 a lamp post along a road or car park. */
	UPROPERTY()
	uint8 Kind = 0;
};

/**
 * The light masts and lamp posts that stand in the map (editor: ATC.BakeMasts, from the map's own meshes). The airport's light at
 * night comes from them (UAirportLightsSubsystem; user 22-12-2026: "the lighting is from lanterns scattered around the map").
 */
UCLASS()
class ATCAIRPORTS_API UAirportMastData : public UDataAsset
{
	GENERATED_BODY()

public:
	/** /Game/Airports/<map>/Data/DA_Masts_<map>, or null. */
	static const UAirportMastData* ForWorld(const UWorld* World);

	UPROPERTY(VisibleAnywhere, Category = "Masts")
	TArray<FAirportMast> Masts;

	UPROPERTY(VisibleAnywhere, Category = "Masts")
	FString Summary;
};
