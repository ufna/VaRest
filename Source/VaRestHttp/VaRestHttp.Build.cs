// Copyright 2014-2026 Vladimir Alyamkin. All Rights Reserved.

using UnrealBuildTool;

public class VaRestHttp : ModuleRules
{
	public VaRestHttp(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",

			// PUBLIC: Hub subsystems expose Engine runtime types.
			"Engine",

			// PUBLIC: FVaRestError carries an FVaRestJson; bodies and results are FVaRestJson and structs (FVaRestJsonConvert)
			"VaRestJson",

			// PUBLIC: UVaRestHttpSettings derives from UDeveloperSettings (Engine/DeveloperSettings.h)
			"DeveloperSettings",
		});

		if (Target.Platform.ToString() == "Wasm")
			PrivateDependencyModuleNames.Add("VaRestBrowser");

		PrivateDependencyModuleNames.AddRange(new string[]
		{
			// The default transport uses FHttpModule.
			"HTTP",
			"Projects", // plugin version metadata
		});
	}
}
