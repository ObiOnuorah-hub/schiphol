#include "TrafficDirector.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "AircraftIdentityComponent.h"
#include "AircraftSpawnPoint.h"
#include "EngineUtils.h"
#include "AircraftSpawnSubsystem.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCFlightPlan.h"
#include "ATCGameplayTags.h"
#include "ATCSimClockSubsystem.h"
#include "ATCUnits.h"
#include "Stand.h"
#include "PushbackControllerComponent.h"
#include "TaxiControllerComponent.h"
#include "TaxiGraphData.h"
#include "GroundObstacles.h"
#include "TaxiPlanner.h"
#include "TaxiNetworkSubsystem.h"
#include "TaxiRoute.h"
#include "TrafficMixData.h"
#include "TrafficSubsystem.h"
#include "AircraftMovementComponent.h"
#include "Components/SplineComponent.h"
#include "Engine/AssetManager.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/StreamableManager.h"
#include "Engine/World.h"
#include "Misc/ScopeExit.h"
#include "Algo/Reverse.h"
#include "TimerManager.h"

static TAutoConsoleVariable<int32> CVarPredictiveCrossings(TEXT("atc.PredictiveCrossings"), 1,
	TEXT("Phase 2 B5. 1 (default): a runway crossing is cleared when the next landing reaches the threshold at least 30 s after the crossing is clear "
		"(its ETA against the crossing's own time, at least 2 NM out), behind a landing or takeoff that has passed and rolls away, and crossings far "
		"apart cross at once; a crossing that waits 90 s for a gap moves or delays the next arrival for that runway. 0: as before (no crossing "
		"for 120 s after a landing appears, nor within 5 km on final; one at a time)"));

static bool PredictiveCrossings()
{
	return CVarPredictiveCrossings.GetValueOnGameThread() > 0;
}

static TAutoConsoleVariable<FString> CVarRunways(TEXT("atc.Runways"), TEXT(""),
	TEXT("Runway combination of the traffic: empty = the rotation (or the wind), else its name (EHAM: 27/24, 18R/24, 18R/18L, Mixed, 18R/36C, 06/36L)"));

static TAutoConsoleVariable<int32> CVarPeakHour(TEXT("atc.PeakHour"), -1,
	TEXT("Peak hour (land 18R and 18C, depart 24 and 18L, more landings): -1 (default) by the clock (the director's PeakHours), 1 always, 0 never"));

static TAutoConsoleVariable<int32> CVarAlignStands(TEXT("atc.AlignStands"), 1,
	TEXT("1: a gate whose parking heading is 5 to 30 degrees off its painted lead-in line is turned onto that line when the traffic starts (user 23-12-2026); 0: the map's stand data as it is. Takes effect at the next start of the traffic."));

static TAutoConsoleVariable<int32> CVarDualArrivals(TEXT("atc.DualArrivals"), 1,
	TEXT("1 (default): whenever 18R lands, 18C lands too, departures from 24 and 18L instead of 36C. 0: only in the peak hour. Read when the traffic starts"));

static TAutoConsoleVariable<float> CVarRunwayRotationMinutes(TEXT("atc.RunwayRotationMinutes"), 5.f,
	TEXT("Every this many minutes the next runway combination (user 08-12-2026: no weather, every runway gets traffic). 0 = by the wind"));

static TAutoConsoleVariable<FString> CVarRunwayMode(TEXT("atc.RunwayMode"), TEXT(""),
	TEXT("Phase 3: Training (Schiphol's runway preference table with wind, visibility and time of day; stable) or Showcase (the rotation every ")
	TEXT("atc.RunwayRotationMinutes, a demonstration, not real operations). Empty: Project Settings > ATC Runway Operations (Training)"));

ERunwayMode ATrafficDirector::GetRunwayMode()
{
	const FString Mode = CVarRunwayMode.GetValueOnGameThread();
	return Mode.Equals(TEXT("Showcase"), ESearchCase::IgnoreCase) ? ERunwayMode::Showcase : Mode.Equals(TEXT("Training"), ESearchCase::IgnoreCase) ? ERunwayMode::Training
		: GetDefault<UATCRunwayOpsSettings>()->StartMode;
}

ATrafficDirector::ATrafficDirector()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	// Schiphol's real configurations, one after the other (user 08-12-2026). The gates depart from 24 or 36L in the map's own
	// plan; the map says where they go instead. A landing runway never gets departures the other way (18R = 36L, 06 = 24).
	// The order: none lands where the one before departs the other way, so every change is at once (06/36L after 18R/36C:
	// after a combination departing from 24 the departures kept 06 free for its whole 5 minutes, live run 08-12-2026).
	// Nothing lands on 18L (user 16-12-2026: "no aircraft land on runway 18L"; the Aalsmeerbaan is for departures there)
	auto Add = [this](const TCHAR* Name, const TCHAR* Arrival, TMap<FString, FString> Departures)
	{
		FRunwayCombination& Combination = RunwayCombinations.AddDefaulted_GetRef();
		Combination.Name = Name;
		Combination.Arrival = Arrival;
		Combination.Departures = MoveTemp(Departures);
	};
	Add(TEXT("27/24"), TEXT("27"), { { TEXT("36L"), TEXT("24") } });
	Add(TEXT("18R/24"), TEXT("18R"), { { TEXT("36L"), TEXT("24") } });
	// Land on the Polderbaan, depart from the Aalsmeerbaan 18L (user 16-12-2026: "18L also as a departure runway, with landings on
	// the Polderbaan, as a phase")
	Add(TEXT("18R/18L"), TEXT("18R"), { { TEXT("36L"), TEXT("18L") }, { TEXT("24"), TEXT("18L") } });
	Add(TEXT("Mixed"), TEXT("18R"), { { TEXT("36L"), TEXT("36C") } });   // departures 24 and 36C
	Add(TEXT("18R/36C"), TEXT("18R"), { { TEXT("24"), TEXT("36C") }, { TEXT("36L"), TEXT("36C") } });
	Add(TEXT("06/36L"), TEXT("06"), { { TEXT("24"), TEXT("36L") } });
	// The peak hour (user 09-12-2026): landings on 18R and 18C in turn, departures from 24 and the Aalsmeerbaan 18L. Only in
	// the peak hours, never in the rotation
	Add(TEXT("Peak"), TEXT("18R"), { { TEXT("36L"), TEXT("18L") } });
	RunwayCombinations.Last().SecondArrival = TEXT("18C");
	RunwayCombinations.Last().bPeak = true;
	// The aiming points of the EHAM map: the big white blocks (ATC.CheckRoutes 01-12-2026, ATC.AimingPoints 09-12-2026). 09 and
	// 36L have none that count (numbers, threshold bars): the default, 400 m
	TouchdownFromEndM = { { TEXT("27"), 465.f }, { TEXT("18C"), 455.f }, { TEXT("06"), 265.f }, { TEXT("22"), 325.f }, { TEXT("18R"), 295.f },
		{ TEXT("18L"), 595.f }, { TEXT("36R"), 465.f }, { TEXT("36C"), 475.f }, { TEXT("24"), 465.f }, { TEXT("04"), 325.f } };
}

FGameplayTag ATrafficDirector::ForRunway(const FGameplayTag& Route, const FString& Runway)
{
	const FString Name = Route.ToString();
	const int32 Arr = Name.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const int32 Rwy = Name.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	const int32 At = FMath::Max(Arr, Rwy);
	if (At == INDEX_NONE || Runway.IsEmpty())
	{
		return FGameplayTag();
	}
	return FGameplayTag::RequestGameplayTag(FName(*(Name.Left(At + 4) + Runway)), false);
}

int32 ATrafficDirector::ChooseRunwayCombination(const TArray<FRunwayCombination>& Combinations, const TArray<bool>& Available, int32 Current,
	float WindKt, float WindFromDeg, float MaxTailwindKt, float MaxCrosswindKt, const TArray<FString>& OwnDepartureRunways)
{
	// Tailwind and crosswind on a runway: "27" points 270 degrees (Schiphol's variation of 2 degrees is left out)
	auto Wind = [WindKt, WindFromDeg](const FString& Runway, float& OutTail, float& OutCross)
	{
		const float Heading = FCString::Atof(*Runway.Left(2)) * 10.f;
		const float Angle = FMath::DegreesToRadians(WindFromDeg - Heading);
		OutTail = -WindKt * FMath::Cos(Angle);
		OutCross = FMath::Abs(WindKt * FMath::Sin(Angle));
	};
	auto Usable = [&](const FRunwayCombination& Combination)
	{
		TArray<FString> Runways = { Combination.Arrival };
		for (const FString& Own : OwnDepartureRunways)
		{
			const FString* Swap = Combination.Departures.Find(Own);
			Runways.AddUnique(Swap ? *Swap : Own);
		}
		for (const FString& Runway : Runways)
		{
			float Tail, Cross;
			Wind(Runway, Tail, Cross);
			if (Tail > MaxTailwindKt || Cross > MaxCrosswindKt)
			{
				return false;
			}
		}
		return true;
	};
	if (Combinations.IsValidIndex(Current) && Available.IsValidIndex(Current) && Available[Current] && Usable(Combinations[Current]))
	{
		return Current;
	}
	int32 Best = INDEX_NONE;
	float BestScore = -1e9f;
	for (int32 Index = 0; Index < Combinations.Num(); ++Index)
	{
		if (!Available.IsValidIndex(Index) || !Available[Index])
		{
			continue;
		}
		float Tail, Cross;
		Wind(Combinations[Index].Arrival, Tail, Cross);
		// Usable ones first, then the most headwind; at the same, the earlier (preferred) one
		const float Score = (Usable(Combinations[Index]) ? 1000.f : 0.f) - Tail - 0.01f * Index;
		if (Score > BestScore)
		{
			BestScore = Score;
			Best = Index;
		}
	}
	return Best;
}

const FTaxiGraphRunway* ATrafficDirector::FindGraphRunway(const UTaxiGraphData* Graph, const FString& End)
{
	if (Graph)
	{
		for (const FTaxiGraphRunway& Runway : Graph->Runways)
		{
			if (Runway.EndA.ToString() == End || Runway.EndB.ToString() == End)
			{
				return &Runway;
			}
		}
	}
	return nullptr;
}

bool ATrafficDirector::IsOverRunway(const AATCAircraft* Aircraft, const FTaxiGraphRunway& Runway)
{
	const FVector Location = Aircraft->GetActorLocation();
	const FVector2D A(Runway.A), B(Runway.B);
	const double Length = FVector2D::Distance(A, B);
	const FVector2D Along = (B - A).GetSafeNormal();
	if (Length < 100.0)
	{
		return false;
	}
	const double Ground = FMath::Lerp(Runway.A.Z, Runway.B.Z, FMath::Clamp((FVector2D(Location) - A) | Along, 0.0, Length) / Length);
	if (Location.Z - Ground > 3000.0)
	{
		return false;
	}
	const FVector Forward = Aircraft->GetActorForwardVector();
	const float Nose = Aircraft->GetNoseOffsetCm();
	const float Body = Aircraft->AircraftType ? Aircraft->AircraftType->GetLengthCm() : 4000.f;
	for (const float Offset : { Nose, Nose - 0.5f * Body, Nose - Body })
	{
		const FVector2D Point = FVector2D(Location + Forward * Offset) - A;
		const double At = Point | Along;
		if (At > -3000.0 && At < Length + 3000.0 && FMath::Abs(Point ^ Along) < Runway.HalfWidthCm + 1000.0)
		{
			return true;
		}
	}
	return false;
}

FString ATrafficDirector::RunwayBusy(const TArray<FString>& Runways, const AATCAircraft* Self, float FinalM, bool bCrossing)
{
	// Phase 2 B5: a crossing looks at the time it needs against the landings' ETA, and others crossing far enough away (300 m)
	// do not stop it
	const bool bSlots = bCrossing && Self && PredictiveCrossings();
	const FVector SelfAt = Self ? Self->GetActorLocation() : FVector::ZeroVector;
	auto FarApart = [&SelfAt](const FVector& Other) { return FVector::Dist2D(SelfAt, Other) > 30000.0; };
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Traffic || !Graph)
	{
		return FString();
	}
	auto Ours = [&Runways](const FString& Runway)
	{
		return Runways.ContainsByPredicate([&Runway](const FString& Each) { return Each == Runway || OtherWay(Each) == Runway; });
	};
	auto OverAny = [Graph](const AATCAircraft* Aircraft, const TArray<FString>& Ends)
	{
		for (const FString& End : Ends)
		{
			const FTaxiGraphRunway* Strip = FindGraphRunway(Graph, End);
			if (Strip && IsOverRunway(Aircraft, *Strip))
			{
				return true;
			}
		}
		return false;
	};
	const FName SelfCallsign = Self ? Self->Identity->Callsign : NAME_None;
	// Phase 3: a departure does not fly into the final of a landing on another runway (the dual-arrival demo: 18L and 24
	// departures against the 36C final)
	if (!bCrossing && Self && !Self->IsLanding())
	{
		for (const FString& Runway : Runways)
		{
			// Nor from a runway outside the hard wind limits that the combination in use does not use (it taxied there before
			// the change): it waits, as for a closed runway
			if (WindBlockedEnds.Contains(Runway))
			{
				return FString::Printf(TEXT("runway %s is outside the wind limits (%03.0f/%.0f kt) and not in use"), *Runway, ChoiceInput.WindFromDeg, ChoiceInput.WindKt);
			}
			const FString Conflict = OppositeApproachConflict(Runway);
			if (!Conflict.IsEmpty())
			{
				return Conflict;
			}
		}
	}

	UpdateRunwayUsers();
	for (const TPair<FName, FRunwayUser>& Pair : RunwayUsers)
	{
		if (Pair.Key != SelfCallsign && Pair.Value.Runways.ContainsByPredicate(Ours))
		{
			if (bSlots && Pair.Value.bCrossing && FarApart(Pair.Value.At))
			{
				continue;   // another crossing, far enough along the runway
			}
			return FString::Printf(TEXT("%s is cleared onto it"), *Pair.Key.ToString());
		}
	}
	for (const TPair<FName, FString>& Pair : HelicopterRunways)
	{
		if (Pair.Key != SelfCallsign && Ours(Pair.Value))
		{
			return FString::Printf(TEXT("helicopter %s is on it"), *Pair.Key.ToString());
		}
	}
	TArray<FString> Ends = Runways;
	for (const FString& Runway : Runways)
	{
		Ends.AddUnique(OtherWay(Runway));
	}
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
		if (!Other || Other == Self || Other->IsGoingAround())
		{
			continue;
		}
		if (OverAny(Other, Ends))
		{
			if (bSlots)
			{
				// Behind a landing or takeoff that has passed the crossing and rolls away from it; past another crossing far away
				const FRunwayUser* User = RunwayUsers.Find(Other->Identity->Callsign);
				bool bPast = User && User->bCrossing && FarApart(User->At);
				for (const FString& End : Ends)
				{
					const FTaxiGraphRunway* Strip = FindGraphRunway(Graph, End);
					bPast |= Strip && IsOverRunway(Other, *Strip) && IsPastCrossing(Self, Other, *Strip);
				}
				if (bPast)
				{
					continue;
				}
			}
			return FString::Printf(TEXT("%s is on it"), *Other->Identity->Callsign.ToString());
		}
		// On final for it, still in the air
		const ATaxiRoute* Landing = Other->IsLanding() && !Other->IsOnRunway() ? Other->GetLandingRoute() : nullptr;
		const FString Tag = Landing ? Landing->RouteTag.ToString() : FString();
		const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (bSlots && Arr != INDEX_NONE && Ours(Tag.Mid(Arr + 4)))
		{
			const FString Why = LandingBlocksCrossing(Self, Other, Runways);
			if (!Why.IsEmpty())
			{
				return Why;
			}
			continue;
		}
		if (Arr != INDEX_NONE && Ours(Tag.Mid(Arr + 4)) && Other->GetLandingToGoM() < FinalM)
		{
			return FString::Printf(TEXT("%s is on final, %.1f km out"), *Other->Identity->Callsign.ToString(), Other->GetLandingToGoM() / 1000.f);
		}
	}
	return FString();
}

float ATrafficDirector::CrossingSeconds(const AATCAircraft* Aircraft, const TArray<FString>& Runways) const
{
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const ATaxiRoute* Route = Aircraft && Aircraft->TaxiController ? Aircraft->TaxiController->Route.Get() : nullptr;
	if (!Graph || !Route || !Aircraft->Movement)
	{
		return 0.f;
	}
	TArray<const FTaxiGraphRunway*> Strips;
	for (const FString& End : Runways)
	{
		if (const FTaxiGraphRunway* Strip = FindGraphRunway(Graph, End))
		{
			Strips.AddUnique(Strip);
		}
	}
	auto Inside = [&Strips](const FVector& Point)
	{
		for (const FTaxiGraphRunway* Strip : Strips)
		{
			const FVector2D A(Strip->A), Along = (FVector2D(Strip->B) - A).GetSafeNormal();
			const FVector2D P = FVector2D(Point) - A;
			const double At = P | Along;
			if (At > -3000.0 && At < FVector2D::Distance(A, FVector2D(Strip->B)) + 3000.0 && FMath::Abs(P ^ Along) < Strip->HalfWidthCm + 1000.0)
			{
				return true;
			}
		}
		return false;
	};
	// Along its route from where it stands: in over the strip and out on the far side (within 1.5 km)
	const float From = Aircraft->Movement->Distance;
	const float Length = Route->GetLength();
	float InCm = -1.f;
	float OutCm = -1.f;
	for (float Distance = From; Distance <= FMath::Min(From + 150000.f, Length); Distance += 300.f)
	{
		const bool bIn = Inside(Route->GetLocationAt(Distance));
		if (bIn && InCm < 0.f)
		{
			InCm = Distance;
		}
		if (!bIn && InCm >= 0.f)
		{
			OutCm = Distance;
			break;
		}
	}
	if (OutCm < 0.f)
	{
		return 0.f;
	}
	// Until the tail is out too, 10 m to spare: from standing, up to its crossing speed (15 kt at most), 5 s to react
	const UAircraftTypeData* Type = Aircraft->AircraftType;
	const float Body = Type ? Type->GetLengthCm() : 4000.f;
	const float Way = OutCm - From + FMath::Max(Body - Aircraft->GetNoseOffsetCm(), 0.f) + 1000.f;
	const float Speed = FMath::Min(Type ? Type->GetMaxTaxiSpeedCms() : 1290.f, 15.f * ATCUnits::KnotsToCms);
	const float Accel = FMath::Max(0.6f * Aircraft->Movement->AccelerationCms2, 20.f);   // the jerk-limited start: about 60 %
	const float AccelWay = Speed * Speed / (2.f * Accel);
	const float Seconds = Way <= AccelWay ? FMath::Sqrt(2.f * Way / Accel) : Speed / Accel + (Way - AccelWay) / Speed;
	return 5.f + Seconds;
}

bool ATrafficDirector::IsPastCrossing(const AATCAircraft* Self, const AATCAircraft* Other, const FTaxiGraphRunway& Strip)
{
	if (!Self || !Other)
	{
		return false;
	}
	// Only what rolls away by itself: a landing on its rollout (or in the flare) and a takeoff; nothing that taxies on the runway
	FVector Way;
	if (Other->IsLanding())
	{
		Way = Other->GetLandingDirection();
	}
	else if (Other->IsTakingOff())
	{
		Way = Other->GetActorForwardVector();
	}
	else
	{
		return false;
	}
	const FVector2D A(Strip.A), Along = (FVector2D(Strip.B) - A).GetSafeNormal();
	const double Sign = FVector2D(Way) | Along;
	if (FMath::Abs(Sign) < 0.8)
	{
		return false;   // not along the runway (yet)
	}
	const double SelfAt = (FVector2D(Self->GetActorLocation()) - A) | Along;
	const double OtherAt = (FVector2D(Other->GetActorLocation()) - A) | Along;
	// Its tail past the far wingtip of the crossing, 150 m to spare
	const float OtherTail = FMath::Max((Other->AircraftType ? Other->AircraftType->GetLengthCm() : 4000.f) - Other->GetNoseOffsetCm(), 0.f);
	const float SelfHalfSpan = 50.f * (Self->AircraftType ? Self->AircraftType->WingspanM : 36.f);
	return (OtherAt - SelfAt) * FMath::Sign(Sign) > OtherTail + SelfHalfSpan + 15000.0;
}

FString ATrafficDirector::LandingBlocksCrossing(const AATCAircraft* Self, const AATCAircraft* Landing, const TArray<FString>& Runways) const
{
	const float ToGoM = Landing->GetLandingToGoM();
	const FString Callsign = Landing->Identity->Callsign.ToString();
	// Phase 3 (B11): in LVP crossings keep a longer part of the final free (a placeholder, UATCRunwayOpsSettings)
	const UTrafficSubsystem* Weather = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const float MinFinalM = Weather && Weather->Lvp != ELvpPhase::None ? FMath::Max(CrossingMinFinalM, GetDefault<UATCRunwayOpsSettings>()->LvpCrossingMinFinalM) : CrossingMinFinalM;
	if (ToGoM < MinFinalM)
	{
		return FString::Printf(TEXT("%s is on final, %.1f km out (inside %.1f km%s)"), *Callsign, ToGoM / 1000.f, MinFinalM / 1000.f, MinFinalM > CrossingMinFinalM ? TEXT(", LVP") : TEXT(""));
	}
	const float Crossing = CrossingSeconds(Self, Runways);
	if (Crossing <= 0.f)
	{
		// Its way over the runway not found: the fixed window
		return ToGoM < CrossingFinalM ? FString::Printf(TEXT("%s is on final, %.1f km out"), *Callsign, ToGoM / 1000.f) : FString();
	}
	float Eta = 0.f;
	if (!LeavesCrossingSlot(ToGoM, Landing->GetLandingSpeedCms(), Crossing, MinFinalM, CrossingMarginSeconds, &Eta))
	{
		return FString::Printf(TEXT("%s is on final, %.0f s from the threshold; the crossing takes %.0f s and %.0f s must be left"), *Callsign, Eta, Crossing,
			CrossingMarginSeconds);
	}
	return FString();
}

bool ATrafficDirector::LeavesCrossingSlot(float ToGoM, float LandingSpeedCms, float CrossingSeconds, float MinFinalM, float MarginSeconds, float* OutEtaSeconds)
{
	// To the threshold (touchdown is 300 to 450 m past it: 600 m taken off), no slower than 100 kt
	const float Speed = FMath::Max(LandingSpeedCms, 100.f * ATCUnits::KnotsToCms);
	const float Eta = FMath::Max(ToGoM * 100.f - 60000.f, 0.f) / Speed;
	if (OutEtaSeconds)
	{
		*OutEtaSeconds = Eta;
	}
	return ToGoM >= MinFinalM && CrossingSeconds > 0.f && Eta >= CrossingSeconds + MarginSeconds;
}

FString ATrafficDirector::RunwayBusyForHelicopter(FName Helicopter, const FString& Runway, float FinalM)
{
	// Its own claim does not count
	const FString Mine = HelicopterRunways.FindRef(Helicopter);
	HelicopterRunways.Remove(Helicopter);
	const FString Why = RunwayBusy({ Runway }, nullptr, FinalM);
	if (!Mine.IsEmpty())
	{
		HelicopterRunways.Add(Helicopter, Mine);
	}
	return Why;
}

void ATrafficDirector::ClaimRunwayForHelicopter(FName Helicopter, const FString& Runway)
{
	HelicopterRunways.Add(Helicopter, Runway);
	UE_LOG(LogATC, Display, TEXT("TrafficDirector: runway %s claimed by helicopter %s"), *Runway, *Helicopter.ToString());
}

void ATrafficDirector::ReleaseRunwayForHelicopter(FName Helicopter)
{
	FString Runway;
	if (HelicopterRunways.RemoveAndCopyValue(Helicopter, Runway))
	{
		UE_LOG(LogATC, Display, TEXT("TrafficDirector: runway %s free again, helicopter %s is off it"), *Runway, *Helicopter.ToString());
	}
}

bool ATrafficDirector::IsSameRunwayOtherWay(const FString& A, const FString& B)
{
	auto Side = [](const FString& Runway) { return Runway.Len() > 2 ? Runway[2] : TEXT(' '); };
	const TCHAR Mirrored = Side(A) == TEXT('L') ? TEXT('R') : Side(A) == TEXT('R') ? TEXT('L') : Side(A);
	return A.Len() >= 2 && B.Len() >= 2 && FMath::Abs(FCString::Atoi(*A.Left(2)) - FCString::Atoi(*B.Left(2))) == 18 && Mirrored == Side(B);
}

