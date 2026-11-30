#pragma once

#include "CoreMinimal.h"
#include "Engine/DataAsset.h"
#include "ATCUnits.h"
#include "AircraftTypeData.generated.h"

class UMaterialInterface;
class UStaticMesh;

/** ICAO aerodrome reference code, by wingspan (C = up to 36 m, E = up to 65 m). */
UENUM(BlueprintType)
enum class EAerodromeCode : uint8
{
	A, B, C, D, E, F
};

/** ICAO wake turbulence category. */
UENUM(BlueprintType)
enum class EWakeCategory : uint8
{
	Light, Medium, Heavy, Super
};

/** Where the lights of a model sit, in the aircraft's own axes (cm, nose along +X, main gear on the origin). Measured by ATC.SetupFleet. */
USTRUCT(BlueprintType)
struct FAircraftLightPoints
{
	GENERATED_BODY()

	/** Right wingtip; the left one is its mirror image. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector Wingtip = FVector::ZeroVector;

	/** Tail cone: the white navigation light. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector Tail = FVector::ZeroVector;

	/** Beacons, on the roof and under the belly. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector Top = FVector::ZeroVector;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector Belly = FVector::ZeroVector;

	/** Right wing root, in the leading edge: the landing light. The left one is its mirror image. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector WingRoot = FVector::ZeroVector;

	/** On the nose gear: the taxi light. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Lights")
	FVector NoseGear = FVector::ZeroVector;

	bool IsSet() const { return !Wingtip.IsZero(); }
};

/**
 * How a type flies and rolls (user 25-11-2026: rotation, flare and weight by type). Every flight has its own weight
 * between the ends of the ranges: a heavy one rotates later, faster and slower of pitch.
 */
USTRUCT(BlueprintType)
struct FAircraftHandling
{
	GENERATED_BODY()

	/** Rotation speed, light to heavy. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Takeoff")
	FVector2D RotateSpeedKt = FVector2D(135.f, 155.f);

	/** Nose attitude the rotation goes to. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Takeoff")
	FVector2D RotatePitchDeg = FVector2D(10.f, 12.f);

	/** Nose up, degrees a second: a small twin 2.7, a 747 1.6. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Takeoff")
	float RotateRateDeg = 2.5f;

	/** From the line-up to Vr, light to heavy. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Takeoff")
	FVector2D TakeoffRollM = FVector2D(1350.f, 1650.f);

	/** Angle of the climb out. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Takeoff")
	float ClimbDeg = 7.f;

	/** The cushion of air under the wing close to the ground: 0 none, 1 the A380. Slower off the runway, a longer float. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Landing", meta = (ClampMin = "0", ClampMax = "1"))
	float GroundEffect = 0.35f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Landing")
	float FlareHeightM = 11.f;

	/** How far it floats past the aiming point, shortest to longest. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Landing")
	FVector2D FloatM = FVector2D(0.f, 50.f);

	/** The nose stays up this long on the main gear, and then comes down at this rate (degrees a second). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Landing")
	float NoseHoldSeconds = 1.6f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Landing")
	float NoseDownRate = 1.6f;

	/** How long the nose takes to follow the steering: an E190 0.3 s, the A380 1.1 s. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Taxi")
	float SteeringSeconds = 0.45f;

	/** How quickly engine power or brakes come in while taxiing (m/s3). */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Taxi")
	float JerkMs3 = 0.5f;

	/** Degrees a second the wings roll into a turn. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flight")
	float RollRateDeg = 5.f;
};

/** One airline's model of a type: aircraft whose callsign starts with Airline (KLM1427 -> KLM) get this mesh. */
USTRUCT(BlueprintType)
struct FAircraftLivery
{
	GENERATED_BODY()

	/** ICAO airline code, for example KLM, DLH or QTR. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	FString Airline;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	TSoftObjectPtr<UStaticMesh> Mesh;

	/** The airline's paint, on the model's slot PAINT (the bodies in /Game/Aircraft/Fleet/Bodies). Empty = the model's own materials. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	TSoftObjectPtr<UMaterialInterface> Paint;

	/** A special livery (KLM's OrangePride): one in this many of the airline's flights has it. Put it before the normal one. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual", meta = (ClampMin = "1"))
	int32 OneIn = 1;

	/** Same meaning as the type's MeshOffset. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	FTransform MeshOffset;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	FAircraftLightPoints Lights;

	bool IsFor(const FString& Callsign) const
	{
		return !Airline.IsEmpty() && Callsign.StartsWith(Airline) && (OneIn <= 1 || FCString::Atoi(*Callsign.RightChop(Airline.Len())) % OneIn == 0);
	}
};

/** Dimensions and ground performance of one aircraft type. A new type is a new asset, no code. */
UCLASS(BlueprintType)
class ATCAIRCRAFT_API UAircraftTypeData : public UPrimaryDataAsset
{
	GENERATED_BODY()

public:
	virtual FPrimaryAssetId GetPrimaryAssetId() const override { return FPrimaryAssetId(TEXT("AircraftType"), GetFName()); }

