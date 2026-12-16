// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

using UnrealBuildTool;
using System.Linq;

// Native transport selection and platform dependencies are kept here.
public class VaRestWebSocket : ModuleRules
{
	public VaRestWebSocket(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicSystemLibraries.Add("ws2_32.lib");
		}

		if (Target.Platform == UnrealTargetPlatform.Linux)
		{
			PrivateIncludePathModuleNames.Add("VaRestNativeOwner");
			DynamicallyLoadedModuleNames.Add("VaRestNativeOwner");
		}

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			// PUBLIC: VaRestSocketTypes.h declares UENUMs
			"CoreUObject",
			"Engine",
			"DeveloperSettings",
			// PUBLIC: W2-W5's socket API takes FVaRestJson and FVaRestError; W1 uses the UTF-8 validator (VaRestJsonUtf8.h)
			"VaRestJson",
			"VaRestHttp",
		});

		if (Target.Platform.ToString() == "Wasm")
		{
			PrivateDependencyModuleNames.AddRange(new[] { "VaRestBrowser", "HTTP" });
			PrivateDefinitions.AddRange(new[] { "VAREST_HAS_PRIVATE_DNS=0", "VAREST_USE_PRIVATE_LWS3=0", "VAREST_LWS5=0" });
			return;
		}

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			// FPlatformHttp::GetConfiguredProxyAddress (GenericPlatformHttp.h:193), as LwsWebSocketsManager.cpp:196-203
			"HTTP",
			// The SSL module's context (monolithic and merged builds) and the certificate manager (roots, pinned keys), as
			// WebSockets.Build.cs:119
			"SSL",
		});

		// The engine's own link of libwebsockets (WebSockets.Build.cs:118; ModuleRules.cs:1601-1607 makes them private
		// dependencies): static OpenSSL, libwebsockets and zlib, one copy per module in modular builds (spec 1.2)
		// Prefixed symbols isolate the private archive from the engine LWS copy.
		// EditorDevelopment modular is qualified; ordinary Game Dev/Shipping qualification is a separate gate.
		// Android qualification is a separate explicit default-OFF source opt-in; no UE/device support follows from selection.
		// Unsupported architectures/tuples, merged and precompiled private WS remain outside this tranche.
		bool bLinuxPrivateLws = Target.Platform == UnrealTargetPlatform.Linux
			&& Target.Architecture == UnrealArch.X64
			&& !Target.bMergeModules
			&& ((Target.Type == TargetType.Editor
				&& Target.Configuration == UnrealTargetConfiguration.Development
				&& Target.LinkType == TargetLinkType.Modular)
				|| (Target.Type == TargetType.Game
					&& (Target.Configuration == UnrealTargetConfiguration.Development || Target.Configuration == UnrealTargetConfiguration.Shipping)
					&& Target.LinkType == TargetLinkType.Monolithic));
		bool bAndroidPrivateLws = Target.Platform == UnrealTargetPlatform.Android && VaRestPrivateLws.AndroidQualificationOptIn;
		if (bAndroidPrivateLws && !VaRestPrivateLws.IsAndroidQualificationTuple(Target))
		{
			throw new BuildException("Android private LWS qualification requires Game ARM64 Development/Shipping monolithic, non-merged source builds; no fallback for an explicit unsupported opt-in.");
		}
		// Stock Linux x64 uses the private, symbol-isolated 5.1 client. Retain the previous
		// implementation only for explicit native-owner qualification and Android opt-in.
		bool bLws5 = bLinuxPrivateLws && !Target.ProjectDefinitions.Contains("VAREST_LWS_PROBES=1");
		bool bPrivateLws = (bLinuxPrivateLws && !bLws5) || bAndroidPrivateLws;
		PrivateDefinitions.Add("VAREST_LWS5=" + (bLws5 ? "1" : "0"));
		PrivateDefinitions.Add("VAREST_USE_PRIVATE_LWS3=" + (bPrivateLws ? "1" : "0"));
		if (bLws5)
		{
			string Root = System.IO.Path.Combine(ModuleDirectory, "..", "ThirdParty", "VaRestLws5");
			PrivateIncludePaths.Add(System.IO.Path.Combine(Root, "include"));
			PublicAdditionalLibraries.Add(System.IO.Path.Combine(Root, "libvarest_lws5.a"));
			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL", "zlib");
		}
		else if (bPrivateLws)
		{
			if (bUsePrecompiled)
			{
				throw new BuildException("VaRest private LWS requires a fresh source-built WS module; precompiled WS is not qualified.");
			}
			if (bAndroidPrivateLws)
			{
				PrivateDefinitions.Add("VAREST_PRIVATE_ANDROID_ARM64_LWS_SOURCE_OPT_IN=1");
				PrivateDefinitions.Add("VAREST_ENABLE_ANDROID_PRIVATE_DNS=1");
			}
			PrivateDependencyModuleNames.Add("VaRestPrivateLws");
			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL", "zlib");
		}
		else
		{
			// Existing selection only; these targets have no private RxFlow repair claim.
			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenSSL", "libWebSockets", "zlib");
		}

		// WITH_DEV_AUTOMATION_TESTS is normally enabled in Development. Discovery still requires a dedicated
		// -VaRestCookedCoexistFixture -unattended -nowrite process; Shipping and Editor do not gain this dependency.
		bool bCookedCoexistTests = bLinuxPrivateLws && Target.Type == TargetType.Game
			&& Target.Configuration == UnrealTargetConfiguration.Development && !Target.bForceDisableAutomationTests;
		PrivateDefinitions.Add("VAREST_COOKED_COEXIST_TESTS=" + (bCookedCoexistTests ? "1" : "0"));
		if (bCookedCoexistTests)
		{
			PrivateIncludePathModuleNames.Add("WebSockets");
			DynamicallyLoadedModuleNames.Add("WebSockets");
		}
	}
}
