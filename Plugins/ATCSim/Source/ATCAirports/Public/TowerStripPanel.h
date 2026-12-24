#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TowerStripPanel.generated.h"

class AATCAircraft;
class ATrafficDirector;
class UMaterialInstanceDynamic;
class UMotionControllerComponent;
class UStaticMeshComponent;
class UTextRenderComponent;
class UTexture2D;

/**
 * The strip display on the tower desk (user 30-11-2026: "a button in the tower to stop it, pressed with the VR
 * controller", then "clearances on the strips"). One strip for every aircraft the tower works: on final, at the gate
 * asking for its pushback, pushing back, taxiing, lined up. A strip shows callsign, type, from > to and its state, and
 * two buttons:
 *  - the clearance it waits for (PUSH, TAXI, CROSS, LINE UP, TAKE OFF, LAND): touch it and the controller gives it;
 *  - STOP while it moves on the ground: hold position at once; GO lets it taxi on.
 * Over the strips: AUTO (a simulated colleague gives the clearances, or the trainee does) and ALLES STOP.
 * Pressed by touching with the index fingertip of the VR hand. Laid over the strip screen of the tower desk
 * (ATC.SetupTowerPanels); faces +X, up is +Z.
 */
UCLASS(Blueprintable)
class ATCAIRPORTS_API ATowerStripPanel : public AActor
{
	GENERATED_BODY()

public:
	ATowerStripPanel();

	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;

	/** Strips on the panel; when more aircraft need one, the ones that wait for a clearance go first. */
	static constexpr int32 NumStrips = 8;
	/** Buttons: STOP of strip N is N, its clearance NumStrips + N; then ALLES STOP and AUTO. */
	static constexpr int32 FirstClearButton = NumStrips;
	static constexpr int32 AllButton = 2 * NumStrips;
	static constexpr int32 AutoButton = 2 * NumStrips + 1;
	static constexpr int32 NumButtons = 2 * NumStrips + 2;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TObjectPtr<UStaticMeshComponent> Panel;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TObjectPtr<UTextRenderComponent> Title;

	// Transient: always the ones the constructor made. A panel saved in a map with fewer strips (6, before 30-11-2026)
	// would otherwise load its old, shorter lists over them
	UPROPERTY(VisibleAnywhere, Transient, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UStaticMeshComponent>> StripFaces;

	UPROPERTY(VisibleAnywhere, Transient, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UTextRenderComponent>> StripTexts;

	UPROPERTY(VisibleAnywhere, Transient, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UStaticMeshComponent>> ButtonFaces;

	UPROPERTY(VisibleAnywhere, Transient, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UTextRenderComponent>> ButtonTexts;

	/** The screen it covers, in cm (the strip screen of the desk: 60 x 34). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float WidthCm = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float HeightCm = 34.f;

	/** Without a hand on the controller: the fingertip this far ahead of it, along its forward. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float FingerReachCm = 8.f;

	/** The fingertip lies this far past the last index bone of the VR hand (index_03). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float FingertipCm = 2.f;

	/** A button is pressed when the fingertip comes this close to its face (or into it). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float PressDistanceCm = 1.5f;

	/** Plain Play in VR starts standing at this desk (user 01-12-2026; atc.StartAtStrips). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips")
	bool bPlayerStartsHere = true;

	/** How far in front of the middle of the panel (along the floor) the player stands: just clear of the desk. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float StandBackCm = 55.f;

	/** The floor in front of the desk lies this far below the middle of the panel (EHAM runway 27 console: floor 93.0 m, desk top 93.74, panel 93.83). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float FloorBelowCm = 83.f;

	/** Where a player stands to work at this panel: the floor point StandBackCm in front of it, and the view (at the desk, out of the window). */
	void GetStandSpot(FVector& OutFloor, FRotator& OutView) const;

	/** Press a button (see NumStrips). False: nothing to press there now. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Strips")
	bool PressButton(int32 Index);

	/** The button a fingertip at this world point presses (INDEX_NONE = none). */
	int32 ButtonAtPoint(const FVector& Point) const;

	/** Middle of a button's face (world). */
	FVector GetButtonLocation(int32 Index) const;

	/** The aircraft on a strip (none = empty strip). */
	AATCAircraft* GetStripAircraft(int32 Index) const;

	/** What the clearance button of a strip says now (empty: nothing to clear). */
	FString GetClearLabel(int32 Index) const;

	/** Fills the strips: who keeps its strip keeps it (no strip moves under a finger), the next ones take the free ones. */
	void RefreshStrips();

	/**
	 * Where the index fingertip of a VR hand is: the hand mesh on that motion controller (MannyXR, bones index_02 and
	 * index_03 of that side) or, without one, FingerReachCm ahead of the controller. OutBase: the finger's middle joint.
	 */
	bool FindFingertip(const UMotionControllerComponent* Controller, int32 Hand, FVector& OutBase, FVector& OutTip) const;

	/** Stop one aircraft from the tower or let it go, with the radio call. Returns its new state (held or not). */
	static bool ToggleHold(AATCAircraft* Aircraft);

	/** Stop every aircraft that moves on the ground, or let every held one go, with one radio call. Returns how many. */
	static int32 HoldAll(UWorld* World, bool bHold);

	/** Is there an aircraft on the ground that moves and is not held (then ALL STOP stops; else it lets them go)? */
	static bool AnyMovingNotHeld(UWorld* World);

	/** The traffic director of the world (clearances, AUTO); nullptr without one. */
	static ATrafficDirector* FindDirector(UWorld* World);

private:
	void Layout();
	void UpdateLook();
	/** A text colour dimmed by day like the strips (DayDim). */
	FColor Dimmed(const FColor& Color) const;
	void TickTouch(float DeltaSeconds);
	void Buzz(int32 Hand);
	UTexture2D* ColorTexture(const FColor& Color);
	void SetColor(UMaterialInstanceDynamic* Material, const FColor& Color, float Brightness);

	/** Middles and sizes of the buttons in the actor's space: X = left-right (Y), Y = up (Z). */
	TArray<FVector2D> ButtonCenters;
	TArray<FVector2D> ButtonSizes;
	float ButtonFrontX = 0.f;

	TArray<TWeakObjectPtr<AATCAircraft>> Shown;
	/** Per hand (0 left, 1 right): the button its fingertip is at; a press needs the finger to come from outside every button. */
	int32 Touching[2] = { INDEX_NONE, INDEX_NONE };
	int32 Hovered = INDEX_NONE;
	int32 Flash = INDEX_NONE;
	float FlashSeconds = 0.f;
	float RefreshSeconds = 0.f;
	/** Brightness by daylight (atc.StripPanelDay): 1 at night. */
	float DayDim = 1.f;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PanelMaterial;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> StripMaterials;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> ButtonMaterials;

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UTexture2D>> ColorTextures;
};
