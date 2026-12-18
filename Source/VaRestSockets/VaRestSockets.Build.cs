// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
using UnrealBuildTool;

public class VaRestSockets : ModuleRules
{
    public VaRestSockets(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Networking" });
        PrivateDependencyModuleNames.AddRange(new[] { "Sockets", "Engine", "VaRestHttp" });
    }
}
