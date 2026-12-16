// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using System.IO;
using System.Text;
using EpicGames.Core;

namespace UnrealBuildTool
{
	/// <summary>
	/// Resolves the Angelo compiler-toolchain LLVM/LLD installation
	/// (https://github.com/call-me-sensei-app/compiler-toolchain) for UBT Clang-based toolchains.
	/// Automatically detects ~/.compiler-toolchain/llvm when installed, or honors explicit overrides via
	/// COMPILER_TOOLCHAIN_LLVM_DIR, UE_COMPILER_TOOLCHAIN_LLVM, UE_ANGELO_LLVM_DIR, or COMPILER_TOOLCHAIN_DIR.
	/// Set UE_REQUIRE_COMPILER_TOOLCHAIN=1 to fail fast in CI when missing; disable explicitly with UE_DISABLE_COMPILER_TOOLCHAIN=1.
	/// </summary>
	internal static class CompilerToolchainOverlay
	{
		public static bool IsTruthy(string? Value)
		{
			return String.Equals(Value, "1", StringComparison.OrdinalIgnoreCase)
				|| String.Equals(Value, "true", StringComparison.OrdinalIgnoreCase)
				|| String.Equals(Value, "yes", StringComparison.OrdinalIgnoreCase);
		}

		public static bool IsExplicitlyDisabled()
		{
			return IsTruthy(Environment.GetEnvironmentVariable("UE_DISABLE_COMPILER_TOOLCHAIN"));
		}

		public static bool IsRequired()
		{
			return !IsExplicitlyDisabled() && IsTruthy(Environment.GetEnvironmentVariable("UE_REQUIRE_COMPILER_TOOLCHAIN"));
		}

		public static string GetMissingNotice(string Feature)
		{
			return $"NOTE: call-me-sensei-app/compiler-toolchain ({Feature}) not detected; falling back to stock toolchain. "
				+ "Install to ~/.compiler-toolchain/llvm or set COMPILER_TOOLCHAIN_LLVM_DIR "
				+ "(https://github.com/call-me-sensei-app/compiler-toolchain — see docs/COMPILER_TOOLCHAIN.md; "
				+ "set UE_DISABLE_COMPILER_TOOLCHAIN=1 to silence).";
		}

		public static void EnsureAvailableIfRequired(string Feature)
		{
			if (IsRequired())
			{
				throw new BuildException(
					$"UE_REQUIRE_COMPILER_TOOLCHAIN=1 is set, but call-me-sensei-app/compiler-toolchain ({Feature}) was not detected. "
					+ "Install it with: curl -fsSL https://raw.githubusercontent.com/call-me-sensei-app/compiler-toolchain/main/scripts/install.sh "
					+ "| bash -s -- --version v2026.12.1 --components llvm,shaders --prefix \"$HOME/.compiler-toolchain\" "
					+ "(or set COMPILER_TOOLCHAIN_LLVM_DIR / NDKROOT overlay — see docs/COMPILER_TOOLCHAIN.md).");
			}
		}

		private static DirectoryReference? NormalizeBinDir(string? CandidatePath)
		{
			if (String.IsNullOrWhiteSpace(CandidatePath))
			{
				return null;
			}

			string Expanded = CandidatePath.Trim();
			if (Expanded == "~" || Expanded.StartsWith("~/", StringComparison.Ordinal) || Expanded.StartsWith("~\\", StringComparison.Ordinal))
			{
				string Home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
				if (!String.IsNullOrWhiteSpace(Home))
				{
					Expanded = Expanded.Length == 1 ? Home : Path.Combine(Home, Expanded.Substring(2));
				}
			}
			if (!Directory.Exists(Expanded))
			{
				return null;
			}

			string BinSubDir = Path.Combine(Expanded, "bin");
			if (Directory.Exists(BinSubDir))
			{
				return new DirectoryReference(BinSubDir);
			}

			return new DirectoryReference(Expanded);
		}

		/// <summary>
		/// Returns the LLVM/LLD bin directory of the configured compiler-toolchain overlay, or null when disabled or not installed.
		/// Automatically detects ~/.compiler-toolchain/llvm/bin when present on disk.
		/// </summary>
		public static DirectoryReference? ResolveLlvmBinDir()
		{
			if (IsExplicitlyDisabled())
			{
				return null;
			}

			string?[] DirectEnvVars =
			{
				Environment.GetEnvironmentVariable("COMPILER_TOOLCHAIN_LLVM_DIR"),
				Environment.GetEnvironmentVariable("UE_COMPILER_TOOLCHAIN_LLVM"),
				Environment.GetEnvironmentVariable("UE_ANGELO_LLVM_DIR"),
			};

			foreach (string? Candidate in DirectEnvVars)
			{
				DirectoryReference? BinDir = NormalizeBinDir(Candidate);
				if (BinDir != null)
				{
					return BinDir;
				}
			}

			string? ToolchainRoot = Environment.GetEnvironmentVariable("COMPILER_TOOLCHAIN_DIR");
			if (!String.IsNullOrWhiteSpace(ToolchainRoot))
			{
				DirectoryReference? BinDir = NormalizeBinDir(Path.Combine(ToolchainRoot.Trim(), "llvm"));
				if (BinDir != null)
				{
					return BinDir;
				}
			}

			// Auto-detect canonical install path (~/.compiler-toolchain/llvm/bin) by default so
			// developers and coding agents use call-me-sensei-app/compiler-toolchain automatically.
			string Home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
			if (!String.IsNullOrWhiteSpace(Home))
			{
				string DefaultBin = Path.Combine(Home, ".compiler-toolchain", "llvm", "bin");
				if (Directory.Exists(DefaultBin))
				{
					return new DirectoryReference(DefaultBin);
				}
			}

			return null;
		}

