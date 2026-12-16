// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using UnrealBuildTool;

/// <summary>
/// Dedicated lightweight single-viewport / headless AgentEditor executable target.
///
/// Unlike UnrealEditorTarget (which builds all modules and 300+ default Engine plugins),
/// AgentEditorTarget disables default Engine plugins and builds only the minimal gameplay,
/// rendering, MCP, and PixelStreaming2 plugin set into a standalone AgentEditor binary
/// alongside UnrealEditor.
///
/// Environment knobs:
///   UE_AGENT_EDITOR_UNIQUE_BUILD=1   Use TargetBuildEnvironment.Unique + ApplyTrimProfile("AgentEditor")
///                                    to compile out CEF3, ChaosVD, RewindDebugger, PerfCounters,
///                                    IoStoreOnDemand, GameplayDebugger, and engine test modules
///                                    (recommended for Linux headless GPU containers and CI builds).
///   UE_AGENT_EDITOR_EXTRA_PLUGINS    Comma-separated additional Engine plugin names to compile into
///                                    this target (e.g. "Niagara,Metasound,EditorToolset").
/// </summary>
[SupportedPlatforms(UnrealPlatformClass.Desktop)]
public class AgentEditorTarget : TargetRules
{
	public AgentEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		bExplicitTargetForType = true;
		DefaultBuildSettings = BuildSettingsVersion.Latest;
		IncludeOrderVersion = EngineIncludeOrderVersion.Latest;

		// Do not compile every plugin/module in the engine tree.
		bBuildAllModules = false;
		bBuildAdditionalConsoleApp = false;
		ExtraModuleNames.Add("UnrealGame");

		// Keep standalone binary beside UnrealEditor without overwriting UnrealEditor.
		MacPlatform.bForceTargetNameAsExeName = true;
		const string ExeName = "AgentEditor";
		OutputFile = "Binaries/" + Platform.ToString() + "/" + ExeName;
		if (Configuration != UndecoratedConfiguration)
		{
			OutputFile += "-" + Platform.ToString() + "-" + Configuration.ToString();
		}
		if (Platform == UnrealTargetPlatform.Win64)
		{
			OutputFile += ".exe";
		}

		// Opt-in full compile-time trimming (Unique build env) for headless Linux containers / CI.
		string? UniqueEnv = Environment.GetEnvironmentVariable("UE_AGENT_EDITOR_UNIQUE_BUILD");
		bool bUseUniqueTrim = String.Equals(UniqueEnv, "1", StringComparison.OrdinalIgnoreCase)
			|| String.Equals(UniqueEnv, "true", StringComparison.OrdinalIgnoreCase);

		if (bUseUniqueTrim)
		{
			BuildEnvironment = TargetBuildEnvironment.Unique;
			ApplyTrimProfile("AgentEditor");
		}
		else
		{
			BuildEnvironment = TargetBuildEnvironment.Shared;
			bAllowEnginePluginsEnabledByDefault = false;
			bDisabledPluginsOverrideDependencies = true;
			EnablePlugins.AddRange(new string[]
			{
				"EnhancedInput",
				"ACLPlugin",
				"AnimationData",
				"ExampleDeviceProfileSelector",
				"ModelContextProtocol",
				"ToolsetRegistry",
				"SceneCaptureToolset",
				"FileSystemToolset",
			});
		}

		// Always include PixelStreaming2 in the dedicated AgentEditor binary so cloud GPU streaming
		// works out-of-the-box when activated at runtime via -AgentEditorPreset=streaming or -PixelStreamingURL=.
		EnablePlugins.Add("PixelStreaming2");

		string? ExtraPluginsEnv = Environment.GetEnvironmentVariable("UE_AGENT_EDITOR_EXTRA_PLUGINS");
		if (!String.IsNullOrWhiteSpace(ExtraPluginsEnv))
		{
			foreach (string RawName in ExtraPluginsEnv.Split(',', StringSplitOptions.RemoveEmptyEntries))
			{
				string Name = RawName.Trim();
				if (!String.IsNullOrEmpty(Name))
				{
					EnablePlugins.Add(Name);
				}
			}
		}
	}
}
