using UnrealBuildTool;

public class VaRestWebRTC : ModuleRules
{
    public VaRestWebRTC(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "DeveloperSettings" });
        PrivateDependencyModuleNames.Add("VaRestHttp");
        AddEngineThirdPartyPrivateStaticDependencies(Target, "WebRTC");
    }
}
