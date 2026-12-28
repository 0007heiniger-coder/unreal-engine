// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using System.Collections.Generic;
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
	/// Assembles an embeddable iOS dynamic framework, multi-slice XCFramework, and CocoaPods podspec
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
			// Never trigger iOS library packaging for TVOS or other subclasses of IOSPlatform.
			if (SC?.StageTargetPlatform != null && SC.StageTargetPlatform.PlatformType != UnrealTargetPlatform.IOS)
			{
				return false;
			}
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

		private static string ReadMinimumOSVersionFromMachO(FileReference BinaryPath, ProjectParams Params, ILogger Logger)
		{
			string Output = RunExternalTool("/usr/bin/xcrun", $"vtool -show-build \"{BinaryPath}\"", Logger, bThrowOnError: false);
			if (!string.IsNullOrEmpty(Output))
			{
				Match MinOsMatch = Regex.Match(Output, @"\bminos\s+([0-9]+(?:\.[0-9]+)*)");
				if (MinOsMatch.Success)
				{
					return MinOsMatch.Groups[1].Value;
				}
			}
			return GetMinimumOSVersion(Params);
		}

		public static DirectoryReference GetLibraryOutputRoot(DeploymentContext SC, UnrealTargetConfiguration Config)
		{
			DirectoryReference BaseRoot = SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot;
			return DirectoryReference.Combine(BaseRoot, "Binaries", "IOS", "LibraryPackage", Config.ToString());
		}

		/// <summary>
		/// Sanitizes a framework / Clang module name to a valid C/Swift identifier (^[A-Za-z_][A-Za-z0-9_]*$).
		/// </summary>
		private static string SanitizeFrameworkName(string RawName)
		{
			string Cleaned = Regex.Replace(RawName.Trim(), @"[^A-Za-z0-9_]", "");
			if (string.IsNullOrEmpty(Cleaned))
			{
				return "UnrealEngine";
			}
			if (char.IsDigit(Cleaned[0]))
			{
				Cleaned = "UE" + Cleaned;
			}
			return Cleaned;
		}

		/// <summary>
		/// Produces a valid Apple CFBundleIdentifier (alphanumeric, hyphens, and dots only — no underscores).
		/// </summary>
		private static string GetBundleIdentifier(ProjectParams Params, string FrameworkName)
		{
			string RawBundleId = GetCommandLineValue("LibraryBundleIdentifier");
			if (string.IsNullOrWhiteSpace(RawBundleId))
			{
				ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
					ConfigHierarchyType.Engine,
					Params?.RawProjectPath?.Directory,
					UnrealTargetPlatform.IOS);
				EngineConfig.GetString("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "LibraryBundleIdentifier", out RawBundleId);
			}

			if (!string.IsNullOrWhiteSpace(RawBundleId))
			{
				string[] Segments = RawBundleId.Trim().Split('.', StringSplitOptions.RemoveEmptyEntries);
				List<string> CleanSegments = new List<string>();
				foreach (string Segment in Segments)
				{
					string CleanSeg = Regex.Replace(Segment.Replace('_', '-'), @"[^A-Za-z0-9-]", "");
					CleanSeg = Regex.Replace(CleanSeg, @"-{2,}", "-").Trim('-');
					if (!string.IsNullOrEmpty(CleanSeg))
					{
						CleanSegments.Add(CleanSeg);
					}
				}
				if (CleanSegments.Count >= 2)
				{
					return string.Join(".", CleanSegments);
				}
			}

			string Component = Regex.Replace(FrameworkName.Replace('_', '-'), @"[^A-Za-z0-9-]", "");
			Component = Regex.Replace(Component, @"-{2,}", "-").Trim('-').ToLowerInvariant();
			if (string.IsNullOrEmpty(Component))
			{
				Component = "unrealengine";
			}
			return $"com.unrealengine.{Component}";
		}

		private static string GetPodspecHomepage(ProjectParams Params)
		{
			string Homepage = GetCommandLineValue("LibraryHomepage");
			if (string.IsNullOrWhiteSpace(Homepage))
			{
				ConfigHierarchy EngineConfig = ConfigCache.ReadHierarchy(
					ConfigHierarchyType.Engine,
					Params?.RawProjectPath?.Directory,
					UnrealTargetPlatform.IOS);
				EngineConfig.GetString("/Script/IOSRuntimeSettings.IOSRuntimeSettings", "LibraryHomepage", out Homepage);
			}
			return string.IsNullOrWhiteSpace(Homepage) ? "https://www.unrealengine.com" : Homepage.Trim();
		}

		private static FileReference LocateBuiltDylib(DeploymentContext SC, TargetReceipt Receipt, string FrameworkName, UnrealTargetConfiguration Config)
		{
			string ExpectedFrameworkDirName = FrameworkName + ".framework";
			if (Receipt != null)
			{
				// Strictly match the expected <FrameworkName>.framework/<FrameworkName> dynamic library product;
				// never fall back to an arbitrary unrelated plugin or third-party dylib.
				BuildProduct DynamicLib = Receipt.BuildProducts.FirstOrDefault(
					x => x.Type == BuildProductType.DynamicLibrary
						&& x.Path.GetFileName().Equals(FrameworkName, StringComparison.Ordinal)
						&& x.Path.Directory.GetDirectoryName().Equals(ExpectedFrameworkDirName, StringComparison.Ordinal));
				if (DynamicLib != null && FileReference.Exists(DynamicLib.Path))
				{
					return DynamicLib.Path;
				}
			}

			DirectoryReference BaseRoot = SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot;
			FileReference FallbackPath = FileReference.Combine(
				BaseRoot, "Binaries", "IOS", Config.ToString(), ExpectedFrameworkDirName, FrameworkName);
			if (FileReference.Exists(FallbackPath))
			{
				return FallbackPath;
			}

			throw new AutomationException(
				"IOSLibraryPackager: Unable to locate built dynamic framework binary '{0}/{1}' (checked receipt and {2}). Ensure the target was compiled with -BuildAsLibrary.",
				ExpectedFrameworkDirName,
				FrameworkName,
				FallbackPath);
		}

		private static string RunExternalTool(string Executable, string Arguments, ILogger Logger, bool bThrowOnError = true)
		{
			Logger.LogInformation("IOSLibraryPackager: Running {Exe} {Args}", Executable, Arguments);
			int ExitCode;
			string Output = UnrealBuildTool.Utils.RunLocalProcessAndReturnStdOut(Executable, Arguments, Logger, out ExitCode);
			if (ExitCode != 0 && bThrowOnError)
			{
				throw new AutomationException("Command failed (exit {0}): {1} {2}\n{3}", ExitCode, Executable, Arguments, Output);
			}
			return Output;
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
			bool bIsSimulator = Receipt.Architectures.SingleArchitecture == UnrealArch.IOSSimulator;
			string ArchSlice = bIsSimulator ? "ios-arm64-simulator" : "ios-arm64";

			FileReference BuiltDylib = LocateBuiltDylib(SC, Receipt, FrameworkName, Config);
			string MinOSVersion = ReadMinimumOSVersionFromMachO(BuiltDylib, Params, Logger);
			Logger.LogInformation("IOSLibraryPackager: Packaging {FrameworkName} ({Config}, Slice={Slice}, MinOS={MinOS}) from {Binary}",
				FrameworkName, Config, ArchSlice, MinOSVersion, BuiltDylib);

			ReceiptProperty LinkedModsProp = Receipt.AdditionalProperties.FirstOrDefault(p => p.Name == "AutoTrim.LinkedModules");
			if (LinkedModsProp != null)
			{
				int ModCount = string.IsNullOrWhiteSpace(LinkedModsProp.Value)
					? 0
					: LinkedModsProp.Value.Split(',', StringSplitOptions.RemoveEmptyEntries).Length;
				List<string> StrippedFlags = Receipt.AdditionalProperties
					.Where(p => p.Name.StartsWith("AutoTrim.bCompile", StringComparison.Ordinal)
						&& string.Equals(p.Value, "false", StringComparison.OrdinalIgnoreCase))
					.Select(p => p.Name.Substring("AutoTrim.".Length))
					.ToList();
				Logger.LogInformation("[UE59 AutoTrim] IOSLibraryPackager: shaken framework links {Count} modules; stripped switches=[{Stripped}]",
					ModCount, StrippedFlags.Count > 0 ? string.Join(", ", StrippedFlags) : "none");
			}

			DirectoryReference BaseRoot = SC.IsCodeBasedProject ? SC.ProjectRoot : SC.EngineRoot;
			DirectoryReference ConfigStagingRoot = DirectoryReference.Combine(
				BaseRoot, "Intermediate", "IOS", "LibraryPackage", Config.ToString());

			// Remove any legacy flat <Config>/<FrameworkName>.framework staging folder so slice discovery stays clean.
			DirectoryReference LegacyFlatFrameworkDir = DirectoryReference.Combine(ConfigStagingRoot, FrameworkName + ".framework");
			if (DirectoryReference.Exists(LegacyFlatFrameworkDir))
			{
				DirectoryReference.Delete(LegacyFlatFrameworkDir, true);
			}

			DirectoryReference SliceStagingDir = DirectoryReference.Combine(ConfigStagingRoot, ArchSlice);
			if (DirectoryReference.Exists(SliceStagingDir))
			{
				DirectoryReference.Delete(SliceStagingDir, true);
			}
			DirectoryReference FrameworkDir = DirectoryReference.Combine(SliceStagingDir, FrameworkName + ".framework");
			DirectoryReference.CreateDirectory(FrameworkDir);

			// 1. Copy Mach-O dynamic library binary
			FileReference FrameworkBinary = FileReference.Combine(FrameworkDir, FrameworkName);
			FileReference.Copy(BuiltDylib, FrameworkBinary, true);

			// Strip local non-exported symbols in Shipping while keeping global/Obj-C symbols intact
			if (Config == UnrealTargetConfiguration.Shipping)
			{
				RunExternalTool("/usr/bin/xcrun", $"strip -x \"{FrameworkBinary}\"", Logger, bThrowOnError: true);
			}

			// Ensure install name is @rpath/<FrameworkName>.framework/<FrameworkName>
			RunExternalTool("/usr/bin/xcrun", $"install_name_tool -id \"@rpath/{FrameworkName}.framework/{FrameworkName}\" \"{FrameworkBinary}\"", Logger, bThrowOnError: true);

			// 2. Write standard Apple dynamic framework Info.plist
			string SupportedPlatform = bIsSimulator ? "iPhoneSimulator" : "iPhoneOS";
			string BundleId = GetBundleIdentifier(Params, FrameworkName);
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

			// 2b. Bundle Apple Privacy Manifest (PrivacyInfo.xcprivacy) to satisfy App Store ITMS-91053
			FileReference ProjectPrivacyManifest = FileReference.Combine(SC.ProjectRoot, "Build", "IOS", "Resources", "UEMetadata", "PrivacyInfo.xcprivacy");
			FileReference EnginePrivacyManifest = FileReference.Combine(SC.EngineRoot, "Build", "IOS", "Resources", "UEMetadata", "PrivacyInfo.xcprivacy");
			FileReference PrivacyManifestSrc = FileReference.Exists(ProjectPrivacyManifest) ? ProjectPrivacyManifest : EnginePrivacyManifest;
			if (!FileReference.Exists(PrivacyManifestSrc))
			{
				throw new AutomationException(
					"IOSLibraryPackager: Missing PrivacyInfo.xcprivacy (checked {0} and {1}).",
					ProjectPrivacyManifest,
					EnginePrivacyManifest);
			}
			FileReference.Copy(PrivacyManifestSrc, FileReference.Combine(FrameworkDir, "PrivacyInfo.xcprivacy"), true);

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

				FileReference DestHeader = FileReference.Combine(HeadersDir, HeaderName);
				if (HeaderName.Equals("UnrealEmbedView.h", StringComparison.Ordinal))
				{
					// Rewrite quoted include to framework angle-bracket include so -Wquoted-include-in-framework-header is clean.
					string HeaderContent = File.ReadAllText(SrcHeader.FullName, Encoding.UTF8);
					HeaderContent = HeaderContent.Replace("#import \"UnrealEngineHost.h\"", $"#import <{FrameworkName}/UnrealEngineHost.h>");
					File.WriteAllText(DestHeader.FullName, HeaderContent, new UTF8Encoding(false));
				}
				else
				{
					FileReference.Copy(SrcHeader, DestHeader, true);
				}
			}

			string UmbrellaHeader = $@"// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.
