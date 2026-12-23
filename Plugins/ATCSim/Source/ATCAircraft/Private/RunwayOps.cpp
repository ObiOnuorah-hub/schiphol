#include "RunwayOps.h"

UATCRunwayOpsSettings::UATCRunwayOpsSettings()
{
	// The Aldersadvies (August 2010) preference table, as quoted in the government annex blg-255049 (table A 06-23 h, table B
	// 23-06 h). LVNL changed preference 3 in late 2023 (safety recommendation); that change could not be read, so preference 3
	// is the 2010 one: UNCERTAIN
	PreferenceSource = TEXT("Aldersadvies 2010 via blg-255049 (zoek.officielebekendmakingen.nl); preference 3 changed by LVNL in 2023, not verified here");
	auto Row = [this](const TCHAR* Name, bool bNight, EVisibilityClass Worst, bool bDaylight, const TCHAR* L1, const TCHAR* L2, const TCHAR* S1, const TCHAR* S2)
	{
		FRunwayPreference& Each = Preferences.AddDefaulted_GetRef();
		Each.Name = Name;
		Each.bNight = bNight;
		Each.WorstVisibility = Worst;
		Each.bDaylightOnly = bDaylight;
		Each.L1 = L1;
		Each.L2 = L2;
		Each.S1 = S1;
		Each.S2 = S2;
	};
	// Good visibility and within the uniform daylight period
	Row(TEXT("1"), false, EVisibilityClass::Good, true, TEXT("06"), TEXT("36R"), TEXT("36L"), TEXT("36C"));
	Row(TEXT("2"), false, EVisibilityClass::Good, true, TEXT("18R"), TEXT("18C"), TEXT("24"), TEXT("18L"));
	Row(TEXT("3"), false, EVisibilityClass::Good, true, TEXT("06"), TEXT("36R"), TEXT("09"), TEXT("36L"));
	Row(TEXT("4"), false, EVisibilityClass::Good, true, TEXT("27"), TEXT("18R"), TEXT("24"), TEXT("18L"));
	// Good visibility
	Row(TEXT("5a"), false, EVisibilityClass::Good, false, TEXT("36R"), TEXT("36C"), TEXT("36L"), TEXT("36C"));
	Row(TEXT("5b"), false, EVisibilityClass::Good, false, TEXT("18R"), TEXT("18C"), TEXT("18L"), TEXT("18C"));
	// Marginal visibility
	Row(TEXT("6a"), false, EVisibilityClass::Marginal, false, TEXT("36R"), TEXT("36C"), TEXT("36L"), TEXT("09"));
	Row(TEXT("6b"), false, EVisibilityClass::Marginal, false, TEXT("18R"), TEXT("18C"), TEXT("18L"), TEXT("24"));
	// Night (good or marginal visibility): one landing and one takeoff runway
	Row(TEXT("N1"), true, EVisibilityClass::Marginal, false, TEXT("06"), TEXT(""), TEXT("36L"), TEXT(""));
	Row(TEXT("N2"), true, EVisibilityClass::Marginal, false, TEXT("18R"), TEXT(""), TEXT("24"), TEXT(""));
	Row(TEXT("N3"), true, EVisibilityClass::Marginal, false, TEXT("36C"), TEXT(""), TEXT("36L"), TEXT(""));
	Row(TEXT("N4"), true, EVisibilityClass::Marginal, false, TEXT("18R"), TEXT(""), TEXT("18C"), TEXT(""));
}

namespace ATCRunwayOps
{
	FRunwayWind WindOn(float RunwayHeadingDeg, float WindFromDeg, float WindKt)
	{
		const float Angle = FMath::DegreesToRadians(WindFromDeg - RunwayHeadingDeg);
		FRunwayWind Out;
		Out.HeadKt = WindKt * FMath::Cos(Angle);
		Out.TailKt = -Out.HeadKt;
		Out.CrossKt = FMath::Abs(WindKt * FMath::Sin(Angle));
		return Out;
	}

