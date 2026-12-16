using UnrealBuildTool;

// Disposable UE6 program only. Never referenced by either shipping plugin or the PublicUser lab.
public class VaRestNativeLab : ModuleRules
{
    public VaRestNativeLab(ReadOnlyTargetRules Target) : base(Target)
    {
        if (Target.Type != TargetType.Program || Target.Name != "VaRestVerseProbe")
            throw new BuildException("VaRestNativeLab is restricted to the isolated Verse probe.");
        SetupVerse("/ufna.dev", VerseScope.InternalUser);
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[] {
            "Core", "CoreUObject", "HTTP", "Solaris", "uLangCore", "Verse", "VerseNative",
            "VaRestHttp", "VaRestJson"
        });
    }
}
