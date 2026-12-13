// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using AutomationTool;
using EpicGames.Core;
using Microsoft.Extensions.Logging;
using UnrealBuildBase;
using UnrealBuildTool;

namespace IOS.Automation
{
	/// <summary>
	/// Assembles an embeddable iOS dynamic framework, XCFramework, and CocoaPods podspec
	/// when bBuildAsLibrary (or -BuildAsLibrary) is enabled.
	/// </summary>
	public static class IOSLibraryPackager
	{
		private static bool HasCommandLineFlag(string FlagName)
		{
			string[] Args = Environment.GetCommandLineArgs();
			foreach (string Arg in Args)
			{
				if (Arg.Equals("-" + FlagName, StringComparison.OrdinalIgnoreCase) ||
					Arg.Equals(FlagName, StringComparison.OrdinalIgnoreCase))
				{
					return true;
				}
			}
			return false;
		}

		private static string GetCommandLineValue(string KeyName)
		{
			string Prefix = "-" + KeyName + "=";
			string[] Args = Environment.GetCommandLineArgs();
			foreach (string Arg in Args)
			{
				if (Arg.StartsWith(Prefix, StringComparison.OrdinalIgnoreCase))
				{
					return Arg.Substring(Prefix.Length).Trim('"');
				}
			}
			return null;
		}

		public static bool IsBuildAsLibraryRequested(ProjectParams Params)
		{
			if (HasCommandLineFlag("BuildAsLibrary") || HasCommandLineFlag("build-as-library"))
			{
				return true;
			}

			ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
				ConfigHierarchyType.Engine,
				Params?.RawProjectPath?.Directory,
				UnrealTargetPlatform.IOS);

			bool bBuildAsLibrary = false;
			EngineConfig.GetBool("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "bBuildAsLibrary", out bBuildAsLibrary);
			return bBuildAsLibrary;
		}

		public static bool IsBuildAsLibrary(ProjectParams Params, DeploymentContext SC)
		{
			return IsBuildAsLibraryRequested(Params);
		}

		public static string GetLibraryFrameworkName(ProjectParams Params)
		{
			string CliName = GetCommandLineValue("LibraryFrameworkName");
			if (!string.IsNullOrWhiteSpace(CliName))
			{
				return SanitizeFrameworkName(CliName);
			}

			ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
				ConfigHierarchyType.Engine,
				Params?.RawProjectPath?.Directory,
				UnrealTargetPlatform.IOS);

			if (EngineConfig.GetString("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "LibraryFrameworkName", out string IniName)
				&& !string.IsNullOrWhiteSpace(IniName))
			{
				return SanitizeFrameworkName(IniName);
			}

			return "UnrealEngine";
		}

		public static bool ShouldGenerateXCFramework(ProjectParams Params)
		{
			ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
				ConfigHierarchyType.Engine,
				Params?.RawProjectPath?.Directory,
				UnrealTargetPlatform.IOS);

