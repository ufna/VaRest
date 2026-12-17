// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.
using UnrealBuildTool;

public class VaRestNetDriver : ModuleRules
{
    public VaRestNetDriver(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "VaRestWebRTC" });
        PrivateDependencyModuleNames.AddRange(new[] { "NetCore", "PacketHandler", "Sockets", "VaRestWebSocket" });
        bool listen = Target.Type != TargetType.Client && (Target.Platform == UnrealTargetPlatform.Linux ||
            Target.Platform == UnrealTargetPlatform.Win64 || Target.Platform == UnrealTargetPlatform.Mac);
        PrivateDefinitions.Add("VAREST_NET_LISTEN=" + (listen ? "1" : "0"));
        if (listen)
        {
            // Beast and Asio are header-only. Keep the listener's macros out of other translation units.
            PrivateIncludePathModuleNames.Add("Boost");
            if (Target.Platform == UnrealTargetPlatform.Win64)
                PublicSystemLibraries.AddRange(new[] { "ws2_32.lib", "mswsock.lib" });
            bEnableExceptions = true;
            bUseUnity = false;
        }
    }
}