	float HeadingOf(const FRunwayChoiceInput& In, const FString& Runway)
	{
		const float* Heading = In.HeadingDeg.Find(Runway);
		return Heading ? *Heading : FCString::Atof(*Runway.Left(2)) * 10.f;
	}

	EVisibilityClass VisibilityClass(float VisibilityM, float CloudBaseFt, const UATCRunwayOpsSettings& Settings)
	{
		if (VisibilityM < Settings.LvpVisibilityM || CloudBaseFt < Settings.LvpCloudBaseFt)
		{
			return EVisibilityClass::Poor;
		}
		return VisibilityM < Settings.GoodVisibilityM || CloudBaseFt < Settings.GoodCloudBaseFt ? EVisibilityClass::Marginal : EVisibilityClass::Good;
	}

	ELvpPhase LvpPhase(float VisibilityM, float CloudBaseFt, const UATCRunwayOpsSettings& Settings)
	{
		if (VisibilityM < Settings.LvpDVisibilityM)
		{
			return ELvpPhase::D;
		}
		if (VisibilityM < Settings.LvpCVisibilityM)
		{
			return ELvpPhase::C;
		}
		if (VisibilityM < Settings.LvpBVisibilityM || CloudBaseFt < Settings.LvpBCloudBaseFt)
		{
			return ELvpPhase::B;
		}
		return VisibilityM < Settings.LvpVisibilityM || CloudBaseFt < Settings.LvpCloudBaseFt ? ELvpPhase::A : ELvpPhase::None;
	}

	ERunwayCondition Condition(bool bSnowing, float SnowCover, float Wetness, float RainRate, const UATCRunwayOpsSettings& Settings)
	{
		if (SnowCover > Settings.SnowCover || (bSnowing && Wetness > Settings.WetWetness))
		{
			return ERunwayCondition::Snow;
		}
		return Wetness > Settings.WetWetness || RainRate >= Settings.WetRainRate ? ERunwayCondition::Wet : ERunwayCondition::Dry;
	}

	void Limits(ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings, float& OutMaxTailKt, float& OutMaxCrossKt)
	{
		OutMaxTailKt = Condition == ERunwayCondition::Snow ? Settings.SnowMaxTailwindKt : Condition == ERunwayCondition::Wet ? Settings.WetMaxTailwindKt : Settings.DryMaxTailwindKt;
		OutMaxCrossKt = Condition == ERunwayCondition::Snow ? Settings.SnowMaxCrosswindKt : Condition == ERunwayCondition::Wet ? Settings.WetMaxCrosswindKt : Settings.DryMaxCrosswindKt;
	}

	float BrakingFactor(ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings)
	{
		return Condition == ERunwayCondition::Snow ? Settings.SnowBrakingFactor : Condition == ERunwayCondition::Wet ? Settings.WetBrakingFactor : 1.f;
	}

	float LandingGapNM(ELvpPhase Lvp, ERunwayCondition Condition, const UATCRunwayOpsSettings& Settings)
	{
		const int32 Phase = int32(Lvp) - 1;
		const float ForLvp = Lvp != ELvpPhase::None && Settings.LvpLandingGapNM.IsValidIndex(Phase) ? Settings.LvpLandingGapNM[Phase] : 0.f;
		return FMath::Max(ForLvp, Condition == ERunwayCondition::Snow ? Settings.SnowLandingGapNM : 0.f);
	}

	float TaxiCapKt(ELvpPhase Lvp, const UATCRunwayOpsSettings& Settings)
	{
		return Lvp == ELvpPhase::D ? Settings.LvpDTaxiKt : Lvp == ELvpPhase::C ? Settings.LvpCTaxiKt : 0.f;
	}

	bool IsParallel(const FRunwayChoiceInput& In, const FString& A, const FString& B)
	{
		return !A.IsEmpty() && !B.IsEmpty() && FMath::Abs(FMath::FindDeltaAngleDegrees(HeadingOf(In, A), HeadingOf(In, B))) < 10.f;
	}