			bool bGenerateXCFramework = true;
			if (EngineConfig.GetBool("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "bGenerateXCFramework", out bool IniValue))
			{
				bGenerateXCFramework = IniValue;
			}
			return bGenerateXCFramework;
		}

		public static string GetMinimumOSVersion(ProjectParams Params)
		{
			ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
				ConfigHierarchyType.Engine,
				Params?.RawProjectPath?.Directory,
				UnrealTargetPlatform.IOS);

			string MinSetting = null;
			EngineConfig.GetString("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "MinimumiOSVersion", out MinSetting);

			switch (MinSetting)
			{
				case "IOS_17":
					return "17.0";
				case "IOS_18":
					return "18.0";
				case "IOS_26":
					return "26.0";
				case null:
				case "":
				case "IOS_Minimum":
					return "17.0";
				default:
					if (!MinSetting.StartsWith("IOS_", StringComparison.Ordinal))
					{
						return MinSetting;
					}
					return "17.0";
			}
		}

		public static DirectoryReference GetLibraryOutputRoot(DeploymentContext SC, UnrealTargetConfiguration Config)
		{
			DirectoryReference BaseRoot = SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot;
			return DirectoryReference.Combine(BaseRoot, "Binaries", "IOS", "LibraryPackage", Config.ToString());
		}

		private static string SanitizeFrameworkName(string RawName)
		{
			string Cleaned = Regex.Replace(RawName.Trim(), @"[^A-Za-z0-9_]", "");
			return string.IsNullOrEmpty(Cleaned) ? "UnrealEngine" : Cleaned;
		}

		private static FileReference LocateBuiltDylib(DeploymentContext SC, TargetReceipt Receipt, string FrameworkName, UnrealTargetConfiguration Config)
		{
			if (Receipt != null)
			{
				BuildProduct DynamicLib = Receipt.BuildProducts.FirstOrDefault(
					x => x.Type == BuildProductType.DynamicLibrary && x.Path.FullName.Contains(".framework", StringComparison.Ordinal));
				if (DynamicLib != null && FileReference.Exists(DynamicLib.Path))
				{
					return DynamicLib.Path;
				}

				DynamicLib = Receipt.BuildProducts.FirstOrDefault(x => x.Type == BuildProductType.DynamicLibrary);
				if (DynamicLib != null && FileReference.Exists(DynamicLib.Path))
				{
					return DynamicLib.Path;
				}
			}

			DirectoryReference BaseRoot = SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot;
			FileReference FallbackPath = FileReference.Combine(
				BaseRoot, "Binaries", "IOS", Config.ToString(), FrameworkName + ".framework", FrameworkName);
			if (FileReference.Exists(FallbackPath))
			{
				return FallbackPath;
			}

			throw new AutomationException(
				"IOSLibraryPackager: Unable to locate built dynamic framework binary for '{0}' (checked receipt and {1}). Ensure the target was compiled with -BuildAsLibrary.",
				FrameworkName,
				FallbackPath);
		}

		private static void RunExternalTool(string Executable, string Arguments, ILogger Logger, bool bThrowOnError = true)
		{
			Logger.LogInformation("IOSLibraryPackager: Running {Exe} {Args}", Executable, Arguments);
			int ExitCode;
			string Output = UnrealBuildTool.Utils.RunLocalProcessAndReturnStdOut(Executable, Arguments, Logger, out ExitCode);
			if (ExitCode != 0 && bThrowOnError)
			{
				throw new AutomationException("Command failed (exit {0}): {1} {2}\n{3}", ExitCode, Executable, Arguments, Output);
			}
		}

		public static void PackageLibrary(ProjectParams Params, DeploymentContext SC, ILogger Logger)
		{
			if (SC.StageTargets.Count == 0)
			{
				throw new AutomationException("IOSLibraryPackager: No staged targets found.");
			}

			TargetReceipt Receipt = SC.StageTargets[0].Receipt;
			UnrealTargetConfiguration Config = Receipt.Configuration;
			string FrameworkName = GetLibraryFrameworkName(Params);
			bool bGenerateXCFramework = ShouldGenerateXCFramework(Params);
			string MinOSVersion = GetMinimumOSVersion(Params);
			bool bIsSimulator = Receipt.Architectures.SingleArchitecture == UnrealArch.IOSSimulator;

			FileReference BuiltDylib = LocateBuiltDylib(SC, Receipt, FrameworkName, Config);
			Logger.LogInformation("IOSLibraryPackager: Packaging {FrameworkName} ({Config}, Simulator={IsSim}) from {Binary}",
				FrameworkName, Config, bIsSimulator, BuiltDylib);

			DirectoryReference StagingRoot = DirectoryReference.Combine(
				SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot,
				"Intermediate", "IOS", "LibraryPackage", Config.ToString());
			DirectoryReference FrameworkDir = DirectoryReference.Combine(StagingRoot, FrameworkName + ".framework");

			if (DirectoryReference.Exists(FrameworkDir))
			{
				DirectoryReference.Delete(FrameworkDir, true);
			}
			DirectoryReference.CreateDirectory(FrameworkDir);

			// 1. Copy Mach-O dynamic library binary
			FileReference FrameworkBinary = FileReference.Combine(FrameworkDir, FrameworkName);
			FileReference.Copy(BuiltDylib, FrameworkBinary, true);

			// Strip local non-exported symbols in Shipping while keeping global/Obj-C symbols intact
			if (Config == UnrealTargetConfiguration.Shipping)
			{
				RunExternalTool("/usr/bin/xcrun", $"strip -x \"{FrameworkBinary}\"", Logger, bThrowOnError: false);
			}

			// Ensure install name is @rpath/<FrameworkName>.framework/<FrameworkName>
			RunExternalTool("/usr/bin/xcrun", $"install_name_tool -id \"@rpath/{FrameworkName}.framework/{FrameworkName}\" \"{FrameworkBinary}\"", Logger, bThrowOnError: false);

			// 2. Write standard Apple dynamic framework Info.plist
			string SupportedPlatform = bIsSimulator ? "iPhoneSimulator" : "iPhoneOS";
			string BundleId = $"com.unrealengine.{FrameworkName.ToLowerInvariant()}";
			string InfoPlist = $@"<?xml version=""1.0"" encoding=""UTF-8""?>
<!DOCTYPE plist PUBLIC ""-//Apple//DTD PLIST 1.0//EN"" ""http://www.apple.com/DTDs/PropertyList-1.0.dtd"">
<plist version=""1.0"">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleExecutable</key>
	<string>{FrameworkName}</string>
	<key>CFBundleIdentifier</key>
	<string>{BundleId}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>{FrameworkName}</string>
	<key>CFBundlePackageType</key>
	<string>FMWK</string>
	<key>CFBundleShortVersionString</key>
	<string>1.0.0</string>
	<key>CFBundleVersion</key>
	<string>1</string>
	<key>MinimumOSVersion</key>
	<string>{MinOSVersion}</string>
	<key>CFBundleSupportedPlatforms</key>
	<array>
		<string>{SupportedPlatform}</string>
	</array>
	<key>UIDeviceFamily</key>
	<array>
		<integer>1</integer>
		<integer>2</integer>
	</array>
</dict>
</plist>
";
			File.WriteAllText(FileReference.Combine(FrameworkDir, "Info.plist").FullName, InfoPlist, new UTF8Encoding(false));

			// 3. Populate public pure Objective-C / Swift Headers and modulemap
			DirectoryReference HeadersDir = DirectoryReference.Combine(FrameworkDir, "Headers");
			DirectoryReference ModulesDir = DirectoryReference.Combine(FrameworkDir, "Modules");
			DirectoryReference.CreateDirectory(HeadersDir);
			DirectoryReference.CreateDirectory(ModulesDir);

			DirectoryReference EmbedPublicIOSDir = DirectoryReference.Combine(SC.EngineRoot, "Source", "Runtime", "UnrealEmbed", "Public", "IOS");
			string[] PublicHeaders = new[] { "UnrealEngineHost.h", "UnrealEmbedView.h" };
			foreach (string HeaderName in PublicHeaders)
			{
				FileReference SrcHeader = FileReference.Combine(EmbedPublicIOSDir, HeaderName);
				if (!FileReference.Exists(SrcHeader))
				{
					throw new AutomationException("IOSLibraryPackager: Missing public embed header: {0}", SrcHeader);
				}
				FileReference.Copy(SrcHeader, FileReference.Combine(HeadersDir, HeaderName), true);
			}

			string UmbrellaHeader = $@"// Copyright Epic Games, Inc. All Rights Reserved.
// Auto-generated umbrella header for {FrameworkName}.framework

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

FOUNDATION_EXPORT double {FrameworkName}VersionNumber;
FOUNDATION_EXPORT const unsigned char {FrameworkName}VersionString[];

#import <{FrameworkName}/UnrealEngineHost.h>
#import <{FrameworkName}/UnrealEmbedView.h>
";
			File.WriteAllText(FileReference.Combine(HeadersDir, FrameworkName + ".h").FullName, UmbrellaHeader, new UTF8Encoding(false));

			string ModuleMap = $@"framework module {FrameworkName} {{
  umbrella header ""{FrameworkName}.h""

  export *
  module * {{ export * }}
}}
";
			File.WriteAllText(FileReference.Combine(ModulesDir, "module.modulemap").FullName, ModuleMap, new UTF8Encoding(false));

