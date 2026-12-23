#include "TaxiNetworkSubsystem.h"
#include "ProfilingDebugging/CsvProfiler.h"
#include "AircraftCommands.h"
#include "AircraftMovementComponent.h"
#include "AircraftTypeData.h"
#include "ATCAircraft.h"
#include "ATCSimSettings.h"
#include "ATCUnits.h"
#include "TaxiRoute.h"
#include "TrafficSubsystem.h"
#include "Components/SplineComponent.h"
#include "DrawDebugHelpers.h"
#include "Engine/World.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/IConsoleManager.h"

namespace
{
	/** Distance between samples along a route. */
	constexpr float TrackStepCm = 500.f;

	/** Samples before the start and past the end of every route: noses and tails stick out that far (80 m). */
	constexpr int32 OutsideSamples = 16;

	/** Two routes this close and in line use the same piece of taxiway. */
	constexpr float CoincideCm = 400.f;

	/**
	 * Another route this close running the other way makes a two-way stretch: the same taxiway (within 25 degrees), or a
	 * parallel one (within 10 degrees) so close that two wide-bodies could not pass (wingspan 80 m plus clearance). Who
	 * actually conflicts depends on their size. Taxiways that only come together at a junction are crossings instead.
	 */
	constexpr float TwoWayRadiusCm = 9000.f;
	constexpr float SameLaneDot = -0.9f;
	constexpr float ParallelDot = -0.985f;

	/** In opposite directions on the same piece of taxiway claims stay this far apart: their lengths already hold the bodies. */
	constexpr float LaneGapCm = 1000.f;

	/**
	 * Another route this close at an angle makes a crossing or a junction, where nobody stops: the widest wings (an A380)
	 * plus the wingtip clearance, like the holding position of a code F taxiway.
	 */
	constexpr float CrossingRadiusCm = 5000.f;

	/** The claim reaches this far behind the tail. */
	constexpr float TailMarginCm = 1000.f;

	/**
	 * Before a two-way stretch an aircraft waits this far back (100 m): one that leaves the stretch on that side then
	 * still fits in between, even an A380. A stop that needs a clearance shortens it (the runway is the controller's).
	 */
	constexpr int32 ApproachSamples = 20;

	/** Short gaps in a two-way stretch or a crossing (a corner where the two directions do not quite line up) are bridged. */
	constexpr int32 TwoWayBridgeSamples = 10;
	constexpr int32 CrossingBridgeSamples = 2;


	constexpr float GridCm = 1000.f;
	constexpr float CoarseCm = 3000.f;
	constexpr float HeldCellCm = 2500.f;

	/** Lane choice in seconds of taxi time: per aircraft coming the other way, per aircraft ahead, for the right-hand lane. */
	constexpr float OpposingSeconds = 240.f;
	constexpr float AheadSeconds = 40.f;
	constexpr float KeepRightSeconds = 90.f;
	constexpr float LaneSpeedCms = 800.f;

	/** Waiting this long in a circle of aircraft that wait for each other is a deadlock. */
	constexpr float DeadlockSeconds = 60.f;
	constexpr float BackOffSeconds = 30.f;

	FIntPoint CellOf(const FVector& Location, float Size)
	{
		return FIntPoint(FMath::FloorToInt(Location.X / Size), FMath::FloorToInt(Location.Y / Size));
	}

	/** Can a grid cell hold a point within Radius of Location (1 cm to spare)? Cells out of reach need not be searched. */
	/** Scratch per sample kept between routes added during play: to Num entries, the new ones Value (the others are clean already). */
	template <typename T>
	void SizeScratch(TArray<T>& Array, int32 Num, T Value)
	{
		const int32 Had = FMath::Min(Array.Num(), Num);
		if (Array.Max() < Num)
		{
			Array.Reserve(Num + 32768);   // room for the next ones
		}
		Array.SetNumUninitialized(Num, EAllowShrinking::No);
		for (int32 Index = Had; Index < Num; ++Index)
		{
			Array[Index] = Value;
		}
	}

	bool CellInReach(const FVector& Location, const FIntPoint& Cell, float Size, float Radius)
	{
		const double GapX = FMath::Max3(0.0, Cell.X * double(Size) - Location.X, Location.X - (Cell.X + 1) * double(Size));
		const double GapY = FMath::Max3(0.0, Cell.Y * double(Size) - Location.Y, Location.Y - (Cell.Y + 1) * double(Size));
		return GapX * GapX + GapY * GapY <= (Radius + 1.0) * (Radius + 1.0);
	}
}

static TAutoConsoleVariable<float> CVarNetworkAddMs(TEXT("atc.NetworkAddMs"), 1.5f,
	TEXT("Milliseconds per frame the taxi network spends on learning a route added during play (a planned route). 0 = all at once."));

bool UTaxiNetworkSubsystem::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UTaxiNetworkSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UTaxiNetworkSubsystem, STATGROUP_Tickables);
}

void UTaxiNetworkSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	MonitorTimer -= DeltaTime;
	if (MonitorTimer <= 0.f)
	{
		MonitorTimer = 0.25f;
		CheckOverlaps();
	}
	DeadlockTimer -= DeltaTime;
	if (DeadlockTimer <= 0.f)
	{
		DeadlockTimer = 2.f;
		CheckDeadlocks();
	}
	if (bDrawClaims)
	{
		DrawClaims();
	}
	if (!bDirty && (Job.IsValid() || PendingAdds.Num() > 0))
	{
		const float Ms = CVarNetworkAddMs.GetValueOnGameThread();
		StepAdds(Ms > 0.f ? Ms / 1000.0 : -1.0);
	}
}

float UTaxiNetworkSubsystem::GetNow() const
{
	return GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
}

int32 UTaxiNetworkSubsystem::FindTrack(const ATaxiRoute* Route) const
{
	const int32* Index = Route ? TrackOf.Find(Route) : nullptr;
	return Index ? *Index : INDEX_NONE;
}

int32 UTaxiNetworkSubsystem::LocalSample(const FTrack& Track, float Cm) const
{
	// Clamped as a float first: BIG_NUMBER (no limit) does not fit in an integer
	return FMath::Clamp(FMath::FloorToInt(FMath::Clamp(Cm / TrackStepCm, -1.e6f, 1.e6f)) + OutsideSamples, 0, Track.Num - 1);
}

float UTaxiNetworkSubsystem::SampleCm(int32 Local) const
{
	return (Local - OutsideSamples) * TrackStepCm;
}

int32 UTaxiNetworkSubsystem::Relation(int32 Sample, int32 Track) const
{
	for (int32 Entry = CoincidentStart[Sample]; Entry < CoincidentStart[Sample + 1]; ++Entry)
	{
		if (Coincident[Entry].Track == Track)
		{
			return Coincident[Entry].bOpposite ? 1 : 0;
		}
	}
	if (const TArray<FCoincident, TInlineAllocator<2>>* Extra = ExtraCoincident.Find(Sample))
	{
		for (const FCoincident& Entry : *Extra)
		{
			if (Entry.Track == Track)
			{
				return Entry.bOpposite ? 1 : 0;
			}
		}
	}
	return -1;
}

UTaxiNetworkSubsystem::FAddedTrack UTaxiNetworkSubsystem::FindTouched(int32 TrackIndex) const
{
	const FTrack& Track = Tracks[TrackIndex];
	const float CrossCos = FMath::Cos(FMath::DegreesToRadians(10.f));
	const int32 Range = FMath::CeilToInt(TwoWayRadiusCm / CoarseCm);
	FAddedTrack Touched;
	TBitArray<> InKnown(false, Samples.Num());
	TBitArray<> InCrossed(false, Samples.Num());
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		const int32 Index = Track.First + Local;
		const FSample& Mine = Samples[Index];
		const FIntPoint Center = CellOf(Mine.Location, CoarseCm);
		for (int32 X = -Range; X <= Range; ++X)
		{
			for (int32 Y = -Range; Y <= Range; ++Y)
			{
				const TArray<int32>* Cell = CellInReach(Mine.Location, Center + FIntPoint(X, Y), CoarseCm, TwoWayRadiusCm) ? CoarseGrid.Find(Center + FIntPoint(X, Y)) : nullptr;
				if (!Cell)
				{
					continue;
				}
				for (const int32 Other : *Cell)
				{
					const int32 OtherTrack = SampleTrack[Other];
					const float DistanceSquared = FVector::DistSquared2D(Mine.Location, Samples[Other].Location);
					if (OtherTrack == TrackIndex || Tracks[OtherTrack].bGone || DistanceSquared > TwoWayRadiusCm * TwoWayRadiusCm)
					{
						continue;
					}
					// A pair the other way or the same piece of taxiway (the full build's rules; both work both ways round)
					const float Dot = Mine.Direction | Samples[Other].Direction;
					const bool bClose = DistanceSquared < CoincideCm * CoincideCm;
					if (!InKnown[Other] && (Dot <= (bClose ? SameLaneDot : ParallelDot) || (DistanceSquared <= CoincideCm * CoincideCm && FMath::Abs(Dot) >= 0.9f)))
					{
						InKnown[Other] = true;
						Touched.Known.Add(Other);
					}
					// It crosses that sample where that route does not run through it here
					if (!InCrossed[Other] && DistanceSquared < CrossingRadiusCm * CrossingRadiusCm && FMath::Abs(Dot) < CrossCos && Relation(Index, OtherTrack) < 0)
					{
						InCrossed[Other] = true;
						Touched.Crossed.Add(Other);
					}
				}
			}
		}
	}
	return Touched;
}

bool UTaxiNetworkSubsystem::CrossedByBase(int32 Sample, int32 Without) const
{
	const FSample& Mine = Samples[Sample];
	const int32 MyTrack = SampleTrack[Sample];
	const float CrossCos = FMath::Cos(FMath::DegreesToRadians(10.f));
	const int32 Range = FMath::CeilToInt(CrossingRadiusCm / CoarseCm);
	const FIntPoint Center = CellOf(Mine.Location, CoarseCm);
	for (int32 X = -Range; X <= Range; ++X)
	{
		for (int32 Y = -Range; Y <= Range; ++Y)
		{
			const TArray<int32>* Cell = CellInReach(Mine.Location, Center + FIntPoint(X, Y), CoarseCm, CrossingRadiusCm) ? CoarseGrid.Find(Center + FIntPoint(X, Y)) : nullptr;
			if (!Cell)
			{
				continue;
			}
			for (const int32 Other : *Cell)
			{
				const int32 OtherTrack = SampleTrack[Other];
				if (OtherTrack != MyTrack && OtherTrack != Without && !Tracks[OtherTrack].bAdded && !Tracks[OtherTrack].bGone
					&& FVector::DistSquared2D(Mine.Location, Samples[Other].Location) < CrossingRadiusCm * CrossingRadiusCm
					&& FMath::Abs(Mine.Direction | Samples[Other].Direction) < CrossCos && Relation(Other, MyTrack) < 0)
				{
					return true;
				}
			}
		}
	}
	return false;
}

static TAutoConsoleVariable<int32> CVarLogTwoWay(TEXT("atc.LogTwoWay"), 0,
	TEXT("1: log every two-way stretch an aircraft locks or reserves (route, metres, which routes run the other way there)."));

void UTaxiNetworkSubsystem::LogTwoWay(const FClaim& Claim, const TCHAR* What, int32 Track, int32 TwoWay) const
{
	if (!CVarLogTwoWay.GetValueOnGameThread() || !Tracks.IsValidIndex(Track) || !TwoWays.IsValidIndex(TwoWay))
	{
		return;
	}
	const FStretch& Stretch = TwoWays[TwoWay];
	TSet<FString> Opposite;
	for (const FOppositePair& Pair : Stretch.Pairs)
	{
		if (const ATaxiRoute* Other = Tracks.IsValidIndex(Pair.OtherTrack) ? Tracks[Pair.OtherTrack].Route.Get() : nullptr)
		{
			Opposite.Add(Other->RouteTag.ToString().Replace(TEXT("Route.EHAM."), TEXT("")));
		}
	}
	const ATaxiRoute* Route = Tracks[Track].Route.Get();
	UE_LOG(LogATC, Display, TEXT("TwoWay: %s %s #%d of %s (%.0f-%.0f m), claim %.0f-%.0f m; other way: %s"), *NameOf(TObjectKey<AActor>(Claim.Aircraft.Get())), What,
		TwoWay, Route ? *Route->RouteTag.ToString() : TEXT("?"), SampleCm(Stretch.First) / 100.f, SampleCm(Stretch.Last) / 100.f,
		Tracks.IsValidIndex(Claim.Track) ? SampleCm(Claim.First) / 100.f : -1.f, Tracks.IsValidIndex(Claim.Track) ? SampleCm(Claim.Last) / 100.f : -1.f,
		*FString::Join(Opposite.Array(), TEXT(" ")));
}

FString UTaxiNetworkSubsystem::NameOf(const TObjectKey<AActor>& Key) const
{
	const AActor* Actor = Key.ResolveObjectPtr();
	if (!Actor)
	{
		return TEXT("(gone)");
	}
	return Actor->Implements<UAircraftInfo>() ? IAircraftInfo::Execute_GetCallsign(Actor).ToString() : Actor->GetName();
}

void UTaxiNetworkSubsystem::EnsureBuilt(const ATaxiRoute* Needed)
{
	if (bDirty)
	{
		Build();
		return;
	}
	// Asked about a route it is still learning: learn it now (and the ones in line before it)
	if (Needed && IsPending(Needed))
	{
		FinishAdds(Needed);
	}
}

void UTaxiNetworkSubsystem::AddRoute(ATaxiRoute* Route)
{
	// Not built yet (or to be built again): the build takes it along. Otherwise learnt a little per frame from the next
	// frame on (its spline may still get its points in this one), or at once when somebody asks about it
	if (Route && !bDirty && !IsPending(Route) && !TrackOf.Contains(Route))
	{
		PendingAdds.Add(Route);
	}
}

