// Copyright 2025 Riz. All Rights Reserved.

using UnrealBuildTool;

public class RizCEFWebBrowserTexture : ModuleRules
{
	public RizCEFWebBrowserTexture(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;
		
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"RenderCore",
				"RHI",
				"D3D11RHI",
				"ImageWrapper"
			}
		);
		
		// Приватные зависимости для доступа к FD3D11DynamicRHI
		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"D3D11RHI" // Для доступа к FD3D11DynamicRHI
			}
		);
		
		// Убираем зависимость от Core, чтобы избежать циклической зависимости
		// Core зависит от Texture, поэтому Texture не может зависеть от Core
		
		if (Target.Platform == UnrealTargetPlatform.Win64)
		{
			PublicDefinitions.Add("WITH_WINDOWS_D3D11=1");
			
			PublicSystemLibraries.AddRange(
				new string[]
				{
					"d3d11.lib",
					"dxgi.lib"
				}
			);
		}
	}
}

