using UnrealBuildTool;
public class SkyRail : ModuleRules
{
    public SkyRail(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bUseUnity = false;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "FactoryGame", "SML" });
        PrivateDependencyModuleNames.AddRange(new[] { "InputCore", "EnhancedInput", "Slate", "SlateCore", "UMG",
            "DeveloperSettings", "RenderCore", "RHI", "PhysicsCore", "AbstractInstance", "NetCore" });
    }
}