void UTaxiNetworkSubsystem::Build()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_NetworkBuild);
	const double StartSeconds = FPlatformTime::Seconds();

	// Claims survive a rebuild as stretches of their route
	struct FKept
	{
		TObjectKey<AActor> Key;
		FClaim Claim;
		TWeakObjectPtr<ATaxiRoute> Route;
		float FromCm = 0.f;
		float ToCm = 0.f;
		/** The two-way stretches it reserved ahead, as route and distance: a build must not give them away (09-12-2026: after
		 * eight builds in a row, a departure's reservation was gone, an arrival took the stretch from the other end and the
		 * two stood nose to nose for 50 minutes) */
		TArray<TPair<TWeakObjectPtr<ATaxiRoute>, float>, TInlineAllocator<2>> ReservedAt;
	};
	TArray<FKept> Kept;
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		FKept& Entry = Kept.Add_GetRef({ Pair.Key, Pair.Value });
		if (Tracks.IsValidIndex(Pair.Value.Track) && Pair.Value.Last >= Pair.Value.First)
		{
			Entry.Route = Tracks[Pair.Value.Track].Route;
			Entry.FromCm = SampleCm(Pair.Value.First);
			Entry.ToCm = SampleCm(Pair.Value.Last);
		}
		for (const FClaim::FReserved& Ahead : Pair.Value.Reserved)
		{
			if (Tracks.IsValidIndex(Ahead.Track) && Tracks[Ahead.Track].Route.IsValid())
			{
				Entry.ReservedAt.Add({ Tracks[Ahead.Track].Route, SampleCm(Ahead.From) });
			}
		}
	}
	Samples.Reset();
	SampleTrack.Reset();
	SampleFlags.Reset();
	CoincidentStart.Reset();
	Coincident.Reset();
	Tracks.Reset();
	TwoWays.Reset();
	Crossings.Reset();
	TrackOf.Reset();
	SampleGrid.Reset();
	HeldGrid.Reset();
	Claims.Reset();
	SideCache.Reset();
	ExtraCoincident.Reset();
	PairsOf.Reset();
	BaseCrossing.Reset();
	AddedCrossings.Reset();
	AddedTracks.Reset();
	PendingAdds.Reset();
	Job.Reset();
	CoarseGrid.Reset();
	TwoWaySamples = 0;
	CrossingSamples = 0;
	ClearanceCm = GetDefault<UATCSimSettings>()->WingtipClearanceM * ATCUnits::MetersToCm;
	HeadStartSeconds = GetDefault<UATCSimSettings>()->LandingHeadStartSeconds;
	bDirty = false;

	// Every route sampled every 5 m, also a little before its start and past its end
	UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>();
	TArray<ATaxiRoute*> Routes = Traffic ? Traffic->GetAllRoutes() : TArray<ATaxiRoute*>();
	Routes.Sort([](const ATaxiRoute& A, const ATaxiRoute& B) { return A.GetName() < B.GetName(); });
	for (ATaxiRoute* Route : Routes)
	{
		const float Length = Route->GetLength();
		if (Length < TrackStepCm)
		{
			continue;
		}
		const int32 TrackIndex = Tracks.Num();
		FTrack& Track = Tracks.AddDefaulted_GetRef();
		Track.Route = Route;
		Track.First = Samples.Num();
		Track.Num = 2 * OutsideSamples + FMath::FloorToInt(Length / TrackStepCm) + 1;
		TrackOf.Add(Route, TrackIndex);
		for (int32 Local = 0; Local < Track.Num; ++Local)
		{
			const float Cm = SampleCm(Local);
			FSample& Sample = Samples.AddDefaulted_GetRef();
			Sample.Location = Route->GetLocationAt(Cm);
			// From two points: the spline tangent at the very first point of a route can be zero
			Sample.Direction = (Route->GetLocationAt(Cm + 100.f) - Route->GetLocationAt(Cm - 100.f)).GetSafeNormal2D();
			SampleTrack.Add(TrackIndex);
			SampleGrid.FindOrAdd(CellOf(Sample.Location, GridCm)).Add(Samples.Num() - 1);
		}
	}

	// Which other routes pass through each sample, and which way: one entry per route, its closest sample
	CoincidentStart.SetNumUninitialized(Samples.Num() + 1);
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		CoincidentStart[Index] = Coincident.Num();
		const FSample& Mine = Samples[Index];
		const int32 MyTrack = SampleTrack[Index];
		const int32 Begin = Coincident.Num();
		const FIntPoint Center = CellOf(Mine.Location, GridCm);
		for (int32 X = -1; X <= 1; ++X)
		{
			for (int32 Y = -1; Y <= 1; ++Y)
			{
				const TArray<int32>* Cell = SampleGrid.Find(Center + FIntPoint(X, Y));
				for (int32 Other : Cell ? *Cell : TArray<int32>())
				{
					const int32 OtherTrack = SampleTrack[Other];
					const float Dot = Mine.Direction | Samples[Other].Direction;
					const float DistanceSquared = FVector::DistSquared2D(Mine.Location, Samples[Other].Location);
					if (OtherTrack == MyTrack || DistanceSquared > CoincideCm * CoincideCm || FMath::Abs(Dot) < 0.9f)
					{
						continue;
					}
					const int32 Local = Other - Tracks[OtherTrack].First;
					int32 Existing = INDEX_NONE;
					for (int32 Entry = Begin; Entry < Coincident.Num(); ++Entry)
					{
						Existing = Coincident[Entry].Track == OtherTrack ? Entry : Existing;
					}
					if (Existing == INDEX_NONE)
					{
						Coincident.Add({ OtherTrack, Local, Dot < 0.f });
					}
					else if (DistanceSquared < FVector::DistSquared2D(Mine.Location, Samples[Tracks[OtherTrack].First + Coincident[Existing].Local].Location))
					{
						Coincident[Existing].Local = Local;
						Coincident[Existing].bOpposite = Dot < 0.f;
					}
				}
			}
		}
	}
	CoincidentStart[Samples.Num()] = Coincident.Num();

	// Two-way: another route close by the other way. Crossing: another taxiway at an angle within 50 m. (Until 23-12-2026
	// cells were skipped by the directions passing through them, 22.5 degrees each: that left out some pairs and crossings
	// that a route added during play does find, so the network differed with how it was made. Builds are rare now)
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		CoarseGrid.FindOrAdd(CellOf(Samples[Index].Location, CoarseCm)).Add(Index);
	}
	TArray<uint8> Flags;
	Flags.SetNumZeroed(Samples.Num());
	const float CrossCos = FMath::Cos(FMath::DegreesToRadians(10.f));
	auto Find = [&](int32 Index, float Radius, TFunctionRef<bool(int32)> Accept)
	{
		const int32 Range = FMath::CeilToInt(Radius / CoarseCm);
		const FIntPoint Center = CellOf(Samples[Index].Location, CoarseCm);
		for (int32 X = -Range; X <= Range; ++X)
		{
			for (int32 Y = -Range; Y <= Range; ++Y)
			{
				const TArray<int32>* Cell = CoarseGrid.Find(Center + FIntPoint(X, Y));
				if (!Cell)
				{
					continue;
				}
				for (int32 Other : *Cell)
				{
					if (SampleTrack[Other] != SampleTrack[Index] && FVector::DistSquared2D(Samples[Index].Location, Samples[Other].Location) < Radius * Radius
						&& Accept(Other))
					{
						return true;
					}
				}
			}
		}
		return false;
	};
	// Per two-way sample the nearest sample of every route that runs the other way close by
	PairsOf.SetNum(Samples.Num());
	const int32 TwoWayRange = FMath::CeilToInt(TwoWayRadiusCm / CoarseCm);
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		const FSample& Mine = Samples[Index];
		const int32 MyTrack = SampleTrack[Index];
		const FIntPoint Center = CellOf(Mine.Location, CoarseCm);
		TArray<FOppositePair>& Pairs = PairsOf[Index];
		TArray<float, TInlineAllocator<8>> PairDistance;
		for (int32 X = -TwoWayRange; X <= TwoWayRange; ++X)
		{
			for (int32 Y = -TwoWayRange; Y <= TwoWayRange; ++Y)
			{
				const TArray<int32>* Cell = CoarseGrid.Find(Center + FIntPoint(X, Y));
				if (!Cell)
				{
					continue;
				}
				for (int32 Other : *Cell)
				{
					const float DistanceSquared = FVector::DistSquared2D(Mine.Location, Samples[Other].Location);
					const float Dot = Mine.Direction | Samples[Other].Direction;
					if (SampleTrack[Other] == MyTrack || DistanceSquared > TwoWayRadiusCm * TwoWayRadiusCm
						|| Dot > (DistanceSquared < CoincideCm * CoincideCm ? SameLaneDot : ParallelDot))
					{
						continue;
					}
					const int32 Existing = Pairs.IndexOfByPredicate([&](const FOppositePair& Pair) { return Pair.OtherTrack == SampleTrack[Other]; });
					if (Existing == INDEX_NONE)
					{
						Pairs.Add({ Index - Tracks[MyTrack].First, SampleTrack[Other], Other - Tracks[SampleTrack[Other]].First });
						PairDistance.Add(DistanceSquared);
					}
					else if (DistanceSquared < PairDistance[Existing])
					{
						Pairs[Existing].OtherLocal = Other - Tracks[SampleTrack[Other]].First;
						PairDistance[Existing] = DistanceSquared;
					}
				}
			}
		}
		// Another taxiway at more than 10 degrees: a crossing, or a junction where two come together. A route that bends
		// away from this one where it still runs through it is a shared curve, not a crossing
		const bool bCrossing = Find(Index, CrossingRadiusCm,
			[&](int32 Other) { return FMath::Abs(Mine.Direction | Samples[Other].Direction) < CrossCos && Relation(Other, MyTrack) < 0; });
		Flags[Index] = (Pairs.Num() > 0 ? 1 : 0) | (bCrossing ? 2 : 0);
	}
	SampleFlags = Flags;
	BaseCrossing.SetNumZeroed(Samples.Num());
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		BaseCrossing[Index] = (Flags[Index] & 2) ? 1 : 0;
	}
	AddedCrossings.SetNumZeroed(Samples.Num());
	CountFlags();

	// Room for routes added during play (AddRoute), so adding one does not move these (megabytes at a big airport)
	const int32 Room = Samples.Num() + 32768;
	Samples.Reserve(Room);
	SampleTrack.Reserve(Room);
	SampleFlags.Reserve(Room);
	BaseCrossing.Reserve(Room);
	AddedCrossings.Reserve(Room);
	PairsOf.Reserve(Room);
	CoincidentStart.Reserve(Room + 1);

	// Per track its two-way stretches and crossings, short gaps bridged
	for (int32 TrackIndex = 0; TrackIndex < Tracks.Num(); ++TrackIndex)
	{
		CollectStretches(TrackIndex);
	}

	// The claims back, on the new samples of their routes
	for (const FKept& Entry : Kept)
	{
		FClaim Claim = Entry.Claim;
		Claim.Track = FindTrack(Entry.Route.Get());
		Claim.First = Claim.Track != INDEX_NONE ? LocalSample(Tracks[Claim.Track], Entry.FromCm) : 0;
		Claim.Last = Claim.Track != INDEX_NONE ? LocalSample(Tracks[Claim.Track], Entry.ToCm) : -1;
		Claim.WaitingSince = -1.f;
		Claim.WantedTrack = INDEX_NONE;
		Claim.WantedTwoWay = INDEX_NONE;
		Claim.Locks.Reset();
		Claim.Reserved.Reset();
		FClaim& Restored = Claims.Add(Entry.Key, Claim);
		for (int32 Local = Restored.First; Restored.Track != INDEX_NONE && Local <= Restored.Last; ++Local)
		{
			Hold(Entry.Key, Tracks[Restored.Track].First + Local);
		}
		LockUnder(Restored, Restored.First, Restored.Last);
		// Its reservations ahead again, on the stretches of the new build at the same place (a few samples on: a stretch may
		// begin a little later now)
		for (const TPair<TWeakObjectPtr<ATaxiRoute>, float>& At : Entry.ReservedAt)
		{
			const int32 TrackIndex = FindTrack(At.Key.Get());
			if (TrackIndex == INDEX_NONE)
			{
				continue;
			}
			const FTrack& Track = Tracks[TrackIndex];
			const int32 From = LocalSample(Track, At.Value);
			for (int32 Local = From; Local < FMath::Min(From + 8, Track.Num); ++Local)
			{
				const int32 TwoWay = Track.TwoWay[Local];
				if (TwoWay != INDEX_NONE)
				{
					if (!Restored.Reserved.ContainsByPredicate([TrackIndex, TwoWay](const FClaim::FReserved& Held) { return Held.Track == TrackIndex && Held.TwoWay == TwoWay; }))
					{
						Restored.Reserved.Add({ TrackIndex, TwoWay, Local });
					}
					break;
				}
			}
		}
	}

	for (int32 TrackIndex = 0; CVarLogTwoWay.GetValueOnGameThread() && TrackIndex < Tracks.Num(); ++TrackIndex)
	{
		for (int32 Local = 0; Local < Tracks[TrackIndex].Num; ++Local)
		{
			const int32 TwoWay = Tracks[TrackIndex].TwoWay[Local];
			if (TwoWay != INDEX_NONE && (Local == 0 || Tracks[TrackIndex].TwoWay[Local - 1] != TwoWay))
			{
				FClaim None;
				LogTwoWay(None, TEXT("stretch"), TrackIndex, TwoWay);
			}
		}
	}
	UE_LOG(LogATC, Display, TEXT("Taxi network: %d routes, %d samples, %.1f km two-way in %d stretches, %.1f km at %d crossings, built in %.0f ms"),
		Tracks.Num(), Samples.Num(), TwoWaySamples * TrackStepCm / 100000.f, TwoWays.Num(), CrossingSamples * TrackStepCm / 100000.f, Crossings.Num(),
		(FPlatformTime::Seconds() - StartSeconds) * 1000.0);
}

void UTaxiNetworkSubsystem::CollectStretches(int32 TrackIndex)
{
	FTrack& Track = Tracks[TrackIndex];
	auto Collect = [&](uint8 Flag, int32 Bridge, TArray<int32>& Index, TArray<FStretch>& Into)
	{
		TArray<FStretch> Found;
		int32 Previous = INDEX_NONE;
		for (int32 Local = 0; Local < Track.Num; ++Local)
		{
			if (SampleFlags[Track.First + Local] & Flag)
			{
				if (Found.Num() == 0 || Local - Previous > Bridge + 1)
				{
					Found.Add({ Local, Local });
				}
				Found.Last().Last = Local;
				Previous = Local;
			}
		}
		Index.Init(INDEX_NONE, Track.Num);
		for (const FStretch& Stretch : Found)
		{
			for (int32 Local = Stretch.First; Local <= Stretch.Last; ++Local)
			{
				Index[Local] = Into.Num();
			}
			Into.Add(Stretch);
		}
	};
	const int32 FirstTwoWay = TwoWays.Num();
	Collect(1, TwoWayBridgeSamples, Track.TwoWay, TwoWays);
	Collect(2, CrossingBridgeSamples, Track.Crossing, Crossings);
	for (int32 Index = FirstTwoWay; Index < TwoWays.Num(); ++Index)
	{
		for (int32 Local = TwoWays[Index].First; Local <= TwoWays[Index].Last; ++Local)
		{
			TwoWays[Index].Pairs.Append(PairsOf[Track.First + Local]);
		}
	}

	// The wait for a two-way stretch is 100 m before it, but not behind a stop that needs a clearance, nor in the stretch before
	TArray<int32> ClearanceStops;
	for (const FTaxiStop& Stop : Track.Route->GetAllStops())
	{
		if (Stop.bRequiresClearance)
		{
			ClearanceStops.Add(LocalSample(Track, Stop.Distance));
		}
	}
	for (int32 Index = FirstTwoWay; Index < TwoWays.Num(); ++Index)
	{
		FStretch& Stretch = TwoWays[Index];
		int32 Start = FMath::Max(Stretch.First - ApproachSamples, Index > FirstTwoWay ? TwoWays[Index - 1].Last + 1 : 0);
		for (int32 Stop : ClearanceStops)
		{
			Start = Stop < Stretch.First ? FMath::Max(Start, FMath::Min(Stop + 4, Stretch.First)) : Start;
		}
		for (int32 Local = Start; Local < Stretch.First; ++Local)
		{
			Track.TwoWay[Local] = Index;
		}
		Stretch.First = Start;
	}
}

bool UTaxiNetworkSubsystem::Conflicts(int32 Mine, float MyRadius, int32 Theirs, float TheirRadius) const
{
	const int32 MyTrack = SampleTrack[Mine];
	const int32 TheirTrack = SampleTrack[Theirs];
	const float DistanceSquared = FVector::DistSquared2D(Samples[Mine].Location, Samples[Theirs].Location);
	// The same piece of taxiway (the same route, or one that runs through the other's place): the claims hold the
	// bodies along the line, so only the same place conflicts. In the same direction too: a follower stops claiming
	// just behind the one ahead and never takes a crossing ahead of it
	if (MyTrack == TheirTrack || (Relation(Mine, TheirTrack) >= 0 && Relation(Theirs, MyTrack) >= 0))
	{
		return DistanceSquared < LaneGapCm * LaneGapCm;
	}
	// Another taxiway: the wings (or nose or tail) must stay apart
	const float Reach = MyRadius + TheirRadius + ClearanceCm;
	return DistanceSquared < Reach * Reach;
}

float UTaxiNetworkSubsystem::QueueSince(const FClaim& Claim) const
{
	return (Claim.WaitingSince >= 0.f ? Claim.WaitingSince : GetNow()) - (Claim.bPriority ? HeadStartSeconds : 0.f);
}

