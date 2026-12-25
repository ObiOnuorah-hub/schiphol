#include "AirportSubsystem.h"
#include "AircraftIdentityComponent.h"
#include "AircraftSpawnPoint.h"
#include "AircraftSpawnSubsystem.h"
#include "AirportData.h"
#include "ATCAircraft.h"
#include "ATCScoreSubsystem.h"
#include "AircraftTypeData.h"
#include "ATCSimClockSubsystem.h"
#include "ATCSimSettings.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "LightingRigComponent.h"
#include "ScenarioData.h"
#include "TimeOfDaySubsystem.h"
#include "TowerStripPanel.h"
#include "TrafficDirector.h"
#include "TrafficMixData.h"
#include "TrafficSubsystem.h"
#include "WeatherSubsystem.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "Engine/PostProcessVolume.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimInstance.h"
#include "Animation/AnimationAsset.h"
#include "EngineUtils.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "StereoRendering.h"
#include "IXRTrackingSystem.h"
#include "TimerManager.h"
#include "UObject/UObjectGlobals.h"
#include "WorldPartition/DataLayer/DataLayerAsset.h"
#include "WorldPartition/DataLayer/DataLayerInstance.h"
#include "WorldPartition/DataLayer/DataLayerManager.h"

namespace
{
	bool IsVRActive()
	{
		return GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
	}

	/**
	 * A headset tracks the head from the floor, so in VR the pawn stands on the floor. Stereo without a headset
	 * (-emulatestereo, for measuring) has no head: it gets the eye height like a desktop view. Phase 4: the stereo
	 * measurements otherwise looked from the floor, half at the carpet
	 */
	bool HasTrackedHead()
	{
		return GEngine && GEngine->XRSystem.IsValid() && GEngine->XRSystem->IsHeadTrackingAllowed();
	}

	TAutoConsoleVariable<int32> CVarRenderProfile(TEXT("atc.RenderProfile"), 0,
		TEXT("Render profile when a map starts playing and at scenario start: 0 = VR when a headset (or stereo) is active, 1 = always desktop, 2 = always VR (to measure on a monitor)"));

	TAutoConsoleVariable<int32> CVarVRQuality(TEXT("atc.VRQuality"), 1,
		TEXT("VR render profile (Phase 4): 0 = HIGH, 1 = BALANCED (default), 2 = PERFORMANCE; applied with the render profile (ATC.Quality changes it now)"));

	TAutoConsoleVariable<int32> CVarStartAtStrips(TEXT("atc.StartAtStrips"), 1,
		TEXT("Plain Play starts at the desk with the strip panel (console of runway 27) instead of the airport's PlayTower: 0 = never, 1 = in VR, 2 = always"));
}

void UAirportSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	MapLoadedHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddUObject(this, &UAirportSubsystem::HandleMapLoaded);
	ActorsInitializedHandle = FWorldDelegates::OnWorldInitializedActors.AddUObject(this, &UAirportSubsystem::HandleActorsInitialized);
	ViewportResizedHandle = FViewport::ViewportResizedEvent.AddUObject(this, &UAirportSubsystem::HandleViewportResized);
}

void UAirportSubsystem::Deinitialize()
{
	FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(MapLoadedHandle);
	FWorldDelegates::OnWorldInitializedActors.Remove(ActorsInitializedHandle);
	FViewport::ViewportResizedEvent.Remove(ViewportResizedHandle);
	Super::Deinitialize();
}

