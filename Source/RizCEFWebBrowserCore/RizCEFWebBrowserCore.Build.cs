// Copyright 2025 Riz. All Rights Reserved.

using UnrealBuildTool;

public class RizCEFWebBrowserCore : ModuleRules
{
	public RizCEFWebBrowserCore(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;
		
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine"
			}
		);
		
		// Зависимость от Texture модуля
		PrivateDependencyModuleNames.Add("RizCEFWebBrowserTexture");
		
		if (Target.bBuildEditor)
		{
			PublicDependencyModuleNames.AddRange(
				new string[]
				{
					"UnrealEd"
				}
			);
		}
		
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicDefinitions.Add("WITH_WINDOWS_D3D11=1");
			
			PublicSystemLibraries.AddRange(
				new string[]
				{
					"d3d11.lib",
					"dxgi.lib",
					"d3dcompiler.lib",
					"winmm.lib",
					"user32.lib",
					"advapi32.lib",
					"ole32.lib",
					"shell32.lib"
				}
			);
		}
		
		bUseRTTI = true;
		bEnableExceptions = true;
	}
}