	bool WithinLimits(const TArray<FString>& Runways, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings, FString* OutWorst)
	{
		float MaxTail, MaxCross;
		Limits(In.Condition, Settings, MaxTail, MaxCross);
		bool bOk = true;
		float Worst = -1.f;
		for (const FString& Runway : Runways)
		{
			if (Runway.IsEmpty())
			{
				continue;
			}
			const FRunwayWind Wind = WindOn(HeadingOf(In, Runway), In.WindFromDeg, In.WindKt);
			const float Over = FMath::Max(Wind.TailKt - MaxTail, Wind.CrossKt - MaxCross);
			if (Over > 0.5f)
			{
				bOk = false;
			}
			if (OutWorst && Over > Worst)
			{
				Worst = Over;
				*OutWorst = FString::Printf(TEXT("%s: tailwind %.0f kt (max %.0f), crosswind %.0f kt (max %.0f)"), *Runway, FMath::Max(Wind.TailKt, 0.f), MaxTail, Wind.CrossKt, MaxCross);
			}
		}
		return bOk;
	}

	namespace
	{
		/** Within the table's criteria: crosswind and tailwind rounded to whole knots, as the wind is reported. */
		bool InCriteria(const FRunwayChoiceInput& In, const FString& Runway, float MaxCross, float MaxTail, FString& Why)
		{
			const FRunwayWind Wind = WindOn(HeadingOf(In, Runway), In.WindFromDeg, In.WindKt);
			const float Tail = FMath::RoundToFloat(Wind.TailKt);
			const float Cross = FMath::RoundToFloat(Wind.CrossKt);
			if (Tail > MaxTail || Cross > MaxCross)
			{
				Why = FString::Printf(TEXT("%s has %s"), *Runway, Tail > MaxTail ? *FString::Printf(TEXT("%.0f kt tailwind"), Tail) : *FString::Printf(TEXT("%.0f kt crosswind"), Cross));
				return false;
			}
			return true;
		}

		bool Fits(const FRunwayPreference& Row, const FRunwayChoiceInput& In)
		{
			return Row.bNight == In.bNight && int32(In.Visibility) <= int32(Row.WorstVisibility) && (!Row.bDaylightOnly || In.bDaylight);
		}
	}