void UAirportSubsystem::StartScenario(UScenarioData* Scenario)
{
	if (!Scenario)
	{
		return;
	}

	UWorld* World = GetGameInstance()->GetWorld();
	const UAirportData* Airport = Scenario->Airport.LoadSynchronous();
	const FString MapPackage = Airport ? Airport->Map.ToSoftObjectPath().GetLongPackageName() : FString();
	const bool bMapLoaded = World && (MapPackage.IsEmpty() || UWorld::RemovePIEPrefix(World->GetOutermost()->GetName()) == MapPackage);

	if (bMapLoaded)
	{
		ApplyScenario(World, Scenario);
		return;
	}

	// Different airport: open its map first, HandleMapLoaded continues
	UE_LOG(LogATC, Display, TEXT("Scenario %s: opening %s"), *Scenario->GetName(), *MapPackage);
	PendingScenario = Scenario;
	if (APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr)
	{
		if (Controller->PlayerCameraManager)
		{
			Controller->PlayerCameraManager->StartCameraFade(0.f, 1.f, 0.3f, FLinearColor::Black, false, true);
		}
	}
	UGameplayStatics::OpenLevelBySoftObjectPtr(World, Airport->Map);
}

void UAirportSubsystem::HandleMapLoaded(UWorld* World)
{
	if (PendingScenario && World && World->IsGameWorld())
	{
		UScenarioData* Scenario = PendingScenario;
		PendingScenario = nullptr;
		ApplyScenario(World, Scenario);
	}
}

void UAirportSubsystem::HandleActorsInitialized(const FActorsInitializedParams& Params)
{
	UWorld* World = Params.World;
	if (!World || !World->IsGameWorld() || World->GetGameInstance() != GetGameInstance())
	{
		return;
	}
	// Before the first frame, also without a scenario: the EHAM map's screen space GI breaks in stereo (an engine ensure about
	// one AO texture per view, then now and then a crash in a render task)
	ApplyRenderProfile();
	// Which way is north: the departures turn towards their destinations
	const UAirportData* MapAirport = UAirportData::FindForWorld(World);
	if (UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>(); Traffic && MapAirport)
	{
		Traffic->NorthYawDeg = MapAirport->NorthOffsetDeg;
	}
	// A moment after BeginPlay: a follow camera in the map (the EHAM spline aircraft) takes the view on its first tick
	FTimerHandle Handle;
	World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateUObject(this, &UAirportSubsystem::ApplyPlayTower, TWeakObjectPtr<UWorld>(World), 0), 0.2f, false);
	FTimerHandle StillHandle;
	World->GetTimerManager().SetTimer(StillHandle, FTimerDelegate::CreateStatic(&UAirportSubsystem::RenderStillMeshesStatic, TWeakObjectPtr<UWorld>(World)), 0.1f, false);
}

void UAirportSubsystem::RenderStillMeshesStatic(TWeakObjectPtr<UWorld> WeakWorld)
{
	// Skeletal meshes without animation (the map's parked aircraft) were skinned again for every view and every camera
	// picture: 1.4 ms GPU a frame, and 1.8 ms animation on the game thread while in view (18-11-2026). In their rest pose
	// they look the same
	UWorld* World = WeakWorld.Get();
	if (!World)
	{
		return;
	}
	int32 Still = 0;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		if (Cast<APawn>(*It))
		{
			continue;   // the player's hands and anything that moves by itself
		}
		TInlineComponentArray<USkeletalMeshComponent*> Meshes(*It);
		for (USkeletalMeshComponent* Mesh : Meshes)
		{
			const EAnimationMode::Type Mode = Mesh->GetAnimationMode();
			const bool bAnimated = (Mode == EAnimationMode::AnimationBlueprint && Mesh->AnimClass)
				|| (Mode == EAnimationMode::AnimationSingleNode && Mesh->AnimationData.AnimToPlay)
				|| Mesh->GetAnimInstance() != nullptr;
			if (bAnimated || Mesh->bRenderStatic)
			{
				continue;
			}
			Mesh->SetRenderStatic(true);
			Mesh->SetComponentTickEnabled(false);
			++Still;
		}
	}
	UE_LOG(LogATC, Display, TEXT("%d skeletal meshes without animation drawn in their rest pose (no skinning every frame)"), Still);
}