float UTaxiNetworkSubsystem::RadiusAt(const FClaim& Claim, int32 Local) const
{
	if (Local > Claim.Last - Claim.FrontNarrow)
	{
		return Claim.FrontRadiusCm;
	}
	return Local < Claim.First + Claim.RearNarrow ? Claim.RearRadiusCm : Claim.HalfSpanCm;
}

bool UTaxiNetworkSubsystem::IsFree(const TObjectKey<AActor>& Me, const FClaim* MyClaim, int32 Sample, float Radius, TObjectKey<AActor>& OutBlocker) const
{
	const FSample& Mine = Samples[Sample];
	const float Reach = Radius + MaxHalfSpanCm + ClearanceCm;
	const int32 Range = FMath::CeilToInt(Reach / HeldCellCm);
	// A landing that is down already, taxiing in with priority: what one still in the air has reserved or wants does not stop
	// it. That one is a minute or more away and checks that the runway is free before it lands; this one has to clear the
	// runway and the exit for it (30-11-2026: on 06 the B to H gates share one exit, the one down stood still there and the
	// next went around)
	const AATCAircraft* MeAircraft = Cast<AATCAircraft>(Me.ResolveObjectPtr());
	const bool bDown = MeAircraft && MeAircraft->TaxiController && MeAircraft->TaxiController->bPriority && !MeAircraft->IsLanding();
	const FIntPoint Center = CellOf(Mine.Location, HeldCellCm);
	for (int32 X = -Range; X <= Range; ++X)
	{
		for (int32 Y = -Range; Y <= Range; ++Y)
		{
			const TArray<FHeld>* Held = HeldGrid.Find(Center + FIntPoint(X, Y));
			for (const FHeld& Entry : Held ? *Held : TArray<FHeld>())
			{
				const FClaim* Other = Entry.Owner != Me ? Claims.Find(Entry.Owner) : nullptr;
				if (Other && !(bDown && Other->bAirborne) && Conflicts(Sample, Radius, Entry.Sample, RadiusAt(*Other, Entry.Sample - Tracks[Other->Track].First)))
				{
					OutBlocker = Entry.Owner;
					return false;
				}
			}
		}
	}

	// The queue: whoever has waited longer for a piece of taxiway that conflicts with this one goes first (a landing
	// with its head start), unless it is (through one other) waiting for this aircraft itself. A wait for a two-way
	// stretch only holds up the other direction (IsTwoWayFree). A landing never waits for an aircraft still at its gate
	// (holding no taxiway): that one can wait there, the landing would have to go around
	const float MySince = MyClaim ? QueueSince(*MyClaim) : GetNow();
	const bool bLanding = MyClaim && MyClaim->bPriority;
	const AActor* MeActor = MeAircraft;
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Other = Pair.Value;
		if (Pair.Key == Me || Other.WaitingSince < 0.f || QueueSince(Other) >= MySince || !Tracks.IsValidIndex(Other.WantedTrack)
			|| Other.WantedTwoWay != INDEX_NONE || Other.Blocker == Me || Other.WantedBox.ComputeSquaredDistanceToPoint(Mine.Location) > Reach * Reach
			|| (bLanding && Other.Last < Other.First))
		{
			continue;
		}
		const FClaim* Behind = Claims.Find(Other.Blocker);
		if (Behind && Behind->WaitingSince >= 0.f && Behind->Blocker == Me)
		{
			continue;
		}
		// A landing waiting for its runway exit while this one stands on it: moving on is the only way to free it
		// (23-11-2026: a departure stood still in the 27 exit for an A380 that waited for exactly that exit, which went around)
		bool bInItsWay = false;
		for (int32 Local = MyClaim ? MyClaim->First : 0; Other.bAirborne && MyClaim && Tracks.IsValidIndex(MyClaim->Track) && Local <= MyClaim->Last && !bInItsWay; ++Local)
		{
			bInItsWay = Other.WantedBox.ComputeSquaredDistanceToPoint(Samples[Tracks[MyClaim->Track].First + Local].Location) < Reach * Reach;
		}
		// Or it stands on that stretch itself before it holds a claim there: a landing that has just rolled onto its arrival
		// route (30-11-2026: on 06 the B, C and H gates share one exit; the landing before stood still there for the next
		// one's reservation and was landed on)
		const int32 Base = Tracks[Other.WantedTrack].First;
		// A landing that is down already (taxiing in with priority) never waits for one still in the air: it has to clear the
		// runway and the exit for that one (30-11-2026: on 06 one stood still on the shared exit, the next went around)
		bInItsWay |= Other.bAirborne && bDown;
		if (Other.bAirborne && MeActor && !MeActor->IsPendingKillPending())
		{
			const float Touch = Radius + Other.HalfSpanCm;
			for (int32 Local = Other.WantedFirst; Local <= Other.WantedLast && !bInItsWay; ++Local)
			{
				bInItsWay = FVector::DistSquared2D(Samples[Base + Local].Location, MeActor->GetActorLocation()) < Touch * Touch;
			}
		}
		if (bInItsWay)
		{
			continue;
		}
		for (int32 Local = Other.WantedFirst; Local <= Other.WantedLast; ++Local)
		{
			if (Conflicts(Sample, Radius, Base + Local, Other.HalfSpanCm))
			{
				OutBlocker = Pair.Key;
				return false;
			}
		}
	}
	return true;
}

bool UTaxiNetworkSubsystem::Meet(const FStretch& A, int32 ATrack, int32 FromA, float HalfSpanA, const FStretch& B, int32 BTrack, int32 FromB,
	float HalfSpanB) const
{
	const float Reach = HalfSpanA + HalfSpanB + ClearanceCm;
	for (const FOppositePair& Pair : A.Pairs)
	{
		if (Pair.OtherTrack == BTrack && Pair.Local >= FromA && Pair.OtherLocal >= FromB && Pair.OtherLocal <= B.Last
			&& FVector::DistSquared2D(Samples[Tracks[ATrack].First + Pair.Local].Location, Samples[Tracks[BTrack].First + Pair.OtherLocal].Location) < Reach * Reach)
		{
			return true;
		}
	}
	return false;
}

bool UTaxiNetworkSubsystem::IsTwoWayFree(const TObjectKey<AActor>& Me, const FClaim& MyClaim, int32 Track, int32 TwoWay, int32 From,
	TObjectKey<AActor>& OutBlocker) const
{
	const FStretch& Mine = TwoWays[TwoWay];
	const float MySince = QueueSince(MyClaim);
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Other = Pair.Value;
		if (Pair.Key == Me)
		{
			continue;
		}
		// In an opposite stretch, with a place close to this one still in front of its tail; or about to be (reserved)
		for (const int32 Locked : Other.Locks)
		{
			if (Meet(TwoWays[Locked], Other.Track, Other.First, Other.HalfSpanCm, Mine, Track, From, MyClaim.HalfSpanCm))
			{
				OutBlocker = Pair.Key;
				return false;
			}
		}
		for (const FClaim::FReserved& Ahead : Other.Reserved)
		{
			if (Meet(TwoWays[Ahead.TwoWay], Ahead.Track, Ahead.From, Other.HalfSpanCm, Mine, Track, From, MyClaim.HalfSpanCm))
			{
				OutBlocker = Pair.Key;
				return false;
			}
		}
		// Waiting longer for an opposite stretch (a landing with its head start): it goes first, unless it waits
		// (through one other) for this aircraft, or it is still at its gate and this one is a landing (see IsFree)
		const FClaim* Behind = Claims.Find(Other.Blocker);
		if (Other.WantedTwoWay != INDEX_NONE && Other.WaitingSince >= 0.f && QueueSince(Other) < MySince && Other.Blocker != Me
			&& !(Behind && Behind->WaitingSince >= 0.f && Behind->Blocker == Me) && !(MyClaim.bPriority && Other.Last < Other.First)
			&& Meet(TwoWays[Other.WantedTwoWay], Other.WantedTrack, Other.WantedFirst, Other.HalfSpanCm, Mine, Track, From, MyClaim.HalfSpanCm))
		{
			OutBlocker = Pair.Key;
			return false;
		}
	}
	return true;
}

void UTaxiNetworkSubsystem::LockUnder(FClaim& Claim, int32 First, int32 Last)
{
	for (int32 Local = FMath::Max(First, 0); Tracks.IsValidIndex(Claim.Track) && Local <= Last && Local < Tracks[Claim.Track].Num; ++Local)
	{
		if (Tracks[Claim.Track].TwoWay[Local] != INDEX_NONE)
		{
			if (!Claim.Locks.Contains(Tracks[Claim.Track].TwoWay[Local]))
			{
				LogTwoWay(Claim, TEXT("locks (under its claim)"), Claim.Track, Tracks[Claim.Track].TwoWay[Local]);
			}
			Claim.Locks.AddUnique(Tracks[Claim.Track].TwoWay[Local]);
		}
	}
}

void UTaxiNetworkSubsystem::SetShape(FClaim& Claim, const FTaxiClaimRequest& Request)
{
	// Wing root about 10 % of the length ahead of the main gear, wingtips swept back about 12 % of the span behind it;
	// ahead of and behind the wings only the fuselage (nose) or the tailplane (tail)
	const float Span = Request.HalfSpanCm * 2.f;
	const float NoseOnly = FMath::Max(Request.NoseOffsetCm - 0.1f * Request.LengthCm, 0.f);
	const float TailOnly = FMath::Max(Request.LengthCm - Request.NoseOffsetCm - 0.12f * Span, 0.f);
	const float NoseRadius = FMath::Max(0.05f * Request.LengthCm, 200.f);
	const float TailRadius = FMath::Max(0.18f * Span, NoseRadius);
	Claim.HalfSpanCm = Request.HalfSpanCm;
	Claim.FrontNarrow = FMath::FloorToInt((Request.bTailFirst ? TailOnly : NoseOnly) / TrackStepCm);
	Claim.FrontRadiusCm = Request.bTailFirst ? TailRadius : NoseRadius;
	Claim.RearNarrow = FMath::FloorToInt(((Request.bTailFirst ? NoseOnly : TailOnly) + TailMarginCm) / TrackStepCm);
	Claim.RearRadiusCm = Request.bTailFirst ? NoseRadius : TailRadius;
	Claim.FollowGapCm = Request.FollowGapCm;
	MaxHalfSpanCm = FMath::Max(MaxHalfSpanCm, Request.HalfSpanCm);
}

static TAutoConsoleVariable<int32> CVarClaimSeparation(TEXT("atc.ClaimSeparation"), 1,
	TEXT("1: claims keep the taxi separation behind an aircraft going the same way, also one that joins the line ahead, and do not cut in ahead of one coming along the line they join; 0: only the same place counts (before 21-12-2026)."));

bool UTaxiNetworkSubsystem::KeepsDistance(const TObjectKey<AActor>& Me, const FClaim& MyClaim, int32 TrackIndex, int32 Next, int32 End, TObjectKey<AActor>& OutOther) const
{
	const FTrack& Track = Tracks[TrackIndex];
	// The other routes through a sample the same way, with their sample there
	TArray<FCoincident, TInlineAllocator<4>> Through;
	auto SameWay = [this, &Through](int32 Sample)
	{
		Through.Reset();
		for (int32 Entry = CoincidentStart[Sample]; Entry < CoincidentStart[Sample + 1]; ++Entry)
		{
			if (!Coincident[Entry].bOpposite && Coincident[Entry].Track != INDEX_NONE)
			{
				Through.Add(Coincident[Entry]);
			}
		}
		if (const TArray<FCoincident, TInlineAllocator<2>>* Extra = ExtraCoincident.Find(Sample))
		{
			for (const FCoincident& Entry : *Extra)
			{
				if (!Entry.bOpposite)
				{
					Through.Add(Entry);
				}
			}
		}
	};
	// The others that count: on the ground, holding taxiway, and not waiting for this one (that one goes first: no circle)
	TArray<TPair<TObjectKey<AActor>, const FClaim*>, TInlineAllocator<32>> Others;
	float Widest = 0.f;
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Other = Pair.Value;
		if (Pair.Key == Me || Other.bAirborne || Other.FollowGapCm <= 0.f || !Tracks.IsValidIndex(Other.Track) || Other.Last < Other.First
			|| (Other.WaitingSince >= 0.f && Other.Blocker == Me))
		{
			continue;
		}
		Others.Add({ Pair.Key, &Other });
		Widest = FMath::Max(Widest, Other.FollowGapCm);
	}
	if (Others.Num() == 0)
	{
		return true;
	}

	// Ahead: one going this way that holds a place on the line within its distance of the new front. Measured to its tail
	// (its claim begins TailMarginCm behind it), 5 m short, so that the traffic look-ahead (the exact distance) stops it
	const int32 Window = FMath::CeilToInt(Widest / TrackStepCm);
	for (int32 Local = End; Local <= FMath::Min(End + Window, Track.Num - 1); ++Local)
	{
		SameWay(Track.First + Local);
		Through.Add({ TrackIndex, Local, false });
		const float Ahead = (Local - End) * TrackStepCm;
		for (const TPair<TObjectKey<AActor>, const FClaim*>& Each : Others)
		{
			const FClaim& Other = *Each.Value;
			for (const FCoincident& Line : Through)
			{
				if (Line.Track == Other.Track && Line.Local >= Other.First && Line.Local <= Other.Last
					&& Ahead + (Line.Local == Other.First ? TailMarginCm : 0.f) < Other.FollowGapCm - 500.f)
				{
					OutOther = Each.Key;
					return false;
				}
			}
		}
	}

	// Behind: where this claim joins another line, not less than its own distance ahead of what one coming along that line
	// has claimed (21-12-2026: the one on the line found the other in front of it inside the separation and braked hard)
	for (int32 Local = Next; Local <= End && MyClaim.FollowGapCm > 0.f; ++Local)
	{
		SameWay(Track.First + Local);
		for (const FCoincident& Line : Through)
		{
			for (const TPair<TObjectKey<AActor>, const FClaim*>& Each : Others)
			{
				const FClaim& Other = *Each.Value;
				if (Line.Track != Other.Track || Other.Last >= Line.Local || (Line.Local - Other.Last) * TrackStepCm >= MyClaim.FollowGapCm)
				{
					continue;
				}
				// One that follows this aircraft along its own line is behind it already
				if (Relation(Tracks[Other.Track].First + Other.Last, TrackIndex) >= 0)
				{
					continue;
				}
				OutOther = Each.Key;
				return false;
			}
		}
	}
	return true;
}

void UTaxiNetworkSubsystem::Hold(const TObjectKey<AActor>& Owner, int32 Sample)
{
	HeldGrid.FindOrAdd(CellOf(Samples[Sample].Location, HeldCellCm)).Add({ Owner, Sample });
}

void UTaxiNetworkSubsystem::Unhold(const TObjectKey<AActor>& Owner, int32 Sample)
{
	if (TArray<FHeld>* Held = HeldGrid.Find(CellOf(Samples[Sample].Location, HeldCellCm)))
	{
		const int32 Index = Held->IndexOfByPredicate([&Owner, Sample](const FHeld& Entry) { return Entry.Owner == Owner && Entry.Sample == Sample; });
		if (Index != INDEX_NONE)
		{
			Held->RemoveAtSwap(Index);
		}
	}
}

void UTaxiNetworkSubsystem::ClearHeld(const TObjectKey<AActor>& Owner, FClaim& Claim)
{
	for (int32 Local = Claim.First; Tracks.IsValidIndex(Claim.Track) && Local <= Claim.Last; ++Local)
	{
		Unhold(Owner, Tracks[Claim.Track].First + Local);
	}
	Claim.Track = INDEX_NONE;
	Claim.First = 0;
	Claim.Last = -1;
}