FString ATrafficDirector::OtherWay(const FString& Runway)
{
	if (Runway.Len() < 2)
	{
		return FString();
	}
	const int32 Number = (FCString::Atoi(*Runway.Left(2)) + 17) % 36 + 1;
	const FString Side = Runway.Mid(2);
	return FString::Printf(TEXT("%02d%s"), Number, Side == TEXT("L") ? TEXT("R") : Side == TEXT("R") ? TEXT("L") : *Side);
}

const FRunwayCombination* ATrafficDirector::GetRunwayCombination() const
{
	return RunwayCombinations.IsValidIndex(RunwayCombination) ? &RunwayCombinations[RunwayCombination] : nullptr;
}

void ATrafficDirector::GetRunwaysInUse(TSet<FString>& OutLanding, TSet<FString>& OutTakeoff) const
{
	for (const FString* Each : { &ArrivalRunway, &SecondArrivalRunway })
	{
		if (!Each->IsEmpty() && !IsRunwayClosed(*Each))
		{
			OutLanding.Add(*Each);
		}
	}
	if (const FRunwayCombination* Combination = GetRunwayCombination())
	{
		for (const TPair<FString, FString>& Pair : Combination->Departures)
		{
			if (!Pair.Value.IsEmpty() && !IsRunwayClosed(Pair.Value))
			{
				OutTakeoff.Add(Pair.Value);
			}
		}
	}
	for (const TPair<FName, FString>& Pair : DepartureRunwayFor)
	{
		if (!Pair.Value.IsEmpty() && !IsRunwayClosed(Pair.Value))
		{
			OutTakeoff.Add(Pair.Value);
		}
	}
}

FName ATrafficDirector::DepartsAgainst(const FString& Arrival) const
{
	// On its way to the other way of this runway, or taking off from it less than 90 s ago. One that climbs away longer is
	// clear of a landing from that side (08-12-2026: waiting until it was out of sight kept 06 free for 5 minutes)
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const FString OtherEnd = OtherWay(Arrival);
	for (const TPair<FName, FString>& Pair : DepartingTo)
	{
		// Phase 3: not one for a runway outside the wind limits: it waits at the holding point and does not go
		if (Pair.Value == OtherEnd && !WindBlockedEnds.Contains(OtherEnd) && Traffic && Traffic->FindAircraft(Pair.Key))
		{
			return Pair.Key;
		}
	}
	const TPair<FName, float>* Last = LastTakeoff.Find(OtherEnd);
	return Last && Now() - Last->Value < 90.f ? Last->Key : NAME_None;
}

FName ATrafficDirector::LandsAgainst(const FString& Arrival) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic || Arrival.IsEmpty())
	{
		return NAME_None;
	}
	const FString Suffix = TEXT(".Arr") + OtherWay(Arrival);
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		const ATaxiRoute* Landing = Aircraft && Aircraft->IsLanding() && !Aircraft->IsGoingAround() ? Aircraft->GetLandingRoute() : nullptr;
		if (Landing && Landing->RouteTag.ToString().EndsWith(Suffix))
		{
			return Aircraft->Identity->Callsign;
		}
	}
	return NAME_None;
}

void ATrafficDirector::UpdateRunwayCombination()
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	// Phase 3: the wind, weather and time of day of this look (every 10 s), for the wind checks until the next one
	ChoiceInput = MakeChoiceInput();
	TArray<FString> Own;
	for (const FTrafficGate& Gate : Gates)
	{
		const FString Route = Gate.DepartureRoute.ToString();
		const int32 Rwy = Route.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Rwy != INDEX_NONE)
		{
			Own.AddUnique(Route.Mid(Rwy + 4));
		}
	}
	int32 Choice = INDEX_NONE;
	const FString Forced = CVarRunways.GetValueOnGameThread();
	const ERunwayMode Mode = GetRunwayMode();
	FString Why;
	if (!Forced.IsEmpty())
	{
		// By hand (the operator, atc.Runways): never outside the wind limits (Phase 3: no silent bypass of a safety check)
		Choice = RunwayCombinations.IndexOfByPredicate([&Forced](const FRunwayCombination& Combination) { return Combination.Name.Equals(Forced, ESearchCase::IgnoreCase); });
		FString Worst;
		if (IsUsableCombination(Choice) && !IsWithinWindLimits(Choice, &Worst))
		{
			UE_LOG(LogATC, Warning, TEXT("%s: %s chosen by hand is outside the wind limits (%s): not used"), *GetName(), *Forced, *Worst);
			Choice = INDEX_NONE;
		}
		Choice = IsUsableCombination(Choice) ? Choice : INDEX_NONE;
		Why = Choice != INDEX_NONE ? (RunwayCombinations[Choice].bDemo ? TEXT("chosen by hand: DEMONSTRATION, not a standard Schiphol configuration") : TEXT("chosen by hand")) : FString();
	}
	// Phase 3 (C1): Training, Schiphol's preference table
	if (Choice == INDEX_NONE && Mode == ERunwayMode::Training)
	{
		Choice = ChooseTrainingCombination();
		Why = RunwayChoiceWhy;
		// None of the table can be used (its routes missing, runways closed): the one in use stays
		Choice = Choice == INDEX_NONE ? RunwayCombination : Choice;
	}
	// Showcase (user 08-12-2026, a demonstration): the next one every atc.RunwayRotationMinutes, in the order of the list, the
	// peak hour 18R + 18C; Phase 3: none outside the wind limits (skipped, the rotation goes on with the next one)
	const float RotationMinutes = CVarRunwayRotationMinutes.GetValueOnGameThread();
	if (Choice == INDEX_NONE && Mode == ERunwayMode::Showcase && IsPeakHour())
	{
		Choice = RunwayCombinations.IndexOfByPredicate([](const FRunwayCombination& Combination) { return Combination.bPeak; });
		FString Worst;
		if (IsUsableCombination(Choice) && !IsWithinWindLimits(Choice, &Worst) && ShowcaseSkipLogged != TEXT("Peak"))
		{
			ShowcaseSkipLogged = TEXT("Peak");
			UE_LOG(LogATC, Display, TEXT("%s: showcase: the peak hour combination is skipped, outside the wind limits (%s)"), *GetName(), *Worst);
		}
		Choice = IsUsableCombination(Choice) && IsWithinWindLimits(Choice) ? Choice : INDEX_NONE;
	}
	if (Choice == INDEX_NONE && Mode == ERunwayMode::Showcase)
	{
		Choice = RotationAt(Now());
	}
	TArray<bool> NotPeak = CombinationAvailable;
	for (int32 Index = 0; Index < NotPeak.Num() && Index < RunwayCombinations.Num(); ++Index)
	{
		NotPeak[Index] &= !RunwayCombinations[Index].bPeak && !UsesClosedRunway(Index) && RunwayCombinations[Index].Preference == INDEX_NONE && !RunwayCombinations[Index].bDemo;
	}
	if (Choice == INDEX_NONE && Mode == ERunwayMode::Showcase)
	{
		Choice = ChooseRunwayCombination(RunwayCombinations, NotPeak, RunwayCombination, Traffic ? Traffic->WindSpeedKt : 0.f,
			Traffic ? Traffic->WindFromDeg : 240.f, MaxTailwindKt, MaxCrosswindKt, Own);
	}
	if (Mode == ERunwayMode::Showcase && Forced.IsEmpty())
	{
		Why = TEXT("SHOWCASE (demonstration, not real Schiphol operations)");
	}
	if (Choice != INDEX_NONE && Forced.IsEmpty() && Mode == ERunwayMode::Showcase)
	{
		FString Worst;
		bRunwaysRestricted = !IsWithinWindLimits(Choice, &Worst);
		Why += bRunwaysRestricted ? FString::Printf(TEXT("; RESTRICTED: %s"), *Worst) : FString();
	}
	else if (!Forced.IsEmpty())
	{
		bRunwaysRestricted = Choice != INDEX_NONE && RunwayCombinations[Choice].bDemo;
	}
	RunwayChoiceWhy = Why;
	// Every combination uses a closed runway (operator): the one in use stays
	if (Choice == INDEX_NONE && ClosedRunways.Num() > 0)
	{
		Choice = RunwayCombination;
	}
	if (Choice != RunwayCombination)
	{
		const FRunwayCombination* Old = GetRunwayCombination();
		RunwayCombination = Choice;
		const FRunwayCombination* New = GetRunwayCombination();
		TArray<FString> Runways;
		for (const FString& Runway : Own)
		{
			const FString* Swap = New ? New->Departures.Find(Runway) : nullptr;
			Runways.AddUnique(Swap ? *Swap : Runway);
		}
		const FString Departing = FString::Join(Runways, TEXT(" and "));
		UE_LOG(LogATC, Display, TEXT("%s: runways %s -> %s: landing %s, departing %s (%s)"), *GetName(), Old ? *Old->Name : TEXT("-"),
			New ? *New->Name : TEXT("-"), New ? *(New->Arrival + (New->SecondArrival.IsEmpty() ? FString() : TEXT(" and ") + New->SecondArrival)) : TEXT("?"), *Departing,
			!Forced.IsEmpty() ? *Why : Mode == ERunwayMode::Training ? *FString::Printf(TEXT("training: %s; wind %03.0f/%.0f kt"), *Why, Traffic ? Traffic->WindFromDeg : 0.f, Traffic ? Traffic->WindSpeedKt : 0.f)
			: New && New->bPeak ? TEXT("showcase: peak hour")
			: RotationMinutes > 0.f ? *FString::Printf(TEXT("showcase: every %.0f minutes the next one"), RotationMinutes)
			: *FString::Printf(TEXT("showcase by wind: %03.0f/%.0f kt"), Traffic ? Traffic->WindFromDeg : 0.f, Traffic ? Traffic->WindSpeedKt : 0.f));

	}
	// The departures change at once, the landings once no departure goes the other way on their new runway any more (it was
	// a departure runway before: 18R/24 -> 06/36L lands on 18R until the last one for 24 is gone)
	const FString Wanted = GetRunwayCombination() ? GetRunwayCombination()->Arrival : FString();
	if (Wanted != ArrivalRunway)
	{
		const FName Against = ArrivalRunway.IsEmpty() ? NAME_None : DepartsAgainst(Wanted);
		if (!Against.IsNone() && Against != HeldBy)
		{
			HeldBy = Against;
			UE_LOG(LogATC, Display, TEXT("%s: landings stay on %s while %s departs from %s"), *GetName(), *ArrivalRunway, *Against.ToString(), *OtherWay(Wanted));
		}
		if (Against.IsNone())
		{
			UE_LOG(LogATC, Display, TEXT("%s: landings now on %s (were on %s)"), *GetName(), Wanted.IsEmpty() ? TEXT("the map's own routes") : *Wanted,
				ArrivalRunway.IsEmpty() ? TEXT("-") : *ArrivalRunway);
			ArrivalRunway = Wanted;
		}
	}
	// The last combination with these landings (Mixed -> 18R/36C keeps 18R: then 18R/36C)
	if (Wanted == ArrivalRunway)
	{
		LandingCombination = RunwayCombination;
	}
	// The second landing runway of the peak hour, once nothing departs the other way on it any more (36C before 18C)
	const FString Second = GetRunwayCombination() && Wanted == ArrivalRunway ? GetRunwayCombination()->SecondArrival : FString();
	const FString NewSecond = !Second.IsEmpty() && DepartsAgainst(Second).IsNone() ? Second : FString();
	if (NewSecond != SecondArrivalRunway)
	{
		UE_LOG(LogATC, Display, TEXT("%s: %s"), *GetName(), NewSecond.IsEmpty() ? *FString::Printf(TEXT("no landings on %s any more"), *SecondArrivalRunway)
			: *FString::Printf(TEXT("landings on %s too, in turn with %s"), *NewSecond, *ArrivalRunway));
		SecondArrivalRunway = NewSecond;
	}
	if (Traffic)
	{
		Traffic->LandingRunwayEnd = ArrivalRunway.IsEmpty() ? NAME_None : FName(*ArrivalRunway);
		// Phase 3: the ends in use, for the spawn queue (a landing queued for the other way of one of them is dropped)
		Traffic->ActiveRunwayEnds.Reset();
		for (const FString& End : { ArrivalRunway, SecondArrivalRunway })
		{
			if (!End.IsEmpty())
			{
				Traffic->ActiveRunwayEnds.AddUnique(FName(*End));
			}
		}
		if (const FRunwayCombination* Now = GetRunwayCombination())
		{
			for (const TPair<FString, FString>& Pair : Now->Departures)
			{
				if (!Pair.Value.IsEmpty())
				{
					Traffic->ActiveRunwayEnds.AddUnique(FName(*Pair.Value));
				}
			}
		}
		// Phase 3 (wind safety): ends outside the hard wind limits that the combination in use does not use. After a change
		// the landings can stay on the old runway, and departures keep the runway they taxi to: in the storm test (060/35,
		// 22-12-2026) landings went on to 18R with 19 kt tailwind and departures took off from 24 with 35 kt tailwind. Such a
		// runway now gets no landings and its departures wait at the holding point (as for a closed runway). The combination
		// in use itself stays usable when nothing is within the limits (RESTRICTED, shown to the operator). General aviation
		// too: it picks the end of 04/22 into the wind when it starts up; one that picked 22 before the storm waited (HBFPF)
		WindBlockedEnds.Reset();
		const TArray<FString> InUse = RunwaysOf(RunwayCombination);
		if (const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld()))
		{
			for (const FTaxiGraphRunway& Strip : Graph->Runways)
			{
				for (const FName& EndName : { Strip.EndA, Strip.EndB })
				{
					const FString End = EndName.ToString();
					if (!End.IsEmpty() && !InUse.Contains(End) && !ATCRunwayOps::WithinLimits({ End }, ChoiceInput, *GetDefault<UATCRunwayOpsSettings>()))
					{
						WindBlockedEnds.Add(End);
					}
				}
			}
		}
		Traffic->WindBlockedRunwayEnds.Reset();
		for (const FString& End : WindBlockedEnds)
		{
			Traffic->WindBlockedRunwayEnds.Add(FName(*End));
		}
	}
}

int32 ATrafficDirector::CombinationAt(float Time) const
{
	const int32 Peak = RunwayCombinations.IndexOfByPredicate([](const FRunwayCombination& Combination) { return Combination.bPeak; });
	return IsPeakHour(Time - Now()) && IsUsableCombination(Peak) ? Peak : RotationAt(Time);
}

int32 ATrafficDirector::RotationAt(float Time) const
{
	const float RotationMinutes = CVarRunwayRotationMinutes.GetValueOnGameThread();
	if (RotationMinutes <= 0.f)
	{
		return INDEX_NONE;
	}
	const int32 Step = FMath::Max(FMath::FloorToInt32((Time - RotationStart) / (RotationMinutes * 60.f)), 0);
	for (int32 Try = 0; Try < RunwayCombinations.Num(); ++Try)
	{
		const int32 Index = (Step + Try) % RunwayCombinations.Num();
		if (IsUsableCombination(Index) && !RunwayCombinations[Index].bPeak && RunwayCombinations[Index].Preference == INDEX_NONE && !RunwayCombinations[Index].bDemo
			&& IsWithinWindLimits(Index))
		{
			return Index;
		}
	}
	return INDEX_NONE;
}

FGameplayTag ATrafficDirector::DepartureRouteOf(int32 Gate) const
{
	const FTrafficGate& Of = Gates[Gate];
	const FRunwayCombination* Combination = GetRunwayCombination();
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const FString Route = Of.DepartureRoute.ToString();
	const int32 Rwy = Route.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	if (!Combination || !Traffic || Rwy == INDEX_NONE)
	{
		return Of.DepartureRoute;
	}
	// Its runway in this combination; without a route there, another departure runway of the combination. Planned routes
	// (atc.DynamicRoutes) need no fixed route: a route name (its tag) is enough
	const FString Own = Route.Mid(Rwy + 4);
	TArray<FString> Runways;
	const FString* Swap = Combination->Departures.Find(Own);
	Runways.Add(Swap ? *Swap : Own);
	// While the landings still wait to change (a departure goes against their new runway) it departs as in the combination of
	// those landings, not against them (18R/36C -> 06/36L with one for 24 still out: 36C, not 36L, live run 08-12-2026)
	const FRunwayCombination* Landing = RunwayCombinations.IsValidIndex(LandingCombination) ? &RunwayCombinations[LandingCombination] : nullptr;
	if (Landing && Landing != Combination && IsSameRunwayOtherWay(Runways[0], ArrivalRunway))
	{
		const FString* Before = Landing->Departures.Find(Own);
		const FString Instead = Before ? *Before : Own;
		if (!IsSameRunwayOtherWay(Instead, ArrivalRunway) && !IsSameRunwayOtherWay(Instead, Combination->Arrival))
		{
			Runways.Insert(Instead, 0);
		}
	}
	for (const TPair<FString, FString>& Pair : Combination->Departures)
	{
		Runways.AddUnique(Pair.Value);
	}
	for (const FTrafficGate& Other : Gates)
	{
		const FString OtherRoute = Other.DepartureRoute.ToString();
		const FString OtherOwn = OtherRoute.Mid(OtherRoute.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4);
		if (!Combination->Departures.Contains(OtherOwn))
		{
			Runways.AddUnique(OtherOwn);
		}
	}
	// The rotation is planned ahead: first a runway where it does not keep coming landings the other way waiting too long
	// (HoldsComingLandings; Mixed just before 06/36L: 36C, not 24). None: the first one, and Depart lets it wait at the gate
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		for (const FString& Runway : Runways)
		{
			const FGameplayTag Tag = ForRunway(Of.DepartureRoute, Runway);
			if (Tag.IsValid() && !IsRunwayClosed(Runway) && (UTrafficSubsystem::UsesDynamicRoutes() || Traffic->FindRoute(Tag)) && (Pass == 1 || !HoldsComingLandings(Gate, Runway)))
			{
				return Tag;
			}
		}
	}
	return Of.DepartureRoute;
}

float ATrafficDirector::ExpectedTaxiMinutes(int32 Gate, const FString& Runway) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const AStand* Stand = Traffic && Gates.IsValidIndex(Gate) ? Traffic->FindStand(Gates[Gate].Stand) : nullptr;
	if (!Stand || !Graph)
	{
		return 10.f;
	}
	for (const FTaxiGraphRunway& Each : Graph->Runways)
	{
		if (Each.EndA.ToString() == Runway || Each.EndB.ToString() == Runway)
		{
			const FVector Threshold = Each.EndA.ToString() == Runway ? Each.A : Each.B;
			return 5.3f + 3.33f * FVector::Dist2D(Stand->GetParkingTransform().GetLocation(), Threshold) / 100000.f;
		}
	}
	return 10.f;
}

bool ATrafficDirector::HoldsComingLandings(int32 Gate, const FString& Runway) const
{
	const float Slot = CVarRunwayRotationMinutes.GetValueOnGameThread() * 60.f;
	if (Slot <= 0.f || !CVarRunways.GetValueOnGameThread().IsEmpty() || GetRunwayMode() != ERunwayMode::Showcase)
	{
		return false;
	}
	// The first landings the other way before it is off; they wait for it until then (DepartsAgainst): at most half of
	// their block (18R: 15 minutes, so 7.5; 06: 5 minutes, so 2.5; a third left 36L almost unused, live run 08-12-2026)
	const float Takeoff = Now() + ExpectedTaxiMinutes(Gate, Runway) * 60.f;
	auto Against = [this, &Runway](float Time)
	{
		const int32 Index = CombinationAt(Time);
		return RunwayCombinations.IsValidIndex(Index) && (IsSameRunwayOtherWay(Runway, RunwayCombinations[Index].Arrival)
			|| IsSameRunwayOtherWay(Runway, RunwayCombinations[Index].SecondArrival));
	};
	for (float Time = Now(); Time < Takeoff; Time += 30.f)
	{
		if (Against(Time))
		{
			float End = Time;
			while (End < Time + 3600.f && Against(End))
			{
				End += 30.f;
			}
			return Takeoff - Time > (End - Time) / 2.f;
		}
	}
	return false;
}

FGameplayTag ATrafficDirector::ArrivalRouteOf(const FGameplayTag& OwnRoute) const
{
	const FRunwayCombination* Combination = GetRunwayCombination();
	if (!Combination || !OwnRoute.IsValid())
	{
		return OwnRoute;
	}
	// Landings over planned routes (atc.FixedArrivalRoutes 0) need no fixed route: a route name (its tag) is enough
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const FGameplayTag Tag = ForRunway(OwnRoute, SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway);
	return Tag.IsValid() && Traffic && (UTrafficSubsystem::UsesPlannedArrivals() || Traffic->FindRoute(Tag)) ? Tag : FGameplayTag();
}

bool ATrafficDirector::IsArrivalOf(int32 Gate, const FGameplayTag& Route) const
{
	// Stand.EHAM.D7 -> Route.EHAM.D7.
	const FString Prefix = TEXT("Route.") + Gates[Gate].Stand.ToString().RightChop(6) + TEXT(".");
	const FString Name = Route.ToString();
	return Name.StartsWith(Prefix) && Name.Contains(TEXT(".Arr"));
}

void ATrafficDirector::BeginPlay()
{
	Super::BeginPlay();
	if (bStartOnBeginPlay)
	{
		// Next frame: stands and routes register themselves in their own BeginPlay
		GetWorldTimerManager().SetTimerForNextTick(this, &ATrafficDirector::StartTraffic);
	}
}

void ATrafficDirector::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	StopTraffic();
	Super::EndPlay(EndPlayReason);
}

float ATrafficDirector::Now() const
{
	return GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
}

