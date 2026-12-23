// ATC.Op: everything the operator panel and keys do, as a console command (for tests, scripts and a second person at the
// console). Each line it writes starts with "ATC.Op:".

#include "OperatorSubsystem.h"
#include "OperatorPanel.h"
#include "ATCUnits.h"
#include "Containers/Ticker.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "RoadTrafficSubsystem.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Widgets/SWindow.h"

namespace
{
	template <typename TEnum>
	bool ParseEnum(const FString& Text, TEnum& Out, int32 Count)
	{
		if (Text.IsNumeric())
		{
			const int32 Value = FCString::Atoi(*Text);
			if (Value >= 0 && Value < Count)
			{
				Out = TEnum(Value);
				return true;
			}
			return false;
		}
		const UEnum* Enum = StaticEnum<TEnum>();
		for (int32 Index = 0; Index < Count; ++Index)
		{
			if (Enum->GetNameStringByIndex(Index).Equals(Text, ESearchCase::IgnoreCase))
			{
				Out = TEnum(Enum->GetValueByIndex(Index));
				return true;
			}
		}
		return false;
	}

	void Say(const FString& Text)
	{
		UE_LOG(LogATC, Display, TEXT("ATC.Op: %s"), *Text);
	}

	/** A key through Slate as from the keyboard (down now, up a moment later): it takes the path a real key takes. */
	void SlateKey(const FString& Chord)
	{
		if (!FSlateApplication::IsInitialized())
		{
			return;
		}
		TArray<FString> Parts;
		Chord.ParseIntoArray(Parts, TEXT("+"));
		if (Parts.Num() == 0)
		{
			return;
		}
		const FKey Key(*Parts.Last());
		if (!Key.IsValid())
		{
			Say(FString::Printf(TEXT("no key %s"), *Parts.Last()));
			return;
		}
		const bool bCtrl = Parts.ContainsByPredicate([](const FString& Part) { return Part.Equals(TEXT("ctrl"), ESearchCase::IgnoreCase); });
		const bool bAlt = Parts.ContainsByPredicate([](const FString& Part) { return Part.Equals(TEXT("alt"), ESearchCase::IgnoreCase); });
		const bool bShift = Parts.ContainsByPredicate([](const FString& Part) { return Part.Equals(TEXT("shift"), ESearchCase::IgnoreCase); });
		const FModifierKeysState Modifiers(bShift, false, bCtrl, false, bAlt, false, false, false, false);
		auto Send = [](const FKey& What, const FModifierKeysState& State, bool bDown)
		{
			const FKeyEvent Event(What, State, 0, false, 0, 0);
			if (bDown)
			{
				FSlateApplication::Get().ProcessKeyDownEvent(Event);
			}
			else
			{
				FSlateApplication::Get().ProcessKeyUpEvent(Event);
			}
		};
		TArray<FKey> Held;
		if (bCtrl)
		{
			Held.Add(EKeys::LeftControl);
		}
		if (bAlt)
		{
			Held.Add(EKeys::LeftAlt);
		}
		if (bShift)
		{
			Held.Add(EKeys::LeftShift);
		}
		for (const FKey& Modifier : Held)
		{
			Send(Modifier, Modifiers, true);
		}
		// The key a frame later, everything up a moment after: the input sees them as pressed in turn
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Key, Modifiers, Held, Send](float)
		{
			Send(Key, Modifiers, true);
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([Key, Modifiers, Held, Send](float)
			{
				Send(Key, Modifiers, false);
				for (const FKey& Modifier : Held)
				{
					Send(Modifier, FModifierKeysState(), false);
				}
				return false;
			}), 0.25f);
			return false;
		}), 0.1f);
		Say(FString::Printf(TEXT("slate key %s"), *Chord));
	}

	/** The panel as it is drawn (its own window or the panel over the game view) to Saved/Screenshots/ATC/<name>.png. */
	void PanelShot(UOperatorSubsystem* Sub, const FString& Name)
	{
		TSharedPtr<SWidget> Widget = Sub->GetOwnWindow();
		if (!Widget.IsValid() && Sub->GetPanel())
		{
			Widget = Sub->GetPanel()->GetCachedWidget();
		}
		TArray<FColor> Colors;
		FIntVector Size(0, 0, 0);
		if (!Widget.IsValid() || !FSlateApplication::IsInitialized() || !FSlateApplication::Get().TakeScreenshot(Widget.ToSharedRef(), Colors, Size) || Colors.Num() == 0)
		{
			Say(TEXT("shot: no panel to take (ATC.Op panel first)"));
			return;
		}
		for (FColor& Color : Colors)
		{
			Color.A = 255;
		}
		TArray64<uint8> Png;
		FImageUtils::PNGCompressImageArray(Size.X, Size.Y, TArrayView64<const FColor>(Colors.GetData(), Colors.Num()), Png);
		const FString File = FPaths::ProjectSavedDir() / TEXT("Screenshots/ATC") / (Name.IsEmpty() ? FString(TEXT("Operator")) : Name) + TEXT(".png");
		Say(FFileHelper::SaveArrayToFile(Png, *File) ? FString::Printf(TEXT("shot %s (%dx%d)"), *FPaths::ConvertRelativePathToFull(File), Size.X, Size.Y) : TEXT("shot: could not write ") + File);
	}

	void Op(const TArray<FString>& Args, UWorld* World)
	{
		UOperatorSubsystem* Sub = World ? World->GetSubsystem<UOperatorSubsystem>() : nullptr;
		if (!Sub || Args.Num() == 0)
		{
			Say(TEXT("ATC.Op <status | panel [0-8|off] | key <action> | slatekey [ctrl+|alt+]<key> | scenario <1-8|name> [start|stop|remove|restart|set <field> <value>] | weather <preset|random|apply> | time <hour> [smooth] | wind <deg> <kt> | runways [preset|list] | runway <close|open> <rwy> | egg <0|1|2> | mode <training|free> | pause [0|1] | save <name> | load <name> [start] | saves | select <cs> | cmd <cs> <verb> [arg] | density <name> | rate <n> | gen <arrival|departure> [stand] [runway] [type] [airline] | event <name> <start [target] [s]|stop|repeat> | events reset | vr <binoculars|height|highlight|labels|reset> [value] | info [cs] | conflicts>"));
			return;
		}
		const FString What = Args[0].ToLower();
		const FString A1 = Args.Num() > 1 ? Args[1] : FString();
		const FString A2 = Args.Num() > 2 ? Args[2] : FString();
		const FString A3 = Args.Num() > 3 ? Args[3] : FString();
		const FString A4 = Args.Num() > 4 ? Args[4] : FString();
		FString Why;
		if (What == TEXT("status"))
		{
			Sub->Refresh();
			const FOperatorStatus& Status = Sub->GetStatus();
			Say(FString::Printf(TEXT("mode %s%s, scenario %s %s, procedure \"%s\", progress %.0f%%, %.0f s"), Status.Mode == EOperatorMode::Training ? TEXT("Training") : TEXT("Free"),
				Status.bPaused ? TEXT(" PAUSED") : TEXT(""), *Status.Scenario, *Status.ScenarioState, *Status.Procedure, Status.Progress * 100.f, Status.DurationSeconds));
			Say(FString::Printf(TEXT("weather %s; time %s"), *Status.Weather, *Status.Time));
			Say(FString::Printf(TEXT("runways %s; %d aircraft, %d vehicles; panel %s section %d, menu %s"), *Status.Runways, Status.Aircraft, Status.Vehicles,
				Sub->IsInOwnWindow() ? TEXT("own window") : Sub->IsPanelShown() ? TEXT("shown") : TEXT("hidden"), Sub->GetSection(), Sub->IsScenarioMenuOpen() ? TEXT("open") : TEXT("closed")));
			for (const FString& Event : Status.Events)
			{
				Say(TEXT("event ") + Event);
			}
			return;
		}
		if (What == TEXT("panel"))
		{
			Sub->ShowPanel(!A1.Equals(TEXT("off"), ESearchCase::IgnoreCase), A1.IsNumeric() ? FCString::Atoi(*A1) : -1);
			Say(FString::Printf(TEXT("panel %s, section %s"), Sub->IsPanelShown() ? TEXT("shown") : TEXT("hidden"), UOperatorSubsystem::SectionName(Sub->GetSection())));
			return;
		}
		if (What == TEXT("key"))
		{
			EOperatorAction Action;
			if (!ParseEnum(A1, Action, int32(EOperatorAction::Count)))
			{
				Say(TEXT("no action ") + A1);
				return;
			}
			Sub->HandleAction(Action);
			Say(FString::Printf(TEXT("key %s done"), ATCOperator::ActionName(Action)));
			return;
		}
		if (What == TEXT("later"))
		{
			// A command after so many real seconds (ATC.After waits game time, which stands still while paused)
			FString Command;
			for (int32 Index = 2; Index < Args.Num(); ++Index)
			{
				Command += (Index > 2 ? TEXT(" ") : TEXT("")) + Args[Index];
			}
			TWeakObjectPtr<UWorld> WeakWorld = World;
			FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([WeakWorld, Command](float)
			{
				if (WeakWorld.IsValid() && GEngine)
				{
					GEngine->Exec(WeakWorld.Get(), *Command);
				}
				return false;
			}), FMath::Max(FCString::Atof(*A1), 0.01f));
			return;
		}
		if (What == TEXT("shot"))
		{
			PanelShot(Sub, A1);
			return;
		}
		if (What == TEXT("slatekey"))
		{
			SlateKey(A1);
			return;
		}
		if (What == TEXT("scenario"))
		{
			EOperatorScenario Scenario = EOperatorScenario::None;
			if (!ParseEnum(A1, Scenario, 9) || Scenario == EOperatorScenario::None)
			{
				Say(TEXT("no scenario ") + A1);
				return;
			}
			const FString Verb = A2.IsEmpty() ? FString(TEXT("start")) : A2.ToLower();
			if (Verb == TEXT("set"))
			{
				FOperatorScenarioConfig& Config = Sub->EditScenario(Scenario);
				const FString Field = A3.ToLower();
				if (Field == TEXT("type")) { Config.AircraftType = A4.ToUpper(); }
				else if (Field == TEXT("airline")) { Config.Airline = A4.ToUpper(); }
				else if (Field == TEXT("callsign")) { Config.Callsign = A4.ToUpper(); }
				else if (Field == TEXT("registration")) { Config.Registration = A4.ToUpper(); }
				else if (Field == TEXT("stand")) { Config.Stand = A4.ToUpper(); }
				else if (Field == TEXT("runway")) { Config.Runway = A4.ToUpper() == TEXT("-") ? FString() : A4.ToUpper(); }
				else if (Field == TEXT("avoid")) { Config.AvoidTaxiways = A4.ToUpper() == TEXT("-") ? FString() : A4.ToUpper(); }
				else if (Field == TEXT("delay")) { Config.StartDelaySeconds = FCString::Atof(*A4); }
				else if (Field == TEXT("trainee")) { Config.bTraineeClearances = A4 == TEXT("1"); }
				else if (Field == TEXT("density")) { ParseEnum(A4, Config.Density, 5); }
				else if (Field == TEXT("weather")) { Config.bSetWeather = ParseEnum(A4, Config.Weather, 6); }
				else if (Field == TEXT("time")) { Config.bSetTime = true; Config.LocalHour = FCString::Atof(*A4); }
				else { Say(TEXT("fields: type airline callsign registration stand runway avoid delay trainee density weather time")); return; }
				Say(FString::Printf(TEXT("%s: %s = %s"), ATCOperator::ScenarioName(Scenario), *Field, *A4));
				return;
			}
			if (Verb == TEXT("stop") || Verb == TEXT("remove"))
			{
				Sub->StopScenario(Verb == TEXT("remove"));
			}
			else if (Verb == TEXT("restart"))
			{
				Say(Sub->RestartScenario(&Why) ? TEXT("restarting") : TEXT("restart: ") + Why);
			}
			else
			{
				Say(Sub->StartScenario(Scenario, &Why) ? FString::Printf(TEXT("%s started"), ATCOperator::ScenarioName(Scenario)) : TEXT("not started: ") + Why);
			}
			return;
		}
		if (What == TEXT("weather"))
		{
			EOperatorWeather Preset;
			if (A1.Equals(TEXT("random"), ESearchCase::IgnoreCase))
			{
				Sub->RandomizeWeatherAndTime();
			}
			else if (ParseEnum(A1, Preset, 6))
			{
				Sub->ApplyWeatherPreset(Preset);
			}
			else
			{
				Say(TEXT("weather <Clear|Rain|Fog|Thunderstorm|Snow|Overcast|random>"));
				return;
			}
			Say(TEXT("weather ") + Sub->DescribeWeather());
			return;
		}
		if (What == TEXT("time"))
		{
			Sub->SetLocalTime(FCString::Atof(*A1), A2.Equals(TEXT("smooth"), ESearchCase::IgnoreCase));
			Say(TEXT("time ") + Sub->DescribeTime());
			return;
		}
		if (What == TEXT("visibility"))
		{
			Sub->SetVisibility(FCString::Atof(*A1));
			Say(TEXT("weather ") + Sub->DescribeWeather());
			return;
		}
		if (What == TEXT("wind"))
		{
			Sub->SetWind(FCString::Atof(*A1), FCString::Atof(*A2));
			Say(TEXT("weather ") + Sub->DescribeWeather());
			return;
		}
		if (What == TEXT("runways"))
		{
			if (A1.IsEmpty() || A1.Equals(TEXT("list"), ESearchCase::IgnoreCase))
			{
				Say(FString::Printf(TEXT("in use %s, preset %s, presets: %s"), *Sub->DescribeRunways(), *Sub->GetRunwayPreset(), *FString::Join(Sub->GetRunwayPresets(), TEXT(", "))));
				TArray<FString> Status;
				Sub->DescribeRunwayStatus().ParseIntoArray(Status, TEXT("\n"));
				for (const FString& Line : Status)
				{
					Say(TEXT("status ") + Line);
				}
				for (const FString& Strip : UOperatorSubsystem::GetRunwayStrips())
				{
					Say(FString::Printf(TEXT("runway %s: %s"), *Strip, *Sub->DescribeRunway(Strip)));
				}
				return;
			}
			const FString Name = FString::Join(TArray<FString>(Args.GetData() + 1, Args.Num() - 1), TEXT(" "));
			Say(Sub->ApplyRunwayPreset(Name, &Why) ? TEXT("runways ") + Sub->DescribeRunways() : TEXT("runways refused: ") + Why);
			return;
		}
		if (What == TEXT("runway"))
		{
			Sub->SetRunwayClosed(A2, A1.Equals(TEXT("close"), ESearchCase::IgnoreCase));
			Say(FString::Printf(TEXT("runway %s %s"), *A2, Sub->IsRunwayClosed(A2) ? TEXT("closed") : TEXT("open")));
			return;
		}
		if (What == TEXT("egg"))
		{
			Say(Sub->TriggerEasterEgg(FCString::Atoi(*A1), &Why) ? TEXT("easter egg started") : TEXT("easter egg refused: ") + Why);
			return;
		}
		if (What == TEXT("mode"))
		{
			Sub->SetMode(A1.Equals(TEXT("free"), ESearchCase::IgnoreCase) ? EOperatorMode::Free : EOperatorMode::Training);
			Say(Sub->GetMode() == EOperatorMode::Free ? TEXT("mode Free") : TEXT("mode Training"));
			return;
		}
		if (What == TEXT("pause"))
		{
			Sub->SetPaused(A1.IsEmpty() ? !Sub->IsPaused() : A1 == TEXT("1"));
			Say(Sub->IsPaused() ? TEXT("paused") : TEXT("running"));
			return;
		}
		if (What == TEXT("save"))
		{
			Say(Sub->SaveScenario(A1.IsEmpty() ? FString(TEXT("Quick")) : A1, &Why) ? TEXT("saved") : TEXT("save failed: ") + Why);
			return;
		}
		if (What == TEXT("load"))
		{
			Say(Sub->LoadScenario(A1, A2.Equals(TEXT("start"), ESearchCase::IgnoreCase), &Why) ? TEXT("loaded") : TEXT("load failed: ") + Why);
			return;
		}
		if (What == TEXT("saves"))
		{
			Say(TEXT("saves: ") + FString::Join(Sub->GetSavedScenarios(), TEXT(", ")));
			return;
		}
		if (What == TEXT("select"))
		{
			Sub->Select(FName(*A1.ToUpper()));
			Say(TEXT("selected ") + A1.ToUpper());
			return;
		}
		if (What == TEXT("cmd"))
		{
			// A callsign, or the first one that is taxiing / held / parked / on final (for scripts)
			FName Callsign(*A1.ToUpper());
			const FString Pick = A1.ToLower();
			if (Pick == TEXT("taxiing") || Pick == TEXT("held") || Pick == TEXT("parked") || Pick == TEXT("final"))
			{
				Sub->Refresh();
				Callsign = NAME_None;
				for (const FOperatorAircraftInfo& Info : Sub->GetAircraft())
				{
					const bool bFits = Pick == TEXT("held") ? Info.bHeld : Pick == TEXT("taxiing") ? Info.Phase.StartsWith(TEXT("Taxi")) && !Info.bHeld
						: Pick == TEXT("parked") ? Info.Phase == TEXT("Parked") && !Info.bArrival : Info.Phase == TEXT("Final");
					if (bFits && !Info.Stand.IsEmpty())
					{
						Callsign = Info.Callsign;
						break;
					}
				}
				if (Callsign.IsNone())
				{
					Say(TEXT("no aircraft ") + Pick);
					return;
				}
			}
			const bool bOk = Sub->Command(Callsign, A2, A3, &Why);
			Say(FString::Printf(TEXT("%s %s: %s %s"), *Callsign.ToString(), *A2, bOk ? TEXT("ok") : TEXT("refused"), *Why));
			return;
		}
		if (What == TEXT("roadblocks"))
		{
			const URoadTrafficSubsystem* Roads = World->GetSubsystem<URoadTrafficSubsystem>();
			const TArray<FVector4f> Blocks = Roads ? Roads->GetRoadBlocks() : TArray<FVector4f>();
			Say(FString::Printf(TEXT("%d road blocks"), Blocks.Num()));
			for (const FVector4f& Block : Blocks)
			{
				Say(FString::Printf(TEXT("road block at %.0f, %.0f m, %.0f m across"), Block.X / 100.f, Block.Y / 100.f, Block.W * 2.f / 100.f));
			}
			return;
		}
		if (What == TEXT("window"))
		{
			// Activate the panel's own window (as when the operator clicks in it): the keys then come through the forwarder
			const TSharedPtr<SWindow> Window = Sub->GetOwnWindow();
			if (!Window.IsValid())
			{
				Say(TEXT("window: the panel has no window of its own (atc.OperatorWindow 2, then ATC.Op panel)"));
				return;
			}
			Window->BringToFront(true);
			FSlateApplication::Get().SetAllUserFocus(Window, EFocusCause::SetDirectly);
			const TSharedPtr<SWindow> Active = FSlateApplication::Get().GetActiveTopLevelWindow();
			Say(FString::Printf(TEXT("window: active window is %s"), Active == Window ? TEXT("the operator window") : Active.IsValid() ? *Active->GetTitle().ToString() : TEXT("none")));
			return;
		}
		if (What == TEXT("density"))
		{
			EOperatorDensity Density;
			Say(ParseEnum(A1, Density, 5) && Sub->SetDensity(Density, &Why) ? TEXT("density set") : TEXT("density refused: ") + Why);
			return;
		}
		if (What == TEXT("rate"))
		{
			Sub->SetArrivalsPerHour(FCString::Atof(*A1));
			return;
		}
		if (What == TEXT("gen"))
		{
			const auto Dash = [](const FString& Text) { return Text == TEXT("-") ? FString() : Text; };
			const bool bOk = A1.Equals(TEXT("arrival"), ESearchCase::IgnoreCase) ? Sub->GenerateArrival(Dash(A2), Dash(A3), Dash(A4), Args.Num() > 5 ? Args[5] : FString(), &Why)
				: Sub->GenerateDeparture(Dash(A2), Dash(A3), Dash(A4), Args.Num() > 5 ? Args[5] : FString(), &Why);
			Say(bOk ? TEXT("generated") : TEXT("not generated: ") + Why);
			return;
		}
		if (What == TEXT("events"))
		{
			Sub->ResetEvents();
			Say(TEXT("events reset"));
			return;
		}
		if (What == TEXT("event"))
		{
			EOperatorEvent Event;
			if (!ParseEnum(A1, Event, UOperatorSubsystem::NumEvents))
			{
				Say(TEXT("events: TechnicalIssue PushbackDelay RunwayClosure AlternativeTaxiRoute BlockedServiceRoad GoAround CrossingTraffic TaxiStop"));
				return;
			}
			const FString Verb = A2.IsEmpty() ? FString(TEXT("start")) : A2.ToLower();
			if (Verb == TEXT("stop"))
			{
				Sub->StopEvent(Event);
			}
			else if (Verb == TEXT("repeat"))
			{
				Sub->RepeatEvent(Event, &Why);
			}
			else
			{
				Sub->StartEvent(Event, A3 == TEXT("-") ? FString() : A3, A4.IsEmpty() ? -1.f : FCString::Atof(*A4), &Why);
			}
			Say(Sub->DescribeEvent(Event) + (Why.IsEmpty() ? FString() : TEXT(" / ") + Why));
			return;
		}
		if (What == TEXT("vr"))
		{
			const FString Tool = A1.ToLower();
			if (Tool == TEXT("binoculars")) { Sub->SetBinoculars(A2 != TEXT("0"), A3.IsEmpty() ? Sub->GetBinocularZoom() : FCString::Atof(*A3)); }
			else if (Tool == TEXT("height")) { Sub->AdjustViewHeight(FCString::Atof(*A2)); }
			else if (Tool == TEXT("highlight")) { Sub->SetHighlight(A2 != TEXT("0")); }
			else if (Tool == TEXT("labels")) { Sub->SetLabels(A2 != TEXT("0")); }
			else if (Tool == TEXT("reset")) { Sub->ResetView(); }
			Say(FString::Printf(TEXT("vr: binoculars %s %.0fx, height %+.2f m, highlight %s, labels %s"), Sub->AreBinocularsOn() ? TEXT("on") : TEXT("off"), Sub->GetBinocularZoom(),
				Sub->GetViewHeightOffsetM(), Sub->IsHighlightOn() ? TEXT("on") : TEXT("off"), Sub->AreLabelsOn() ? TEXT("on") : TEXT("off")));
			return;
		}
		if (What == TEXT("info"))
		{
			Sub->Refresh();
			for (const FOperatorAircraftInfo& Info : Sub->GetAircraft())
			{
				if (A1.IsEmpty() || Info.Callsign == FName(*A1.ToUpper()))
				{
					Say(FString::Printf(TEXT("%s %s %s (%s) %s | %s | stand %s rwy %s | %s | route %s%s | waits %s | %.0f kt %.0f ft %03.0f%s%s"), *Info.Callsign.ToString(), *Info.Registration, *Info.Type,
						*Info.Airline, *Info.Flight, *Info.Phase, *Info.Stand, *Info.Runway, *Info.State, *Info.Route, Info.Crossings.IsEmpty() ? TEXT("") : *(TEXT(" crosses ") + Info.Crossings), Info.Clearance.IsEmpty() ? TEXT("-") : *Info.Clearance, Info.SpeedKt, Info.AltitudeFt,
						Info.HeadingDeg, Info.bHeld ? TEXT(" HELD") : TEXT(""), Info.bScenario ? TEXT(" SCENARIO") : TEXT("")));
				}
			}
			return;
		}
		if (What == TEXT("conflicts"))
		{
			const TArray<FString> Conflicts = Sub->GetKeyConflicts();
			Say(FString::Printf(TEXT("%d key conflicts%s"), Conflicts.Num(), Conflicts.Num() > 0 ? *(TEXT(": ") + FString::Join(Conflicts, TEXT("; "))) : TEXT("")));
			return;
		}
		Say(TEXT("unknown: ") + What);
	}

	FAutoConsoleCommandWithWorldAndArgs OpCommand(TEXT("ATC.Op"), TEXT("ATC.Op <...>: the operator station (panel, scenarios, weather, runways, events, VR tools); ATC.Op alone lists it"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateStatic(&Op));
}