void UAirportSubsystem::ApplyPlayTower(TWeakObjectPtr<UWorld> WeakWorld, int32 Attempt)
{
	// A scenario puts the player in its own tower
	UWorld* World = WeakWorld.Get();
	if (!World || AppliedWorld == World || PendingScenario)
	{
		return;
	}
	UAirportData* Airport = UAirportData::FindForWorld(World);
	if (!Airport || !Airport->PlayTower.IsValid())
	{
		return;
	}
	// Play in the editor can take a few seconds before the game mode has spawned the player's pawn
	const APlayerController* Controller = World->GetFirstPlayerController();
	if ((!Controller || !Controller->GetPawn()) && Attempt < 600)
	{
		World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &UAirportSubsystem::ApplyPlayTower, WeakWorld, Attempt + 1));
		return;
	}
	ActiveAirport = Airport;
	GoToTower(Airport->PlayTower);
	UE_LOG(LogATC, Display, TEXT("Play without a scenario: %s, %s"), *Airport->ICAO.ToString(), *Airport->PlayTower.ToString());

	// In VR the trainee starts at the desk with the strips, looking out at runway 27 (user 01-12-2026). The floor there is
	// 0.5 m higher than at the PlayTower: VR puts the pawn on that floor, a desktop view puts its camera at eye height above it
	const int32 AtStrips = CVarStartAtStrips.GetValueOnGameThread();
	const FTowerPosition* Tower = Airport->FindTower(Airport->PlayTower);
	APlayerController* PlayerController = World->GetFirstPlayerController();
	APawn* Pawn = PlayerController ? PlayerController->GetPawn() : nullptr;
	for (TActorIterator<ATowerStripPanel> It(World); It && Tower && Pawn && (AtStrips == 2 || (AtStrips == 1 && IsVRActive())); ++It)
	{
		if (It->bPlayerStartsHere)
		{
			FVector Floor;
			FRotator View;
			It->GetStandSpot(Floor, View);
			if (!IsVRActive() || !HasTrackedHead())
			{
				const UCameraComponent* Camera = Pawn->FindComponentByClass<UCameraComponent>();
				const double CameraAbovePawn = Camera ? Camera->GetComponentLocation().Z - Pawn->GetActorLocation().Z : Pawn->BaseEyeHeight;
				Floor.Z += Tower->EyeHeightM * ATCUnits::MetersToCm - CameraAbovePawn;
			}
			Pawn->SetActorLocationAndRotation(Floor, FRotator(0.0, View.Yaw, 0.0), false, nullptr, ETeleportType::TeleportPhysics);
			PlayerController->SetControlRotation(View);
			UE_LOG(LogATC, Display, TEXT("Play starts at the strips of %s (%.1f, %.1f m, yaw %.0f)"), *It->GetActorNameOrLabel(), Floor.X / 100.0, Floor.Y / 100.0, View.Yaw);
			break;
		}
	}
}