void ATrafficDirector::StartTraffic()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_StartTraffic);
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	UAircraftSpawnSubsystem* Spawner = GetWorld()->GetSubsystem<UAircraftSpawnSubsystem>();
	if (bRunning || !Traffic || !Spawner || !TrafficMix || Gates.Num() == 0)
	{
		UE_LOG(LogATC, Warning, TEXT("%s: traffic not started (already running, no gates or no traffic mix)."), *GetName());
		return;
	}
	bRunning = true;
	AlignStandsToLeadIns();
	Traffic->OnAircraftEvent.AddUniqueDynamic(this, &ATrafficDirector::HandleAircraftEvent);
	GetWorldTimerManager().SetTimer(PrePlanTimer, this, &ATrafficDirector::PrePlanNext, 0.25f, true);

	// Two landing runways whenever the Polderbaan lands (user 21-12-2026, "peak-hour dual arrivals"): 18R and 18C in turn, like
	// Schiphol in its peaks (the user chose 18C over 36C: a 36C final comes in low over the 24 departures). 18C landings rule
	// out departures from 36C, so those go from the Aalsmeerbaan 18L: Mixed = 24 + 18L, 18R/36C = 18L. atc.DualArrivals 0: as before
	if (CVarDualArrivals.GetValueOnGameThread() != 0)
	{
		for (FRunwayCombination& Combination : RunwayCombinations)
		{
			if (Combination.Arrival == TEXT("18R") && Combination.SecondArrival.IsEmpty())
			{
				Combination.SecondArrival = TEXT("18C");
				for (TPair<FString, FString>& Pair : Combination.Departures)
				{
					Pair.Value = Pair.Value == TEXT("36C") ? TEXT("18L") : Pair.Value;
				}
			}
		}
	}

	// Phase 3 (C1): the combinations of Schiphol's preference table for the Training mode, after the showcase list: every row
	// with and without its second landing / takeoff runway (peaks). The gates' own departure runways (24, 36L) go to S1 / S2:
	// one that is S1 or S2 stays, the others take what is left. And the user's dual-arrival demonstration (18R + 36C), by hand only
	OwnDepartureRunways.Reset();
	for (const FTrafficGate& Gate : Gates)
	{
		const FString Route = Gate.DepartureRoute.ToString();
		const int32 Rwy = Route.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Rwy != INDEX_NONE)
		{
			OwnDepartureRunways.AddUnique(Route.Mid(Rwy + 4));
		}
	}
	OwnDepartureRunways.Sort([](const FString& A, const FString& B) { return A > B; });   // 36L before 24
	RunwayCombinations.RemoveAll([](const FRunwayCombination& Each) { return Each.Preference != INDEX_NONE || Each.bDemo; });
	auto MapDepartures = [this](const FString& S1, const FString& S2)
	{
		TArray<FString> Used = { S1 };
		if (!S2.IsEmpty())
		{
			Used.Add(S2);
		}
		TArray<FString> Free = Used;
		for (const FString& Own : OwnDepartureRunways)
		{
			Free.Remove(Own);
		}
		TMap<FString, FString> Departures;
		for (const FString& Own : OwnDepartureRunways)
		{
			if (!Used.Contains(Own))
			{
				Departures.Add(Own, Free.Num() > 0 ? Free[0] : S1);
				if (Free.Num() > 0)
				{
					Free.RemoveAt(0);
				}
			}
		}
		return Departures;
	};
	const TArray<FRunwayPreference>& Table = GetDefault<UATCRunwayOpsSettings>()->Preferences;
	for (int32 Row = 0; Row < Table.Num(); ++Row)
	{
		const FRunwayPreference& Pref = Table[Row];
		for (int32 Variant = 0; Variant < 4; ++Variant)
		{
			const bool bL2 = (Variant & 1) != 0;
			const bool bS2 = (Variant & 2) != 0;
			if ((bL2 && Pref.L2.IsEmpty()) || (bS2 && Pref.S2.IsEmpty()) || (bL2 && bS2 && Pref.L2 == Pref.S2))
			{
				continue;
			}
			FRunwayCombination& Each = RunwayCombinations.AddDefaulted_GetRef();
			Each.Name = FString::Printf(TEXT("T%s%s%s"), *Pref.Name, bL2 ? TEXT(" L2") : TEXT(""), bS2 ? TEXT(" S2") : TEXT(""));
			Each.Arrival = Pref.L1;
			Each.SecondArrival = bL2 ? Pref.L2 : FString();
			Each.Departures = MapDepartures(Pref.S1, bS2 ? Pref.S2 : FString());
			Each.Preference = Row;
			Each.bSecondDeparture = bS2;
		}
	}
	{
		FRunwayCombination& Demo = RunwayCombinations.AddDefaulted_GetRef();
		Demo.Name = TEXT("Demo 18R+36C");
		Demo.Arrival = TEXT("18R");
		Demo.SecondArrival = TEXT("36C");
		Demo.Departures = MapDepartures(TEXT("24"), TEXT("18L"));
		Demo.bDemo = true;
	}
	// The runways' true headings from the map (Phase 3, B3: the wind on the real heading, not the number x 10)
	RunwayHeadings.Reset();
	if (const UTaxiGraphData* HeadingGraph = UTaxiGraphData::ForWorld(GetWorld()); HeadingGraph && Traffic->NorthYawDeg.IsSet())
	{
		for (const FTaxiGraphRunway& Each : HeadingGraph->Runways)
		{
			const float YawA = float(FMath::RadiansToDegrees(FMath::Atan2(Each.B.Y - Each.A.Y, Each.B.X - Each.A.X)));
			RunwayHeadings.Add(Each.EndA.ToString(), FMath::Fmod(YawA - Traffic->NorthYawDeg.GetValue() + 720.f, 360.f));
			RunwayHeadings.Add(Each.EndB.ToString(), FMath::Fmod(YawA + 180.f - Traffic->NorthYawDeg.GetValue() + 720.f, 360.f));
		}
		FString Headings;
		for (const TPair<FString, float>& Pair : RunwayHeadings)
		{
			Headings += FString::Printf(TEXT("%s %.1f, "), *Pair.Key, Pair.Value);
		}
		UE_LOG(LogATC, Display, TEXT("%s: runway headings (true, from the map): %s"), *GetName(), *Headings.LeftChop(2));
	}

	// The runway combinations whose landing routes are in the map (at least one gate has one); landings over planned routes:
	// whose landing runway is in the taxi network
	CombinationAvailable.Reset();
	FString Available;
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	for (const FRunwayCombination& Combination : RunwayCombinations)
	{
		bool bThere = false;
		for (const FTrafficGate& Gate : Gates)
		{
			const FGameplayTag Tag = ForRunway(Gate.ArrivalRoute, Combination.Arrival);
			bThere |= Tag.IsValid() && (UTrafficSubsystem::UsesPlannedArrivals() ? Graph && ATCTaxiPlanner::FindRunwayEnd(*Graph, FName(*Combination.Arrival))
				: Traffic->FindRoute(Tag) != nullptr);
		}
		CombinationAvailable.Add(bThere);
		Available += bThere ? Combination.Name + TEXT(" ") : FString();
	}
	RunwayCombination = INDEX_NONE;
	ArrivalRunway.Reset();
	SecondArrivalRunway.Reset();
	RotationStart = Now();
	UpdateRunwayCombination();
	GetWorldTimerManager().SetTimer(RunwayTimer, this, &ATrafficDirector::UpdateRunwayCombination, 10.f, true);
	UE_LOG(LogATC, Display, TEXT("%s: runway combinations with routes: %s"), *GetName(), Available.IsEmpty() ? TEXT("none (the map's own routes)") : *Available);
	Spawner->OnAircraftSpawned.AddUniqueDynamic(this, &ATrafficDirector::HandleSpawned);

	// Every model of the fleet in the background now: loading one when its first aircraft spawns stalled the game
	// (FlushAsyncLoading about once a minute). The types themselves are small data assets
	TArray<FSoftObjectPath> Models;
	for (const FTrafficMixEntry& Entry : TrafficMix->Entries)
	{
		if (const UAircraftTypeData* Type = Entry.Type.LoadSynchronous())
		{
			Models.AddUnique(Type->Mesh.ToSoftObjectPath());
			for (const FAircraftLivery& Livery : Type->Liveries)
			{
				Models.AddUnique(Livery.Mesh.ToSoftObjectPath());
				Models.AddUnique(Livery.Paint.ToSoftObjectPath());
			}
		}
	}
	Models.RemoveAll([](const FSoftObjectPath& Path) { return Path.IsNull(); });
	FleetModels = UAssetManager::GetStreamableManager().RequestAsyncLoad(Models, FStreamableDelegate::CreateWeakLambda(this, [this]() { WarmUpModels(); }));
	UE_LOG(LogATC, Display, TEXT("%s: loading %d aircraft models and liveries in the background"), *GetName(), Models.Num());

	// A normal day is already going: part of the gates have an aircraft in its turnaround, ready at different times.
	// A gate with a parked model of the map has one (ParkedModelShare of them): it takes the model's place and leaves
	// later in the day. The other models are taken away, so fewer aircraft run and their gates are free for arrivals.
	// At most MaxInitialAircraft in all: the gates with a model first (every other one, in their order), then the others
	// spread over the piers in proportion (user 08-12-2026: balanced): the k-th of a pier of n gates at (k + 0.5) / n, in a
	// random order within the pier
	int32 Parked = 0, StandIns = 0, ModelGates = 0;
	EmptiedGates.Reset();
	GateUses.Init(0, Gates.Num());
	TArray<int32> Order, Others;
	TMap<FString, int32> PierSize, PierCount;
	TMap<int32, float> Turn;
	for (int32 Index = 0; Index < Gates.Num(); ++Index)
	{
		++PierSize.FindOrAdd(PierOf(Index));
		if (Gates[Index].ParkedModels.Num() > 0)
		{
			Order.Add(Index);
		}
		else
		{
			Others.Insert(Index, Random.RandRange(0, Others.Num()));
		}
	}
	for (const int32 Index : Others)
	{
		Turn.Add(Index, (PierCount.FindOrAdd(PierOf(Index))++ + 0.5f) / PierSize[PierOf(Index)]);
	}
	Others.StableSort([&Turn](int32 A, int32 B) { return Turn[A] < Turn[B]; });
	Order.Append(Others);
	for (const int32 Index : Order)
	{
		const AStand* Stand = Traffic->FindStand(Gates[Index].Stand);
		UAircraftTypeData* ModelType = Gates[Index].ParkedModels.Num() > 0 ? Gates[Index].ParkedType.LoadSynchronous() : nullptr;
		const bool bFull = Parked >= MaxInitialAircraft;
		if (!Stand || Stand->GetOccupant() || (!ModelType && (bFull || IsSharedStandTaken(Index) || Random.FRand() > InitialOccupancy)))
		{
			continue;
		}
		if (ModelType)
		{
			// Evenly spread: model gate k comes to life when the share's count goes up there (0.5: the 1st, 3rd, 5th ...)
			const bool bComesToLife = FMath::CeilToInt((ModelGates + 1) * ParkedModelShare) > FMath::CeilToInt(ModelGates * ParkedModelShare);
			++ModelGates;
			if (!bComesToLife || bFull || IsSharedStandTaken(Index))
			{
				for (AActor* Model : Gates[Index].ParkedModels)
				{
					if (Model)
					{
						Model->SetActorHiddenInGame(true);
					}
				}
				EmptiedGates.Add(Index);
				continue;
			}
		}
		UAircraftTypeData* Type = ModelType;
		TArray<FString> Airlines = { Gates[Index].ParkedAirline };
		if (!ModelType && !PickType(Index, Type, Airlines))
		{
			continue;
		}
		FAircraftSpawnRequest Request;
		Request.Type = Type;
		Request.Callsign = Spawner->MakeCallsign(Airlines);
		Request.AircraftClass = TrafficMix->AircraftClass.LoadSynchronous();
		Request.StandTag = Gates[Index].Stand;
		Request.RouteTag = Gates[Index].DepartureRoute;
		Request.bRemoveAtRouteEnd = true;
		Request.RemoveDelaySeconds = LineUpSeconds;
		GateOf.Add(Request.Callsign, Index);
		ComingType.Add(Request.Callsign, Request.Type);
		if (ModelType)
		{
			ParkedModelStandIns.Add(Request.Callsign);
		}
		if (Spawner->RequestSpawn(Request).IsNone())
		{
			GateOf.Remove(Request.Callsign);
			ParkedModelStandIns.Remove(Request.Callsign);
			continue;
		}
		++GateUses[Index];
		const FName Callsign = Request.Callsign;
		const FVector2D Wait = ModelType ? ParkedModelDepartureSeconds : FVector2D(10.f, TurnaroundSeconds.Y);
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }),
			Random.FRandRange(Wait.X, FMath::Max(Wait.Y, Wait.X + 1.f)), false);
		++Parked;
		StandIns += ModelType ? 1 : 0;
	}

	// Departures already in the queue for the runway: the first takeoffs within minutes. One for every spawn point
	// (Spawn.EHAM.Rwy36L: the queue for 36L), for the runway that stands in for it in the combination in use
	int32 Departing = 0;
	TSet<int32> QueueGates;
	TSet<FString> QueueRunways;
	for (TActorIterator<AAircraftSpawnPoint> It(GetWorld()); It && bDeparturesAtStart; ++It)
	{
		const FString Point = It->SpawnPointTag.ToString();
		const int32 Rwy = Point.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Rwy == INDEX_NONE)
		{
			continue;
		}
		FString Runway = Point.Mid(Rwy + 4);
		const FString* Swap = GetRunwayCombination() ? GetRunwayCombination()->Departures.Find(Runway) : nullptr;
		Runway = Swap ? *Swap : Runway;
		if (QueueRunways.Contains(Runway))
		{
			continue;   // 27/24: the queue of 36L is 24's too, one is enough (they would stand on each other)
		}
		QueueRunways.Add(Runway);
		FAircraftSpawnRequest Request = It->MakeRequest();
		Request.TrafficMix = Request.TrafficMix ? Request.TrafficMix.Get() : TrafficMix.Get();
		if (UTrafficSubsystem::UsesDynamicRoutes())
		{
			// The way of a gate that departs from there, planned from the end of its pushback (another gate for every queue)
			Request.Route = nullptr;
			Request.EndStop = NAME_None;
			Request.EndDistanceM = -1.f;
			for (int32 Index = 0; Index < Gates.Num() && !Request.Route; ++Index)
			{
				const FGameplayTag Tag = DepartureRouteOf(Index);
				const AStand* Stand = Traffic->FindStand(Gates[Index].Stand);
				if (!QueueGates.Contains(Index) && Stand && Tag.ToString().EndsWith(TEXT(".Rwy") + Runway))
				{
					Request.Route = Traffic->PlanDepartureRoute(Stand->FindPushbackRoute(Gates[Index].PushbackOption), Tag, nullptr, Gates[Index].Stand.GetTagName());
					QueueGates.Add(Index);
				}
			}
		}
		else
		{
			// The same gate's route to this runway (G4.Rwy24 -> G4.Rwy36L)
			Request.Route = IsValid(It->Route) ? Traffic->FindRoute(ForRunway(It->Route->RouteTag, Runway)) : nullptr;
		}
		if (!Request.Route)
		{
			continue;   // no way there: no queue
		}
		// Just before the holding point of its runway (the last stop with clearance: the runway crossings come before it)
		float HoldCm = -1.f;
		for (const FTaxiStop& Stop : Request.Route->GetAllStops())
		{
			HoldCm = Stop.bRequiresClearance ? Stop.Distance : HoldCm;
		}
		Request.StartDistanceM = FMath::Max(HoldCm / ATCUnits::MetersToCm - StartDepartureBeforeHoldM, 0.f);
		Request.bRemoveAtRouteEnd = true;
		Request.RemoveDelaySeconds = LineUpSeconds;
		const bool bQueued = !Spawner->RequestSpawn(Request).IsNone();
		Departing += bQueued ? 1 : 0;
		if (!bQueued && Request.Route->bTemporary)
		{
			Request.Route->Destroy();
		}
	}

	ScheduleArrival();
	GetWorldTimerManager().SetTimer(ClearanceTimer, this, &ATrafficDirector::UpdateClearances, 0.5f, true);
	UE_LOG(LogATC, Display, TEXT("%s: traffic started, %d gates, %d aircraft parked (%d in place of the map's parked models, %d models taken away), %d departures queued, %.0f arrivals an hour, clearances %s"),
		*GetName(), Gates.Num(), Parked, StandIns, EmptiedGates.Num(), Departing, ArrivalsPerHour, bAutoClearances ? TEXT("automatic") : TEXT("by the trainee"));
}

void ATrafficDirector::WarmUpModels()
{
	if (!bRunning || !FleetModels.IsValid())
	{
		return;
	}
	TArray<UObject*> Loaded;
	FleetModels->GetLoadedAssets(Loaded);
	const FVector Underground = GetActorLocation() * FVector(1.0, 1.0, 0.0) - FVector(0.0, 0.0, 200000.0);
	for (UObject* Asset : Loaded)
	{
		UStaticMesh* Mesh = Cast<UStaticMesh>(Asset);
		if (!Mesh)
		{
			continue;
		}
		UStaticMeshComponent* Copy = NewObject<UStaticMeshComponent>(this);
		Copy->SetStaticMesh(Mesh);
		Copy->SetMobility(EComponentMobility::Movable);
		Copy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Copy->SetCastShadow(false);
		Copy->SetWorldLocation(Underground);
		Copy->RegisterComponent();
		WarmModels.Add(Copy);
	}
	// The tug of the aircraft class
	const UClass* AircraftClass = TrafficMix ? TrafficMix->AircraftClass.LoadSynchronous() : nullptr;
	const AATCAircraft* Defaults = AircraftClass ? AircraftClass->GetDefaultObject<AATCAircraft>() : nullptr;
	if (Defaults && Defaults->PushbackController && Defaults->PushbackController->TugClass && !WarmTug)
	{
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		WarmTug = GetWorld()->SpawnActor<AActor>(Defaults->PushbackController->TugClass, FTransform(Underground), Params);
	}
	UE_LOG(LogATC, Display, TEXT("%s: %d aircraft models and %s set up out of sight, so traffic appears without a hitch"), *GetName(), WarmModels.Num(),
		WarmTug ? TEXT("a tug") : TEXT("no tug"));
}

void ATrafficDirector::StopTraffic()
{
	if (!bRunning)
	{
		return;
	}
	bRunning = false;
	for (UStaticMeshComponent* Copy : WarmModels)
	{
		if (Copy)
		{
			Copy->DestroyComponent();
		}
	}
	WarmModels.Reset();
	if (WarmTug)
	{
		WarmTug->Destroy();
		WarmTug = nullptr;
	}
	if (UWorld* World = GetWorld())
	{
		World->GetTimerManager().ClearAllTimersForObject(this);
		if (UTrafficSubsystem* Traffic = World->GetSubsystem<UTrafficSubsystem>())
		{
			Traffic->OnAircraftEvent.RemoveDynamic(this, &ATrafficDirector::HandleAircraftEvent);

			// The parked models taken away at the start stand there again, where no aircraft stands or is going
			TArray<int32> Taken;
			GateOf.GenerateValueArray(Taken);
			for (const int32 Index : EmptiedGates)
			{
				const AStand* Stand = Gates.IsValidIndex(Index) ? Traffic->FindStand(Gates[Index].Stand) : nullptr;
				if (Stand && !Stand->GetOccupant() && !Taken.Contains(Index))
				{
					for (AActor* Model : Gates[Index].ParkedModels)
					{
						if (Model)
						{
							Model->SetActorHiddenInGame(false);
						}
					}
				}
			}
		}
		EmptiedGates.Reset();
		if (UAircraftSpawnSubsystem* Spawner = World->GetSubsystem<UAircraftSpawnSubsystem>())
		{
			Spawner->OnAircraftSpawned.RemoveDynamic(this, &ATrafficDirector::HandleSpawned);
		}
	}
	UE_LOG(LogATC, Display, TEXT("%s: traffic stopped (aircraft already moving finish their way)"), *GetName());
}

float ATrafficDirector::GetLargestSpanM(int32 Gate) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const AStand* Stand = Traffic ? Traffic->FindStand(Gates[Gate].Stand) : nullptr;
	float Largest = BIG_NUMBER;
	for (int32 Index = 0; Stand && Index < Gates.Num(); ++Index)
	{
		const AStand* Other = Index != Gate ? Traffic->FindStand(Gates[Index].Stand) : nullptr;
		if (Other)
		{
			const float Apart = FVector::Dist2D(Stand->GetActorLocation(), Other->GetActorLocation()) / 100.f;
			Largest = FMath::Min(Largest, 2.f * (Apart - (Gates[Index].bWideBody ? 32.5f : 18.f) - 3.f));
		}
	}
	return Largest;
}

bool ATrafficDirector::IsCargoGate(int32 Gate) const
{
	const FString Stand = Gates[Gate].Stand.ToString();
	return CargoStands.ContainsByPredicate([&Stand](const FString& Start) { return Stand.StartsWith(Start); });
}

float ATrafficDirector::LocalHour() const
{
	const UATCSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UATCSimClockSubsystem>() : nullptr;
	if (!bTimeOfDayTraffic || !Clock || !Clock->WasSet())
	{
		return 13.f;
	}
	const FDateTime Time = Clock->GetSimTimeUTC();
	return FMath::Fmod(Time.GetHour() + Time.GetMinute() / 60.f + 1.f, 24.f);
}

bool ATrafficDirector::IsPeakHour(float Later) const
{
	const int32 Forced = CVarPeakHour.GetValueOnGameThread();
	if (Forced >= 0)
	{
		return Forced > 0;
	}
	const float Hour = FMath::Fmod(LocalHour() + Later / 3600.f, 24.f);
	return PeakHours.ContainsByPredicate([Hour](const FVector2D& Hours) { return Hour >= Hours.X && Hour < Hours.Y; });
}

float ATrafficDirector::TimeOfDayRate() const
{
	const float Hour = LocalHour();
	return Hour < 6.f || Hour >= 23.f ? 0.35f : Hour < 7.f || Hour >= 22.f ? 0.7f : 1.f;
}

float ATrafficDirector::TimeOfDayShare(const FString& Airline, const UAircraftTypeData* Type) const
{
	const float Hour = LocalHour();
	const bool bCargo = Type && Type->IsFreighter();
	// Long-haul: an airline whose flights with this kind of aircraft leave Europe
	const bool bLongHaul = Type && Type->AerodromeCode >= EAerodromeCode::E && FATCFlightPlan::Destination(Airline + TEXT("100"), Type).IsIntercontinental();
	const bool bKLM = Airline == TEXT("KLM") || Airline == TEXT("KLC");
	if (Hour < 6.f || Hour >= 23.f)
	{
		return bCargo ? 2.f : bLongHaul ? 0.5f : 0.3f;
	}
	if (Hour < 10.f)
	{
		return bCargo ? 0.6f : bLongHaul ? (bKLM ? 1.f : 0.7f) : bKLM ? 1.7f : 1.3f;
	}
	if (Hour >= 17.f)
	{
		return bCargo ? 1.2f : bLongHaul ? 1.6f : 0.8f;
	}
	return 1.f;
}

FString ATrafficDirector::PiersOf(const FString& Airline, bool bWideBody)
{
	struct FPiers
	{
		const TCHAR* Airline;
		const TCHAR* Narrow;
		const TCHAR* Wide;
	};
	// Schiphol: A, B, C Schengen; D both; E, F, G outside Schengen and the wide-bodies; H the low-cost pier
	static const FPiers Table[] = {
		{ TEXT("KLM"), TEXT("BCD"), TEXT("EFGD") }, { TEXT("KLC"), TEXT("ABCD"), TEXT("") }, { TEXT("TRA"), TEXT("CDH"), TEXT("") }, { TEXT("TFL"), TEXT("CD"), TEXT("") },
		{ TEXT("EZY"), TEXT("H"), TEXT("") }, { TEXT("WZZ"), TEXT("H"), TEXT("") }, { TEXT("VLG"), TEXT("CBH"), TEXT("") }, { TEXT("IBS"), TEXT("CB"), TEXT("") },
		{ TEXT("DLH"), TEXT("BCA"), TEXT("DE") }, { TEXT("AUA"), TEXT("BCA"), TEXT("") }, { TEXT("OAW"), TEXT("BCA"), TEXT("") }, { TEXT("DLA"), TEXT("BCA"), TEXT("") },
		{ TEXT("SAS"), TEXT("BC"), TEXT("") }, { TEXT("LOT"), TEXT("BC"), TEXT("DE") }, { TEXT("FIE"), TEXT("DH"), TEXT("") }, { TEXT("THY"), TEXT("D"), TEXT("GE") }, { TEXT("PGT"), TEXT("DH"), TEXT("") },
		{ TEXT("NAX"), TEXT("D"), TEXT("D") }, { TEXT("FIN"), TEXT("C"), TEXT("DE") }, { TEXT("BAW"), TEXT("D"), TEXT("DG") },
		{ TEXT("DAL"), TEXT(""), TEXT("DEF") }, { TEXT("AAL"), TEXT(""), TEXT("GD") }, { TEXT("UAL"), TEXT(""), TEXT("GD") }, { TEXT("LAN"), TEXT(""), TEXT("EG") }, { TEXT("TSC"), TEXT(""), TEXT("GD") },
		{ TEXT("UAE"), TEXT(""), TEXT("GE") }, { TEXT("QTR"), TEXT(""), TEXT("GE") }, { TEXT("CES"), TEXT(""), TEXT("FE") }, { TEXT("CAL"), TEXT(""), TEXT("GE") }, { TEXT("CPA"), TEXT(""), TEXT("G") },
		{ TEXT("EVA"), TEXT(""), TEXT("GE") }, { TEXT("SIA"), TEXT(""), TEXT("GF") }, { TEXT("THA"), TEXT(""), TEXT("GE") }, { TEXT("HVN"), TEXT(""), TEXT("FE") }, { TEXT("KAL"), TEXT(""), TEXT("FE") }, { TEXT("ANZ"), TEXT(""), TEXT("GF") },
	};
	for (const FPiers& Row : Table)
	{
		if (Airline == Row.Airline)
		{
			return bWideBody ? Row.Wide : Row.Narrow;
		}
	}
	return FString();
}

float ATrafficDirector::WakeDepartureSeconds(EWakeCategory Lead, EWakeCategory Follow, float BaseSeconds)
{
	if (Lead == EWakeCategory::Super)
	{
		return Follow == EWakeCategory::Super ? 120.f : Follow == EWakeCategory::Heavy ? 120.f : 180.f;
	}
	if (Lead == EWakeCategory::Heavy)
	{
		return Follow >= EWakeCategory::Heavy ? FMath::Max(BaseSeconds, 100.f) : 120.f;
	}
	return BaseSeconds;
}