void UTaxiNetworkSubsystem::SetWaiting(FClaim& Claim, int32 Track, int32 First, int32 Last, int32 TwoWay, const TObjectKey<AActor>& Blocker)
{
	// The place in the queue is kept while it asks for the same piece; something else ahead is a new wait
	if (Claim.WaitingSince < 0.f || Claim.WantedTrack != Track || Claim.WantedFirst != First)
	{
		Claim.WaitingSince = GetNow();
	}
	Claim.WantedTrack = Track;
	Claim.WantedFirst = First;
	Claim.WantedLast = Last;
	Claim.WantedTwoWay = TwoWay;
	Claim.Blocker = Blocker;
	Claim.WantedBox = FBox(ForceInit);
	for (int32 Local = First; Local <= Last; ++Local)
	{
		Claim.WantedBox += Samples[Tracks[Track].First + Local].Location;
	}
}

float UTaxiNetworkSubsystem::UpdateClaim(const AActor* Aircraft, const FTaxiClaimRequest& Request, AActor*& OutBlocker)
{
	OutBlocker = nullptr;
	EnsureBuilt(Request.Route);
	const int32 TrackIndex = FindTrack(Request.Route);
	if (!Aircraft || TrackIndex == INDEX_NONE)
	{
		return BIG_NUMBER;   // a route outside the network: nothing to reserve
	}
	const TObjectKey<AActor> Key(Aircraft);
	FClaim& Claim = Claims.FindOrAdd(Key);
	Claim.Aircraft = Aircraft;
	SetShape(Claim, Request);
	Claim.bPriority = Request.bPriority;
	Claim.bAirborne = false;   // on the ground: it drives its own claim
	const FTrack& Track = Tracks[TrackIndex];

	// A new route (after a pushback, a landing or a lane change): the aircraft is already there, so its body is claimed as it is
	const int32 Rear = LocalSample(Track, Request.RearCm - TailMarginCm);
	const int32 Front = FMath::Min(LocalSample(Track, Request.FrontCm) + 1, Track.Num - 1);
	const bool bNewTrack = Claim.Track != TrackIndex;
	if (bNewTrack)
	{
		ClearHeld(Key, Claim);
		Claim.Locks.Reset();
		Claim.Track = TrackIndex;
		Claim.First = Rear;
		Claim.Last = Rear - 1;
	}
	// Behind the tail: free for the others again, also the two-way stretches it has left
	while (Claim.First < Rear && Claim.First <= Claim.Last)
	{
		Unhold(Key, Track.First + Claim.First++);
	}
	if (Claim.Last < Claim.First)
	{
		Claim.First = Rear;
		Claim.Last = Rear - 1;
	}
	Claim.Locks.RemoveAll([this, &Claim](int32 Locked) { return TwoWays[Locked].Last < Claim.First; });
	// And the stretches of this route it reserved before it got here (a landing's first part of the taxi-in) once passed
	Claim.Reserved.RemoveAll([this, &Claim, TrackIndex](const FClaim::FReserved& Ahead) { return Ahead.Track == TrackIndex && TwoWays[Ahead.TwoWay].Last < Claim.First; });
	// Under the body: always, it is there
	if (bNewTrack && CVarLogTwoWay.GetValueOnGameThread())
	{
		UE_LOG(LogATC, Display, TEXT("TwoWay: %s starts on %s at %.0f-%.0f m"), *NameOf(Key), *Request.Route->RouteTag.ToString(), Request.RearCm / 100.f, Request.FrontCm / 100.f);
	}
	while (Claim.Last < Front)
	{
		Hold(Key, Track.First + ++Claim.Last);
	}
	if (bNewTrack)
	{
		// Where it stands it has the right of way; what it reserved on this route before (after a pushback) is now its lock
		LockUnder(Claim, Claim.First, Claim.Last);
		for (const FClaim::FReserved& Ahead : Claim.Reserved)
		{
			if (Ahead.Track == TrackIndex)
			{
				LogTwoWay(Claim, TEXT("locks (reserved before)"), TrackIndex, Ahead.TwoWay);
				Claim.Locks.AddUnique(Ahead.TwoWay);
			}
		}
		Claim.Reserved.Reset();
	}

	// Ahead, piece by piece, up to the sample at or just past the wanted point (and never past the limit)
	const int32 Body = FMath::CeilToInt((Request.LengthCm + TailMarginCm) / TrackStepCm);
	const int32 LimitLocal = FMath::Min(LocalSample(Track, Request.LimitCm) + 1, Track.Num - 1);
	const int32 TargetLocal = FMath::Min(LocalSample(Track, Request.WantedCm) + 1, LimitLocal);
	TObjectKey<AActor> Blocker;
	TObjectKey<AActor> Spacing;
	bool bWaiting = false;
	for (int32 Next = Claim.Last + 1; Claim.BackOffUntil < GetNow() && Next <= TargetLocal;)
	{
		// Into a two-way stretch only when nobody who will come by the other way is in it or waited for it longer;
		// then it is locked: whoever wants in at the other end waits until this aircraft has passed
		const int32 TwoWay = Track.TwoWay[Next];
		if (TwoWay != INDEX_NONE && !Claim.Locks.Contains(TwoWay))
		{
			if (!IsTwoWayFree(Key, Claim, TrackIndex, TwoWay, Next, Blocker))
			{
				SetWaiting(Claim, TrackIndex, Next, TwoWays[TwoWay].Last, TwoWay, Blocker);
				bWaiting = true;
				break;
			}
			LogTwoWay(Claim, TEXT("enters"), TrackIndex, TwoWay);
			Claim.Locks.Add(TwoWay);
		}
		// A crossing in one go, until the tail is out of it, but not past a stop that waits for a clearance (the runway
		// behind it is the controller's), and only when the aircraft ahead in the same direction leaves room for all of it
		int32 End = Next;
		if (Track.Crossing[Next] != INDEX_NONE)
		{
			for (int32 Local = Next; Local <= End; ++Local)
			{
				if (Local > LimitLocal)
				{
					End = Local - 1;
					break;
				}
				if (Track.Crossing[Local] != INDEX_NONE)
				{
					End = FMath::Max(End, FMath::Min(Crossings[Track.Crossing[Local]].Last + Body, Track.Num - 1));
				}
			}
			if (End < Next || SampleCm(End) - Request.FrontCm > Request.RoomAheadCm)
			{
				break;
			}
			// A two-way stretch that begins inside the crossing is entered with it: the same check, before the crossing
			// (23-11-2026: an arrival took a crossing at the H pier in one go, 430 m, and so drove into a two-way stretch that a
			// departure held the other way without asking; they met nose to nose and stood there for the rest of the session)
			TArray<int32, TInlineAllocator<2>> Entered;
			bool bTwoWayBlocked = false;
			for (int32 Local = Next + 1; Local <= End && !bTwoWayBlocked; ++Local)
			{
				const int32 Inside = Track.TwoWay[Local];
				if (Inside == INDEX_NONE || Claim.Locks.Contains(Inside) || Entered.Contains(Inside))
				{
					continue;
				}
				if (!IsTwoWayFree(Key, Claim, TrackIndex, Inside, Local, Blocker))
				{
					SetWaiting(Claim, TrackIndex, Local, TwoWays[Inside].Last, Inside, Blocker);
					bTwoWayBlocked = true;
				}
				Entered.Add(Inside);
			}
			if (bTwoWayBlocked)
			{
				bWaiting = true;
				break;
			}
			for (const int32 Inside : Entered)
			{
				LogTwoWay(Claim, TEXT("enters (inside a crossing)"), TrackIndex, Inside);
				Claim.Locks.Add(Inside);
			}
		}
		// The taxi separation behind traffic going the same way, also traffic that joins this line ahead, and no cutting in
		// ahead of traffic coming along the line this one joins: it slows down for that in time (21-12-2026). Not for a
		// landing or an arrival taxiing in (it has to clear the runway) and not for a pushback
		if (!Request.bPriority && !Request.bTailFirst && Request.FollowGapCm > 0.f && CVarClaimSeparation.GetValueOnGameThread()
			&& !KeepsDistance(Key, Claim, TrackIndex, Next, End, Spacing))
		{
			break;
		}
		// From where the wings will now come (the old nose part) to the new nose
		bool bFree = true;
		for (int32 Local = FMath::Max(Claim.First, Claim.Last - Claim.FrontNarrow + 1); Local <= End && bFree; ++Local)
		{
			const float Radius = Local > End - Claim.FrontNarrow ? Claim.FrontRadiusCm : Claim.HalfSpanCm;
			bFree = IsFree(Key, &Claim, Track.First + Local, Radius, Blocker);
		}
		if (!bFree)
		{
			SetWaiting(Claim, TrackIndex, Next, End, INDEX_NONE, Blocker);
			bWaiting = true;
			break;
		}
		for (int32 Local = Next; Local <= End; ++Local)
		{
			Hold(Key, Track.First + Local);
		}
		Claim.Last = End;
		Next = End + 1;
	}
	if (!bWaiting)
	{
		// Standing behind the aircraft ahead, or keeping its distance to it in the claim, is a wait for the deadlock check,
		// but not a place in the queue
		const AActor* Ahead = Request.HeldBy ? Request.HeldBy : Spacing.ResolveObjectPtr();
		const TObjectKey<AActor> HeldBy(Ahead);
		Claim.WaitingSince = !Ahead ? -1.f
			: (Claim.WaitingSince < 0.f || Claim.WantedTrack != INDEX_NONE || Claim.Blocker != HeldBy ? GetNow() : Claim.WaitingSince);
		Claim.WantedTrack = INDEX_NONE;
		Claim.WantedTwoWay = INDEX_NONE;
		Claim.Blocker = HeldBy;
	}
	OutBlocker = bWaiting ? Blocker.ResolveObjectPtr() : Spacing.ResolveObjectPtr();
	if (bWaiting && CVarLogTwoWay.GetValueOnGameThread() && Claim.WaitingSince == GetNow())
	{
		UE_LOG(LogATC, Display, TEXT("TwoWay: %s waits on %s, claim %.0f-%.0f m, for %s (%s)"), *NameOf(Key), *Request.Route->RouteTag.ToString(),
			SampleCm(Claim.First) / 100.f, SampleCm(Claim.Last) / 100.f, *NameOf(Blocker),
			Claim.WantedTwoWay != INDEX_NONE ? *FString::Printf(TEXT("two-way #%d"), Claim.WantedTwoWay) : TEXT("a place in the way"));
	}
	// Up to the stop or the end of the taxi: from there on the taxi controller's own braking for it is the limit
	return Claim.Last >= LimitLocal ? BIG_NUMBER : SampleCm(Claim.Last);
}

bool UTaxiNetworkSubsystem::ClaimStretch(const AActor* Aircraft, const FTaxiClaimRequest& Request, AActor*& OutBlocker, bool bCheckOnly)
{
	OutBlocker = nullptr;
	EnsureBuilt(Request.Route);
	const int32 TrackIndex = FindTrack(Request.Route);
	if ((!Aircraft && !bCheckOnly) || TrackIndex == INDEX_NONE)
	{
		return true;
	}
	const FTrack& Track = Tracks[TrackIndex];
	const TObjectKey<AActor> Key(Aircraft);
	// A check works on a copy: nothing changes
	const FClaim* Known = Aircraft ? Claims.Find(Key) : nullptr;
	FClaim Copy = Known ? *Known : FClaim();
	FClaim& Claim = bCheckOnly ? Copy : Claims.FindOrAdd(Key);
	Claim.Aircraft = Aircraft;
	SetShape(Claim, Request);
	Claim.bPriority = Request.bPriority;
	Claim.bAirborne = Request.bPriority;   // a stretch with priority is a landing's runway exit, reserved from the air
	const int32 First = LocalSample(Track, Request.RearCm);
	const int32 Last = FMath::Min(LocalSample(Track, Request.FrontCm) + 1, Track.Num - 1);
	TObjectKey<AActor> Blocker;
	int32 Checked = INDEX_NONE;
	for (int32 Local = First; Local <= Last; ++Local)
	{
		// Each two-way stretch on the way like in UpdateClaim, then every place itself
		const int32 TwoWay = Track.TwoWay[Local];
		const bool bTwoWayFree = TwoWay == INDEX_NONE || TwoWay == Checked || (Claim.Track == TrackIndex && Claim.Locks.Contains(TwoWay))
			|| IsTwoWayFree(Key, Claim, TrackIndex, TwoWay, Local, Blocker);
		Checked = TwoWay;
		if (!bTwoWayFree || !IsFree(Key, &Claim, Track.First + Local, Request.HalfSpanCm, Blocker))
		{
			if (!bCheckOnly)
			{
				SetWaiting(Claim, TrackIndex, First, Last, bTwoWayFree ? INDEX_NONE : TwoWay, Blocker);
			}
			OutBlocker = Blocker.ResolveObjectPtr();
			return false;
		}
	}
	if (bCheckOnly)
	{
		return true;
	}
	if (CVarLogTwoWay.GetValueOnGameThread())
	{
		UE_LOG(LogATC, Display, TEXT("TwoWay: %s claims %s %.0f-%.0f m in one go"), *NameOf(Key), *Request.Route->RouteTag.ToString(), SampleCm(First) / 100.f, SampleCm(Last) / 100.f);
	}
	ClearHeld(Key, Claim);
	Claim.Locks.Reset();
	Claim.Track = TrackIndex;
	Claim.First = First;
	Claim.Last = Last;
	for (int32 Local = First; Local <= Last; ++Local)
	{
		Hold(Key, Track.First + Local);
	}
	LockUnder(Claim, First, Last);
	Claim.WaitingSince = -1.f;
	Claim.WantedTrack = INDEX_NONE;
	Claim.WantedTwoWay = INDEX_NONE;
	Claim.Blocker = TObjectKey<AActor>();
	return true;
}

bool UTaxiNetworkSubsystem::ReserveTwoWay(const AActor* Aircraft, const FTaxiClaimRequest& Request, AActor*& OutBlocker, bool bCheckOnly)
{
	OutBlocker = nullptr;
	EnsureBuilt(Request.Route);
	const int32 TrackIndex = FindTrack(Request.Route);
	if ((!Aircraft && !bCheckOnly) || TrackIndex == INDEX_NONE)
	{
		return true;
	}
	const FTrack& Track = Tracks[TrackIndex];
	const TObjectKey<AActor> Key(Aircraft);
	const FClaim* Known = Aircraft ? Claims.Find(Key) : nullptr;
	FClaim Copy = Known ? *Known : FClaim();
	FClaim& Claim = bCheckOnly ? Copy : Claims.FindOrAdd(Key);
	Claim.Aircraft = Aircraft;
	SetShape(Claim, Request);
	Claim.bPriority |= Request.bPriority;   // a landing's way in: its place in the queues, also before it is here
	TArray<FClaim::FReserved, TInlineAllocator<2>> Found;
	for (int32 Local = LocalSample(Track, Request.RearCm); Local <= FMath::Min(LocalSample(Track, Request.FrontCm) + 1, Track.Num - 1); ++Local)
	{
		const int32 TwoWay = Track.TwoWay[Local];
		if (TwoWay == INDEX_NONE || Found.ContainsByPredicate([TwoWay](const FClaim::FReserved& Entry) { return Entry.TwoWay == TwoWay; }))
		{
			continue;
		}
		TObjectKey<AActor> Blocker;
		if (!IsTwoWayFree(Key, Claim, TrackIndex, TwoWay, Local, Blocker))
		{
			if (!bCheckOnly)
			{
				SetWaiting(Claim, TrackIndex, Local, TwoWays[TwoWay].Last, TwoWay, Blocker);
			}
			OutBlocker = Blocker.ResolveObjectPtr();
			return false;
		}
		Found.Add({ TrackIndex, TwoWay, Local });
	}
	for (const FClaim::FReserved& Entry : Found)
	{
		if (!bCheckOnly && !Claim.Reserved.ContainsByPredicate([&Entry](const FClaim::FReserved& Held) { return Held.TwoWay == Entry.TwoWay; }))
		{
			LogTwoWay(Claim, TEXT("reserves"), Entry.Track, Entry.TwoWay);
			Claim.Reserved.Add(Entry);
		}
	}
	// It waited for one of them (an earlier try): that wait is over
	if (!bCheckOnly && Claim.WaitingSince >= 0.f && Claim.WantedTwoWay != INDEX_NONE
		&& Found.ContainsByPredicate([&Claim](const FClaim::FReserved& Entry) { return Entry.TwoWay == Claim.WantedTwoWay; }))
	{
		Claim.WaitingSince = -1.f;
		Claim.WantedTrack = INDEX_NONE;
		Claim.WantedTwoWay = INDEX_NONE;
		Claim.Blocker = TObjectKey<AActor>();
	}
	return true;
}

