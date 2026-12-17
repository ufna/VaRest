using UnrealBuildTool;

public class NetProbe : ModuleRules
{
    public NetProbe(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "NetCore", "VaRestNetDriver" });
    }
}