bool ATrafficDirector::PickType(int32 Gate, UAircraftTypeData*& OutType, TArray<FString>& OutAirlines)
{
	const bool bWideBody = Gates[Gate].bWideBody;
	const bool bCargo = IsCargoGate(Gate);
	const float LargestSpanM = bWideBody ? GetLargestSpanM(Gate) : BIG_NUMBER;
	// Weighted pick among the entries that fit the gate and leave room beside the neighbours parked now
	// An airline comes mostly to its own piers (Stand.EHAM.D7 -> D), and the flights follow the time of the day
	const FString StandName = Gates[Gate].Stand.ToString();
	const FString Pier = StandName.Mid(StandName.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 1, 1);
	float Total = 0.f;
	TArray<const FTrafficMixEntry*> Fitting;
	TArray<float> Weights;
	int32 LeftOut = 0;
	FString FirstWhy;
	for (const FTrafficMixEntry& Entry : TrafficMix->Entries)
	{
		const UAircraftTypeData* Type = Entry.Type.LoadSynchronous();
		if (Type && (Type->AerodromeCode >= EAerodromeCode::E) == bWideBody && Type->IsFreighter() == bCargo && (!bWideBody || Type->AerodromeCode < EAerodromeCode::F || Type->WingspanM <= LargestSpanM))
		{
			FString Why;
			if (!WingRoomFor(Gate, Type, &Why))
			{
				++NeighbourTypesLeftOut;
				FirstWhy = FirstWhy.IsEmpty() ? Type->GetName().Replace(TEXT("DA_AircraftType_"), TEXT("")) + TEXT(": ") + Why : FirstWhy;
				++LeftOut;
				continue;
			}
			const FString Airline = Entry.Airlines.Num() > 0 ? Entry.Airlines[0] : FString();
			const FString Piers = PiersOf(Airline, bWideBody);
			const float Weight = FMath::Max(Entry.Weight, 0.f) * TimeOfDayShare(Airline, Type) * (bCargo || Piers.Contains(Pier) ? 1.f : 1.f / FMath::Max(OwnPierPreference, 1.f));
			Fitting.Add(&Entry);
			Weights.Add(Weight);
			Total += Weight;
		}
	}
	if (LeftOut > 0)
	{
		UE_LOG(LogATC, Display, TEXT("%s: %d of the types left out on %s, too little room beside the neighbours now (%s)%s"), *GetName(), LeftOut,
			*Gates[Gate].Stand.ToString(), *FirstWhy, Fitting.Num() == 0 ? TEXT("; no type fits there now") : TEXT(""));
	}
	if (Fitting.Num() == 0)
	{
		return false;
	}
	float Roll = Random.FRandRange(0.f, Total);
	const FTrafficMixEntry* Chosen = Fitting.Last();
	for (int32 Index = 0; Index < Fitting.Num(); ++Index)
	{
		Roll -= Weights[Index];
		if (Roll <= 0.f)
		{
			Chosen = Fitting[Index];
			break;
		}
	}
	OutType = Chosen->Type.LoadSynchronous();
	OutAirlines = Chosen->Airlines;
	return OutType != nullptr;
}

int32 ATrafficDirector::PickFreeGate(bool bNeedArrivalRoute, const TSet<int32>& Skip)
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	TArray<int32> Free;
	TMap<FString, FIntPoint> Piers;   // pier -> its gates, the ones with an aircraft
	for (int32 Index = 0; Index < Gates.Num(); ++Index)
	{
		const AStand* Stand = Traffic ? Traffic->FindStand(Gates[Index].Stand) : nullptr;
		bool bOccupied = Stand && Stand->GetOccupant();
		for (const TPair<FName, int32>& Pair : GateOf)
		{
			bOccupied |= Pair.Value == Index;
		}
		FIntPoint& Pier = Piers.FindOrAdd(PierOf(Index));
		++Pier.X;
		Pier.Y += bOccupied ? 1 : 0;
		const bool bTaken = !Stand || bOccupied || (bNeedArrivalRoute && !Gates[Index].ArrivalRoute.IsValid()) || Skip.Contains(Index)
			|| IsSharedStandTaken(Index);
		if (!bTaken)
		{
			Free.Add(Index);
		}
	}
	// At night mostly cargo
	if (TimeOfDayRate() < 0.5f && Random.FRand() < 0.6f)
	{
		const TArray<int32> Cargo = Free.FilterByPredicate([this](int32 Index) { return IsCargoGate(Index); });
		Free = Cargo.Num() > 0 ? Cargo : Free;
	}
	// Balanced over the airport (user 08-12-2026): the least used free gates first, of those the ones on the quietest pier
	// (the smallest share of its gates with an aircraft), then by chance
	auto Score = [this, &Piers](int32 Index)
	{
		const FIntPoint& Pier = Piers.FindChecked(PierOf(Index));
		return (GateUses.IsValidIndex(Index) ? GateUses[Index] : 0) + float(Pier.Y) / FMath::Max(Pier.X, 1);
	};
	float Best = BIG_NUMBER;
	for (const int32 Index : Free)
	{
		Best = FMath::Min(Best, Score(Index));
	}
	Free = Free.FilterByPredicate([&Score, Best](int32 Index) { return Score(Index) < Best + 0.001f; });
	return Free.Num() > 0 ? Free[Random.RandHelper(Free.Num())] : INDEX_NONE;
}

FString ATrafficDirector::PierOf(int32 Gate) const
{
	const FString Tag = Gates[Gate].Stand.ToString();
	const FString Name = Tag.Mid(Tag.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 1);
	int32 Letters = 0;
	while (Letters < Name.Len() && FChar::IsAlpha(Name[Letters]))
	{
		++Letters;
	}
	return Name.Left(Letters);
}

void ATrafficDirector::AlignStandsToLeadIns()
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (CVarAlignStands.GetValueOnGameThread() == 0 || !Traffic || !Graph)
	{
		return;
	}
	TArray<FString> Turned;
	for (const FTrafficGate& Gate : Gates)
	{
		AStand* Stand = Traffic->FindStand(Gate.Stand);
		const int32 Node = Stand && Stand->ParkingPoint ? Graph->FindStand(Gate.Stand.GetTagName()) : INDEX_NONE;
		if (Node == INDEX_NONE)
		{
			continue;
		}
		const FTransform Park = Stand->GetParkingTransform();
		const FVector2D Forward = FVector2D(Park.GetRotation().GetForwardVector()).GetSafeNormal();
		// The way of its lead-in line onto its node, from a point at least 5 m before it (as ATC.AddAllStands), the way nearest
		// to the stand's own
		FVector2D LineWay = FVector2D::ZeroVector;
		for (const int32 EdgeIndex : Graph->Nodes[Node].Edges)
		{
			const FTaxiGraphEdge& Edge = Graph->Edges[EdgeIndex];
			if (Edge.Kind != ETaxiEdgeKind::LeadIn || Edge.Points.Num() < 2 || Edge.LengthCm < 500.f)
			{
				continue;
			}
			TArray<FVector> Points = Edge.Points;
			if (Edge.A == Node)
			{
				Algo::Reverse(Points);
			}
			int32 From = Points.Num() - 2;
			while (From > 0 && FVector::Dist2D(Points[From], Points.Last()) < 500.0)
			{
				--From;
			}
			const FVector2D Into = FVector2D(Points.Last() - Points[From]).GetSafeNormal();
			for (const FVector2D& Way : { Into, -Into })
			{
				if (LineWay.IsZero() || FVector2D::DotProduct(Way, Forward) > FVector2D::DotProduct(LineWay, Forward))
				{
					LineWay = Way;
				}
			}
		}
		const float OffDeg = LineWay.IsZero() ? 0.f : FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(float(FVector2D::DotProduct(LineWay, Forward)), -1.f, 1.f)));
		if (OffDeg < 5.f || OffDeg > 30.f)
		{
			continue;
		}
		// The main gear on the line, as far along it as before
		const FVector NodeAt = Graph->Nodes[Node].Location;
		const double Along = FVector2D::DotProduct(FVector2D(Park.GetLocation() - NodeAt), Forward);
		const FVector2D OnLine = FVector2D(NodeAt) + LineWay * Along;
		const FRotator Was = Park.Rotator();
		Stand->ParkingPoint->SetMobility(EComponentMobility::Movable);
		Stand->ParkingPoint->SetWorldLocationAndRotation(FVector(OnLine, Park.GetLocation().Z),
			FRotator(Was.Pitch, FMath::RadiansToDegrees(FMath::Atan2(LineWay.Y, LineWay.X)), Was.Roll));
		Turned.Add(FString::Printf(TEXT("%s %.0f deg, %.1f m (at %.0f %.0f m)"), *Gate.Stand.ToString().RightChop(11), OffDeg,
			FVector::Dist2D(Park.GetLocation(), FVector(OnLine, 0.0)) / 100.0, OnLine.X / 100.0, OnLine.Y / 100.0));
	}
	if (Turned.Num() > 0)
	{
		UE_LOG(LogATC, Display, TEXT("%s: %d gates turned onto their painted lead-in line (atc.AlignStands): %s"), *GetName(), Turned.Num(), *FString::Join(Turned, TEXT(", ")));
	}
}

bool ATrafficDirector::WingRoomFor(int32 Gate, const UAircraftTypeData* Type, FString* OutWhy)
{
	const UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (!Traffic || !Type || !Gates.IsValidIndex(Gate))
	{
		return true;
	}
	if (NearGates.Num() != Gates.Num())
	{
		NearGates.Reset();
		NearGates.SetNum(Gates.Num());
		TArray<FVector> Spots;
		for (const FTrafficGate& Each : Gates)
		{
			const AStand* Stand = Traffic->FindStand(Each.Stand);
			Spots.Add(Stand ? Stand->GetParkingTransform().GetLocation() : FVector(BIG_NUMBER));
		}
		for (int32 A = 0; A < Gates.Num(); ++A)
		{
			for (int32 B = A + 1; B < Gates.Num(); ++B)
			{
				if (FVector::Dist2D(Spots[A], Spots[B]) < 12000.0)
				{
					NearGates[A].Add(B);
					NearGates[B].Add(A);
				}
			}
		}
	}
	// Where a type stands on a stand: its parking place moved onto its stop mark (as when it parks)
	auto Parked = [this](const AStand* Stand, const UAircraftTypeData* Of)
	{
		const FTransform Park = Stand->GetParkingTransform();
		const FVector Forward = Park.GetRotation().GetForwardVector().GetSafeNormal2D();
		return FTransform(Forward.Rotation(), Park.GetLocation() + Forward * UTaxiControllerComponent::ParkingExtraCm(GetWorld(), Park.GetLocation(), Forward, Of));
	};
	const AStand* Stand = Traffic->FindStand(Gates[Gate].Stand);
	if (!Stand)
	{
		return true;
	}
	TArray<FAircraftBodyPart, TInlineAllocator<8>> Mine;
	UGroundObstacleSubsystem::BodyParts(Type, Parked(Stand, Type), Mine);
	for (const int32 Other : NearGates[Gate])
	{
		// Who is there or on the way there (its spawn perhaps still in the queue)
		const AStand* OtherStand = Traffic->FindStand(Gates[Other].Stand);
		if (!OtherStand)
		{
			continue;
		}
		const AATCAircraft* There = Cast<AATCAircraft>(OtherStand->GetOccupant());
		const UAircraftTypeData* TheirType = There ? There->AircraftType.Get() : nullptr;
		FName Who = There ? There->Identity->Callsign : NAME_None;
		for (const TPair<FName, int32>& Pair : GateOf)
		{
			if (!TheirType && Pair.Value == Other)
			{
				const AATCAircraft* Coming = Cast<AATCAircraft>(Traffic->FindAircraft(Pair.Key));
				TheirType = Coming ? Coming->AircraftType.Get() : ComingType.FindRef(Pair.Key).Get();
				Who = Pair.Key;
			}
		}
		if (!TheirType)
		{
			continue;
		}
		TArray<FAircraftBodyPart, TInlineAllocator<8>> Theirs;
		UGroundObstacleSubsystem::BodyParts(TheirType, Parked(OtherStand, TheirType), Theirs);
		for (const FAircraftBodyPart& One : Mine)
		{
			for (const FAircraftBodyPart& Two : Theirs)
			{
				FVector P1, P2;
				FMath::SegmentDistToSegmentSafe(FVector(One.From.X, One.From.Y, 0.0), FVector(One.To.X, One.To.Y, 0.0), FVector(Two.From.X, Two.From.Y, 0.0),
					FVector(Two.To.X, Two.To.Y, 0.0), P1, P2);
				if (FVector::Dist(P1, P2) < One.RadiusCm + Two.RadiusCm)
				{
					if (OutWhy)
					{
						*OutWhy = FString::Printf(TEXT("its %s would touch the %s of %s (%s) on %s"), One.Name, Two.Name, *Who.ToString(),
							*TheirType->GetName(), *Gates[Other].Stand.ToString());
					}
					return false;
				}
			}
		}
	}
	return true;
}

bool ATrafficDirector::IsSharedStandTaken(int32 Gate)
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic || !Gates.IsValidIndex(Gate))
	{
		return false;
	}
	if (SharedStands.Num() != Gates.Num())
	{
		SharedStands.Reset();
		SharedStands.SetNum(Gates.Num());
		TArray<FVector> Spots;
		for (const FTrafficGate& Each : Gates)
		{
			const AStand* Stand = Traffic->FindStand(Each.Stand);
			Spots.Add(Stand ? Stand->GetParkingTransform().GetLocation() : FVector(BIG_NUMBER));
		}
		for (int32 A = 0; A < Gates.Num(); ++A)
		{
			for (int32 B = A + 1; B < Gates.Num(); ++B)
			{
				if (FVector::Dist2D(Spots[A], Spots[B]) < 3000.0)
				{
					SharedStands[A].Add(B);
					SharedStands[B].Add(A);
				}
			}
		}
	}
	for (const int32 Other : SharedStands[Gate])
	{
		const AStand* Stand = Traffic->FindStand(Gates[Other].Stand);
		bool bTaken = Stand && Stand->GetOccupant();
		for (const TPair<FName, int32>& Pair : GateOf)
		{
			bTaken |= Pair.Value == Other;
		}
		if (bTaken)
		{
			return true;
		}
	}
	return false;
}

void ATrafficDirector::AddPoses(const ATaxiRoute* Route, float FromCm, float ToCm, const UAircraftTypeData* Type, bool bTailFirst, TArray<FTransform>& OutPoses)
{
	if (!Route)
	{
		return;
	}
	const float Length = Route->GetLength();
	const float Wheelbase = Type ? Type->GetWheelbaseCm() : 1560.f;
	// Past the ends the line goes on straight, so the nose gear has a place at the start and the end
	auto PointAt = [Route, Length](float Distance)
	{
		const float OnLine = FMath::Clamp(Distance, 0.f, Length);
		return Route->GetLocationAt(OnLine) + Route->GetDirectionAt(OnLine) * (Distance - OnLine);
	};
	const float From = FromCm < 0.f ? FMath::Max(Length + FromCm, 0.f) : FromCm;
	const float To = ToCm < 0.f ? Length + ToCm : FMath::Min(ToCm, Length);
	// Nose first with the nose gear on the line (atc.NoseGearTracking): the main gear trails and cuts inside the bends, as
	// the movement has it (Phase 2 B9), so the swept area checked is the one the aircraft will really cover
	if (!bTailFirst && UAircraftMovementComponent::TracksNoseGear() && Route->Spline)
	{
		UAircraftMovementComponent::TrackPoses(Route->Spline, From, To, 200.f, Wheelbase, OutPoses);
		for (const ATaxiRoute* Lane : Route->Alternatives)
		{
			AddPoses(Lane, FromCm, ToCm, Type, bTailFirst, OutPoses);
		}
		return;
	}
	// Where the nose gear would be off the line (the tangent at an end point is zero) the heading stays as it was
	FVector Heading = FVector::ZeroVector;
	for (float Distance = From; Distance <= To + 1.f; Distance = Distance < To ? FMath::Min(Distance + 200.f, To) : To + 200.f)
	{
		const FVector Gear = PointAt(Distance);
		const FVector ToNose = UAircraftMovementComponent::HeadingOn(Route->Spline, Distance, Wheelbase, !bTailFirst, !bTailFirst);
		Heading = ToNose.Size2D() > 0.1f ? ToNose : Heading;
		if (!Heading.IsNearlyZero())
		{
			OutPoses.Add(FTransform(Heading.Rotation(), Gear));
		}
	}
	for (const ATaxiRoute* Lane : Route->Alternatives)
	{
		AddPoses(Lane, FromCm, ToCm, Type, bTailFirst, OutPoses);
	}
}

const AATCAircraft* ATrafficDirector::FindInTheWay(const AActor* Self, const UAircraftTypeData* Type, const TArray<FTransform>& Poses) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();
	for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		// Only what stands on a stand: aircraft on the taxi network hold reservations, which keep them apart already
		const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
		if (!Other || Other == Self || Other->IsTakingOff() || Other->IsLanding() || (Network && Network->HasClaim(Other)))
		{
			continue;
		}
		// 2 m to spare: the aircraft turns a little later than the line does, and stops a little short of the end
		for (const FTransform& Pose : Poses)
		{
			if (UTaxiNetworkSubsystem::Overlap(Type, Pose, Other, 200.f))
			{
				return Other;
			}
		}
	}
	return nullptr;
}

FName ATrafficDirector::FindOncoming(const AActor* Self, const TArray<FTransform>& Way) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (const TPair<FName, TArray<FTransform>>& Pair : TaxiWays)
	{
		const AActor* Other = Traffic ? Traffic->FindAircraft(Pair.Key) : nullptr;
		const TArray<FTransform>& Its = Pair.Value;
		if (Other == Self || Its.Num() == 0)
		{
			continue;
		}
		// Only the part still ahead of it: from the pose nearest to where it is now (at the end: gone from the platform). An
		// arrival that waits to appear on final has all of it ahead
		int32 Ahead = 0;
		for (int32 Index = 1; Other && Index < Its.Num(); ++Index)
		{
			if (FVector::DistSquared2D(Its[Index].GetLocation(), Other->GetActorLocation()) < FVector::DistSquared2D(Its[Ahead].GetLocation(), Other->GetActorLocation()))
			{
				Ahead = Index;
			}
		}
		// Within 30 m of each other and facing the other way (every 10 m)
		for (int32 Mine = 0; Mine < Way.Num(); Mine += 5)
		{
			for (int32 Index = Ahead; Index < Its.Num() - 1; Index += 5)
			{
				if (FVector::DistSquared2D(Way[Mine].GetLocation(), Its[Index].GetLocation()) < FMath::Square(3000.f)
					&& (Way[Mine].GetRotation().GetForwardVector() | Its[Index].GetRotation().GetForwardVector()) < -0.5f)
				{
					return Pair.Key;
				}
			}
		}
	}
	return NAME_None;
}

void ATrafficDirector::ScheduleArrival()
{
	if (!bRunning || ArrivalsPerHour <= 0.f)
	{
		return;
	}
	// Spacing varies like real approaches: +-30 % around the mean
	const float Mean = 3600.f / (ArrivalsPerHour * TimeOfDayRate() * (!SecondArrivalRunway.IsEmpty() ? PeakArrivalFactor : 1.f));
	GetWorldTimerManager().SetTimer(ArrivalTimer, this, &ATrafficDirector::SpawnArrival, Random.FRandRange(Mean * 0.7f, Mean * 1.3f), false);
}

void ATrafficDirector::SpawnArrival()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_SpawnArrival);
	UpdateRunwayCombination();
	ScheduleArrival();
	// Two landing runways (peak hour): in turn
	SpawnRunway = !SecondArrivalRunway.IsEmpty() && bNextOnSecond ? SecondArrivalRunway : FString();
	bNextOnSecond = !SecondArrivalRunway.IsEmpty() && !bNextOnSecond;
	ON_SCOPE_EXIT { SpawnRunway.Reset(); };
	// No landings on a closed runway (operator): this one is skipped
	if (IsRunwayClosed(SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway))
	{
		UE_LOG(LogATC, Display, TEXT("%s: arrival skipped, runway %s is closed"), *GetName(), SpawnRunway.IsEmpty() ? *ArrivalRunway : *SpawnRunway);
		return;
	}
	// Phase 3 (wind safety): no new landing on a runway outside the hard wind limits that the combination in use does not use
	// (the old landing runway while departures the other way on the new one leave). To the other landing runway, else skipped
	{
		const FString Mine = SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway;
		if (WindBlockedEnds.Contains(Mine))
		{
			const FString Other = SecondArrivalRunway.IsEmpty() ? FString() : Mine == SecondArrivalRunway ? ArrivalRunway : SecondArrivalRunway;
			if (!Other.IsEmpty() && !IsRunwayClosed(Other) && !WindBlockedEnds.Contains(Other))
			{
				SpawnRunway = Other == ArrivalRunway ? FString() : Other;
				UE_LOG(LogATC, Display, TEXT("%s: arrival to runway %s instead of %s: %s is outside the wind limits"), *GetName(), *Other, *Mine, *Mine);
			}
			else
			{
				UE_LOG(LogATC, Display, TEXT("%s: arrival skipped: runway %s is outside the wind limits (the new landing runway waits for departures the other way)"), *GetName(), *Mine);
				return;
			}
		}
	}
	// Phase 3 (transition safety): no new landing on a runway while one still lands on it the other way (after a change of
	// combination the landings already on final for the old way finish first; 22-12-2026, Mixed -> Demo 18R+36C: landings
	// for 18C and 36C came head-on and two went around). To the other landing runway if that one is free of it, else skipped
	{
		const FString Mine = SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway;
		const FName Against = LandsAgainst(Mine);
		if (!Against.IsNone())
		{
			const FString Other = SecondArrivalRunway.IsEmpty() ? FString() : Mine == SecondArrivalRunway ? ArrivalRunway : SecondArrivalRunway;
			if (!Other.IsEmpty() && !IsRunwayClosed(Other) && LandsAgainst(Other).IsNone())
			{
				SpawnRunway = Other == ArrivalRunway ? FString() : Other;
				UE_LOG(LogATC, Display, TEXT("%s: arrival to runway %s instead of %s: %s still lands on %s"), *GetName(), *Other, *Mine, *Against.ToString(), *OtherWay(Mine));
			}
			else
			{
				UE_LOG(LogATC, Display, TEXT("%s: arrival skipped: %s still lands on %s, the other way of %s"), *GetName(), *Against.ToString(), *OtherWay(Mine), *Mine);
				return;
			}
		}
	}
	// A crossing has waited long for a gap between the landings on this runway (Phase 2 B5): this arrival to the other landing
	// runway, else 45 s later. Landings already on final are not touched
	if (PredictiveCrossings())
	{
		for (auto It = CrossingGapRequest.CreateIterator(); It; ++It)
		{
			if (Now() - It.Value() > 300.f)
			{
				It.RemoveCurrent();   // the crossing is gone (or across) without a clearance from here
			}
		}
		auto Requested = [this](const FString& Runway) { return CrossingGapRequest.Contains(Runway) || CrossingGapRequest.Contains(OtherWay(Runway)); };
		const FString Mine = SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway;
		if (!Mine.IsEmpty() && Requested(Mine))
		{
			const FString Other = SecondArrivalRunway.IsEmpty() ? FString() : Mine == SecondArrivalRunway ? ArrivalRunway : SecondArrivalRunway;
			if (!Other.IsEmpty() && !IsRunwayClosed(Other) && !Requested(Other))
			{
				SpawnRunway = Other == ArrivalRunway ? FString() : Other;
				++CrossingStats.ArrivalsMoved;
				UE_LOG(LogATC, Display, TEXT("%s: arrival to runway %s instead of %s: a crossing waits for a gap there"), *GetName(), *Other, *Mine);
			}
			else
			{
				++CrossingStats.ArrivalsDelayed;
				UE_LOG(LogATC, Display, TEXT("%s: arrival for runway %s 45 s later: a crossing waits for a gap there"), *GetName(), *Mine);
				const FString Keep = SpawnRunway;
				FTimerHandle Handle;
				GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Keep]()
				{
					if (!bRunning)
					{
						return;
					}
					SpawnRunway = Keep;
					ON_SCOPE_EXIT { SpawnRunway.Reset(); };
					if (!IsRunwayClosed(SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway))
					{
						SpawnOneArrival(INDEX_NONE, nullptr, FString(), NAME_None, nullptr, nullptr);
					}
				}), 45.f, false);
				return;
			}
		}
	}
	SpawnOneArrival(INDEX_NONE, nullptr, FString(), NAME_None, nullptr, nullptr);
}

