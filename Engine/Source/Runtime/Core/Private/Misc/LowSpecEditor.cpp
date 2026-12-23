// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "Misc/LowSpecEditor.h"

#include "Containers/Array.h"
#include "Containers/UnrealString.h"
#include "CoreGlobals.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Logging/LogMacros.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/AgentMode.h"
#include "Misc/CommandLine.h"
#include "Misc/CString.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

#include <atomic>

namespace UE::LowSpecEditor
{
	namespace Private
	{
		static std::atomic<bool> GInitialized{false};
		static std::atomic<bool> GSuppressed{false};
		static std::atomic<bool> GLiteMode{false};
		static std::atomic<bool> GExplicitLowSpec{false};
		static std::atomic<bool> GAutoLowRAM{false};
		static std::atomic<bool> GAutoLowGPU{false};
		static std::atomic<bool> GIsIntegratedGPU{false};
		static std::atomic<bool> GIsInteractiveEditor{false};
		static std::atomic<bool> GLowQualityRequested{false};
		static std::atomic<bool> GRuntimeCVarsAppliedOnce{false};
		static std::atomic<uint32> GEffectiveRAMGB{0};
		static std::atomic<uint64> GDedicatedVRAMMB{0};

		struct FSavedLowQualityCVar
		{
			FString Name;
			FString PrevValue;
			EConsoleVariableFlags AppliedSetBy = ECVF_SetByScalability;
		};

		static TArray<FSavedLowQualityCVar> GSavedLowQualityCVars;
		static bool GInLowQualityCallback = false;

		static bool IsEnvTruthy(const TCHAR* EnvName)
		{
			const FString Val = FPlatformMisc::GetEnvironmentVariable(EnvName);
			return Val == TEXT("1") || Val.Equals(TEXT("true"), ESearchCase::IgnoreCase);
		}

		static bool IsEnvFalsy(const TCHAR* EnvName)
		{
			const FString Val = FPlatformMisc::GetEnvironmentVariable(EnvName);
			return Val == TEXT("0") || Val.Equals(TEXT("false"), ESearchCase::IgnoreCase);
		}

		static bool IsLiteEditorExecutable()
		{
#if WITH_EDITOR && PLATFORM_DESKTOP && !IS_PROGRAM
			const FString ExeBaseName = FPaths::GetBaseFilename(FPlatformProcess::ExecutablePath());
			return ExeBaseName.Equals(TEXT("LiteEditor"), ESearchCase::IgnoreCase) ||
				ExeBaseName.StartsWith(TEXT("LiteEditor-"), ESearchCase::IgnoreCase);
#else
			return false;
#endif
		}

		static bool HasAutomationExecCmd(const TCHAR* CommandLine)
		{
			const TCHAR* Cursor = CommandLine;
			FString ExecCmds;
			while (FParse::Value(Cursor, TEXT("ExecCmds="), ExecCmds, /*bShouldStopOnSeparator=*/false, &Cursor))
			{
				if (ExecCmds.Contains(TEXT("Automation"), ESearchCase::IgnoreCase))
				{
					return true;
				}
			}
			return false;
		}

		static bool HasExplicitLowSpecOptIn(const TCHAR* CommandLine)
		{
			uint32 SimulatedRamGB = 0;
			return FParse::Param(CommandLine, TEXT("LiteEditor")) ||
				FParse::Param(CommandLine, TEXT("LowSpecEditor")) ||
				FParse::Param(CommandLine, TEXT("LiteEditorLowQuality")) ||
				FParse::Param(CommandLine, TEXT("LowSpecEditorLowQuality")) ||
				FParse::Param(CommandLine, TEXT("SimulateIntegratedGPU")) ||
				(FParse::Value(CommandLine, TEXT("SimulateLowSpecRAMGB="), SimulatedRamGB) && SimulatedRamGB > 0) ||
				IsEnvTruthy(TEXT("UE_LITE_EDITOR")) ||
				IsEnvTruthy(TEXT("UE_LOW_SPEC_EDITOR")) ||
				IsLiteEditorExecutable();
		}

