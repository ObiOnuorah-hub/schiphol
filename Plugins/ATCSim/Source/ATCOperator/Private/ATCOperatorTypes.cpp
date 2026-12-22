#include "ATCOperatorTypes.h"
#include "Framework/Application/SlateApplication.h"
#include "Widgets/SWidget.h"

FString FOperatorKeyBinding::ToText() const
{
	FString Text;
	Text += bCtrl ? TEXT("CTRL+") : TEXT("");
	Text += bAlt ? TEXT("ALT+") : TEXT("");
	Text += bShift ? TEXT("SHIFT+") : TEXT("");
	return Text + (Key.IsValid() ? Key.GetDisplayName().ToString().ToUpper() : TEXT("(none)"));
}

namespace ATCOperator
{
	const TCHAR* ScenarioName(EOperatorScenario Scenario)
	{
		switch (Scenario)
		{
		case EOperatorScenario::PushbackDemo: return TEXT("Pushback demo");
		case EOperatorScenario::TaxiDemo: return TEXT("Taxi demo");
		case EOperatorScenario::RunwayCrossing: return TEXT("Runway crossing");
		case EOperatorScenario::Towing: return TEXT("Towing");
		case EOperatorScenario::PeakHour: return TEXT("Peak hour");
		case EOperatorScenario::Arrival: return TEXT("Arrival");
		case EOperatorScenario::Departure: return TEXT("Departure");
		case EOperatorScenario::Emergency: return TEXT("Emergency");
		default: return TEXT("None");
		}
	}

	const TCHAR* WeatherName(EOperatorWeather Weather)
	{
		switch (Weather)
		{
		case EOperatorWeather::Rain: return TEXT("Rain");
		case EOperatorWeather::Fog: return TEXT("Fog");
		case EOperatorWeather::Thunderstorm: return TEXT("Thunderstorm");
		case EOperatorWeather::Snow: return TEXT("Snow");
		case EOperatorWeather::Overcast: return TEXT("Overcast");
		default: return TEXT("Clear");
		}
	}

	const TCHAR* EventName(EOperatorEvent Event)
	{
		switch (Event)
		{
		case EOperatorEvent::TechnicalIssue: return TEXT("Technical issue");
		case EOperatorEvent::PushbackDelay: return TEXT("Pushback delay");
		case EOperatorEvent::RunwayClosure: return TEXT("Runway closure");
		case EOperatorEvent::AlternativeTaxiRoute: return TEXT("Alternative taxi route");
		case EOperatorEvent::BlockedServiceRoad: return TEXT("Blocked service road");
		case EOperatorEvent::GoAround: return TEXT("Go-around");
		case EOperatorEvent::CrossingTraffic: return TEXT("Waiting for crossing traffic");
		default: return TEXT("Unexpected taxi stop");
		}
	}

	const TCHAR* ActionName(EOperatorAction Action)
	{
		switch (Action)
		{
		case EOperatorAction::TogglePanel: return TEXT("Operator panel");
		case EOperatorAction::Scenarios: return TEXT("Scenarios");
		case EOperatorAction::WeatherTime: return TEXT("Weather & time");
		case EOperatorAction::Runways: return TEXT("Runways");
		case EOperatorAction::Traffic: return TEXT("Aircraft & traffic");
		case EOperatorAction::EasterEggs: return TEXT("Easter eggs");
		case EOperatorAction::Pause: return TEXT("Pause / resume");
		case EOperatorAction::Restart: return TEXT("Restart scenario");
		case EOperatorAction::Mode: return TEXT("Training / Free mode");
		case EOperatorAction::Debug: return TEXT("Debug info");
		case EOperatorAction::Save: return TEXT("Save scenario");
		case EOperatorAction::WeatherClear: return TEXT("Weather clear");
		case EOperatorAction::WeatherRain: return TEXT("Weather rain");
		case EOperatorAction::WeatherFog: return TEXT("Weather fog");
		case EOperatorAction::WeatherStorm: return TEXT("Weather thunderstorm");
		case EOperatorAction::WeatherSnow: return TEXT("Weather snow");
		case EOperatorAction::Randomize: return TEXT("Randomize weather & time");
		case EOperatorAction::Night: return TEXT("Night");
		case EOperatorAction::Day: return TEXT("Day");
		case EOperatorAction::EggFlyby: return TEXT("F-16 diamond flyby");
		case EOperatorAction::EggPigeon: return TEXT("Pigeon on the tower camera");
		case EOperatorAction::EggRandom: return TEXT("Random easter egg");
		default: return TEXT("?");
		}
	}