bool ATrafficDirector::SpawnOneArrival(int32 ForcedGate, UAircraftTypeData* ForcedType, const FString& ForcedAirline, FName ForcedCallsign, FName* OutCallsign, FString* OutWhy)
{
	UAircraftSpawnSubsystem* Spawner = GetWorld()->GetSubsystem<UAircraftSpawnSubsystem>();
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	UAircraftTypeData* Type = nullptr;
	TArray<FString> Airlines;
	// A free gate whose last 600 m (or the whole apron part) does not run through an aircraft standing there. Landings over
	// planned routes (atc.FixedArrivalRoutes 0): its routes planned now, over its own exit and the others
	const bool bPlanned = UTrafficSubsystem::UsesPlannedArrivals();
	TArray<ATaxiRoute*> Planned;
	auto DropPlanned = [&Planned]()
	{
		for (ATaxiRoute* Each : Planned)
		{
			if (IsValid(Each))
			{
				Each->Destroy();
			}
		}
		Planned.Reset();
	};
	int32 Gate = INDEX_NONE;
	TArray<FTransform> ArrivalWay;
	TSet<int32> Blocked;
	for (int32 Try = 0; Spawner && Traffic && Try < (ForcedGate != INDEX_NONE ? 1 : 8) && Gate == INDEX_NONE; ++Try)
	{
		const int32 Candidate = ForcedGate != INDEX_NONE ? ForcedGate : PickFreeGate(true, Blocked);
		if (Candidate == INDEX_NONE)
		{
			break;
		}
		// No type of the traffic fits there now (the neighbours leave too little room): another gate
		if (!PickType(Candidate, Type, Airlines))
		{
			Blocked.Add(Candidate);
			continue;
		}
		// The operator's type and airline (SpawnArrivalNow)
		Type = ForcedType ? ForcedType : Type;
		if (!ForcedAirline.IsEmpty())
		{
			Airlines = { ForcedAirline };
		}
		const FGameplayTag Tag = ArrivalRouteOf(Gates[Candidate].ArrivalRoute);
		const ATaxiRoute* Route = nullptr;
		if (bPlanned)
		{
			// The 787 leaves the runway at the small ones' exit, an A350 now and then, the other wide-bodies roll on
			DropPlanned();
			const bool bEarly = Type && Type->EarlyRunwayExitShare > 0.f && Random.FRand() < Type->EarlyRunwayExitShare;
			const FString Name = Tag.ToString();
			const int32 Arr = Name.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			const FString End = Arr == INDEX_NONE ? FString() : Name.Mid(Arr + 4);
			FString What = TEXT("no runway in its route name");
			Planned = End.IsEmpty() ? TArray<ATaxiRoute*>() : Traffic->PlanLandingRoutes(Tag, Type, Gates[Candidate].Stand, FName(*End), TouchdownFromEndM.FindRef(End), bEarly, &What);
			UE_LOG(LogATC, Display, TEXT("%s: landing to %s planned over the taxi network: %s"), *GetName(), *Gates[Candidate].Stand.ToString(), *What);
			Route = Planned.Num() > 0 ? Planned[0] : nullptr;
		}
		else
		{
			Route = Traffic->FindRoute(Tag);
		}
		const AStand* Stand = Traffic->FindStand(Gates[Candidate].Stand);
		if (!Route)
		{
			Blocked.Add(Candidate);   // no way from the landing runway in use to this gate
			continue;
		}
		TArray<FTransform> Poses;
		AddPoses(Route, -60000.f, BIG_NUMBER, Type, false, Poses);
		if (Route && Route->SpeedZones.Num() > 0)
		{
			AddPoses(Route, Route->SpeedZones[0].StartDistance, BIG_NUMBER, Type, false, Poses);
		}
		Poses.Add(Stand ? Stand->GetParkingTransform() : FTransform::Identity);
		const AATCAircraft* InTheWay = FindInTheWay(nullptr, Type, Poses);
		// Nor head on with a departure or another arrival on the platform (06 lands, a departure from S63 for 36L meets the
		// arrival for S84 on the cargo platform; live run 08-12-2026): its platform part (at least the last 600 m), in order
		TArray<FTransform> Way;
		AddPoses(Route, Route->SpeedZones.Num() > 0 ? FMath::Min(Route->SpeedZones[0].StartDistance, FMath::Max(Route->GetLength() - 60000.f, 0.f)) : -60000.f,
			BIG_NUMBER, Type, false, Way);
		const FName Oncoming = InTheWay ? NAME_None : FindOncoming(nullptr, Way);
		Gate = Stand && !InTheWay && Oncoming.IsNone() ? Candidate : INDEX_NONE;
		UE_LOG(LogATC, Display, TEXT("%s: arrival to %s %s (%d places checked)"), *GetName(), *Gates[Candidate].Stand.ToString(),
			InTheWay ? *FString::Printf(TEXT("blocked by %s"), *InTheWay->Identity->Callsign.ToString())
			: !Oncoming.IsNone() ? *FString::Printf(TEXT("blocked, %s comes the other way over the platform"), *Oncoming.ToString()) : TEXT("free"), Poses.Num());
		ArrivalWay = MoveTemp(Way);
		Blocked.Add(Candidate);
		// Someone comes the other way over that platform: its other gates would meet it too (the balance takes the quietest
		// pier first, 3 tries on pier A were all blocked by the same departure; live run 08-12-2026)
		for (int32 Index = 0; !Oncoming.IsNone() && Index < Gates.Num(); ++Index)
		{
			if (PierOf(Index) == PierOf(Candidate))
			{
				Blocked.Add(Index);
			}
		}
	}
	if (Gate == INDEX_NONE)
	{
		DropPlanned();
		UE_LOG(LogATC, Display, TEXT("%s: arrival skipped, no free gate"), *GetName());
		if (OutWhy)
		{
			*OutWhy = ForcedGate != INDEX_NONE ? FString::Printf(TEXT("no way to %s from runway %s, or something stands in its way (see the log)"),
				*Gates[ForcedGate].Stand.ToString(), SpawnRunway.IsEmpty() ? *ArrivalRunway : *SpawnRunway) : TEXT("no free gate");
		}
		return false;
	}
	FAircraftSpawnRequest Request;
	Request.Type = Type;
	Request.Callsign = !ForcedCallsign.IsNone() && !Spawner->IsCallsignInUse(ForcedCallsign) ? ForcedCallsign : Spawner->MakeCallsign(Airlines);
	Request.AircraftClass = TrafficMix->AircraftClass.LoadSynchronous();
	Request.RouteTag = ArrivalRouteOf(Gates[Gate].ArrivalRoute);
	if (bPlanned)
	{
		// Its own exit's route, and those over the other exits for when that one is taken
		Request.Route = Planned[0];
		for (int32 Index = 1; Index < Planned.Num(); ++Index)
		{
			Request.OtherExitRoutes.Add(Planned[Index]);
		}
	}
	// The 787 leaves the runway at the small ones' early exit, an A350 now and then, the other wide-bodies roll on
	const FGameplayTag EarlyExit = bPlanned ? FGameplayTag() : ArrivalRouteOf(Gates[Gate].EarlyExitArrivalRoute);
	if (Type && Type->EarlyRunwayExitShare > 0.f && Random.FRand() < Type->EarlyRunwayExitShare && EarlyExit.IsValid() && Traffic->FindRoute(EarlyExit))
	{
		Request.RouteTag = EarlyExit;
	}
	// Now and then a small one flies the final and sidesteps late to the other runway (Schiphol: 27 -> Oostbaan 22),
	// when nobody stands in the way of that arrival either
	if (!bPlanned && bVisibleLandings && Gates[Gate].SidestepArrivalRoute.IsValid() && Type && Type->AerodromeCode <= EAerodromeCode::C && Random.FRand() < SidestepShare)
	{
		TArray<FTransform> Poses;
		AddPoses(Traffic->FindRoute(Gates[Gate].SidestepArrivalRoute), -60000.f, BIG_NUMBER, Type, false, Poses);
		if (Traffic->FindRoute(Gates[Gate].SidestepArrivalRoute) && !FindInTheWay(nullptr, Type, Poses))
		{
			Request.ApproachRouteTag = Gates[Gate].ArrivalRoute;
			Request.RouteTag = Gates[Gate].SidestepArrivalRoute;
		}
	}
	Request.StartDistanceM = 0.f;
	Request.InitialSpeedKt = ArrivalSpeedKt;
	Request.bLand = bVisibleLandings;
	// The other exits of its runway to the same gate: when the one it is planned on is taken it rolls on or takes an earlier one
	if (!bPlanned && !Request.ApproachRouteTag.IsValid())
	{
		for (const FGameplayTag& Other : { ArrivalRouteOf(Gates[Gate].ArrivalRoute), EarlyExit, ArrivalRouteOf(Gates[Gate].LateExitArrivalRoute), ArrivalRouteOf(Gates[Gate].EndExitArrivalRoute) })
		{
			if (Other.IsValid() && Other != Request.RouteTag && Traffic->FindRoute(Other))
			{
				Request.OtherExitRouteTags.Add(Other);
			}
		}
	}
	Request.bRemoveAtRouteEnd = false;
	GateOf.Add(Request.Callsign, Gate);
	ComingType.Add(Request.Callsign, Request.Type);
	Request.bPriority = bSpawnPriority;
	if (Spawner->RequestSpawn(Request).IsNone())
	{
		GateOf.Remove(Request.Callsign);
		DropPlanned();
		if (OutWhy)
		{
			*OutWhy = TEXT("the spawn manager refused it (see the log)");
		}
		return false;
	}
	if (OutCallsign)
	{
		*OutCallsign = Request.Callsign;
	}
	TaxiWays.Add(Request.Callsign, MoveTemp(ArrivalWay));
	if (GateUses.IsValidIndex(Gate))
	{
		++GateUses[Gate];
	}
	// The landing runway (Route.EHAM.G7.Arr36C -> 36C) stays closed for crossings until the rollout is done
	const FString RouteName = Request.RouteTag.ToString();
	const int32 Arr = RouteName.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	if (bVisibleLandings && Arr != INDEX_NONE)
	{
		const FString Runway = RouteName.Mid(Arr + 4);
		LandingClosedUntil.Add(Runway, FMath::Max(LandingClosedUntil.FindRef(Runway), Now() + LandingRunwaySeconds));
	}
	if (Traffic)
	{
		Traffic->BroadcastAircraftEvent(nullptr, TAG_ATC_Event_Traffic_GateAssigned, FString::Printf(TEXT("%s %s"), *Request.Callsign.ToString(),
			*Gates[Gate].Stand.ToString()));
	}
	return true;
}

void ATrafficDirector::HandleSpawned(AATCAircraft* Aircraft, FName Callsign)
{
	const int32* Gate = GateOf.Find(Callsign);
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	AStand* Stand = Gate && Traffic ? Traffic->FindStand(Gates[*Gate].Stand) : nullptr;
	if (!Aircraft || !Stand)
	{
		return;
	}
	// The stand is this aircraft's from now on, also while it is still on its way: nobody else is sent there
	Aircraft->Identity->Stand = Stand;
	Aircraft->Identity->AssignedTaxiRoute = Gates[*Gate].DepartureRoute;
	Aircraft->Identity->RemoveDelaySeconds = LineUpSeconds;
	Stand->SetOccupant(Aircraft);
	if (ParkedModelStandIns.Remove(Callsign) > 0)
	{
		Aircraft->StandInFor(Gates[*Gate].ParkedModels);
	}
	// Parked at its gate from the start: its way out is planned right away (step C)
	if (FVector::Dist2D(Aircraft->GetActorLocation(), Stand->GetParkingTransform().GetLocation()) < 1000.0)
	{
		PrePlan.AddUnique(Callsign);
	}
}

void ATrafficDirector::PrePlanNext()
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	while (bRunning && Traffic && PrePlan.Num() > 0 && UTrafficSubsystem::UsesDynamicRoutes())
	{
		const FName Callsign = PrePlan[0];
		PrePlan.RemoveAt(0);
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Traffic->FindAircraft(Callsign));
		const int32* Gate = GateOf.Find(Callsign);
		if (!Aircraft || !Gate || !Aircraft->Identity->Stand || Aircraft->PushbackController->GetState() != EPushbackState::Parked
			|| Aircraft->Identity->bTowToHangar || TowingIn.Contains(Callsign))
		{
			continue;   // gone, on its way already, or towed to a hangar: the next one
		}
		Traffic->PrepareDepartureRoute(Aircraft, Aircraft->Identity->Stand->FindPushbackRoute(Gates[*Gate].PushbackOption), DepartureRouteFor(Callsign, *Gate));
		return;
	}
}

void ATrafficDirector::Depart(FName Callsign)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_Depart);
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	AATCAircraft* Aircraft = Traffic ? Cast<AATCAircraft>(Traffic->FindAircraft(Callsign)) : nullptr;
	const int32* Gate = GateOf.Find(Callsign);
	// Not while it is towed back onto its gate from a hangar (UHangarTowSubsystem): TowedOntoGate plans its departure
	if (!bRunning || !Aircraft || !Gate || TowingIn.Contains(Callsign))
	{
		return;
	}
	// Already on its way (the operator's DepartNow, then its own turnaround timer): nothing more to do
	const EPushbackState PushNow = Aircraft->PushbackController->GetState();
	if (PushNow != EPushbackState::Parked && PushNow != EPushbackState::Completed)
	{
		return;
	}
	// Picked for a tow to a hangar when it parked (UHangarTowSubsystem): no boarding, a tug takes it away. Not possible
	// after all (no way, no free place): it departs as usual
	if (Aircraft->Identity->bTowToHangar)
	{
		if (Traffic->TowHandler && Traffic->TowHandler(Aircraft))
		{
			return;
		}
		Aircraft->Identity->bTowToHangar = false;
	}
	// Passengers still on their way by platform bus: the doors stay open, it asks again in a little while
	if (Aircraft->Identity->bBoarding && !BoardingDone.Contains(Callsign))
	{
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }), 10.f, false);
		return;
	}
	// First boarding is completed and the doors close (the vehicles drive off); the pushback comes half a minute later
	if (DoorsClosedSeconds.Y > 0.f && !BoardingDone.Contains(Callsign))
	{
		BoardingDone.Add(Callsign);
		const FATCDestination To = Aircraft->GetDestination();
		UE_LOG(LogATC, Display, TEXT("%s boarding completed to %s, doors closing"), *Callsign.ToString(), *To.City);
		Traffic->BroadcastAircraftEvent(Aircraft, TAG_ATC_Event_Pushback_State, TEXT("DoorsClosing"));
		FTimerHandle DoorsHandle;
		GetWorldTimerManager().SetTimer(DoorsHandle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }),
			Random.FRandRange(float(DoorsClosedSeconds.X), FMath::Max(float(DoorsClosedSeconds.Y), float(DoorsClosedSeconds.X))), false);
		return;
	}
	UpdateRunwayCombination();
	const FGameplayTag DepartureRoute = DepartureRouteFor(Callsign, *Gate);
	// Its way from the stand, planned once and kept while it waits (again only when its runway changed before the pushback).
	// With it the pushback that suits that runway: the stand's own or one the planner made (step C)
	ATaxiRoute* Push = Aircraft->Identity->Stand ? Aircraft->Identity->Stand->FindPushbackRoute(Gates[*Gate].PushbackOption) : nullptr;
	if (UTrafficSubsystem::UsesDynamicRoutes())
	{
		Traffic->PrepareDepartureRoute(Aircraft, Push, DepartureRoute);
		Push = Aircraft->PushbackController->GetPlannedPushback() ? Aircraft->PushbackController->GetPlannedPushback() : Push;
	}

	// No pushback into passing traffic: anything moving within 40 m of the pushback path waits the approval
	bool bPathClear = true;
	for (AActor* OtherActor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
		if (!Push || !Other || Other == Aircraft || !Other->Movement->HasPath())
		{
			continue;
		}
		FVector Tail, Nose;
		float HalfSpan = 0.f;
		Other->GetFootprint(Tail, Nose, HalfSpan);
		for (float Distance = 0.f; Distance <= Push->GetLength() && bPathClear; Distance += 1000.f)
		{
			bPathClear = FMath::PointDistToSegment(Push->Spline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World), Tail, Nose) > HalfSpan + 4000.f;
		}
	}
	// Departure management: only a few departures on their way to one runway at a time, the next one waits at its gate
	const FString RouteName = DepartureRoute.ToString();
	const FString Runway = TEXT(".Rwy") + RouteName.Mid(RouteName.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4);
	int32 Taxiing = 0;
	for (AActor* OtherActor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
		const EPushbackState PushState = Other ? Other->PushbackController->GetState() : EPushbackState::Parked;
		const bool bPushing = PushState != EPushbackState::Parked && PushState != EPushbackState::Completed;
		const bool bTaxiingOut = Other && Other->TaxiController->PlannedRoute && Other->TaxiController->PlannedRoute->RouteTag.ToString().EndsWith(Runway);
		Taxiing += Other && Other != Aircraft && !Other->IsTakingOff() && ((bPushing && Other->Identity->AssignedTaxiRoute.ToString().EndsWith(Runway))
			|| (bTaxiingOut && Other->TaxiController->GetState() != ETaxiState::Arrived)) ? 1 : 0;
	}
	// The operator's departure (a training scenario) does not wait for the planning: not for the others to the same runway,
	// nor for landings that come later (they wait for it, DepartsAgainst). It does for landings on its runway the other way now
	const bool bOperator = OperatorDepartures.Contains(Callsign);
	bPathClear = bPathClear && (bOperator || MaxDeparturesTaxiing <= 0 || Taxiing < MaxDeparturesTaxiing);

	// Never against the landings: with landings on 06 a gate whose only route goes to 24 waits at the gate until the runways
	// change (06 and 24 are the same runway, the Kaagbaan)
	if (IsSameRunwayOtherWay(Runway.RightChop(4), ArrivalRunway) || IsSameRunwayOtherWay(Runway.RightChop(4), SecondArrivalRunway))
	{
		UE_LOG(LogATC, Display, TEXT("%s waits at the gate: its route goes to %s, the landing runway %s the other way"), *Callsign.ToString(),
			*Runway.RightChop(4), IsSameRunwayOtherWay(Runway.RightChop(4), ArrivalRunway) ? *ArrivalRunway : *SecondArrivalRunway);
		bPathClear = false;
	}
	// Nor when it would keep the coming landings the other way waiting too long and no other runway is better now: the next
	// combination gives it one
	else if (!bOperator && HoldsComingLandings(*Gate, Runway.RightChop(4)))
	{
		UE_LOG(LogATC, Display, TEXT("%s waits at the gate: on %s (%.0f min to its takeoff) it would keep the coming landings the other way waiting"),
			*Callsign.ToString(), *Runway.RightChop(4), ExpectedTaxiMinutes(*Gate, Runway.RightChop(4)));
		bPathClear = false;
	}

	// Nor through an aircraft that stands on the way: along the pushback and the first 600 m (or the whole apron part) of its
	// taxi route. That is planned over the network (atc.DynamicRoutes; once, it keeps it while it waits), else the fixed one
	if (bPathClear)
	{
		const ATaxiRoute* Taxi = UTrafficSubsystem::UsesDynamicRoutes() ? Traffic->PrepareDepartureRoute(Aircraft, Push, DepartureRoute) : nullptr;
		Taxi = Taxi ? Taxi : Traffic->FindRoute(DepartureRoute);
		TArray<FTransform> Way;
		AddPoses(Push, 0.f, BIG_NUMBER, Aircraft->AircraftType, true, Way);
		TArray<FTransform> TaxiWay;
		AddPoses(Taxi, 0.f, FMath::Max(60000.f, Taxi && Taxi->SpeedZones.Num() > 0 ? Taxi->SpeedZones[0].EndDistance : 0.f), Aircraft->AircraftType, false, TaxiWay);
		Way.Append(TaxiWay);
		const AATCAircraft* InTheWay = Taxi ? FindInTheWay(Aircraft, Aircraft->AircraftType, Way) : nullptr;
		// Nor head on with a departure that comes the other way over the platform (cargo platform S: S63 pushes east, S74
		// west, both for 36L at once, and neither can pass; live run 08-12-2026)
		const FName Oncoming = Taxi && !InTheWay ? FindOncoming(Aircraft, TaxiWay) : NAME_None;
		if (!Taxi)
		{
			UE_LOG(LogATC, Warning, TEXT("%s waits at the gate: no taxi route to %s"), *Callsign.ToString(), *DepartureRoute.ToString());
		}
		else if (InTheWay)
		{
			UE_LOG(LogATC, Display, TEXT("%s: pushback waits, %s stands in the way (%d places checked)"), *Callsign.ToString(),
				*InTheWay->Identity->Callsign.ToString(), Way.Num());
			OnNote.Broadcast(Callsign, FString::Printf(TEXT("pushback waits: %s stands in its way"), *InTheWay->Identity->Callsign.ToString()));
		}
		else if (!Oncoming.IsNone())
		{
			UE_LOG(LogATC, Display, TEXT("%s: pushback waits, %s comes the other way over the platform"), *Callsign.ToString(), *Oncoming.ToString());
			OnNote.Broadcast(Callsign, FString::Printf(TEXT("pushback waits: %s comes the other way over the platform"), *Oncoming.ToString()));
		}
		bPathClear = Taxi && !InTheWay && Oncoming.IsNone();
		// Nor into a vehicle that drives there or a helicopter (Phase 2 B10); one that stands there is reported
		UGroundObstacleSubsystem* Obstacles = GetWorld()->GetSubsystem<UGroundObstacleSubsystem>();
		FGroundObstacleHit Hit;
		FGroundObstacleHit Standing;
		if (bPathClear && Obstacles && Obstacles->FindBlockingInSweep(Aircraft->AircraftType, Way, 100.f, Aircraft, Hit, &Standing))
		{
			++Obstacles->Stats.PushbacksHeld;
			UE_LOG(LogATC, Display, TEXT("%s: pushback waits, %s in its way (its %s)"), *Callsign.ToString(), *Hit.What, *Hit.Part);
			OnNote.Broadcast(Callsign, FString::Printf(TEXT("pushback waits: %s in its way"), *Hit.What));
			bPathClear = false;
		}
		else if (bPathClear && Standing.Pose != INDEX_NONE)
		{
			UE_LOG(LogATC, Warning, TEXT("%s: %s stands in the swept area of its pushback or taxi start (its %s)"), *Callsign.ToString(), *Standing.What, *Standing.Part);
		}
		if (bPathClear)
		{
			TaxiWays.Add(Callsign, MoveTemp(TaxiWay));
		}
	}

	Aircraft->Identity->bRemoveAtRouteEnd = true;
	Aircraft->Identity->RemoveDelaySeconds = LineUpSeconds;
	Aircraft->Identity->AssignedTaxiRoute = DepartureRoute;
	// The trainee gives the clearances: the pushback waits for PUSH, the taxi for TAXI, on the runway it waits for TAKE OFF
	Aircraft->Identity->bPushbackNeedsApproval = !bAutoClearances;
	Aircraft->Identity->bAutoTaxiAfterPushback = bAutoClearances;
	Aircraft->Identity->bWaitForTakeoffClearance = !bAutoClearances;
	if (bPathClear && Traffic->SendCommand(Callsign, TAG_ATC_Cmd_Pushback, Gates[*Gate].PushbackOption))
	{
		DepartingTo.Add(Callsign, Runway.RightChop(4));   // on its way (DepartsAgainst)
	}
	else
	{
		// Something behind the stand (the pushback path is taken): try again a little later
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }), 30.f, false);
	}
}

void ATrafficDirector::HandleAircraftEvent(AActor* Actor, FName Callsign, FGameplayTag EventTag, const FString& Detail)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_DirectorEvent);
	const int32* Gate = GateOf.Find(Callsign);
	AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);

	// Arrived at the end of the arrival route (or the parallel lane it was given): on the stand, the turnaround starts
	if (EventTag == TAG_ATC_Event_Taxi_Arrived && Gate && Aircraft && Aircraft->TaxiController->PlannedRoute
		&& IsArrivalOf(*Gate, Aircraft->TaxiController->PlannedRoute->RouteTag))
	{
		TaxiWays.Remove(Callsign);
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }),
			Random.FRandRange(TurnaroundSeconds.X, FMath::Max(TurnaroundSeconds.Y, TurnaroundSeconds.X)), false);
		PrePlan.AddUnique(Callsign);   // its way out planned right away (step C)
	}
	// Pushed back and on its own: the gate is free for the next arrival
	else if (EventTag == TAG_ATC_Event_Pushback_Completed && Gate && !TowingIn.Contains(Callsign))
	{
		GateOf.Remove(Callsign);
		BoardingDone.Remove(Callsign);
		OperatorDepartures.Remove(Callsign);
	}
	// Waiting at a stop bar: the simulated colleague clears it after a moment
	else if (EventTag == TAG_ATC_Event_Taxi_StopReached && bAutoClearances && Detail.Contains(TEXT("waiting for clearance")))
	{
		const FString StopName = Detail.Replace(TEXT(" (waiting for clearance)"), TEXT(""));
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign, StopName]() { TryClear(Callsign, StopName); }),
			Random.FRandRange(ClearanceDelaySeconds.X, FMath::Max(ClearanceDelaySeconds.Y, ClearanceDelaySeconds.X)), false);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Takeoff)
	{
		DepartingTo.Remove(Callsign);
		RerouteTried.Remove(Callsign);
		TaxiWays.Remove(Callsign);
		if (Detail.Contains(TEXT(".Rwy")))
		{
			LastTakeoff.Add(Detail.Mid(Detail.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4), { Callsign, Now() });
		}
	}
	// A departure of the queue at the start appears: on its way to its runway
	else if (EventTag == TAG_ATC_Event_Traffic_Spawned && Detail.Contains(TEXT(".Rwy")))
	{
		FString Runway = Detail.Mid(Detail.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4);
		Runway.Split(TEXT(" "), &Runway, nullptr);
		DepartingTo.Add(Callsign, Runway);
	}
	else if (EventTag == TAG_ATC_Event_Traffic_Removed)
	{
		GateOf.Remove(Callsign);
		TowingIn.Remove(Callsign);
		DepartingTo.Remove(Callsign);
		RerouteTried.Remove(Callsign);
		OperatorDepartures.Remove(Callsign);
		TaxiWays.Remove(Callsign);
	}
	// A landing appears on final (it may have waited for its runway exit): its runway stays closed for crossings from now
	else if (EventTag == TAG_ATC_Event_Traffic_Spawned && bVisibleLandings && Detail.Contains(TEXT(".Arr")))
	{
		FString Runway = Detail.Mid(Detail.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4);
		Runway.Split(TEXT(" "), &Runway, nullptr);
		LandingClosedUntil.Add(Runway, FMath::Max(LandingClosedUntil.FindRef(Runway), Now() + LandingRunwaySeconds));
	}
}