void UAirportSubsystem::ApplyScenario(UWorld* World, UScenarioData* Scenario)
{
	if (!World || !Scenario || AppliedWorld == World)
	{
		return;
	}
	AppliedWorld = World;
	ActiveScenario = Scenario;
	ActiveAirport = Scenario->Airport.LoadSynchronous();
	// A new exercise: the score counts from here
	if (UATCScoreSubsystem* Score = World->GetSubsystem<UATCScoreSubsystem>())
	{
		Score->ResetScore();
	}

	// An imported airport map has its own sun, sky and fog but no rig: one is added now, so plain Play keeps the map's
	// own look and the scenario takes over the lighting
	if (UWeatherSubsystem* WeatherSystem = World->GetSubsystem<UWeatherSubsystem>(); WeatherSystem && !WeatherSystem->HasRig())
	{
		FActorSpawnParameters Params;
		Params.ObjectFlags |= RF_Transient;
		World->SpawnActor<AEnvironmentRig>(AEnvironmentRig::StaticClass(), FTransform::Identity, Params);
		UE_LOG(LogATC, Display, TEXT("Scenario %s: environment rig added to the map"), *Scenario->GetName());
	}

	// Clock, sun and weather right away, so the first frame already looks right
	if (UATCSimClockSubsystem* Clock = World->GetSubsystem<UATCSimClockSubsystem>())
	{
		Clock->SetTimeScale(Scenario->TimeScale);
		Clock->SetSimTimeUTC(Scenario->StartTimeUTC);
	}
	if (UTimeOfDaySubsystem* TimeOfDay = World->GetSubsystem<UTimeOfDaySubsystem>(); TimeOfDay && ActiveAirport)
	{
		TimeOfDay->SetLocation(ActiveAirport->Latitude, ActiveAirport->Longitude, ActiveAirport->NorthOffsetDeg);
	}
	UWeatherPresetData* Weather = !Scenario->Weather.IsNull() ? Scenario->Weather.LoadSynchronous()
		: ActiveAirport ? ActiveAirport->DefaultWeather.LoadSynchronous() : nullptr;
	if (UWeatherSubsystem* WeatherSystem = World->GetSubsystem<UWeatherSubsystem>(); WeatherSystem && Weather)
	{
		WeatherSystem->SetWeather(Weather, 0.f);
	}

	if (UDataLayerManager* Layers = UDataLayerManager::GetDataLayerManager(World))
	{
		for (const TSoftObjectPtr<UDataLayerAsset>& LayerAsset : Scenario->ActiveDataLayers)
		{
			if (const UDataLayerInstance* Instance = Layers->GetDataLayerInstanceFromAsset(LayerAsset.LoadSynchronous()))
			{
				Layers->SetDataLayerInstanceRuntimeState(Instance, EDataLayerRuntimeState::Activated);
			}
		}
	}

	ApplyRenderProfile();

	// Tower view and traffic next frame: by then every stand and route has registered itself in BeginPlay
	World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &UAirportSubsystem::ApplyDeferred, TWeakObjectPtr<UWorld>(World), 0));
}

void UAirportSubsystem::ApplyDeferred(TWeakObjectPtr<UWorld> WeakWorld, int32 Attempt)
{
	UWorld* World = WeakWorld.Get();
	if (!World || !ActiveScenario)
	{
		return;
	}

	const APlayerController* Controller = World->GetFirstPlayerController();
	if ((!Controller || !Controller->GetPawn()) && Attempt < 600)
	{
		World->GetTimerManager().SetTimerForNextTick(FTimerDelegate::CreateUObject(this, &UAirportSubsystem::ApplyDeferred, WeakWorld, Attempt + 1));
		return;
	}

	GoToTower(ActiveScenario->TowerPosition);

	UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
	if (Traffic)
	{
		// The map's traffic director may already run from plain Play: a scenario with its own traffic starts at an empty airport
		if (!ActiveScenario->bStartTrafficDirector)
		{
			bool bStopped = false;
			for (TActorIterator<ATrafficDirector> It(World); It; ++It)
			{
				bStopped |= It->IsRunning();
				It->StopTraffic();
			}
			UAircraftSpawnSubsystem* Spawner = World->GetSubsystem<UAircraftSpawnSubsystem>();
			if (bStopped && Spawner)
			{
				TArray<FName> Callsigns = Spawner->GetQueuedCallsigns();
				for (AActor* Actor : Traffic->GetAllAircraft())
				{
					Callsigns.Add(IAircraftInfo::Execute_GetCallsign(Actor));
				}
				for (const FName& Callsign : Callsigns)
				{
					Spawner->Despawn(Callsign);
				}
			}
		}

		for (const FScenarioAircraft& Entry : ActiveScenario->Aircraft)
		{
			if (AATCAircraft* Aircraft = Traffic->SpawnAircraft(Entry.AircraftClass.LoadSynchronous(), Entry.Type.LoadSynchronous(), Entry.Callsign,
				Entry.Stand, Entry.TaxiRoute, Entry.bAutoTaxiAfterPushback))
			{
				Aircraft->Identity->bRemoveAtRouteEnd = Entry.bRemoveAtRouteEnd;
			}
		}
		ScheduleSpawns(World);
		if (ActiveScenario->bStartTrafficDirector)
		{
			for (TActorIterator<ATrafficDirector> It(World); It; ++It)
			{
				It->bAutoClearances = ActiveScenario->bAutoClearances;
				if (ActiveScenario->ArrivalsPerHour >= 0.f)
				{
					It->ArrivalsPerHour = ActiveScenario->ArrivalsPerHour;
				}
				if (!It->IsRunning())
				{
					It->StartTraffic();
				}
			}
		}

		for (const FScenarioEvent& Event : ActiveScenario->Events)
		{
			const TWeakObjectPtr<UTrafficSubsystem> WeakTraffic(Traffic);
			auto Fire = [WeakTraffic, Event]()
			{
				if (UTrafficSubsystem* Target = WeakTraffic.Get())
				{
					Target->SendCommand(Event.Callsign, Event.Command, Event.Parameter);
				}
			};
			if (Event.TimeOffsetSeconds <= 0.f)
			{
				Fire();
			}
			else
			{
				FTimerHandle Handle;
				World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, Fire), Event.TimeOffsetSeconds, false);
			}
		}
	}

	UE_LOG(LogATC, Display, TEXT("Scenario %s started: %s, %s, %d aircraft, %d events, %d spawns"), *ActiveScenario->GetName(),
		ActiveAirport ? *ActiveAirport->ICAO.ToString() : TEXT("no airport"), *ActiveScenario->TowerPosition.ToString(),
		ActiveScenario->Aircraft.Num(), ActiveScenario->Events.Num(), ActiveScenario->Spawns.Num());
	OnScenarioStarted.Broadcast(ActiveScenario);
}