	const TCHAR* DensityName(EOperatorDensity Density)
	{
		switch (Density)
		{
		case EOperatorDensity::Empty: return TEXT("Empty");
		case EOperatorDensity::Low: return TEXT("Low");
		case EOperatorDensity::Normal: return TEXT("Normal");
		case EOperatorDensity::Busy: return TEXT("Busy");
		default: return TEXT("Keep");
		}
	}

	FOperatorScenarioConfig DefaultScenario(EOperatorScenario Scenario)
	{
		FOperatorScenarioConfig Config;
		Config.Scenario = Scenario;
		switch (Scenario)
		{
		case EOperatorScenario::PushbackDemo:
			// The example of the spec: a KLM 737-800 pushes back from D57, with D57's own pushback (its geometry)
			Config.Stand = TEXT("D57");
			Config.StartDelaySeconds = 10.f;
			break;
		case EOperatorScenario::TaxiDemo:
			Config.Stand = TEXT("D57");
			Config.Runway = TEXT("24");
			break;
		case EOperatorScenario::RunwayCrossing:
			// A departure whose way crosses a runway. No runway: the scenario picks one that may be used now and whose way
			// crosses one (from D57 to 36L it crosses 18C/36C, to 24, 36C or 18L none: live 22-12-2026; but 36L waits while
			// 18R is the landing runway)
			Config.Stand = TEXT("D57");
			break;
		case EOperatorScenario::Towing:
			Config.Stand = TEXT("D57");
			break;
		case EOperatorScenario::PeakHour:
			Config.Density = EOperatorDensity::Busy;
			Config.StartDelaySeconds = 0.f;
			break;
		case EOperatorScenario::Arrival:
			Config.Stand = TEXT("D57");
			Config.Runway = TEXT("18R");
			Config.StartDelaySeconds = 5.f;
			break;
		case EOperatorScenario::Departure:
			Config.Stand = TEXT("D57");
			Config.Runway = TEXT("24");
			break;
		case EOperatorScenario::Emergency:
			Config.Stand = TEXT("D57");
			Config.Runway = TEXT("18R");
			Config.StartDelaySeconds = 5.f;
			break;
		default:
			break;
		}
		return Config;
	}