void ATrafficDirector::TryClear(FName Callsign, FString StopName)
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_TryClear);
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const AATCAircraft* Aircraft = Traffic ? Cast<AATCAircraft>(Traffic->FindAircraft(Callsign)) : nullptr;
	if (!bRunning || !bAutoClearances || !Aircraft || Aircraft->TaxiController->GetState() != ETaxiState::Holding)
	{
		return;   // gone, the trainee already gave the clearance, or AUTO is off now
	}

	// "Holding point 36L" uses runway 36L; "Runway crossing 18R/36L" both of its directions. One user at a time
	auto RunwaysOf = [](const FString& Stop)
	{
		FString Designators = Stop;
		Designators.RemoveFromStart(TEXT("Holding point "));
		Designators.RemoveFromStart(TEXT("Runway crossing "));
		TArray<FString> Ends;
		Designators.ParseIntoArray(Ends, TEXT("/"));
		return Ends;
	};
	const TArray<FString> Runways = RunwaysOf(StopName);
	const float Since = HoldingSince.FindOrAdd(Callsign, Now());
	const bool bDeparture = StopName.StartsWith(TEXT("Holding point"));
	// Left at its holding point by the operator (the taxi demo): the trainee or the operator clears it
	if (bDeparture && HoldAtHoldingPoint.Contains(Callsign))
	{
		HoldingSince.Remove(Callsign);
		return;
	}
	// A closed runway (operator): no line-up until it opens again; crossings go on
	if (bDeparture && Runways.ContainsByPredicate([this](const FString& Runway) { return IsRunwayClosed(Runway); }))
	{
		const FString Why = FString::Printf(TEXT("runway %s is closed"), *FString::Join(Runways, TEXT("/")));
		if (RunwayWaitLogged.FindRef(Callsign) != Why)
		{
			RunwayWaitLogged.Add(Callsign, Why);
			UE_LOG(LogATC, Display, TEXT("%s: %s waits at %s: %s"), *GetName(), *Callsign.ToString(), *StopName, *Why);
			OnNote.Broadcast(Callsign, FString::Printf(TEXT("waits at %s: %s"), *StopName, *Why));
		}
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign, StopName]() { TryClear(Callsign, StopName); }), 5.f, false);
		return;
	}
	const EWakeCategory Wake = Aircraft->AircraftType ? Aircraft->AircraftType->WakeCategory : EWakeCategory::Medium;
	float FreeAt = 0.f;
	for (const FString& Runway : Runways)
	{
		// Its other way too: a landing that still rolls out towards it (06 after the runways changed to 24)
		FreeAt = FMath::Max3(FreeAt, RunwayFreeAt.FindRef(Runway), RunwayFreeAt.FindRef(OtherWay(Runway)));
		// A landing that just appeared (LandingRunwaySeconds): for departures; a crossing looks at its ETA instead (Phase 2 B5)
		if (bDeparture || !PredictiveCrossings())
		{
			FreeAt = FMath::Max3(FreeAt, LandingClosedUntil.FindRef(Runway), LandingClosedUntil.FindRef(OtherWay(Runway)));
		}
		// The wake of the departure before it
		if (const FLastDeparture* Last = bDeparture ? LastDepartures.Find(Runway) : nullptr)
		{
			// Phase 3 (B11): in LVP a longer interval (a placeholder factor, UATCRunwayOpsSettings)
			const bool bLvp = Traffic && Traffic->Lvp != ELvpPhase::None;
			FreeAt = FMath::Max(FreeAt, Last->Time + WakeDepartureSeconds(Last->Wake, Wake, DepartureIntervalSeconds * (bLvp ? GetDefault<UATCRunwayOpsSettings>()->LvpDepartureIntervalFactor : 1.f)));
		}
	}
	// Nor while a landing on it is still rolling out, until it has left the runway: the closure from its spawn (LandingRunwaySeconds)
	// can end before that (09-12-2026: a crossing of 06/24 got its clearance 0.4 s before the landing on 06 handed over at
	// 28 kt, and the two met on the runway)
	if (!bDeparture && Traffic)
	{
		for (AActor* OtherActor : Traffic->GetAllAircraft())
		{
			const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
			if (!Other || Other == Aircraft || Other->IsGoingAround())
			{
				continue;
			}
			const ATaxiRoute* Arrival = Other->IsLanding() ? Other->GetLandingRoute() : Other->TaxiController->Route.Get();
			const bool bOnRunway = Arrival && (Other->IsOnRunway() || (!Other->IsLanding() && Arrival->RunwayBeforeStartCm > 0.f
				&& Other->Movement->Path == Arrival->Spline && Other->Movement->Distance < Arrival->GetRunwayVacatedCm()));
			const FString Tag = Arrival ? Arrival->RouteTag.ToString() : FString();
			const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (bOnRunway && Arr != INDEX_NONE && Runways.ContainsByPredicate([&Tag, Arr](const FString& Runway) { return Tag.Mid(Arr + 4) == Runway; }))
			{
				// Behind it once it has passed the crossing and rolls away (Phase 2 B5)
				const FTaxiGraphRunway* Strip = PredictiveCrossings() ? FindGraphRunway(UTaxiGraphData::ForWorld(GetWorld()), Tag.Mid(Arr + 4)) : nullptr;
				if (Strip && Other->IsLanding() && IsPastCrossing(Aircraft, Other, *Strip))
				{
					continue;
				}
				FreeAt = FMath::Max(FreeAt, Now() + 5.f);
			}
		}
	}
	if (FreeAt > Now())
	{
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign, StopName]() { TryClear(Callsign, StopName); }),
			FreeAt - Now() + 1.f, false);
		return;
	}
	// And what is really there now (16-12-2026): nothing on it, no landing close on final, nobody else cleared onto it
	const FString Busy = RunwayBusy(Runways, Aircraft, bDeparture ? DepartureFinalM : CrossingFinalM, !bDeparture);
	if (!Busy.IsEmpty())
	{
		if (RunwayWaitLogged.FindRef(Callsign) != Busy)
		{
			RunwayWaitLogged.Add(Callsign, Busy);
			UE_LOG(LogATC, Log, TEXT("%s: %s waits at %s: %s"), *GetName(), *Callsign.ToString(), *StopName, *Busy);
			if (!bDeparture)
			{
				++CrossingStats.Reasons.FindOrAdd(Busy.Contains(TEXT("on final")) ? TEXT("landing on final") : Busy.Contains(TEXT("cleared onto"))
					? TEXT("another runway user") : Busy.Contains(TEXT("helicopter")) ? TEXT("helicopter") : TEXT("aircraft on the runway"));
			}
		}
		// Waiting long for a gap between landings: the next arrivals for that runway make room (Phase 2 B5); never a landing on final
		if (!bDeparture && PredictiveCrossings() && Busy.Contains(TEXT("on final")) && Now() - Since > GapRequestSeconds)
		{
			for (const FString& Runway : Runways)
			{
				if (!CrossingGapRequest.Contains(Runway))
				{
					CrossingGapRequest.Add(Runway, Now());
					++CrossingStats.GapRequests;
					UE_LOG(LogATC, Display, TEXT("%s: %s waits %.0f s at %s for a gap between landings: the next arrival for %s makes room"), *GetName(),
						*Callsign.ToString(), Now() - Since, *StopName, *Runway);
				}
			}
		}
		// Waiting long for a light aircraft's landing (user 23-12-2026): the next general aviation arrivals for that runway wait.
		// A landing already on its way is never touched
		if (TPair<FString, float>* Already = GAGapRequests.Find(Callsign))
		{
			Already->Value = Now();   // still waiting: still no new GA arrivals there (300 s after the last wait it lapses)
		}
		else if (Now() - Since > GapRequestSeconds)
		{
			const FString GARunway = GALandingInTheWay(Runways, bDeparture);
			if (!GARunway.IsEmpty())
			{
				GAGapRequests.Add(Callsign, { GARunway, Now() });
				++CrossingStats.GAGapRequests;
				UE_LOG(LogATC, Display, TEXT("%s: %s waits %.0f s at %s for general aviation landing on %s: no new GA arrivals for %s until it goes"), *GetName(),
					*Callsign.ToString(), Now() - Since, *StopName, *GARunway, *GARunway);
			}
		}
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign, StopName]() { TryClear(Callsign, StopName); }), 2.f, false);
		return;
	}
	// First come, first served (16-12-2026: a 747 waited almost 8 minutes at holding point 24 while four that came later
	// went): one that waits longer at a stop bar of this runway goes first. Not for ever: after 10 minutes it no longer counts
	for (auto It = HoldingSince.CreateIterator(); It; ++It)
	{
		const AATCAircraft* Other = It.Key() != Callsign ? Cast<AATCAircraft>(Traffic->FindAircraft(It.Key())) : nullptr;
		const FString OtherStop = Other ? Other->TaxiController->GetWaitingStopName() : FString();
		if (It.Key() != Callsign && OtherStop.IsEmpty())
		{
			It.RemoveCurrent();   // gone, or on its way
			continue;
		}
		if (!Other || It.Value() >= Since || Now() - It.Value() > 600.f)
		{
			continue;
		}
		// Two crossings far apart do not take each other's turn: both may cross at once (Phase 2 B5)
		if (!bDeparture && PredictiveCrossings() && OtherStop.StartsWith(TEXT("Runway crossing"))
			&& FVector::Dist2D(Other->GetActorLocation(), Aircraft->GetActorLocation()) > 30000.0)
		{
			continue;
		}
		const TArray<FString> OtherRunways = RunwaysOf(OtherStop);
		if (OtherRunways.ContainsByPredicate([&Runways](const FString& End) { return Runways.Contains(End) || Runways.Contains(OtherWay(End)); }))
		{
			const FString Why = FString::Printf(TEXT("%s waits longer"), *It.Key().ToString());
			if (RunwayWaitLogged.FindRef(Callsign) != Why)
			{
				RunwayWaitLogged.Add(Callsign, Why);
				UE_LOG(LogATC, Log, TEXT("%s: %s waits at %s: %s"), *GetName(), *Callsign.ToString(), *StopName, *Why);
				if (!bDeparture)
				{
					++CrossingStats.Reasons.FindOrAdd(TEXT("queue (another waits longer)"));
				}
			}
			FTimerHandle Handle;
			GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign, StopName]() { TryClear(Callsign, StopName); }), 2.f, false);
			return;
		}
	}
	if (!bDeparture)
	{
		// The crossing statistics (ATC.Crossings): from the stop bar to its clearance
		const float Waited = Now() - Since;
		++CrossingStats.Cleared;
		CrossingStats.WaitSum += Waited;
		CrossingStats.Waited += Waited > 1.f ? 1 : 0;
		CrossingStats.Over4Min += Waited > 240.f ? 1 : 0;
		if (Waited > CrossingStats.WaitMax)
		{
			CrossingStats.WaitMax = Waited;
			CrossingStats.WaitMaxWho = FString::Printf(TEXT("%s at %s"), *Callsign.ToString(), *StopName);
		}
		for (const TPair<FName, FRunwayUser>& Pair : RunwayUsers)
		{
			if (Pair.Key != Callsign && Pair.Value.bCrossing && Pair.Value.Runways.ContainsByPredicate([&Runways](const FString& End) { return Runways.Contains(End) || Runways.Contains(OtherWay(End)); }))
			{
				++CrossingStats.AtOnce;
				break;
			}
		}
		for (const FString& Runway : Runways)
		{
			CrossingGapRequest.Remove(Runway);
		}
		UE_LOG(LogATC, Display, TEXT("%s: %s cleared to cross at %s after %.0f s (crossing %.0f s)"), *GetName(), *Callsign.ToString(), *StopName, Waited,
			CrossingSeconds(Aircraft, Runways));
	}
	HoldingSince.Remove(Callsign);
	RunwayWaitLogged.Remove(Callsign);
	GAGapRequests.Remove(Callsign);
	RunwayUsers.Add(Callsign, { Runways, Now(), false, !bDeparture, Aircraft->GetActorLocation() });
	for (const FString& Runway : Runways)
	{
		// A crossing keeps it closed itself (RunwayUsers) until it is across: only a short gap here
		RunwayFreeAt.Add(Runway, Now() + (bDeparture ? DepartureIntervalSeconds : 15.f));
		if (bDeparture)
		{
			FLastDeparture& Last = LastDepartures.FindOrAdd(Runway);
			Last.Time = Now();
			Last.Wake = Wake;
		}
	}
	Traffic->SendCommand(Callsign, TAG_ATC_Cmd_Continue, FGameplayTag());
}

EATCClearance ATrafficDirector::PendingClearance(const AATCAircraft* Aircraft)
{
	if (!Aircraft || Aircraft->IsTakingOff() || Aircraft->IsGoingAround())
	{
		return EATCClearance::None;
	}
	if (Aircraft->IsLanding())
	{
		return !Aircraft->IsOnRunway() && !Aircraft->IsClearedToLand() ? EATCClearance::Land : EATCClearance::None;
	}
	if (Aircraft->IsLinedUpWaiting())
	{
		return EATCClearance::Takeoff;
	}
	const EPushbackState Push = Aircraft->PushbackController->GetState();
	if (Push == EPushbackState::Requested)
	{
		return EATCClearance::Pushback;
	}
	const FString Stop = Aircraft->TaxiController->GetWaitingStopName();
	if (!Stop.IsEmpty())
	{
		// At the holding point: line up and wait, or (it does not wait on the runway) line up and go
		return !Stop.StartsWith(TEXT("Holding point")) ? EATCClearance::Cross
			: Aircraft->Identity->bWaitForTakeoffClearance ? EATCClearance::LineUp : EATCClearance::Takeoff;
	}
	// Pushed back, not taxiing yet, and it does not go by itself
	const ETaxiState Taxi = Aircraft->TaxiController->GetState();
	const ATaxiRoute* Planned = Aircraft->TaxiController->PlannedRoute;
	const FGameplayTag Assigned = Aircraft->Identity->AssignedTaxiRoute;
	if (Push == EPushbackState::Completed && !Aircraft->PushbackController->GetRequest().bAutoTaxi && (Taxi == ETaxiState::Idle || Taxi == ETaxiState::Arrived)
		&& Assigned.IsValid() && (!Planned || Planned->RouteTag != Assigned))
	{
		return EATCClearance::Taxi;
	}
	return EATCClearance::None;
}

FString ATrafficDirector::ClearanceLabel(EATCClearance Clearance)
{
	switch (Clearance)
	{
	case EATCClearance::Pushback: return TEXT("PUSH");
	case EATCClearance::Taxi: return TEXT("TAXI");
	case EATCClearance::Cross: return TEXT("CROSS");
	case EATCClearance::LineUp: return TEXT("LINE UP");
	case EATCClearance::Takeoff: return TEXT("TAKE OFF");
	case EATCClearance::Land: return TEXT("LAND");
	default: return FString();
	}
}

bool ATrafficDirector::GiveClearance(AATCAircraft* Aircraft)
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const EATCClearance Clearance = PendingClearance(Aircraft);
	if (!Traffic || Clearance == EATCClearance::None)
	{
		return false;
	}
	const FName Callsign = Aircraft->Identity->Callsign;
	// Not onto a closed runway (operator): no line-up or takeoff from the holding point, no landing further out than committed
	const FString Waiting = Aircraft->TaxiController->GetWaitingStopName();
	const FString Landing = Aircraft->IsLanding() && Aircraft->GetLandingRoute() ? Aircraft->GetLandingRoute()->RouteTag.ToString() : FString();
	const FString ClosedFor = (Clearance == EATCClearance::LineUp || Clearance == EATCClearance::Takeoff) && Waiting.StartsWith(TEXT("Holding point ")) ? Waiting.RightChop(14)
		: Clearance == EATCClearance::Land && Landing.Contains(TEXT(".Arr")) && Aircraft->GetLandingToGoM() > ClosedRunwayCommittedM
		? Landing.Mid(Landing.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 4) : FString();
	if (!ClosedFor.IsEmpty() && IsRunwayClosed(ClosedFor))
	{
		OnNote.Broadcast(Callsign, FString::Printf(TEXT("no %s clearance: runway %s is closed"), *ClearanceLabel(Clearance), *ClosedFor));
		return false;
	}
	UE_LOG(LogATC, Display, TEXT("%s: clearance %s for %s%s"), *GetName(), *ClearanceLabel(Clearance), *Callsign.ToString(), bAutoClearances ? TEXT(" (AUTO)") : TEXT(""));
	switch (Clearance)
	{
	case EATCClearance::Pushback:
		// The radio call first, then the tug comes
		Traffic->BroadcastAircraftEvent(Aircraft, TAG_ATC_Event_Clearance, TEXT("Pushback"));
		Aircraft->PushbackController->ApprovePushback(true);
		return true;
	case EATCClearance::Taxi:
		Traffic->BroadcastAircraftEvent(Aircraft, TAG_ATC_Event_Clearance, TEXT("Taxi"));
		return Traffic->SendCommand(Callsign, TAG_ATC_Cmd_Taxi, FGameplayTag());
	case EATCClearance::Takeoff:
		if (Aircraft->IsLinedUpWaiting())
		{
			return Aircraft->ClearForTakeoff();
		}
		return Traffic->SendCommand(Callsign, TAG_ATC_Cmd_Continue, FGameplayTag());
	case EATCClearance::Cross:
	case EATCClearance::LineUp:
		// The radio says it when it moves (cross runway; line up and wait)
		return Traffic->SendCommand(Callsign, TAG_ATC_Cmd_Continue, FGameplayTag());
	case EATCClearance::Land:
		return Aircraft->ClearToLand();
	default:
		return false;
	}
}

void ATrafficDirector::SetAutoClearances(bool bAuto)
{
	bAutoClearances = bAuto;
	UE_LOG(LogATC, Display, TEXT("%s: clearances %s"), *GetName(), bAuto ? TEXT("automatic (AUTO)") : TEXT("by the trainee"));
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!bAuto || !bRunning || !Traffic)
	{
		return;
	}
	// What waits at a stop bar now: the colleague clears it when its runway is free, one at a time
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		const FString Stop = Aircraft ? Aircraft->TaxiController->GetWaitingStopName() : FString();
		if (!Stop.IsEmpty())
		{
			TryClear(Aircraft->Identity->Callsign, Stop);
		}
	}
	UpdateClearances();
}

void ATrafficDirector::UpdateRunwayUsers()
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	if (!Traffic || !Graph)
	{
		return;
	}
	// The ones cleared onto a runway before: out once they have been on it and left it again (after 3 minutes at the latest)
	for (auto It = RunwayUsers.CreateIterator(); It; ++It)
	{
		const AATCAircraft* User = Cast<AATCAircraft>(Traffic->FindAircraft(It.Key()));
		bool bOver = false;
		for (const FString& End : It.Value().Runways)
		{
			const FTaxiGraphRunway* Strip = User ? FindGraphRunway(Graph, End) : nullptr;
			bOver = bOver || (Strip && IsOverRunway(User, *Strip));
		}
		It.Value().bEntered |= bOver;
		if (!User || (It.Value().bEntered && !bOver) || Now() - It.Value().Since > 180.f)
		{
			It.RemoveCurrent();
		}
	}
}

void ATrafficDirector::UpdateClearances()
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic)
	{
		return;
	}
	// Every 0.5 s whether those cleared onto a runway are on it (22-12-2026: before only when someone asked, RunwayBusy; a
	// crossing over in between was never seen on the runway and kept it 3 minutes: a go-around and crossings waiting for nothing)
	UpdateRunwayUsers();
	RerouteWindBlocked();
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		// Its runway was closed (operator): still further out than committed, a missed approach (cleared or not)
		if (ClosedRunways.Num() > 0 && Aircraft && Aircraft->IsLanding() && !Aircraft->IsOnRunway() && !Aircraft->IsGoingAround()
			&& Aircraft->GetLandingToGoM() > ClosedRunwayCommittedM && Aircraft->GetLandingRoute())
		{
			const FString Tag = Aircraft->GetLandingRoute()->RouteTag.ToString();
			const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (Arr != INDEX_NONE && IsRunwayClosed(Tag.Mid(Arr + 4)))
			{
				UE_LOG(LogATC, Display, TEXT("%s: %s goes around, runway %s is closed (%.1f km out)"), *GetName(), *Aircraft->Identity->Callsign.ToString(),
					*Tag.Mid(Arr + 4), Aircraft->GetLandingToGoM() / 1000.f);
				OnNote.Broadcast(Aircraft->Identity->Callsign, FString::Printf(TEXT("goes around: runway %s is closed"), *Tag.Mid(Arr + 4)));
				Aircraft->GoAround(TEXT("runway closed"));
				continue;
			}
		}
		// Phase 3 (wind safety): its runway went outside the hard wind limits while it was on final and is not in use any more
		// (the storm test of 22-12-2026: TRA814 landed on 18R with about 19 kt tailwind): like a closed runway, still further out
		// than committed, a missed approach; a closer one lands
		if (WindBlockedEnds.Num() > 0 && Aircraft && Aircraft->IsLanding() && !Aircraft->IsOnRunway() && !Aircraft->IsGoingAround()
			&& Aircraft->GetLandingToGoM() > ClosedRunwayCommittedM && Aircraft->GetLandingRoute())
		{
			const FString Tag = Aircraft->GetLandingRoute()->RouteTag.ToString();
			const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
			if (Arr != INDEX_NONE && WindBlockedEnds.Contains(Tag.Mid(Arr + 4)))
			{
				UE_LOG(LogATC, Display, TEXT("%s: %s goes around, runway %s is outside the wind limits (%03.0f/%.0f kt, %.1f km out)"), *GetName(),
					*Aircraft->Identity->Callsign.ToString(), *Tag.Mid(Arr + 4), ChoiceInput.WindFromDeg, ChoiceInput.WindKt, Aircraft->GetLandingToGoM() / 1000.f);
				OnNote.Broadcast(Aircraft->Identity->Callsign, FString::Printf(TEXT("goes around: wind outside the limits for runway %s"), *Tag.Mid(Arr + 4)));
				Aircraft->GoAround(TEXT("wind outside the limits"));
				continue;
			}
		}
		const EATCClearance Pending = PendingClearance(Aircraft);
		if (Pending == EATCClearance::Land)
		{
			const float ToGoM = Aircraft->GetLandingToGoM();
			if (bAutoClearances && ToGoM < 4000.f)
			{
				// Only onto a runway with nothing on it and no landing ahead of it still to come down (16-12-2026); still taken
				// close to touchdown: a missed approach
				const FString Tag = Aircraft->GetLandingRoute() ? Aircraft->GetLandingRoute()->RouteTag.ToString() : FString();
				const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
				const FString Busy = Arr != INDEX_NONE ? RunwayBusy({ Tag.Mid(Arr + 4) }, Aircraft, ToGoM) : FString();
				if (Busy.IsEmpty())
				{
					GiveClearance(Aircraft);
				}
				else if (ToGoM < LandingGoAroundM)
				{
					UE_LOG(LogATC, Display, TEXT("%s: %s goes around, runway %s not free: %s"), *GetName(), *Aircraft->Identity->Callsign.ToString(), *Tag.Mid(Arr + 4), *Busy);
					Aircraft->GoAround(TEXT("runway occupied"));
				}
			}
			else if (!bAutoClearances && ToGoM < 1000.f)
			{
				Aircraft->GoAround(TEXT("no landing clearance"));
			}
		}
		else if (bAutoClearances && Pending == EATCClearance::Takeoff && Aircraft->IsLinedUpWaiting())
		{
			// Lined up: off when nothing else is on its runway or close on final (16-12-2026)
			const FString* Runway = DepartingTo.Find(Aircraft->Identity->Callsign);
			if (!Runway || RunwayBusy({ *Runway }, Aircraft, DepartureFinalM).IsEmpty())
			{
				GiveClearance(Aircraft);
			}
		}
		else if (bAutoClearances && (Pending == EATCClearance::Pushback || Pending == EATCClearance::Taxi))
		{
			GiveClearance(Aircraft);
		}
	}
}