	FRunwayChoice Check(const TArray<FRunwayPreference>& Table, int32 Index, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings)
	{
		FRunwayChoice Out;
		Out.Preference = Index;
		if (!Table.IsValidIndex(Index))
		{
			Out.Why = TEXT("no such preference");
			return Out;
		}
		const FRunwayPreference& Row = Table[Index];
		if (In.Unavailable.Contains(Row.L1) || In.Unavailable.Contains(Row.S1))
		{
			Out.Why = FString::Printf(TEXT("%s is not available"), In.Unavailable.Contains(Row.L1) ? *Row.L1 : *Row.S1);
			return Out;
		}
		// In poor visibility the table may be set aside; LVP D: one landing and one takeoff runway, two landing runways only parallel
		const bool bPoor = In.Visibility == EVisibilityClass::Poor;
		const bool bSecondsAllowed = In.Lvp != ELvpPhase::D;
		FString Why;
		bool bIn = (bPoor || Fits(Row, In)) && InCriteria(In, Row.L1, Settings.FirstMaxCrosswindKt, Settings.FirstMaxTailwindKt, Why)
			&& InCriteria(In, Row.S1, Settings.FirstMaxCrosswindKt, Settings.FirstMaxTailwindKt, Why);
		if (!bPoor && !Fits(Row, In))
		{
			Why = In.bNight != Row.bNight ? TEXT("not in this period's table") : int32(In.Visibility) > int32(Row.WorstVisibility) ? TEXT("not for this visibility")
				: TEXT("only in daylight");
		}
		TArray<FString> Used = { Row.L1, Row.S1 };
		FString SecondWhy;
		if (In.bArrivalPeak && !Row.L2.IsEmpty() && bSecondsAllowed && !In.Unavailable.Contains(Row.L2) && (In.Lvp == ELvpPhase::None || IsParallel(In, Row.L1, Row.L2))
			&& InCriteria(In, Row.L2, Settings.SecondMaxCrosswindKt, Settings.SecondMaxTailwindKt, SecondWhy) && WithinLimits({ Row.L2 }, In, Settings))
		{
			Out.bSecondArrival = true;
			Used.Add(Row.L2);
		}
		// The second takeoff runway: not one that already lands (5a / 5b: 36C / 18C is the one or the other); in LVP only parallel
		// to the first (an assumption on the safe side: Schiphol's LVP description only names parallel landings)
		if (In.bDeparturePeak && !Row.S2.IsEmpty() && bSecondsAllowed && !In.Unavailable.Contains(Row.S2) && !(Out.bSecondArrival && Row.S2 == Row.L2)
			&& (In.Lvp == ELvpPhase::None || IsParallel(In, Row.S1, Row.S2))
			&& InCriteria(In, Row.S2, Settings.SecondMaxCrosswindKt, Settings.SecondMaxTailwindKt, SecondWhy) && WithinLimits({ Row.S2 }, In, Settings))
		{
			Out.bSecondDeparture = true;
			Used.Add(Row.S2);
		}
		FString Worst;
		Out.bWithinLimits = WithinLimits(Used, In, Settings, &Worst);
		Out.bInTable = bIn && Out.bWithinLimits;
		Out.Why = Out.bInTable ? FString::Printf(TEXT("preference %s%s"), *Row.Name, bPoor ? TEXT(" (poor visibility: the table set aside, chosen by wind)") : TEXT(""))
			: !Out.bWithinLimits ? Worst : Why;
		return Out;
	}

	FRunwayChoice ChooseTraining(const TArray<FRunwayPreference>& Table, const FRunwayChoiceInput& In, const UATCRunwayOpsSettings& Settings)
	{
		const bool bPeak = In.bArrivalPeak || In.bDeparturePeak;
		// 1. The table in its order (in poor visibility: by wind, the least tailwind first)
		TArray<int32> Order;
		for (int32 Index = 0; Index < Table.Num(); ++Index)
		{
			if (Table[Index].bNight == In.bNight)
			{
				Order.Add(Index);
			}
		}
		if (In.Visibility == EVisibilityClass::Poor)
		{
			auto Tail = [&](int32 Index)
			{
				return FMath::Max(WindOn(HeadingOf(In, Table[Index].L1), In.WindFromDeg, In.WindKt).TailKt, WindOn(HeadingOf(In, Table[Index].S1), In.WindFromDeg, In.WindKt).TailKt);
			};
			Order.StableSort([&Tail](int32 A, int32 B) { return Tail(A) < Tail(B) - 0.5f; });
		}
		// A peak wants its second runways: first one that has them within the criteria, then any
		for (int32 Pass = bPeak ? 0 : 1; Pass < 2; ++Pass)
		{
			for (const int32 Index : Order)
			{
				FRunwayChoice Choice = Check(Table, Index, In, Settings);
				const bool bSeconds = (!In.bArrivalPeak || Table[Index].L2.IsEmpty() || Choice.bSecondArrival)
					&& (!In.bDeparturePeak || Table[Index].S2.IsEmpty() || Choice.bSecondDeparture || (Choice.bSecondArrival && Table[Index].S2 == Table[Index].L2));
				if (Choice.bInTable && (Pass == 1 || bSeconds))
				{
					return Choice;
				}
			}
		}
		// 2. Outside the table's criteria: the best one within the hard limits (least tailwind, then the earlier preference)
		FRunwayChoice Best;
		float BestScore = BIG_NUMBER;
		for (int32 Pass = 0; Pass < 2 && Best.Preference == INDEX_NONE; ++Pass)
		{
			for (const int32 Index : Order)
			{
				FRunwayChoice Choice = Check(Table, Index, In, Settings);
				if (Choice.Why.Contains(TEXT("not available")) || (Pass == 0 && !Choice.bWithinLimits))
				{
					continue;
				}
				const FRunwayPreference& Row = Table[Index];
				float Score = 0.1f * Order.IndexOfByKey(Index);
				for (const FString& Runway : { Row.L1, Row.S1 })
				{
					const FRunwayWind Wind = WindOn(HeadingOf(In, Runway), In.WindFromDeg, In.WindKt);
					Score += 10.f * FMath::Max(Wind.TailKt, 0.f) + FMath::Max(Wind.CrossKt - Settings.FirstMaxCrosswindKt, 0.f);
				}
				if (Score < BestScore)
				{
					BestScore = Score;
					Best = Choice;
				}
			}
		}
		if (Best.Preference != INDEX_NONE)
		{
			Best.bInTable = false;
			Best.Why = Best.bWithinLimits ? FString::Printf(TEXT("outside the preference table (%s): preference %s, the best within the wind limits"), *Best.Why, *Table[Best.Preference].Name)
				: FString::Printf(TEXT("RESTRICTED: no combination within the wind limits (%s); preference %s has the least tailwind"), *Best.Why, *Table[Best.Preference].Name);
		}
		return Best;
	}

