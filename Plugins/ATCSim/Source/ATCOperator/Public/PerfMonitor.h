#pragma once

#include "CoreMinimal.h"
#include "Subsystems/WorldSubsystem.h"
#include "PerfMonitor.generated.h"

/** One frame as the performance monitor saw it (ms). */
struct ATCOPERATOR_API FPerfFrame
{
	/** FPlatformTime::Seconds() at the end of the frame. */
	double Time = 0.0;
	float FrameMs = 0.f;
	float GameMs = 0.f;
	float RenderMs = 0.f;
	float GPUMs = 0.f;
	/** GMI camera pictures rendered in this frame. */
	int32 Captures = 0;
};

/** Frame statistics over some frames (ms). */
struct ATCOPERATOR_API FPerfStats
{
	int32 Frames = 0;
	float Fps = 0.f;
	float AvgMs = 0.f;
	float MedianMs = 0.f;
	float P95Ms = 0.f;
	float P99Ms = 0.f;
	float MaxMs = 0.f;
	float GameMs = 0.f;
	float RenderMs = 0.f;
	float GPUMs = 0.f;
	/** Frames slower than the budget. */
	int32 OverBudget = 0;

	/** From these frames (no world: tests). */
	static FPerfStats From(const TArray<FPerfFrame>& Frames, float BudgetMs);
};

/** What the monitor noticed, with what was going on then. */
struct ATCOPERATOR_API FPerfWarning
{
	FDateTime When;
	/** Spike (one frame over 50 ms), RepeatedSpikes, GPULoad, MemoryGrowth, CameraCost. */
	FString Kind;
	float FrameMs = 0.f;
	/** Thread times, scenario, density, weather, traffic and cameras of that moment. */
	FString Details;
};

/**
 * Phase 4 (23-12-2026): a light performance monitor for the operator. It keeps the frame, game thread, render thread and
 * GPU times of the last 10 s (average, median, 95th and 99th percentile) and of the whole session (0.1 ms histogram),
 * counts the camera pictures, and records warnings with the scenario, density, weather and traffic of that moment
 * (frames over 50 ms, repeated spikes, GPU at its budget, memory growth, expensive camera pictures). It says which
 * thread was the slowest, not which system was to blame: that needs a profile. Shown in the operator's status bar and
 * with ATC.Perf, never in the trainee's headset view; warnings also go to Saved/Logs/ATCPerf_<time>.csv.
 */
UCLASS()
class ATCOPERATOR_API UATCPerfMonitor : public UTickableWorldSubsystem
{
	GENERATED_BODY()

public:
	virtual bool DoesSupportWorldType(const EWorldType::Type WorldType) const override;
	virtual TStatId GetStatId() const override;
	virtual void Tick(float DeltaTime) override;

	/** atc.PerfBudgetMs, or one frame at 90 Hz (11.11 ms) in a headset, otherwise at 60 Hz (16.67 ms). */
	float GetBudgetMs() const;

	/** The last 10 seconds. */
	FPerfStats GetRecent() const;

	/** Since the start or ATC.Perf reset (percentiles to 0.1 ms). */
	FPerfStats GetSession() const;

	const TArray<FPerfWarning>& GetWarnings() const { return Warnings; }

	/** One line for the operator's status bar. */
	FString Describe() const;

	/** The session numbers and the warnings, for the log (ATC.Perf). */
	TArray<FString> Report() const;

	void Reset();

	/**
	 * One frame (Tick feeds the engine's timings, tests their own). UsedMemoryMB 0: not sampled. The context of a warning
	 * comes from ContextOverride when it is set (tests), otherwise from the operator.
	 */
	void AddFrame(const FPerfFrame& Frame, float UsedMemoryMB = 0.f);

	/** Tests: the context written into warnings instead of the operator's. */
	FString ContextOverride;

	/** Tests: no CSV file. */
	bool bWriteCsv = true;

private:
	void Warn(const FString& Kind, const FPerfFrame& Frame, const FString& What);
	FString Context() const;

	TArray<FPerfFrame> Recent;
	TArray<int32> Histogram;
	int32 SessionFrames = 0;
	double SessionStart = 0.0;
	double SessionGameMs = 0.0;
	double SessionRenderMs = 0.0;
	double SessionGPUMs = 0.0;
	double SessionFrameMs = 0.0;
	float SessionMaxMs = 0.f;
	int32 SessionOverBudget = 0;

	TArray<FPerfWarning> Warnings;
	TMap<FString, double> LastWarned;
	int32 WarningsTotal = 0;
	FString CsvPath;

	/** Memory every 60 s, the last 10 (MB). */
	TArray<float> MemorySamples;
	double LastMemorySample = 0.0;
	/** Used memory of the session: first sample, highest and last (MB), for ATC.Perf */
	float SessionFirstMemoryMB = 0.f;
	float SessionPeakMemoryMB = 0.f;
	float LastMemoryMB = 0.f;
	double LastTickTime = 0.0;
	uint64 LastCaptureCount = 0;
};