		static bool IsInteractiveDesktopEditorCommandLine(const TCHAR* CommandLine)
		{
#if WITH_EDITOR && PLATFORM_DESKTOP && !IS_PROGRAM
			if (!CommandLine)
			{
				return false;
			}
			// Never activate for commandlets (-run=cook, etc.), -game, -server, -nullrhi, -buildmachine, or -AgentEditor/-AgentMode.
			FString UnusedVal;
			if (FParse::Value(CommandLine, TEXT("-run="), UnusedVal) ||
				FParse::Param(CommandLine, TEXT("game")) ||
				FParse::Param(CommandLine, TEXT("server")) ||
				FParse::Param(CommandLine, TEXT("nullrhi")) ||
				FParse::Param(CommandLine, TEXT("buildmachine")) ||
				UE::AgentMode::IsAgentEditorEnabled() ||
				UE::AgentMode::IsEnabled())
			{
				return false;
			}

			// Suppress automatic activation on CI/unattended runs, offscreen renders, Movie Render Queue,
			// or Automation test launches so rendering/screenshot output is never altered unexpectedly,
			// unless the caller explicitly opted in via -LiteEditor / -LowSpecEditor / -Simulate*.
			const bool bAutomatedOrOffscreen =
				FParse::Param(CommandLine, TEXT("unattended")) ||
				FParse::Param(CommandLine, TEXT("RenderOffscreen")) ||
				FParse::Param(CommandLine, TEXT("MoviePipelineConfig")) ||
				FParse::Value(CommandLine, TEXT("-MoviePipelineConfig="), UnusedVal) ||
				FParse::Value(CommandLine, TEXT("MoviePipelineConfig="), UnusedVal) ||
				FParse::Param(CommandLine, TEXT("AutomationTest")) ||
				FParse::Value(CommandLine, TEXT("-TestExit="), UnusedVal) ||
				FParse::Value(CommandLine, TEXT("-ReportExportPath="), UnusedVal) ||
				HasAutomationExecCmd(CommandLine);
			if (bAutomatedOrOffscreen && !HasExplicitLowSpecOptIn(CommandLine))
			{
				return false;
			}

			return true;
#else
			return false;
#endif
		}

		static void AppendSwitchIfMissing(TCHAR* CommandLine, int32 Capacity, const TCHAR* Switch)
		{
			if (FParse::Param(CommandLine, Switch))
			{
				return;
			}
			const int32 Length = FCString::Strlen(CommandLine);
			const int32 Needed = 2 + FCString::Strlen(Switch); // " -" + Switch
			if (Length + Needed + 1 > Capacity)
			{
				return;
			}
			FCString::StrncatTruncateDest(CommandLine, Capacity, TEXT(" -"));
			FCString::StrncatTruncateDest(CommandLine, Capacity, Switch);
		}

		// Compute a safe SetBy priority that never escalates above ECVF_SetByDeviceProfile,
		// never triggers lower-priority CanChange warnings, and preserves the Editor Scalability
		// menu for ECVF_Scalability CVars (using ECVF_SetByScalability when SetBy <= ECVF_SetByScalability).
		static bool TryResolveTargetSetBy(const IConsoleVariable* Var, EConsoleVariableFlags& OutTargetSetBy)
		{
			const EConsoleVariableFlags CurrentSetBy = static_cast<EConsoleVariableFlags>(Var->GetFlags() & ECVF_SetByMask);
			if (CurrentSetBy > ECVF_SetByDeviceProfile)
			{
				return false;
			}
			const EConsoleVariableFlags PreferredMinSetBy = Var->TestFlags(ECVF_Scalability)
				? ECVF_SetByScalability
				: ECVF_SetByGameSetting;
			OutTargetSetBy = (CurrentSetBy > PreferredMinSetBy) ? CurrentSetBy : PreferredMinSetBy;
			return true;
		}

		static void RecordLowQualityCVarIfMissing(TArray<FSavedLowQualityCVar>* OutSaved, const TCHAR* Name, const FString& PrevValue, EConsoleVariableFlags AppliedSetBy)
		{
			if (!OutSaved)
			{
				return;
			}
			const FString NameStr(Name);
			for (const FSavedLowQualityCVar& Existing : *OutSaved)
			{
				if (Existing.Name.Equals(NameStr, ESearchCase::IgnoreCase))
				{
					return;
				}
			}
			OutSaved->Add({ NameStr, PrevValue, AppliedSetBy });
		}

