using UnrealBuildTool;

public class RelayLab : ModuleRules
{
    public RelayLab(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore",
            "VaRestHttp", "VaRestJson", "VaRestWebSocket", "VaRestSocketIO", "VaRestInspector", "VaRestWebRTC"
        });
    }
}