	FRunwayChoice Stabilize(const TArray<FRunwayPreference>& Table, const FRunwayChoice& Best, const FRunwayChoice& Still, float Now, FRunwayHold& Hold,
		const UATCRunwayOpsSettings& Settings)
	{
		auto Use = [&Hold, Now](const FRunwayChoice& Choice, const FString& Why)
		{
			FRunwayChoice Out = Choice;
			Out.Why = Why;
			if (Choice.Preference != Hold.Current)
			{
				Hold = FRunwayHold();
				Hold.Current = Choice.Preference;
				Hold.Since = Now;
			}
			return Out;
		};
		if (Best.Preference == INDEX_NONE)
		{
			FRunwayChoice None;
			None.Why = TEXT("RESTRICTED: no combination of the preference table can be used (closed runways)");
			return None;
		}
		if (!Table.IsValidIndex(Hold.Current) || Still.Preference != Hold.Current)
		{
			return Use(Best, Best.Why);
		}
		const FString& Name = Table[Hold.Current].Name;
		// Away at once: outside the hard limits, or a runway of it gone
		if (!Still.bWithinLimits || Still.Why.Contains(TEXT("not available")))
		{
			return Use(Best, FString::Printf(TEXT("%s (preference %s had to go: %s)"), *Best.Why, *Name, *Still.Why));
		}
		if (!Still.bInTable)
		{
			// Outside the table's criteria: another one of the table after a while, else it stays
			Hold.Better = INDEX_NONE;
			Hold.BetterSince = -1.f;
			Hold.OutsideSince = Hold.OutsideSince < 0.f ? Now : Hold.OutsideSince;
			const float Left = Settings.OutsideForMinutes * 60.f - (Now - Hold.OutsideSince);
			const bool bOther = Best.bInTable && Best.Preference != Hold.Current;
			if (bOther && Left <= 0.f)
			{
				return Use(Best, FString::Printf(TEXT("%s (preference %s was outside the table for %.0f min: %s)"), *Best.Why, *Name, Settings.OutsideForMinutes, *Still.Why));
			}
			return Use(Still, FString::Printf(TEXT("preference %s, outside the table (%s)%s"), *Name, *Still.Why,
				bOther ? *FString::Printf(TEXT("; preference %s in %.0f s"), *Table[Best.Preference].Name, FMath::Max(Left, 0.f)) : TEXT("; no better one")));
		}
		Hold.OutsideSince = -1.f;
		if (Best.Preference == Hold.Current || !Best.bInTable)
		{
			Hold.Better = INDEX_NONE;
			Hold.BetterSince = -1.f;
			return Use(Still, Still.Why);
		}
		// A better preference: only once it has been for a while and this one has been in use long enough
		if (Hold.Better != Best.Preference)
		{
			Hold.Better = Best.Preference;
			Hold.BetterSince = Now;
		}
		const float Wait = FMath::Max(Settings.BetterForMinutes * 60.f - (Now - Hold.BetterSince), Settings.KeepMinutes * 60.f - (Now - Hold.Since));
		if (Wait <= 0.f)
		{
			return Use(Best, FString::Printf(TEXT("%s (better than preference %s for %.0f min)"), *Best.Why, *Name, (Now - Hold.BetterSince) / 60.f));
		}
		return Use(Still, FString::Printf(TEXT("%s; preference %s possible, changes in %.0f s if it stays so"), *Still.Why, *Table[Best.Preference].Name, Wait));
	}

