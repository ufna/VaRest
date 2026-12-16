using UnrealBuildTool;

public class VaRestVerseProbeTarget : VerseCmdTarget
{
    public VaRestVerseProbeTarget(TargetInfo Target) : base(Target)
    {
        Name = "VaRestVerseProbe";
        LaunchModuleName = Name;
        bLegalToDistributeBinary = false;
        // The UE5 modules still use UE_LOG and two deprecated FString constructors.
        if (Target.Platform == UnrealTargetPlatform.Linux)
            AdditionalCompilerArguments = "-Wno-error=deprecated-declarations";
    }
}
