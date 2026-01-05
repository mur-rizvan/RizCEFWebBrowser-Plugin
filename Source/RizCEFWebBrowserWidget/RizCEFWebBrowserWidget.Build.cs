// Copyright 2025 Riz. All Rights Reserved.

using UnrealBuildTool;

public class RizCEFWebBrowserWidget : ModuleRules
{
	public RizCEFWebBrowserWidget(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		bUseUnity = false;
		
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
				"CoreUObject",
				"Engine",
				"Slate",
				"SlateCore",
				"UMG",
				"RenderCore",
				"RHI",
				"RizCEFWebBrowserCore" // Публичная зависимость, так как используется в заголовках
			}
		);
		
		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"RizCEFWebBrowserTexture"
			}
		);
	}
}