			// 4. Bundle staged cookeddata/, uecommandline.txt, and mute.caf inside the framework
			DirectoryReference StagedCookedData = DirectoryReference.Combine(SC.StageDirectory, "cookeddata");
			if (DirectoryReference.Exists(StagedCookedData))
			{
				DirectoryReference DestCookedData = DirectoryReference.Combine(FrameworkDir, "cookeddata");
				RunExternalTool("/usr/bin/ditto", $"\"{StagedCookedData}\" \"{DestCookedData}\"", Logger);
			}
			else
			{
				Logger.LogWarning("IOSLibraryPackager: No cookeddata directory found at {Path}", StagedCookedData);
			}

			FileReference StagedCmdLine = FileReference.Combine(SC.StageDirectory, "uecommandline.txt");
			if (FileReference.Exists(StagedCmdLine))
			{
				FileReference.Copy(StagedCmdLine, FileReference.Combine(FrameworkDir, "uecommandline.txt"), true);
			}

			FileReference StagedMuteCaf = FileReference.Combine(SC.StageDirectory, "mute.caf");
			if (FileReference.Exists(StagedMuteCaf))
			{
				FileReference.Copy(StagedMuteCaf, FileReference.Combine(FrameworkDir, "mute.caf"), true);
			}

			// Strip any stray .DS_Store files before wrapping
			foreach (string DSStore in Directory.EnumerateFiles(FrameworkDir.FullName, ".DS_Store", SearchOption.AllDirectories))
			{
				File.Delete(DSStore);
			}

			// 5. Emit output XCFramework (or raw .framework) + CocoaPods .podspec
			DirectoryReference OutputRoot = GetLibraryOutputRoot(SC, Config);
			DirectoryReference.CreateDirectory(OutputRoot);

