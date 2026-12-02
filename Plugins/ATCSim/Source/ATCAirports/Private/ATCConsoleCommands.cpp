// Console commands: a minimal instructor interface and the tools used to test the building blocks.
// Type them in the console (~) during Play.

#include "AirportSubsystem.h"
#include "AircraftCommands.h"
#include "AircraftIdentityComponent.h"
#include "AircraftMovementComponent.h"
#include "AircraftSpawnPoint.h"
#include "AircraftSpawnSubsystem.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCScoreSubsystem.h"
#include "MonitorDisplay.h"
#include "RadioLogDisplay.h"
#include "RadioSubsystem.h"
#include "TrafficDirector.h"
#include "TowerStripPanel.h"
#include "ATCGameplayTags.h"
#include "ATCSimClockSubsystem.h"
#include "ATCUnits.h"
#include "EnvironmentTypes.h"
#include "GMICamera.h"
#include "GMICameraSubsystem.h"
#include "PTZControllerComponent.h"
#include "ScenarioData.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiRoute.h"
#include "TimeOfDaySubsystem.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "TrafficSubsystem.h"
#include "WeatherSubsystem.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "TimerManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameplayTagsManager.h"
#include "HAL/IConsoleManager.h"
#include "InputKeyEventArgs.h"
#include "Misc/Paths.h"
#include "UnrealClient.h"

namespace ATCCommands
{
	FGameplayTag Tag(const FString& Name)
	{
		return UGameplayTagsManager::Get().RequestGameplayTag(FName(*Name), false);
	}

	/** Loads an asset by full path or by short name from a default folder: "Mist" -> /Game/Environment/Weather/DA_Weather_Mist. */
	template<typename T>
	T* LoadByName(const FString& Name, const FString& Folder, const FString& Prefix)
	{
		if (Name.StartsWith(TEXT("/")))
		{
			return LoadObject<T>(nullptr, *Name);
		}
		const FString AssetName = Name.StartsWith(Prefix) ? Name : Prefix + Name;
		return LoadObject<T>(nullptr, *FString::Printf(TEXT("%s/%s.%s"), *Folder, *AssetName, *AssetName));
	}

