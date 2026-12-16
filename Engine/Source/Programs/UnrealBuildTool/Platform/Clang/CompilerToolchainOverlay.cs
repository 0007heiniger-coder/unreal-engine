// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

using System;
using System.IO;
using EpicGames.Core;

namespace UnrealBuildTool
{
	/// <summary>
	/// Resolves an optional Angelo compiler-toolchain LLVM/LLD installation
	/// (https://github.com/call-me-sensei-app/compiler-toolchain) for UBT Clang-based toolchains.
	/// Opt-in via COMPILER_TOOLCHAIN_LLVM_DIR, UE_COMPILER_TOOLCHAIN_LLVM, UE_ANGELO_LLVM_DIR,
	/// COMPILER_TOOLCHAIN_DIR, or UE_USE_COMPILER_TOOLCHAIN=1 (~/.compiler-toolchain/llvm).
	/// Disable explicitly with UE_DISABLE_COMPILER_TOOLCHAIN=1.
	/// </summary>
	internal static class CompilerToolchainOverlay
	{
		private static bool IsTruthy(string? Value)
		{
			return String.Equals(Value, "1", StringComparison.OrdinalIgnoreCase)
				|| String.Equals(Value, "true", StringComparison.OrdinalIgnoreCase)
				|| String.Equals(Value, "yes", StringComparison.OrdinalIgnoreCase);
		}

		private static DirectoryReference? NormalizeBinDir(string? CandidatePath)
		{
			if (String.IsNullOrWhiteSpace(CandidatePath))
			{
				return null;
			}

			string Expanded = CandidatePath.Trim();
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
		/// Returns the LLVM/LLD bin directory of the configured compiler-toolchain overlay, or null when not enabled.
		/// </summary>
		public static DirectoryReference? ResolveLlvmBinDir()
		{
			if (IsTruthy(Environment.GetEnvironmentVariable("UE_DISABLE_COMPILER_TOOLCHAIN")))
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

			if (IsTruthy(Environment.GetEnvironmentVariable("UE_USE_COMPILER_TOOLCHAIN")))
			{
				string Home = Environment.GetFolderPath(Environment.SpecialFolder.UserProfile);
				if (!String.IsNullOrWhiteSpace(Home))
				{
					DirectoryReference? BinDir = NormalizeBinDir(Path.Combine(Home, ".compiler-toolchain", "llvm"));
					if (BinDir != null)
					{
						return BinDir;
					}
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
	}
}