		static bool SetIntIfNotUserOverridden(const TCHAR* Name, int32 Value, TArray<FSavedLowQualityCVar>* OutSaved = nullptr)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				EConsoleVariableFlags TargetSetBy = ECVF_SetByScalability;
				if (TryResolveTargetSetBy(Var, TargetSetBy) && Var->GetInt() != Value)
				{
					RecordLowQualityCVarIfMissing(OutSaved, Name, Var->GetString(), TargetSetBy);
					Var->Set(Value, TargetSetBy);
					return true;
				}
			}
			return false;
		}

		static bool ClampIntMaxIfNotUserOverridden(const TCHAR* Name, int32 MaxValue, TArray<FSavedLowQualityCVar>* OutSaved = nullptr, bool bClampZeroOrNegative = true)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				EConsoleVariableFlags TargetSetBy = ECVF_SetByScalability;
				const int32 Current = Var->GetInt();
				const bool bNeedsClamp = (bClampZeroOrNegative && Current <= 0) || (Current > MaxValue);
				if (TryResolveTargetSetBy(Var, TargetSetBy) && bNeedsClamp)
				{
					RecordLowQualityCVarIfMissing(OutSaved, Name, Var->GetString(), TargetSetBy);
					Var->Set(MaxValue, TargetSetBy);
					return true;
				}
			}
			return false;
		}

		static bool ClampFloatMaxIfNotUserOverridden(const TCHAR* Name, float MaxValue)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				EConsoleVariableFlags TargetSetBy = ECVF_SetByScalability;
				const float Current = Var->GetFloat();
				if (TryResolveTargetSetBy(Var, TargetSetBy) && (Current <= 0.0f || Current > MaxValue))
				{
					Var->Set(MaxValue, TargetSetBy);
					return true;
				}
			}
			return false;
		}

		static bool SetFloatIfNotUserOverridden(const TCHAR* Name, float Value)
		{
			if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(Name))
			{
				EConsoleVariableFlags TargetSetBy = ECVF_SetByScalability;
				if (TryResolveTargetSetBy(Var, TargetSetBy) && !FMath::IsNearlyEqual(Var->GetFloat(), Value))
				{
					Var->Set(Value, TargetSetBy);
					return true;
				}
			}
			return false;
		}

		static int32 ApplyLowQualityCVars(bool bEnable)
		{
			int32 ChangedCount = 0;
			if (bEnable)
			{
				TArray<FSavedLowQualityCVar>* SaveTarget = &GSavedLowQualityCVars;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.Shadow.Virtual.Enable"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.Shadow.Virtual.Cache.StaticSeparate"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += ClampIntMaxIfNotUserOverridden(TEXT("r.Shadow.MaxCSMResolution"), 1024, SaveTarget) ? 1 : 0;
				ChangedCount += ClampIntMaxIfNotUserOverridden(TEXT("r.Shadow.CSM.MaxCascades"), 2, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.Lumen.HardwareRayTracing"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.RayTracing.Enable"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.Lumen.Reflections.Allow"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.Lumen.DiffuseIndirect.Allow"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.MegaLights.Allowed"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.DistanceFieldAO"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.VolumetricFog"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.VolumetricCloud"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += ClampIntMaxIfNotUserOverridden(TEXT("r.AntiAliasingMethod"), 2, SaveTarget, /*bClampZeroOrNegative=*/false) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.HairStrands.Enable"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.SSR.Quality"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.MotionBlurQuality"), 0, SaveTarget) ? 1 : 0;
				ChangedCount += SetIntIfNotUserOverridden(TEXT("r.DepthOfFieldQuality"), 0, SaveTarget) ? 1 : 0;
			}
			else if (!GSavedLowQualityCVars.IsEmpty())
			{
				for (const FSavedLowQualityCVar& Entry : GSavedLowQualityCVars)
				{
					if (IConsoleVariable* Var = IConsoleManager::Get().FindConsoleVariable(*Entry.Name))
					{
						const EConsoleVariableFlags CurrentSetBy = static_cast<EConsoleVariableFlags>(Var->GetFlags() & ECVF_SetByMask);
						if (CurrentSetBy <= Entry.AppliedSetBy)
						{
							Var->Set(*Entry.PrevValue, Entry.AppliedSetBy);
							++ChangedCount;
						}
					}
				}
				GSavedLowQualityCVars.Reset();
			}
			return ChangedCount;
		}

		static void OnLowQualityCVarChanged(IConsoleVariable* Var)
		{
			if (GInLowQualityCallback || !Var)
			{
				return;
			}
			const bool bEnable = (Var->GetInt() != 0);
			GLowQualityRequested.store(bEnable, std::memory_order_release);

			// Defer live application until after RHIInit / first ApplyRuntimeCVars() so setting
			// Editor.LowSpec.LowQuality=1 in ConsoleVariables.ini never triggers render-state rebuilds pre-RHI.
			if (!GRuntimeCVarsAppliedOnce.load(std::memory_order_acquire) || !IsInGameThread())
			{
				return;
			}

			GInLowQualityCallback = true;
			const int32 Changed = ApplyLowQualityCVars(bEnable);
			GInLowQualityCallback = false;

			UE_LOG(LogInit, Display, TEXT("LowSpecEditor: Editor.LowSpec.LowQuality set to %d (%d CVars %s)."),
				bEnable ? 1 : 0, Changed, bEnable ? TEXT("applied") : TEXT("restored"));
		}

		static TAutoConsoleVariable<int32> CVarLowSpecLowQuality(
			TEXT("Editor.LowSpec.LowQuality"),
			0,
			TEXT("Opt-in GPU quality reduction for low-spec integrated GPUs (0 = 100% visual parity, 1 = low quality).\n")
			TEXT("Live-toggles VSM, Lumen GI/Reflections/HWRT, Ray Tracing, MegaLights, DFAO, Volumetric Fog/Cloud, ")
			TEXT("HairStrands, SSR, Motion Blur, DoF, TAA, and CSM cascades/resolution."),
			FConsoleVariableDelegate::CreateStatic(&OnLowQualityCVarChanged),
			ECVF_Default);

		bool ApplyToCommandLine(TCHAR* CommandLine, int32 Capacity)
		{
			if (!CommandLine)
			{
				return false;
			}

			// CommandLine.cpp calls ApplyToCommandLine twice (CmdLine and LoggingCmdLine).
			// Detect hardware & flags once, then apply switches deterministically to both buffers.
			if (!GInitialized.load(std::memory_order_acquire))
			{
				const bool bInteractiveEditor = IsInteractiveDesktopEditorCommandLine(CommandLine);
				GIsInteractiveEditor.store(bInteractiveEditor, std::memory_order_relaxed);

				const bool bSuppressed =
					!bInteractiveEditor ||
					FParse::Param(CommandLine, TEXT("NoLowSpecEditor")) ||
					FParse::Param(CommandLine, TEXT("DisableLowSpecEditor")) ||
					FParse::Param(CommandLine, TEXT("NoLiteEditor")) ||
					IsEnvFalsy(TEXT("UE_LOW_SPEC_EDITOR"));
				GSuppressed.store(bSuppressed, std::memory_order_relaxed);

				uint32 RamGB = FPlatformMemory::GetConstants().TotalPhysicalGB;
				uint32 SimulatedRamGB = 0;
				if (FParse::Value(CommandLine, TEXT("SimulateLowSpecRAMGB="), SimulatedRamGB) && SimulatedRamGB > 0)
				{
					RamGB = SimulatedRamGB;
				}
				GEffectiveRAMGB.store(RamGB, std::memory_order_relaxed);

				if (!bSuppressed)
				{
					bool bLite =
						FParse::Param(CommandLine, TEXT("LiteEditor")) ||
						IsEnvTruthy(TEXT("UE_LITE_EDITOR")) ||
						IsLiteEditorExecutable();

					const bool bExplicitLowSpec =
						bLite ||
						FParse::Param(CommandLine, TEXT("LowSpecEditor")) ||
						IsEnvTruthy(TEXT("UE_LOW_SPEC_EDITOR"));

					const bool bAutoLowRAM = (RamGB > 0 && RamGB <= 16);

					const bool bLowQuality =
						FParse::Param(CommandLine, TEXT("LiteEditorLowQuality")) ||
						FParse::Param(CommandLine, TEXT("LowSpecEditorLowQuality"));

					GLiteMode.store(bLite, std::memory_order_relaxed);
					GExplicitLowSpec.store(bExplicitLowSpec, std::memory_order_relaxed);
					GAutoLowRAM.store(bAutoLowRAM, std::memory_order_relaxed);
					if (bLowQuality)
					{
						GLowQualityRequested.store(true, std::memory_order_relaxed);
					}

					if (FParse::Param(CommandLine, TEXT("SimulateIntegratedGPU")))
					{
						GIsIntegratedGPU.store(true, std::memory_order_relaxed);
						GAutoLowGPU.store(true, std::memory_order_relaxed);
					}
				}

				GInitialized.store(true, std::memory_order_release);
			}

			if (!IsEnabled())
			{
				return false;
			}

			// Avoid launching UnrealTraceServer and allocating the 32 MB editor tail buffer unless explicitly requested.
			FString TraceUnused;
			const bool bExplicitTrace =
				FParse::Value(CommandLine, TEXT("-trace="), TraceUnused, false) ||
				FParse::Value(CommandLine, TEXT("-tracehost="), TraceUnused) ||
				FParse::Value(CommandLine, TEXT("-tracefile="), TraceUnused) ||
				FParse::Param(CommandLine, TEXT("tracefile")) ||
				FParse::Param(CommandLine, TEXT("tracehost")) ||
				FParse::Param(CommandLine, TEXT("traceautostart=1")) ||
				FParse::Param(CommandLine, TEXT("EnableTrace")) ||
				FParse::Param(CommandLine, TEXT("LiteEditorEnableTrace"));

			if (!bExplicitTrace)
			{
				AppendSwitchIfMissing(CommandLine, Capacity, TEXT("notraceserver"));
				AppendSwitchIfMissing(CommandLine, Capacity, TEXT("traceautostart=0"));
				if (!FParse::Value(CommandLine, TEXT("-tracetailmb="), TraceUnused))
				{
					AppendSwitchIfMissing(CommandLine, Capacity, TEXT("tracetailmb=0"));
				}
				return true;
			}

			return false;
		}
	}

	bool IsEnabled()
	{
		if (Private::GSuppressed.load(std::memory_order_acquire))
		{
			return false;
		}
		return Private::GExplicitLowSpec.load(std::memory_order_relaxed) ||
			Private::GAutoLowRAM.load(std::memory_order_relaxed) ||
			Private::GAutoLowGPU.load(std::memory_order_relaxed);
	}

	bool IsLiteMode()
	{
		return !Private::GSuppressed.load(std::memory_order_acquire) &&
			Private::GLiteMode.load(std::memory_order_relaxed);
	}

	bool IsSuppressed()
	{
		return Private::GSuppressed.load(std::memory_order_acquire);
	}

	bool IsLowRAM()
	{
		if (Private::GSuppressed.load(std::memory_order_acquire))
		{
			return false;
		}
		const uint32 RamGB = GetEffectivePhysicalRAMGB();
		return Private::GExplicitLowSpec.load(std::memory_order_relaxed) || (RamGB > 0 && RamGB <= 16);
	}

	bool IsVeryLowRAM()
	{
		if (Private::GSuppressed.load(std::memory_order_acquire))
		{
			return false;
		}
		const uint32 RamGB = GetEffectivePhysicalRAMGB();
		return RamGB > 0 && RamGB <= 8;
	}

	bool IsIntegratedOrLowVRAM()
	{
		if (Private::GSuppressed.load(std::memory_order_acquire))
		{
			return false;
		}
		return Private::GAutoLowGPU.load(std::memory_order_relaxed) ||
			Private::GIsIntegratedGPU.load(std::memory_order_relaxed);
	}

	bool IsIntegratedGPU()
	{
		return Private::GIsIntegratedGPU.load(std::memory_order_relaxed);
	}

	uint32 GetEffectivePhysicalRAMGB()
	{
		uint32 RamGB = Private::GEffectiveRAMGB.load(std::memory_order_relaxed);
		if (RamGB == 0)
		{
			RamGB = FPlatformMemory::GetConstants().TotalPhysicalGB;
		}
		return RamGB;
	}

	uint64 GetReportedDedicatedVRAMMB()
	{
		return Private::GDedicatedVRAMMB.load(std::memory_order_relaxed);
	}

	bool ShouldCullTelemetryPlugins()
	{
		if (!IsEnabled() || !Private::GIsInteractiveEditor.load(std::memory_order_relaxed))
		{
			return false;
		}
		const TCHAR* CmdLine = FCommandLine::IsInitialized() ? FCommandLine::Get() : TEXT("");
		if (FParse::Param(CmdLine, TEXT("KeepTelemetryPlugins")) ||
			FParse::Param(CmdLine, TEXT("LiteEditorAllPlugins")) ||
			FParse::Param(CmdLine, TEXT("EnableAllPlugins")))
		{
			return false;
		}
		return true;
	}

	bool ShouldCullLitePlugins()
	{
		if (!IsLiteMode() || !Private::GIsInteractiveEditor.load(std::memory_order_relaxed))
		{
			return false;
		}
		const TCHAR* CmdLine = FCommandLine::IsInitialized() ? FCommandLine::Get() : TEXT("");
		if (FParse::Param(CmdLine, TEXT("LiteEditorAllPlugins")) ||
			FParse::Param(CmdLine, TEXT("EnableAllPlugins")))
		{
			return false;
		}
		return true;
	}

	bool ShouldTrimTargetPlatforms()
	{
		if (!IsEnabled() || !Private::GIsInteractiveEditor.load(std::memory_order_relaxed))
		{
			return false;
		}
		const TCHAR* CmdLine = FCommandLine::IsInitialized() ? FCommandLine::Get() : TEXT("");
		if (FParse::Param(CmdLine, TEXT("AllTargetPlatforms")) ||
			FParse::Param(CmdLine, TEXT("LiteEditorAllTargetPlatforms")) ||
			FString(CmdLine).Contains(TEXT("-platformrhi=")))
		{
			return false;
		}
		return true;
	}

	bool IsLowQualityRequested()
	{
		if (Private::GSuppressed.load(std::memory_order_acquire))
		{
			return false;
		}
		return Private::GLowQualityRequested.load(std::memory_order_acquire) ||
			(Private::CVarLowSpecLowQuality.GetValueOnAnyThread() != 0);
	}

	void NotifyRHIInitialized(bool bInIsIntegratedGPU, uint64 InDedicatedVideoMemoryBytes)
	{
		const uint64 DedicatedMB = InDedicatedVideoMemoryBytes / (1024ull * 1024ull);
		Private::GDedicatedVRAMMB.store(DedicatedMB, std::memory_order_relaxed);

		const bool bSimulatedIGPU = FCommandLine::IsInitialized() && FParse::Param(FCommandLine::Get(), TEXT("SimulateIntegratedGPU"));
		const bool bIsIGPU = bInIsIntegratedGPU || bSimulatedIGPU;
		if (bIsIGPU)
		{
			Private::GIsIntegratedGPU.store(true, std::memory_order_relaxed);
		}

		if (Private::GSuppressed.load(std::memory_order_acquire) ||
			!Private::GIsInteractiveEditor.load(std::memory_order_relaxed))
		{
			return;
		}

		const uint32 RamGB = GetEffectivePhysicalRAMGB();
		bool bTriggerLowGPU = bSimulatedIGPU;

#if PLATFORM_MAC
		// All Apple Silicon Macs use unified memory; only auto-classify as low-spec GPU on <= 16 GB models
		// so 32-128 GB Mac Studio/MacBook Pro workstations keep full desktop editor defaults unless opted in.
		if (bIsIGPU && RamGB > 0 && RamGB <= 16)
		{
			bTriggerLowGPU = true;
		}
#else
		// On Windows/Linux, integrated GPUs (Intel Arc/Iris/UHD, AMD Radeon 780M/680M/Vega) share system RAM
		// and mobile TDP envelopes — auto-optimize on <= 32 GB UMA laptops as well as <= 6 GB discrete GPUs.
		if (bIsIGPU && (RamGB == 0 || RamGB <= 32))
		{
			bTriggerLowGPU = true;
		}
		else if (!bIsIGPU && DedicatedMB > 0 && DedicatedMB <= 6144)
		{
			bTriggerLowGPU = true;
		}
#endif

		if (bTriggerLowGPU)
		{
			Private::GAutoLowGPU.store(true, std::memory_order_release);
		}
	}

	void ApplyRuntimeCVars()
	{
		Private::GRuntimeCVarsAppliedOnce.store(true, std::memory_order_release);

		// Sync CLI -LiteEditorLowQuality / -LowSpecEditorLowQuality into live Editor.LowSpec.LowQuality CVar.
		if (Private::GLowQualityRequested.load(std::memory_order_acquire) &&
			Private::CVarLowSpecLowQuality.GetValueOnAnyThread() == 0)
		{
			if (IConsoleVariable* LowQualVar = Private::CVarLowSpecLowQuality.AsVariable())
			{
				const EConsoleVariableFlags SetBy = static_cast<EConsoleVariableFlags>(LowQualVar->GetFlags() & ECVF_SetByMask);
				if (SetBy == ECVF_SetByConstructor)
				{
					Private::GInLowQualityCallback = true;
					LowQualVar->Set(1, ECVF_SetByGameSetting);
					Private::GInLowQualityCallback = false;
				}
			}
		}

		const bool bEnabled = IsEnabled();
		const bool bLowQuality = IsLowQualityRequested();
		if (!bEnabled && !bLowQuality)
		{
			return;
		}

		int32 AppliedCount = 0;
		const uint32 RamGB = GetEffectivePhysicalRAMGB();
		const uint64 DedicatedVRAMMB = GetReportedDedicatedVRAMMB();
		const bool bVeryLowRAM = IsVeryLowRAM();
		const bool bLowRAM = IsLowRAM();
		const bool bApplyVRAMBudgets = IsIntegratedOrLowVRAM() || IsLiteMode();

		// 1. General editor idle-power & Slate sleep budgets (any LowSpecEditor tier, zero visual change).
		if (bEnabled)
		{
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("Slate.AllowSlateToSleep"), 1) ? 1 : 0;
			AppliedCount += Private::SetFloatIfNotUserOverridden(TEXT("Slate.SleepBufferPostInput"), 1.0f) ? 1 : 0;
		}

		// 2. System-RAM budgets (<= 16 GB RAM or explicit -LiteEditor / -LowSpecEditor; safe on large dGPUs too).
		if (bLowRAM)
		{
			const bool bNoSCWCap = FCommandLine::IsInitialized() && FParse::Param(FCommandLine::Get(), TEXT("NoLowSpecSCWCap"));
			if (!bNoSCWCap)
			{
				// Use UE's native adaptive SCW memory guardrail (~25% of physical RAM: 2048 MB on 8 GB, 4096 MB on 16 GB).
				const int32 TargetSCWMemLimitMB = bVeryLowRAM ? 2048 :
					((RamGB > 0 && RamGB <= 16) ? 4096 : FMath::Clamp<int32>(int32(RamGB) * 256, 4096, 8192));
				AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.ShaderCompiler.MemoryLimit"), TargetSCWMemLimitMB) ? 1 : 0;
			}
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.ShaderCompiler.MaxJobCacheMemoryPercent"), 2) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Streaming.MaxTempMemoryAllowed"), bVeryLowRAM ? 16 : 25) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("Slate.MaxFontAtlasPagesBeforeFlush"), bVeryLowRAM ? 2 : 3) ? 1 : 0;
		}

		// 3. VRAM / GPU memory-pool budgets (integrated GPU, <= 6 GB dGPU, or explicit -LiteEditor ONLY;
		//    16 GB desktops with 8-24 GB discrete GPUs keep stock VRAM pools).
		int32 TargetTexPoolMB = 0;
		int32 ExplicitPoolMB = 0;
		if (FCommandLine::IsInitialized())
		{
			if (!FParse::Value(FCommandLine::Get(), TEXT("LiteEditorTexturePoolMB="), ExplicitPoolMB))
			{
				FParse::Value(FCommandLine::Get(), TEXT("LowSpecTexturePoolMB="), ExplicitPoolMB);
			}
		}

		if (bApplyVRAMBudgets)
		{
			// Single-slab VSM trades VRAM for static-geometry re-rendering on dynamic pages; keep StaticSeparate=1 on 16 GB
			// and only disable it on <= 8 GB systems (or opt-in LowQuality) where RAM is critical.
			if (bVeryLowRAM)
			{
				AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.Shadow.Virtual.Cache.StaticSeparate"), 0) ? 1 : 0;
			}
			// Dynamic on-demand VSM physical page pool & Lumen Surface Cache (grow dynamically on demand, 100% parity).
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Shadow.Virtual.InitialPhysicalPages"), 256) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.LumenScene.SurfaceCache.InitialAtlasSize"), 1024) ? 1 : 0;
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.AOGlobalDistanceFieldCacheMostlyStaticSeparately"), 0) ? 1 : 0;

			// Dynamic on-demand Nanite streaming pool + compact 1M-visible-cluster scratch buffers.
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.Streaming.InitialStreamingPoolSize"), 32) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.Streaming.NumInitialRootPages"), 256) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.Streaming.MaxPendingPages"), 64) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.MaxNodes"), 524288) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.MaxCandidateClusters"), 2097152) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.MaxVisibleClusters"), 1048576) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.MaxCandidatePatches"), 262144) ? 1 : 0;
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Nanite.MaxVisiblePatches"), 262144) ? 1 : 0;

			// Exact scene render target sizing (avoids keeping peak-resolution RTs allocated permanently after resizing).
			AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.RenderTargetPoolMin"), 128) ? 1 : 0;
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.SceneRenderTargetResizeMethodForceOverride"), 1) ? 1 : 0;
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.SceneRenderTargetResizeMethod"), 0) ? 1 : 0;

			// Virtual Texturing: smaller initial physical pools with PoolAutoGrow=1 to preserve quality on demand.
			const float TargetVTScale = bVeryLowRAM ? 0.5f : 0.7f;
			AppliedCount += Private::ClampFloatMaxIfNotUserOverridden(TEXT("r.VT.PoolSizeScale"), TargetVTScale) ? 1 : 0;
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.VT.PoolAutoGrow"), 1) ? 1 : 0;

			// Auto-disable hardware ray tracing BLAS/TLAS allocation on <= 8 GB UMA machines (Lumen falls back to SWRT).
			if (bVeryLowRAM && IsIntegratedGPU())
			{
				AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.RayTracing.Enable"), 0) ? 1 : 0;
			}

			// Safe streaming texture pool cap (never inflates a smaller project setting; preserves Scalability menu).
			if (ExplicitPoolMB <= 0)
			{
				if (bVeryLowRAM)
				{
					TargetTexPoolMB = 512;
				}
				else if (IsLiteMode() || (DedicatedVRAMMB > 0 && DedicatedVRAMMB <= 4096))
				{
					TargetTexPoolMB = 768;
				}
				else
				{
					TargetTexPoolMB = 1000;
				}
				AppliedCount += Private::ClampIntMaxIfNotUserOverridden(TEXT("r.Streaming.PoolSize"), TargetTexPoolMB) ? 1 : 0;
			}
		}

		// Explicit CLI texture pool cap works across all LowSpec modes.
		if (ExplicitPoolMB > 0)
		{
			TargetTexPoolMB = FMath::Clamp(ExplicitPoolMB, 128, 8192);
			AppliedCount += Private::SetIntIfNotUserOverridden(TEXT("r.Streaming.PoolSize"), TargetTexPoolMB) ? 1 : 0;
		}

		// 4. Opt-in quality reduction for ultra-low-spec iGPUs (-LiteEditorLowQuality / -LowSpecEditorLowQuality / Editor.LowSpec.LowQuality=1).
		if (bLowQuality)
		{
			AppliedCount += Private::ApplyLowQualityCVars(true);
		}

		if (AppliedCount > 0)
		{
			UE_LOG(LogInit, Display,
				TEXT("LowSpecEditor: applied %d runtime CVar budgets (Lite=%s, RAM=%u GB, LowRAM=%s, VRAMBudgets=%s, iGPU=%s, DedicatedVRAM=%llu MB, TexPoolCap=%d MB, LowQuality=%s)."),
				AppliedCount,
				IsLiteMode() ? TEXT("true") : TEXT("false"),
				RamGB,
				bLowRAM ? TEXT("true") : TEXT("false"),
				bApplyVRAMBudgets ? TEXT("true") : TEXT("false"),
				IsIntegratedGPU() ? TEXT("true") : TEXT("false"),
				DedicatedVRAMMB,
				TargetTexPoolMB,
				bLowQuality ? TEXT("true") : TEXT("false"));
		}
	}
}
