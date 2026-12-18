// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "MobileParityBenchHUD.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "DeviceProfiles/DeviceProfile.h"
#include "DeviceProfiles/DeviceProfileManager.h"
#include "DynamicResolutionState.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "RHI.h"
#include "RHIGlobals.h"
#include "RHIStrings.h"
#include "RenderTargetPool.h"
#include "RenderUtils.h"
#include "RenderingThread.h"
#include "SceneManagement.h"

#include <cstdio>

#if PLATFORM_ANDROID
#include <android/log.h>
#endif

#if PLATFORM_APPLE
#include <os/log.h>
#endif

static const TCHAR* GetBuildConfigTag()
{
#if UE_BUILD_SHIPPING
	return TEXT("Shipping");
#elif UE_BUILD_TEST
	return TEXT("Test");
#else
	return TEXT("Development");
#endif
}

void AMobileParityBenchHUD::BeginPlay()
{
	Super::BeginPlay();

	const TCHAR* CmdLine = FCommandLine::Get();
	if (FParse::Param(CmdLine, TEXT("HideHUD")))
	{
		bShowDebugOverlay = false;
	}

	bMegaLightsBench = FParse::Param(CmdLine, TEXT("MegaLightsBench"));
#if UE_BUILD_TEST
	bAutoCycleTiers = !FParse::Param(CmdLine, TEXT("NoAutoCycleTiers"));
#else
	bAutoCycleTiers = bMegaLightsBench || FParse::Param(CmdLine, TEXT("AutoCycleTiers"));
#endif

	if (bAutoCycleTiers)
	{
		InitTierLadder();
		if (TierLadder.Num() > 0)
		{
			// Apply Tier 0 immediately in BeginPlay before Frame 0 renders so lightweight
			// baseline/Lumen tiers always complete before Nanite/VSM/Epic stress tiers.
			ApplyTier(0);
		}
	}
}

void AMobileParityBenchHUD::SetCVarInt(const TCHAR* CVarName, int32 Value)
{
	if (IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(CVarName))
	{
		CVar->Set(Value, ECVF_SetByConsole);
	}
}

