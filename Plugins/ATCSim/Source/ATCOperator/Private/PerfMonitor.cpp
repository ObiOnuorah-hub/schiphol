#include "PerfMonitor.h"
#include "ATCUnits.h"
#include "GMICameraSubsystem.h"
#include "OperatorSubsystem.h"
#include "ATCOperatorTypes.h"
#include "AirportSubsystem.h"
#include "Engine/GameInstance.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "UnrealClient.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "RenderCore.h"
#include "RHI.h"
#include "StereoRendering.h"

namespace
{
	TAutoConsoleVariable<float> CVarPerfBudgetMs(TEXT("atc.PerfBudgetMs"), 0.f,
		TEXT("Frame budget of the performance monitor in ms; 0 (default): 11.11 (90 Hz) in a headset, otherwise 16.67 (60 Hz)"));

	TAutoConsoleVariable<int32> CVarPerfMonitor(TEXT("atc.PerfMonitor"), 1,
		TEXT("1 (default): the performance monitor keeps frame times and records warnings (ATC.Perf, the operator's status bar); 0: off"));

	constexpr double RecentSeconds = 10.0;
	constexpr float BucketMs = 0.1f;
	constexpr int32 Buckets = 2500;   // up to 250 ms, the rest in the last one

	float Percentile(TArray<float>& Sorted, float Share)
	{
		return Sorted.Num() > 0 ? Sorted[FMath::Clamp(FMath::FloorToInt32(Share * Sorted.Num()), 0, Sorted.Num() - 1)] : 0.f;
	}
}

FPerfStats FPerfStats::From(const TArray<FPerfFrame>& Frames, float BudgetMs)
{
	FPerfStats Stats;
	Stats.Frames = Frames.Num();
	if (Frames.Num() == 0)
	{
		return Stats;
	}
	TArray<float> Times;
	Times.Reserve(Frames.Num());
	double Sum = 0.0;
	for (const FPerfFrame& Frame : Frames)
	{
		Times.Add(Frame.FrameMs);
		Sum += Frame.FrameMs;
		Stats.GameMs += Frame.GameMs;
		Stats.RenderMs += Frame.RenderMs;
		Stats.GPUMs += Frame.GPUMs;
		Stats.OverBudget += Frame.FrameMs > BudgetMs ? 1 : 0;
	}
	Times.Sort();
	Stats.AvgMs = float(Sum / Frames.Num());
	Stats.Fps = Sum > 0.0 ? float(1000.0 * Frames.Num() / Sum) : 0.f;
	Stats.MedianMs = Percentile(Times, 0.5f);
	Stats.P95Ms = Percentile(Times, 0.95f);
	Stats.P99Ms = Percentile(Times, 0.99f);
	Stats.MaxMs = Times.Last();
	Stats.GameMs /= Frames.Num();
	Stats.RenderMs /= Frames.Num();
	Stats.GPUMs /= Frames.Num();
	return Stats;
}

bool UATCPerfMonitor::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UATCPerfMonitor::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UATCPerfMonitor, STATGROUP_Tickables);
}

float UATCPerfMonitor::GetBudgetMs() const
{
	const float Set = CVarPerfBudgetMs.GetValueOnGameThread();
	if (Set > 0.f)
	{
		return Set;
	}
	const bool bStereo = GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
	return bStereo ? 1000.f / 90.f : 1000.f / 60.f;
}

void UATCPerfMonitor::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	const double Now = FPlatformTime::Seconds();
	const double Last = LastTickTime;
	LastTickTime = Now;
	if (Last <= 0.0 || CVarPerfMonitor.GetValueOnGameThread() == 0)
	{
		return;
	}
	FPerfFrame Frame;
	Frame.Time = Now;
	Frame.FrameMs = float((Now - Last) * 1000.0);
	Frame.GameMs = FPlatformTime::ToMilliseconds(GGameThreadTime);
	Frame.RenderMs = FPlatformTime::ToMilliseconds(GRenderThreadTime);
	Frame.GPUMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles(0));
	if (const UGMICameraSubsystem* Cameras = GetWorld()->GetSubsystem<UGMICameraSubsystem>())
	{
		const uint64 Count = Cameras->GetCaptureCount();
		Frame.Captures = int32(Count - FMath::Min(LastCaptureCount, Count));
		LastCaptureCount = Count;
	}
	float MemoryMB = 0.f;
	if (Now - LastMemorySample >= 60.0)
	{
		LastMemorySample = Now;
		MemoryMB = float(FPlatformMemory::GetStats().UsedPhysical / (1024.0 * 1024.0));
	}
	AddFrame(Frame, MemoryMB);
}