	float LocalHour(const FDateTime& UTC)
	{
		// Summer time from the last Sunday of March to the last Sunday of October, 01:00 UTC
		auto LastSunday = [](int32 Year, int32 Month)
		{
			FDateTime Day(Year, Month, FDateTime::DaysInMonth(Year, Month), 1);
			while (Day.GetDayOfWeek() != EDayOfWeek::Sunday)
			{
				Day -= FTimespan::FromDays(1.0);
			}
			return Day;
		};
		const bool bSummer = UTC >= LastSunday(UTC.GetYear(), 3) && UTC < LastSunday(UTC.GetYear(), 10);
		const FDateTime Local = UTC + FTimespan::FromHours(bSummer ? 2.0 : 1.0);
		return Local.GetHour() + Local.GetMinute() / 60.f;
	}

	float StoppingDistanceCm(float TouchdownKt, float ExitKt, float DecelMs2, float DelaySeconds)
	{
		const float V1 = TouchdownKt * 51.4444f;
		const float V2 = FMath::Min(ExitKt, TouchdownKt) * 51.4444f;
		return V1 * DelaySeconds + (FMath::Square(V1) - FMath::Square(V2)) / (2.f * FMath::Max(DecelMs2, 0.1f) * 100.f);
	}

	float PlannedDecelMs2(bool bHeavy)
	{
		// Phase 3 (B6): planned braking for the exit, about a medium autobrake (Boeing's setting 3 is about 2.2 m/s2: typical,
		// not verified here, an assumption); a heavy one a little gentler. The rollout brakes harder than its own autobrake (1.5 /
		// 1.8 m/s2) by itself when its exit needs it (AATCAircraft, at most 3.8 m/s2). Measured 22-12-2026 with 1.5 / 1.8: the
		// wide-bodies took exits 450 m further on than the ones they made before at 2.5 m/s2
		return bHeavy ? 2.0f : 2.2f;
	}

	const TCHAR* Name(ERunwayMode Mode)
	{
		return Mode == ERunwayMode::Showcase ? TEXT("Showcase") : TEXT("Training");
	}

	const TCHAR* Name(ELvpPhase Phase)
	{
		switch (Phase)
		{
		case ELvpPhase::A: return TEXT("LVP A");
		case ELvpPhase::B: return TEXT("LVP B");
		case ELvpPhase::C: return TEXT("LVP C");
		case ELvpPhase::D: return TEXT("LVP D");
		default: return TEXT("no LVP");
		}
	}

	const TCHAR* Name(EVisibilityClass Visibility)
	{
		return Visibility == EVisibilityClass::Poor ? TEXT("poor") : Visibility == EVisibilityClass::Marginal ? TEXT("marginal") : TEXT("good");
	}

	const TCHAR* Name(ERunwayCondition Condition)
	{
		return Condition == ERunwayCondition::Snow ? TEXT("snow") : Condition == ERunwayCondition::Wet ? TEXT("wet") : TEXT("dry");
	}
}
