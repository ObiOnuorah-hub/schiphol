#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "StereoSkyCaptureGuard.generated.h"

class USkyLightComponent;

/**
 * Phase 4 (23-12-2026): keeps the engine's real-time sky light capture off while stereo renders.
 *
 * FScene::AllocateAndCaptureFrameSkyEnvMap (UE 5.6.1) copies the main view with CreateSnapshot, a memcpy, so the copy
 * holds the view's TSharedPtr StereoCullingFrustum without a reference, and then calls UpdateProjectionMatrix on the
 * copy, which sets that pointer to null: every frame one reference is released too many. In mono the pointer is empty;
 * with instanced stereo it holds the culling volume of both eyes, which is then freed while the view still culls with
 * it. In emulated stereo EHAM crashed within a minute (8 of 8 runs at full load, 0 of 3 with sky lighting off).
 *
 * While stereo renders, every sky light with real-time capture is switched to a normal capture (captured again when the
 * light changes, see ULightingRigComponent) and switched back when stereo ends. atc.StereoSkyCapture 0 turns this off,
 * 2 does it in mono too (to compare the look). No engine change: the engine is not modified.
 */
UCLASS()
class ATCENVIRONMENT_API UStereoSkyCaptureGuard : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Tick(float DeltaTime) override;
	virtual TStatId GetStatId() const override;

	/** 1 while stereo renders (atc.StereoSkyCapture 1), always with 2, never with 0. */
	static bool ShouldAvoidRealTimeCapture();

	/** Sky lights switched off from real-time capture by this guard. */
	int32 GetSwitchedCount() const { return Switched.Num(); }

	/** Checks the world's sky lights now (also every quarter second while playing). */
	void Update();

private:
	TArray<TWeakObjectPtr<USkyLightComponent>> Switched;
	float SinceCheck = 0.f;
};
