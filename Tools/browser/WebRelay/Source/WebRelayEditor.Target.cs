using UnrealBuildTool;

// The stock editor cooks the Entry map. The game and transport are Wasm only.
public class WebRelayEditorTarget : TargetRules
{
    public WebRelayEditorTarget(TargetInfo Target) : base(Target)
    {
        Type = TargetType.Editor;
        DefaultBuildSettings = BuildSettingsVersion.V8;
        IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_9;
    }
}