namespace
{
	/** KLM1001 + 2 = KLM1003: the trailing number counts up; without a number, -2, -3 is added. */
	FName NthCallsign(FName First, int32 Index)
	{
		if (First.IsNone() || Index == 0)
		{
			return First;
		}
		const FString Text = First.ToString();
		int32 Split = Text.Len();
		while (Split > 0 && FChar::IsDigit(Text[Split - 1]))
		{
			--Split;
		}
		if (Split == Text.Len())
		{
			return FName(*FString::Printf(TEXT("%s-%d"), *Text, Index + 1));
		}
		return FName(*FString::Printf(TEXT("%s%d"), *Text.Left(Split), FCString::Atoi(*Text.Mid(Split)) + Index));
	}
}

void UAirportSubsystem::ScheduleSpawns(UWorld* World)
{
	for (const FScenarioSpawn& Spawn : ActiveScenario->Spawns)
	{
		for (int32 Index = 0; Index < FMath::Max(Spawn.Count, 1); ++Index)
		{
			const TWeakObjectPtr<UWorld> WeakWorld(World);
			auto Fire = [WeakWorld, Spawn, Index]()
			{
				UWorld* Target = WeakWorld.Get();
				UAircraftSpawnSubsystem* Spawner = Target ? Target->GetSubsystem<UAircraftSpawnSubsystem>() : nullptr;
				if (!Spawner)
				{
					return;
				}
				FAircraftSpawnRequest Request;
				if (Spawn.SpawnPoint.IsValid())
				{
					const AAircraftSpawnPoint* Point = Spawner->FindSpawnPoint(Spawn.SpawnPoint);
					if (!Point)
					{
						UE_LOG(LogATC, Warning, TEXT("Scenario spawn: spawn point %s not in this map."), *Spawn.SpawnPoint.ToString());
						return;
					}
					Request = Point->MakeRequest();
				}
				else
				{
					Request.RouteTag = Spawn.Route;
					Request.StartDistanceM = Spawn.StartDistanceM;
					Request.EndStop = Spawn.EndStop;
				}
				Request.Callsign = NthCallsign(Spawn.Callsign, Index);
				if (!Spawn.Type.IsNull())
				{
					Request.Type = Spawn.Type.LoadSynchronous();
				}
				if (!Spawn.TrafficMix.IsNull())
				{
					Request.TrafficMix = Spawn.TrafficMix.LoadSynchronous();
				}
				Spawner->RequestSpawn(Request);
			};
			const float Delay = Spawn.TimeOffsetSeconds + Index * Spawn.IntervalSeconds;
			if (Delay <= 0.f)
			{
				Fire();
			}
			else
			{
				FTimerHandle Handle;
				World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, Fire), Delay, false);
			}
		}
	}
}

