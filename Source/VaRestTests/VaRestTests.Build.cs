// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

using UnrealBuildTool;
using System.IO;
using System.Linq;

// Tests that need reflected test types, the integration suite and the benchmarks. UncookedOnly: built for the editor
// and uncooked runs only, so its USTRUCTs never reach a game's reflection data (VaRest-rfd, decision 15).
public class VaRestTests : ModuleRules
{
	public VaRestTests(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		if (Target.Platform == UnrealTargetPlatform.Linux)
		{
			PrivateIncludePathModuleNames.Add("VaRestNativeOwner");
			DynamicallyLoadedModuleNames.Add("VaRestNativeOwner");
		}

		// Own reflected JSON fixtures here; private codec assertions keep a one-way dependency on VaRestJson.
		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "..", "VaRestJson", "Private"));

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"VaRestJson",
			"Json", // The typed benchmark directly uses the engine JSON DOM/serializer.
			"JsonUtilities", // Bench.VaRest.Json.TypedConvert's engine converter comparand.
			"VaRestHttp",
			"VaRestInspector",
			// WebSocket W1: the transport's integration suite (VaRest.Integration.WebSocket.Transport.*) and its test hooks
			// (VaRestSocketTesting.h)
			"VaRestWebSocket",
			// WebSocket TLS: IPluginManager locates the test server certificate.
			"Projects",
			"HTTP",
			"SSL", // VaRestWsTlsTest uses the engine certificate manager.
		});
		// Product coexistence tests access the engine module through its virtual interface.
		PrivateIncludePathModuleNames.Add("WebSockets");

		// Engine transport qualification is opt-in. The normal suite tests the VaRest transport.
		bool bQualifyLws = Target.ProjectDefinitions.Contains("VAREST_LWS_PROBES=1");
		PrivateDefinitions.Add("VAREST_WITH_LWS_PROBES=" + (bQualifyLws ? "1" : "0"));
		if (bQualifyLws)
		{
			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL", "libWebSockets", "zlib");
		}
	}
}
