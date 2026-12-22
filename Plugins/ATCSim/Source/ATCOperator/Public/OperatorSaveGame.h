#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "ATCOperatorTypes.h"
#include "OperatorSaveGame.generated.h"

/**
 * A saved exercise (F11, the panel's Save/Load): the scenario as set up, the weather and time, the runway setting and the
 * mode. Versioned: an older file is read and brought up to date, a newer one is refused (it was made by a later build).
 * Saved/SaveGames/ATCOperator_<name>.sav
 */
UCLASS()
class ATCOPERATOR_API UOperatorSaveGame : public USaveGame
{
	GENERATED_BODY()

public:
	/** 1: 22-12-2026, the first. Raise it when a field changes meaning, and bring older files up to date in Upgrade. */
	static constexpr int32 CurrentVersion = 1;

	UPROPERTY()
	int32 Version = CurrentVersion;

	UPROPERTY()
	FString Name;

	UPROPERTY()
	FDateTime SavedAt;

	UPROPERTY()
	FOperatorScenarioConfig Scenario;

	UPROPERTY()
	FOperatorWeatherSettings Weather;

	/** Whether the weather of this file is put back on load (else only the scenario). */
	UPROPERTY()
	bool bWithWeather = true;

	/** atc.Runways value (empty: the rotation), atc.PeakHour (-1/0/1), atc.RunwayRotationMinutes. */
	UPROPERTY()
	FString RunwayPreset;

	UPROPERTY()
	int32 PeakHour = -1;

	UPROPERTY()
	float RotationMinutes = 5.f;

	/** Runways closed at the time (both ways each). */
	UPROPERTY()
	TArray<FString> ClosedRunways;

	UPROPERTY()
	EOperatorMode Mode = EOperatorMode::Training;

	/** Older files up to CurrentVersion; false when it cannot be read (newer than this build). */
	bool Upgrade(FString& OutWhy);
};