void AMobileParityBenchHUD::InitTierLadder()
{
	TierLadder.Reset();
	TierResults.Reset();

	const EShaderPlatform SP = GMaxRHIShaderPlatform;
	const bool bSupportsLumen = DoesPlatformSupportLumenGI(SP);
	// Respect device-profile r.Nanite=0 safety overrides (e.g. Mali-G78 / Xclipse driver workarounds) captured before ApplyTier(0).
	const bool bProfileAllowsNanite = (ReadCVarInt(TEXT("r.Nanite"), 1) != 0);
	const bool bSupportsNanite = FDataDrivenShaderPlatformInfo::GetSupportsNanite(SP) && NaniteAtomicsSupported(SP) && bProfileAllowsNanite;
	const bool bSupportsMegaLights = ShouldCompileMegaLightsShaders(SP);
	const bool bSupportsInlineRT = GRHISupportsInlineRayTracing && GRHISupportsRayTracing;

	if (bMegaLightsBench)
	{
		// Round 3: 7-Tier 28-Light MegaLights Mobile A/B Ladder
		auto MakeMLTier = [bSupportsInlineRT](const TCHAR* InName, int32 InMLAllowed, int32 InMLSamples, int32 InVSM, int32 InLumen, int32 InNanite, int32 InSP)
		{
			FMobileTierSpec T;
			T.Name = InName;
			T.MegaLightsAllowed = InMLAllowed;
			T.MegaLightsSamples = InMLSamples;
			T.MegaLightsAllowNoHWRT = (!bSupportsInlineRT && InMLAllowed != 0) ? 1 : 0;
			T.VSM = InVSM;
			T.Nanite = InNanite;
			T.ScreenPct = InSP;
			T.TSRHistorySP = 100;
			if (InLumen != 0)
			{
				T.GIQuality = 1;
				T.DGIMethod = 1;
				T.LumenDiffAllow = 1;
				T.FinalGatherMethod = 0;
				T.SurfaceAtlasSize = 1024;
				T.GlobalSDFRes = 128;
				T.IFGGridRes = 48;
				T.IFGProbeRes = 8;
				T.IFGOccProbeRes = 8;
				T.IFGAtlasProbes = 64;
				T.IFGBudget = 50;
			}
			return T;
		};

		TierLadder.Add(MakeMLTier(TEXT("ML0_Trad_28L_CSM_SP75"), 0, 2, 0, 0, 0, 75));
		TierLadder.Add(MakeMLTier(TEXT("ML1_Trad_28L_VSM_SP75"), 0, 2, 1, 0, 0, 75));
		if (bSupportsMegaLights)
		{
			TierLadder.Add(MakeMLTier(TEXT("ML2_MegaLights_1spp_SP75"), 1, 1, 0, 0, 0, 75));
			TierLadder.Add(MakeMLTier(TEXT("ML3_MegaLights_2spp_SP75"), 1, 2, 0, 0, 0, 75));
			TierLadder.Add(MakeMLTier(TEXT("ML4_MegaLights_2spp_SP100"), 1, 2, 0, 0, 0, 100));
			if (bSupportsLumen)
			{
				TierLadder.Add(MakeMLTier(TEXT("ML5_MegaLights_LumenLow_SP75"), 1, 2, 0, 1, 0, 75));
				if (bSupportsNanite)
				{
					TierLadder.Add(MakeMLTier(TEXT("ML6_MegaLights_Lumen_Nanite_SP75"), 1, 2, 0, 1, 1, 75));
				}
				{
					FMobileTierSpec T = MakeMLTier(
						bSupportsNanite ? TEXT("ML7_MegaLights_DRS30_AllOn") : TEXT("ML7_MegaLights_DRS30_LumenAllOn"),
						1, 2, 1, 1, bSupportsNanite ? 1 : 0, 75);
					T.DynamicResMode = 2;
					T.DynamicResBudgetMs = 33.3f;
					T.DynamicResMinSP = 55.0f;
					T.DynamicResMaxSP = 90.0f;
					TierLadder.Add(T);
				}
			}
		}
		return;
	}

	auto AddTier = [this, bSupportsLumen, bSupportsNanite](const FMobileTierSpec& Spec)
	{
		if (Spec.bRequiresLumen && !bSupportsLumen)
		{
			return;
		}
		if (Spec.bRequiresNanite && !bSupportsNanite)
		{
			return;
		}
		TierLadder.Add(Spec);
	};

	// T0: Clean Mobile Deferred (or ES3.1 Forward on non-SM5 devices) baseline
	{
		FMobileTierSpec T;
		T.Name = bSupportsLumen ? TEXT("T0_Mob_Base_SP100") : TEXT("T0_ES31_Fwd_SP100");
		T.ScreenPct = 100;
		T.TSRHistorySP = 100;
		AddTier(T);
	}

	if (!bSupportsLumen)
	{
		FMobileTierSpec T;
		T.Name = TEXT("T0_ES31_Fwd_SP75");
		T.ScreenPct = 75;
		T.TSRHistorySP = 100;
		AddTier(T);
		return;
	}

	auto MakeLumenLow = [](const TCHAR* InName, int32 InSP, int32 InNanite)
	{
		FMobileTierSpec T;
		T.Name = InName;
		T.bRequiresLumen = true;
		T.bRequiresNanite = (InNanite != 0);
		T.Nanite = InNanite;
		T.GIQuality = 1;
		T.ReflQuality = 0;
		T.DGIMethod = 1;
		T.ReflMethod = 0;
		T.LumenDiffAllow = 1;
		T.LumenReflAllow = 0;
		T.FinalGatherMethod = 0;
		T.SurfaceAtlasSize = 1024;
		T.GlobalSDFRes = 128;
		T.IFGGridRes = 48;
		T.IFGProbeRes = 8;
		T.IFGOccProbeRes = 8;
		T.IFGAtlasProbes = 64;
		T.IFGBudget = 50;
		T.ShortRangeAO = 0;
		T.VSM = 0;
		T.TSRHistorySP = 100;
		T.ScreenPct = InSP;
		T.SSRQuality = 0;
		return T;
	};

	auto MakeLumenMed = [](const TCHAR* InName, int32 InSP, int32 InRefl, int32 InNanite, int32 InVSM)
	{
		FMobileTierSpec T;
		T.Name = InName;
		T.bRequiresLumen = true;
		T.bRequiresNanite = (InNanite != 0);
		T.Nanite = InNanite;
		T.GIQuality = 1;
		T.ReflQuality = 1;
		T.DGIMethod = 1;
		T.ReflMethod = InRefl;
		T.LumenDiffAllow = 1;
		T.LumenReflAllow = InRefl;
		T.FinalGatherMethod = 0;
		T.SurfaceAtlasSize = 2048;
		T.GlobalSDFRes = 252;
		T.IFGGridRes = 64;
		T.IFGProbeRes = 16;
		T.IFGOccProbeRes = 16;
		T.IFGAtlasProbes = 128;
		T.IFGBudget = 100;
		T.ShortRangeAO = 0;
		T.VSM = InVSM;
		T.TSRHistorySP = 100;
		T.ScreenPct = InSP;
		T.SSRQuality = 0;
		return T;
	};

	auto MakeLumenHigh = [](const TCHAR* InName, int32 InSP)
	{
		FMobileTierSpec T;
		T.Name = InName;
		T.bRequiresLumen = true;
		T.Nanite = 0;
		T.GIQuality = 2;
		T.ReflQuality = 2;
		T.DGIMethod = 1;
		T.ReflMethod = 1;
		T.LumenDiffAllow = 1;
		T.LumenReflAllow = 1;
		T.FinalGatherMethod = 1;
		T.SurfaceAtlasSize = 3584;
		T.GlobalSDFRes = 252;
		T.SPGDownsample = 32;
		T.ShortRangeAO = 1;
		T.VSM = 0;
		T.TSRHistorySP = 100;
		T.ScreenPct = InSP;
		T.SSRQuality = 0;
		return T;
	};

	// T1: Custom Mobile Lumen Low (SP 75 / 85 / 100)
	AddTier(MakeLumenLow(TEXT("T1_LumenLow_SP75"), 75, 0));
	AddTier(MakeLumenLow(TEXT("T1_LumenLow_SP85"), 85, 0));
	AddTier(MakeLumenLow(TEXT("T1_LumenLow_SP100"), 100, 0));

	// T2: UE Stock Lumen Medium GI@1 (no Refl, then +Refl)
	AddTier(MakeLumenMed(TEXT("T2_LumenMed_SP75"), 75, 0, 0, 0));
	AddTier(MakeLumenMed(TEXT("T2_LumenMed_SP100"), 100, 0, 0, 0));
	AddTier(MakeLumenMed(TEXT("T2R_LumenMedRefl_SP75"), 75, 1, 0, 0));
	AddTier(MakeLumenMed(TEXT("T2R_LumenMedRefl_SP100"), 100, 1, 0, 0));

	// T3: Lumen High (ScreenProbeGather 32x + Refl, CSM)
	AddTier(MakeLumenHigh(TEXT("T3_LumenHigh_SP75"), 75));
	AddTier(MakeLumenHigh(TEXT("T3_LumenHigh_SP100"), 100));

	// T4: Nanite Only (no Lumen, VSM)
	{
		FMobileTierSpec T;
		T.Name = TEXT("T4_NaniteOnly_SP100");
		T.bRequiresNanite = true;
		T.Nanite = 1;
		T.VSM = 1;
		T.TSRHistorySP = 100;
		T.ScreenPct = 100;
		AddTier(T);
	}

	// T5 & T6: Combined Nanite + Lumen Low / Med @ SP 75%
	AddTier(MakeLumenLow(TEXT("T5_Nanite_LumenLow_SP75"), 75, 1));
	AddTier(MakeLumenMed(TEXT("T6_Nanite_LumenMed_SP75"), 75, 1, 1, 1));

	// T8: Round 5 30 FPS Locked Everything-ON with GPU-timed Dynamic Resolution Scaling
	// Placed before T7_FullEpic_SP100 so tight-RAM 4 GB phones always measure T8 before the final Desktop-Epic stress tier.
	{
		FMobileTierSpec T;
		T.Name = bSupportsNanite ? TEXT("T8_DRS30_AllOn") : TEXT("T8_DRS30_LumenAllOn");
		T.bRequiresLumen = true;
		T.Nanite = bSupportsNanite ? 1 : 0;
		T.GIQuality = 1;
		T.ReflQuality = 1;
		T.DGIMethod = 1;
		T.ReflMethod = 1;
		T.LumenDiffAllow = 1;
		T.LumenReflAllow = 1;
		T.FinalGatherMethod = 0;
		T.SurfaceAtlasSize = 2048;
		T.GlobalSDFRes = 252;
		T.IFGGridRes = 64;
		T.IFGProbeRes = 16;
		T.IFGOccProbeRes = 16;
		T.IFGAtlasProbes = 128;
		T.IFGBudget = 100;
		T.ShortRangeAO = 0;
		T.VSM = 1;
		T.TSRHistorySP = 100;
		T.ScreenPct = 75;
		T.SSRQuality = 0;
		T.DynamicResMode = 2;
		T.DynamicResBudgetMs = 33.3f;
		T.DynamicResMinSP = 55.0f;
		T.DynamicResMaxSP = 90.0f;
		AddTier(T);
	}

	// T7: Full Epic Round-1 Reference (Nanite if supported + Lumen GI@3 + Refl + VSM + TSR 200%)
	{
		FMobileTierSpec T;
		T.Name = bSupportsNanite ? TEXT("T7_FullEpic_SP100") : TEXT("T7_LumenEpic_SP100");
		T.bRequiresLumen = true;
		T.Nanite = bSupportsNanite ? 1 : 0;
		T.GIQuality = 3;
		T.ReflQuality = 3;
		T.DGIMethod = 1;
		T.ReflMethod = 1;
		T.LumenDiffAllow = 1;
		T.LumenReflAllow = 1;
		T.FinalGatherMethod = 1;
		T.SurfaceAtlasSize = 3584;
		T.GlobalSDFRes = 252;
		T.SPGDownsample = 16;
		T.ShortRangeAO = 1;
		T.VSM = 1;
		T.TSRHistorySP = 200;
		T.ScreenPct = 100;
		T.SSRQuality = 2;
		AddTier(T);
	}
}