void UTaxiNetworkSubsystem::CancelReservations(const AActor* Aircraft)
{
	if (FClaim* Claim = Claims.Find(TObjectKey<AActor>(Aircraft)))
	{
		Claim->Reserved.Reset();
	}
}

bool UTaxiNetworkSubsystem::HasClaim(const AActor* Aircraft) const
{
	const FClaim* Claim = Claims.Find(TObjectKey<AActor>(Aircraft));
	return Claim && Tracks.IsValidIndex(Claim->Track) && Claim->Last >= Claim->First;
}

void UTaxiNetworkSubsystem::ClaimBody(const AActor* Aircraft, const FTaxiClaimRequest& Request)
{
	EnsureBuilt(Request.Route);
	const int32 TrackIndex = FindTrack(Request.Route);
	if (!Aircraft || TrackIndex == INDEX_NONE)
	{
		return;
	}
	const TObjectKey<AActor> Key(Aircraft);
	FClaim& Claim = Claims.FindOrAdd(Key);
	ClearHeld(Key, Claim);
	Claim.Aircraft = Aircraft;
	SetShape(Claim, Request);
	Claim.Track = TrackIndex;
	Claim.First = LocalSample(Tracks[TrackIndex], Request.RearCm);
	Claim.Last = FMath::Min(LocalSample(Tracks[TrackIndex], Request.FrontCm) + 1, Tracks[TrackIndex].Num - 1);
	for (int32 Local = Claim.First; Local <= Claim.Last; ++Local)
	{
		Hold(Key, Tracks[TrackIndex].First + Local);
	}
	Claim.Locks.Reset();
	LockUnder(Claim, Claim.First, Claim.Last);
}

bool UTaxiNetworkSubsystem::IsStretchFree(ATaxiRoute* Route, float FromCm, float ToCm, float HalfSpanCm, AActor*& OutBlocker)
{
	OutBlocker = nullptr;
	EnsureBuilt(Route);
	const int32 TrackIndex = FindTrack(Route);
	if (TrackIndex == INDEX_NONE)
	{
		return true;
	}
	const float KnownMax = MaxHalfSpanCm;
	MaxHalfSpanCm = FMath::Max(MaxHalfSpanCm, HalfSpanCm);
	const FTrack& Track = Tracks[TrackIndex];
	const int32 Last = FMath::Min(LocalSample(Track, ToCm) + 1, Track.Num - 1);
	TObjectKey<AActor> Blocker;
	bool bFree = true;
	for (int32 Local = LocalSample(Track, FromCm); Local <= Last && bFree; ++Local)
	{
		bFree = IsFree(TObjectKey<AActor>(), nullptr, Track.First + Local, HalfSpanCm, Blocker);
	}
	MaxHalfSpanCm = KnownMax;
	OutBlocker = bFree ? nullptr : Blocker.ResolveObjectPtr();
	return bFree;
}

void UTaxiNetworkSubsystem::ReleaseClaim(const AActor* Aircraft)
{
	const TObjectKey<AActor> Key(Aircraft);
	if (FClaim* Claim = Claims.Find(Key))
	{
		ClearHeld(Key, *Claim);
		Claims.Remove(Key);
	}
}

bool UTaxiNetworkSubsystem::GetClaim(const AActor* Aircraft, ATaxiRoute*& OutRoute, float& OutFromCm, float& OutToCm) const
{
	const FClaim* Claim = Claims.Find(TObjectKey<AActor>(Aircraft));
	if (!Claim || !Tracks.IsValidIndex(Claim->Track) || Claim->Last < Claim->First)
	{
		return false;
	}
	OutRoute = Tracks[Claim->Track].Route.Get();
	OutFromCm = SampleCm(Claim->First);
	OutToCm = SampleCm(Claim->Last);
	return OutRoute != nullptr;
}

int32 UTaxiNetworkSubsystem::SideOf(ATaxiRoute* Lane, ATaxiRoute* Other)
{
	const TPair<TObjectKey<ATaxiRoute>, TObjectKey<ATaxiRoute>> Key(Lane, Other);
	if (const int32* Known = SideCache.Find(Key))
	{
		return *Known;
	}
	const int32 LaneTrack = FindTrack(Lane);
	const int32 OtherTrack = FindTrack(Other);
	float Sum = 0.f;
	for (int32 Local = OutsideSamples; LaneTrack != INDEX_NONE && OtherTrack != INDEX_NONE && Local < Tracks[LaneTrack].Num - OutsideSamples; Local += 4)
	{
		// Only where the two lanes are apart, and not where the other one makes a big detour
		const int32 Sample = Tracks[LaneTrack].First + Local;
		if (Relation(Sample, OtherTrack) >= 0)
		{
			continue;
		}
		const FVector Offset = Other->Spline->FindLocationClosestToWorldLocation(Samples[Sample].Location, ESplineCoordinateSpace::World) - Samples[Sample].Location;
		if (Offset.SizeSquared2D() < FMath::Square(30000.f))
		{
			// Positive: the other lane lies right of the travel direction
			Sum += FMath::Sign(FVector::CrossProduct(Samples[Sample].Direction, Offset).Z);
		}
	}
	const int32 Side = Sum > 0.f ? 1 : (Sum < 0.f ? -1 : 0);
	SideCache.Add(Key, Side);
	return Side;
}

ATaxiRoute* UTaxiNetworkSubsystem::ChooseLane(const AActor* Aircraft, ATaxiRoute* Planned, const FVector& Start, FString* OutReason)
{
	if (!Planned || Planned->Alternatives.Num() == 0)
	{
		return Planned;
	}
	EnsureBuilt(Planned);
	TArray<ATaxiRoute*> Lanes = { Planned };
	for (ATaxiRoute* Alternative : Planned->Alternatives)
	{
		if (Alternative && FindTrack(Alternative) != INDEX_NONE)
		{
			Lanes.AddUnique(Alternative);
		}
	}
	if (Lanes.Num() < 2 || FindTrack(Planned) == INDEX_NONE)
	{
		return Planned;
	}

	// Where the other aircraft on the network are: per route the rear of their claim
	const TObjectKey<AActor> Me(Aircraft);
	TMap<int32, TArray<TPair<int32, TObjectKey<AActor>>>> OnTrack;
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		if (Pair.Key != Me && Tracks.IsValidIndex(Pair.Value.Track) && Pair.Value.Last >= Pair.Value.First)
		{
			OnTrack.FindOrAdd(Pair.Value.Track).Add({ Pair.Value.First, Pair.Key });
		}
	}

	const bool bKeepRight = GetDefault<UATCSimSettings>()->bKeepRightOnParallelTaxiways;
	ATaxiRoute* Best = Planned;
	float BestCost = BIG_NUMBER;
	FString BestReason;
	for (ATaxiRoute* Lane : Lanes)
	{
		const int32 TrackIndex = FindTrack(Lane);
		const FTrack& Track = Tracks[TrackIndex];
		const float StartCm = UAircraftMovementComponent::GetDistanceClosestTo(Lane->Spline, Start);
		if (FVector::Dist2D(Lane->GetLocationAt(StartCm), Start) > 1500.f)
		{
			continue;   // this lane does not pass where the aircraft is
		}
		// Who will come the other way on this lane, and who is on it ahead in the same direction
		TSet<TObjectKey<AActor>> Opposing;
		TSet<TObjectKey<AActor>> Ahead;
		const int32 From = LocalSample(Track, StartCm);
		if (const TArray<TPair<int32, TObjectKey<AActor>>>* Here = OnTrack.Find(TrackIndex))
		{
			for (const TPair<int32, TObjectKey<AActor>>& Other : *Here)
			{
				if (Other.Key >= From)
				{
					Ahead.Add(Other.Value);
				}
			}
		}
		for (int32 Local = From; Local < Track.Num - OutsideSamples; ++Local)
		{
			const int32 Sample = Track.First + Local;
			TArray<FCoincident, TInlineAllocator<4>> ThroughHere(Coincident.GetData() + CoincidentStart[Sample], CoincidentStart[Sample + 1] - CoincidentStart[Sample]);
			if (const TArray<FCoincident, TInlineAllocator<2>>* Extra = ExtraCoincident.Find(Sample))
			{
				ThroughHere.Append(*Extra);
			}
			for (const FCoincident& Through : ThroughHere)
			{
				const TArray<TPair<int32, TObjectKey<AActor>>>* There = OnTrack.Find(Through.Track);
				for (const TPair<int32, TObjectKey<AActor>>& Other : There ? *There : TArray<TPair<int32, TObjectKey<AActor>>>())
				{
					// Still before this place on its own route, so it will come by here. The same way it is only ahead
					// when it is closer to the place than this aircraft is
					const int32 ToGo = Through.Local - Other.Key;
					if (ToGo >= 0 && (Through.bOpposite || ToGo <= Local - From))
					{
						(Through.bOpposite ? Opposing : Ahead).Add(Other.Value);
					}
				}
			}
		}
		// The right-hand lane: every other lane lies to its left where they part
		bool bRightHand = bKeepRight;
		for (ATaxiRoute* Other : Lanes)
		{
			bRightHand &= Other == Lane || SideOf(Lane, Other) < 0;
		}
		const float Cost = (Lane->GetLength() - StartCm) / LaneSpeedCms + Opposing.Num() * OpposingSeconds + Ahead.Num() * AheadSeconds
			- (bRightHand ? KeepRightSeconds : 0.f);
		if (Cost < BestCost)
		{
			BestCost = Cost;
			Best = Lane;
			BestReason = FString::Printf(TEXT("%s (%d coming the other way, %d ahead%s)"), *Lane->RouteTag.ToString(), Opposing.Num(), Ahead.Num(),
				bRightHand ? TEXT(", right-hand lane") : TEXT(""));
		}
	}
	if (OutReason)
	{
		*OutReason = BestReason;
	}
	return Best;
}

TArray<FTaxiClaimRequest> UTaxiNetworkSubsystem::RunwayExitRequests(ATaxiRoute* Route, float StartCm, const UAircraftTypeData* Type)
{
	TArray<FTaxiClaimRequest> Requests;
	if (!Route || !Type)
	{
		return Requests;
	}
	const FVector Start = Route->GetLocationAt(StartCm);
	TArray<ATaxiRoute*> Lanes = { Route };
	for (ATaxiRoute* Alternative : Route->Alternatives)
	{
		if (Alternative && FVector::Dist2D(Alternative->GetLocationAt(UAircraftMovementComponent::GetDistanceClosestTo(Alternative->Spline, Start)), Start) < 1500.f)
		{
			Lanes.AddUnique(Alternative);
		}
	}
	for (ATaxiRoute* Lane : Lanes)
	{
		const float LaneStartCm = Lane == Route ? StartCm : UAircraftMovementComponent::GetDistanceClosestTo(Lane->Spline, Start);
		FTaxiClaimRequest& Exit = Requests.AddDefaulted_GetRef();
		Exit.Route = Lane;
		Exit.HalfSpanCm = Type->GetHalfSpanCm();
		Exit.LengthCm = Type->GetLengthCm();
		Exit.NoseOffsetCm = Type->GetNoseOffsetCm();
		Exit.RearCm = LaneStartCm - Exit.LengthCm - 1000.f;
		Exit.FrontCm = FMath::Max(Lane->GetRunwayVacatedCm(), LaneStartCm) + Exit.LengthCm + Exit.NoseOffsetCm;
		Exit.bPriority = true;
	}
	return Requests;
}

FTaxiClaimRequest UTaxiNetworkSubsystem::TaxiInRequest(ATaxiRoute* Lane, float StartCm, const UAircraftTypeData* Type)
{
	// 1.5 km: wherever it may still have to wait after that, it is well clear of every runway exit
	FTaxiClaimRequest Way;
	Way.Route = Lane;
	Way.HalfSpanCm = Type ? Type->GetHalfSpanCm() : 1790.f;
	Way.LengthCm = Type ? Type->GetLengthCm() : 3950.f;
	Way.NoseOffsetCm = Type ? Type->GetNoseOffsetCm() : 2034.f;
	Way.RearCm = StartCm;
	Way.FrontCm = (Lane ? FMath::Max(Lane->GetRunwayVacatedCm(), StartCm) : StartCm) + 150000.f;
	Way.bPriority = true;
	return Way;
}

namespace
{
	struct FBodyPart
	{
		FVector From;
		FVector To;
		float Radius;
	};

	/** Flat outline: fuselage, swept wings from the root just ahead of the main gear, tailplane near the tail. */
	void BodyOutline(const UAircraftTypeData* Type, const FTransform& Pose, TArray<FBodyPart, TInlineAllocator<4>>& Out)
	{
		const float Length = (Type ? Type->LengthM : 39.5f) * ATCUnits::MetersToCm;
		const float Span = (Type ? Type->WingspanM : 35.8f) * ATCUnits::MetersToCm;
		const FVector Forward = Pose.GetRotation().GetForwardVector().GetSafeNormal2D();
		const FVector Right = FVector::CrossProduct(FVector::UpVector, Forward);
		const FVector Gear(Pose.GetLocation().X, Pose.GetLocation().Y, 0.f);
		const FVector Nose = Gear + Forward * (Type ? Type->GetNoseOffsetCm() : 1560.f + 0.12f * 3950.f);
		const FVector Tail = Nose - Forward * Length;
		const FVector Root = Gear + Forward * (0.1f * Length);
		const FVector Tips = Gear - Forward * (0.12f * Span);
		const FVector Stabilizer = Tail + Forward * (0.08f * Length);
		Out.Add({ Tail, Nose, 0.05f * Length });
		Out.Add({ Root, Tips + Right * (Span * 0.5f), 0.04f * Span });
		Out.Add({ Root, Tips - Right * (Span * 0.5f), 0.04f * Span });
		Out.Add({ Stabilizer - Right * (Span * 0.18f), Stabilizer + Right * (Span * 0.18f), 0.03f * Span });
	}
}

bool UTaxiNetworkSubsystem::Overlap(const AATCAircraft* A, const AATCAircraft* B)
{
	return A && Overlap(A->AircraftType, A->GetActorTransform(), B);
}

bool UTaxiNetworkSubsystem::Overlap(const UAircraftTypeData* Type, const FTransform& Pose, const AATCAircraft* Other, float MarginCm)
{
	if (!Other || FVector::Dist2D(Pose.GetLocation(), Other->GetActorLocation()) > 20000.f)
	{
		return false;
	}
	TArray<FBodyPart, TInlineAllocator<4>> PartsA;
	TArray<FBodyPart, TInlineAllocator<4>> PartsB;
	BodyOutline(Type, Pose, PartsA);
	BodyOutline(Other->AircraftType, Other->GetActorTransform(), PartsB);
	for (const FBodyPart& PartA : PartsA)
	{
		for (const FBodyPart& PartB : PartsB)
		{
			FVector OnA, OnB;
			FMath::SegmentDistToSegmentSafe(PartA.From, PartA.To, PartB.From, PartB.To, OnA, OnB);
			if (FVector::Dist(OnA, OnB) < PartA.Radius + PartB.Radius + MarginCm)
			{
				return true;
			}
		}
	}
	return false;
}

