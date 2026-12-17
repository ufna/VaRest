using UnrealBuildTool;

public class WebRelay : ModuleRules
{
    public WebRelay(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore", "VaRestBrowser", "VaRestJson", "VaRestHttp", "VaRestWebSocket", "VaRestSocketIO", "VaRestWebRTC", "VaRestInspector", "VaRestNetDriver", "NetCore" });
    }
}
