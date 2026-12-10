#include "WeatherSubsystem.h"
#include "ATCUnits.h"
#include "LightingRigComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "EngineUtils.h"

namespace
{
	TAutoConsoleVariable<float> CVarHaze(TEXT("atc.Haze"), 2.f,
		TEXT("Haze in the distance: 2 = a normal Dutch day (far buildings fade, no hard horizon), 1 = clear air, 0 = the map's own crisp air"));
}

TStatId UWeatherSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UWeatherSubsystem, STATGROUP_Tickables);
}

bool UWeatherSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

void UWeatherSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);
	ApplyHaze();
	CVarHaze->SetOnChangedCallback(FConsoleVariableDelegate::CreateWeakLambda(this, [this](IConsoleVariable*) { ApplyHaze(); }));
}

void UWeatherSubsystem::ApplyHaze()
{
	for (TObjectIterator<USkyAtmosphereComponent> It; It; ++It)
	{
		USkyAtmosphereComponent* Sky = *It;
		if (Sky->GetWorld() != GetWorld())
		{
			continue;
		}
		if (MapAerialScale < 0.f)
		{
			MapAerialScale = Sky->AerialPespectiveViewDistanceScale;
			MapMieScattering = Sky->MieScatteringScale;
		}
		// Unreal's earth: aerial perspective 1, Mie (haze droplets) 0.004; the EHAM map has 0.5 and 0.001 (crisp to 14 km)
		const float Haze = CVarHaze.GetValueOnGameThread();
		Sky->SetAerialPespectiveViewDistanceScale(Haze > 0.f ? Haze : MapAerialScale);
		Sky->SetMieScatteringScale(Haze > 0.f ? 0.004f * Haze : MapMieScattering);
		UE_LOG(LogATC, Display, TEXT("atc.Haze %.2f: aerial perspective %.2f, Mie %.4f"), Haze, Sky->AerialPespectiveViewDistanceScale, Sky->MieScatteringScale);
	}
}

void UWeatherSubsystem::SetWeather(UWeatherPresetData* Preset, float TransitionSeconds)
{
	if (Preset)
	{
		UE_LOG(LogATC, Display, TEXT("Weather -> %s (%s) in %.0f s"), *Preset->GetName(), *Preset->MetarExample, TransitionSeconds);
		SetWeatherState(Preset->State, TransitionSeconds);
	}
}

void UWeatherSubsystem::SetWeatherState(const FWeatherState& NewState, float TransitionSeconds)
{
	if (TransitionSeconds <= 0.f)
	{
		Current = NewState;
		bTransitioning = false;
		Push();
		NotifyChanged();
		return;
	}
	Start = Current;
	Target = NewState;
	Alpha = 0.f;
	Duration = TransitionSeconds;
	bTransitioning = true;
}

void UWeatherSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!bTransitioning)
	{
		return;
	}

	Alpha = FMath::Min(Alpha + DeltaTime / Duration, 1.f);
	Current = FWeatherState::Lerp(Start, Target, FMath::SmoothStep(0.f, 1.f, Alpha));
	Push();
	if (Alpha >= 1.f)
	{
		bTransitioning = false;
		NotifyChanged();
	}
}

void UWeatherSubsystem::RegisterRig(ULightingRigComponent* Rig)
{
	LightingRig = Rig;
	Push();
}

void UWeatherSubsystem::RegisterListener(UObject* Listener)
{
	if (Listener && Listener->Implements<UWeatherListener>())
	{
		Listeners.AddUnique(Listener);
	}
}

void UWeatherSubsystem::Push()
{
	if (ULightingRigComponent* Rig = LightingRig.Get())
	{
		Rig->SetWeather(Current);
	}
}

void UWeatherSubsystem::NotifyChanged()
{
	OnWeatherChanged.Broadcast(Current);
	for (const TWeakObjectPtr<UObject>& Listener : Listeners)
	{
		if (Listener.IsValid())
		{
			IWeatherListener::Execute_OnWeatherChanged(Listener.Get(), Current);
		}
	}
}