void AMobileParityBenchHUD::ApplyTier(int32 TierIndex)
{
	if (!TierLadder.IsValidIndex(TierIndex))
	{
		return;
	}

	CurrentTierIndex = TierIndex;
	const FMobileTierSpec& T = TierLadder[TierIndex];

	SetCVarInt(TEXT("r.Nanite"), T.Nanite);
	SetCVarInt(TEXT("sg.GlobalIlluminationQuality"), T.GIQuality);
	SetCVarInt(TEXT("sg.ReflectionQuality"), T.ReflQuality);
	SetCVarInt(TEXT("r.DynamicGlobalIlluminationMethod"), T.DGIMethod);
	SetCVarInt(TEXT("r.ReflectionMethod"), T.ReflMethod);
	SetCVarInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), T.LumenDiffAllow);
	SetCVarInt(TEXT("r.Lumen.Reflections.Allow"), T.LumenReflAllow);
	SetCVarInt(TEXT("r.Lumen.FinalGatherMethod"), T.FinalGatherMethod);
	SetCVarInt(TEXT("r.Lumen.TraceMeshSDFs.Allow"), 0);
	SetCVarInt(TEXT("r.LumenScene.SurfaceCache.AtlasSize"), T.SurfaceAtlasSize);
	SetCVarInt(TEXT("r.LumenScene.GlobalSDF.Resolution"), T.GlobalSDFRes);
	SetCVarInt(TEXT("r.Lumen.IrradianceFieldGather.GridResolution"), T.IFGGridRes);
	SetCVarInt(TEXT("r.Lumen.IrradianceFieldGather.ProbeResolution"), T.IFGProbeRes);
	SetCVarInt(TEXT("r.Lumen.IrradianceFieldGather.OcclusionProbeResolution"), T.IFGOccProbeRes);
	SetCVarInt(TEXT("r.Lumen.IrradianceFieldGather.ProbeAtlasResolutionInProbes"), T.IFGAtlasProbes);
	SetCVarInt(TEXT("r.Lumen.IrradianceFieldGather.NumProbesToTraceBudget"), T.IFGBudget);
	SetCVarInt(TEXT("r.Lumen.ScreenProbeGather.DownsampleFactor"), T.SPGDownsample);
	SetCVarInt(TEXT("r.Lumen.ScreenProbeGather.ShortRangeAO"), T.ShortRangeAO);
	SetCVarInt(TEXT("r.Shadow.Virtual.Enable"), T.VSM);
	if (IConsoleVariable* TSRHistCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.TSR.History.ScreenPercentage")))
	{
		TSRHistCVar->Set(static_cast<float>(T.TSRHistorySP), ECVF_SetByConsole);
	}
	if (IConsoleVariable* ScreenPctCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage")))
	{
		ScreenPctCVar->Set(static_cast<float>(T.ScreenPct), ECVF_SetByConsole);
	}
	SetCVarInt(TEXT("r.SSR.Quality"), T.SSRQuality);
	SetCVarInt(TEXT("r.DistanceFieldAO"), T.DFAO);
	SetCVarInt(TEXT("r.DistanceFieldShadowing"), T.DFShadow);
	SetCVarInt(TEXT("r.DynamicRes.OperationMode"), T.DynamicResMode);
	if (T.DynamicResMode != 0)
	{
		if (IConsoleVariable* BudgetCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.FrameTimeBudget")))
		{
			BudgetCVar->Set(T.DynamicResBudgetMs, ECVF_SetByConsole);
		}
		if (IConsoleVariable* MinSPCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.MinScreenPercentage")))
		{
			MinSPCVar->Set(T.DynamicResMinSP, ECVF_SetByConsole);
		}
		if (IConsoleVariable* MaxSPCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.MaxScreenPercentage")))
		{
			MaxSPCVar->Set(T.DynamicResMaxSP, ECVF_SetByConsole);
		}
	}
	if (bMegaLightsBench)
	{
		SetCVarInt(TEXT("r.MegaLights.Allowed"), T.MegaLightsAllowed);
		SetCVarInt(TEXT("r.MegaLights.NumSamplesPerPixel"), T.MegaLightsSamples);
		SetCVarInt(TEXT("r.MegaLights.AllowWithoutHardwareRayTracing"), T.MegaLightsAllowNoHWRT);
		SetCVarInt(TEXT("r.MegaLights.DownsampleMode"), 2);
		SetCVarInt(TEXT("r.MegaLights.ScreenTraces.Quality"), 0);
		SetCVarInt(TEXT("r.MegaLights.ScreenTraces.MaxIterations"), 24);
		SetCVarInt(TEXT("r.MegaLights.HardwareRayTracing.MaxIterations"), 512);
		SetCVarInt(TEXT("r.MegaLights.TraceCompaction.ThreadGroupSize"), 16);
		SetCVarInt(TEXT("r.MegaLights.Spatial.NumSamples"), 2);
		SetCVarInt(TEXT("r.MegaLights.Spatial.UseHistorySpatialVariance"), 0);
		SetCVarInt(TEXT("r.MegaLights.Volume"), 0);
		SetCVarInt(TEXT("r.MegaLights.TranslucencyVolume"), 0);
		SetCVarInt(TEXT("r.MegaLights.Transmission"), 0);
		SetCVarInt(TEXT("r.MegaLights.LightingChannels"), 0);
	}

	const double Now = FPlatformTime::Seconds();
	TierStartTime = Now;
	TierMeasureStartTime = Now;
	TierWarmupFrames = 0;
	TierMeasureFrames = 0;
	bInTierMeasure = false;
	TierSumMs = 0.0;
	TierSumGpuMs = 0.0;
	TierGpuSamples = 0;
	TierSumDrsSP = 0.0;
	TierMinDrsSP = 999.0f;
	TierMaxDrsSP = 0.0f;
	TierDrsSamples = 0;
	TierFrameMsSamples.Reset();
	TierMinMs = 999.0f;
	TierMaxMs = 0.0f;
	TierPeakMB = 0.0;

	EmitParityLog(TEXT("UE_MOBILE_TIER_START"), FString::Printf(
		TEXT("UE_MOBILE_TIER_START: Index=%d/%d Tier=%s Nanite=%d GI=%d Refl=%d VSM=%d MegaLights=%d MLSPP=%d SP=%d DRS=%d Build=%s"),
		TierIndex + 1, TierLadder.Num(), *T.Name, T.Nanite, T.LumenDiffAllow, T.LumenReflAllow, T.VSM, T.MegaLightsAllowed, T.MegaLightsSamples, T.ScreenPct, T.DynamicResMode, GetBuildConfigTag()));
}

void AMobileParityBenchHUD::UpdateAutoCycle(double Now, float FrameMs, float GpuMs, double UsedMB, double PeakUsedMB, int32 ResX, int32 ResY, bool bNaniteActive, bool bLumenGI)
{
	if (!bAutoCycleTiers || bTierCycleFinished || !TierLadder.IsValidIndex(CurrentTierIndex))
	{
		return;
	}

	constexpr double kWarmupSec = 3.0;
	constexpr int32 kMinWarmupFrames = 12;
	constexpr double kMeasureSec = 6.0;
	constexpr int32 kMinMeasureFrames = 20;

	if (!bInTierMeasure)
	{
		++TierWarmupFrames;
		if ((Now - TierStartTime) >= kWarmupSec && TierWarmupFrames >= kMinWarmupFrames)
		{
			bInTierMeasure = true;
			TierMeasureStartTime = Now;
			TierMeasureFrames = 0;
			TierSumMs = 0.0;
			TierSumGpuMs = 0.0;
			TierGpuSamples = 0;
			TierSumDrsSP = 0.0;
			TierMinDrsSP = 999.0f;
			TierMaxDrsSP = 0.0f;
			TierDrsSamples = 0;
			TierFrameMsSamples.Reset();
			TierMinMs = 999.0f;
			TierMaxMs = 0.0f;
			TierPeakMB = UsedMB;
		}
		return;
	}

	++TierMeasureFrames;
	TierSumMs += static_cast<double>(FrameMs);
	TierFrameMsSamples.Add(FrameMs);
	if (GpuMs > 0.01f)
	{
		TierSumGpuMs += static_cast<double>(GpuMs);
		++TierGpuSamples;
	}
	if (GEngine)
	{
		FDynamicResolutionStateInfos DrsInfos;
		GEngine->GetDynamicResolutionCurrentStateInfos(DrsInfos);
		if (DrsInfos.Status == EDynamicResolutionStatus::Enabled || DrsInfos.Status == EDynamicResolutionStatus::DebugForceEnabled)
		{
			const float DrsSP = DrsInfos.ResolutionFractionApproximations[GDynamicPrimaryResolutionFraction] * 100.0f;
			if (DrsSP > 1.0f)
			{
				TierSumDrsSP += static_cast<double>(DrsSP);
				TierMinDrsSP = FMath::Min(TierMinDrsSP, DrsSP);
				TierMaxDrsSP = FMath::Max(TierMaxDrsSP, DrsSP);
				++TierDrsSamples;
			}
		}
	}
	TierMinMs = FMath::Min(TierMinMs, FrameMs);
	TierMaxMs = FMath::Max(TierMaxMs, FrameMs);
	TierPeakMB = FMath::Max(TierPeakMB, UsedMB);

	const double ElapsedMeasure = Now - TierMeasureStartTime;
	if (ElapsedMeasure < kMeasureSec || TierMeasureFrames < kMinMeasureFrames)
	{
		return;
	}

	const FMobileTierSpec& T = TierLadder[CurrentTierIndex];
	const float AvgMs = static_cast<float>((ElapsedMeasure * 1000.0) / FMath::Max(1, TierMeasureFrames));
	const float AvgFPS = 1000.0f / FMath::Max(0.01f, AvgMs);
	const float AvgGpuMs = (TierGpuSamples > 0) ? static_cast<float>(TierSumGpuMs / TierGpuSamples) : 0.0f;
	float P95Ms = TierMaxMs;
	float P99Ms = TierMaxMs;
	if (TierFrameMsSamples.Num() > 0)
	{
		TierFrameMsSamples.Sort();
		const int32 LastIdx = TierFrameMsSamples.Num() - 1;
		P95Ms = TierFrameMsSamples[FMath::Clamp(FMath::FloorToInt(LastIdx * 0.95f), 0, LastIdx)];
		P99Ms = TierFrameMsSamples[FMath::Clamp(FMath::FloorToInt(LastIdx * 0.99f), 0, LastIdx)];
	}
	const bool bDrsSampled = (TierDrsSamples > 0);
	const float AvgDrsSP = bDrsSampled ? static_cast<float>(TierSumDrsSP / TierDrsSamples) : static_cast<float>(T.ScreenPct);
	const float MinDrsSP = bDrsSampled ? TierMinDrsSP : static_cast<float>(T.ScreenPct);
	const float MaxDrsSP = bDrsSampled ? TierMaxDrsSP : static_cast<float>(T.ScreenPct);

	UDeviceProfile* ActiveProfile = UDeviceProfileManager::Get().GetActiveProfile();
	const FString ProfileName = ActiveProfile ? ActiveProfile->GetName() : TEXT("Unknown");
	const FString SPName = LexToString(GMaxRHIShaderPlatform, /*bError=*/false);

	FMobileTierResult Res;
	Res.TierName = T.Name;
	Res.AvgFPS = AvgFPS;
	Res.AvgMs = AvgMs;
	Res.MinMs = TierMinMs;
	Res.MaxMs = TierMaxMs;
	Res.P95Ms = P95Ms;
	Res.P99Ms = P99Ms;
	Res.AvgGpuMs = AvgGpuMs;
	Res.AvgDrsSP = AvgDrsSP;
	Res.MinDrsSP = MinDrsSP;
	Res.MaxDrsSP = MaxDrsSP;
	Res.UsedMB = UsedMB;
	Res.PeakUsedMB = PeakUsedMB;
	Res.ResX = ResX;
	Res.ResY = ResY;
	Res.ScreenPct = bDrsSampled ? FMath::RoundToInt(AvgDrsSP) : T.ScreenPct;
	Res.DrsActive = bDrsSampled ? 1 : 0;
	Res.NaniteActive = bNaniteActive ? 1 : 0;
	Res.LumenGI = bLumenGI ? 1 : 0;
	Res.LumenRefl = (bLumenGI && T.LumenReflAllow != 0) ? 1 : 0;
	Res.VSM = T.VSM;
	Res.MegaLights = T.MegaLightsAllowed;
	const double NonStreamTexMB = static_cast<double>(GRHIGlobals.NonStreamingTextureMemorySizeInKB) / 1024.0;
	Res.SummaryLine = FString::Printf(
		TEXT("UE_MOBILE_TIER_RESULT: Tier=%s FPS=%.1f AvgMs=%.2f P95Ms=%.2f P99Ms=%.2f MinMs=%.2f MaxMs=%.2f GpuMs=%.2f UsedMB=%.1f TierPeakMB=%.1f PeakMB=%.1f NonStreamTexMB=%.1f Res=%dx%d SP=%d DrsActive=%d DrsAvgSP=%.1f DrsMinSP=%.1f DrsMaxSP=%.1f Nanite=%d LumenGI=%d LumenRefl=%d VSM=%d MegaLights=%d Build=%s Profile=%s ShaderPlatform=%s GPU=\"%s\""),
		*Res.TierName, Res.AvgFPS, Res.AvgMs, Res.P95Ms, Res.P99Ms, Res.MinMs, Res.MaxMs, Res.AvgGpuMs,
		Res.UsedMB, TierPeakMB, Res.PeakUsedMB, NonStreamTexMB, Res.ResX, Res.ResY, Res.ScreenPct,
		Res.DrsActive, Res.AvgDrsSP, Res.MinDrsSP, Res.MaxDrsSP,
		Res.NaniteActive, Res.LumenGI, Res.LumenRefl, Res.VSM, Res.MegaLights,
		GetBuildConfigTag(), *ProfileName, *SPName, *GRHIAdapterName);

	EmitParityLog(TEXT("UE_MOBILE_TIER_RESULT"), Res.SummaryLine);
	TierResults.Add(Res);

	if (CurrentTierIndex + 1 < TierLadder.Num())
	{
		ApplyTier(CurrentTierIndex + 1);
	}
	else
	{
		bTierCycleFinished = true;
		// Select the highest-quality tier that achieved >= 30 FPS (preferring Lumen/Nanite tiers)
		int32 Best30Idx = INDEX_NONE;
		for (int32 i = 0; i < TierResults.Num(); ++i)
		{
			if (TierResults[i].AvgFPS >= 29.5f)
			{
				Best30Idx = i;
			}
		}
		EmitParityLog(TEXT("UE_MOBILE_TIER_SUMMARY"), FString::Printf(
			TEXT("UE_MOBILE_TIER_SUMMARY_DONE: Count=%d Best30FPS=%s (%.1f FPS) Build=%s GPU=\"%s\""),
			TierResults.Num(),
			TierResults.IsValidIndex(Best30Idx) ? *TierResults[Best30Idx].TierName : TEXT("None"),
			TierResults.IsValidIndex(Best30Idx) ? TierResults[Best30Idx].AvgFPS : 0.0f,
			GetBuildConfigTag(),
			*GRHIAdapterName));
		for (const FMobileTierResult& R : TierResults)
		{
			EmitParityLog(TEXT("UE_MOBILE_TIER_SUMMARY"), R.SummaryLine);
		}
		if (TierLadder.IsValidIndex(Best30Idx))
		{
			ApplyTier(Best30Idx);
		}
	}
}

void AMobileParityBenchHUD::EmitParityLog(const TCHAR* AndroidTag, const FString& Line)
{
#if PLATFORM_ANDROID
	__android_log_print(ANDROID_LOG_INFO, TCHAR_TO_UTF8(AndroidTag), "%s", TCHAR_TO_UTF8(*Line));
#elif PLATFORM_APPLE
	// %{public}s ensures iOS/macOS unified syslog does not redact telemetry in Shipping/Test builds
	os_log(OS_LOG_DEFAULT, "%{public}s", TCHAR_TO_UTF8(*Line));
	std::fprintf(stderr, "%s\n", TCHAR_TO_UTF8(*Line));
	std::fflush(stderr);
	FPlatformMisc::LowLevelOutputDebugString(*(Line + TEXT("\n")));
#else
	std::fprintf(stderr, "%s\n", TCHAR_TO_UTF8(*Line));
	std::fflush(stderr);
	FPlatformMisc::LowLevelOutputDebugString(*(Line + TEXT("\n")));
#endif
	UE_LOG(LogTemp, Warning, TEXT("%s"), *Line);
}

FString AMobileParityBenchHUD::ReadCVarValue(const TCHAR* CVarName)
{
	if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(CVarName))
	{
		return CVar->GetString();
	}
	return TEXT("NA");
}

int32 AMobileParityBenchHUD::ReadCVarInt(const TCHAR* CVarName, int32 DefaultValue)
{
	if (const IConsoleVariable* CVar = IConsoleManager::Get().FindConsoleVariable(CVarName))
	{
		return CVar->GetInt();
	}
	return DefaultValue;
}

void AMobileParityBenchHUD::LogStartupCapabilities()
{
	UDeviceProfile* ActiveProfile = UDeviceProfileManager::Get().GetActiveProfile();
	const FString ProfileName = ActiveProfile ? ActiveProfile->GetName() : TEXT("Unknown");
	const FString RHIName = FApp::GetGraphicsRHI();
	const FString GPUName = GRHIAdapterName;

	const EShaderPlatform SP = GMaxRHIShaderPlatform;
	const FString ShaderPlatformStr = LexToString(SP, /*bError=*/false);
	const FString ShaderFormatStr = LegacyShaderPlatformToShaderFormat(SP).ToString();

	FString FeatureLevelStr;
	GetFeatureLevelName(GMaxRHIFeatureLevel, FeatureLevelStr);

	const int32 bPSUAVs = GRHISupportsPixelShaderUAVs ? 1 : 0;
	const int32 bWaveOps = GRHISupportsWaveOperations ? 1 : 0;
	const int32 bScalarBlock = GRHISupportsScalarBlockLayout ? 1 : 0;

	const int32 bDDSupportsNanite = FDataDrivenShaderPlatformInfo::GetSupportsNanite(SP) ? 1 : 0;
	const int32 bDDUInt64ImageAtomics = FDataDrivenShaderPlatformInfo::GetSupportsUInt64ImageAtomics(SP) ? 1 : 0;
	const int32 bDDNaniteVis32 = FDataDrivenShaderPlatformInfo::GetSupportsNaniteVisBufferAtomics32(SP) ? 1 : 0;

	const int32 bNaniteVis32 = NaniteUsesVisBufferAtomics32(SP) ? 1 : 0;
	const int32 bNaniteAtomics = NaniteAtomicsSupported(SP) ? 1 : 0;
	const int32 bUseNanite = UseNanite(SP) ? 1 : 0;
	const int32 bLumenGISupported = DoesPlatformSupportLumenGI(SP) ? 1 : 0;
	const int32 bDistanceFieldsSupported = DoesPlatformSupportDistanceFields(SP) ? 1 : 0;
	const int32 bMegaLightsCompiled = ShouldCompileMegaLightsShaders(SP) ? 1 : 0;
	const int32 bRHIRayTracing = GRHISupportsRayTracing ? 1 : 0;
	const int32 bRHIInlineRT = GRHISupportsInlineRayTracing ? 1 : 0;

	FString AndroidVulkanClause;
#if PLATFORM_ANDROID
	const int32 bVkScalar = FAndroidMisc::HasVulkanScalarBlockLayout() ? 1 : 0;
	const int32 bVkInt64 = FAndroidMisc::HasVulkanInt64Atomics() ? 1 : 0;
	const int32 bVkImgInt64 = FAndroidMisc::HasVulkanImageInt64Atomics() ? 1 : 0;
	const uint32 VkSubgroupMin = FAndroidMisc::GetVulkanSubgroupMinSize();
	const int32 bVkSM5Capable = FAndroidMisc::IsVulkanSM5Capable() ? 1 : 0;

	AndroidVulkanClause = FString::Printf(
		TEXT(" VkScalarBlockLayout=%d VkInt64Atomics=%d VkImageInt64Atomics=%d VkSubgroupMinSize=%u VkSM5Capable=%d"),
		bVkScalar, bVkInt64, bVkImgInt64, VkSubgroupMin, bVkSM5Capable);
#endif

	const FString CVarNanite = ReadCVarValue(TEXT("r.Nanite"));
	const FString CVarDGI = ReadCVarValue(TEXT("r.DynamicGlobalIlluminationMethod"));
	const FString CVarRefl = ReadCVarValue(TEXT("r.ReflectionMethod"));
	const FString CVarLumenDiff = ReadCVarValue(TEXT("r.Lumen.DiffuseIndirect.Allow"));
	const FString CVarLumenRefl = ReadCVarValue(TEXT("r.Lumen.Reflections.Allow"));
	const FString CVarLumenScratch = ReadCVarValue(TEXT("r.LumenScene.SurfaceCache.ScratchCopy"));
	const FString CVarLumenCompact = ReadCVarValue(TEXT("r.LumenScene.Radiosity.CompactFilteredTraceAtlas"));
	const FString CVarGDFCovAtomics = ReadCVarValue(TEXT("r.GlobalDistanceField.CoverageBufferAtomics"));
	const FString CVarVSM = ReadCVarValue(TEXT("r.Shadow.Virtual.Enable"));
	const FString CVarDF = ReadCVarValue(TEXT("r.DistanceFields"));
	const FString CVarMetalTRA = ReadCVarValue(TEXT("r.Metal.EnableTransientResourceAllocator"));
	const FString CVarScreenPct = ReadCVarValue(TEXT("r.ScreenPercentage"));
	const FString CVarMCSF = ReadCVarValue(TEXT("r.MobileContentScaleFactor"));
	const FString CVarEarlyZ = ReadCVarValue(TEXT("r.EarlyZPass"));

	const FString SingleLine = FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: Build=%s AutoCycle=%d Profile=%s RHI=%s GPU=\"%s\" ShaderPlatform=%s ShaderFormat=%s FeatureLevel=%s ")
		TEXT("PSUAVs=%d WaveOps=%d ScalarBlockLayout=%d SupportsNanite=%d UInt64ImageAtomics=%d SupportsNaniteVis32=%d ")
		TEXT("NaniteUsesVis32=%d NaniteAtomicsSupported=%d UseNanite=%d SupportsLumenGI=%d SupportsDistanceFields=%d%s ")
		TEXT("r.Nanite=%s r.DynamicGlobalIlluminationMethod=%s r.ReflectionMethod=%s ")
		TEXT("r.Lumen.DiffuseIndirect.Allow=%s r.Lumen.Reflections.Allow=%s ")
		TEXT("r.LumenScene.SurfaceCache.ScratchCopy=%s r.LumenScene.Radiosity.CompactFilteredTraceAtlas=%s ")
		TEXT("r.GlobalDistanceField.CoverageBufferAtomics=%s r.Shadow.Virtual.Enable=%s r.DistanceFields=%s ")
		TEXT("r.Metal.EnableTransientResourceAllocator=%s r.ScreenPercentage=%s r.MobileContentScaleFactor=%s r.EarlyZPass=%s"),
		GetBuildConfigTag(), bAutoCycleTiers ? 1 : 0, *ProfileName, *RHIName, *GPUName, *ShaderPlatformStr, *ShaderFormatStr, *FeatureLevelStr,
		bPSUAVs, bWaveOps, bScalarBlock, bDDSupportsNanite, bDDUInt64ImageAtomics, bDDNaniteVis32,
		bNaniteVis32, bNaniteAtomics, bUseNanite, bLumenGISupported, bDistanceFieldsSupported, *AndroidVulkanClause,
		*CVarNanite, *CVarDGI, *CVarRefl,
		*CVarLumenDiff, *CVarLumenRefl,
		*CVarLumenScratch, *CVarLumenCompact,
		*CVarGDFCovAtomics, *CVarVSM, *CVarDF,
		*CVarMetalTRA, *CVarScreenPct, *CVarMCSF, *CVarEarlyZ);

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), SingleLine);

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [Platform] Build=%s | Profile=%s | RHI=%s | GPU=%s | ShaderPlatform=%s (%s) | FeatureLevel=%s"),
		GetBuildConfigTag(), *ProfileName, *RHIName, *GPUName, *ShaderPlatformStr, *ShaderFormatStr, *FeatureLevelStr));

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [RHI] GRHISupportsPixelShaderUAVs=%d | GRHISupportsWaveOperations=%d | GRHISupportsScalarBlockLayout=%d | GRHISupportsDynamicResolution=%d | SupportsNative16BitOps=%d"),
		bPSUAVs, bWaveOps, bScalarBlock, GRHISupportsDynamicResolution ? 1 : 0, GRHIGlobals.SupportsNative16BitOps ? 1 : 0));

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [Features] GetSupportsNanite=%d | GetSupportsUInt64ImageAtomics=%d | GetSupportsNaniteVisBufferAtomics32=%d | NaniteUsesVisBufferAtomics32=%d | NaniteAtomicsSupported=%d | UseNanite=%d | DoesPlatformSupportLumenGI=%d | DoesPlatformSupportDistanceFields=%d | MegaLightsCompiled=%d | RHIRayTracing=%d | RHIInlineRT=%d | MegaLightsBench=%d"),
		bDDSupportsNanite, bDDUInt64ImageAtomics, bDDNaniteVis32, bNaniteVis32, bNaniteAtomics, bUseNanite, bLumenGISupported, bDistanceFieldsSupported, bMegaLightsCompiled, bRHIRayTracing, bRHIInlineRT, bMegaLightsBench ? 1 : 0));

