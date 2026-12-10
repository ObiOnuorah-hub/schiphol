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
#include "GroundVehicle.h"
#include "PlatformBusSubsystem.h"
#include "RoadTrafficSubsystem.h"
#include "PTZControllerComponent.h"
#include "ScenarioData.h"
#include "TaxiControllerComponent.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiPlanner.h"
#include "TaxiRoute.h"
#include "TimeOfDaySubsystem.h"
#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SplineComponent.h"
#include "Containers/Ticker.h"
#include "DrawDebugHelpers.h"
#include "TrafficSubsystem.h"
#include "Stand.h"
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
#include "GameFramework/WorldSettings.h"
#include "Misc/App.h"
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

	/** The tightest bend (m) of a spline between FromCm and ToCm, from three points a metre apart every half metre; OutAtCm: where. */
	float TightestBendM(const USplineComponent* Spline, float FromCm, float ToCm, float* OutAtCm = nullptr)
	{
		auto At = [Spline](float Distance) { return FVector2D(Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World)); };
		const float Length = Spline->GetSplineLength();
		float Tightest = 1e6f;
		for (float Distance = FMath::Max(FromCm, 100.f); Distance <= FMath::Min(ToCm, Length - 100.f); Distance += 50.f)
		{
			const FVector2D In = At(Distance) - At(Distance - 100.f);
			const FVector2D Out = At(Distance + 100.f) - At(Distance);
			const double Turn = FMath::Abs(FMath::Atan2(FVector2D::CrossProduct(In, Out), FVector2D::DotProduct(In, Out)));
			const float Radius = Turn > 1e-6 ? float(0.5 * (In.Size() + Out.Size()) / 100.0 / Turn) : 1e6f;
			if (Radius < Tightest)
			{
				Tightest = Radius;
				if (OutAtCm)
				{
					*OutAtCm = Distance;
				}
			}
		}
		return Tightest;
	}

	/**
	 * ATC.CheckPlanned landings [<runway end> | all] [show <gate>+<gate>] [points]: every gate's landing planned over the network
	 * (atc.FixedArrivalRoutes 0) on that landing runway (all: 27, 06 and 18C), for a narrow-body at a narrow-body gate and a
	 * wide-body at a wide-body gate, next to its fixed arrival route: where it has vacated the runway, its length, the runways
	 * it crosses, its tightest bend; the time it took. show: those gates' routes metre by metre (for a picture); points: every
	 * route as points every 10 m.
	 */
	void CheckLandings(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It && !Director; ++It)
		{
			Director = *It;
		}
		if (!Traffic || !Director || !UTaxiGraphData::ForWorld(World))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.CheckPlanned landings: no traffic, traffic director or taxi network here"));
			return;
		}
		TArray<FString> Ends = { TEXT("27"), TEXT("06"), TEXT("18C"), TEXT("18R"), TEXT("18L") };
		if (Args.Num() > 1 && Args[1] != TEXT("all") && Args[1] != TEXT("show") && Args[1] != TEXT("points"))
		{
			Ends = { Args[1] };
		}
		const bool bPoints = Args.Contains(TEXT("points"));
		TArray<FString> Show;
		const int32 ShowAt = Args.IndexOfByKey(TEXT("show"));
		if (ShowAt != INDEX_NONE && Args.IsValidIndex(ShowAt + 1))
		{
			Args[ShowAt + 1].ParseIntoArray(Show, TEXT("+"));
		}
		UAircraftTypeData* Narrow = NewObject<UAircraftTypeData>(GetTransientPackage());
		UAircraftTypeData* Wide = NewObject<UAircraftTypeData>(GetTransientPackage());
		Wide->AerodromeCode = EAerodromeCode::E;
		Wide->WingspanM = 64.8f;
		Wide->LengthM = 73.9f;
		auto Crossings = [](const ATaxiRoute* Route)
		{
			FString Result;
			for (const FTaxiStop& Stop : Route->GetAllStops())
			{
				Result += Stop.Name.ToString().StartsWith(TEXT("Runway crossing ")) ? Stop.Name.ToString().RightChop(16) + TEXT(" ") : FString();
			}
			return Result.IsEmpty() ? FString(TEXT("none")) : Result.TrimEnd();
		};
		auto Points = [](const TCHAR* What, const ATaxiRoute* Route)
		{
			UE_LOG(LogATC, Display, TEXT("CheckPlanned show: %s"), What);
			for (float Distance = 0.f; Distance <= Route->GetLength(); Distance += 100.f)
			{
				const FVector At = Route->GetLocationAt(Distance);
				UE_LOG(LogATC, Display, TEXT("CheckPlanned show %.0f m (%.1f %.1f): bend %.0f m"), Distance / 100.f, At.X / 100.f, At.Y / 100.f, TightestBendM(Route->Spline, Distance, Distance));
			}
		};
		int32 Planned = 0, Failed = 0, Tight = 0;
		double TotalMs = 0.0, MaxMs = 0.0;
		for (const FString& End : Ends)
		{
			for (const FTrafficGate& Gate : Director->Gates)
			{
				const FString GateName = Gate.Stand.ToString().RightChop(11);
				const FGameplayTag RouteTag = ATrafficDirector::ForRunway(Gate.ArrivalRoute, End);
				if (!RouteTag.IsValid() || (!Show.IsEmpty() && !Show.Contains(GateName)))
				{
					continue;
				}
				const ATaxiRoute* Fixed = Traffic->FindRoute(RouteTag);
				const double StartSeconds = FPlatformTime::Seconds();
				FString What;
				const TArray<ATaxiRoute*> Routes = Traffic->PlanLandingRoutes(RouteTag, Gate.bWideBody ? Wide : Narrow, Gate.Stand, FName(*End),
					Director->TouchdownFromEndM.FindRef(End), false, &What);
				const double Ms = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
				TotalMs += Ms;
				MaxMs = FMath::Max(MaxMs, Ms);
				const FString FixedText = Fixed ? FString::Printf(TEXT("%.0f m, vacated %.0f m down the runway, tightest bend %.0f m, crosses %s"), Fixed->GetLength() / 100.f,
					(Fixed->RunwayBeforeStartCm + Fixed->GetRunwayVacatedCm()) / 100.f, TightestBendM(Fixed->Spline, 0.f, Fixed->GetLength()), *Crossings(Fixed)) : FString(TEXT("none"));
				if (Routes.Num() == 0)
				{
					++Failed;
					UE_LOG(LogATC, Display, TEXT("CheckPlanned LAND %s %s: no route (%s) [fixed: %s]"), *End, *GateName, *What, *FixedText);
					continue;
				}
				++Planned;
				const ATaxiRoute* Own = Routes[0];
				float BendAt = 0.f;
				const float Bend = TightestBendM(Own->Spline, 0.f, Own->GetLength(), &BendAt);
				Tight += Bend < 20.f ? 1 : 0;
				const FVector Where = Own->GetLocationAt(BendAt);
				UE_LOG(LogATC, Display, TEXT("CheckPlanned LAND %s %s (%s): %.0f m, vacated %.0f m down the runway, tightest bend %.0f m at %.0f m (%.0f %.0f), crosses %s [fixed: %s]; %s%s"),
					*End, *GateName, Gate.bWideBody ? TEXT("wide") : TEXT("narrow"), Own->GetLength() / 100.f, (Own->RunwayBeforeStartCm + Own->GetRunwayVacatedCm()) / 100.f,
					Bend, BendAt / 100.f, Where.X / 100.f, Where.Y / 100.f, *Crossings(Own), *FixedText, *What, Bend < 20.f ? TEXT(" <-") : TEXT(""));
				if (bPoints)
				{
					// The whole way as points every 10 m (for a picture)
					FString Line;
					for (const ATaxiRoute* Each : Routes)
					{
						for (float Distance = 0.f; Distance <= Each->GetLength(); Distance += 1000.f)
						{
							const FVector At = Each->GetLocationAt(Distance);
							Line += FString::Printf(TEXT("%.1f %.1f;"), At.X / 100.f, At.Y / 100.f);
						}
					}
					UE_LOG(LogATC, Display, TEXT("CheckPlanned LPOINTS %s %s: %s"), *End, *GateName, *Line);
				}
				if (!Show.IsEmpty())
				{
					for (int32 Index = 0; Index < Routes.Num(); ++Index)
					{
						Points(*FString::Printf(TEXT("planned %s %d"), *GateName, Index), Routes[Index]);
					}
					if (Fixed)
					{
						Points(*FString::Printf(TEXT("fixed %s"), *GateName), Fixed);
					}
				}
				for (ATaxiRoute* Each : Routes)
				{
					Each->Destroy();
				}
			}
		}
		UE_LOG(LogATC, Display, TEXT("CheckPlanned landings: %d planned, %d without a way, %d with a bend under 20 m; %.1f ms on average, %.1f ms at most"),
			Planned, Failed, Tight, Planned + Failed > 0 ? TotalMs / (Planned + Failed) : 0.0, MaxMs);
	}

	/**
	 * ATC.CheckPlanned [departures | arrivals]: how smooth the change from one spline onto the next is. Departures: every
	 * gate's pushback onto the route planned from where it ends (the turn between the nose and the route's start, the
	 * tightest bend in its first 150 m). Arrivals: every arrival lane's planned way in (the tightest bend within 25 m of
	 * where it leaves the fixed route and where it joins it again). The routes are made and removed again.
	 */
	/**
	 * ATC.CheckPlanned takeoffs [<runway> | all] [points | whole]: every gate's departure planned over the network from its pushback to that
	 * runway (all: 24, 36L and 36C), for its own size of aircraft: length, runways it crosses, the time it took.
	 */
	void CheckTakeoffs(const TArray<FString>& Args, UWorld* World)
	{
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		ATrafficDirector* Director = nullptr;
		for (TActorIterator<ATrafficDirector> It(World); It && !Director; ++It)
		{
			Director = *It;
		}
		if (!Traffic || !Director || !UTaxiGraphData::ForWorld(World))
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.CheckPlanned takeoffs: no traffic, traffic director or taxi network here"));
			return;
		}
		const TArray<FString> Runways = Args.Num() > 1 && Args[1] != TEXT("all") && Args[1] != TEXT("points") && Args[1] != TEXT("whole") ? TArray<FString>{ Args[1] }
			: TArray<FString>{ TEXT("24"), TEXT("36L"), TEXT("36C") };
		// points: the last 800 m of every route (to the line-up on the runway) every 5 m, to lay over the painted lines
		const bool bPoints = Args.Contains(TEXT("points")) || Args.Contains(TEXT("whole"));
		const bool bWhole = Args.Contains(TEXT("whole"));   // the whole route every 10 m
		UAircraftTypeData* Narrow = NewObject<UAircraftTypeData>(GetTransientPackage());
		UAircraftTypeData* Wide = NewObject<UAircraftTypeData>(GetTransientPackage());
		Wide->AerodromeCode = EAerodromeCode::E;
		Wide->WingspanM = 64.8f;
		Wide->LengthM = 73.9f;
		int32 Planned = 0, Failed = 0, OwnPush = 0;
		double Saved = 0.0;
		double TotalMs = 0.0, MaxMs = 0.0;
		for (const FString& Runway : Runways)
		{
			for (const FTrafficGate& Gate : Director->Gates)
			{
				const FString GateName = Gate.Stand.ToString().RightChop(11);
				const FGameplayTag RouteTag = ATrafficDirector::ForRunway(Gate.DepartureRoute, Runway);
				const double StartSeconds = FPlatformTime::Seconds();
				// From the stand, with the pushback that suits the runway (step C): the stand's own or the planner's
				const AStand* Stand = Traffic->FindStand(Gate.Stand);
				const FPlannedDeparture Departure = RouteTag.IsValid() && Stand
					? Traffic->PlanDepartureFromStand(Stand, Stand->FindPushbackRoute(Gate.PushbackOption), RouteTag, Gate.bWideBody ? Wide : Narrow) : FPlannedDeparture();
				ATaxiRoute* Route = Departure.Taxi;
				const double Ms = (FPlatformTime::Seconds() - StartSeconds) * 1000.0;
				if (Departure.bOwnPush && Departure.Push)
				{
					++OwnPush;
					Saved += Departure.FixedTaxiM >= 0.f ? Departure.FixedTaxiM - Departure.TaxiM : 0.f;
					if (bPoints)
					{
						FString PushPoints;
						for (float Distance = 0.f; Distance <= Departure.Push->GetLength(); Distance += 200.f)
						{
							const FVector At = Departure.Push->GetLocationAt(Distance);
							PushPoints += FString::Printf(TEXT("%.1f %.1f;"), At.X / 100.f, At.Y / 100.f);
						}
						UE_LOG(LogATC, Display, TEXT("CheckPlanned PUSH %s %s: %s"), *Runway, *GateName, *PushPoints);
					}
					Departure.Push->Destroy();
				}
				TotalMs += Ms;
				MaxMs = FMath::Max(MaxMs, Ms);
				if (!Route)
				{
					++Failed;
					UE_LOG(LogATC, Display, TEXT("CheckPlanned TAKEOFF %s %s: no route%s"), *Runway, *GateName, RouteTag.IsValid() ? TEXT("") : TEXT(" (no route tag: ATCSimTags.ini)"));
					continue;
				}
				++Planned;
				FString Crosses;
				for (const FTaxiStop& Stop : Route->GetAllStops())
				{
					Crosses += Stop.Name.ToString().StartsWith(TEXT("Runway crossing ")) ? Stop.Name.ToString().RightChop(16) + TEXT(" ") : FString();
				}
				UE_LOG(LogATC, Display, TEXT("CheckPlanned TAKEOFF %s %s: %.0f m, crosses %s, %.1f ms; pushback %s"), *Runway, *GateName, Route->GetLength() / 100.f,
					Crosses.IsEmpty() ? TEXT("none") : *Crosses.TrimEnd(), Ms, Departure.bOwnPush
					? *FString::Printf(TEXT("planned, facing %s (the stand's own: %s)"), *Departure.Face,
						Departure.FixedTaxiM < 0.f ? TEXT("no way") : *FString::Printf(TEXT("%.0f m"), Departure.FixedTaxiM))
					: TEXT("the stand's own"));
				if (bPoints)
				{
					FString Points;
					for (float Distance = bWhole ? 0.f : FMath::Max(Route->GetLength() - 80000.f, 0.f); Distance <= Route->GetLength(); Distance += bWhole ? 1000.f : 500.f)
					{
						const FVector At = Route->GetLocationAt(Distance);
						Points += FString::Printf(TEXT("%.1f %.1f;"), At.X / 100.f, At.Y / 100.f);
					}
					UE_LOG(LogATC, Display, TEXT("CheckPlanned POINTS %s %s: %s"), *Runway, *GateName, *Points);
				}
				Route->Destroy();
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.CheckPlanned takeoffs: %d planned, %d without a route; %.1f ms on average, %.1f ms at most; %d pushed back the other way (planned), %.0f m less taxiing"),
			Planned, Failed, Planned + Failed > 0 ? TotalMs / (Planned + Failed) : 0.0, MaxMs, OwnPush, Saved);
	}

	void CheckPlanned(const TArray<FString>& Args, UWorld* World)
	{
		if (Args.Num() > 0 && Args[0] == TEXT("landings"))
		{
			CheckLandings(Args, World);
			return;
		}
		if (Args.Num() > 0 && Args[0] == TEXT("takeoffs"))
		{
			CheckTakeoffs(Args, World);
			return;
		}
		UTrafficSubsystem* Traffic = World ? World->GetSubsystem<UTrafficSubsystem>() : nullptr;
		const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(World);
		if (!Traffic || !Graph)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.CheckPlanned: no traffic or no taxi network here"));
			return;
		}
		const bool bDepartures = Args.Num() == 0 || Args[0] != TEXT("arrivals");
		const bool bArrivals = Args.Num() == 0 || Args[0] != TEXT("departures");
		// show <route tag>[+<route tag>...]: those routes (not a comma: -ExecCmds splits there), with their bends metre by metre around the changes and their spline points there
		TArray<FString> Show;
		if (Args.Num() > 1 && Args[0] == TEXT("show"))
		{
			Args[1].ParseIntoArray(Show, TEXT("+"));
		}
		auto Profile = [](const USplineComponent* Spline, float FromCm, float ToCm)
		{
			for (float Distance = FMath::Max(FromCm, 0.f); Distance <= FMath::Min(ToCm, Spline->GetSplineLength()); Distance += 100.f)
			{
				const FVector At = Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
				UE_LOG(LogATC, Display, TEXT("CheckPlanned show %.0f m (%.1f %.1f): bend %.0f m"), Distance / 100.f, At.X / 100.f, At.Y / 100.f, TightestBendM(Spline, Distance, Distance));
			}
			for (int32 Point = 0; Point < Spline->GetNumberOfSplinePoints(); ++Point)
			{
				const float Distance = Spline->GetDistanceAlongSplineAtSplinePoint(Point);
				if (Distance >= FromCm && Distance <= ToCm)
				{
					const FVector Arrive = Spline->GetArriveTangentAtSplinePoint(Point, ESplineCoordinateSpace::World);
					const FVector Leave = Spline->GetLeaveTangentAtSplinePoint(Point, ESplineCoordinateSpace::World);
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show point %d at %.1f m: arrive %.1f m %.1f deg, leave %.1f m %.1f deg"), Point, Distance / 100.f,
						Arrive.Size() / 100.f, FMath::RadiansToDegrees(FMath::Atan2(Arrive.Y, Arrive.X)), Leave.Size() / 100.f, FMath::RadiansToDegrees(FMath::Atan2(Leave.Y, Leave.X)));
				}
			}
		};
		TArray<ATaxiRoute*> Routes = Traffic->GetAllRoutes();
		Routes.RemoveAll([&Show](const ATaxiRoute* Route) { return !Route || Route->bTemporary || (!Show.IsEmpty() && !Show.Contains(Route->RouteTag.ToString())); });
		Routes.Sort([](const ATaxiRoute& A, const ATaxiRoute& B) { return A.RouteTag.ToString() < B.RouteTag.ToString(); });
		int32 Checked = 0, Turned = 0, Tight = 0, Failed = 0;
		for (ATaxiRoute* Fixed : Routes)
		{
			const FString Name = Fixed->RouteTag.ToString();
			TArray<FString> Parts;
			Name.ParseIntoArray(Parts, TEXT("."));
			if (Parts.Num() < 4)
			{
				continue;
			}
			const FName Stand(*FString::Printf(TEXT("Stand.%s.%s"), *Parts[1], *Parts[2]));
			if (bDepartures && Parts.Num() == 4 && Parts[3].StartsWith(TEXT("Rwy")))
			{
				ATaxiRoute* Push = Traffic->FindRoute(Tag(FString::Printf(TEXT("Route.%s.%s.Pushback"), *Parts[1], *Parts[2])));
				ATaxiRoute* Planned = Push ? Traffic->PlanDepartureRoute(Push, Fixed->RouteTag, nullptr, Stand) : nullptr;
				if (!Planned)
				{
					++Failed;
					UE_LOG(LogATC, Display, TEXT("CheckPlanned DEP %s: no planned route"), *Name);
					continue;
				}
				// The nose at the end of the pushback (its last 2 m: a clamped end has no direction) against the route's first 2 m
				const FVector2D Nose = -FVector2D(Push->GetLocationAt(Push->GetLength()) - Push->GetLocationAt(Push->GetLength() - 200.f)).GetSafeNormal();
				const FVector2D Start = FVector2D(Planned->GetLocationAt(200.f) - Planned->GetLocationAt(0.f)).GetSafeNormal();
				const float TurnDeg = FMath::RadiansToDegrees(FMath::Abs(FMath::Atan2(FVector2D::CrossProduct(Nose, Start), FVector2D::DotProduct(Nose, Start))));
				const float Gap = FVector::Dist2D(Planned->GetLocationAt(0.f), Push->GetLocationAt(Push->GetLength()));
				float AtCm = 0.f;
				const float BendM = TightestBendM(Planned->Spline, 0.f, 15000.f, &AtCm);
				float WholeAtCm = 0.f;
				const float WholeM = TightestBendM(Planned->Spline, 0.f, Planned->GetLength(), &WholeAtCm);
				// The fixed route starts where the pushback ends too: the same for it
				const float FixedM = TightestBendM(Fixed->Spline, 0.f, 15000.f);
				const float FixedWholeM = TightestBendM(Fixed->Spline, 0.f, Fixed->GetLength());
				++Checked;
				Turned += TurnDeg > 5.f ? 1 : 0;
				Tight += BendM < 20.f ? 1 : 0;
				const FVector Where = Planned->GetLocationAt(AtCm), WholeWhere = Planned->GetLocationAt(WholeAtCm);
				// The runways it crosses on the way
				auto Crossings = [](const ATaxiRoute* Route)
				{
					FString Result;
					for (const FTaxiStop& Stop : Route->GetAllStops())
					{
						Result += Stop.Name.ToString().StartsWith(TEXT("Runway crossing ")) ? Stop.Name.ToString().RightChop(16) + TEXT(" ") : FString();
					}
					return Result.IsEmpty() ? FString(TEXT("none")) : Result.TrimEnd();
				};
				UE_LOG(LogATC, Display, TEXT("CheckPlanned DEP %s: turn at the start %.1f deg, gap %.1f m, tightest bend in the first 150 m %.0f m at %.0f m (%.0f %.0f) [fixed %.0f m], whole route %.0f m at %.0f m of %.0f m (%.0f %.0f) [fixed %.0f m of %.0f m], crosses %s [fixed %s]%s"),
					*Name, TurnDeg, Gap / 100.f, BendM, AtCm / 100.f, Where.X / 100.f, Where.Y / 100.f, FixedM, WholeM, WholeAtCm / 100.f, Planned->GetLength() / 100.f,
					WholeWhere.X / 100.f, WholeWhere.Y / 100.f, FixedWholeM, Fixed->GetLength() / 100.f, *Crossings(Planned), *Crossings(Fixed),
					TurnDeg > 5.f || BendM < 20.f ? TEXT(" <-") : TEXT(""));
				if (!Show.IsEmpty())
				{
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show: the planned route"));
					Profile(Planned->Spline, 0.f, Planned->GetLength());
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show: the pushback"));
					Profile(Push->Spline, 0.f, Push->GetLength());
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show: the fixed route"));
					Profile(Fixed->Spline, 0.f, 20000.f);
				}
				Planned->Destroy();
			}
			else if (bArrivals && Parts.Last().StartsWith(TEXT("Arr")))
			{
				FString Why;
				ATaxiRoute* Planned = ATCTaxiPlanner::SpawnArrivalRoute(World, *Graph, Fixed, nullptr, &Why);
				if (!Planned)
				{
					UE_LOG(LogATC, Display, TEXT("CheckPlanned ARR %s: stays the fixed route (%s)"), *Name, *Why);
					continue;
				}
				// "<head> m of the fixed route to the runway exit, <middle> m planned ..."
				TArray<FString> Words;
				Why.ParseIntoArrayWS(Words);
				const float LeaveCm = Words.Num() > 0 ? FCString::Atof(*Words[0]) * 100.f : 0.f;
				const int32 Planned1 = Why.Find(TEXT("route to the runway exit, "));
				const float MiddleCm = Planned1 != INDEX_NONE ? FCString::Atof(*Why.Mid(Planned1 + 26)) * 100.f : 0.f;
				float LeaveAt = 0.f, JoinAt = 0.f;
				const float LeaveM = TightestBendM(Planned->Spline, LeaveCm - 2500.f, LeaveCm + 2500.f, &LeaveAt);
				const float JoinM = TightestBendM(Planned->Spline, LeaveCm + MiddleCm - 2500.f, LeaveCm + MiddleCm + 2500.f, &JoinAt);
				const float MiddleM = TightestBendM(Planned->Spline, LeaveCm, LeaveCm + MiddleCm);
				++Checked;
				Tight += FMath::Min(LeaveM, JoinM) < 20.f ? 1 : 0;
				const FVector L = Planned->GetLocationAt(LeaveAt), J = Planned->GetLocationAt(JoinAt);
				// The fixed route at the same places
				auto FixedNear = [Fixed](const FVector& Point)
				{
					const float Along = UAircraftMovementComponent::GetDistanceClosestTo(Fixed->Spline, Point);
					return TightestBendM(Fixed->Spline, Along - 2500.f, Along + 2500.f);
				};
				UE_LOG(LogATC, Display, TEXT("CheckPlanned ARR %s: leaves the fixed route at %.0f m, tightest bend there %.0f m (%.0f %.0f) [fixed %.0f m]; joins it again at %.0f m, tightest bend there %.0f m (%.0f %.0f) [fixed %.0f m]; planned part %.0f m%s"),
					*Name, LeaveCm / 100.f, LeaveM, L.X / 100.f, L.Y / 100.f, FixedNear(L), (LeaveCm + MiddleCm) / 100.f, JoinM, J.X / 100.f, J.Y / 100.f, FixedNear(J), MiddleM,
					FMath::Min(LeaveM, JoinM) < 20.f ? TEXT(" <-") : TEXT(""));
				if (!Show.IsEmpty())
				{
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show: the planned route"));
					Profile(Planned->Spline, LeaveCm - 6000.f, LeaveCm + MiddleCm + 6000.f);
					UE_LOG(LogATC, Display, TEXT("CheckPlanned show: the fixed route"));
					Profile(Fixed->Spline, UAircraftMovementComponent::GetDistanceClosestTo(Fixed->Spline, L) - 6000.f,
						UAircraftMovementComponent::GetDistanceClosestTo(Fixed->Spline, J) + 6000.f);
				}
				Planned->Destroy();
			}
		}
		UE_LOG(LogATC, Display, TEXT("CheckPlanned: %d checked, %d turn more than 5 deg at the start, %d with a bend under 20 m at a change of spline, %d without a planned route (landing runway %s)"),
			Checked, Turned, Tight, Failed, *Traffic->LandingRunwayEnd.ToString());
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
		// "dir <compass degrees> [pitch] [field of view]": look that way from where you are (north 0, east 90), for views all round
		if (Args[0] == TEXT("dir") && Args.Num() > 1)
		{
			const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
			const float North = Traffic && Traffic->NorthYawDeg.IsSet() ? Traffic->NorthYawDeg.GetValue() : 0.f;
			const FRotator Look(Args.Num() > 2 ? FCString::Atof(*Args[2]) : -3.f, North + FCString::Atof(*Args[1]), 0.f);
			Controller->SetControlRotation(Look);
			if (APawn* Pawn = Controller->GetPawn())
			{
				Pawn->SetActorRotation(Look);
				// 5th number: step that many metres forward (out through the glass of the cab, for a clear view)
				if (Args.Num() > 4)
				{
					Pawn->AddActorWorldOffset(Look.Vector().GetSafeNormal2D() * FCString::Atof(*Args[4]) * 100.f);
				}
			}
			if (Args.Num() > 3)
			{
				Controller->PlayerCameraManager->SetFOV(FCString::Atof(*Args[3]));
			}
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

	/**
	 * ATC.Roads [number | show [seconds] | watch <number | tunnel> [metres] | look <x> <y> <z> <yaw> <pitch>]: the traffic on the
	 * roads of the airport. Alone: how it is doing; a number: that many vehicles again; show: draw the network; watch: follow a
	 * vehicle from behind (tunnel: one that drives into a tunnel soon); look: a camera at a place (metres, degrees). Back: ATC.Tower.
	 */
	void Roads(const TArray<FString>& Args, UWorld* World)
	{
		URoadTrafficSubsystem* Traffic = World ? World->GetSubsystem<URoadTrafficSubsystem>() : nullptr;
		if (!Traffic)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Roads: only while playing"));
			return;
		}
		if (Args.Num() > 0 && Args[0] == TEXT("show"))
		{
			Traffic->Show(Args.Num() > 1 ? FCString::Atof(*Args[1]) : 60.f);
			return;
		}
		APlayerController* Player = World->GetFirstPlayerController();
		auto RoadCamera = [World]()
		{
			ACameraActor* Camera = nullptr;
			for (TActorIterator<ACameraActor> It(World); It && !Camera; ++It)
			{
				Camera = It->Tags.Contains(TEXT("ATC.RoadWatch")) ? *It : nullptr;
			}
			if (!Camera)
			{
				FActorSpawnParameters Params;
				Params.ObjectFlags |= RF_Transient;
				Camera = World->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
				Camera->Tags.Add(TEXT("ATC.RoadWatch"));
				Camera->GetCameraComponent()->bConstrainAspectRatio = false;
				Camera->GetCameraComponent()->SetFieldOfView(60.f);
			}
			return Camera;
		};
		if (Args.Num() > 5 && Args[0] == TEXT("look") && Player)
		{
			ACameraActor* Camera = RoadCamera();
			Camera->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
			Camera->SetActorLocationAndRotation(FVector(FCString::Atod(*Args[1]), FCString::Atod(*Args[2]), FCString::Atod(*Args[3])) * 100.0,
				FRotator(FCString::Atof(*Args[5]), FCString::Atof(*Args[4]), 0.f));
			Player->SetViewTargetWithBlend(Camera);
			return;
		}
		if (Args.Num() > 1 && Args[0] == TEXT("watch"))
		{
			const int32 Number = Args[1] == TEXT("tunnel") ? Traffic->FindTunnelAhead(400.f) : FCString::Atoi(*Args[1]);
			AGroundVehicle* Vehicle = Traffic->GetVehicle(Number);
			if (!Vehicle || !Player)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Roads watch: no vehicle %s (0..%d)"), *Args[1], Traffic->GetNumVehicles() - 1);
				return;
			}
			ACameraActor* Camera = RoadCamera();
			const float Metres = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 18.f;
			const FVector Offset(-Metres * 100.f, -Metres * 35.f, Metres * 40.f);
			Camera->AttachToActor(Vehicle, FAttachmentTransformRules::KeepRelativeTransform);
			Camera->SetActorRelativeLocation(Offset);
			Camera->SetActorRelativeRotation((FVector(0.f, 0.f, 150.f) - Offset).Rotation());
			Player->SetViewTargetWithBlend(Camera);
			UE_LOG(LogATC, Display, TEXT("ATC.Roads: watching vehicle %d (%s) from %.0f m, at %.0f %.0f %.1f m"), Number, *Vehicle->Body->GetStaticMesh()->GetName(), Metres,
				Vehicle->GetActorLocation().X / 100.0, Vehicle->GetActorLocation().Y / 100.0, Vehicle->GetActorLocation().Z / 100.0);
			return;
		}
		if (Args.Num() > 0 && Args[0].IsNumeric())
		{
			Traffic->Respawn(FCString::Atoi(*Args[0]));
		}
		UE_LOG(LogATC, Display, TEXT("ATC.Roads: %s"), *Traffic->Describe());
	}

	/** ATC.Buses [watch | top [number] [metres]]: the platform buses (stands without a jet bridge); watch: beside a bus, top: above it (no number: one at an aircraft). */
	void Buses(const TArray<FString>& Args, UWorld* World)
	{
		UPlatformBusSubsystem* Platform = World ? World->GetSubsystem<UPlatformBusSubsystem>() : nullptr;
		if (!Platform)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Buses: only while playing"));
			return;
		}
		APlayerController* Player = World->GetFirstPlayerController();
		if (Args.Num() > 1 && Args[0] == TEXT("turn"))
		{
			const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>();
			AATCAircraft* Aircraft = Traffic ? Cast<AATCAircraft>(Traffic->FindAircraft(FName(*Args[1]))) : nullptr;
			const bool bStarted = Aircraft && Platform->RestartTurn(Aircraft);
			UE_LOG(LogATC, Display, TEXT("ATC.Buses turn %s: %s"), *Args[1], bStarted ? TEXT("buses on their way, passengers off and on again") : TEXT("not on a stand without a jet bridge"));
			return;
		}
		if (Args.Num() > 0 && (Args[0] == TEXT("watch") || Args[0] == TEXT("top")) && Player)
		{
			const int32 Given = Args.Num() > 1 ? FCString::Atoi(*Args[1]) : -1;
			const int32 Number = Given >= 0 ? Given : Platform->FindBusy();   // -1: one at an aircraft
			AGroundVehicle* Bus = Platform->GetBus(Number);
			if (!Bus)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Buses watch: no bus %d (0..%d)"), Number, Platform->GetNumBuses() - 1);
				return;
			}
			ACameraActor* Camera = nullptr;
			for (TActorIterator<ACameraActor> It(World); It && !Camera; ++It)
			{
				Camera = It->Tags.Contains(TEXT("ATC.RoadWatch")) ? *It : nullptr;
			}
			if (!Camera)
			{
				FActorSpawnParameters Params;
				Params.ObjectFlags |= RF_Transient;
				Camera = World->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
				Camera->Tags.Add(TEXT("ATC.RoadWatch"));
				Camera->GetCameraComponent()->bConstrainAspectRatio = false;
				Camera->GetCameraComponent()->SetFieldOfView(60.f);
			}
			// watch: behind and beside it; top: straight down from above
			const bool bTop = Args[0] == TEXT("top");
			const float Metres = Args.Num() > 2 ? FCString::Atof(*Args[2]) : bTop ? 60.f : 30.f;
			const FVector Offset = bTop ? FVector(0.f, 0.f, Metres * 100.f) : FVector(-Metres * 100.f, -Metres * 45.f, Metres * 45.f);
			Camera->AttachToActor(Bus, FAttachmentTransformRules::KeepRelativeTransform);
			Camera->SetActorRelativeLocation(Offset);
			Camera->SetActorRelativeRotation(bTop ? FRotator(-90.f, 0.f, 0.f) : (FVector(0.f, 0.f, 150.f) - Offset).Rotation());
			Player->SetViewTargetWithBlend(Camera);
			UE_LOG(LogATC, Display, TEXT("ATC.Buses: watching %s from %.0f m, at %.0f %.0f m"), *Platform->DescribeBus(Number), Metres, Bus->GetActorLocation().X / 100.0,
				Bus->GetActorLocation().Y / 100.0);
			return;
		}
		UE_LOG(LogATC, Display, TEXT("ATC.Buses: %s"), *Platform->Describe());
		for (int32 Index = 0; Args.Num() > 0 && Args[0] == TEXT("list") && Index < Platform->GetNumBuses(); ++Index)
		{
			UE_LOG(LogATC, Display, TEXT("ATC.Buses: %s"), *Platform->DescribeBus(Index));
		}
	}

	/** ATC.Scenery [0|1]: the buildings around the airport from OpenStreetMap (actors with tag ATCScenery) off or on; alone: count them. */
	void Scenery(const TArray<FString>& Args, UWorld* World)
	{
		int32 Count = 0;
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			if (!It->Tags.Contains(TEXT("ATCScenery")))
			{
				continue;
			}
			++Count;
			if (Args.Num() > 0)
			{
				It->SetActorHiddenInGame(FCString::Atoi(*Args[0]) == 0);
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.Scenery: %d tiles%s"), Count, Args.Num() > 0 ? (FCString::Atoi(*Args[0]) ? TEXT(" on") : TEXT(" off")) : TEXT(""));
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

	/** ATC.Routes: how many routes there are, fixed and planned, and planned routes that nobody uses any more (left over). */
	void Routes(const TArray<FString>& Args, UWorld* World)
	{
		const UAircraftSpawnSubsystem* Spawner = World ? World->GetSubsystem<UAircraftSpawnSubsystem>() : nullptr;
		int32 Fixed = 0, Planned = 0, LeftOver = 0;
		for (TActorIterator<ATaxiRoute> It(World); It; ++It)
		{
			if (!It->bTemporary)
			{
				++Fixed;
				continue;
			}
			++Planned;
			bool bUsed = Spawner && Spawner->UsesRoute(*It);
			for (TActorIterator<AATCAircraft> Aircraft(World); Aircraft && !bUsed; ++Aircraft)
			{
				bUsed = Aircraft->UsesRoute(*It);
			}
			if (!bUsed)
			{
				++LeftOver;
				UE_LOG(LogATC, Display, TEXT("ATC.Routes: left over %s (%s)"), *It->RouteTag.ToString(), *It->GetName());
			}
		}
		UE_LOG(LogATC, Display, TEXT("ATC.Routes: %d routes: %d fixed, %d planned (%d in use, %d left over)"), Fixed + Planned, Fixed, Planned, Planned - LeftOver, LeftOver);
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

	/** ATC.TopView <x m> <y m> <height m> | off: looks straight down from there (north-west up, as the plots); off = back to the pawn. */
	void TopView(const TArray<FString>& Args, UWorld* World)
	{
		APlayerController* Player = World ? World->GetFirstPlayerController() : nullptr;
		if (!Player)
		{
			return;
		}
		ACameraActor* Camera = nullptr;
		for (TActorIterator<ACameraActor> It(World); It; ++It)
		{
			if (It->ActorHasTag(TEXT("ATC.TopView")))
			{
				Camera = *It;
			}
		}
		const bool bFollow = Args.Num() > 0 && Args[0] == TEXT("follow");
		if (Args.Num() < 3 && !bFollow)
		{
			Player->SetViewTargetWithBlend(Player->GetPawn());
			UE_LOG(LogATC, Display, TEXT("ATC.TopView: off"));
			return;
		}
		if (!Camera)
		{
			FActorSpawnParameters Params;
			Params.ObjectFlags |= RF_Transient;
			Camera = World->SpawnActor<ACameraActor>(FVector::ZeroVector, FRotator::ZeroRotator, Params);
			Camera->Tags.Add(TEXT("ATC.TopView"));
			Camera->GetCameraComponent()->bConstrainAspectRatio = false;
			Camera->GetRootComponent()->SetUsingAbsoluteRotation(true);
		}
		Camera->DetachFromActor(FDetachmentTransformRules::KeepWorldTransform);
		// Screen up = -Y, screen right = +X: as the pictures of the taxi network
		const FRotator Down(-89.9f, -90.f, 0.f);
		if (bFollow)
		{
			// Above an aircraft: by callsign, or "planned": the first one taxiing over a planned route
			const FString Who = Args.Num() > 1 ? Args[1] : TEXT("planned");
			const float HeightM = Args.Num() > 2 ? FCString::Atof(*Args[2]) : 300.f;
			AActor* Target = nullptr;
			if (Who == TEXT("planned"))
			{
				for (TActorIterator<AATCAircraft> It(World); It && !Target; ++It)
				{
					const UTaxiControllerComponent* Taxi = It->TaxiController;
					if (Taxi && Taxi->GetTemporaryRoute() && Taxi->GetState() == ETaxiState::Taxiing)
					{
						Target = *It;
					}
				}
			}
			else if (const UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>())
			{
				Target = Traffic->FindAircraft(FName(*Who));
			}
			if (!Target)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.TopView: no aircraft %s"), *Who);
				return;
			}
			Camera->AttachToActor(Target, FAttachmentTransformRules::SnapToTargetNotIncludingScale);
			Camera->SetActorRelativeLocation(FVector(0.f, 0.f, HeightM * ATCUnits::MetersToCm));
			Camera->SetActorRotation(Down);
			Player->SetViewTargetWithBlend(Camera);
			// Its own route as a wide white band under the coloured taxi lines: a line leaving the band = it steers onto the next one
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Target);
			const ATaxiRoute* Route = Aircraft && Aircraft->TaxiController ? Aircraft->TaxiController->GetTemporaryRoute() : nullptr;
			if (Route && Route->Spline)
			{
				const USplineComponent* Spline = Route->Spline;
				const FVector Lift(0.f, 0.f, 25.f);
				for (float Along = 0.f; Along < Spline->GetSplineLength(); Along += 200.f)
				{
					const float To = FMath::Min(Along + 200.f, Spline->GetSplineLength());
					DrawDebugLine(World, Spline->GetLocationAtDistanceAlongSpline(Along, ESplineCoordinateSpace::World) + Lift,
						Spline->GetLocationAtDistanceAlongSpline(To, ESplineCoordinateSpace::World) + Lift, FColor::White, true, -1.f, 0, 300.f);
				}
			}
			UE_LOG(LogATC, Display, TEXT("ATC.TopView: following %s from %.0f m up%s"), *Target->GetName(), HeightM, Route ? TEXT(", its route in white") : TEXT(""));
			return;
		}
		const FVector Where(FCString::Atof(*Args[0]), FCString::Atof(*Args[1]), FCString::Atof(*Args[2]));
		Camera->SetActorLocationAndRotation(Where * ATCUnits::MetersToCm, Down);
		Player->SetViewTargetWithBlend(Camera);
		UE_LOG(LogATC, Display, TEXT("ATC.TopView: %.0f %.0f m, %.0f m up"), Where.X, Where.Y, Where.Z);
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

	/** ATC.Film <name> <seconds> [every s]: a screenshot every that many game seconds (0.1) into Saved/Screenshots/ATC/<name>/f_00001.png ..., for a video. */
	void Film(const TArray<FString>& Args, UWorld* World)
	{
		if (!World || Args.Num() < 2)
		{
			UE_LOG(LogATC, Warning, TEXT("ATC.Film <name> <seconds> [every s]"));
			return;
		}
		const FString Folder = FPaths::ProjectSavedDir() / TEXT("Screenshots/ATC") / Args[0];
		const double End = World->GetTimeSeconds() + FCString::Atof(*Args[1]);
		const float Every = Args.Num() > 2 ? FMath::Max(FCString::Atof(*Args[2]), 0.01f) : 0.1f;
		// Every frame the same step of game time and a screenshot of each: an even video, however slow the screenshots are
		const bool bWasFixed = FApp::UseFixedTimeStep();
		const double OldStep = FApp::GetFixedDeltaTime();
		FApp::SetUseFixedTimeStep(true);
		FApp::SetFixedDeltaTime(Every / FMath::Max(World->GetWorldSettings()->GetEffectiveTimeDilation(), 0.01f));
		const TSharedRef<int32> Frames = MakeShared<int32>(0);
		const TWeakObjectPtr<UWorld> WeakWorld(World);
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakWorld, Folder, End, Frames, bWasFixed, OldStep](float)
		{
			const UWorld* Target = WeakWorld.Get();
			if (!Target || Target->GetTimeSeconds() > End)
			{
				FApp::SetUseFixedTimeStep(bWasFixed);
				FApp::SetFixedDeltaTime(OldStep);
				UE_LOG(LogATC, Display, TEXT("ATC.Film: %d frames in %s"), *Frames, *Folder);
				return false;
			}
			FScreenshotRequest::RequestScreenshot(FString::Printf(TEXT("%s/f_%05d.png"), *Folder, ++*Frames), false, false);
			return true;
		}));
		UE_LOG(LogATC, Display, TEXT("ATC.Film: %s for %s s, a frame every %.2f s"), *Folder, *Args[1], Every);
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
	FAutoConsoleCommandWithWorldAndArgs CheckPlannedCommand(TEXT("ATC.CheckPlanned"), TEXT("ATC.CheckPlanned [departures | arrivals | landings [27|06|18C|all]] [show ...]: how smooth the planned routes go on from the pushback and the fixed arrival routes; landings: every gate's landing planned over the network next to its fixed route"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&CheckPlanned));
	FAutoConsoleCommandWithWorldAndArgs TowerCommand(TEXT("ATC.Tower"), TEXT("ATC.Tower <Tower.* tag>: go to a tower position"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Tower));
	FAutoConsoleCommandWithWorldAndArgs KeyCommand(TEXT("ATC.Key"), TEXT("ATC.Key <key> [seconds]: hold a key as if pressed on the keyboard (Right, PageUp, Tab, Two, L ...)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Key));
	FAutoConsoleCommandWithWorldAndArgs CameraCommand(TEXT("ATC.Camera"), TEXT("ATC.Camera [camera id] <Cam.* preset tag | lens index | next | pan tilt [focal mm]>; alone: list the cameras"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Camera));
	FAutoConsoleCommandWithWorldAndArgs LookAtCommand(TEXT("ATC.LookAt"), TEXT("ATC.LookAt <Callsign | Screen<number>> [FOV]: turn the view towards an aircraft (binoculars) or a tower screen"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&LookAt));
	FAutoConsoleCommandWithWorldAndArgs BusesCommand(TEXT("ATC.Buses"), TEXT("ATC.Buses [list | turn <callsign> | watch | top [number, -1 = one at an aircraft] [m]]: the platform buses for the stands without a jet bridge (atc.PlatformBuses)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Buses));
	FAutoConsoleCommandWithWorldAndArgs RoadsCommand(TEXT("ATC.Roads"), TEXT("ATC.Roads [number | show [s] | watch <number | tunnel> [m] | look <x> <y> <z> <yaw> <pitch>]: the traffic on the roads of the airport (atc.RoadVehicles)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Roads));
	FAutoConsoleCommandWithWorldAndArgs SceneryCommand(TEXT("ATC.Scenery"), TEXT("ATC.Scenery [0|1]: the OpenStreetMap buildings around the airport off or on"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Scenery));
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
	FAutoConsoleCommandWithWorldAndArgs RoutesCommand(TEXT("ATC.Routes"), TEXT("ATC.Routes: how many routes, fixed and planned, and planned routes nobody uses any more"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Routes));
	FAutoConsoleCommandWithWorldAndArgs AfterCommand(TEXT("ATC.After"), TEXT("ATC.After <seconds> <command>: run a console command later"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&After));
	FAutoConsoleCommandWithWorldAndArgs StatusCommand(TEXT("ATC.Status"), TEXT("Log clock, sun, weather and all aircraft"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Status));
	FAutoConsoleCommandWithWorldAndArgs ShotCommand(TEXT("ATC.Shot"), TEXT("ATC.Shot <name> [ui]: screenshot to Saved/Screenshots/ATC (ui: with the widgets)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Shot));
	FAutoConsoleCommandWithWorldAndArgs FilmCommand(TEXT("ATC.Film"), TEXT("ATC.Film <name> <seconds> [every s]: screenshots every 0.1 game seconds into Saved/Screenshots/ATC/<name>, for a video"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Film));
	FAutoConsoleCommandWithWorldAndArgs ClaimsCommand(TEXT("ATC.Claims"), TEXT("ATC.Claims [0|1]: show the reserved taxiway stretches (one colour per aircraft, red = waiting)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Claims));
	FAutoConsoleCommandWithWorldAndArgs TopViewCommand(TEXT("ATC.TopView"), TEXT("ATC.TopView <x m> <y m> <height m> | off: look straight down from there (for screenshots)"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&TopView));
	FAutoConsoleCommandWithWorldAndArgs NetworkCommand(TEXT("ATC.Network"),
		TEXT("ATC.Network [plot [callsign] [half size m]]: log the taxi network, every reservation and queue, and the collision monitor; plot = picture in Saved/ATC"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&NetworkStatus));
}