FString ATrafficDirector::Describe() const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const FRunwayCombination* Combination = GetRunwayCombination();
	FString Text = FString::Printf(TEXT("%s: %s, %d gates, runways %s\n"), *GetName(), bRunning ? TEXT("running") : TEXT("stopped"), Gates.Num(),
		Combination ? *FString::Printf(TEXT("%s (landing %s%s)"), *Combination->Name, *ArrivalRunway, SecondArrivalRunway.IsEmpty() ? TEXT("") : *(TEXT(" and ") + SecondArrivalRunway)) : TEXT("of the map's own routes"));
	for (int32 Index = 0; Index < Gates.Num(); ++Index)
	{
		const AStand* Stand = Traffic ? Traffic->FindStand(Gates[Index].Stand) : nullptr;
		const AActor* Occupant = Stand ? Stand->GetOccupant() : nullptr;
		FName Assigned = NAME_None;
		for (const TPair<FName, int32>& Pair : GateOf)
		{
			Assigned = Pair.Value == Index ? Pair.Key : Assigned;
		}
		Text += FString::Printf(TEXT("  %-16s %-10s %s\n"), *Gates[Index].Stand.ToString(), *Assigned.ToString(),
			Occupant ? TEXT("occupied") : TEXT("free"));
	}
	return Text;
}

FGameplayTag ATrafficDirector::KeepGateForTow(FName Callsign, const UAircraftTypeData* Type, FString* OutWhy)
{
	auto Why = [OutWhy](const FString& What) { if (OutWhy) { *OutWhy = What; } };
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Traffic || !Type || Callsign.IsNone() || GateOf.Contains(Callsign))
	{
		Why(!Type ? TEXT("no type") : GateOf.Contains(Callsign) ? TEXT("it has a gate already") : TEXT("no traffic"));
		return FGameplayTag();
	}
	// Free gates of its kind, as PickFreeGate and PickType choose them; its airline's own piers first
	const bool bWide = Type->AerodromeCode >= EAerodromeCode::E;
	const FString Piers = PiersOf(Callsign.ToString().Left(3), bWide);
	TArray<int32> Own, Others;
	for (int32 Index = 0; Index < Gates.Num(); ++Index)
	{
		const AStand* Stand = Traffic->FindStand(Gates[Index].Stand);
		bool bTaken = !Stand || Stand->GetOccupant() != nullptr || IsSharedStandTaken(Index);
		for (const TPair<FName, int32>& Pair : GateOf)
		{
			bTaken |= Pair.Value == Index;
		}
		if (bTaken || Gates[Index].bWideBody != bWide || IsCargoGate(Index) != Type->IsFreighter()
			|| (bWide && Type->AerodromeCode >= EAerodromeCode::F && Type->WingspanM > GetLargestSpanM(Index)))
		{
			continue;
		}
		const FString Name = Gates[Index].Stand.ToString();
		const FString Pier = Name.Mid(Name.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd) + 1, 1);
		(!Piers.IsEmpty() && Piers.Contains(Pier) ? Own : Others).Add(Index);
	}
	const TArray<int32>& From = Own.Num() > 0 ? Own : Others;
	if (From.Num() == 0)
	{
		Why(FString::Printf(TEXT("no free %s gate for a %s"), Type->IsFreighter() ? TEXT("cargo") : bWide ? TEXT("wide-body") : TEXT("narrow-body"), *Type->ICAOType.ToString()));
		return FGameplayTag();
	}
	const int32 Gate = From[Random.RandRange(0, From.Num() - 1)];
	GateOf.Add(Callsign, Gate);
	TowingIn.Add(Callsign);
	Why(FString::Printf(TEXT("%s (%s)"), *Gates[Gate].Stand.ToString(), Own.Num() > 0 ? TEXT("a pier of its airline") : TEXT("a free gate")));
	return Gates[Gate].Stand;
}

void ATrafficDirector::StartTowIn(AATCAircraft* Aircraft)
{
	const int32* Gate = Aircraft && Aircraft->Identity ? GateOf.Find(Aircraft->Identity->Callsign) : nullptr;
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	AStand* Stand = Gate && Traffic ? Traffic->FindStand(Gates[*Gate].Stand) : nullptr;
	if (!Stand)
	{
		return;
	}
	// As HandleSpawned for an arrival: nobody else is sent there while it is on its way
	Aircraft->Identity->Stand = Stand;
	Aircraft->Identity->RemoveDelaySeconds = LineUpSeconds;
	Stand->SetOccupant(Aircraft);
}

void ATrafficDirector::TowedOntoGate(AATCAircraft* Aircraft)
{
	if (!Aircraft || !Aircraft->Identity)
	{
		return;
	}
	const FName Callsign = Aircraft->Identity->Callsign;
	TowingIn.Remove(Callsign);
	const int32* Gate = GateOf.Find(Callsign);
	if (!Gate || !bRunning)
	{
		return;
	}
	// On its stand like an arrival that has parked: crew and passengers, a turnaround, then it departs
	Aircraft->Identity->AssignedTaxiRoute = Gates[*Gate].DepartureRoute;
	TaxiWays.Remove(Callsign);
	const float Turnaround = Random.FRandRange(TurnaroundSeconds.X, FMath::Max(TurnaroundSeconds.Y, TurnaroundSeconds.X));
	FTimerHandle Handle;
	GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Callsign]() { Depart(Callsign); }), Turnaround, false);
	PrePlan.AddUnique(Callsign);
	UE_LOG(LogATC, Display, TEXT("%s: %s towed from a hangar onto %s, departs in %.0f min"), *GetName(), *Callsign.ToString(), *Gates[*Gate].Stand.ToString(), Turnaround / 60.f);
}

void ATrafficDirector::DropTowGate(FName Callsign)
{
	if (TowingIn.Remove(Callsign) > 0)
	{
		GateOf.Remove(Callsign);
	}
}

TSubclassOf<AATCAircraft> ATrafficDirector::GetAircraftClass() const
{
	return TrafficMix ? TrafficMix->AircraftClass.LoadSynchronous() : nullptr;
}

// --- The operator (UOperatorSubsystem, 22-12-2026) ---

bool ATrafficDirector::IsRunwayClosed(const FString& Runway) const
{
	return !Runway.IsEmpty() && ClosedRunways.Num() > 0 && (ClosedRunways.Contains(Runway) || ClosedRunways.Contains(OtherWay(Runway)));
}

void ATrafficDirector::SetRunwayClosed(const FString& Runway, bool bClosed)
{
	if (Runway.IsEmpty() || bClosed == IsRunwayClosed(Runway))
	{
		return;
	}
	if (bClosed)
	{
		ClosedRunways.Add(Runway);
	}
	else
	{
		ClosedRunways.Remove(Runway);
		ClosedRunways.Remove(OtherWay(Runway));
	}
	UE_LOG(LogATC, Display, TEXT("%s: runway %s/%s %s"), *GetName(), *Runway, *OtherWay(Runway), bClosed ? TEXT("closed") : TEXT("open again"));
	if (bRunning)
	{
		UpdateRunwayCombination();
		// Waiting departures look again now (a reopened runway)
		if (!bClosed && bAutoClearances)
		{
			SetAutoClearances(true);
		}
	}
}

bool ATrafficDirector::UsesClosedRunway(int32 Combination) const
{
	if (ClosedRunways.Num() == 0 || !RunwayCombinations.IsValidIndex(Combination))
	{
		return false;
	}
	const FRunwayCombination& Of = RunwayCombinations[Combination];
	if (IsRunwayClosed(Of.Arrival) || IsRunwayClosed(Of.SecondArrival))
	{
		return true;
	}
	// The departure runways: the gates' own ones, or what the combination makes of them
	TSet<FString> Own;
	for (const FTrafficGate& Gate : Gates)
	{
		const FString Route = Gate.DepartureRoute.ToString();
		const int32 Rwy = Route.Find(TEXT(".Rwy"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Rwy != INDEX_NONE)
		{
			Own.Add(Route.Mid(Rwy + 4));
		}
	}
	for (const FString& Runway : Own)
	{
		const FString* Swap = Of.Departures.Find(Runway);
		if (IsRunwayClosed(Swap ? *Swap : Runway))
		{
			return true;
		}
	}
	return false;
}

bool ATrafficDirector::IsUsableCombination(int32 Index) const
{
	return CombinationAvailable.IsValidIndex(Index) && CombinationAvailable[Index] && !UsesClosedRunway(Index);
}

void ATrafficDirector::SetArrivalsPerHour(float PerHour)
{
	const bool bWasOff = ArrivalsPerHour <= 0.f;
	ArrivalsPerHour = FMath::Max(PerHour, 0.f);
	if (bRunning && ArrivalsPerHour > 0.f && (bWasOff || !GetWorldTimerManager().IsTimerActive(ArrivalTimer)))
	{
		ScheduleArrival();
	}
	else if (ArrivalsPerHour <= 0.f)
	{
		GetWorldTimerManager().ClearTimer(ArrivalTimer);
	}
}

bool ATrafficDirector::CanUseCombination(const FString& Name, FString* OutWhy) const
{
	const bool bPeak = Name.Equals(TEXT("Peak"), ESearchCase::IgnoreCase);
	const int32 Index = RunwayCombinations.IndexOfByPredicate([&Name, bPeak](const FRunwayCombination& Combination)
	{
		return bPeak ? Combination.bPeak : Combination.Name.Equals(Name, ESearchCase::IgnoreCase);
	});
	const FString Why = Index == INDEX_NONE ? FString::Printf(TEXT("no runway combination %s"), *Name)
		: bRunning && CombinationAvailable.IsValidIndex(Index) && !CombinationAvailable[Index] ? FString::Printf(TEXT("the map has no landing routes for %s"), *RunwayCombinations[Index].Arrival)
		: UsesClosedRunway(Index) ? FString::Printf(TEXT("%s uses a closed runway"), *RunwayCombinations[Index].Name) : FString();
	// Phase 3: never outside the wind limits, also not by hand
	FString Worst;
	const FString WindWhy = Why.IsEmpty() && Index != INDEX_NONE && bRunning && !IsWithinWindLimits(Index, &Worst)
		? FString::Printf(TEXT("%s is outside the wind limits now (%s)"), *RunwayCombinations[Index].Name, *Worst) : FString();
	if (!WindWhy.IsEmpty())
	{
		if (OutWhy)
		{
			*OutWhy = WindWhy;
		}
		return false;
	}
	if (OutWhy)
	{
		*OutWhy = Why;
	}
	return Why.IsEmpty();
}

void ATrafficDirector::SetHoldAtHoldingPoint(FName Callsign, bool bHold)
{
	if (bHold)
	{
		HoldAtHoldingPoint.Add(Callsign);
	}
	else
	{
		HoldAtHoldingPoint.Remove(Callsign);
	}
}

void ATrafficDirector::SetDepartureRunway(FName Callsign, const FString& Runway)
{
	if (Runway.IsEmpty())
	{
		DepartureRunwayFor.Remove(Callsign);
	}
	else
	{
		DepartureRunwayFor.Add(Callsign, Runway);
	}
}

FGameplayTag ATrafficDirector::DepartureRouteFor(FName Callsign, int32 Gate) const
{
	if (const FString* Runway = DepartureRunwayFor.Find(Callsign))
	{
		const FGameplayTag Tag = ForRunway(Gates[Gate].DepartureRoute, *Runway);
		if (Tag.IsValid())
		{
			return Tag;
		}
	}
	return DepartureRouteOf(Gate);
}

bool ATrafficDirector::DepartNow(FName Callsign, FString* OutWhy)
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const AATCAircraft* Aircraft = Traffic ? Cast<AATCAircraft>(Traffic->FindAircraft(Callsign)) : nullptr;
	const FString Why = !bRunning ? TEXT("the traffic does not run") : !Aircraft ? TEXT("no such aircraft")
		: !GateOf.Contains(Callsign) ? TEXT("not one of the traffic's aircraft at a gate")
		: Aircraft->PushbackController->GetState() != EPushbackState::Parked ? TEXT("already on its way")
		: TowingIn.Contains(Callsign) ? TEXT("being towed onto its gate") : FString();
	if (!Why.IsEmpty())
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	}
	BoardingDone.Add(Callsign);
	OperatorDepartures.Add(Callsign);
	Depart(Callsign);
	return true;
}

bool ATrafficDirector::SpawnParkedNow(FGameplayTag StandTag, UAircraftTypeData* Type, const FString& Airline, FName Callsign, float DepartAfterSeconds,
	FName* OutCallsign, FString* OutWhy)
{
	auto Fail = [OutWhy](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	};
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	UAircraftSpawnSubsystem* Spawner = GetWorld()->GetSubsystem<UAircraftSpawnSubsystem>();
	if (!bRunning || !Traffic || !Spawner || !TrafficMix)
	{
		return Fail(TEXT("the traffic does not run"));
	}
	const int32 Gate = FindGate(StandTag);
	if (Gate == INDEX_NONE)
	{
		return Fail(FString::Printf(TEXT("%s is not a gate of the traffic"), *StandTag.ToString()));
	}
	if (IsGateTaken(Gate) || IsSharedStandTaken(Gate))
	{
		return Fail(FString::Printf(TEXT("%s is taken"), *StandTag.ToString()));
	}
	UAircraftTypeData* Chosen = Type;
	TArray<FString> Airlines;
	if (!Airline.IsEmpty())
	{
		Airlines.Add(Airline);
	}
	if (!Chosen)
	{
		TArray<FString> Picked;
		if (!PickType(Gate, Chosen, Picked) || !Chosen)
		{
			return Fail(FString::Printf(TEXT("no type of the traffic fits on %s"), *StandTag.ToString()));
		}
		Airlines = Airlines.Num() > 0 ? Airlines : Picked;
	}
	if (Chosen->WingspanM > GetLargestSpanM(Gate))
	{
		return Fail(FString::Printf(TEXT("a %s (%.0f m wing) does not fit on %s (%.0f m)"), *Chosen->ICAOType.ToString(), Chosen->WingspanM, *StandTag.ToString(), GetLargestSpanM(Gate)));
	}
	if (Airlines.Num() == 0)
	{
		Airlines.Add(TEXT("KLM"));
	}
	FAircraftSpawnRequest Request;
	Request.Type = Chosen;
	Request.Callsign = !Callsign.IsNone() && !Spawner->IsCallsignInUse(Callsign) ? Callsign : Spawner->MakeCallsign(Airlines);
	Request.AircraftClass = TrafficMix->AircraftClass.LoadSynchronous();
	Request.StandTag = Gates[Gate].Stand;
	Request.RouteTag = Gates[Gate].DepartureRoute;
	Request.bRemoveAtRouteEnd = true;
	Request.RemoveDelaySeconds = LineUpSeconds;
	GateOf.Add(Request.Callsign, Gate);
	ComingType.Add(Request.Callsign, Request.Type);
	// The map's parked model on the gate makes way for it (and comes back when it leaves)
	if (Gates[Gate].ParkedModels.Num() > 0 && !EmptiedGates.Contains(Gate))
	{
		ParkedModelStandIns.Add(Request.Callsign);
	}
	if (Spawner->RequestSpawn(Request).IsNone())
	{
		GateOf.Remove(Request.Callsign);
		ParkedModelStandIns.Remove(Request.Callsign);
		return Fail(FString::Printf(TEXT("the spawner refused %s on %s"), *Request.Callsign.ToString(), *StandTag.ToString()));
	}
	if (GateUses.IsValidIndex(Gate))
	{
		++GateUses[Gate];
	}
	const FName Spawned = Request.Callsign;
	if (DepartAfterSeconds >= 0.f)
	{
		FTimerHandle Handle;
		GetWorldTimerManager().SetTimer(Handle, FTimerDelegate::CreateWeakLambda(this, [this, Spawned]() { BoardingDone.Add(Spawned); Depart(Spawned); }),
			FMath::Max(DepartAfterSeconds, 0.1f), false);
	}
	UE_LOG(LogATC, Display, TEXT("%s: %s (%s) parked on %s for the operator%s"), *GetName(), *Spawned.ToString(), *Chosen->ICAOType.ToString(), *StandTag.ToString(),
		DepartAfterSeconds >= 0.f ? *FString::Printf(TEXT(", departs in %.0f s"), DepartAfterSeconds) : TEXT(""));
	if (OutCallsign)
	{
		*OutCallsign = Spawned;
	}
	return true;
}

bool ATrafficDirector::SpawnArrivalNow(FGameplayTag Stand, const FString& Runway, UAircraftTypeData* Type, const FString& Airline, FName Callsign,
	FName* OutCallsign, FString* OutWhy, bool bPriority)
{
	auto Fail = [OutWhy](const FString& Why)
	{
		if (OutWhy)
		{
			*OutWhy = Why;
		}
		return false;
	};
	if (!bRunning)
	{
		return Fail(TEXT("the traffic does not run"));
	}
	UpdateRunwayCombination();
	const int32 Gate = Stand.IsValid() ? FindGate(Stand) : INDEX_NONE;
	if (Stand.IsValid() && Gate == INDEX_NONE)
	{
		return Fail(FString::Printf(TEXT("%s is not a gate of the traffic"), *Stand.ToString()));
	}
	if (Gate != INDEX_NONE && (IsGateTaken(Gate) || IsSharedStandTaken(Gate)))
	{
		return Fail(FString::Printf(TEXT("%s is taken"), *Stand.ToString()));
	}
	if (Gate != INDEX_NONE && Type && Type->WingspanM > GetLargestSpanM(Gate))
	{
		return Fail(FString::Printf(TEXT("a %s (%.0f m wing) does not fit on %s (%.0f m)"), *Type->ICAOType.ToString(), Type->WingspanM, *Stand.ToString(), GetLargestSpanM(Gate)));
	}
	SpawnRunway = Runway;
	bSpawnPriority = bPriority;
	ON_SCOPE_EXIT { SpawnRunway.Reset(); bSpawnPriority = false; };
	const FString Landing = SpawnRunway.IsEmpty() ? ArrivalRunway : SpawnRunway;
	if (IsRunwayClosed(Landing))
	{
		return Fail(FString::Printf(TEXT("runway %s is closed"), *Landing));
	}
	return SpawnOneArrival(Gate, Type, Airline, Callsign, OutCallsign, OutWhy);
}

FString ATrafficDirector::CheckPushbackClearance(const AATCAircraft* Aircraft, const ATaxiRoute* Push, float MarginCm) const
{
	if (!Aircraft || !Push)
	{
		return !Push ? TEXT("no pushback route") : TEXT("no aircraft");
	}
	return CheckPushbackClearanceFor(Aircraft->AircraftType, Push, Aircraft, MarginCm);
}

FString ATrafficDirector::CheckPushbackClearanceFor(const UAircraftTypeData* Type, const ATaxiRoute* Push, const AActor* Self, float MarginCm, bool bStaticOnly) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	if (!Type || !Push || !Traffic)
	{
		return !Push ? TEXT("no pushback route") : TEXT("no aircraft type");
	}
	TArray<FTransform> Poses;
	AddPoses(Push, 0.f, BIG_NUMBER, Type, true, Poses);
	// Vehicles and helicopters in the swept area, and buildings, jet bridges and masts (Phase 2 B10)
	FGroundObstacleHit Hit;
	const UGroundObstacleSubsystem* Obstacles = GetWorld()->GetSubsystem<UGroundObstacleSubsystem>();
	// Moving vehicles and helicopters, as the pushback itself (Depart): one standing at the stand is part of the turnaround
	// (22-12-2026: counting those refused the operator's pushback whenever a GPU or belt loader stood beside the aircraft)
	if (!bStaticOnly && Obstacles && Obstacles->FindBlockingInSweep(Type, Poses, MarginCm, Self, Hit))
	{
		return FString::Printf(TEXT("%s is in the swept area of the pushback, %.0f m along it (its %s, %.0f m to spare)"), *Hit.What, Hit.Pose * 2.f, *Hit.Part, MarginCm / 100.f);
	}
	if (UGroundObstacleSubsystem::FindStaticInSweep(GetWorld(), Type, Poses, FMath::Min(MarginCm, 100.f), Self, Hit))
	{
		return FString::Printf(TEXT("its %s would touch %s, %.0f m along the pushback"), *Hit.Part, *Hit.What, Hit.Pose * 2.f);
	}
	if (bStaticOnly)
	{
		return FString();
	}
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Other = Cast<AATCAircraft>(Actor);
		if (!Other || Other == Self || Other->IsTakingOff() || (Other->IsLanding() && !Other->IsOnRunway()))
		{
			continue;
		}
		for (int32 Index = 0; Index < Poses.Num(); ++Index)
		{
			if (UTaxiNetworkSubsystem::Overlap(Type, Poses[Index], Other, MarginCm))
			{
				return FString::Printf(TEXT("%s (%s) is in the swept area of the pushback, %.0f m along it (wing %.0f m, length %.0f m, %.0f m to spare)"),
					*Other->Identity->Callsign.ToString(), Other->AircraftType ? *Other->AircraftType->ICAOType.ToString() : TEXT("?"), Index * 2.f,
					Type->WingspanM, Type->LengthM, MarginCm / 100.f);
			}
		}
	}
	return FString();
}

TArray<UAircraftTypeData*> ATrafficDirector::GetGateTypes(int32 Gate) const
{
	TArray<UAircraftTypeData*> Types;
	if (!TrafficMix || !Gates.IsValidIndex(Gate))
	{
		return Types;
	}
	// The same filter as PickType: its size, cargo or not, the widest wing between its neighbours
	const bool bWideBody = Gates[Gate].bWideBody;
	const bool bCargo = IsCargoGate(Gate);
	const float LargestSpanM = bWideBody ? GetLargestSpanM(Gate) : BIG_NUMBER;
	for (const FTrafficMixEntry& Entry : TrafficMix->Entries)
	{
		UAircraftTypeData* Type = Entry.Type.LoadSynchronous();
		if (Type && Entry.Weight > 0.f && (Type->AerodromeCode >= EAerodromeCode::E) == bWideBody && Type->IsFreighter() == bCargo
			&& (!bWideBody || Type->AerodromeCode < EAerodromeCode::F || Type->WingspanM <= LargestSpanM))
		{
			Types.AddUnique(Type);
		}
	}
	return Types;
}

int32 ATrafficDirector::FindGate(FGameplayTag Stand) const
{
	return Gates.IndexOfByPredicate([&Stand](const FTrafficGate& Gate) { return Gate.Stand == Stand; });
}

bool ATrafficDirector::IsGateTaken(int32 Gate) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const AStand* Stand = Traffic && Gates.IsValidIndex(Gate) ? Traffic->FindStand(Gates[Gate].Stand) : nullptr;
	if (!Stand || Stand->GetOccupant())
	{
		return true;
	}
	for (const TPair<FName, int32>& Pair : GateOf)
	{
		if (Pair.Value == Gate)
		{
			return true;
		}
	}
	return false;
}

// ---- Phase 3: runway modes, Training choice, transitions (B3, C1) ----

FRunwayChoiceInput ATrafficDirector::MakeChoiceInput() const
{
	FRunwayChoiceInput In;
	In.HeadingDeg = RunwayHeadings;
	const UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (Traffic)
	{
		In.WindFromDeg = Traffic->WindFromDeg;
		In.WindKt = Traffic->WindSpeedKt;
		In.Visibility = Traffic->Visibility;
		In.Lvp = Traffic->Lvp;
		In.Condition = Traffic->RunwayCondition;
		// The uniform daylight period: not from 15 minutes after sunset to 15 minutes before sunrise (the sun about 3 degrees down)
		In.bDaylight = !Traffic->SunElevationDeg.IsSet() || Traffic->SunElevationDeg.GetValue() > -3.f;
	}
	if (const UATCSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UATCSimClockSubsystem>() : nullptr)
	{
		const float Hour = ATCRunwayOps::LocalHour(Clock->GetSimTimeUTC());
		In.bNight = (Hour >= 23.f || Hour < 6.f) && CVarPeakHour.GetValueOnGameThread() <= 0;
	}
	In.bArrivalPeak = In.bDeparturePeak = GetWorld() && IsPeakHour();
	const UTaxiGraphData* Graph = GetWorld() ? UTaxiGraphData::ForWorld(GetWorld()) : nullptr;
	for (const FRunwayPreference& Row : GetDefault<UATCRunwayOpsSettings>()->Preferences)
	{
		for (const FString& Runway : { Row.L1, Row.L2, Row.S1, Row.S2 })
		{
			if (!Runway.IsEmpty() && (IsRunwayClosed(Runway) || (Graph && !FindGraphRunway(Graph, Runway))))
			{
				In.Unavailable.Add(Runway);
			}
		}
	}
	return In;
}