	TArray<FOperatorKeyBinding> DefaultBindings()
	{
		TArray<FOperatorKeyBinding> Bindings;
		auto Add = [&Bindings](EOperatorAction Action, const FKey& Key, bool bCtrl = false, bool bAlt = false)
		{
			FOperatorKeyBinding& Binding = Bindings.AddDefaulted_GetRef();
			Binding.Action = Action;
			Binding.Key = Key;
			Binding.bCtrl = bCtrl;
			Binding.bAlt = bAlt;
		};
		Add(EOperatorAction::TogglePanel, EKeys::F1);
		Add(EOperatorAction::Scenarios, EKeys::F2);
		Add(EOperatorAction::WeatherTime, EKeys::F3);
		Add(EOperatorAction::Runways, EKeys::F4);
		Add(EOperatorAction::Traffic, EKeys::F5);
		Add(EOperatorAction::EasterEggs, EKeys::F6);
		Add(EOperatorAction::Pause, EKeys::F7);
		Add(EOperatorAction::Restart, EKeys::F8);
		Add(EOperatorAction::Mode, EKeys::F9);
		Add(EOperatorAction::Debug, EKeys::F10);
		Add(EOperatorAction::Save, EKeys::F11);
		Add(EOperatorAction::WeatherClear, EKeys::One, true);
		Add(EOperatorAction::WeatherRain, EKeys::Two, true);
		Add(EOperatorAction::WeatherFog, EKeys::Three, true);
		Add(EOperatorAction::WeatherStorm, EKeys::Four, true);
		Add(EOperatorAction::WeatherSnow, EKeys::Five, true);
		Add(EOperatorAction::Randomize, EKeys::R, true);
		Add(EOperatorAction::Night, EKeys::N, true);
		Add(EOperatorAction::Day, EKeys::D, true);
		Add(EOperatorAction::EggFlyby, EKeys::One, false, true);
		Add(EOperatorAction::EggPigeon, EKeys::Two, false, true);
		Add(EOperatorAction::EggRandom, EKeys::Three, false, true);
		return Bindings;
	}

	TArray<FString> FindConflicts(const TArray<FOperatorKeyBinding>& Bindings)
	{
		TArray<FString> Lines;
		for (int32 Index = 0; Index < Bindings.Num(); ++Index)
		{
			const FOperatorKeyBinding& Binding = Bindings[Index];
			if (!Binding.Key.IsValid())
			{
				Lines.Add(FString::Printf(TEXT("%s has no key"), ActionName(Binding.Action)));
				continue;
			}
			// Keys the engine or Windows keep for themselves: the console, ALT+F4, Escape (the VR menu)
			if (Binding.Key == EKeys::Tilde || Binding.Key == EKeys::Escape || (Binding.bAlt && Binding.Key == EKeys::F4))
			{
				Lines.Add(FString::Printf(TEXT("%s: %s is reserved (console, Escape or ALT+F4)"), ActionName(Binding.Action), *Binding.ToText()));
			}
			for (int32 Other = Index + 1; Other < Bindings.Num(); ++Other)
			{
				if (Binding.SameChord(Bindings[Other]))
				{
					Lines.Add(FString::Printf(TEXT("%s: %s and %s"), *Binding.ToText(), ActionName(Binding.Action), ActionName(Bindings[Other].Action)));
				}
			}
		}
		// Every action needs a key
		for (int32 Action = 0; Action < int32(EOperatorAction::Count); ++Action)
		{
			if (!Bindings.ContainsByPredicate([Action](const FOperatorKeyBinding& Binding) { return int32(Binding.Action) == Action; }))
			{
				Lines.Add(FString::Printf(TEXT("%s has no key"), ActionName(EOperatorAction(Action))));
			}
		}
		return Lines;
	}

	int32 LocalOffsetHours(const FDateTime& UTC)
	{
		// Summer time in the EU: from the last Sunday of March to the last Sunday of October, both at 01:00 UTC
		auto LastSunday = [](int32 Year, int32 Month)
		{
			const int32 Days = FDateTime::DaysInMonth(Year, Month);
			const FDateTime Last(Year, Month, Days);
			const int32 SinceSunday = (int32(Last.GetDayOfWeek()) - int32(EDayOfWeek::Sunday) + 7) % 7;
			return FDateTime(Year, Month, Days - SinceSunday, 1);
		};
		const int32 Year = UTC.GetYear();
		return UTC >= LastSunday(Year, 3) && UTC < LastSunday(Year, 10) ? 2 : 1;
	}

