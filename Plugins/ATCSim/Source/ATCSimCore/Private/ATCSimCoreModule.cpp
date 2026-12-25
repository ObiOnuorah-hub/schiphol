#include "Modules/ModuleManager.h"
#include "ATCUnits.h"
#include "ATCSimSettings.h"
#include "GameplayTagsManager.h"
#include "Interfaces/IPluginManager.h"

DEFINE_LOG_CATEGORY(LogATC);

// The operator's Training mode (UOperatorSubsystem, 22-12-2026) sets it to 0: no flyby or pigeon comes by itself then
// Text on the tower screens (ATCScreenText.h): read when a screen starts
static TAutoConsoleVariable<int32> CVarScreenText(TEXT("atc.ScreenText"), 1,
	TEXT("1 (default): the text on the tower screens shines like the screen (M_TextScreen, readable at night and in fog, audit B13). 0: the older MI_TextTranslucent. Read when a screen starts (-dpcvars=atc.ScreenText=0)"));

static TAutoConsoleVariable<int32> CVarEasterEggs(TEXT("atc.EasterEggs"), 1,
	TEXT("1 (default): the easter eggs may come by themselves (F-16 flyby after atc.FlybyMinutes, the pigeon). 0: not (the operator's Training mode)"));

bool ATCSim::AutoEasterEggsAllowed()
{
	return CVarEasterEggs.GetValueOnGameThread() != 0;
}

