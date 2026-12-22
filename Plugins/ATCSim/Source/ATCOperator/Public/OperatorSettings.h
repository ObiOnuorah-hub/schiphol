#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "ATCOperatorTypes.h"
#include "OperatorSettings.generated.h"

/**
 * Project Settings > Plugins > ATC Operator (Config/DefaultGame.ini). The operator's keys can be changed here (or in the ini);
 * the panel's Settings section lists them and any conflict. Enhanced Input mappings are built from these at the start.
 */
UCLASS(Config = Game, DefaultConfig, meta = (DisplayName = "ATC Operator"))
class ATCOPERATOR_API UATCOperatorSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UATCOperatorSettings();

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	/** Every operator key. Empty in the ini: the defaults of the spec (F1-F11, CTRL+1..5/R/N/D, ALT+1..3). */
	UPROPERTY(Config, EditAnywhere, Category = "Keys")
	TArray<FOperatorKeyBinding> Bindings;

	/** The operator station is on (the panel, the keys). Off: nothing of it at all. */
	UPROPERTY(Config, EditAnywhere, Category = "Operator")
	bool bEnabled = true;

	/**
	 * With two or more monitors the panel opens in a window of its own on the second one (the operator's), the view of the
	 * game on the first. Off, or one monitor: the panel lies over the game view (F1 shows and hides it).
	 */
	UPROPERTY(Config, EditAnywhere, Category = "Operator")
	bool bOwnWindowOnSecondMonitor = true;

	/** The mode at the start: Training (no easter eggs) or Free. */
	UPROPERTY(Config, EditAnywhere, Category = "Operator")
	EOperatorMode StartMode = EOperatorMode::Training;

	/** How often the status bar and lists are refreshed while visible (s). Nothing is updated every frame. */
	UPROPERTY(Config, EditAnywhere, Category = "Operator", meta = (ClampMin = "0.1", ClampMax = "5"))
	float RefreshSeconds = 0.5f;

	/** Seconds a weather or time change takes (smooth, no aircraft are reset). */
	UPROPERTY(Config, EditAnywhere, Category = "Operator", meta = (ClampMin = "0", ClampMax = "120"))
	float TransitionSeconds = 20.f;

	/** Room to spare around the swept area of a pushback before it may start (cm). */
	UPROPERTY(Config, EditAnywhere, Category = "Operator", meta = (ClampMin = "0"))
	float PushbackClearanceCm = 300.f;

	/** The keys in use: Bindings, or the defaults when it is empty. */
	TArray<FOperatorKeyBinding> GetBindings() const;
};