TArray<FString> ATrafficDirector::RunwaysOf(int32 Combination) const
{
	TArray<FString> Out;
	if (!RunwayCombinations.IsValidIndex(Combination))
	{
		return Out;
	}
	const FRunwayCombination& Of = RunwayCombinations[Combination];
	Out.Add(Of.Arrival);
	if (!Of.SecondArrival.IsEmpty())
	{
		Out.AddUnique(Of.SecondArrival);
	}
	for (const FString& Own : OwnDepartureRunways)
	{
		const FString* Swap = Of.Departures.Find(Own);
		Out.AddUnique(Swap ? *Swap : Own);
	}
	return Out;
}

bool ATrafficDirector::IsWithinWindLimits(int32 Combination, FString* OutWorst) const
{
	return ATCRunwayOps::WithinLimits(RunwaysOf(Combination), ChoiceInput, *GetDefault<UATCRunwayOpsSettings>(), OutWorst);
}

int32 ATrafficDirector::FindTrainingCombination(int32 Preference, bool bSecondArrival, bool bSecondDeparture) const
{
	int32 Fallback = INDEX_NONE;
	for (int32 Index = 0; Index < RunwayCombinations.Num(); ++Index)
	{
		const FRunwayCombination& Each = RunwayCombinations[Index];
		if (Each.Preference != Preference || !IsUsableCombination(Index))
		{
			continue;
		}
		if (Each.SecondArrival.IsEmpty() != bSecondArrival && Each.bSecondDeparture == bSecondDeparture)
		{
			return Index;
		}
		if (Each.SecondArrival.IsEmpty() && !Each.bSecondDeparture)
		{
			Fallback = Index;
		}
	}
	return Fallback;
}

int32 ATrafficDirector::ChooseTrainingCombination()
{
	const UATCRunwayOpsSettings& Settings = *GetDefault<UATCRunwayOpsSettings>();
	const TArray<FRunwayPreference>& Table = Settings.Preferences;
	const FRunwayChoice Best = ATCRunwayOps::ChooseTraining(Table, ChoiceInput, Settings);
	// The row in use (it may have been chosen by hand or in Showcase before): its waiting times start now
	const FRunwayCombination* Current = GetRunwayCombination();
	const int32 CurrentRow = Current ? Current->Preference : INDEX_NONE;
	if (Hold.Current != CurrentRow)
	{
		Hold = FRunwayHold();
		Hold.Current = CurrentRow;
		Hold.Since = Now();
	}
	const FRunwayChoice Still = Table.IsValidIndex(CurrentRow) ? ATCRunwayOps::Check(Table, CurrentRow, ChoiceInput, Settings) : FRunwayChoice();
	const FRunwayChoice Use = ATCRunwayOps::Stabilize(Table, Best, Still, Now(), Hold, Settings);
	RunwayChoiceWhy = Use.Why + (NightTableSetAside() ? TEXT("; night: the day table, Training peak chosen (Schiphol uses the night table, N1-N4)") : TEXT(""));
	bRunwaysRestricted = Use.Preference == INDEX_NONE || !Use.bWithinLimits;
	return Use.Preference == INDEX_NONE ? INDEX_NONE : FindTrainingCombination(Use.Preference, Use.bSecondArrival, Use.bSecondDeparture);
}

FString ATrafficDirector::GALandingInTheWay(const TArray<FString>& Runways, bool bDeparture) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		const AATCAircraft* Landing = Cast<AATCAircraft>(Actor);
		const FString Tag = Landing && Landing->IsLanding() && !Landing->IsGoingAround() && Landing->GetLandingRoute() && Landing->GetLandingToGoM() < 15000.f
			? Landing->GetLandingRoute()->RouteTag.ToString() : FString();
		const int32 Arr = Tag.Contains(TEXT(".GA.")) ? Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd) : INDEX_NONE;
		const FString Runway = Arr != INDEX_NONE ? Tag.Mid(Arr + 4) : FString();
		for (const FString& Mine : Runway.IsEmpty() ? TArray<FString>() : Runways)
		{
			if (Mine == Runway || Mine == OtherWay(Runway) || (bDeparture && Graph && DeparturePathToFinalM(Graph, Mine, Runway) < DeparturePathFinalSpacingM))
			{
				return Runway;
			}
		}
	}
	return FString();
}

bool ATrafficDirector::IsArrivalGapRequested(const FString& Runway, FString* OutWho) const
{
	const FString Other = OtherWay(Runway);
	for (const TPair<FString, float>& Pair : CrossingGapRequest)
	{
		if ((Pair.Key == Runway || Pair.Key == Other) && Now() - Pair.Value < 300.f)
		{
			if (OutWho)
			{
				*OutWho = FString::Printf(TEXT("a crossing waits for a gap on %s"), *Pair.Key);
			}
			return true;
		}
	}
	for (const TPair<FName, TPair<FString, float>>& Pair : GAGapRequests)
	{
		if ((Pair.Value.Key == Runway || Pair.Value.Key == Other) && Now() - Pair.Value.Value < 300.f)
		{
			if (OutWho)
			{
				*OutWho = FString::Printf(TEXT("%s waits for a gap on %s"), *Pair.Key.ToString(), *Pair.Value.Key);
			}
			return true;
		}
	}
	return false;
}

bool ATrafficDirector::NightTableSetAside() const
{
	const UATCSimClockSubsystem* Clock = GetWorld() ? GetWorld()->GetSubsystem<UATCSimClockSubsystem>() : nullptr;
	const float Hour = Clock ? ATCRunwayOps::LocalHour(Clock->GetSimTimeUTC()) : 12.f;
	return (Hour >= 23.f || Hour < 6.f) && CVarPeakHour.GetValueOnGameThread() > 0 && GetRunwayMode() == ERunwayMode::Training;
}

void ATrafficDirector::RerouteWindBlocked()
{
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	UTaxiNetworkSubsystem* Network = GetWorld()->GetSubsystem<UTaxiNetworkSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	const FRunwayCombination* Combination = GetRunwayCombination();
	if (!Traffic || !Network || !Graph || !Combination || (WindBlockedEnds.Num() == 0 && Reroutes.Num() == 0))
	{
		return;
	}
	// Where it may be given a new way: on its own (not pushed), on its way, not at or past a stop bar
	auto OnItsWay = [](const AATCAircraft* Aircraft)
	{
		const UTaxiControllerComponent* Taxi = Aircraft ? Aircraft->TaxiController.Get() : nullptr;
		return Taxi && Taxi->PlannedRoute && Aircraft->PushbackController->GetState() == EPushbackState::Completed
			&& !Aircraft->IsTakingOff() && Taxi->GetWaitingStopName().IsEmpty() && !Taxi->IsCrossingRunway() && !Taxi->IsPastHoldingPoint();
	};
	// Planned: taxis on over the new way once it stands still and the network knows the way
	for (auto It = Reroutes.CreateIterator(); It; ++It)
	{
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Traffic->FindAircraft(It.Key()));
		ATaxiRoute* Route = It.Value().Route.Get();
		const FString* Old = DepartingTo.Find(It.Key());
		if (!Aircraft || !Route || !Old || !WindBlockedEnds.Contains(*Old) || !OnItsWay(Aircraft))
		{
			// The wind allows its runway again, or it is gone: on as it was
			if (Route)
			{
				Route->Destroy();
			}
			// Its own hold only (live run p3_storm3: KLM375 was still braking for it when 09 came back and stood 14 minutes)
			if (Aircraft && Aircraft->TaxiController->IsHoldCommanded())
			{
				Aircraft->TaxiController->ContinueTaxi();
			}
			It.RemoveCurrent();
			continue;
		}
		if (Network->IsPending(Route) || Aircraft->Movement->Speed > 50.f)
		{
			continue;
		}
		// Nobody coming the other way over the first 700 m of the new way (as after a pushback; live run p3_storm3: TRA873
		// turned into the way of QTR945, which waited for it, and both stood for minutes). Else it waits, at most 60 s, then it
		// goes on as it was and waits at its holding point for the wind
		{
			const UAircraftTypeData* Type = Aircraft->AircraftType;
			FTaxiClaimRequest Ahead;
			Ahead.Route = Route;
			Ahead.LengthCm = Type ? Type->GetLengthCm() : 3950.f;
			Ahead.NoseOffsetCm = Type ? Type->GetNoseOffsetCm() : 2034.f;
			Ahead.HalfSpanCm = Type ? Type->GetHalfSpanCm() : 1790.f;
			const float Start = UAircraftMovementComponent::GetDistanceClosestTo(Route->Spline, Aircraft->GetActorLocation());
			Ahead.RearCm = Start - Ahead.LengthCm;
			Ahead.FrontCm = Start + Ahead.NoseOffsetCm + 70000.f;
			AActor* Blocker = nullptr;
			if (!Network->ReserveTwoWay(Aircraft, Ahead, Blocker))
			{
				Network->CancelReservations(Aircraft);   // nothing half reserved
				const AATCAircraft* Other = Cast<AATCAircraft>(Blocker);
				const FString Who = Other ? Other->Identity->Callsign.ToString() : GetNameSafe(Blocker);
				if (Now() - It.Value().Since > 60.f)
				{
					UE_LOG(LogATC, Display, TEXT("%s: %s keeps its way to %s: %s comes the other way on the new one (waits at its holding point for the wind)"),
						*GetName(), *It.Key().ToString(), **Old, *Who);
					Route->Destroy();
					if (Aircraft->TaxiController->IsHoldCommanded())
					{
						Aircraft->TaxiController->ContinueTaxi();
					}
					It.RemoveCurrent();
				}
				else if (!It.Value().bWaitLogged)
				{
					It.Value().bWaitLogged = true;
					UE_LOG(LogATC, Display, TEXT("%s: %s waits for its new way to %s: %s comes the other way"), *GetName(), *It.Key().ToString(), *It.Value().Runway, *Who);
				}
				continue;
			}
		}
		const FString From = *Old;
		if (Aircraft->TaxiController->StartTaxi(Route))
		{
			Aircraft->TaxiController->SetTemporaryRoute(Route);
			Aircraft->Identity->AssignedTaxiRoute = Route->RouteTag;
			DepartingTo.Add(It.Key(), It.Value().Runway);
			UE_LOG(LogATC, Display, TEXT("%s: %s taxis to runway %s instead of %s: %s is outside the wind limits (%.0f m)"), *GetName(), *It.Key().ToString(),
				*It.Value().Runway, *From, *From, Route->GetLength() / 100.f);
			OnNote.Broadcast(It.Key(), FString::Printf(TEXT("new route to runway %s: %s is outside the wind limits"), *It.Value().Runway, *From));
		}
		else
		{
			Route->Destroy();
			if (Aircraft->TaxiController->IsHoldCommanded())
			{
				Aircraft->TaxiController->ContinueTaxi();
			}
		}
		It.RemoveCurrent();
	}
	if (WindBlockedEnds.Num() == 0)
	{
		return;
	}
	// The departure runways in use the wind allows
	TArray<FString> Targets;
	for (const TPair<FString, FString>& Pair : Combination->Departures)
	{
		if (!Pair.Value.IsEmpty() && !WindBlockedEnds.Contains(Pair.Value) && !IsRunwayClosed(Pair.Value) && FindGraphRunway(Graph, Pair.Value))
		{
			Targets.AddUnique(Pair.Value);
		}
	}
	if (Targets.Num() == 0)
	{
		return;
	}
	const FTaxiGraphRunway* Landing = Traffic->LandingRunwayEnd.IsNone() ? nullptr : ATCTaxiPlanner::FindRunwayEnd(*Graph, Traffic->LandingRunwayEnd);
	for (const TPair<FName, FString>& Pair : DepartingTo)
	{
		AATCAircraft* Aircraft = Cast<AATCAircraft>(Traffic->FindAircraft(Pair.Key));
		if (!WindBlockedEnds.Contains(Pair.Value) || Reroutes.Contains(Pair.Key) || RerouteTried.Contains(Pair.Key) || !OnItsWay(Aircraft))
		{
			continue;
		}
		UTaxiControllerComponent* Taxi = Aircraft->TaxiController;
		const ATaxiRoute* OldRoute = Taxi->PlannedRoute;
		// Not while another waits for it (it would stop in that one's way): a little later
		bool bAwaited = false;
		for (AActor* OtherActor : Traffic->GetAllAircraft())
		{
			const AATCAircraft* Other = Cast<AATCAircraft>(OtherActor);
			bAwaited |= Other && Other != Aircraft && Other->TaxiController->GetTrafficAhead() == Aircraft;
		}
		if (bAwaited)
		{
			continue;
		}
		// Where it will stand after holding position (braking at 0.7 m/s2, 10 m more); not with a stop bar before that
		const float Speed = Aircraft->Movement->Speed;
		const float Here = UAircraftMovementComponent::GetDistanceClosestTo(OldRoute->Spline, Aircraft->GetActorLocation());
		const float There = FMath::Min(Here + FMath::Square(Speed) / (2.f * 70.f) + 1000.f, OldRoute->GetLength());
		bool bStopBar = false;
		for (const FTaxiStop& Stop : OldRoute->GetAllStops())
		{
			bStopBar |= Stop.bRequiresClearance && Stop.Distance > Here - 500.f && Stop.Distance < There + 5000.f;
		}
		if (bStopBar)
		{
			continue;
		}
		RerouteTried.Add(Pair.Key);
		const FVector From = OldRoute->GetLocationAt(There);
		const FVector2D Heading = FVector2D(OldRoute->Spline->GetDirectionAtDistanceAlongSpline(There, ESplineCoordinateSpace::World)).GetSafeNormal();
		FTaxiPlanRequest Request;
		Request.WingspanM = Taxi->AircraftType ? Taxi->AircraftType->WingspanM : 0.f;
		Request.LandingRunway = Landing ? Landing->Ref : NAME_None;
		ATaxiRoute* Best = nullptr;
		FString BestRunway;
		for (const FString& Target : Targets)
		{
			const FGameplayTag Tag = ForRunway(Aircraft->Identity->AssignedTaxiRoute, Target);
			const FTaxiPlan Plan = Tag.IsValid() ? ATCTaxiPlanner::PlanDeparture(*Graph, Request, From, Heading, FName(*Target)) : FTaxiPlan();
			FTaxiRouteSpec Spec;
			Spec.Tag = Tag;
			Spec.Type = Taxi->AircraftType;
			Spec.From = From;
			Spec.FromHeading = Heading;
			Spec.TakeoffEnd = FName(*Target);
			ATaxiRoute* Route = Plan.IsValid() ? ATCTaxiPlanner::SpawnRoute(GetWorld(), *Graph, Plan, Spec) : nullptr;
			if (Route && !ATCTaxiPlanner::CanTaxi(Route, Taxi->AircraftType, nullptr))
			{
				Route->Destroy();
				Route = nullptr;
			}
			if (Route && (!Best || Route->GetLength() < Best->GetLength()))
			{
				if (Best)
				{
					Best->Destroy();
				}
				Best = Route;
				BestRunway = Target;
			}
			else if (Route)
			{
				Route->Destroy();
			}
		}
		if (!Best)
		{
			UE_LOG(LogATC, Display, TEXT("%s: no way for %s from where it is to %s: it is held at its holding point for %s"), *GetName(), *Pair.Key.ToString(),
				*FString::Join(Targets, TEXT(" or ")), *Pair.Value);
			continue;
		}
		Taxi->HoldPosition();
		Reroutes.Add(Pair.Key, { Best, BestRunway, Now(), false });
		UE_LOG(LogATC, Display, TEXT("%s: %s holds position: a new route to runway %s (%s is outside the wind limits)"), *GetName(), *Pair.Key.ToString(), *BestRunway, *Pair.Value);
	}
}

FString ATrafficDirector::GetTransitionStatus() const
{
	TArray<FString> Parts;
	const FRunwayCombination* Combination = GetRunwayCombination();
	if (Combination && Combination->Arrival != ArrivalRunway)
	{
		Parts.Add(!HeldBy.IsNone() ? FString::Printf(TEXT("landings stay on %s until %s has left %s"), *ArrivalRunway, *HeldBy.ToString(), *OtherWay(Combination->Arrival))
			: FString::Printf(TEXT("landings move to %s"), *Combination->Arrival));
	}
	if (Combination && !Combination->SecondArrival.IsEmpty() && Combination->SecondArrival != SecondArrivalRunway)
	{
		Parts.Add(FString::Printf(TEXT("second landing runway %s waits for departures the other way"), *Combination->SecondArrival));
	}
	// Aircraft still finishing on runways the combination does not use any more: they keep theirs, nothing new goes there
	const TArray<FString> InUse = RunwaysOf(RunwayCombination);
	TMap<FString, int32> Arrivals, Departures;
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (AActor* Actor : Traffic && Combination ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		const FString Tag = Aircraft && Aircraft->IsLanding() && !Aircraft->IsGoingAround() && Aircraft->GetLandingRoute() ? Aircraft->GetLandingRoute()->RouteTag.ToString() : FString();
		const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Arr != INDEX_NONE && !InUse.Contains(Tag.Mid(Arr + 4)))
		{
			++Arrivals.FindOrAdd(Tag.Mid(Arr + 4));
		}
	}
	for (const TPair<FName, FString>& Pair : Combination ? DepartingTo : TMap<FName, FString>())
	{
		if (!InUse.Contains(Pair.Value))
		{
			++Departures.FindOrAdd(Pair.Value);
		}
	}
	for (const TPair<FString, int32>& Pair : Arrivals)
	{
		Parts.Add(FString::Printf(TEXT("%d landing%s still on %s"), Pair.Value, Pair.Value == 1 ? TEXT("") : TEXT("s"), *Pair.Key));
	}
	for (const TPair<FString, int32>& Pair : Departures)
	{
		// Phase 3: one for a runway outside the wind limits waits at its holding point (it is not given another runway)
		Parts.Add(WindBlockedEnds.Contains(Pair.Key)
			? FString::Printf(TEXT("%d departure%s for %s held: outside the wind limits (those still on their way get a route to a runway in use; one at its stop bar waits until the wind allows it)"), Pair.Value, Pair.Value == 1 ? TEXT("") : TEXT("s"), *Pair.Key)
			: FString::Printf(TEXT("%d departure%s still for %s"), Pair.Value, Pair.Value == 1 ? TEXT("") : TEXT("s"), *Pair.Key));
	}
	return Parts.Num() == 0 ? FString(TEXT("stable")) : FString::Join(Parts, TEXT("; "));
}

bool ATrafficDirector::IsInTransition() const
{
	return GetTransitionStatus() != TEXT("stable");
}

FString ATrafficDirector::GetQueues(int32* OutArrivals, int32* OutDepartures) const
{
	TMap<FString, int32> Arrivals, Departures;
	int32 ArrivalCount = 0, DepartureCount = 0;
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	for (AActor* Actor : Traffic ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		const FString Tag = Aircraft && Aircraft->IsLanding() && !Aircraft->IsOnRunway() && !Aircraft->IsGoingAround() && Aircraft->GetLandingRoute()
			? Aircraft->GetLandingRoute()->RouteTag.ToString() : FString();
		const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (Arr != INDEX_NONE)
		{
			++Arrivals.FindOrAdd(Tag.Mid(Arr + 4));
			++ArrivalCount;
		}
	}
	for (const TPair<FName, FString>& Pair : DepartingTo)
	{
		++Departures.FindOrAdd(Pair.Value);
		++DepartureCount;
	}
	auto Text = [](const TMap<FString, int32>& Of)
	{
		FString Out;
		for (const TPair<FString, int32>& Pair : Of)
		{
			Out += FString::Printf(TEXT("%s%s %d"), Out.IsEmpty() ? TEXT("") : TEXT(", "), *Pair.Key, Pair.Value);
		}
		return Out.IsEmpty() ? FString(TEXT("none")) : Out;
	};
	if (OutArrivals)
	{
		*OutArrivals = ArrivalCount;
	}
	if (OutDepartures)
	{
		*OutDepartures = DepartureCount;
	}
	return FString::Printf(TEXT("on final: %s; departures: %s"), *Text(Arrivals), *Text(Departures));
}

FString ATrafficDirector::CombinationWarning(const FString& Name) const
{
	const int32 Index = RunwayCombinations.IndexOfByPredicate([&Name](const FRunwayCombination& Each) { return Each.Name.Equals(Name, ESearchCase::IgnoreCase); });
	if (Index == INDEX_NONE)
	{
		return FString();
	}
	FString Warning;
	if (RunwayCombinations[Index].bDemo)
	{
		Warning = TEXT("DEMONSTRATION ONLY, not a verified standard Schiphol configuration: 18R and 36C land in opposite directions, and departures from 18L and 24 ")
			TEXT("fly towards the 36C final, so they wait while a 36C landing is on final (fewer departures). Safer: Training, preference 2 (land 18R + 18C, depart 24 + 18L).");
	}
	for (const FString& Runway : { RunwayCombinations[Index].Arrival, RunwayCombinations[Index].SecondArrival })
	{
		const FRunwayWind Wind = Runway.IsEmpty() ? FRunwayWind() : ATCRunwayOps::WindOn(ATCRunwayOps::HeadingOf(ChoiceInput, Runway), ChoiceInput.WindFromDeg, ChoiceInput.WindKt);
		if (Wind.TailKt >= 0.5f)
		{
			Warning += FString::Printf(TEXT(" %s has %.0f kt tailwind."), *Runway, Wind.TailKt);
		}
	}
	return Warning.TrimStart();
}

float ATrafficDirector::DeparturePathToFinalM(const UTaxiGraphData* Graph, const FString& DepartureRunway, const FString& ArrivalRunway)
{
	// The climb-out: 10 km on from the far end of the departure runway; the final: 15 km before the landing runway's threshold
	const FTaxiGraphRunway* Out = Graph ? FindGraphRunway(Graph, DepartureRunway) : nullptr;
	const FTaxiGraphRunway* In = Graph ? FindGraphRunway(Graph, ArrivalRunway) : nullptr;
	if (!Out || !In || DepartureRunway == ArrivalRunway || OtherWay(DepartureRunway) == ArrivalRunway)
	{
		return BIG_NUMBER;
	}
	const bool bOutA = Out->EndA.ToString() == DepartureRunway;
	const FVector From(FVector2D(bOutA ? Out->B : Out->A), 0.0);
	const FVector OutDir = (From - FVector(FVector2D(bOutA ? Out->A : Out->B), 0.0)).GetSafeNormal();
	const bool bInA = In->EndA.ToString() == ArrivalRunway;
	const FVector Threshold(FVector2D(bInA ? In->A : In->B), 0.0);
	const FVector InDir = (FVector(FVector2D(bInA ? In->B : In->A), 0.0) - Threshold).GetSafeNormal();
	FVector P1, P2;
	FMath::SegmentDistToSegmentSafe(From, From + OutDir * 1000000.0, Threshold - InDir * 1500000.0, Threshold, P1, P2);
	return float(FVector::Dist(P1, P2) / 100.0);
}

FString ATrafficDirector::OppositeApproachConflict(const FString& DepartureRunway) const
{
	const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	const UTaxiGraphData* Graph = UTaxiGraphData::ForWorld(GetWorld());
	for (AActor* Actor : Traffic && Graph ? Traffic->GetAllAircraft() : TArray<AActor*>())
	{
		const AATCAircraft* Landing = Cast<AATCAircraft>(Actor);
		if (!Landing || !Landing->IsLanding() || Landing->IsOnRunway() || Landing->IsGoingAround() || !Landing->GetLandingRoute() || Landing->GetLandingToGoM() > 15000.f)
		{
			continue;
		}
		const FString Tag = Landing->GetLandingRoute()->RouteTag.ToString();
		const int32 Arr = Tag.Find(TEXT(".Arr"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const FString Runway = Arr != INDEX_NONE ? Tag.Mid(Arr + 4) : FString();
		const float Apart = Runway.IsEmpty() ? BIG_NUMBER : DeparturePathToFinalM(Graph, DepartureRunway, Runway);
		if (Apart < DeparturePathFinalSpacingM)
		{
			// No distance to go in the text: the wait is logged once per reason
			return FString::Printf(TEXT("%s is on the %s final: the climb-out from %s comes within %.1f km of that final"),
				*Landing->Identity->Callsign.ToString(), *Runway, *DepartureRunway, Apart / 1000.f);
		}
	}
	return FString();
}
