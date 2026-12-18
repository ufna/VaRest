// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
using UnrealBuildTool;

public class VaRestPsData : ModuleRules
{
    public VaRestPsData(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "Engine", "PsData", "VaRestJson", "VaRestHttp", "VaRestGraphQL"
        });
        PrivateDependencyModuleNames.Add("VaRestInspector");
    }
}