	void Scenario(const TArray<FString>& Args, UWorld* World)
	{
		UScenarioData* Data = Args.Num() > 0 ? LoadByName<UScenarioData>(Args[0], TEXT("/Game/Scenarios"), TEXT("DA_Scenario_")) : nullptr;
		UAirportSubsystem* Airports = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UAirportSubsystem>() : nullptr;
		if (!Data || !Airports)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Scenario <Name>: scenario not found (looked in /Game/Scenarios)."));
			return;
		}
		Airports->StartScenario(Data);
	}

	void Weather(const TArray<FString>& Args, UWorld* World)
	{
		UWeatherPresetData* Preset = Args.Num() > 0 ? LoadByName<UWeatherPresetData>(Args[0], TEXT("/Game/Environment/Weather"), TEXT("DA_Weather_")) : nullptr;
		UWeatherSubsystem* WeatherSystem = World ? World->GetSubsystem<UWeatherSubsystem>() : nullptr;
		if (!Preset || !WeatherSystem)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Weather <Clear|Overcast|Rain|Mist|Snow> [seconds] [rate 0..1]: preset not found."));
			return;
		}
		const float Seconds = Args.Num() > 1 ? FCString::Atof(*Args[1]) : 20.f;
		if (Args.Num() > 2)
		{
			// Same preset, other amount of rain or snow (0..1): light shower to downpour
			FWeatherState State = Preset->State;
			State.PrecipitationRate = FMath::Clamp(FCString::Atof(*Args[2]), 0.f, 1.f);
			WeatherSystem->SetWeatherState(State, Seconds);
			UE_LOG(LogATC, Display, TEXT("Weather -> %s with precipitation rate %.2f"), *Preset->GetName(), State.PrecipitationRate);
			return;
		}
		WeatherSystem->SetWeather(Preset, Seconds);
	}

	/**
	 * ATC.Wind <from degrees> <knots> [seconds]: the surface wind, also without a weather scenario. The traffic changes runways
	 * with it (ATrafficDirector::RunwayCombinations) at its next arrival or departure, when the runways in use get too much
	 * tailwind or crosswind. Example: ATC.Wind 040 15 (north-east: land 06, depart 36L).
	 */
	void Wind(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (Args.Num() < 2 || !Traffic)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Wind <from degrees> <knots> [seconds], for example ATC.Wind 040 15"));
			return;
		}
		const float From = FMath::Fmod(FMath::Fmod(FCString::Atof(*Args[0]), 360.f) + 360.f, 360.f);
		const float Knots = FMath::Max(FCString::Atof(*Args[1]), 0.f);
		if (UWeatherSubsystem* WeatherSystem = World->GetSubsystem<UWeatherSubsystem>())
		{
			FWeatherState State = WeatherSystem->GetCurrentWeather();
			State.WindDirectionDeg = From;
			State.WindSpeedKt = Knots;
			WeatherSystem->SetWeatherState(State, Args.Num() > 2 ? FCString::Atof(*Args[2]) : 0.f);
		}
		Traffic->WindFromDeg = From;
		Traffic->WindSpeedKt = Knots;
		UE_LOG(LogATC, Display, TEXT("ATC.Wind: %03.0f degrees, %.0f kt; the traffic changes runways at its next arrival or departure when it has to"), From, Knots);
	}

	/**
	 * ATC.Strip <Callsign | all | strip number | list>: what a touch on the strip panel in the tower does (user 30-11-2026):
	 * stop that aircraft from the tower or let it go again; all = ALL STOP; a number = the button of that strip (1 = top);
	 * list = who is on the strips.
	 */
	void Strip(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		ATowerStripPanel* Panel = nullptr;
		for (TActorIterator<ATowerStripPanel> It(World); It && World; ++It)
		{
			Panel = *It;
		}
		if (!Traffic || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Strip <Callsign | all | strip number | list>"));
			return;
		}
		if (Args[0] == TEXT("auto"))
		{
			if (ATrafficDirector* Director = ATowerStripPanel::FindDirector(World))
			{
				Director->SetAutoClearances(Args.Num() > 1 ? Args[1] != TEXT("0") : !Director->bAutoClearances);
			}
		}
		else if (Args[0] == TEXT("all"))
		{
			if (Panel)
			{
				Panel->PressButton(ATowerStripPanel::AllButton);
			}
			else
			{
				ATowerStripPanel::HoldAll(World, ATowerStripPanel::AnyMovingNotHeld(World));
			}
		}
		else if (Args[0] == TEXT("list") || Args[0].IsNumeric())
		{
			if (!Panel)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Strip: no strip panel in this map (ATC.SetupTowerPanels)"));
				return;
			}
			Panel->RefreshStrips();
			if (Args[0].IsNumeric() && !Panel->PressButton(FCString::Atoi(*Args[0]) - 1))
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Strip: strip %s is empty"), *Args[0]);
			}
			for (int32 Index = 0; Index < ATowerStripPanel::NumStrips; ++Index)
			{
				const AATCAircraft* Aircraft = Panel->GetStripAircraft(Index);
				UE_LOG(LogATC, Display, TEXT("ATC.Strip %d: %s%s%s"), Index + 1, Aircraft ? *Aircraft->Identity->Callsign.ToString() : TEXT("-"),
					Aircraft && Aircraft->IsTowerHeld() ? TEXT(" (held)") : TEXT(""), *(Panel->GetClearLabel(Index).IsEmpty() ? FString() : TEXT(", waits for ") + Panel->GetClearLabel(Index)));
			}
		}
		else
		{
			AATCAircraft* Aircraft = Cast<AATCAircraft>(Traffic->FindAircraft(FName(*Args[0])));
			if (!Aircraft || (!Aircraft->IsTowerHeld() && !Aircraft->CanBeHeldFromTower()))
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Strip: %s does not move on the ground now"), *Args[0]);
				return;
			}
			ATowerStripPanel::ToggleHold(Aircraft);
		}
	}

	/** ATC.Clear <Callsign | all>: the clearance it waits for (PUSH, TAXI, CROSS, LINE UP, TAKE OFF, LAND), as its strip's button gives it. */
	void Clear(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		ATrafficDirector* Director = ATowerStripPanel::FindDirector(World);
		// all: every clearance that waits now (an instructor who helps, or a test run)
		if (Traffic && Director && Args.Num() > 0 && Args[0] == TEXT("all"))
		{
			int32 Given = 0;
			for (AActor* Actor : Traffic->GetAllAircraft())
			{
				Given += Director->GiveClearance(Cast<AATCAircraft>(Actor)) ? 1 : 0;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.Clear all: %d clearances"), Given);
			return;
		}
		AATCAircraft* Aircraft = Traffic && Args.Num() > 0 ? Cast<AATCAircraft>(Traffic->FindAircraft(FName(*Args[0]))) : nullptr;
		if (!Director || !Aircraft)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Clear <Callsign>: %s"), !Director ? TEXT("no traffic director") : TEXT("aircraft not found"));
			return;
		}
		if (!Director->GiveClearance(Aircraft))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Clear: %s waits for no clearance now"), *Args[0]);
		}
	}

	void Time(const TArray<FString>& Args, UWorld* World)
	{
		UATCSimClockSubsystem* Clock = World ? World->GetSubsystem<UATCSimClockSubsystem>() : nullptr;
		int32 Hour = 0, Minute = 0;
		FString HourText, MinuteText;
		if (!Clock || Args.Num() == 0 || !Args[0].Split(TEXT(":"), &HourText, &MinuteText))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Time <HH:MM> [YYYY-MM-DD]: time in UTC."));
			return;
		}
		Hour = FCString::Atoi(*HourText);
		Minute = FCString::Atoi(*MinuteText);

		FDateTime Date = Clock->GetSimTimeUTC();
		if (Args.Num() > 1)
		{
			TArray<FString> Parts;
			Args[1].ParseIntoArray(Parts, TEXT("-"));
			if (Parts.Num() == 3)
			{
				Date = FDateTime(FCString::Atoi(*Parts[0]), FCString::Atoi(*Parts[1]), FCString::Atoi(*Parts[2]));
			}
		}
		Clock->SetSimTimeUTC(FDateTime(Date.GetYear(), Date.GetMonth(), Date.GetDay(), FMath::Clamp(Hour, 0, 23), FMath::Clamp(Minute, 0, 59)));
		UE_LOG(LogATC, Display, TEXT("Clock set to %s"), *Clock->GetSimTimeUTC().ToString(TEXT("%Y-%m-%d %H:%MZ")));
	}

	void TimeScale(const TArray<FString>& Args, UWorld* World)
	{
		if (UATCSimClockSubsystem* Clock = World ? World->GetSubsystem<UATCSimClockSubsystem>() : nullptr; Clock && Args.Num() > 0)
		{
			Clock->SetTimeScale(FCString::Atof(*Args[0]));
		}
	}

	void Command(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!Traffic || Args.Num() < 2)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Cmd <Callsign> <Pushback|Taxi|Hold|Continue> [Parameter tag]"));
			return;
		}
		const FString Verb = Args[1].ToLower();
		const FGameplayTag Cmd = Verb == TEXT("pushback") ? TAG_ATC_Cmd_Pushback.GetTag()
			: Verb == TEXT("taxi") ? TAG_ATC_Cmd_Taxi.GetTag()
			: Verb == TEXT("hold") ? TAG_ATC_Cmd_HoldPosition.GetTag()
			: TAG_ATC_Cmd_Continue.GetTag();
		Traffic->SendCommand(FName(*Args[0]), Cmd, Args.Num() > 2 ? Tag(Args[2]) : FGameplayTag());
	}

	/**
	 * ATC.PlanTaxi <Callsign | next [count] | off>: that departure, or the next ones, get a taxi route worked out over the
	 * taxi network at their pushback instead of the fixed one (step 3 of Docs/Plan_Knooppuntennetwerk.md).
	 */
	void PlanTaxi(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!Traffic || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.PlanTaxi <Callsign | next [count] | off>"));
			return;
		}
		if (Args[0] == TEXT("off"))
		{
			Traffic->PlanTaxiFor.Reset();
			Traffic->PlanTaxiNext = 0;
		}
		else if (Args[0] == TEXT("next"))
		{
			Traffic->PlanTaxiNext += Args.Num() > 1 ? FMath::Max(FCString::Atoi(*Args[1]), 1) : 1;
		}
		else
		{
			Traffic->PlanTaxiFor.Add(FName(*Args[0]));
		}
		TArray<FString> Names;
		for (const FName& Name : Traffic->PlanTaxiFor)
		{
			Names.Add(Name.ToString());
		}
		UE_LOG(LogATC, Display, TEXT("ATC.PlanTaxi: the next %d departures%s%s get a planned taxi route at their pushback"), Traffic->PlanTaxiNext,
			Names.Num() > 0 ? TEXT(" and ") : TEXT(""), *FString::Join(Names, TEXT(" ")));
	}

	/**
	 * ATC.NetworkCheck: does the taxi network, with the routes added and removed during play, say the same as a full build?
	 * Builds it again (some seconds) and compares every route.
	 */
	void NetworkCheck(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		UTaxiNetworkSubsystem* Network = World ? World->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
		if (!Traffic || !Network)
		{
			return;
		}
		TMap<FString, FString> Before;
		for (ATaxiRoute* Route : Traffic->GetAllRoutes())
		{
			Before.Add(Route->GetName(), Network->Fingerprint(Route));
		}
		Network->MarkDirty();
		TArray<FString> Different;
		for (ATaxiRoute* Route : Traffic->GetAllRoutes())
		{
			const FString* Was = Before.Find(Route->GetName());
			const FString Now = Network->Fingerprint(Route);
			if (!Was || *Was != Now)
			{
				Different.Add(Route->RouteTag.ToString());
				// The first line that differs (line 0: the flags per sample, 1 two-way, 2 crossing)
				TArray<FString> A, B;
				(Was ? *Was : FString()).ParseIntoArray(A, TEXT("\n"));
				Now.ParseIntoArray(B, TEXT("\n"));
				for (int32 Line = 0; Line < FMath::Max(A.Num(), B.Num()); ++Line)
				{
					const FString L1 = A.IsValidIndex(Line) ? A[Line] : FString(TEXT("(none)"));
					const FString L2 = B.IsValidIndex(Line) ? B[Line] : FString(TEXT("(none)"));
					if (L1 != L2)
					{
						int32 At = 0;
						while (At < L1.Len() && At < L2.Len() && L1[At] == L2[At])
						{
							++At;
						}
						UE_LOG(LogATC, Display, TEXT("ATC.NetworkCheck: %s line %d from char %d\n  during play: %s\n  full build:  %s"), *Route->RouteTag.ToString(), Line, At,
							*L1.Mid(FMath::Max(At - 20, 0), 300), *L2.Mid(FMath::Max(At - 20, 0), 300));
						break;
					}
				}
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.NetworkCheck: %d routes, %d differ from a full build%s%s"), Before.Num(), Different.Num(),
			Different.Num() > 0 ? TEXT(": ") : TEXT(""), *FString::Join(Different, TEXT(" ")));
	}

	void Tower(const TArray<FString>& Args, UWorld* World)
	{
		if (UAirportSubsystem* Airports = World && World->GetGameInstance() ? World->GetGameInstance()->GetSubsystem<UAirportSubsystem>() : nullptr)
		{
			Airports->GoToTower(Args.Num() > 0 ? Tag(Args[0]) : FGameplayTag());
		}
	}

	/**
	 * ATC.Camera [camera id] <preset tag | lens number | next | pan tilt [focal mm]>: a GMI camera to a preset, a lens
	 * or a direction. With a camera ID that camera also becomes the one the joystick moves; without one it is every
	 * camera (a preset only moves the cameras that have it). ATC.Camera alone lists the cameras.
	 */
	void Camera(const TArray<FString>& Args, UWorld* World)
	{
		UGMICameraSubsystem* Cameras = World ? World->GetSubsystem<UGMICameraSubsystem>() : nullptr;
		TArray<AGMICamera*> All;
		for (TActorIterator<AGMICamera> It(World); It; ++It)
		{
			All.Add(*It);
		}
		if (Args.Num() == 0)
		{
			for (const AGMICamera* Camera : All)
			{
				const UPTZControllerComponent* PTZ = Camera->PTZ;
				UE_LOG(LogATC, Display, TEXT("ATC.Camera: %-8s pan %6.1f tilt %5.1f %4.0f mm (%.1f deg) %s, %d presets, live %d, viewed %d%s"),
					*Camera->CameraId.ToString(), PTZ->PanDeg, PTZ->TiltDeg, PTZ->FocalLengthMm, PTZ->GetFieldOfView(), *PTZ->GetCurrentPreset().ToString(),
					PTZ->Presets.Num(), Cameras && Cameras->IsLive(Camera) ? 1 : 0, Camera->IsViewed() ? 1 : 0,
					Cameras && Cameras->GetSelectedCamera() == Camera ? TEXT(", operated") : TEXT(""));
			}
			return;
		}

		TArray<FString> Rest = Args;
		TArray<AGMICamera*> Targets = All.FilterByPredicate([&Args](const AGMICamera* Camera)
		{
			return Camera->CameraId.ToString().Equals(Args[0], ESearchCase::IgnoreCase);
		});
		if (Targets.Num() > 0)
		{
			Rest.RemoveAt(0);
			if (Cameras)
			{
				Cameras->SelectCamera(Targets[0]);
			}
		}
		else
		{
			Targets = All;
		}
		for (AGMICamera* Camera : Targets)
		{
			UPTZControllerComponent* PTZ = Camera->PTZ;
			PTZ->bCyclePresets = false;
			if (Rest.Num() == 0)
			{
				continue;
			}
			if (Rest[0] == TEXT("next"))
			{
				PTZ->NextPreset(1);
			}
			else if (Rest.Num() > 1 && Rest[0].IsNumeric() && Rest[1].IsNumeric())
			{
				PTZ->SetPanTilt(FCString::Atof(*Rest[0]), FCString::Atof(*Rest[1]));
				if (Rest.Num() > 2)
				{
					PTZ->SetFocalLength(FCString::Atof(*Rest[2]));
				}
			}
			else if (Rest[0].IsNumeric())
			{
				PTZ->SelectLens(FCString::Atoi(*Rest[0]));
			}
			else
			{
				PTZ->GoToPreset(Tag(Rest[0]));
			}
		}
	}

	/**
	 * ATC.LookAt <callsign | Screen<number>[.<button>] | Strips | RadioLog> [field of view]: look at an aircraft (binoculars:
	 * a small field of view), at a tower screen, or at one of its touch buttons (Screen1.1 = "CAM>" of screen 1, where it is
	 * now). Strips / RadioLog: walk to the console with the strip panel or the radio log (runway 27) and look at it.
	 */
	void LookAt(const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		if (!Controller || !Controller->PlayerCameraManager || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.LookAt <callsign | Screen<number>> [field of view]"));
			return;
		}
		TOptional<FVector> Target;
		const FVector Eye = Controller->PlayerCameraManager->GetCameraLocation();
		if (Args[0] == TEXT("Strips") || Args[0] == TEXT("RadioLog"))
		{
			AActor* Panel = nullptr;
			for (TActorIterator<AActor> It(World); It; ++It)
			{
				Panel = (Args[0] == TEXT("Strips") ? It->IsA<ATowerStripPanel>() : It->IsA<ARadioLogDisplay>()) ? *It : Panel;
			}
			APawn* Pawn = Controller->GetPawn();
			if (!Panel || !Pawn)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.LookAt: no %s in this map (ATC.SetupTowerPanels)"), *Args[0]);
				return;
			}
			// The eye 80 cm in front of it and 45 cm above it, like standing at the desk; the pawn turns only round its
			// vertical axis (its camera is above its middle), the control rotation looks down
			const FVector NewEye = Panel->GetActorLocation() + Panel->GetActorForwardVector().GetSafeNormal2D() * 80.f + FVector(0.f, 0.f, 45.f);
			const FRotator Look = (Panel->GetActorLocation() - NewEye).Rotation();
			Pawn->SetActorLocationAndRotation(NewEye - (Eye - Pawn->GetActorLocation()), FRotator(0.f, Look.Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
			Controller->SetControlRotation(Look);
			if (Args.Num() > 1)
			{
				Controller->PlayerCameraManager->SetFOV(FCString::Atof(*Args[1]));
			}
			UE_LOG(LogATC, Display, TEXT("ATC.LookAt: at the %s (leave with ATC.Tower)"), *Args[0]);
			return;
		}
		if (Args[0].StartsWith(TEXT("Screen")))
		{
			for (TActorIterator<AMonitorDisplay> It(World); It; ++It)
			{
				FString Number = Args[0].RightChop(6), Button;
				Number.Split(TEXT("."), &Number, &Button);
				if (It->MonitorNumber == FCString::Atoi(*Number))
				{
					Target = Button.IsEmpty() ? It->GetPictureCenter() : It->GetButtonLocation(FCString::Atoi(*Button));
				}
			}
		}
		else if (UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>())
		{
			if (const AActor* Aircraft = Traffic->FindAircraft(FName(*Args[0])))
			{
				Target = Aircraft->GetActorLocation() + FVector(0.f, 0.f, 400.f);
			}
		}
		if (!Target.IsSet())
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.LookAt: %s not found"), *Args[0]);
			return;
		}
		const FRotator Look = (Target.GetValue() - Eye).Rotation();
		Controller->SetControlRotation(Look);
		// The VR pawn's camera turns with the pawn, not with the control rotation: turn the pawn too
		if (APawn* Pawn = Controller->GetPawn())
		{
			Pawn->SetActorRotation(FRotator(Look.Pitch, Look.Yaw, 0.f));
		}
		if (Args.Num() > 1)
		{
			Controller->PlayerCameraManager->SetFOV(FCString::Atof(*Args[1]));
		}
	}

	/** Leaves the tower: a view beside and above an aircraft, for the instructor and for checking traffic. */
	void Watch(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		AActor* Target = Traffic && Args.Num() > 0 ? Traffic->FindAircraft(FName(*Args[0])) : nullptr;
		// "landing" / "takeoff": the first aircraft that is landing or taking off right now
		for (AActor* Actor : Traffic && !Target && Args.Num() > 0 ? Traffic->GetAllAircraft() : TArray<AActor*>())
		{
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
			if (Aircraft && ((Args[0] == TEXT("landing") && Aircraft->IsLanding()) || (Args[0] == TEXT("takeoff") && Aircraft->IsTakingOff())))
			{
				Target = Actor;
				break;
			}
		}
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		APawn* Pawn = Controller ? Controller->GetPawn() : nullptr;
		if (!Target || !Pawn)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Watch <Callsign> [distance m]: aircraft or player not found."));
			return;
		}
		const float Distance = (Args.Num() > 1 ? FCString::Atof(*Args[1]) : 120.f) * ATCUnits::MetersToCm;
		// Front left of the aircraft, a little higher than its tail
		const FVector Aim = Target->GetActorLocation() + FVector(0.f, 0.f, 500.f);
		const FVector From = Aim + Target->GetActorRotation().RotateVector(FVector(0.6f, -0.8f, 0.f)) * Distance + FVector(0.f, 0.f, Distance * 0.3f);
		// The VR pawn's camera turns with the pawn, not with the control rotation: turn both
		const FRotator Look = (Aim - From).Rotation();
		Pawn->SetActorLocationAndRotation(From, FRotator(0.f, Look.Yaw, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
		Controller->SetControlRotation(Look);
		Controller->SetViewTarget(Pawn);
		if (Controller->PlayerCameraManager)
		{
			Controller->PlayerCameraManager->UnlockFOV();
		}
	}

	/**
	 * ATC.Land <arrival Route.*> [approach Route.* | -] [type] [callsign]: one landing on the route's runway, with an
	 * approach route a late sidestep from that route's final. Example: ATC.Land Route.EHAM.B15.Arr22 Route.EHAM.B15.Arr27 E190 KLC11
	 */
	void Land(const TArray<FString>& Args, UWorld* World)
	{
		UAircraftSpawnSubsystem* Spawner = World ? World->GetSubsystem<UAircraftSpawnSubsystem>() : nullptr;
		if (!Spawner || Args.Num() < 1)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Land <arrival Route.*> [approach Route.* | -] [type] [callsign]"));
			return;
		}
		FAircraftSpawnRequest Request;
		Request.RouteTag = Tag(Args[0]);
		Request.ApproachRouteTag = Args.Num() > 1 && Args[1] != TEXT("-") ? Tag(Args[1]) : FGameplayTag();
		if (Args.Num() > 2)
		{
			Request.Type = LoadByName<UAircraftTypeData>(Args[2], TEXT("/Game/Aircraft/") + Args[2], TEXT("DA_AircraftType_"));
		}
		if (Args.Num() > 3)
		{
			Request.Callsign = FName(*Args[3]);
		}
		Request.bLand = true;
		Request.InitialSpeedKt = 30.f;
		Request.bRemoveAtRouteEnd = false;
		const FName Callsign = Spawner->RequestSpawn(Request);
		UE_LOG(LogATC, Display, TEXT("ATC.Land: %s"), Callsign.IsNone() ? TEXT("failed") : *Callsign.ToString());
	}

	/**
	 * ATC.Spawn <Spawn.*|Route.*> [type] [callsign] [start m] [end stop]: one aircraft through the spawn manager.
	 * "-" keeps the default (spawn point or traffic mix). Example: ATC.Spawn Route.EHAM.G4.Rwy24 A320 EZY12AB 900
	 */
	void Spawn(const TArray<FString>& Args, UWorld* World)
	{
		UAircraftSpawnSubsystem* Spawner = World ? World->GetSubsystem<UAircraftSpawnSubsystem>() : nullptr;
		const FGameplayTag Where = Args.Num() > 0 ? Tag(Args[0]) : FGameplayTag();
		if (!Spawner || !Where.IsValid())
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Spawn <Spawn.*|Route.*> [type] [callsign] [start m] [end stop]"));
			return;
		}
		auto Given = [&Args](int32 Index) { return Args.Num() > Index && Args[Index] != TEXT("-"); };

		FAircraftSpawnRequest Request;
		if (const AAircraftSpawnPoint* Point = Spawner->FindSpawnPoint(Where))
		{
			Request = Point->MakeRequest();
		}
		else
		{
			Request.RouteTag = Where;
		}
		if (Given(1))
		{
			Request.Type = LoadByName<UAircraftTypeData>(Args[1], TEXT("/Game/Aircraft/") + Args[1], TEXT("DA_AircraftType_"));
		}
		if (Given(2))
		{
			Request.Callsign = FName(*Args[2]);
		}
		if (Given(3))
		{
			Request.StartDistanceM = FCString::Atof(*Args[3]);
		}
		if (Given(4))
		{
			Request.EndStop = FName(*FString::Join(TArrayView<const FString>(Args).RightChop(4), TEXT(" ")));
		}
		const FName Callsign = Spawner->RequestSpawn(Request);
		UE_LOG(LogATC, Display, TEXT("ATC.Spawn: %s"), Callsign.IsNone() ? TEXT("failed") : *Callsign.ToString());
	}

	/** ATC.Traffic: every aircraft with its state, route and place, and the spawn requests that are waiting. */
	void Traffic(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* TrafficSystem = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!TrafficSystem)
		{
			return;
		}
		for (AActor* Actor : TrafficSystem->GetAllAircraft())
		{
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
			if (!Aircraft)
			{
				continue;
			}
			const ATaxiRoute* Route = Aircraft->TaxiController->Route;
			UE_LOG(LogATC, Display, TEXT("ATC.Traffic: %-8s %-5s %-32s %s %.0f m"), *Aircraft->Identity->Callsign.ToString(),
				Aircraft->AircraftType ? *Aircraft->AircraftType->ICAOType.ToString() : TEXT("?"),
				*IAircraftInfo::Execute_GetStatusText(Aircraft).ToString(), Route ? *Route->RouteTag.ToString() : TEXT("(no route)"),
				Aircraft->Movement->Distance / 100.f);
		}
		if (const UAircraftSpawnSubsystem* Spawner = World->GetSubsystem<UAircraftSpawnSubsystem>())
		{
			for (const FName& Waiting : Spawner->GetQueuedCallsigns())
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Traffic: %-8s waiting to spawn"), *Waiting.ToString());
			}
		}
	}

	/** ATC.Despawn <callsign|all> */
	void Despawn(const TArray<FString>& Args, UWorld* World)
	{
		UAircraftSpawnSubsystem* Spawner = World ? World->GetSubsystem<UAircraftSpawnSubsystem>() : nullptr;
		UTrafficSubsystem* TrafficSystem = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		if (!Spawner || !TrafficSystem || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Despawn <callsign|all>"));
			return;
		}
		TArray<FName> Callsigns;
		if (Args[0] == TEXT("all"))
		{
			Callsigns = Spawner->GetQueuedCallsigns();
			for (AActor* Actor : TrafficSystem->GetAllAircraft())
			{
				Callsigns.Add(IAircraftInfo::Execute_GetCallsign(Actor));
			}
		}
		else
		{
			Callsigns.Add(FName(*Args[0]));
		}
		for (const FName& Callsign : Callsigns)
		{
			Spawner->Despawn(Callsign);
		}
	}

	/** ATC.Score [save|reset]: the session score (landings, go-arounds, conflicts, stop-bar waits). */
	void Score(const TArray<FString>& Args, UWorld* World)
	{
		UATCScoreSubsystem* Scores = World ? World->GetSubsystem<UATCScoreSubsystem>() : nullptr;
		if (!Scores)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Score: only during Play"));
			return;
		}
		const FString Action = Args.Num() > 0 ? Args[0].ToLower() : FString();
		if (Action == TEXT("reset"))
		{
			Scores->ResetScore();
			UE_LOG(LogATC, Display, TEXT("ATC.Score: from zero again"));
			return;
		}
		if (Action == TEXT("save"))
		{
			Scores->SaveReport();
			return;
		}
		TArray<FString> Lines;
		Scores->GetScore().ToReport().ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Score: %s"), *Line);
		}
	}

	/** ATC.TrafficDirector <start|stop|status|auto 0/1|rate N>: the map's traffic program. */
	void TrafficDirector(const TArray<FString>& Args, UWorld* World)
	{
		const FString Action = Args.Num() > 0 ? Args[0].ToLower() : FString(TEXT("status"));
		int32 Count = 0;
		for (TActorIterator<ATrafficDirector> It(World); It; ++It, ++Count)
		{
			if (Action == TEXT("start"))
			{
				It->StartTraffic();
			}
			else if (Action == TEXT("stop"))
			{
				It->StopTraffic();
			}
			else if (Action == TEXT("auto") && Args.Num() > 1)
			{
				It->SetAutoClearances(Args[1] != TEXT("0"));
			}
			else if (Action == TEXT("rate") && Args.Num() > 1)
			{
				It->ArrivalsPerHour = FMath::Max(FCString::Atof(*Args[1]), 0.f);
				UE_LOG(LogATC, Display, TEXT("ATC.TrafficDirector: %.0f arrivals an hour (from the next one)"), It->ArrivalsPerHour);
			}
			else
			{
				TArray<FString> Lines;
				It->Describe().ParseIntoArrayLines(Lines);
				for (const FString& Line : Lines)
				{
					UE_LOG(LogATC, Display, TEXT("ATC.TrafficDirector: %s"), *Line);
				}
			}
		}
		if (Count == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.TrafficDirector: this map has no traffic director."));
		}
	}

	/** ATC.Turn <yaw> [pitch]: turn the view by degrees (look around in the cab without a mouse; tests, demos). */
	void Turn(const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		if (!Controller || Args.Num() == 0)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Turn <yaw degrees> [pitch degrees]"));
			return;
		}
		FRotator Rotation = Controller->GetControlRotation();
		Rotation.Yaw += FCString::Atof(*Args[0]);
		Rotation.Pitch = Args.Num() > 1 ? FCString::Atof(*Args[1]) : Rotation.Pitch;
		Controller->SetControlRotation(Rotation);
		// The VR pawn's camera turns with the pawn, not with the control rotation: turn the pawn too (and tilt it only when asked)
		if (APawn* Pawn = Controller->GetPawn())
		{
			Pawn->SetActorRotation(FRotator(Args.Num() > 1 ? Rotation.Pitch : 0.f, Rotation.Yaw, 0.f));
		}
	}

	/** ATC.Key <key> [seconds]: holds a key as if it were pressed on the keyboard, through the normal input mapping (demos, tests). */
	void Key(const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
		const FKey Pressed(Args.Num() > 0 ? FName(*Args[0]) : NAME_None);
		if (!Controller || !Pressed.IsValid())
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Key <key, for example Right, PageUp, Tab, Two, L> [seconds]"));
			return;
		}
		Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Pressed, IE_Pressed, 1.f));
		FTimerHandle Handle;
		World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(Controller, [Controller, Pressed]()
		{
			Controller->InputKey(FInputKeyEventArgs::CreateSimulated(Pressed, IE_Released, 0.f));
		}), FMath::Max(Args.Num() > 1 ? FCString::Atof(*Args[1]) : 0.1f, 0.01f), false);
	}

	/** ATC.Radio [0|1]: radio chatter off or on; without an argument the last transmissions in the log. */
	void Radio(const TArray<FString>& Args, UWorld* World)
	{
		URadioSubsystem* RadioSystem = World ? World->GetSubsystem<URadioSubsystem>() : nullptr;
		if (!RadioSystem)
		{
			return;
		}
		if (Args.Num() > 0)
		{
			RadioSystem->SetEnabled(Args[0] != TEXT("0"));
			UE_LOG(LogATC, Display, TEXT("ATC.Radio: %s"), RadioSystem->IsEnabled() ? TEXT("on") : TEXT("off"));
			return;
		}
		for (const FString& Line : RadioSystem->GetRecentLines())
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Radio: %s"), *Line);
		}
	}

	/** ATC.Monitor <screen number> <camera id | next>: which camera a tower screen shows. */
	void Monitor(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() < 2)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Monitor <screen number> <camera id, for example GMI-DE | next>"));
			return;
		}
		TArray<AGMICamera*> Cameras;
		for (TActorIterator<AGMICamera> It(World); It; ++It)
		{
			Cameras.Add(*It);
		}
		Cameras.Sort([](const AGMICamera& A, const AGMICamera& B) { return A.CameraId.LexicalLess(B.CameraId); });
		for (TActorIterator<AMonitorDisplay> It(World); It; ++It)
		{
			if (It->MonitorNumber != FCString::Atoi(*Args[0]))
			{
				continue;
			}
			AGMICamera* Chosen = nullptr;
			if (Args[1] == TEXT("next") && Cameras.Num() > 0)
			{
				Chosen = Cameras[(Cameras.IndexOfByKey(It->SourceCamera.Get()) + 1) % Cameras.Num()];
			}
			for (AGMICamera* Camera : Cameras)
			{
				Chosen = Camera->CameraId.ToString().Equals(Args[1], ESearchCase::IgnoreCase) ? Camera : Chosen;
			}
			if (Chosen)
			{
				It->SetSourceCamera(Chosen);
				It->HoldCycle();
				UE_LOG(LogATC, Display, TEXT("ATC.Monitor: screen %d shows %s"), It->MonitorNumber, *Chosen->CameraId.ToString());
			}
		}
	}

	/** ATC.Lights [0|1]: taxiway lights of every route off or on; without an argument the state of each route in the log. */
	void Lights(const TArray<FString>& Args, UWorld* World)
	{
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			UInstancedStaticMeshComponent* Component = It->Lights;
			if (Args.Num() > 0)
			{
				Component->SetVisibility(Args[0] != TEXT("0"));
				continue;
			}
			UE_LOG(LogATC, Display, TEXT("ATC.Lights: %s %d lights, visible %d, mesh %s, material %s"), *It->RouteTag.ToString(), Component->GetInstanceCount(),
				Component->IsVisible(), *GetNameSafe(Component->GetStaticMesh()), *GetNameSafe(Component->GetMaterial(0)));
		}
	}

	/** Runs a console command after a delay; for scripted demos and tests: ATC.After 30 ATC.Weather Rain */
	void After(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() < 2)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.After <seconds> <command>"));
			return;
		}
		FString Command;
		for (int32 Index = 1; Index < Args.Num(); ++Index)
		{
			Command += (Index > 1 ? TEXT(" ") : TEXT("")) + Args[Index];
		}
		const TWeakObjectPtr<UWorld> WeakWorld(World);
		FTimerHandle Handle;
		World->GetTimerManager().SetTimer(Handle, FTimerDelegate::CreateLambda([WeakWorld, Command]()
		{
			if (UWorld* Target = WeakWorld.Get())
			{
				GEngine->Exec(Target, *Command);
			}
		}), FMath::Max(FCString::Atof(*Args[0]), 0.01f), false);
	}

	void Status(const TArray<FString>& Args, UWorld* World)
	{
		if (!World)
		{
			return;
		}
		if (const UATCSimClockSubsystem* Clock = World->GetSubsystem<UATCSimClockSubsystem>())
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Status: clock %s"), *Clock->GetSimTimeUTC().ToString(TEXT("%Y-%m-%d %H:%M:%SZ")));
		}
		if (const APlayerController* Controller = World->GetFirstPlayerController())
		{
			const APawn* Pawn = Controller->GetPawn();
			const AActor* ViewTarget = Controller->PlayerCameraManager ? Controller->PlayerCameraManager->GetViewTarget() : nullptr;
			UE_LOG(LogATC, Display, TEXT("ATC.Status: player %s at %s, view target %s, camera at %s"), Pawn ? *Pawn->GetName() : TEXT("none"),
				Pawn ? *Pawn->GetActorLocation().ToCompactString() : TEXT("-"), ViewTarget ? *ViewTarget->GetName() : TEXT("none"),
				Controller->PlayerCameraManager ? *Controller->PlayerCameraManager->GetCameraLocation().ToCompactString() : TEXT("-"));
		}
		if (const UTimeOfDaySubsystem* TimeOfDay = World->GetSubsystem<UTimeOfDaySubsystem>())
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Status: sun elevation %.1f azimuth %.1f phase %s, sunrise %s sunset %s"), TimeOfDay->GetSunElevation(),
				TimeOfDay->GetSunAzimuth(), *UEnum::GetValueAsString(TimeOfDay->GetDayPhase()),
				*TimeOfDay->GetSunriseUTC().ToString(TEXT("%H:%MZ")), *TimeOfDay->GetSunsetUTC().ToString(TEXT("%H:%MZ")));
		}
		if (const UWeatherSubsystem* WeatherSystem = World->GetSubsystem<UWeatherSubsystem>())
		{
			const FWeatherState State = WeatherSystem->GetCurrentWeather();
			UE_LOG(LogATC, Display, TEXT("ATC.Status: weather clouds %.2f base %.0f ft visibility %.0f m %s %.2f"), State.CloudCoverage, State.CloudBaseFt,
				State.VisibilityM, *UEnum::GetValueAsString(State.Precipitation), State.PrecipitationRate);
		}
		if (const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>())
		{
			for (AActor* Aircraft : Traffic->GetAllAircraft())
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Status: %s %s at %s"), *IAircraftInfo::Execute_GetCallsign(Aircraft).ToString(),
					*IAircraftInfo::Execute_GetStatusText(Aircraft).ToString(), *Aircraft->GetActorLocation().ToCompactString());
			}
		}
	}

	/** ATC.Claims [0|1]: the reserved taxiway stretches drawn over the taxiways, one colour per aircraft, red where one waits. */
	void Claims(const TArray<FString>& Args, UWorld* World)
	{
		UTaxiNetworkSubsystem* Network = World ? World->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
		if (!Network)
		{
			return;
		}
		Network->bDrawClaims = Args.Num() == 0 ? !Network->bDrawClaims : Args[0] != TEXT("0");
		UE_LOG(LogATC, Display, TEXT("ATC.Claims: %s"), Network->bDrawClaims ? TEXT("shown") : TEXT("hidden"));
	}

	/**
	 * ATC.Network: the taxi network, every reservation, who waits for whom, and what the collision monitor saw.
	 * ATC.Network plot [callsign] [half size m]: also a picture around that aircraft (or the tower) in Saved/ATC.
	 */
	void NetworkStatus(const TArray<FString>& Args, UWorld* World)
	{
		UTaxiNetworkSubsystem* Network = World ? World->GetSubsystem<UTaxiNetworkSubsystem>() : nullptr;
		if (!Network)
		{
			return;
		}
		if (Args.Num() > 0 && Args[0] == TEXT("plot"))
		{
			const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
			const AActor* Around = Traffic && Args.Num() > 1 ? Traffic->FindAircraft(FName(*Args[1])) : nullptr;
			const float HalfSize = (Args.Num() > 2 ? FCString::Atof(*Args[2]) : 1500.f) * ATCUnits::MetersToCm;
			// Not an aircraft: the whole airport, under that name (ATC.Network plot noon)
			Network->Plot(Args.Num() > 1 ? FString::Printf(TEXT("network_%s"), *Args[1]) : FString(TEXT("network")),
				Around ? Around->GetActorLocation() : FVector::ZeroVector, Around ? HalfSize : FMath::Max(HalfSize, 250000.f));
		}
		TArray<FString> Lines;
		Network->Describe().ParseIntoArrayLines(Lines);
		for (const FString& Line : Lines)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Network: %s"), *Line);
		}
	}

	void Shot(const TArray<FString>& Args, UWorld* World)
	{
		const FString Name = Args.Num() > 0 ? Args[0] : TEXT("ATC");
		const FString File = FPaths::ProjectSavedDir() / TEXT("Screenshots/ATC") / Name + TEXT(".png");
		// "ui": with the widgets on the screen (instructor panel)
		FScreenshotRequest::RequestScreenshot(File, Args.Num() > 1 && Args[1] == TEXT("ui"), false);
		UE_LOG(LogATC, Display, TEXT("ATC.Shot: %s"), *File);
	}

	FAutoConsoleCommandWithWorldAndArgs ScenarioCommand(TEXT("ATC.Scenario"), TEXT("ATC.Scenario <Name>: start a scenario from /Game/Scenarios"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Scenario));
	FAutoConsoleCommandWithWorldAndArgs WeatherCommand(TEXT("ATC.Weather"), TEXT("ATC.Weather <Clear|Overcast|Rain|Mist|Snow> [seconds] [precipitation rate 0..1]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Weather));
	FAutoConsoleCommandWithWorldAndArgs WindCommand(TEXT("ATC.Wind"), TEXT("ATC.Wind <from degrees> <knots> [seconds]: surface wind; the traffic changes runways with it"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Wind));
	FAutoConsoleCommandWithWorldAndArgs StripCommand(TEXT("ATC.Strip"), TEXT("ATC.Strip <Callsign | all | auto [0|1] | strip number | list>: stop an aircraft from the tower or let it go, AUTO clearances (the strip panel)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Strip));
	FAutoConsoleCommandWithWorldAndArgs ClearCommand(TEXT("ATC.Clear"), TEXT("ATC.Clear <Callsign | all>: give the clearance it waits for (PUSH, TAXI, CROSS, LINE UP, TAKE OFF, LAND)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Clear));
	FAutoConsoleCommandWithWorldAndArgs TimeCommand(TEXT("ATC.Time"), TEXT("ATC.Time <HH:MM> [YYYY-MM-DD]: simulation time in UTC"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Time));
	FAutoConsoleCommandWithWorldAndArgs TimeScaleCommand(TEXT("ATC.TimeScale"), TEXT("ATC.TimeScale <factor>: speed of the clock (sun)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&TimeScale));
	FAutoConsoleCommandWithWorldAndArgs CmdCommand(TEXT("ATC.Cmd"), TEXT("ATC.Cmd <Callsign> <Pushback|Taxi|Hold|Continue> [Parameter tag]"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Command));
	FAutoConsoleCommandWithWorldAndArgs PlanTaxiCommand(TEXT("ATC.PlanTaxi"), TEXT("ATC.PlanTaxi <Callsign | next [count] | off>: departures get a taxi route worked out over the taxi network at their pushback (step 3)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&PlanTaxi));
	FAutoConsoleCommandWithWorldAndArgs NetworkCheckCommand(TEXT("ATC.NetworkCheck"), TEXT("ATC.NetworkCheck: build the taxi network again and say which routes differ from what the additions during play made"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&NetworkCheck));
	FAutoConsoleCommandWithWorldAndArgs TowerCommand(TEXT("ATC.Tower"), TEXT("ATC.Tower <Tower.* tag>: go to a tower position"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Tower));
	FAutoConsoleCommandWithWorldAndArgs KeyCommand(TEXT("ATC.Key"), TEXT("ATC.Key <key> [seconds]: hold a key as if pressed on the keyboard (Right, PageUp, Tab, Two, L ...)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Key));
	FAutoConsoleCommandWithWorldAndArgs CameraCommand(TEXT("ATC.Camera"), TEXT("ATC.Camera [camera id] <Cam.* preset tag | lens index | next | pan tilt [focal mm]>; alone: list the cameras"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Camera));
	FAutoConsoleCommandWithWorldAndArgs LookAtCommand(TEXT("ATC.LookAt"), TEXT("ATC.LookAt <Callsign | Screen<number>> [FOV]: turn the view towards an aircraft (binoculars) or a tower screen"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&LookAt));
	FAutoConsoleCommandWithWorldAndArgs WatchCommand(TEXT("ATC.Watch"), TEXT("ATC.Watch <Callsign|landing|takeoff> [distance m]: view an aircraft from close by (leave with ATC.Tower)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Watch));
	FAutoConsoleCommandWithWorldAndArgs TurnCommand(TEXT("ATC.Turn"), TEXT("ATC.Turn <yaw> [pitch]: turn the view by degrees"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Turn));
	FAutoConsoleCommandWithWorldAndArgs RadioCommand(TEXT("ATC.Radio"), TEXT("ATC.Radio [0|1]: radio chatter off or on; without argument the last transmissions"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Radio));
	FAutoConsoleCommandWithWorldAndArgs MonitorCommand(TEXT("ATC.Monitor"), TEXT("ATC.Monitor <screen number> <camera id | next>: camera on a tower screen"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Monitor));
	FAutoConsoleCommandWithWorldAndArgs ScoreCommand(TEXT("ATC.Score"), TEXT("ATC.Score [save|reset]: the session score; save writes it to Saved/ATC"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Score));
	FAutoConsoleCommandWithWorldAndArgs TrafficDirectorCommand(TEXT("ATC.TrafficDirector"),
		TEXT("ATC.TrafficDirector <start|stop|status|auto 0/1|rate N>: the map's traffic program (arrivals, turnarounds, departures)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&TrafficDirector));
	FAutoConsoleCommandWithWorldAndArgs LandCommand(TEXT("ATC.Land"), TEXT("ATC.Land <arrival Route.*> [approach Route.* | -] [type] [callsign]: a landing, with an approach route a late sidestep"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Land));
	FAutoConsoleCommandWithWorldAndArgs SpawnCommand(TEXT("ATC.Spawn"), TEXT("ATC.Spawn <Spawn.*|Route.*> [type] [callsign] [start m] [end stop]: spawn an aircraft on a route"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Spawn));
	FAutoConsoleCommandWithWorldAndArgs TrafficCommand(TEXT("ATC.Traffic"), TEXT("List every aircraft with state, route and place"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Traffic));
	FAutoConsoleCommandWithWorldAndArgs DespawnCommand(TEXT("ATC.Despawn"), TEXT("ATC.Despawn <callsign|all>: remove aircraft"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Despawn));
	FAutoConsoleCommandWithWorldAndArgs LightsCommand(TEXT("ATC.Lights"), TEXT("ATC.Lights [0|1]: taxiway lights off or on; without argument their state in the log"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Lights));
	FAutoConsoleCommandWithWorldAndArgs AfterCommand(TEXT("ATC.After"), TEXT("ATC.After <seconds> <command>: run a console command later"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&After));
	FAutoConsoleCommandWithWorldAndArgs StatusCommand(TEXT("ATC.Status"), TEXT("Log clock, sun, weather and all aircraft"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Status));
	FAutoConsoleCommandWithWorldAndArgs ShotCommand(TEXT("ATC.Shot"), TEXT("ATC.Shot <name> [ui]: screenshot to Saved/Screenshots/ATC (ui: with the widgets)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Shot));
	FAutoConsoleCommandWithWorldAndArgs ClaimsCommand(TEXT("ATC.Claims"), TEXT("ATC.Claims [0|1]: show the reserved taxiway stretches (one colour per aircraft, red = waiting)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Claims));
	FAutoConsoleCommandWithWorldAndArgs NetworkCommand(TEXT("ATC.Network"),
		TEXT("ATC.Network [plot [callsign] [half size m]]: log the taxi network, every reservation and queue, and the collision monitor; plot = picture in Saved/ATC"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&NetworkStatus));
}