void UTaxiNetworkSubsystem::CheckOverlaps()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_CheckOverlaps);
	const UTrafficSubsystem* Traffic = GetWorld() ? GetWorld()->GetSubsystem<UTrafficSubsystem>() : nullptr;
	if (!Traffic)
	{
		return;
	}
	TArray<const AATCAircraft*> OnGround;
	for (AActor* Actor : Traffic->GetAllAircraft())
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Actor);
		if (Aircraft && !Aircraft->IsTakingOff() && !Aircraft->IsLanding())
		{
			OnGround.Add(Aircraft);
		}
	}
	TSet<TPair<TObjectKey<AActor>, TObjectKey<AActor>>> Now;
	for (int32 I = 0; I < OnGround.Num(); ++I)
	{
		for (int32 J = I + 1; J < OnGround.Num(); ++J)
		{
			if (!Overlap(OnGround[I], OnGround[J]))
			{
				continue;
			}
			const TObjectKey<AActor> KeyI(OnGround[I]);
			const TObjectKey<AActor> KeyJ(OnGround[J]);
			const TPair<TObjectKey<AActor>, TObjectKey<AActor>> Pair = KeyI < KeyJ ? MakeTuple(KeyI, KeyJ) : MakeTuple(KeyJ, KeyI);
			Now.Add(Pair);
			if (!Overlapping.Contains(Pair))
			{
				++OverlapCount;
				const FVector AtI = OnGround[I]->GetActorLocation();
				const FVector AtJ = OnGround[J]->GetActorLocation();
				UE_LOG(LogATC, Warning, TEXT("Collision monitor: %s (%s) and %s (%s) overlap (X=%.1f Y=%.1f yaw %.1f and X=%.1f Y=%.1f yaw %.1f)"), *NameOf(KeyI),
					*IAircraftInfo::Execute_GetStatusText(OnGround[I]).ToString(), *NameOf(KeyJ), *IAircraftInfo::Execute_GetStatusText(OnGround[J]).ToString(),
					AtI.X / 100.0, AtI.Y / 100.0, OnGround[I]->GetActorRotation().Yaw, AtJ.X / 100.0, AtJ.Y / 100.0, OnGround[J]->GetActorRotation().Yaw);
			}
		}
	}
	Overlapping = MoveTemp(Now);
}

void UTaxiNetworkSubsystem::CheckDeadlocks()
{
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_CheckDeadlocks);
	const float Now = GetNow();
	TArray<TArray<TObjectKey<AActor>>> Circles;
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		if (Pair.Value.WaitingSince < 0.f || Now - Pair.Value.WaitingSince < DeadlockSeconds)
		{
			continue;
		}
		// Follow who waits for whom; coming back here is a circle that nobody leaves on their own
		TArray<TObjectKey<AActor>> Circle = { Pair.Key };
		TObjectKey<AActor> Next = Pair.Value.Blocker;
		for (const FClaim* Claim = Claims.Find(Next); Claim && Claim->WaitingSince >= 0.f && !Circle.Contains(Next) && Circle.Num() < 12; Claim = Claims.Find(Next))
		{
			Circle.Add(Next);
			Next = Claim->Blocker;
		}
		if (Next == Pair.Key && Circle.Num() >= 2)
		{
			Circle.Sort();
			Circles.AddUnique(Circle);
		}
	}

	// Front of the aircraft as a sample of its claim: what lies beyond it is taxiway ahead of its nose
	auto FrontOf = [this](const TObjectKey<AActor>& Key, const FClaim& Claim)
	{
		const AATCAircraft* Aircraft = Cast<AATCAircraft>(Key.ResolveObjectPtr());
		const ATaxiRoute* Route = Tracks.IsValidIndex(Claim.Track) ? Tracks[Claim.Track].Route.Get() : nullptr;
		if (!Aircraft || !Route || Aircraft->Movement->Path != Route->Spline)
		{
			return Claim.Last;
		}
		const float Length = (Aircraft->AircraftType ? Aircraft->AircraftType->LengthM : 39.5f) * ATCUnits::MetersToCm;
		const float FrontCm = Aircraft->Movement->Distance + (Aircraft->Movement->bNoseAlongTravel ? Aircraft->GetNoseOffsetCm() : Length - Aircraft->GetNoseOffsetCm());
		return FMath::Min(LocalSample(Tracks[Claim.Track], FrontCm) + 1, Tracks[Claim.Track].Num - 1);
	};

	// One of the circle lets go of the taxiway ahead of its nose and of its place in the queue for a while, so the
	// others can move. Only one that holds either can free something (one that stands behind another cannot; a landing
	// in the air is not asked). Of those the one that did so longest ago, so the next time it is another; then one that
	// holds taxiway ahead (more likely in the way than a place in the queue); then the last one to join the queue
	for (const TArray<TObjectKey<AActor>>& Circle : Circles)
	{
		if (Circle.ContainsByPredicate([this](const TObjectKey<AActor>& Member) { return Claims[Member].WaitingSince < 0.f; }))
		{
			continue;   // one of them already let go in another circle
		}
		// One that has only just left its landing runway (taxiing in, within 300 m past where it vacated it) is asked last:
		// standing there it holds the exit of the next landing (18-11-2026: an A350 backed off on the 27 far exit for a
		// 787 coming from the early exit, and the landing behind it went around)
		auto NearRunwayExit = [this](const TObjectKey<AActor>& Member)
		{
			const AATCAircraft* Aircraft = Cast<AATCAircraft>(Claims[Member].Aircraft.Get());
			const ATaxiRoute* Route = Aircraft && Aircraft->TaxiController->bPriority ? Aircraft->TaxiController->Route.Get() : nullptr;
			return Route && Route->RunwayBeforeStartCm > 0.f && Aircraft->Movement->Distance < Route->GetRunwayVacatedCm() + 30000.f;
		};
		TArray<FString> Names;
		const TObjectKey<AActor>* Chosen = nullptr;
		bool bChosenAhead = false;
		bool bChosenNearExit = false;
		for (const TObjectKey<AActor>& Member : Circle)
		{
			Names.Add(NameOf(Member));
			const FClaim& Claim = Claims[Member];
			const bool bAhead = Claim.Last > FrontOf(Member, Claim);
			if (Claim.bAirborne || (!bAhead && Claim.WantedTrack == INDEX_NONE))
			{
				continue;
			}
			const bool bNearExit = NearRunwayExit(Member);
			const FClaim* Best = Chosen ? &Claims[*Chosen] : nullptr;
			if (!Best || (bNearExit != bChosenNearExit ? !bNearExit : (Claim.BackOffUntil < Best->BackOffUntil || (Claim.BackOffUntil == Best->BackOffUntil
				&& (bAhead != bChosenAhead ? bAhead : Claim.WaitingSince > Best->WaitingSince)))))
			{
				Chosen = &Member;
				bChosenAhead = bAhead;
				bChosenNearExit = bNearExit;
			}
		}
		Names.Sort();
		const FString Key = FString::Join(Names, TEXT(" "));
		if (!ReportedDeadlocks.Contains(Key))
		{
			ReportedDeadlocks.Add(Key);
			++DeadlockCount;
			if (!Chosen)
			{
				UE_LOG(LogATC, Warning, TEXT("Taxi deadlock: %s wait for each other; they stand where the other has to go"), *Key);
			}
		}
		if (!Chosen)
		{
			continue;
		}
		UE_LOG(LogATC, Warning, TEXT("Taxi deadlock: %s wait for each other; %s lets the others go first for %.0f s"), *Key, *NameOf(*Chosen), BackOffSeconds);
		FClaim& Claim = Claims[*Chosen];
		const int32 Front = FrontOf(*Chosen, Claim);
		while (Claim.Last > Front && Claim.Last >= Claim.First)
		{
			Unhold(*Chosen, Tracks[Claim.Track].First + Claim.Last--);
		}
		// Two-way stretches it has not entered yet are open to the other direction again
		Claim.Locks.RemoveAll([this, Front](int32 Locked) { return TwoWays[Locked].First > Front; });
		Claim.BackOffUntil = Now + BackOffSeconds;
		Claim.WaitingSince = -1.f;
		Claim.WantedTrack = INDEX_NONE;
		Claim.WantedTwoWay = INDEX_NONE;
		Claim.Blocker = TObjectKey<AActor>();
	}
}

void UTaxiNetworkSubsystem::DrawClaims() const
{
#if ENABLE_DRAW_DEBUG
	const FVector Lift(0.f, 0.f, 300.f);
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Claim = Pair.Value;
		const FColor Color = FLinearColor::MakeFromHSV8(uint8(GetTypeHash(Pair.Key) * 47), 190, 255).ToFColor(true);
		for (int32 Local = Claim.First; Tracks.IsValidIndex(Claim.Track) && Local < Claim.Last; ++Local)
		{
			const int32 Sample = Tracks[Claim.Track].First + Local;
			DrawDebugLine(GetWorld(), Samples[Sample].Location + Lift, Samples[Sample + 1].Location + Lift, Color, false, -1.f, 0, 120.f);
		}
		for (int32 Local = Claim.WantedFirst; Tracks.IsValidIndex(Claim.WantedTrack) && Local < Claim.WantedLast; ++Local)
		{
			const int32 Sample = Tracks[Claim.WantedTrack].First + Local;
			DrawDebugLine(GetWorld(), Samples[Sample].Location + Lift * 1.5f, Samples[Sample + 1].Location + Lift * 1.5f, FColor::Red, false, -1.f, 0, 50.f);
		}
	}
#endif
}

FString UTaxiNetworkSubsystem::Describe()
{
	EnsureBuilt();
	FString Text = FString::Printf(TEXT("Taxi network: %d routes, %.1f km two-way in %d stretches, %.1f km at %d crossings\n"), Tracks.Num(),
		TwoWaySamples * TrackStepCm / 100000.f, TwoWays.Num(), CrossingSamples * TrackStepCm / 100000.f, Crossings.Num());
	const float Now = GetNow();
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Claim = Pair.Value;
		const ATaxiRoute* Route = Tracks.IsValidIndex(Claim.Track) ? Tracks[Claim.Track].Route.Get() : nullptr;
		Text += FString::Printf(TEXT("  %-8s %-36s %6.0f - %6.0f m"), *NameOf(Pair.Key), Route ? *Route->RouteTag.ToString() : TEXT("(none)"),
			Route ? SampleCm(Claim.First) / 100.f : 0.f, Route ? SampleCm(Claim.Last) / 100.f : 0.f);
		if (Claim.WaitingSince >= 0.f)
		{
			Text += FString::Printf(TEXT("  waits %.0f s %s %s"), Now - Claim.WaitingSince, Claim.WantedTrack != INDEX_NONE ? TEXT("for") : TEXT("behind"),
				*NameOf(Claim.Blocker));
		}
		Text += TEXT("\n");
	}
	Text += FString::Printf(TEXT("Collision monitor: %d overlaps, %d deadlocks since Play"), OverlapCount, DeadlockCount);
	return Text;
}

void UTaxiNetworkSubsystem::Plot(const FString& Name, const FVector& Center, float HalfSizeCm)
{
	EnsureBuilt();
	const int32 Size = 1600;
	TArray<FColor> Pixels;
	Pixels.Init(FColor(18, 20, 26), Size * Size);
	const float Scale = Size / (2.f * FMath::Max(HalfSizeCm, 1000.f));
	auto Paint = [&](const FVector& Location, const FColor& Color, int32 Radius)
	{
		const int32 CenterX = FMath::RoundToInt((Location.X - Center.X) * Scale + Size * 0.5f);
		const int32 CenterY = FMath::RoundToInt((Location.Y - Center.Y) * Scale + Size * 0.5f);
		for (int32 Y = CenterY - Radius; Y <= CenterY + Radius; ++Y)
		{
			for (int32 X = CenterX - Radius; X <= CenterX + Radius; ++X)
			{
				if (X >= 0 && Y >= 0 && X < Size && Y < Size)
				{
					Pixels[Y * Size + X] = Color;
				}
			}
		}
	};
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		if (Tracks[SampleTrack[Index]].bGone)
		{
			continue;
		}
		const uint8 Flags = SampleFlags.IsValidIndex(Index) ? SampleFlags[Index] : 0;
		Paint(Samples[Index].Location, (Flags & 2) ? FColor(150, 70, 170) : (Flags & 1) ? FColor(150, 130, 40) : FColor(85, 85, 85), 0);
	}
	for (const TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		const FClaim& Claim = Pair.Value;
		const FColor Color = FLinearColor::MakeFromHSV8(uint8(GetTypeHash(Pair.Key) * 47), 190, 255).ToFColor(true);
		for (int32 Local = Claim.First; Tracks.IsValidIndex(Claim.Track) && Local <= Claim.Last; ++Local)
		{
			Paint(Samples[Tracks[Claim.Track].First + Local].Location, Color, 2);
		}
		for (int32 Local = Claim.WantedFirst; Tracks.IsValidIndex(Claim.WantedTrack) && Local <= Claim.WantedLast; ++Local)
		{
			Paint(Samples[Tracks[Claim.WantedTrack].First + Local].Location, FColor::Red, 1);
		}
	}
	// Every aircraft: main gear, and a dot 20 m ahead of it for the heading
	if (const UTrafficSubsystem* Traffic = GetWorld()->GetSubsystem<UTrafficSubsystem>())
	{
		for (const AActor* Aircraft : Traffic->GetAllAircraft())
		{
			Paint(Aircraft->GetActorLocation(), FColor::White, 4);
			Paint(Aircraft->GetActorLocation() + Aircraft->GetActorForwardVector() * 2000.f, FColor::White, 1);
		}
	}
	TArray64<uint8> Png;
	FImageUtils::PNGCompressImageArray(Size, Size, Pixels, Png);
	const FString File = FPaths::ProjectSavedDir() / TEXT("ATC") / Name + TEXT(".png");
	FFileHelper::SaveArrayToFile(Png, *File);
	UE_LOG(LogATC, Display, TEXT("Taxi network picture: %s"), *File);
}

void UTaxiNetworkSubsystem::CountFlags()
{
	TwoWaySamples = 0;
	CrossingSamples = 0;
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		if (!Tracks[SampleTrack[Index]].bGone)
		{
			TwoWaySamples += (SampleFlags[Index] & 1) ? 1 : 0;
			CrossingSamples += (SampleFlags[Index] & 2) ? 1 : 0;
		}
	}
}

bool UTaxiNetworkSubsystem::IsPending(const ATaxiRoute* Route) const
{
	return Route && ((Job.IsValid() && Job->Route.Get() == Route)
		|| PendingAdds.ContainsByPredicate([Route](const TWeakObjectPtr<ATaxiRoute>& Entry) { return Entry.Get() == Route; }));
}

void UTaxiNetworkSubsystem::FinishAdds(const ATaxiRoute* Until)
{
	StepAdds(-1.0, Until);
}

