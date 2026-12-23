#include "StereoSkyCaptureGuard.h"
#include "ATCUnits.h"
#include "Components/SkyLightComponent.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "StereoRendering.h"
#include "UObject/UObjectIterator.h"

namespace
{
	TAutoConsoleVariable<int32> CVarStereoSkyCapture(TEXT("atc.StereoSkyCapture"), 1,
		TEXT("1 (default): while stereo renders (headset, -emulatestereo) sky lights are captured when the light changes instead of in real time, ")
		TEXT("because the engine's real-time capture frees the stereo culling volume too early (UE 5.6.1, crash); 0: keep real time; 2: also in mono (to compare the look)"));
}

bool UStereoSkyCaptureGuard::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UStereoSkyCaptureGuard::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UStereoSkyCaptureGuard, STATGROUP_Tickables);
}

bool UStereoSkyCaptureGuard::ShouldAvoidRealTimeCapture()
{
	const int32 Mode = CVarStereoSkyCapture.GetValueOnGameThread();
	const bool bStereo = GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
	return Mode == 2 || (Mode != 0 && bStereo);
}

void UStereoSkyCaptureGuard::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	// Before the first frame of play renders: emulated stereo is on from the start, a headset can start later (Tick)
	Update();
}

void UStereoSkyCaptureGuard::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	SinceCheck += DeltaTime;
	if (SinceCheck >= 0.25f)
	{
		SinceCheck = 0.f;
		Update();
	}
}

void UStereoSkyCaptureGuard::Update()
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	if (ShouldAvoidRealTimeCapture())
	{
		for (TObjectIterator<USkyLightComponent> It; It; ++It)
		{
			USkyLightComponent* Sky = *It;
			if (Sky->GetWorld() == World && Sky->bRealTimeCapture && !Sky->IsTemplate())
			{
				// SetRealTimeCaptureEnabled also marks the capture dirty: the next end of frame captures it once
				Sky->SetRealTimeCaptureEnabled(false);
				Switched.AddUnique(Sky);
				UE_LOG(LogATC, Display, TEXT("Sky light %s: real-time capture off while stereo renders (atc.StereoSkyCapture), captured when the light changes"),
					*GetNameSafe(Sky->GetOwner()));
			}
		}
	}
	else if (Switched.Num() > 0)
	{
		for (const TWeakObjectPtr<USkyLightComponent>& Sky : Switched)
		{
			if (Sky.IsValid())
			{
				Sky->SetRealTimeCaptureEnabled(true);
			}
		}
		UE_LOG(LogATC, Display, TEXT("Sky light: real-time capture on again (%d)"), Switched.Num());
		Switched.Reset();
	}
}
