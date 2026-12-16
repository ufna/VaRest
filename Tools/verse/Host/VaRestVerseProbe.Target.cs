using UnrealBuildTool;

public class VaRestVerseProbeTarget : VerseCmdTarget
{
    public VaRestVerseProbeTarget(TargetInfo Target) : base(Target)
    {
        Name = "VaRestVerseProbe";
        LaunchModuleName = Name;
        bLegalToDistributeBinary = false;
    }
}