// Auto-generated umbrella header for {FrameworkName}.framework

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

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
			if (!DirectoryReference.Exists(StagedCookedData) || !Directory.EnumerateFiles(StagedCookedData.FullName, "*", SearchOption.AllDirectories).Any())
			{
				throw new AutomationException(
					"IOSLibraryPackager: Missing or empty staged cookeddata directory at {0}. Run with -cook -stage before packaging the self-contained iOS library.",
					StagedCookedData);
			}
			DirectoryReference DestCookedData = DirectoryReference.Combine(FrameworkDir, "cookeddata");
			RunExternalTool("/usr/bin/ditto", $"\"{StagedCookedData}\" \"{DestCookedData}\"", Logger);

			FileReference StagedCmdLine = FileReference.Combine(SC.StageDirectory, "uecommandline.txt");
			if (FileReference.Exists(StagedCmdLine))
			{
				FileReference.Copy(StagedCmdLine, FileReference.Combine(FrameworkDir, "uecommandline.txt"), true);
			}

			bool bAutoTrimAudioStripped = Receipt.HasValueForAdditionalProperty("AutoTrim.bCompileAudio", "false");
			FileReference StagedMuteCaf = FileReference.Combine(SC.StageDirectory, "mute.caf");
			if (!bAutoTrimAudioStripped && FileReference.Exists(StagedMuteCaf))
			{
				FileReference.Copy(StagedMuteCaf, FileReference.Combine(FrameworkDir, "mute.caf"), true);
			}

			// Strip any stray .DS_Store files before wrapping
			foreach (string DSStore in Directory.EnumerateFiles(FrameworkDir.FullName, ".DS_Store", SearchOption.AllDirectories))
			{
				File.Delete(DSStore);
			}

			// 5. Emit output XCFramework (merging all staged arch slices) or raw .framework + CocoaPods .podspec
			DirectoryReference OutputRoot = GetLibraryOutputRoot(SC, Config);
			DirectoryReference.CreateDirectory(OutputRoot);

			// Stage matching dSYM next to this slice (supporting both bundle directory and flat file formats)
			string CandidateDsymPath = Path.Combine(BuiltDylib.Directory.ParentDirectory.FullName, FrameworkName + ".dSYM");
			if (Directory.Exists(CandidateDsymPath))
			{
				DirectoryReference StagedDsymDir = DirectoryReference.Combine(SliceStagingDir, FrameworkName + ".dSYM");
				RunExternalTool("/usr/bin/ditto", $"\"{CandidateDsymPath}\" \"{StagedDsymDir}\"", Logger);
			}
			else if (File.Exists(CandidateDsymPath))
			{
				FileReference FlatDsymDest = FileReference.Combine(OutputRoot, $"{FrameworkName}.{ArchSlice}.dSYM");
				File.Copy(CandidateDsymPath, FlatDsymDest.FullName, true);
				Logger.LogInformation(
					"IOSLibraryPackager: Copied flat dSYM file to {Dest}. Enable bGeneratedSYMBundle=True to embed dSYM bundles inside the XCFramework via -debug-symbols.",
					FlatDsymDest);
			}

			string VendoredName;
			if (bGenerateXCFramework)
			{
				DirectoryReference XCFrameworkDir = DirectoryReference.Combine(OutputRoot, FrameworkName + ".xcframework");
				if (DirectoryReference.Exists(XCFrameworkDir))
				{
					DirectoryReference.Delete(XCFrameworkDir, true);
				}

				// Merge all available per-architecture slices staged under ConfigStagingRoot (e.g. ios-arm64 + ios-arm64-simulator)
				StringBuilder XcArgs = new StringBuilder("-create-xcframework");
				List<string> IncludedSlices = new List<string>();
				foreach (DirectoryReference SliceDir in DirectoryReference.EnumerateDirectories(ConfigStagingRoot).OrderBy(d => d.GetDirectoryName(), StringComparer.Ordinal))
				{
					DirectoryReference SliceFrameworkDir = DirectoryReference.Combine(SliceDir, FrameworkName + ".framework");
					FileReference SliceFrameworkBin = FileReference.Combine(SliceFrameworkDir, FrameworkName);
					if (!FileReference.Exists(SliceFrameworkBin))
					{
						continue;
					}

					XcArgs.Append($" -framework \"{SliceFrameworkDir}\"");
					IncludedSlices.Add(SliceDir.GetDirectoryName());

					// Only pass -debug-symbols for bundle-directory .dSYM (xcodebuild rejects flat files)
					DirectoryReference SliceDsymDir = DirectoryReference.Combine(SliceDir, FrameworkName + ".dSYM");
					if (Directory.Exists(SliceDsymDir.FullName))
					{
						XcArgs.Append($" -debug-symbols \"{SliceDsymDir}\"");
					}
				}

				if (IncludedSlices.Count == 0)
				{
					throw new AutomationException("IOSLibraryPackager: No valid framework slices found under {0}.", ConfigStagingRoot);
				}

				XcArgs.Append($" -output \"{XCFrameworkDir}\"");
				Logger.LogInformation("IOSLibraryPackager: Creating XCFramework with slices: {Slices}", string.Join(", ", IncludedSlices));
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
			string Homepage = GetPodspecHomepage(Params);
			string PodspecContent = $@"# Auto-generated by Unreal Engine (bBuildAsLibrary=true)
Pod::Spec.new do |s|
  s.name                  = '{FrameworkName}'
  s.version               = '1.0.0'
  s.summary               = 'Embeddable Unreal Engine iOS dynamic framework (Unreal-as-a-Library).'
  s.description           = 'Self-contained Unreal Engine iOS {VendoredName} bundling engine runtime, cooked assets, privacy manifest, and pure Objective-C/Swift UnrealEngineHost + UnrealEmbedView API.'
  s.homepage              = '{Homepage}'
  s.license               = {{ :type => 'Unreal Engine EULA', :text => 'Governed by the Unreal Engine End User License Agreement (https://www.unrealengine.com/eula).' }}
  s.author                = {{ 'Unreal Engine Library' => 'noreply@example.com' }}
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