#if PLATFORM_ANDROID
	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [AndroidVulkan] HasVulkanScalarBlockLayout=%d | HasVulkanInt64Atomics=%d | HasVulkanImageInt64Atomics=%d | GetVulkanSubgroupMinSize=%u | IsVulkanSM5Capable=%d | VulkanVer=%s | VulkanDevice=%s"),
		bVkScalar, bVkInt64, bVkImgInt64, VkSubgroupMin, bVkSM5Capable, *FAndroidMisc::GetVulkanVersion(), *FAndroidMisc::GetVulkanDeviceNameString()));
#endif

	EmitParityLog(TEXT("UE_MOBILE_PARITY_CAPS"), FString::Printf(
		TEXT("UE_MOBILE_PARITY_CAPS: [CVars] r.Nanite=%s r.DGI=%s r.Refl=%s r.Lumen.Diff=%s r.Lumen.Refl=%s r.Lumen.ScratchCopy=%s r.Lumen.CompactAtlas=%s r.GDF.CovAtomics=%s r.VSM=%s r.DF=%s r.Metal.TRA=%s r.ScreenPct=%s r.MCSF=%s r.EarlyZ=%s"),
		*CVarNanite, *CVarDGI, *CVarRefl, *CVarLumenDiff, *CVarLumenRefl,
		*CVarLumenScratch, *CVarLumenCompact, *CVarGDFCovAtomics, *CVarVSM, *CVarDF,
		*CVarMetalTRA, *CVarScreenPct, *CVarMCSF, *CVarEarlyZ));
}

