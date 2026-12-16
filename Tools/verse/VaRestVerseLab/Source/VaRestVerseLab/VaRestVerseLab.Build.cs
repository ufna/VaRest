using UnrealBuildTool;

public class VaRestVerseLab : ModuleRules
{
    public VaRestVerseLab(ReadOnlyTargetRules Target) : base(Target)
    {
        SetupVerse("/ufna.dev", VerseScope.PublicUser);
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.AddRange(new[] { "Core", "uLangCore", "VerseNative" });
        PrivateDependencyModuleNames.AddRange(new[] {
            "CoreUObject", "Solaris", "Verse", "VaRestHttp", "VaRestJson"
        });
    }
}