	FWeatherState MakeWeather(EOperatorWeather Preset, const FWeatherState& Base)
	{
		FWeatherState State;
		State.WindDirectionDeg = Base.WindDirectionDeg;
		State.WindSpeedKt = Base.WindSpeedKt;
		switch (Preset)
		{
		case EOperatorWeather::Rain:
			State.CloudCoverage = 0.9f; State.CloudBaseFt = 1500.f; State.VisibilityM = 5000.f;
			State.Precipitation = EPrecipitationType::Rain; State.PrecipitationRate = 0.6f; State.Wetness = 0.85f; State.SunIntensityScale = 0.35f;
			break;
		case EOperatorWeather::Fog:
			State.CloudCoverage = 0.7f; State.CloudBaseFt = 200.f; State.VisibilityM = 400.f; State.Wetness = 0.3f; State.SunIntensityScale = 0.3f;
			State.WindSpeedKt = FMath::Min(Base.WindSpeedKt, 4.f);
			break;
		case EOperatorWeather::Thunderstorm:
			// Cumulonimbus overhead: heavy rain, low base, poor visibility and a strong gusty wind (at least 25 kt)
			State.CloudCoverage = 1.f; State.CloudBaseFt = 1200.f; State.VisibilityM = 2500.f;
			State.Precipitation = EPrecipitationType::Rain; State.PrecipitationRate = 1.f; State.Wetness = 1.f; State.SunIntensityScale = 0.15f;
			State.WindSpeedKt = FMath::Max(Base.WindSpeedKt, 25.f);
			break;
		case EOperatorWeather::Snow:
			State.CloudCoverage = 0.95f; State.CloudBaseFt = 1000.f; State.VisibilityM = 1500.f;
			State.Precipitation = EPrecipitationType::Snow; State.PrecipitationRate = 0.7f; State.Wetness = 0.4f; State.SnowCover = 0.6f; State.SunIntensityScale = 0.4f;
			break;
		case EOperatorWeather::Overcast:
			State.CloudCoverage = 1.f; State.CloudBaseFt = 1500.f; State.VisibilityM = 8000.f; State.SunIntensityScale = 0.45f;
			break;
		default:
			State.CloudCoverage = 0.1f; State.CloudBaseFt = 4000.f; State.VisibilityM = 15000.f; State.SunIntensityScale = 1.f;
			break;
		}
		return State;
	}

	FWeatherState MakeWeather(const FOperatorWeatherSettings& Settings)
	{
		FWeatherState Base;
		Base.WindDirectionDeg = FMath::Fmod(FMath::Fmod(Settings.WindFromDeg, 360.f) + 360.f, 360.f);
		Base.WindSpeedKt = FMath::Max(Settings.WindKt, 0.f);
		FWeatherState State = MakeWeather(Settings.Preset, Base);
		State.WindDirectionDeg = Base.WindDirectionDeg;
		State.WindSpeedKt = Base.WindSpeedKt;
		State.VisibilityM = FMath::Clamp(Settings.VisibilityM, 50.f, 50000.f);
		State.CloudCoverage = FMath::Clamp(Settings.Clouds, 0.f, 1.f);
		State.PrecipitationRate = State.Precipitation == EPrecipitationType::None ? 0.f : FMath::Clamp(Settings.Precipitation, 0.f, 1.f);
		return State;
	}

	FString SeasonOf(int32 Month)
	{
		return Month == 12 || Month <= 2 ? TEXT("Winter") : Month <= 5 ? TEXT("Spring") : Month <= 8 ? TEXT("Summer") : TEXT("Autumn");
	}

