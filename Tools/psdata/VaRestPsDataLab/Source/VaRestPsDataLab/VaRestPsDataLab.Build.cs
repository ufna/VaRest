// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
using UnrealBuildTool;

public class VaRestPsDataLab : ModuleRules
{
    public VaRestPsDataLab(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "PsData", "VaRestPsData", "RelayLab", "VaRestInspector",
            "VaRestHttp", "VaRestJson", "VaRestGraphQL", "VaRestWebSocket", "VaRestWebRTC", "VaRestSocketIO"
        });
    }
}