void AMobileParityBenchHUD::DrawHUD()
{
	Super::DrawHUD();

	if (!bLoggedStartupCaps)
	{
		bLoggedStartupCaps = true;
		LogStartupCapabilities();
	}

	const double Now = FPlatformTime::Seconds();
	const float FrameMs = FMath::Max(0.01f, RenderDelta * 1000.0f);
	if (WindowStartTime <= 0.0)
	{
		WindowStartTime = Now;
		LastLogTime = Now;
	}

	++WindowFrames;
	++TotalFrames;
	WindowMinMs = FMath::Min(WindowMinMs, FrameMs);
	WindowMaxMs = FMath::Max(WindowMaxMs, FrameMs);

	const double WindowDuration = Now - WindowStartTime;
	if (WindowDuration >= 0.5)
	{
		WindowAvgMs = static_cast<float>((WindowDuration * 1000.0) / FMath::Max(1, WindowFrames));
		SmoothedFPS = 1000.0f / FMath::Max(0.01f, WindowAvgMs);
		WindowStartTime = Now;
		WindowFrames = 0;
	}

	const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
	const double UsedMB = static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0);
	const double FreeMB = static_cast<double>(MemStats.AvailablePhysical) / (1024.0 * 1024.0);
	const double TotalMB = static_cast<double>(MemStats.TotalPhysical) / (1024.0 * 1024.0);
	const double PeakUsedMB = static_cast<double>(MemStats.PeakUsedPhysical) / (1024.0 * 1024.0);
	const double TexPoolMB = static_cast<double>(GTexturePoolSize) / (1024.0 * 1024.0);
	const float GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());

	UDeviceProfile* ActiveProfile = UDeviceProfileManager::Get().GetActiveProfile();
	const FString ProfileName = ActiveProfile ? ActiveProfile->GetName() : TEXT("Unknown");
	const FString RHIName = FApp::GetGraphicsRHI();
	const FString GPUName = GRHIAdapterName;

	const EShaderPlatform SP = GMaxRHIShaderPlatform;
	const bool bNaniteActive = UseNanite(SP);
	const TCHAR* NaniteModeStr = TEXT("OFF");
	if (bNaniteActive)
	{
		NaniteModeStr = NaniteUsesVisBufferAtomics32(SP) ? TEXT("TWOPASS32") : TEXT("IMAGE64");
	}
	const bool bLumenGI = DoesPlatformSupportLumenGI(SP)
		&& ReadCVarInt(TEXT("r.DynamicGlobalIlluminationMethod"), 0) == 1
		&& ReadCVarInt(TEXT("r.Lumen.DiffuseIndirect.Allow"), 1) != 0;

	const int32 ResX = Canvas ? Canvas->SizeX : 0;
	const int32 ResY = Canvas ? Canvas->SizeY : 0;

	UpdateAutoCycle(Now, FrameMs, GpuMs, UsedMB, PeakUsedMB, ResX, ResY, bNaniteActive, bLumenGI);

	const bool bShouldEmitInitial = (!bLoggedInitialBench && (Now - LastLogTime) >= 0.5 && TotalFrames >= 10);
	const bool bShouldEmitPeriodic = ((Now - LastLogTime) >= 2.0);
	if (bShouldEmitInitial || bShouldEmitPeriodic)
	{
		bLoggedInitialBench = true;
		LastLogTime = Now;

		const float ReportAvgMs = (WindowAvgMs > 0.0f) ? WindowAvgMs : FrameMs;
		const float ReportFPS = (SmoothedFPS > 0.0f) ? SmoothedFPS : (1000.0f / FMath::Max(0.01f, FrameMs));

		const FString TierTag = (bAutoCycleTiers && TierLadder.IsValidIndex(CurrentTierIndex))
			? FString::Printf(TEXT(" Tier=%s"), *TierLadder[CurrentTierIndex].Name)
			: FString();

		const double NonStreamTexMB = static_cast<double>(GRHIGlobals.NonStreamingTextureMemorySizeInKB) / 1024.0;
		const FString BenchLine = FString::Printf(
			TEXT("UE_MOBILE_PARITY_BENCH: Frame=%lld FPS=%.1f AvgMs=%.2f MinMs=%.2f MaxMs=%.2f GpuMs=%.2f Res=%dx%d UsedMB=%.1f FreeMB=%.1f TotalMB=%.1f PeakUsedMB=%.1f NonStreamTexMB=%.1f TexPoolMB=%.1f NaniteActive=%d NaniteMode=%s LumenGI=%d%s Build=%s Profile=%s RHI=%s GPU=\"%s\""),
			TotalFrames,
			ReportFPS,
			ReportAvgMs,
			WindowMinMs,
			WindowMaxMs,
			GpuMs,
			ResX,
			ResY,
			UsedMB,
			FreeMB,
			TotalMB,
			PeakUsedMB,
			NonStreamTexMB,
			TexPoolMB,
			bNaniteActive ? 1 : 0,
			NaniteModeStr,
			bLumenGI ? 1 : 0,
			*TierTag,
			GetBuildConfigTag(),
			*ProfileName,
			*RHIName,
			*GPUName);

		EmitParityLog(TEXT("UE_MOBILE_PARITY_BENCH"), BenchLine);

		WindowMinMs = 999.0f;
		WindowMaxMs = 0.0f;
	}

	if (Canvas && bShowDebugOverlay)
	{
		UFont* Font = GEngine ? GEngine->GetLargeFont() : nullptr;
		const float Scale = 1.35f;
		const float BoxW = FMath::Max(820.0f, Canvas->SizeX * 0.80f);
		const float ExtraH = bAutoCycleTiers ? (42.0f + FMath::Min(TierResults.Num(), 15) * 24.0f) : 0.0f;
		DrawRect(FLinearColor(0.0f, 0.0f, 0.0f, 0.68f), 20.0f, 20.0f, BoxW, 210.0f + ExtraH);

		const FString HeaderStr = bAutoCycleTiers
			? FString::Printf(TEXT("UE 5.9 Round 6 Auto-Tier Bench [%s] (%s %d/%d)"),
				GetBuildConfigTag(),
				bTierCycleFinished ? TEXT("DONE") : (bInTierMeasure ? TEXT("MEAS") : TEXT("WARM")),
				TierLadder.IsValidIndex(CurrentTierIndex) ? (CurrentTierIndex + 1) : 0,
				TierLadder.Num())
			: FString::Printf(TEXT("UE 5.9 MobileParityBench [%s] (Nanite + Lumen GI/Refl + VSM)"), GetBuildConfigTag());

		DrawText(HeaderStr, FLinearColor(0.35f, 0.95f, 1.0f), 34.0f, 30.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("FPS: %.1f | Avg: %.2f ms (Min %.2f / Max %.2f) | GPU: %.2f ms | Frame: %lld"),
				SmoothedFPS, WindowAvgMs, WindowMinMs, WindowMaxMs, GpuMs, TotalFrames),
			FLinearColor(0.45f, 1.0f, 0.45f),
			34.0f, 66.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Nanite: %s (%s) | LumenGI: %s | SP: %s | Tier: %s"),
				bNaniteActive ? TEXT("ON") : TEXT("OFF"),
				NaniteModeStr,
				bLumenGI ? TEXT("ON") : TEXT("OFF"),
				*LexToString(SP, false),
				(bAutoCycleTiers && TierLadder.IsValidIndex(CurrentTierIndex)) ? *TierLadder[CurrentTierIndex].Name : TEXT("Single")),
			FLinearColor(1.0f, 0.85f, 0.40f),
			34.0f, 102.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Profile: %s | RHI: %s | GPU: %s"),
				*ProfileName, *RHIName, *GPUName),
			FLinearColor(0.95f, 0.95f, 0.80f),
			34.0f, 138.0f, Font, Scale);

		DrawText(
			FString::Printf(TEXT("Res: %dx%d | RAM: %.0f / %.0f MB (Peak %.0f, Free %.0f) | TexPool: %.0f MB"),
				ResX, ResY, UsedMB, TotalMB, PeakUsedMB, FreeMB, TexPoolMB),
			FLinearColor::White,
			34.0f, 174.0f, Font, Scale);

		if (bAutoCycleTiers && TierResults.Num() > 0)
		{
			float Y = 216.0f;
			for (const FMobileTierResult& R : TierResults)
			{
				const FLinearColor RowColor = (R.AvgFPS >= 29.5f)
					? FLinearColor(0.35f, 1.0f, 0.45f)
					: ((R.AvgFPS >= 22.0f) ? FLinearColor(1.0f, 0.85f, 0.35f) : FLinearColor(1.0f, 0.45f, 0.45f));
				DrawText(
					FString::Printf(TEXT("%-24s : %5.1f FPS | GPU %5.1f ms | Peak %.0f MB | N=%d L=%d R=%d V=%d SP=%d%%"),
						*R.TierName, R.AvgFPS, R.AvgGpuMs, R.PeakUsedMB, R.NaniteActive, R.LumenGI, R.LumenRefl, R.VSM, R.ScreenPct),
					RowColor, 34.0f, Y, Font, 1.05f);
				Y += 24.0f;
			}
		}
	}
}