void UTaxiNetworkSubsystem::StepAdds(double BudgetSeconds, const ATaxiRoute* Until)
{
	if (bDirty)
	{
		return;
	}
	CSV_SCOPED_TIMING_STAT_EXCLUSIVE(ATC_NetworkAdd);
	const double Deadline = BudgetSeconds < 0.0 ? DBL_MAX : FPlatformTime::Seconds() + BudgetSeconds;
	while (true)
	{
		// The next route in line: one that is still there and not known yet
		while (!Job.IsValid() && PendingAdds.Num() > 0)
		{
			ATaxiRoute* Route = PendingAdds[0].Get();
			PendingAdds.RemoveAt(0);
			if (Route && Route->GetLength() >= TrackStepCm && !TrackOf.Contains(Route))
			{
				Job = MakeUnique<FAddJob>();
				Job->Route = Route;
				Job->Length = Route->GetLength();
				Job->Num = 2 * OutsideSamples + FMath::FloorToInt(Job->Length / TrackStepCm) + 1;
			}
		}
		if (!Job.IsValid())
		{
			return;
		}
		const ATaxiRoute* Route = Job->Route.Get();
		const double StepStart = FPlatformTime::Seconds();
		const int32 StartPhase = Job->Phase;
		const int32 StartNext = Job->Next;
		const bool bDone = StepAddJob(Deadline);
		if (Job.IsValid())
		{
			const double Spent = FPlatformTime::Seconds() - StepStart;
			FAddJob& J = *Job;
			J.Seconds += Spent;
			J.LongestPhase = Spent > J.LongestSeconds ? StartPhase : J.LongestPhase;
			J.LongestSeconds = FMath::Max(J.LongestSeconds, Spent);
			++J.Steps;
			if (Deadline < DBL_MAX && Spent > 0.008)
			{
				UE_LOG(LogATC, Display, TEXT("Taxi network: a slow step adding %s: %.1f ms, from phase %d at %d to phase %d at %d"),
					Route ? *Route->RouteTag.ToString() : TEXT("?"), Spent * 1000.0, StartPhase, StartNext, J.Phase, J.Next);
			}
			if (J.Phase == FAddJob::Done)
			{
				UE_LOG(LogATC, Display, TEXT("Taxi network: route %s added (%.1f km, %d samples of other routes know it, %d other routes collected again) in %.1f ms over %d frames, at most %.1f ms in one (phase %d)"),
					Route ? *Route->RouteTag.ToString() : TEXT("?"), J.Length / 100000.f, AddedTracks.FindChecked(J.TrackIndex).Known.Num(), J.Refresh.Num() - 1,
					J.Seconds * 1000.0, J.Steps, J.LongestSeconds * 1000.0, J.LongestPhase);
				Job.Reset();
			}
		}
		if (!bDone)
		{
			if (Deadline < DBL_MAX)
			{
				return;   // the rest in the next frame
			}
			continue;
		}
		if ((Until && Route == Until) || FPlatformTime::Seconds() >= Deadline)
		{
			return;
		}
	}
}

bool UTaxiNetworkSubsystem::StepAddJob(double Deadline)
{
	FAddJob& J = *Job;
	auto OutOfTime = [Deadline]() { return FPlatformTime::Seconds() >= Deadline; };
	enum : uint8 { KnowsThis = 1, CrossedByThis = 2, SameWayOpposite = 4 };
	auto Note = [&J, this](int32 Mine, int32 Other)
	{
		if (!(J.State[Other] & KnowsThis))
		{
			J.State[Other] |= KnowsThis;
			J.Known.Add(Other);
		}
		if (Tracks[SampleTrack[Other]].bAdded)
		{
			J.KnownBy.Add({ SampleTrack[Other], Mine });
		}
	};
	// Per other route, for the sample of this one at hand (Stamp): where it is in that sample's list, and how far
	auto Nearest = [&J](int32 Local, int32 OtherTrack, float DistanceSquared, TFunctionRef<int32()> Add, TFunctionRef<void(int32)> Move)
	{
		if (J.Stamp[OtherTrack] != Local)
		{
			J.Stamp[OtherTrack] = Local;
			J.Slot[OtherTrack] = Add();
			J.SlotDistance[OtherTrack] = DistanceSquared;
		}
		else if (DistanceSquared < J.SlotDistance[OtherTrack])
		{
			Move(J.Slot[OtherTrack]);
			J.SlotDistance[OtherTrack] = DistanceSquared;
		}
	};

	// 0. Its samples (kept aside: nothing of it is in the network before step 3)
	if (J.Phase == 0)
	{
		const ATaxiRoute* Route = J.Route.Get();
		if (!Route)
		{
			Job.Reset();
			return true;
		}
		while (J.Next < J.Num)
		{
			const float Cm = SampleCm(J.Next++);
			FSample& Sample = J.Mine.AddDefaulted_GetRef();
			Sample.Location = Route->GetLocationAt(Cm);
			Sample.Direction = (Route->GetLocationAt(Cm + 100.f) - Route->GetLocationAt(Cm - 100.f)).GetSafeNormal2D();
			if ((J.Next & 15) == 0 && OutOfTime())
			{
				return false;
			}
		}
		// Per sample of the other routes (flat arrays, not sets: a busy taxiway has a hundred routes on it): the nearest
		// sample of this route on the same piece of taxiway and the nearest one the other way (-1: none), and what it is.
		// Those of the last route added, clean again: only the samples added since get their -1 and 0
		const int32 AllSamples = Samples.Num();
		J.CoincideLocal = MoveTemp(Spare.CoincideLocal);
		J.PairLocal = MoveTemp(Spare.PairLocal);
		J.CoincideDistance = MoveTemp(Spare.CoincideDistance);
		J.PairDistance = MoveTemp(Spare.PairDistance);
		J.State = MoveTemp(Spare.State);
		SizeScratch(J.CoincideLocal, AllSamples, int32(INDEX_NONE));
		SizeScratch(J.PairLocal, AllSamples, int32(INDEX_NONE));
		SizeScratch(J.CoincideDistance, AllSamples, 0.f);
		SizeScratch(J.PairDistance, AllSamples, 0.f);
		SizeScratch(J.State, AllSamples, uint8(0));
		J.Stamp.Init(INDEX_NONE, Tracks.Num());
		J.Slot.SetNumUninitialized(Tracks.Num());
		J.SlotDistance.SetNumUninitialized(Tracks.Num());
		J.ThroughStamp.Init(INDEX_NONE, Tracks.Num());
		J.Through.SetNum(J.Num);
		J.Pairs.SetNum(J.Num);
		J.CrossingMine.SetNumZeroed(J.Num);
		J.Phase = 1;
		J.Next = 0;
		return false;   // the routes through them from the beginning of a frame
	}

	// 1. Which routes run through each new sample, and the new route through theirs (the same rules as the full build)
	if (J.Phase == 1)
	{
		while (J.Next < J.Num)
		{
			const int32 Local = J.Next++;
			const FSample& Mine = J.Mine[Local];
			TArray<FCoincident, TInlineAllocator<2>>& Through = J.Through[Local];
			const FIntPoint Center = CellOf(Mine.Location, GridCm);
			for (int32 X = -1; X <= 1; ++X)
			{
				for (int32 Y = -1; Y <= 1; ++Y)
				{
					const TArray<int32>* Cell = CellInReach(Mine.Location, Center + FIntPoint(X, Y), GridCm, CoincideCm) ? SampleGrid.Find(Center + FIntPoint(X, Y)) : nullptr;
					for (const int32 Other : Cell ? *Cell : TArray<int32>())
					{
						const int32 OtherTrack = SampleTrack[Other];
						const float Dot = Mine.Direction | Samples[Other].Direction;
						const float DistanceSquared = FVector::DistSquared2D(Mine.Location, Samples[Other].Location);
						if (DistanceSquared > CoincideCm * CoincideCm || FMath::Abs(Dot) < 0.9f)
						{
							continue;
						}
						const int32 OtherLocal = Other - Tracks[OtherTrack].First;
						Nearest(Local, OtherTrack, DistanceSquared,
							[&]() { return Through.Add({ OtherTrack, OtherLocal, Dot < 0.f }); },
							[&](int32 At) { Through[At].Local = OtherLocal; Through[At].bOpposite = Dot < 0.f; });
						if (J.CoincideLocal[Other] == INDEX_NONE || DistanceSquared < J.CoincideDistance[Other])
						{
							J.CoincideLocal[Other] = Local;
							J.CoincideDistance[Other] = DistanceSquared;
							J.State[Other] = (J.State[Other] & ~SameWayOpposite) | (Dot < 0.f ? SameWayOpposite : 0);
						}
						Note(Local, Other);
					}
				}
			}
			if (OutOfTime())
			{
				return false;
			}
		}
		J.Stamp.Init(INDEX_NONE, Tracks.Num());
		J.Phase = 2;
		J.Next = 0;
	}

	// 2. Two-way (another route close by the other way) and crossings (another taxiway at an angle within 50 m), both ways round
	if (J.Phase == 2)
	{
		const float CrossCos = FMath::Cos(FMath::DegreesToRadians(10.f));
		const int32 Range = FMath::CeilToInt(TwoWayRadiusCm / CoarseCm);
		while (J.Next < J.Num)
		{
			const int32 Local = J.Next++;
			const FSample& Mine = J.Mine[Local];
			for (const FCoincident& Entry : J.Through[Local])
			{
				J.ThroughStamp[Entry.Track] = Local;   // routes that run through this sample (Relation >= 0)
			}
			TArray<FOppositePair>& Pairs = J.Pairs[Local];
			const FIntPoint Center = CellOf(Mine.Location, CoarseCm);
			for (int32 X = -Range; X <= Range; ++X)
			{
				for (int32 Y = -Range; Y <= Range; ++Y)
				{
					const TArray<int32>* Cell = CellInReach(Mine.Location, Center + FIntPoint(X, Y), CoarseCm, TwoWayRadiusCm) ? CoarseGrid.Find(Center + FIntPoint(X, Y)) : nullptr;
					for (const int32 Other : Cell ? *Cell : TArray<int32>())
					{
						const int32 OtherTrack = SampleTrack[Other];
						const float DistanceSquared = FVector::DistSquared2D(Mine.Location, Samples[Other].Location);
						if (DistanceSquared > TwoWayRadiusCm * TwoWayRadiusCm)
						{
							continue;
						}
						const float Dot = Mine.Direction | Samples[Other].Direction;
						if (Dot <= (DistanceSquared < CoincideCm * CoincideCm ? SameLaneDot : ParallelDot))
						{
							const int32 OtherLocal = Other - Tracks[OtherTrack].First;
							Nearest(Local, OtherTrack, DistanceSquared,
								[&]() { return Pairs.Add({ Local, OtherTrack, OtherLocal }); },
								[&](int32 At) { Pairs[At].OtherLocal = OtherLocal; });
							if (J.PairLocal[Other] == INDEX_NONE || DistanceSquared < J.PairDistance[Other])
							{
								J.PairLocal[Other] = Local;
								J.PairDistance[Other] = DistanceSquared;
							}
							Note(Local, Other);
						}
						if (DistanceSquared < CrossingRadiusCm * CrossingRadiusCm && FMath::Abs(Dot) < CrossCos)
						{
							// A route that bends away from another where it still runs through it is a shared curve, not a crossing
							if (!(J.State[Other] & CrossedByThis) && J.ThroughStamp[OtherTrack] != Local)
							{
								J.State[Other] |= CrossedByThis;
								J.Crossed.Add(Other);
							}
							if (J.CoincideLocal[Other] == INDEX_NONE)   // this route does not run through the other there
							{
								if (Tracks[OtherTrack].bAdded)
								{
									J.CrossedBy.Add({ OtherTrack, Local });
								}
								else
								{
									J.CrossingMine[Local] = 1;
								}
							}
						}
					}
				}
			}
			if (OutOfTime())
			{
				return false;
			}
		}
		J.Phase = 3;
		J.Next = 0;
		return false;   // writing in starts at the beginning of a frame
	}

	// 3. Into the network: its samples and what it found about them. From here on the job is finished before anything else
	// changes the network (RemoveRoute)
	if (J.Phase == 3)
	{
		J.TrackIndex = Tracks.Num();
		FTrack& Track = Tracks.AddDefaulted_GetRef();
		Track.Route = J.Route;
		Track.First = Samples.Num();
		Track.Num = J.Num;
		Track.bAdded = true;
		J.First = Track.First;
		for (int32 Local = 0; Local < J.Num; ++Local)
		{
			const int32 Index = Samples.Add(J.Mine[Local]);
			SampleTrack.Add(J.TrackIndex);
			SampleFlags.Add(0);
			BaseCrossing.Add(J.CrossingMine[Local]);
			AddedCrossings.Add(0);
			PairsOf.Add(MoveTemp(J.Pairs[Local]));
			CoincidentStart.Add(Coincident.Num());   // its coincidences go to ExtraCoincident
			SampleGrid.FindOrAdd(CellOf(J.Mine[Local].Location, GridCm)).Add(Index);
			CoarseGrid.FindOrAdd(CellOf(J.Mine[Local].Location, CoarseCm)).Add(Index);
			if (J.Through[Local].Num() > 0)
			{
				ExtraCoincident.Add(Index, J.Through[Local]);
			}
		}
		J.Phase = 4;
		J.Next = 0;
		if (OutOfTime())
		{
			return false;
		}
	}

	// 4. What the other routes learn: this one through their samples, and the other way close by
	if (J.Phase == 4)
	{
		while (J.Next < J.Known.Num())
		{
			const int32 Other = J.Known[J.Next++];
			if (J.CoincideLocal[Other] != INDEX_NONE)
			{
				ExtraCoincident.FindOrAdd(Other).Add({ J.TrackIndex, J.CoincideLocal[Other], (J.State[Other] & SameWayOpposite) != 0 });
			}
			if (J.PairLocal[Other] != INDEX_NONE)
			{
				PairsOf[Other].Add({ Other - Tracks[SampleTrack[Other]].First, J.TrackIndex, J.PairLocal[Other] });
				J.Paired.Add(Other);
			}
			if ((J.Next & 255) == 0 && OutOfTime())
			{
				return false;
			}
		}
		J.Phase = 5;
		return false;
	}

	// 5. Its crossings, and what the other routes added during play learn about it
	if (J.Phase == 5)
	{
		for (const int32 Sample : J.Crossed)
		{
			++AddedCrossings[Sample];
		}
		for (const TPair<int32, int32>& Entry : J.CrossedBy)
		{
			++AddedCrossings[J.First + Entry.Value];
			AddedTracks.FindChecked(Entry.Key).Crossed.Add(J.First + Entry.Value);
		}
		for (const TPair<int32, int32>& Entry : J.KnownBy)
		{
			AddedTracks.FindChecked(Entry.Key).Known.Add(J.First + Entry.Value);
		}
		J.Phase = 6;
		J.Next = 0;
		if (OutOfTime())
		{
			return false;
		}
	}

	// 6. Only routes where a sample becomes two-way or a crossing collect their stretches again; elsewhere the new pairs go
	// straight into the two-way stretches they already lie in (7)
	if (J.Phase == 6)
	{
		while (J.Next < J.Known.Num() + J.Crossed.Num())
		{
			const int32 At = J.Next++;
			const int32 Sample = At < J.Known.Num() ? J.Known[At] : J.Crossed[At - J.Known.Num()];
			const FTrack& Other = Tracks[SampleTrack[Sample]];
			if (FlagsOf(Sample) != SampleFlags[Sample] || (J.PairLocal[Sample] != INDEX_NONE && Other.TwoWay[Sample - Other.First] == INDEX_NONE))
			{
				J.RefreshSet.Add(SampleTrack[Sample]);
			}
			if ((J.Next & 255) == 0 && OutOfTime())
			{
				return false;
			}
		}
		J.Phase = 7;
		J.Next = 0;
	}

	// 7. The new pairs into the stretches of the routes that are not collected again
	if (J.Phase == 7)
	{
		while (J.Next < J.Paired.Num())
		{
			const int32 Sample = J.Paired[J.Next++];
			if (!J.RefreshSet.Contains(SampleTrack[Sample]))
			{
				const FTrack& Other = Tracks[SampleTrack[Sample]];
				TwoWays[Other.TwoWay[Sample - Other.First]].Pairs.Add(PairsOf[Sample].Last());
			}
			if ((J.Next & 255) == 0 && OutOfTime())
			{
				return false;
			}
		}
		J.Refresh = { J.TrackIndex };
		J.Refresh.Append(J.RefreshSet.Array());
		J.Phase = 8;
		J.Next = 0;
		if (OutOfTime())
		{
			return false;
		}
	}

	// 8. The stretches of this route, and of the others where it made a new two-way stretch or crossing, one route at a time
	if (J.Phase == 8)
	{
		while (J.Next < J.Refresh.Num())
		{
			RefreshTracks({ J.Refresh[J.Next++] });
			if (OutOfTime())
			{
				return false;
			}
		}
		J.Phase = 9;
	}

	// 9. Known: from now on it can be asked about
	KeepScratch(J);
	FAddedTrack& Info = AddedTracks.Add(J.TrackIndex);
	Info.Known = MoveTemp(J.Known);
	Info.Crossed = MoveTemp(J.Crossed);
	if (ATaxiRoute* Route = J.Route.Get())
	{
		TrackOf.Add(Route, J.TrackIndex);
	}
	CountFlags();
	J.Phase = FAddJob::Done;
	return true;
}

