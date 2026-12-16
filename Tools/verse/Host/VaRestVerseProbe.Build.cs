using UnrealBuildTool;

public class VaRestVerseProbe : VerseCmd
{
    public VaRestVerseProbe(ReadOnlyTargetRules Target) : base(Target)
    {
        PrivateDependencyModuleNames.AddRange(new[] { "HTTP", "VaRestHttp", "VaRestJson" });
    }
}
