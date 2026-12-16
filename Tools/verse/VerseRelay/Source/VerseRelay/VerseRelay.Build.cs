using UnrealBuildTool;
public class VerseRelay : ModuleRules
{
    public VerseRelay(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "VaRestVerseLab", "VaRestHttp", "VaRestJson", "Verse", "VerseNative", "uLangCore", "Solaris", "libpas" });
    }
}
