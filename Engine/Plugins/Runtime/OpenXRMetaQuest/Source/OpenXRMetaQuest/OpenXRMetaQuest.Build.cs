// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System.IO;

namespace UnrealBuildTool.Rules
{
	public class OpenXRMetaQuest : ModuleRules
	{
		public OpenXRMetaQuest(ReadOnlyTargetRules Target)
			: base(Target)
		{
			PublicDependencyModuleNames.AddRange(
				new string[]
				{
					"Core",
					"CoreUObject",
					"Engine",
					"DeveloperSettings",
					"InputCore",
					"RHI",
				}
			);

			PrivateDependencyModuleNames.AddRange(
				new string[]
				{
					"ApplicationCore",
					"HeadMountedDisplay",
					"OpenXRHMD",
					"RenderCore",
					"Slate",
					"SlateCore",
					"XRBase",
				}
			);

			AddEngineThirdPartyPrivateStaticDependencies(Target, "OpenXR");

			if (Target.Platform == UnrealTargetPlatform.Win64 || Target.Platform == UnrealTargetPlatform.Android
				|| Target.IsInPlatformGroup(UnrealPlatformGroup.Linux))
			{
				PrivateDefinitions.Add("OPENXRMETAQUEST_HAVE_VULKAN=1");
				PrivateDependencyModuleNames.Add("VulkanRHI");
				if (!bUsePrecompiled || Target.LinkType == TargetLinkType.Monolithic)
				{
					PrivateDependencyModuleNames.Add("Vulkan");
				}
			}

			if (Target.Platform == UnrealTargetPlatform.Android)
			{
				string PluginPath = Utils.MakePathRelativeTo(ModuleDirectory, Target.RelativeEnginePath);
				AdditionalPropertiesForReceipt.Add("AndroidPlugin", Path.Combine(PluginPath, "OpenXRMetaQuest_APL.xml"));
			}
		}
	}
}