void UATCPerfMonitor::AddFrame(const FPerfFrame& Frame, float UsedMemoryMB)
{
	const float Budget = GetBudgetMs();
	if (SessionFrames == 0)
	{
		SessionStart = Frame.Time;
		Histogram.Init(0, Buckets);
	}
	++SessionFrames;
	SessionFrameMs += Frame.FrameMs;
	SessionGameMs += Frame.GameMs;
	SessionRenderMs += Frame.RenderMs;
	SessionGPUMs += Frame.GPUMs;
	SessionMaxMs = FMath::Max(SessionMaxMs, Frame.FrameMs);
	SessionOverBudget += Frame.FrameMs > Budget ? 1 : 0;
	++Histogram[FMath::Clamp(FMath::FloorToInt32(Frame.FrameMs / BucketMs), 0, Buckets - 1)];

	Recent.Add(Frame);
	int32 Old = 0;
	while (Old < Recent.Num() && Frame.Time - Recent[Old].Time > RecentSeconds)
	{
		++Old;
	}
	if (Old > 0)
	{
		Recent.RemoveAt(0, Old, EAllowShrinking::No);
	}

	// One frame over 50 ms: a hitch the trainee sees (in a headset a jump)
	if (Frame.FrameMs > 50.f)
	{
		Warn(TEXT("Spike"), Frame, FString::Printf(TEXT("frame %.0f ms"), Frame.FrameMs));
	}
	// Repeated: 10 or more frames over twice the budget within 10 s
	int32 Slow = 0;
	for (const FPerfFrame& Each : Recent)
	{
		Slow += Each.FrameMs > 2.f * Budget ? 1 : 0;
	}
	if (Slow >= 10)
	{
		Warn(TEXT("RepeatedSpikes"), Frame, FString::Printf(TEXT("%d frames over %.1f ms in the last 10 s"), Slow, 2.f * Budget));
	}
	// The GPU at its budget for 10 s (at least 5 s of frames)
	if (Recent.Num() > 0 && Frame.Time - Recent[0].Time >= 5.0)
	{
		const FPerfStats Stats = FPerfStats::From(Recent, Budget);
		if (Stats.GPUMs > 0.9f * Budget)
		{
			Warn(TEXT("GPULoad"), Frame, FString::Printf(TEXT("GPU %.1f ms on average in the last 10 s, budget %.1f ms"), Stats.GPUMs, Budget));
		}
		// Camera pictures: frames with one against frames without (30 of each at least)
		double With = 0.0, Without = 0.0;
		int32 NumWith = 0, NumWithout = 0;
		for (const FPerfFrame& Each : Recent)
		{
			(Each.Captures > 0 ? With : Without) += Each.FrameMs;
			(Each.Captures > 0 ? NumWith : NumWithout) += 1;
		}
		if (NumWith >= 30 && NumWithout >= 30 && With / NumWith - Without / NumWithout > 0.25 * Budget)
		{
			Warn(TEXT("CameraCost"), Frame, FString::Printf(TEXT("frames with a camera picture %.1f ms, without %.1f ms (last 10 s)"), With / NumWith, Without / NumWithout));
		}
	}
	// Memory: more than 512 MB over the last 10 samples (one a minute)
	if (UsedMemoryMB > 0.f)
	{
		SessionFirstMemoryMB = SessionFirstMemoryMB > 0.f ? SessionFirstMemoryMB : UsedMemoryMB;
		SessionPeakMemoryMB = FMath::Max(SessionPeakMemoryMB, UsedMemoryMB);
		LastMemoryMB = UsedMemoryMB;
		MemorySamples.Add(UsedMemoryMB);
		if (MemorySamples.Num() > 10)
		{
			MemorySamples.RemoveAt(0);
		}
		const float Lowest = FMath::Min(MemorySamples);
		if (MemorySamples.Num() >= 3 && UsedMemoryMB - Lowest > 512.f)
		{
			Warn(TEXT("MemoryGrowth"), Frame, FString::Printf(TEXT("memory %.0f MB, %.0f MB more than %d minutes ago"), UsedMemoryMB, UsedMemoryMB - Lowest, MemorySamples.Num() - 1));
		}
	}
}

FString UATCPerfMonitor::Context() const
{
	if (!ContextOverride.IsEmpty())
	{
		return ContextOverride;
	}
	const UOperatorSubsystem* Op = GetWorld() ? GetWorld()->GetSubsystem<UOperatorSubsystem>() : nullptr;
	if (!Op)
	{
		return TEXT("no operator");
	}
	const FOperatorStatus& Status = Op->GetStatus();
	return FString::Printf(TEXT("scenario %s %s, density %s, weather %s, %d aircraft, %d vehicles"), *Status.Scenario, *Status.ScenarioState,
		ATCOperator::DensityName(Op->GetDensity()), *Status.Weather, Status.Aircraft, Status.Vehicles);
}