UATCSimSettings::UATCSimSettings()
{
	// Lumen, SSGI and volumetric fog are too heavy for 90 Hz: see section J of the design document
	VRProfile.Add(TEXT("r.DynamicGlobalIlluminationMethod"), TEXT("0"));
	VRProfile.Add(TEXT("r.ReflectionMethod"), TEXT("0"));
	VRProfile.Add(TEXT("r.SSGI.Enable"), TEXT("0"));
	VRProfile.Add(TEXT("r.VolumetricFog"), TEXT("0"));
	VRProfile.Add(TEXT("sg.ShadowQuality"), TEXT("1"));
	// TSR costs 8.8 ms in stereo at 3440x1440 on a GTX 1080 Ti, TAA 0.5 ms; SSAO another 1.7 ms (measured 02-11-2026)
	VRProfile.Add(TEXT("r.AntiAliasingMethod"), TEXT("2"));
	VRProfile.Add(TEXT("r.AmbientOcclusionLevels"), TEXT("0"));
	// Volumetric clouds cost ~20 ms in stereo at 3440x1440 on a GTX 1080 Ti; these settings take 15 ms off and keep the clouds
	// (measured 13-10-2026, see section N of the design document); 64 instead of 128 samples: 4.7 -> 3.5 ms (02-11-2026).
	// Mode 3 (meant for clouds in the sky only) costs 13 ms in stereo: keep 2.
	VRProfile.Add(TEXT("r.VolumetricRenderTarget.Mode"), TEXT("2"));
	// The clouds are traced once for each eye: in plain Play with traffic they were 6.3 of the 15.4 ms of a stereo frame
	// (GPU profile, 11-11-2026). Half the cloud resolution: 2.3 ms; 32 instead of 64 samples: 1.9 ms; 16 shadow samples
	// towards the sun: 1.0 ms. The sky looks the same from the tower, a little softer at the cloud edges
	VRProfile.Add(TEXT("r.VolumetricRenderTarget.Scale"), TEXT("0.5"));
	VRProfile.Add(TEXT("r.VolumetricCloud.ViewRaySampleMaxCount"), TEXT("32"));
	VRProfile.Add(TEXT("r.VolumetricCloud.Shadow.ViewRaySampleMaxCount"), TEXT("16"));
	VRProfile.Add(TEXT("r.VolumetricCloud.SkyAO"), TEXT("0"));
	VRProfile.Add(TEXT("r.VolumetricCloud.ShadowMap"), TEXT("0"));
	// Every camera picture renders the scene again: in the headset the two live cameras run at 15 Hz instead of 20
	VRProfile.Add(TEXT("atc.CameraRateScale"), TEXT("0.75"));
	// 80 % resolution: 16.0 -> 13.5 ms per frame in stereo at 3440x1440 (p99 17.9 -> 15.1 ms), still sharp with TAA. Simpler
	// shadows (CSM) saved 0.9 ms but lose the sun's shadows on the cab's desks; cheaper VSM only 0.2 ms (measured 10-11-2026)
	VRProfile.Add(TEXT("r.ScreenPercentage"), TEXT("80"));
	VRProfile.Add(TEXT("r.SkyLight.RealTimeReflectionCapture.TimeSlice"), TEXT("1"));
	// Phase 4 (23-12-2026): in emulated stereo at 3440x1440 on the GTX 1080 Ti the render thread was the limit, 3.3 ms of
	// its 12.6 ms waiting for the visibility (occlusion query) results. Without them, two pairs of runs from the eye at the
	// strip desk: frame 11.87 -> 11.09 ms, slowest 1 % 16.5 -> 13.7 ms, render thread 11.9 -> 7.9 ms, GPU 10.8 -> 10.4 ms.
	// Same as on the desktop since 30-11
	VRProfile.Add(TEXT("r.AllowOcclusionQueries"), TEXT("0"));
	// Phase 4: camera pictures without the volumetric clouds. Emulated stereo, three pairs of runs looking from the floor and
	// two from the eye: average frame about the same (12.36 -> 12.26 and 11.21 -> 11.09 ms), slowest 1 % 19.0 -> 16.4 and
	// 14.6 -> 13.7 ms; the pictures differ 1 of 255 (the cameras look at the ground). The sky in the headset keeps its clouds
	VRProfile.Add(TEXT("atc.CameraClouds"), TEXT("0"));
	// Phase 5: gear folding and spinning fans (world position offset on the gear and fan parts). With these settings no
	// GPU crash in 15 emulated stereo runs and 1 desktop run; see DesktopProfile for why it is off there
	VRProfile.Add(TEXT("atc.AircraftAnimation"), TEXT("1"));
	// Phase 4: the HIGH and PERFORMANCE tiers change these; BALANCED (this profile) sets them back
	VRProfile.Add(TEXT("atc.CameraResolutionScale"), TEXT("0.75"));

	// VR HIGH (atc.VRQuality 0): full resolution, clouds in the camera pictures and the live cameras at their own 20 Hz. VR PERFORMANCE (2): 70 %
	// resolution, live cameras at 10 Hz and half size pictures. What each costs: Saved/Audit/Phase4_report
	VRHighProfile.Add(TEXT("r.ScreenPercentage"), TEXT("100"));
	VRHighProfile.Add(TEXT("atc.CameraRateScale"), TEXT("1"));
	VRHighProfile.Add(TEXT("atc.CameraClouds"), TEXT("1"));
	VRPerformanceProfile.Add(TEXT("r.ScreenPercentage"), TEXT("70"));
	VRPerformanceProfile.Add(TEXT("atc.CameraRateScale"), TEXT("0.5"));
	VRPerformanceProfile.Add(TEXT("atc.CameraResolutionScale"), TEXT("0.5"));

	// Desktop, plain Play with traffic at 1920x1080 on a GTX 1080 Ti: 11.4 ms GPU, p99 17 ms (16-11-2026). Of it the
	// clouds 2.4 ms, TSR at epic quality 2.4 ms and the sky light capture redrawing the clouds into its cube map every
	// frame 1.8 ms. The cloud settings of the headset (the sky looks the same), the sky capture spread over frames and
	// the TSR history at screen resolution instead of double
	DesktopProfile.Add(TEXT("r.VolumetricRenderTarget.Scale"), TEXT("0.5"));
	DesktopProfile.Add(TEXT("r.VolumetricCloud.ViewRaySampleMaxCount"), TEXT("32"));
	DesktopProfile.Add(TEXT("r.VolumetricCloud.Shadow.ViewRaySampleMaxCount"), TEXT("16"));
	DesktopProfile.Add(TEXT("r.SkyLight.RealTimeReflectionCapture.TimeSlice"), TEXT("1"));
	DesktopProfile.Add(TEXT("r.TSR.History.ScreenPercentage"), TEXT("100"));
	// Looking at the tower screens: every camera picture renders the scene again (about 4 ms GPU at 3440x1440), the two
	// live cameras at 20 Hz made almost every frame slower than 60 Hz there (18-11-2026). 15 Hz like in the headset
	DesktopProfile.Add(TEXT("atc.CameraRateScale"), TEXT("0.75"));
	// The render thread was the limit (2560x1440 on a GTX 1080 Ti and i7-7800X, 30-11-2026): 12.0 ms a frame, 4.5 of it
	// waiting for the occlusion queries of 30,000 objects. An airport is open, they hide little: without them 6.4 ms and
	// the slowest 1 % of the frames 17.7 -> 16.2 ms. The picture is the same (they only leave out what is hidden)
	DesktopProfile.Add(TEXT("r.AllowOcclusionQueries"), TEXT("0"));
	// The user's screen runs at 60 Hz: without VSync 80-90 pictures a second tear and judder on it. With it every refresh
	// gets one whole picture (also in Play in the editor)
	DesktopProfile.Add(TEXT("r.VSync"), TEXT("1"));
	DesktopProfile.Add(TEXT("r.VSyncEditor"), TEXT("1"));
	// Phase 5 follow-up (24-12-2026): the desktop GPU crash (DXGI_ERROR_DEVICE_HUNG in Nanite::VisBuffer, instance and
	// cluster culling of the main view) came with an odd view size: the engine's automatic screen percentage
	// (r.ScreenPercentage.Default.Desktop.Mode 1) renders 2560x1440 at 60.6 %, 1551x873: 6 of 14 desktop runs crashed within
	// 3 minutes, and 2 of 4 with 60.59 % set by hand. Even sizes 0 of 32 (desktop 80 % and 62.5 %, VR profile on the monitor,
	// stereo). 62.5 % is 1600x900 at 2560x1440: about the pixels of the automatic choice, so no extra GPU time. The airport
	// subsystem moves it to the nearest n/16 that is even for the window's size (UAirportSubsystem::EvenScreenPercentage:
	// 1920x1080 at 62.5 % would be 1200x675, so there 75 %, 1440x810)
	DesktopProfile.Add(TEXT("r.ScreenPercentage"), TEXT("62.5"));
	// Phase 5 (23-12-2026): the gear and fan animation made that GPU hang much more likely (6 of 6 desktop night runs), so it
	// was off on the desktop. With the even view size it is gone: 0 of 4 night runs with the animation on (24-12-2026)
	DesktopProfile.Add(TEXT("atc.AircraftAnimation"), TEXT("1"));

	ValidatedPaths = { TEXT("/Game/Aircraft"), TEXT("/Game/Airports"), TEXT("/Game/Environment"), TEXT("/Game/Camera"), TEXT("/Game/Scenarios"), TEXT("/ATCSim") };
	AllowedDependencyRoots = { TEXT("/Game/"), TEXT("/ATCSim/"), TEXT("/Script/"), TEXT("/Engine/"), TEXT("/Niagara/") };
}

class FATCSimCoreModule : public IModuleInterface
{
public:
	virtual void StartupModule() override
	{
		// Stands, routes, towers and camera presets are tags in the plugin's Config/Tags: the plugin brings them along
		if (const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("ATCSim")))
		{
			UGameplayTagsManager::Get().AddTagIniSearchPath(Plugin->GetBaseDir() / TEXT("Config") / TEXT("Tags"));
		}
	}
};

IMPLEMENT_MODULE(FATCSimCoreModule, ATCSimCore);
