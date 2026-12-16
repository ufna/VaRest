using UnrealBuildTool;

public class VerseRelayServerTarget : TargetRules
{
    public VerseRelayServerTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Server;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        ExtraModuleNames.Add("VerseRelay");
        bUseVerseBPVM = false;
        bUseAutoRTFMCompiler = true;
        AutoRTFM.EnableModuleDefaults = true;
    }
}