void UATCPerfMonitor::Warn(const FString& Kind, const FPerfFrame& Frame, const FString& What)
{
	// Each kind at most once in 30 s (a spike once a second): a bad minute is one line, not thousands
	const double Gap = Kind == TEXT("Spike") ? 1.0 : 30.0;
	const double* Last = LastWarned.Find(Kind);
	if (Last && Frame.Time - *Last < Gap)
	{
		return;
	}
	++WarningsTotal;
	LastWarned.Add(Kind, Frame.Time);
	const TCHAR* Slowest = Frame.GPUMs >= Frame.RenderMs && Frame.GPUMs >= Frame.GameMs ? TEXT("GPU")
		: Frame.RenderMs >= Frame.GameMs ? TEXT("render thread") : TEXT("game thread");
	FPerfWarning Warning;
	Warning.When = FDateTime::Now();
	Warning.Kind = Kind;
	Warning.FrameMs = Frame.FrameMs;
	Warning.Details = FString::Printf(TEXT("%s; game %.1f, render %.1f, GPU %.1f ms (slowest: %s), %d camera pictures; %s"), *What, Frame.GameMs, Frame.RenderMs,
		Frame.GPUMs, Slowest, Frame.Captures, *Context());
	Warnings.Add(Warning);
	if (Warnings.Num() > 200)
	{
		Warnings.RemoveAt(0);
	}
	UE_LOG(LogATC, Warning, TEXT("Performance %s: %s"), *Kind, *Warning.Details);
	if (bWriteCsv)
	{
		if (CsvPath.IsEmpty())
		{
			CsvPath = FPaths::ProjectLogDir() / FString::Printf(TEXT("ATCPerf_%s.csv"), *FDateTime::Now().ToString(TEXT("%Y%m%d_%H%M%S")));
			FFileHelper::SaveStringToFile(TEXT("time,kind,frame_ms,details\n"), *CsvPath);
		}
		FFileHelper::SaveStringToFile(FString::Printf(TEXT("%s,%s,%.1f,\"%s\"\n"), *Warning.When.ToString(TEXT("%H:%M:%S")), *Kind, Frame.FrameMs, *Warning.Details.Replace(TEXT("\""), TEXT("'"))),
			*CsvPath, FFileHelper::EEncodingOptions::AutoDetect, &IFileManager::Get(), FILEWRITE_Append);
	}
}

FPerfStats UATCPerfMonitor::GetRecent() const
{
	return FPerfStats::From(Recent, GetBudgetMs());
}

FPerfStats UATCPerfMonitor::GetSession() const
{
	FPerfStats Stats;
	Stats.Frames = SessionFrames;
	if (SessionFrames == 0)
	{
		return Stats;
	}
	Stats.AvgMs = float(SessionFrameMs / SessionFrames);
	Stats.Fps = SessionFrameMs > 0.0 ? float(1000.0 * SessionFrames / SessionFrameMs) : 0.f;
	Stats.GameMs = float(SessionGameMs / SessionFrames);
	Stats.RenderMs = float(SessionRenderMs / SessionFrames);
	Stats.GPUMs = float(SessionGPUMs / SessionFrames);
	Stats.MaxMs = SessionMaxMs;
	Stats.OverBudget = SessionOverBudget;
	// From the histogram: the upper edge of the bucket the share falls in
	auto At = [this](float Share)
	{
		const int32 Wanted = FMath::Clamp(FMath::FloorToInt32(Share * SessionFrames) + 1, 1, SessionFrames);
		int32 Count = 0;
		for (int32 Bucket = 0; Bucket < Histogram.Num(); ++Bucket)
		{
			Count += Histogram[Bucket];
			if (Count >= Wanted)
			{
				return (Bucket + 1) * BucketMs;
			}
		}
		return Buckets * BucketMs;
	};
	Stats.MedianMs = At(0.5f);
	Stats.P95Ms = At(0.95f);
	Stats.P99Ms = At(0.99f);
	return Stats;
}

FString UATCPerfMonitor::Describe() const
{
	if (CVarPerfMonitor.GetValueOnGameThread() == 0)
	{
		return TEXT("PERF off (atc.PerfMonitor 0)");
	}
	const FPerfStats Stats = GetRecent();
	int32 Pictures = 0;
	for (const FPerfFrame& Frame : Recent)
	{
		Pictures += Frame.Captures;
	}
	const double Span = Recent.Num() > 1 ? FMath::Max(Recent.Last().Time - Recent[0].Time, 0.001) : 1.0;
	FString Line = FString::Printf(TEXT("PERF %.0f fps  %.1f ms (p95 %.1f, p99 %.1f, max %.0f) of %.1f  |  game %.1f  render %.1f  GPU %.1f  |  %.0f camera pictures/s"),
		Stats.Fps, Stats.AvgMs, Stats.P95Ms, Stats.P99Ms, Stats.MaxMs, GetBudgetMs(), Stats.GameMs, Stats.RenderMs, Stats.GPUMs, Pictures / Span);
	if (Warnings.Num() > 0)
	{
		const FPerfWarning& Last = Warnings.Last();
		Line += FString::Printf(TEXT("  |  %d warnings, last %s %s %.0f ms"), WarningsTotal, *Last.When.ToString(TEXT("%H:%M:%S")), *Last.Kind, Last.FrameMs);
	}
	return Line;
}

