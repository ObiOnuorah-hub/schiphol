using UnrealBuildTool;

public class ATCOperator : ModuleRules
{
	public ATCOperator(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// The operator / instructor station (22-12-2026): a panel on the monitor (never in the headset), keys, scenarios,
		// weather and time, runways, traffic, instructor events, easter eggs and VR observation tools. On top of the other modules
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "CoreUObject", "Engine", "GameplayTags", "DeveloperSettings", "EnhancedInput", "InputCore",
			"UMG", "Slate", "SlateCore", "ATCSimCore", "ATCEnvironment" });
		PrivateDependencyModuleNames.AddRange(new string[] { "ATCAircraft", "ATCAirports", "ATCCamera", "HeadMountedDisplay", "ApplicationCore", "RenderCore", "RHI" });
	}
}