	FOperatorWeatherSettings RandomWeather(FRandomStream& Random)
	{
		FOperatorWeatherSettings Out;
		Out.Month = Random.RandRange(1, 12);
		const FString Season = SeasonOf(Out.Month);
		// Weights: Clear, Rain, Fog, Thunderstorm, Snow, Overcast
		float Weights[6] = { 40.f, 25.f, 5.f, 5.f, 0.f, 25.f };
		if (Season == TEXT("Winter")) { const float W[6] = { 25.f, 20.f, 15.f, 0.f, 15.f, 25.f }; FMemory::Memcpy(Weights, W, sizeof(W)); }
		else if (Season == TEXT("Summer")) { const float W[6] = { 55.f, 15.f, 0.f, 15.f, 0.f, 15.f }; FMemory::Memcpy(Weights, W, sizeof(W)); }
		else if (Season == TEXT("Autumn")) { const float W[6] = { 25.f, 30.f, 15.f, 0.f, 0.f, 30.f }; FMemory::Memcpy(Weights, W, sizeof(W)); }
		float Total = 0.f;
		for (const float Weight : Weights)
		{
			Total += Weight;
		}
		float Pick = Random.FRandRange(0.f, Total);
		int32 Choice = 0;
		for (; Choice < 5 && Pick >= Weights[Choice]; ++Choice)
		{
			Pick -= Weights[Choice];
		}
		Out.Preset = EOperatorWeather(Choice);
		// Mostly daytime; fog in the morning, thunderstorms in the afternoon
		Out.LocalHour = Random.FRand() < 0.15f ? Random.FRandRange(21.f, 24.f + 5.f) : Random.FRandRange(6.f, 21.f);
		Out.LocalHour = Out.Preset == EOperatorWeather::Fog ? Random.FRandRange(6.f, 10.f)
			: Out.Preset == EOperatorWeather::Thunderstorm ? Random.FRandRange(13.f, 19.f) : FMath::Fmod(Out.LocalHour, 24.f);
		// Temperature of the month (De Bilt), snow below freezing
		const float MonthMean[12] = { 3.f, 4.f, 7.f, 10.f, 14.f, 17.f, 19.f, 19.f, 16.f, 12.f, 7.f, 4.f };
		Out.TemperatureC = MonthMean[Out.Month - 1] + Random.FRandRange(-3.f, 3.f);
		Out.TemperatureC = Out.Preset == EOperatorWeather::Snow ? Random.FRandRange(-4.f, 1.f) : Out.TemperatureC;
		// The Dutch wind: mostly from the south-west to west
		Out.WindFromDeg = Random.FRand() < 0.6f ? Random.FRandRange(200.f, 280.f) : Random.FRandRange(0.f, 360.f);
		Out.WindKt = Out.Preset == EOperatorWeather::Thunderstorm ? Random.FRandRange(25.f, 38.f)
			: Out.Preset == EOperatorWeather::Fog ? Random.FRandRange(0.f, 4.f)
			: Out.Preset == EOperatorWeather::Rain ? Random.FRandRange(10.f, 22.f) : Random.FRandRange(3.f, 16.f);
		Out.WindFromDeg = FMath::RoundToFloat(Out.WindFromDeg / 10.f) * 10.f;
		Out.WindKt = FMath::RoundToFloat(Out.WindKt);
		const FWeatherState Shape = MakeWeather(Out.Preset, FWeatherState());
		Out.VisibilityM = Shape.VisibilityM * Random.FRandRange(0.7f, 1.2f);
		Out.Clouds = FMath::Clamp(Shape.CloudCoverage + Random.FRandRange(-0.1f, 0.1f), 0.f, 1.f);
		Out.Precipitation = Shape.PrecipitationRate > 0.f ? FMath::Clamp(Shape.PrecipitationRate + Random.FRandRange(-0.2f, 0.2f), 0.2f, 1.f) : 0.f;
		return Out;
	}

