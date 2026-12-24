#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "AirportLightsSubsystem.generated.h"

class AActor;
class ATrafficDirector;
class UInstancedStaticMeshComponent;
class USpotLightComponent;
class UStaticMesh;
struct FTaxiGraphRunway;

/**
 * The airport's own lights (user 22-12-2026: "add lights where there is always light, on the runway" and "make the lighting
 * more realistic"). Everything is built at the start from the taxi graph (runways, taxiways) and the stands; no map change.
 *  - Runway lights after ICAO Annex 14 (precision runway CAT II/III): white edge lights every 60 m (yellow over the last
 *    600 m), centreline lights every 15 m (red and white from 900 m before the end, red over the last 300 m), green
 *    threshold and red end rows, touchdown zone barrettes over the first 900 m, a 900 m approach lighting system with
 *    crossbars, red side rows and sequenced flashers ("the rabbit"), and a PAPI of four units on the left (white above,
 *    red below its angle, as the viewer sees it). Only the runways in use are lit, in their direction; the approach
 *    lights, touchdown zone and PAPI only for a landing runway. By day dimmer, at night and in low visibility full.
 *  - Blue taxiway edge lights along the taxiways (not on the aprons, not where taxiways meet), at night and in low visibility.
 *  - Apron floodlights at night: a light high over the head of every stand (spot lights without shadows, close ones shared)
 *    and its lamp head.
 *  - The screens of the tower model (/Game/Schermafbeeldingen) as unlit displays, so the sun no longer washes them out.
 * The lamps are instances of /ATCSim/Lights/SM_AircraftLight (one draw call per runway): they stay a few pixels wide at
 * any distance and the material flashes them. atc.RunwayLights, atc.TaxiEdgeLights, atc.ApronLights, atc.LampPostLights; ATC.AirportLights.
 */
UCLASS()
class ATCAIRPORTS_API UAirportLightsSubsystem : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** One line per runway and the counts, for ATC.AirportLights. */
	FString Describe() const;

	/** Look again now (after a change of the cvars). */
	void Refresh() { UpdateTimer = 0.f; bForce = true; }

	/** Whether it counts as dark now (night, twilight or visibility under 1500 m): full brightness, edge and apron lights on. */
	bool IsDark() const { return bDark; }

private:
	enum class EKind : uint8 { Edge, Centre, EndRow, Displaced, Touchdown, Approach, ApproachSide, Flasher };

	struct FLamp
	{
		EKind Kind = EKind::Edge;
		/** The end it belongs to (end rows, displaced threshold, touchdown zone, approach): false = A, true = B. */
		bool bAtB = false;
		/** Edge and centreline: from A (cm). */
		float AlongCm = 0.f;
		int32 Index = 0;
	};

	struct FRunwayLights
	{
		FString EndA, EndB;
		FVector A = FVector::ZeroVector, B = FVector::ZeroVector;
		float LengthCm = 0.f;
		/** Per end (0 = A, 1 = B): its threshold in from the end (displaced), where a runway from it stops short of the far
		 * end (36R), and every how many centreline lights are lit going from it (27: every second one, 30 m) */
		float ThresholdCm[2] = { 0.f, 0.f };
		float StopShortCm[2] = { 0.f, 0.f };
		int32 CentreEvery[2] = { 1, 1 };
		TWeakObjectPtr<UInstancedStaticMeshComponent> Lamps;
		TArray<FLamp> Info;
		/** 0 off, 1 used from A towards B, -1 from B. */
		int32 Direction = 0;
		bool bLanding = false;
		float Dim = -1.f;
		int32 NumFlashers = 0;
	};

	struct FPapiUnit
	{
		int32 Runway = 0;
		bool bAtB = false;
		FVector Location = FVector::ZeroVector;
		/** Outwards from the threshold, along the final. */
		FVector2D Final = FVector2D::ZeroVector;
		float AngleDeg = 3.f;
		/** 0 off, 1 white, 2 red, 3 dim white, 4 dim red. */
		int32 Shown = -1;
	};

	void Build();
	void BuildRunway(const FTaxiGraphRunway& Runway);
	void BuildTaxiwayEdges();
	void BuildTaxiwayCentre();
	void BuildHoldingLights();
	void UpdateStopBars();
	void BuildApronLights();
	void FixTowerScreens();
	UInstancedStaticMeshComponent* NewLamps(const TCHAR* Name);
	FVector OnGround(const FVector2D& Where, double FallbackZ, double LiftCm) const;

	void UpdateRunways();
	void ApplyRunway(FRunwayLights& Runway);
	void UpdatePapi();
	ATrafficDirector* FindDirector();

public:
	/** The lighting of a runway end as built (eAIP EHAM AD 2.14), for the tests: "ALS 900 CAT, TDZ, PAPI L 3.0, DTHR 244, CL 15, edge 60". */
	static FString DescribeEnd(const FString& End, float LengthCm = 330000.f);

private:

	UPROPERTY(Transient)
	TObjectPtr<AActor> LightsActor;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMesh> LampMesh;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> PapiLamps;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> EdgeLamps;

	/** Green taxiway centreline lights (green and yellow on the runway exits). */
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> CentreLamps;

	/** Red stop bars across the taxiway at the runway-holding points, in the pavement. */
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> BarLamps;

	/** Runway guard lights: two yellow lamps beside each holding point that flash by turns. */
	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> GuardLamps;

	struct FHoldBar
	{
		FVector2D Where = FVector2D::ZeroVector;
		int32 First = 0;
		int32 Num = 0;
		bool bLit = false;
		/** Lit day and night, in any visibility (eAIP AD 2.9: the NO ENTRY taxiways E1, G3, W6, N9 and the runway crossings). */
		bool bH24 = false;
		/** Seconds it stays off after an aircraft was let over it. */
		float OffFor = 0.f;
	};
	TArray<FHoldBar> HoldBars;
	TMap<TWeakObjectPtr<AActor>, FVector> AircraftWas;
	int32 BarsDropped = 0;

	UPROPERTY(Transient)
	TObjectPtr<UInstancedStaticMeshComponent> MastLamps;

	UPROPERTY(Transient)
	TArray<TObjectPtr<USpotLightComponent>> Floodlights;

	/** The lamp posts along roads and car parks (DA_Masts kind 1): every one glows, the nearest to the camera also light the ground. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<USpotLightComponent>> PostLights;

	void UpdatePostLights();
	void LightNearest(const TArray<TObjectPtr<USpotLightComponent>>& Lights, int32 Count, const FVector& Eye, bool bByHeight);
	float PostTimer = 0.f;
	int32 MastsFromMap = 0;
	int32 HighwayMasts = 0;

	TArray<FRunwayLights> Runways;
	TArray<FPapiUnit> Papis;
	TWeakObjectPtr<ATrafficDirector> Director;
	float UpdateTimer = 0.f;
	float PapiTimer = 0.f;
	bool bBuilt = false;
	bool bDark = false;
	/** Visibility under 1500 m (eAIP: the stop bars of the runway in use). */
	bool bLowVisibility = false;
	bool bForce = true;
	int32 ScreensFixed = 0;
	int32 LastApronSetting = -1;
};
