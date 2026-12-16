using UnrealBuildTool;

public class VaRestBrowser : ModuleRules
{
    public VaRestBrowser(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PublicDependencyModuleNames.Add("Core");
        // UE Wasm forwards each -- option as a single em++ argument. No page edits or CDN.
        foreach (string File in new[] { "socketio.js", "varest-browser.js" })
        {
            string Script = System.IO.Path.Combine(ModuleDirectory, "Web", File);
            ExternalDependencies.Add(Script);
            PublicSystemLibraries.Add("--pre-js=" + Script);
        }
    }
}