bool UAirportSubsystem::GoToTower(FGameplayTag TowerTag)
{
	UWorld* World = GetGameInstance()->GetWorld();
	const FTowerPosition* Tower = ActiveAirport ? ActiveAirport->FindTower(TowerTag) : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
	if (!Tower || !Pawn)
	{
		UE_LOG(LogATC, Warning, TEXT("GoToTower %s: %s."), *TowerTag.ToString(), !Tower ? TEXT("no such tower position at this airport")
			: Controller ? TEXT("the player controller has no pawn") : TEXT("no player controller"));
		return false;
	}

	// VR tracks the real head height from the floor; a desktop view gets the eye height
	FVector Location = Tower->Transform.GetLocation();
	if (!IsVRActive() || !HasTrackedHead())
	{
		Location.Z += Tower->EyeHeightM * ATCUnits::MetersToCm - Pawn->BaseEyeHeight;
	}
	const FRotator View = Tower->Transform.Rotator();
	Pawn->SetActorLocationAndRotation(Location, FRotator(0.f, View.Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
	Controller->SetControlRotation(View);
	// A follow camera in the map (the EHAM spline aircraft) may have taken the view: the tower is the player's own eye
	if (Controller->GetViewTarget() != Pawn)
	{
		Controller->SetViewTarget(Pawn);
	}
	if (Controller->PlayerCameraManager)
	{
		Controller->PlayerCameraManager->UnlockFOV();
		Controller->PlayerCameraManager->StartCameraFade(1.f, 0.f, 0.75f, FLinearColor::Black);
	}
	return true;
}

void UAirportSubsystem::ApplyRenderProfile()
{
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	const int32 Mode = CVarRenderProfile.GetValueOnGameThread();
	const bool bVR = Mode == 2 || (Mode == 0 && IsVRActive());
	const int32 Quality = FMath::Clamp(CVarVRQuality.GetValueOnGameThread(), 0, 2);
	auto Apply = [](const TMap<FString, FString>& Profile)
	{
		for (const TPair<FString, FString>& Pair : Profile)
		{
			if (IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(*Pair.Key))
			{
				Variable->Set(*Pair.Value, ECVF_SetByCode);
			}
		}
	};
	Apply(bVR ? Settings->VRProfile : Settings->DesktopProfile);
	if (bVR && Quality != 1)
	{
		Apply(Quality == 0 ? Settings->VRHighProfile : Settings->VRPerformanceProfile);
	}
	bDesktopProfile = !bVR;
	if (bDesktopProfile)
	{
		ApplyDesktopScreenPercentage();
	}
	RenderProfileName = !bVR ? FString(TEXT("DESKTOP HIGH")) : Quality == 0 ? FString(TEXT("VR HIGH")) : Quality == 2 ? FString(TEXT("VR PERFORMANCE")) : FString(TEXT("VR BALANCED"));
	// A post process volume can choose its own GI and reflections (the EHAM map turns on screen space GI there):
	// that wins over the console variables, so in VR those overrides are switched off too
	int32 Overrides = 0;
	if (bVR && GetGameInstance()->GetWorld())
	{
		for (TActorIterator<APostProcessVolume> It(GetGameInstance()->GetWorld()); It; ++It)
		{
			FPostProcessSettings& Post = It->Settings;
			if (Post.bOverride_DynamicGlobalIlluminationMethod && Post.DynamicGlobalIlluminationMethod != EDynamicGlobalIlluminationMethod::None)
			{
				Post.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::None;
				++Overrides;
			}
			if (Post.bOverride_ReflectionMethod && Post.ReflectionMethod != EReflectionMethod::None)
			{
				Post.ReflectionMethod = EReflectionMethod::None;
				++Overrides;
			}
		}
	}
	UE_LOG(LogATC, Display, TEXT("Render profile: %s (%s, %d post process overrides switched off)"), bVR ? TEXT("VR") : TEXT("desktop"), *RenderProfileName, Overrides);
}

float UAirportSubsystem::EvenScreenPercentage(int32 Width, int32 Height, float Target)
{
	// Even as it is (the engine's sum: size * fraction in float, rounded up): keep it
	const float Fraction = Target / 100.f;
	if (Width > 0 && Height > 0 && Target > 0.f && FMath::CeilToInt(Width * Fraction) % 2 == 0 && FMath::CeilToInt(Height * Fraction) % 2 == 0)
	{
		return Target;
	}
	float Best = 0.f;
	for (int32 Sixteenths = 8; Sixteenths <= 16; ++Sixteenths)
	{
		// Width * n / 16 a whole, even number: Width * n a multiple of 32
		if (Width <= 0 || Height <= 0 || (Width * Sixteenths) % 32 != 0 || (Height * Sixteenths) % 32 != 0)
		{
			continue;
		}
		const float Percent = 6.25f * Sixteenths;
		if (Best <= 0.f || FMath::Abs(Percent - Target) <= FMath::Abs(Best - Target))
		{
			Best = Percent;
		}
	}
	return Best;
}

void UAirportSubsystem::ApplyDesktopScreenPercentage()
{
	const UGameViewportClient* Client = GetGameInstance() ? GetGameInstance()->GetGameViewportClient() : nullptr;
	const FIntPoint Size = Client && Client->Viewport ? Client->Viewport->GetSizeXY() : FIntPoint::ZeroValue;
	const FString* Wanted = GetDefault<UATCSimSettings>()->DesktopProfile.Find(TEXT("r.ScreenPercentage"));
	IConsoleVariable* Variable = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
	const float Percent = Wanted ? EvenScreenPercentage(Size.X, Size.Y, FCString::Atof(**Wanted)) : 0.f;
	if (Variable && Percent > 0.f && !FMath::IsNearlyEqual(Variable->GetFloat(), Percent))
	{
		Variable->Set(Percent, ECVF_SetByCode);
		UE_LOG(LogATC, Display, TEXT("Desktop screen percentage %.2f: the %dx%d window renders at %dx%d"), Percent, Size.X, Size.Y,
			FMath::RoundToInt(Size.X * Percent / 100.f), FMath::RoundToInt(Size.Y * Percent / 100.f));
	}
}

void UAirportSubsystem::HandleViewportResized(FViewport* Viewport, uint32 Unused)
{
	const UGameViewportClient* Client = GetGameInstance() ? GetGameInstance()->GetGameViewportClient() : nullptr;
	if (bDesktopProfile && Client && Viewport == Client->Viewport)
	{
		ApplyDesktopScreenPercentage();
	}
}

namespace
{
	FAutoConsoleCommandWithWorldAndArgs QualityCommand(TEXT("ATC.Quality"), TEXT("ATC.Quality <high|balanced|performance>: VR render profile now (atc.VRQuality); without a word: the profile in use"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UAirportSubsystem* Airports = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UAirportSubsystem>() : nullptr;
			if (!Airports)
			{
				return;
			}
			if (Args.Num() > 0)
			{
				const FString Word = Args[0].ToLower();
				const int32 Quality = Word.StartsWith(TEXT("h")) || Word == TEXT("0") ? 0 : Word.StartsWith(TEXT("p")) || Word == TEXT("2") ? 2 : 1;
				CVarVRQuality->Set(Quality, ECVF_SetByConsole);
				Airports->ApplyRenderProfile();
			}
			UE_LOG(LogATC, Display, TEXT("ATC.Quality: %s"), *Airports->GetRenderProfileName());
		}));
}

AScenarioStarter::AScenarioStarter()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
}

void AScenarioStarter::BeginPlay()
{
	Super::BeginPlay();

	UAirportSubsystem* Airports = GetGameInstance() ? GetGameInstance()->GetSubsystem<UAirportSubsystem>() : nullptr;
	if (Airports && Scenario && !Airports->PendingScenario)
	{
		Airports->ApplyScenario(GetWorld(), Scenario);
	}
}
