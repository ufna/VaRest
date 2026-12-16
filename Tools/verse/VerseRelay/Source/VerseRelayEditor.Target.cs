using UnrealBuildTool;

public class VerseRelayEditorTarget : TargetRules
{
    public VerseRelayEditorTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Editor;
        BuildEnvironment = TargetBuildEnvironment.Unique;
        bCompileCEF3 = false;
        DefaultBuildSettings = BuildSettingsVersion.Latest;
        IncludeOrderVersion = EngineIncludeOrderVersion.Latest;
        ExtraModuleNames.Add("VerseRelay");
        bUseVerseBPVM = false;
        bUseAutoRTFMCompiler = true;
        AutoRTFM.EnableModuleDefaults = true;
    }
}