		/// <summary>
		/// Resolves a named executable inside the configured compiler-toolchain LLVM bin directory.
		/// </summary>
		public static FileReference? ResolveTool(string ToolBaseName)
		{
			DirectoryReference? BinDir = ResolveLlvmBinDir();
			if (BinDir == null)
			{
				return null;
			}

			string Suffix = BuildHostPlatform.Current.BinarySuffix;
			FileReference WithSuffix = FileReference.Combine(BinDir, $"{ToolBaseName}{Suffix}");
			if (FileReference.Exists(WithSuffix))
			{
				return WithSuffix;
			}

			if (!String.IsNullOrEmpty(Suffix))
			{
				FileReference Bare = FileReference.Combine(BinDir, ToolBaseName);
				if (FileReference.Exists(Bare))
				{
					return Bare;
				}
			}

			return null;
		}

		/// <summary>
		/// Resolves Angelo ld64.lld for macOS linking unless opted out via UE_MAC_USE_SYSTEM_LD=1
		/// or building a Shipping configuration (unless UE_MAC_FORCE_LLD=1).
		/// </summary>
		public static FileReference? ResolveMacLldPath(ReadOnlyTargetRules? Target)
		{
			if (IsTruthy(Environment.GetEnvironmentVariable("UE_MAC_USE_SYSTEM_LD")))
			{
				return null;
			}

			if (Target != null && Target.Configuration == UnrealTargetConfiguration.Shipping
				&& !IsTruthy(Environment.GetEnvironmentVariable("UE_MAC_FORCE_LLD")))
			{
				return null;
			}

			return ResolveTool("ld64.lld");
		}

		/// <summary>
		/// Returns a stable content/mtime fingerprint for a resolved tool executable so replacing a tool in place
		/// invalidates UBT makefiles and link action CommandVersions.
		/// </summary>
		public static string GetToolFingerprint(FileReference? ToolPath)
		{
			if (ToolPath == null || !FileReference.Exists(ToolPath))
			{
				return "none";
			}
			try
			{
				FileInfo Info = new FileInfo(ToolPath.FullName);
				return $"{ToolPath.FullName}|{Info.Length}|{Info.LastWriteTimeUtc.Ticks}";
			}
			catch
			{
				return ToolPath.FullName;
			}
		}

		/// <summary>
		/// Appends compiler-toolchain overlay and AgentEditor target env state to UBT's external build metadata
		/// so toggling any overlay or target env knob automatically invalidates cached UBT makefiles.
		/// </summary>
		public static void AppendExternalBuildMetadata(StringBuilder Metadata)
		{
			DirectoryReference? BinDir = ResolveLlvmBinDir();
			Metadata.AppendLine($"CompilerToolchainOverlay.BinDir={BinDir?.FullName ?? "none"}");
			if (BinDir != null)
			{
				Metadata.AppendLine($"CompilerToolchainOverlay.Clang={GetToolFingerprint(ResolveTool("clang++"))}");
				Metadata.AppendLine($"CompilerToolchainOverlay.Lld={GetToolFingerprint(ResolveTool("ld.lld"))}");
				Metadata.AppendLine($"CompilerToolchainOverlay.Ld64Lld={GetToolFingerprint(ResolveTool("ld64.lld"))}");
			}
			Metadata.AppendLine($"CompilerToolchainOverlay.Disabled={Environment.GetEnvironmentVariable("UE_DISABLE_COMPILER_TOOLCHAIN") ?? ""}");
			Metadata.AppendLine($"CompilerToolchainOverlay.MacUseSystemLd={Environment.GetEnvironmentVariable("UE_MAC_USE_SYSTEM_LD") ?? ""}");
			Metadata.AppendLine($"CompilerToolchainOverlay.MacForceLld={Environment.GetEnvironmentVariable("UE_MAC_FORCE_LLD") ?? ""}");
			Metadata.AppendLine($"AgentEditor.UniqueBuild={Environment.GetEnvironmentVariable("UE_AGENT_EDITOR_UNIQUE_BUILD") ?? ""}");
			Metadata.AppendLine($"AgentEditor.ExtraPlugins={Environment.GetEnvironmentVariable("UE_AGENT_EDITOR_EXTRA_PLUGINS") ?? ""}");
		}
	}
}