	FString RegistrationFor(FName Callsign, FName ICAOType)
	{
		const FString Name = Callsign.ToString();
		const FString Airline = Name.Left(3).ToUpper();
		const FString Type = ICAOType.ToString();
		// Not an airline callsign (GA flies with its registration): that one
		if (Name.Contains(TEXT("-")) || Name.Len() < 4 || !FChar::IsDigit(Name[3]))
		{
			return Name;
		}
		const uint32 Hash = GetTypeHash(Name);
		auto Letter = [Hash](int32 Shift) { return TCHAR('A' + (Hash >> Shift) % 26); };
		// KLM's own fleet letters (PH-BXA..BXZ are its 737-800s, PH-BV. its 777-300ERs, ...)
		if (Airline == TEXT("KLM") || Airline == TEXT("KLC"))
		{
			const TCHAR* Prefix = Type == TEXT("B738") || Type == TEXT("B739") || Type == TEXT("B737") ? TEXT("PH-BX")
				: Type == TEXT("B77W") ? TEXT("PH-BV") : Type == TEXT("B772") ? TEXT("PH-BQ") : Type == TEXT("B789") ? TEXT("PH-BH")
				: Type == TEXT("B78X") ? TEXT("PH-BK") : Type.StartsWith(TEXT("A33")) ? TEXT("PH-AK") : Type.StartsWith(TEXT("E19")) ? TEXT("PH-EZ")
				: Type.StartsWith(TEXT("E2")) ? TEXT("PH-NX") : Type == TEXT("E75L") ? TEXT("PH-EX") : TEXT("PH-BG");
			return FString::Printf(TEXT("%s%c"), Prefix, Letter(0));
		}
		const TCHAR* Country = Airline == TEXT("TRA") ? TEXT("PH-")
			: Airline == TEXT("DLH") || Airline == TEXT("EWG") || Airline == TEXT("CFG") || Airline == TEXT("BCS") || Airline == TEXT("TUI") ? TEXT("D-A")
			: Airline == TEXT("BAW") || Airline == TEXT("EZY") || Airline == TEXT("VIR") || Airline == TEXT("TOM") ? TEXT("G-")
			: Airline == TEXT("AFR") ? TEXT("F-H") : Airline == TEXT("RYR") || Airline == TEXT("EIN") ? TEXT("EI-")
			: Airline == TEXT("DAL") || Airline == TEXT("UAL") || Airline == TEXT("AAL") || Airline == TEXT("FDX") || Airline == TEXT("UPS") ? TEXT("N")
			: Airline == TEXT("UAE") ? TEXT("A6-E") : Airline == TEXT("QTR") ? TEXT("A7-") : Airline == TEXT("SIA") ? TEXT("9V-S")
			: Airline == TEXT("CPA") ? TEXT("B-") : Airline == TEXT("KAL") ? TEXT("HL") : Airline == TEXT("THY") ? TEXT("TC-J")
			: Airline == TEXT("SAS") ? TEXT("SE-R") : Airline == TEXT("IBE") || Airline == TEXT("VLG") ? TEXT("EC-") : Airline == TEXT("SWR") ? TEXT("HB-J")
			: Airline == TEXT("AUA") ? TEXT("OE-L") : Airline == TEXT("TAP") ? TEXT("CS-T") : Airline == TEXT("FIN") ? TEXT("OH-L") : TEXT("PH-");
		const FString Start(Country);
		if (Start == TEXT("N"))
		{
			return FString::Printf(TEXT("N%03d%c%c"), 100 + int32(Hash % 900), Letter(8), Letter(13));
		}
		// Up to five letters after the country prefix
		FString Out = Start;
		for (int32 Index = 0; Out.Replace(TEXT("-"), TEXT("")).Len() < 5; ++Index)
		{
			Out.AppendChar(Letter(Index * 5));
		}
		return Out;
	}

	bool IsTextInputFocused()
	{
		if (!FSlateApplication::IsInitialized())
		{
			return false;
		}
		const TSharedPtr<SWidget> Focused = FSlateApplication::Get().GetKeyboardFocusedWidget();
		return Focused.IsValid() && Focused->GetType().ToString().Contains(TEXT("EditableText"));
	}

	FString StandTagName(const FString& Short)
	{
		const FString Trimmed = Short.TrimStartAndEnd();
		return Trimmed.IsEmpty() || Trimmed.StartsWith(TEXT("Stand.")) ? Trimmed : TEXT("Stand.EHAM.") + Trimmed.ToUpper();
	}
}