TArray<FString> UATCPerfMonitor::Report() const
{
	TArray<FString> Lines;
	const FPerfStats Session = GetSession();
	const double Seconds = SessionFrames > 0 ? FMath::Max(LastTickTime - SessionStart, 0.0) : 0.0;
	Lines.Add(Describe());
	// What is really rendered: a window bigger than the desktop is made smaller by Windows (the audit's 888x500)
	const FViewport* Viewport = GEngine && GEngine->GameViewport ? GEngine->GameViewport->Viewport : nullptr;
	const FIntPoint Size = Viewport ? Viewport->GetSizeXY() : FIntPoint::ZeroValue;
	const IConsoleVariable* Percentage = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage"));
	const bool bStereo = GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
	const UGameInstance* Game = GetWorld() ? GetWorld()->GetGameInstance() : nullptr;
	const UAirportSubsystem* Airports = Game ? Game->GetSubsystem<UAirportSubsystem>() : nullptr;
	Lines.Add(FString::Printf(TEXT("Viewport %dx%d, screen percentage %.0f, %s, profile %s"), Size.X, Size.Y, Percentage ? Percentage->GetFloat() : 100.f,
		bStereo ? TEXT("stereo (two views)") : TEXT("mono"), Airports ? *Airports->GetRenderProfileName() : TEXT("-")));
	Lines.Add(TEXT("Now: ") + Context());
	Lines.Add(FString::Printf(TEXT("Session %.0f s, %d frames: %.1f fps, frame %.2f ms (median %.1f, p95 %.1f, p99 %.1f, max %.0f), %d over the %.2f ms budget (%.1f %%); game %.2f, render %.2f, GPU %.2f ms"),
		Seconds, Session.Frames, Session.Fps, Session.AvgMs, Session.MedianMs, Session.P95Ms, Session.P99Ms, Session.MaxMs, Session.OverBudget, GetBudgetMs(),
		Session.Frames > 0 ? 100.f * Session.OverBudget / Session.Frames : 0.f, Session.GameMs, Session.RenderMs, Session.GPUMs));
	if (LastMemoryMB > 0.f)
	{
		Lines.Add(FString::Printf(TEXT("Memory %.0f MB used (session: first %.0f, highest %.0f MB; a sample a minute)"), LastMemoryMB, SessionFirstMemoryMB, SessionPeakMemoryMB));
	}
	for (const FPerfWarning& Warning : Warnings)
	{
		Lines.Add(FString::Printf(TEXT("%s %s %.0f ms: %s"), *Warning.When.ToString(TEXT("%H:%M:%S")), *Warning.Kind, Warning.FrameMs, *Warning.Details));
	}
	if (!CsvPath.IsEmpty())
	{
		Lines.Add(TEXT("Warnings also in ") + CsvPath);
	}
	return Lines;
}

void UATCPerfMonitor::Reset()
{
	Recent.Reset();
	Histogram.Reset();
	SessionFrames = 0;
	SessionGameMs = SessionRenderMs = SessionGPUMs = SessionFrameMs = 0.0;
	SessionMaxMs = 0.f;
	SessionOverBudget = 0;
	Warnings.Reset();
	LastWarned.Reset();
	WarningsTotal = 0;
	SessionFirstMemoryMB = SessionPeakMemoryMB = LastMemoryMB = 0.f;
	MemorySamples.Reset();
}

namespace
{
	FAutoConsoleCommandWithWorldAndArgs PerfCommand(TEXT("ATC.Perf"), TEXT("ATC.Perf [reset]: frame times of the last 10 s and the session (average, median, p95, p99), and the performance warnings, in the log"),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UATCPerfMonitor* Monitor = World ? World->GetSubsystem<UATCPerfMonitor>() : nullptr;
			if (!Monitor)
			{
				UE_LOG(LogATC, Warning, TEXT("ATC.Perf: no performance monitor in this world"));
				return;
			}
			if (Args.Num() > 0 && Args[0] == TEXT("reset"))
			{
				Monitor->Reset();
				UE_LOG(LogATC, Display, TEXT("ATC.Perf: reset"));
				return;
			}
			for (const FString& Line : Monitor->Report())
			{
				UE_LOG(LogATC, Display, TEXT("ATC.Perf: %s"), *Line);
			}
		}));
}