			string VendoredName;
			if (bGenerateXCFramework)
			{
				DirectoryReference XCFrameworkDir = DirectoryReference.Combine(OutputRoot, FrameworkName + ".xcframework");
				if (DirectoryReference.Exists(XCFrameworkDir))
				{
					DirectoryReference.Delete(XCFrameworkDir, true);
				}

				StringBuilder XcArgs = new StringBuilder();
				XcArgs.Append($"-create-xcframework -framework \"{FrameworkDir}\"");

				// Attach dSYM bundle if present next to the built framework
				DirectoryReference CandidateDsym = DirectoryReference.Combine(BuiltDylib.Directory.ParentDirectory, FrameworkName + ".dSYM");
				if (DirectoryReference.Exists(CandidateDsym))
				{
					XcArgs.Append($" -debug-symbols \"{CandidateDsym}\"");
				}

				XcArgs.Append($" -output \"{XCFrameworkDir}\"");
				RunExternalTool("/usr/bin/xcodebuild", XcArgs.ToString(), Logger);
				VendoredName = FrameworkName + ".xcframework";
			}
			else
			{
				DirectoryReference DestFrameworkDir = DirectoryReference.Combine(OutputRoot, FrameworkName + ".framework");
				if (DirectoryReference.Exists(DestFrameworkDir))
				{
					DirectoryReference.Delete(DestFrameworkDir, true);
				}
				RunExternalTool("/usr/bin/ditto", $"\"{FrameworkDir}\" \"{DestFrameworkDir}\"", Logger);
				VendoredName = FrameworkName + ".framework";
			}

			// 6. Generate CocoaPods .podspec sidecar
			string PodspecContent = $@"# Auto-generated by Unreal Engine (bBuildAsLibrary=true)
Pod::Spec.new do |s|
  s.name                  = '{FrameworkName}'
  s.version               = '1.0.0'
  s.summary               = 'Embeddable Unreal Engine iOS dynamic framework (Unreal-as-a-Library).'
  s.description           = 'Self-contained Unreal Engine iOS {VendoredName} bundling engine runtime, cooked assets, and pure Objective-C/Swift UnrealEngineHost + UnrealEmbedView API.'
  s.homepage              = 'https://github.com/call-me-sensei-app/unreal-engine'
  s.license               = {{ :type => 'Unreal Engine EULA', :text => 'Governed by the Unreal Engine End User License Agreement (https://www.unrealengine.com/eula).' }}
  s.author                = 'Unreal Engine'
  s.source                = {{ :path => '.' }}
  s.ios.deployment_target = '{MinOSVersion}'
  s.vendored_frameworks   = '{VendoredName}'
  s.requires_arc          = true
end
";
			FileReference PodspecPath = FileReference.Combine(OutputRoot, FrameworkName + ".podspec");
			File.WriteAllText(PodspecPath.FullName, PodspecContent, new UTF8Encoding(false));

			Logger.LogInformation("==================================================================================================================================================");
			Logger.LogInformation("IOSLibraryPackager: Packaged {Artifact} + {Podspec}", DirectoryReference.Combine(OutputRoot, VendoredName), PodspecPath);
			Logger.LogInformation("==================================================================================================================================================");
		}

		public static void ArchiveLibrary(ProjectParams Params, DeploymentContext SC, ILogger Logger)
		{
			if (SC.StageTargets.Count == 0)
			{
				return;
			}

			UnrealTargetConfiguration Config = SC.StageTargets[0].Receipt.Configuration;
			string FrameworkName = GetLibraryFrameworkName(Params);
			bool bGenerateXCFramework = ShouldGenerateXCFramework(Params);
			DirectoryReference OutputRoot = GetLibraryOutputRoot(SC, Config);

			string BundleName = bGenerateXCFramework ? (FrameworkName + ".xcframework") : (FrameworkName + ".framework");
			DirectoryReference SourceBundle = DirectoryReference.Combine(OutputRoot, BundleName);
			if (!DirectoryReference.Exists(SourceBundle))
			{
				throw new AutomationException("IOSLibraryPackager: Expected packaged library bundle not found at {0}", SourceBundle);
			}

			DirectoryReference.CreateDirectory(SC.ArchiveDirectory);
			DirectoryReference DestBundle = DirectoryReference.Combine(SC.ArchiveDirectory, BundleName);
			if (DirectoryReference.Exists(DestBundle))
			{
				DirectoryReference.Delete(DestBundle, true);
			}
			RunExternalTool("/usr/bin/ditto", $"\"{SourceBundle}\" \"{DestBundle}\"", Logger);

			FileReference SourcePodspec = FileReference.Combine(OutputRoot, FrameworkName + ".podspec");
			if (FileReference.Exists(SourcePodspec))
			{
				FileReference.Copy(SourcePodspec, FileReference.Combine(SC.ArchiveDirectory, FrameworkName + ".podspec"), true);
			}

			Logger.LogInformation("IOSLibraryPackager: Archived {Bundle} to {ArchiveDir}", BundleName, SC.ArchiveDirectory);
		}
	}
}