void UTaxiNetworkSubsystem::KeepScratch(FAddJob& J)
{
	if (J.CoincideLocal.Num() == 0)
	{
		return;   // not taken yet
	}
	// Every sample the job set something of is in Known (coincidence, two-way) or Crossed
	for (const TArray<int32>* List : { &J.Known, &J.Crossed })
	{
		for (const int32 Sample : *List)
		{
			J.CoincideLocal[Sample] = INDEX_NONE;
			J.PairLocal[Sample] = INDEX_NONE;
			J.State[Sample] = 0;
		}
	}
	Spare.CoincideLocal = MoveTemp(J.CoincideLocal);
	Spare.PairLocal = MoveTemp(J.PairLocal);
	Spare.CoincideDistance = MoveTemp(J.CoincideDistance);
	Spare.PairDistance = MoveTemp(J.PairDistance);
	Spare.State = MoveTemp(J.State);
}

uint8 UTaxiNetworkSubsystem::FlagsOf(int32 Sample) const
{
	return uint8((PairsOf[Sample].Num() > 0 ? 1 : 0) | (BaseCrossing[Sample] || AddedCrossings[Sample] > 0 ? 2 : 0));
}

void UTaxiNetworkSubsystem::RemoveRoute(ATaxiRoute* Route)
{
	PendingAdds.RemoveAll([Route](const TWeakObjectPtr<ATaxiRoute>& Entry) { return !Entry.IsValid() || Entry.Get() == Route; });
	if (Job.IsValid() && !bDirty)
	{
		if (Job->Route.Get() == Route && Job->Phase < 3)
		{
			KeepScratch(*Job);
			Job.Reset();   // nothing of it is in the network yet
			return;
		}
		// Half written in: finish it, so the network is whole before something leaves it
		while (Job.IsValid())
		{
			StepAddJob(DBL_MAX);
			if (Job.IsValid() && Job->Phase == FAddJob::Done)
			{
				Job.Reset();
			}
		}
	}
	const int32 TrackIndex = bDirty ? INDEX_NONE : FindTrack(Route);
	if (TrackIndex == INDEX_NONE)
	{
		return;
	}
	if (GetWorld() && GetWorld()->bIsTearingDown)
	{
		MarkDirty();   // the world ends: nothing to keep up to date
		return;
	}
	const double StartSeconds = FPlatformTime::Seconds();
	// A route of the full build has no list of what it told the others: looked up now. Until 23-12-2026 the whole network
	// was built again instead, in one frame: when busy about every 20 s, 1.3 s on average and up to 3.6 s, a frozen
	// picture in the headset (audit B2, Phase 4 long run)
	const bool bOfBuild = !Tracks[TrackIndex].bAdded;
	const FAddedTrack Touched = bOfBuild ? FindTouched(TrackIndex) : FAddedTrack();
	const FAddedTrack* Info = bOfBuild ? &Touched : AddedTracks.Find(TrackIndex);
	if (!Info)
	{
		MarkDirty();   // not expected: build again at the next request
		return;
	}
	TArray<int32> Unpaired;
	for (const int32 Sample : Info->Known)
	{
		// The full build's routes through a sample are one flat array: an entry of this route stays, pointing nowhere
		for (int32 Entry = CoincidentStart[Sample]; bOfBuild && Entry < CoincidentStart[Sample + 1]; ++Entry)
		{
			Coincident[Entry].Track = Coincident[Entry].Track == TrackIndex ? int32(INDEX_NONE) : Coincident[Entry].Track;
		}
		if (TArray<FCoincident, TInlineAllocator<2>>* List = ExtraCoincident.Find(Sample))
		{
			List->RemoveAll([TrackIndex](const FCoincident& Entry) { return Entry.Track == TrackIndex; });
			if (List->IsEmpty())
			{
				ExtraCoincident.Remove(Sample);
			}
		}
		if (PairsOf[Sample].RemoveAll([TrackIndex](const FOppositePair& Pair) { return Pair.OtherTrack == TrackIndex; }) > 0)
		{
			Unpaired.Add(Sample);
		}
	}
	for (const int32 Sample : Info->Crossed)
	{
		if (!bOfBuild)
		{
			AddedCrossings[Sample] = AddedCrossings[Sample] > 0 ? AddedCrossings[Sample] - 1 : 0;
		}
		else if (BaseCrossing[Sample])
		{
			// The full build only noted "crossed": still so by another of its routes?
			BaseCrossing[Sample] = CrossedByBase(Sample, TrackIndex) ? 1 : 0;
		}
	}
	// Only routes where a sample stops being two-way or a crossing are collected again; elsewhere the pairs with this
	// route just leave their two-way stretches
	TSet<int32> Refresh;
	for (const TArray<int32>* List : { &Info->Known, &Info->Crossed })
	{
		for (const int32 Sample : *List)
		{
			if (!Tracks[SampleTrack[Sample]].bGone && SampleTrack[Sample] != TrackIndex && FlagsOf(Sample) != SampleFlags[Sample])
			{
				Refresh.Add(SampleTrack[Sample]);
			}
		}
	}
	TSet<int32> Cleaned;
	for (const int32 Sample : Unpaired)
	{
		const FTrack& Other = Tracks[SampleTrack[Sample]];
		const int32 Stretch = Other.bGone || SampleTrack[Sample] == TrackIndex || Refresh.Contains(SampleTrack[Sample]) ? INDEX_NONE : Other.TwoWay[Sample - Other.First];
		if (Stretch != INDEX_NONE && !Cleaned.Contains(Stretch))
		{
			Cleaned.Add(Stretch);
			TwoWays[Stretch].Pairs.RemoveAll([TrackIndex](const FOppositePair& Pair) { return Pair.OtherTrack == TrackIndex; });
		}
	}

	// Who was on it or waited for it lets go
	for (TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		FClaim& Claim = Pair.Value;
		if (Claim.Track == TrackIndex)
		{
			ClearHeld(Pair.Key, Claim);
			Claim.Locks.Reset();
		}
		Claim.Reserved.RemoveAll([TrackIndex](const FClaim::FReserved& Ahead) { return Ahead.Track == TrackIndex; });
		if (Claim.WantedTrack == TrackIndex)
		{
			Claim.WaitingSince = -1.f;
			Claim.WantedTrack = INDEX_NONE;
			Claim.WantedTwoWay = INDEX_NONE;
		}
	}

	// Its own samples and stretches
	FTrack& Track = Tracks[TrackIndex];
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		const int32 Sample = Track.First + Local;
		ExtraCoincident.Remove(Sample);
		PairsOf[Sample].Empty();
		SampleFlags[Sample] = 0;
		BaseCrossing[Sample] = 0;
		AddedCrossings[Sample] = 0;
		if (TArray<int32>* Cell = SampleGrid.Find(CellOf(Samples[Sample].Location, GridCm)))
		{
			Cell->RemoveSwap(Sample);
		}
		if (TArray<int32>* Cell = CoarseGrid.Find(CellOf(Samples[Sample].Location, CoarseCm)))
		{
			Cell->RemoveSwap(Sample);
		}
	}
	for (const int32 Old : Track.TwoWay)
	{
		if (Old != INDEX_NONE)
		{
			TwoWays[Old].Pairs.Empty();
			TwoWays[Old].First = 0;
			TwoWays[Old].Last = -1;
		}
	}
	for (const int32 Old : Track.Crossing)
	{
		if (Old != INDEX_NONE)
		{
			Crossings[Old].First = 0;
			Crossings[Old].Last = -1;
		}
	}
	Track.TwoWay.Empty();
	Track.Crossing.Empty();
	Track.bGone = true;
	Track.Route = nullptr;
	TrackOf.Remove(Route);
	AddedTracks.Remove(TrackIndex);
	Refresh.Remove(TrackIndex);
	RefreshTracks(Refresh);
	CountFlags();
	UE_LOG(LogATC, Display, TEXT("Taxi network: route %s removed (%d other routes collected again%s) in %.1f ms"), Route ? *Route->RouteTag.ToString() : TEXT("?"),
		Refresh.Num(), bOfBuild ? TEXT(", a route of the full build") : TEXT(""), (FPlatformTime::Seconds() - StartSeconds) * 1000.0);
}

void UTaxiNetworkSubsystem::RefreshTracks(const TSet<int32>& Refresh)
{
	TSet<int32> OldTwoWays, OldCrossings;
	for (const int32 TrackIndex : Refresh)
	{
		FTrack& Track = Tracks[TrackIndex];
		if (Track.bGone)
		{
			continue;
		}
		for (int32 Local = 0; Local < Track.Num; ++Local)
		{
			const int32 Sample = Track.First + Local;
			SampleFlags[Sample] = FlagsOf(Sample);
		}
		for (const int32 Old : Track.TwoWay)
		{
			if (Old != INDEX_NONE)
			{
				OldTwoWays.Add(Old);
			}
		}
		for (const int32 Old : Track.Crossing)
		{
			if (Old != INDEX_NONE)
			{
				OldCrossings.Add(Old);
			}
		}
		CollectStretches(TrackIndex);
	}

	// The new stretches over the places of an old one (still as it was: the old ones go at the end)
	auto Remap = [this](int32 TrackIndex, int32 Old, int32 From, TFunctionRef<void(int32)> Add)
	{
		const FTrack& Track = Tracks[TrackIndex];
		const FStretch& Was = TwoWays[Old];
		for (int32 Local = FMath::Max3(Was.First, From, 0); Local <= FMath::Min(Was.Last, Track.Num - 1); ++Local)
		{
			if (Track.TwoWay[Local] != INDEX_NONE)
			{
				Add(Track.TwoWay[Local]);
			}
		}
	};
	for (TPair<TObjectKey<AActor>, FClaim>& Pair : Claims)
	{
		FClaim& Claim = Pair.Value;
		if (Refresh.Contains(Claim.Track) && !Tracks[Claim.Track].bGone)
		{
			TArray<int32, TInlineAllocator<2>> Locks;
			for (const int32 Old : Claim.Locks)
			{
				Remap(Claim.Track, Old, 0, [&Locks](int32 New) { Locks.AddUnique(New); });
			}
			Claim.Locks = Locks;
			// A two-way stretch that is new where it stands: it is there first
			LockUnder(Claim, Claim.First, Claim.Last);
		}
		TArray<FClaim::FReserved, TInlineAllocator<2>> Reserved;
		for (const FClaim::FReserved& Ahead : Claim.Reserved)
		{
			if (!Refresh.Contains(Ahead.Track))
			{
				Reserved.Add(Ahead);
				continue;
			}
			Remap(Ahead.Track, Ahead.TwoWay, Ahead.From, [&Reserved, &Ahead](int32 New)
			{
				if (!Reserved.ContainsByPredicate([&Ahead, New](const FClaim::FReserved& Entry) { return Entry.Track == Ahead.Track && Entry.TwoWay == New; }))
				{
					Reserved.Add({ Ahead.Track, New, Ahead.From });
				}
			});
		}
		Claim.Reserved = Reserved;
		if (Claim.WantedTwoWay != INDEX_NONE && Refresh.Contains(Claim.WantedTrack) && Tracks[Claim.WantedTrack].TwoWay.IsValidIndex(Claim.WantedFirst))
		{
			Claim.WantedTwoWay = Tracks[Claim.WantedTrack].TwoWay[Claim.WantedFirst];
		}
	}
	for (const int32 Old : OldTwoWays)
	{
		TwoWays[Old].Pairs.Empty();
		TwoWays[Old].First = 0;
		TwoWays[Old].Last = -1;
	}
	for (const int32 Old : OldCrossings)
	{
		Crossings[Old].First = 0;
		Crossings[Old].Last = -1;
	}
}

FString UTaxiNetworkSubsystem::Fingerprint(const ATaxiRoute* Route)
{
	EnsureBuilt();
	FinishAdds();
	const int32 TrackIndex = FindTrack(Route);
	if (TrackIndex == INDEX_NONE)
	{
		return TEXT("(not in the network)");
	}
	const FTrack& Track = Tracks[TrackIndex];
	auto NameOfTrack = [this](int32 Other)
	{
		const ATaxiRoute* Of = Tracks.IsValidIndex(Other) ? Tracks[Other].Route.Get() : nullptr;
		return Of ? Of->GetName() : FString(TEXT("?"));
	};
	FString Text;
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		Text += FString::Printf(TEXT("%d"), SampleFlags[Track.First + Local]);
	}
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		const int32 Sample = Track.First + Local;
		TArray<FString> Through;
		for (int32 Entry = CoincidentStart[Sample]; Entry < CoincidentStart[Sample + 1]; ++Entry)
		{
			if (Coincident[Entry].Track == INDEX_NONE)
			{
				continue;   // a route of the full build taken away
			}
			Through.Add(FString::Printf(TEXT("%s:%d%s"), *NameOfTrack(Coincident[Entry].Track), Coincident[Entry].Local, Coincident[Entry].bOpposite ? TEXT("o") : TEXT("")));
		}
		if (const TArray<FCoincident, TInlineAllocator<2>>* Extra = ExtraCoincident.Find(Sample))
		{
			for (const FCoincident& Entry : *Extra)
			{
				Through.Add(FString::Printf(TEXT("%s:%d%s"), *NameOfTrack(Entry.Track), Entry.Local, Entry.bOpposite ? TEXT("o") : TEXT("")));
			}
		}
		Through.Sort();
		if (Through.Num() > 0)
		{
			Text += FString::Printf(TEXT("\n c%d %s"), Local, *FString::Join(Through, TEXT(" ")));
		}
	}
	TArray<int32> Seen;
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		const int32 Index = Track.TwoWay.IsValidIndex(Local) ? Track.TwoWay[Local] : INDEX_NONE;
		if (Index == INDEX_NONE || Seen.Contains(Index))
		{
			continue;
		}
		Seen.Add(Index);
		TArray<FString> Partners;
		for (const FOppositePair& Pair : TwoWays[Index].Pairs)
		{
			Partners.Add(FString::Printf(TEXT("%d>%s:%d"), Pair.Local, *NameOfTrack(Pair.OtherTrack), Pair.OtherLocal));
		}
		Partners.Sort();
		Text += FString::Printf(TEXT("\n w%d-%d %s"), TwoWays[Index].First, TwoWays[Index].Last, *FString::Join(Partners, TEXT(" ")));
	}
	Seen.Reset();
	for (int32 Local = 0; Local < Track.Num; ++Local)
	{
		const int32 Index = Track.Crossing.IsValidIndex(Local) ? Track.Crossing[Local] : INDEX_NONE;
		if (Index != INDEX_NONE && !Seen.Contains(Index))
		{
			Seen.Add(Index);
			Text += FString::Printf(TEXT("\n x%d-%d"), Crossings[Index].First, Crossings[Index].Last);
		}
	}
	return Text;
}