	/** ICAO type designator, for example B738 or A359. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Type")
	FName ICAOType;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Type")
	FText DisplayName;

	/** The 747-400F and the 777F: the fleet has no passenger version of those. They go to cargo stands only. */
	bool IsFreighter() const { return ICAOType == TEXT("B744") || ICAOType == TEXT("B77L"); }

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Type")
	EAerodromeCode AerodromeCode = EAerodromeCode::C;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Type")
	EWakeCategory WakeCategory = EWakeCategory::Medium;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Dimensions")
	float WingspanM = 35.8f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Dimensions")
	float LengthM = 39.5f;

	/** Nose gear to main gear. The tug attaches at the nose gear, the actor origin is the main gear. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Dimensions")
	float WheelbaseM = 15.6f;

	/** Main gear to the nose tip, measured on the model (ATC.SetupFleet). 0 = the wheelbase and 12 % of the length. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Dimensions")
	float NoseOffsetM = 0.f;

	/** Model. Empty = simple placeholder sized from the dimensions. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	TSoftObjectPtr<UStaticMesh> Mesh;

	/**
	 * Share of the landings of this wide-body type that leave the runway at the narrow-bodies' early exit, where a gate
	 * has an EarlyExitArrivalRoute: the 787 always (light, strong brakes), the A350 now and then, the others never.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance", meta = (ClampMin = "0", ClampMax = "1"))
	float EarlyRunwayExitShare = 0.f;

	/** Puts the model with its main gear on the actor origin and the nose along +X. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	FTransform MeshOffset;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	FAircraftLightPoints Lights;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flight")
	FAircraftHandling Handling;

	/** Models of other airlines; an airline without one gets Mesh. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Visual")
	TArray<FAircraftLivery> Liveries;

	/** The livery for a callsign; nullptr = the type's own Mesh. */
	const FAircraftLivery* FindLivery(FName Callsign) const
	{
		const FString Text = Callsign.ToString();
		return Liveries.FindByPredicate([&Text](const FAircraftLivery& Livery) { return Livery.IsFor(Text); });
	}

	/**
	 * Final approach speed, about Vref + 5 kt (E190 125, A320 135, 737/787 145, 777 150, 747 155). Every flight flies a few
	 * knots either side of it, more with a gusty wind. 0 = 135 kt, 145 for heavies.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Flight")
	float ApproachSpeedKt = 0.f;

	/** Straight-line taxi speed. Turns are slowed down automatically by MaxLateralAccel. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance")
	float MaxTaxiSpeedKt = 25.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance")
	float PushbackSpeedKt = 3.f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance")
	float AccelerationMs2 = 0.5f;

	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance")
	float DecelerationMs2 = 1.f;

	/**
	 * Comfort limit in a turn of 100 m radius: v = sqrt(a / curvature), 0.28 m/s2 = 10 kt. Tighter turns get less (a 25 m
	 * turn 4 kt), the wide curves of a rapid exit more (UTaxiControllerComponent::LateralAccel).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Ground performance")
	float MaxLateralAccelMs2 = 0.28f;

	float GetMaxTaxiSpeedCms() const { return MaxTaxiSpeedKt * ATCUnits::KnotsToCms; }
	float GetPushbackSpeedCms() const { return PushbackSpeedKt * ATCUnits::KnotsToCms; }
	float GetAccelerationCms2() const { return AccelerationMs2 * ATCUnits::MetersToCm; }
	float GetDecelerationCms2() const { return DecelerationMs2 * ATCUnits::MetersToCm; }
	float GetMaxLateralAccelCms2() const { return MaxLateralAccelMs2 * ATCUnits::MetersToCm; }
	float GetWheelbaseCm() const { return WheelbaseM * ATCUnits::MetersToCm; }
	float GetLengthCm() const { return LengthM * ATCUnits::MetersToCm; }
	float GetHalfSpanCm() const { return WingspanM * ATCUnits::MetersToCm * 0.5f; }

	/**
	 * The stands were laid out with the nose a wheelbase and 12 % of the length ahead of the main gear. A model whose nose
	 * is closer to its main gear stops this much further, so its nose (and its door, at the jet bridge) is where it should be.
	 */
	float GetParkingShiftCm() const { return NoseOffsetM > 0.f ? FMath::Clamp(GetWheelbaseCm() + 0.12f * GetLengthCm() - NoseOffsetM * ATCUnits::MetersToCm, 0.f, 700.f) : 0.f; }

	/** Main gear (the actor origin) to the nose tip: the nose gear sits about 12 % of the length behind the tip. */
	float GetNoseOffsetCm() const { return NoseOffsetM > 0.f ? NoseOffsetM * ATCUnits::MetersToCm : GetWheelbaseCm() + 0.12f * GetLengthCm(); }
};
