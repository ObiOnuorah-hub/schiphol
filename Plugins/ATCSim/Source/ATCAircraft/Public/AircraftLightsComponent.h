#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "AircraftTypeData.h"
#include "AircraftLightsComponent.generated.h"

class UInstancedStaticMeshComponent;
class USpotLightComponent;

/** Which lights an aircraft has on. */
struct FAircraftLightSwitches
{
	bool bNavigation = false;
	bool bBeacon = false;
	bool bStrobe = false;
	bool bLanding = false;
	bool bTaxi = false;

	bool operator==(const FAircraftLightSwitches& Other) const
	{
		return bNavigation == Other.bNavigation && bBeacon == Other.bBeacon && bStrobe == Other.bStrobe && bLanding == Other.bLanding && bTaxi == Other.bTaxi;
	}
};

/**
 * The lights on an aircraft: red and green on the wingtips, white on the tail, the red flashing beacons, the white
 * strobes, the landing lights in the wing roots and the taxi light on the nose gear. One draw call per aircraft (instances
 * of /ATCSim/Lights/SM_AircraftLight); the material flashes them, so a flash costs nothing on the game thread.
 * Instances carry: on, colour (RGB), period, phase, duty (share of the period it is lit) and size.
 */
UCLASS(ClassGroup = (ATC))
class ATCAIRCRAFT_API UAircraftLightsComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UAircraftLightsComponent();

	/** Puts the lights where the model has them. */
	void Setup(const FAircraftLightPoints& Points, bool bDoubleStrobe = false);

	void Switch(const FAircraftLightSwitches& NewState);

	/** It is dark: the landing and taxi lights light up the ground ahead as well (one spot without shadows per aircraft that has them on). */
	static void SetNight(UWorld* World, bool bNight);

	const FAircraftLightSwitches& GetState() const { return State; }
	int32 GetNumLights() const;

private:
	enum class EKind : uint8 { Navigation, Beacon, Strobe, Landing, Taxi };
	void AddLight(EKind Kind, const FVector& Place, const FLinearColor& Color, float SizeCm, float Period = 0.f, float Phase = 0.f, float Duty = 1.f);
	bool IsOn(EKind Kind) const;
	void Apply();
	void UpdateBeam();

	static bool bDark;

	UPROPERTY(Transient)
	TObjectPtr<USpotLightComponent> Beam;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> Lamps;

	TArray<EKind> Kinds;
	FAircraftLightPoints Placed;
	FAircraftLightSwitches State;
	float FlashPhase = 0.f;
};
