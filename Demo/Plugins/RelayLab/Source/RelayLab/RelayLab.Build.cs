using UnrealBuildTool;

public class RelayLab : ModuleRules
{
    public RelayLab(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        bool nativeSockets = Target.Platform.ToString() != "Wasm";
        PrivateDefinitions.Add("RELAY_NATIVE_SOCKETS=" + (nativeSockets ? "1" : "0"));
        if (nativeSockets) PrivateDependencyModuleNames.Add("VaRestSockets");
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "InputCore", "Slate", "SlateCore",
            "VaRestGraphQL", "VaRestHttp", "VaRestJson", "VaRestWebSocket", "VaRestSocketIO", "VaRestInspector", "VaRestWebRTC"
        });
    }
}
