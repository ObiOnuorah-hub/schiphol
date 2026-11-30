#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "TowerStripPanel.generated.h"

class AATCAircraft;
class UMaterialInstanceDynamic;
class UStaticMeshComponent;
class UTextRenderComponent;
class UTexture2D;

/**
 * The strip display on the tower desk (user 30-11-2026: "a button in the tower to stop it, pressed with the VR
 * controller"). One strip for every aircraft that moves on the ground (in a pushback or taxiing): callsign, type, from
 * and to, speed, and a STOP button. Touch it with your hand (the VR controller) and Ground tells that aircraft to hold
 * position: it brakes at once and stands. Touch it again (GO) and it taxis on. The ALL STOP button stops or releases
 * every one of them. Laid over the strip screen of the tower desk (ATC.SetupTowerPanels); faces +X, up is +Z.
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

	/** Strips on the panel; more moving aircraft than this wait for a free strip. */
	static constexpr int32 NumStrips = 6;
	/** Button index of ALL STOP (the strips' buttons are 0 to NumStrips - 1, top first). */
	static constexpr int32 AllButton = NumStrips;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TObjectPtr<UStaticMeshComponent> Panel;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TObjectPtr<UTextRenderComponent> Title;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UStaticMeshComponent>> StripFaces;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UTextRenderComponent>> StripTexts;

	/** NumStrips + 1: the strips' buttons, then ALL STOP. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UStaticMeshComponent>> ButtonFaces;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "ATC|Strips")
	TArray<TObjectPtr<UTextRenderComponent>> ButtonTexts;

	/** The screen it covers, in cm (the strip screen of the desk: 60 x 34). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float WidthCm = 60.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float HeightCm = 34.f;

	/** The fingertip: this far ahead of a motion controller, along its forward. The whole stretch from the controller to it presses. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float FingerReachCm = 8.f;

	/** A button is pressed when the fingertip comes this close to its face (or into it). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "ATC|Strips", meta = (Units = "cm"))
	float PressDistanceCm = 1.5f;

	/** Press a button: a strip's (0 = top) stops or releases its aircraft, AllButton all of them. False: nothing to press there. */
	UFUNCTION(BlueprintCallable, Category = "ATC|Strips")
	bool PressButton(int32 Index);

	/** The button a fingertip at this world point presses (INDEX_NONE = none). */
	int32 ButtonAtPoint(const FVector& Point) const;

	/** Middle of a button's face (world). */
	FVector GetButtonLocation(int32 Index) const;

	/** The aircraft on a strip (none = empty strip). */
	AATCAircraft* GetStripAircraft(int32 Index) const;

	/** Fills the strips: who keeps its strip keeps it (no strip moves under a finger), the next ones take the free ones. */
	void RefreshStrips();

	/** Stop one aircraft from the tower or let it go, with the radio call. Returns its new state (held or not). */
	static bool ToggleHold(AATCAircraft* Aircraft);

	/** Stop every aircraft that moves on the ground, or let every held one go, with one radio call. Returns how many. */
	static int32 HoldAll(UWorld* World, bool bHold);

	/** Is there an aircraft on the ground that moves and is not held (then ALL STOP stops; else it lets them go)? */
	static bool AnyMovingNotHeld(UWorld* World);

private:
	void Layout();
	void UpdateLook();
	void TickTouch(float DeltaSeconds);
	void Buzz(int32 Hand);
	UTexture2D* ColorTexture(const FColor& Color);
	void SetColor(int32 Slot, bool bButton, const FColor& Color, float Brightness);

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

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> StripMaterials;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> ButtonMaterials;

	UPROPERTY(Transient)
	TMap<uint32, TObjectPtr<UTexture2D>> ColorTextures;
};
