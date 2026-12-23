// Phase 4 (23-12-2026): tests of the performance monitor, the performance profiles and the camera picture planning.
// What the profiles do to the frame time is measured in -game runs (Saved/Audit/Phase4_report), not here.

#include "PerfMonitor.h"
#include "ATCSimSettings.h"
#include "StereoSkyCaptureGuard.h"
#include "StereoRendering.h"
#include "Engine/Engine.h"
#include "GMICameraSubsystem.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"

namespace
{
	FPerfFrame MakeFrame(double Time, float Ms, float GPUMs = 5.f, int32 Captures = 0)
	{
		FPerfFrame Frame;
		Frame.Time = Time;
		Frame.FrameMs = Ms;
		Frame.GameMs = 4.f;
		Frame.RenderMs = 6.f;
		Frame.GPUMs = GPUMs;
		Frame.Captures = Captures;
		return Frame;
	}

	UATCPerfMonitor* MakeMonitor(float BudgetMs)
	{
		IConsoleManager::Get().FindConsoleVariable(TEXT("atc.PerfBudgetMs"))->Set(BudgetMs, ECVF_SetByConsole);
		UATCPerfMonitor* Monitor = NewObject<UATCPerfMonitor>();
		Monitor->bWriteCsv = false;
		Monitor->ContextOverride = TEXT("test");
		return Monitor;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPerfStatsTest, "ATCSim.Perf.Stats", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCPerfStatsTest::RunTest(const FString& Parameters)
{
	// 100 frames: 1..100 ms
	TArray<FPerfFrame> Frames;
	for (int32 Index = 1; Index <= 100; ++Index)
	{
		Frames.Add(MakeFrame(Index * 0.01, float(Index)));
	}
	const FPerfStats Stats = FPerfStats::From(Frames, 11.11f);
	TestEqual(TEXT("frames"), Stats.Frames, 100);
	TestEqual(TEXT("average"), Stats.AvgMs, 50.5f, 0.01f);
	TestEqual(TEXT("median"), Stats.MedianMs, 51.f, 0.01f);
	TestEqual(TEXT("95th percentile"), Stats.P95Ms, 96.f, 0.01f);
	TestEqual(TEXT("99th percentile"), Stats.P99Ms, 100.f, 0.01f);
	TestEqual(TEXT("max"), Stats.MaxMs, 100.f, 0.01f);
	TestEqual(TEXT("over budget (12..100 ms)"), Stats.OverBudget, 89);
	TestEqual(TEXT("fps from the average"), Stats.Fps, 1000.f / 50.5f, 0.01f);
	TestEqual(TEXT("no frames: zero"), FPerfStats::From(TArray<FPerfFrame>(), 11.11f).Frames, 0);

	// The session numbers come from a 0.1 ms histogram: within one bucket of the exact ones
	UATCPerfMonitor* Monitor = MakeMonitor(11.11f);
	for (const FPerfFrame& Frame : Frames)
	{
		Monitor->AddFrame(Frame);
	}
	const FPerfStats Session = Monitor->GetSession();
	TestEqual(TEXT("session frames"), Session.Frames, 100);
	TestEqual(TEXT("session average"), Session.AvgMs, 50.5f, 0.01f);
	TestEqual(TEXT("session p95 within 0.1 ms"), Session.P95Ms, 96.f, 0.11f);
	TestEqual(TEXT("session p99 within 0.1 ms"), Session.P99Ms, 100.f, 0.11f);
	TestEqual(TEXT("session over budget"), Session.OverBudget, 89);
	Monitor->Reset();
	TestEqual(TEXT("reset"), Monitor->GetSession().Frames, 0);
	IConsoleManager::Get().FindConsoleVariable(TEXT("atc.PerfBudgetMs"))->Set(0.f, ECVF_SetByConsole);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCStereoSkyGuardTest, "ATCSim.Perf.StereoSkyCapture", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCStereoSkyGuardTest::RunTest(const FString& Parameters)
{
	// The engine's real-time sky capture frees the stereo culling volume too early (crash in stereo): the guard keeps
	// it off while stereo renders and leaves mono alone. The editor of the tests renders mono
	IConsoleVariable* Mode = IConsoleManager::Get().FindConsoleVariable(TEXT("atc.StereoSkyCapture"));
	if (!TestNotNull(TEXT("atc.StereoSkyCapture exists"), Mode))
	{
		return false;
	}
	const int32 Old = Mode->GetInt();
	const bool bStereo = GEngine && GEngine->StereoRenderingDevice.IsValid() && GEngine->StereoRenderingDevice->IsStereoEnabled();
	TestEqual(TEXT("default 1: on"), Old, 1);
	Mode->Set(1, ECVF_SetByConsole);
	TestEqual(TEXT("1: avoided exactly when stereo renders"), UStereoSkyCaptureGuard::ShouldAvoidRealTimeCapture(), bStereo);
	Mode->Set(0, ECVF_SetByConsole);
	TestFalse(TEXT("0: never avoided"), UStereoSkyCaptureGuard::ShouldAvoidRealTimeCapture());
	Mode->Set(2, ECVF_SetByConsole);
	TestTrue(TEXT("2: also avoided in mono"), UStereoSkyCaptureGuard::ShouldAvoidRealTimeCapture());
	Mode->Set(Old, ECVF_SetByConsole);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCRenderTiersTest, "ATCSim.Perf.RenderTiers", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCRenderTiersTest::RunTest(const FString& Parameters)
{
	// HIGH and PERFORMANCE go on top of BALANCED (VRProfile): a key that BALANCED does not set would stay behind after
	// switching back (ATC.Quality balanced)
	const UATCSimSettings* Settings = GetDefault<UATCSimSettings>();
	TestTrue(TEXT("VR HIGH has settings"), Settings->VRHighProfile.Num() > 0);
	TestTrue(TEXT("VR PERFORMANCE has settings"), Settings->VRPerformanceProfile.Num() > 0);
	for (const TMap<FString, FString>* Tier : { &Settings->VRHighProfile, &Settings->VRPerformanceProfile })
	{
		for (const TPair<FString, FString>& Pair : *Tier)
		{
			TestTrue(FString::Printf(TEXT("%s is also in VR BALANCED"), *Pair.Key), Settings->VRProfile.Contains(Pair.Key));
			TestNotNull(FString::Printf(TEXT("%s is a console variable"), *Pair.Key), IConsoleManager::Get().FindConsoleVariable(*Pair.Key));
		}
	}
	// Phase 4 does not lower the picture behind the user's back: BALANCED keeps the measured settings of before
	TestEqual(TEXT("BALANCED keeps 80 % resolution"), Settings->VRProfile.FindRef(TEXT("r.ScreenPercentage")), FString(TEXT("80")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FATCPerfWarningsTest, "ATCSim.Perf.Warnings", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)
bool FATCPerfWarningsTest::RunTest(const FString& Parameters)
{
	auto Count = [](const UATCPerfMonitor* Monitor, const TCHAR* Kind)
	{
		int32 Found = 0;
		for (const FPerfWarning& Warning : Monitor->GetWarnings())
		{
			Found += Warning.Kind == Kind ? 1 : 0;
		}
		return Found;
	};

	// Smooth 90 Hz for 20 s: nothing
	UATCPerfMonitor* Monitor = MakeMonitor(11.11f);
	double Time = 0.0;
	for (int32 Index = 0; Index < 1800; ++Index)
	{
		Time += 0.0105;
		Monitor->AddFrame(MakeFrame(Time, 10.5f));
	}
	TestEqual(TEXT("smooth frames: no warning"), Monitor->GetWarnings().Num(), 0);

	// One 80 ms frame: a spike, with the thread times and the context
	Time += 0.08;
	Monitor->AddFrame(MakeFrame(Time, 80.f));
	TestEqual(TEXT("80 ms frame: one spike"), Count(Monitor, TEXT("Spike")), 1);
	TestTrue(TEXT("the spike says the slowest thread and the context"), Monitor->GetWarnings().Num() > 0
		&& Monitor->GetWarnings().Last().Details.Contains(TEXT("slowest")) && Monitor->GetWarnings().Last().Details.Contains(TEXT("test")));
	// Another one in the same second: counted, not listed again
	Time += 0.08;
	Monitor->AddFrame(MakeFrame(Time, 80.f));
	TestEqual(TEXT("a second spike within 1 s is not listed again"), Count(Monitor, TEXT("Spike")), 1);

	// 12 frames over twice the budget within 10 s: repeated spikes
	for (int32 Index = 0; Index < 12; ++Index)
	{
		Time += 0.03;
		Monitor->AddFrame(MakeFrame(Time, 30.f));
	}
	TestEqual(TEXT("12 frames of 30 ms: repeated spikes"), Count(Monitor, TEXT("RepeatedSpikes")), 1);

	// The GPU at 10.5 of 11.11 ms for 10 s: GPU load
	UATCPerfMonitor* Gpu = MakeMonitor(11.11f);
	Time = 0.0;
	for (int32 Index = 0; Index < 1000; ++Index)
	{
		Time += 0.011;
		Gpu->AddFrame(MakeFrame(Time, 11.f, 10.5f));
	}
	TestEqual(TEXT("GPU near its budget: one GPU load warning"), Count(Gpu, TEXT("GPULoad")), 1);

	// Frames with a camera picture 6 ms slower: camera cost
	UATCPerfMonitor* Cameras = MakeMonitor(11.11f);
	Time = 0.0;
	for (int32 Index = 0; Index < 1000; ++Index)
	{
		const bool bPicture = Index % 3 == 0;
		Time += bPicture ? 0.015 : 0.009;
		Cameras->AddFrame(MakeFrame(Time, bPicture ? 15.f : 9.f, 5.f, bPicture ? 1 : 0));
	}
	TestEqual(TEXT("camera pictures 6 ms dearer: one camera cost warning"), Count(Cameras, TEXT("CameraCost")), 1);

	// Memory 600 MB up over three samples: memory growth
	UATCPerfMonitor* Memory = MakeMonitor(11.11f);
	Memory->AddFrame(MakeFrame(1.0, 10.f), 5000.f);
	Memory->AddFrame(MakeFrame(61.0, 10.f), 5300.f);
	TestEqual(TEXT("two samples: no memory warning yet"), Count(Memory, TEXT("MemoryGrowth")), 0);
	Memory->AddFrame(MakeFrame(121.0, 10.f), 5600.f);
	TestEqual(TEXT("600 MB more after two minutes: memory growth"), Count(Memory, TEXT("MemoryGrowth")), 1);
	TestTrue(TEXT("the operator's line counts the warnings"), Memory->Describe().Contains(TEXT("1 warnings")));
	IConsoleManager::Get().FindConsoleVariable(TEXT("atc.PerfBudgetMs"))->Set(0.f, ECVF_SetByConsole);
	return true;
}
