// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "Performance/AdaptiveThermalGovernor.h"

#include "Containers/StringConv.h"
#include "DataDrivenShaderPlatformInfo.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "IXRTrackingSystem.h"
#include "Logging/LogMacros.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/AgentMode.h"
#include "Misc/App.h"
#include "Misc/CoreDelegates.h"
#include "RHI.h"
#include "RenderTimer.h"
#include "RenderingThread.h"
#include "UObject/UObjectGlobals.h"

#if WITH_APPLICATION_CORE
#include "HAL/PlatformFramePacer.h"
#endif

#if PLATFORM_ANDROID
#include "Android/AndroidPlatformPerformanceHint.h"
#include "Android/AndroidPlatformThermal.h"
#endif

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

#if PLATFORM_LINUX
#include "HAL/PlatformProcess.h"
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <new>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

DEFINE_LOG_CATEGORY_STATIC(LogThermalGovernor, Log, All);

namespace
{
	// Enabled by default on mobile (phones/tablets); opt-in on desktop workstations unless configured.
	static TAutoConsoleVariable<int32> CVarThermalGovernorEnable(
		TEXT("r.ThermalGovernor.Enable"),
#if PLATFORM_ANDROID || PLATFORM_IOS
		1,
#else
		0,
#endif
		TEXT("Enable the cross-platform proactive thermal & power governor (default 1 on mobile, 0 on desktop). At Nominal thermal state zero CVars are touched."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorPollIntervalSeconds(
		TEXT("r.ThermalGovernor.PollIntervalSeconds"),
		1.0f,
		TEXT("Minimum seconds between thermal governor sensor polls (default 1.0)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorAttackSeconds(
		TEXT("r.ThermalGovernor.AttackSeconds"),
		3.0f,
		TEXT("Seconds thermal stress must persist before escalating to EarlyHeadroom or PreCliff (default 3.0)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorEmergencyAttackSeconds(
		TEXT("r.ThermalGovernor.EmergencyAttackSeconds"),
		1.0f,
		TEXT("Seconds severe/critical thermal stress must persist before escalating to Emergency (default 1.0)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorCooldownSeconds(
		TEXT("r.ThermalGovernor.CooldownSeconds"),
		15.0f,
		TEXT("Seconds conditions must remain below threshold - deadband before stepping down one thermal level (default 15.0)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorDeadband(
		TEXT("r.ThermalGovernor.HysteresisDeadband"),
		0.06f,
		TEXT("Headroom hysteresis margin required before stepping down on Android (default 0.06)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorEarlyMaxSP(
		TEXT("r.ThermalGovernor.EarlyMaxScreenPercentage"),
		85.0f,
		TEXT("Dynamic resolution throttling max screen percentage applied at Level 1 EarlyHeadroom (0 = don't modify, default 85)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorPreCliffMaxSP(
		TEXT("r.ThermalGovernor.PreCliffMaxScreenPercentage"),
		72.0f,
		TEXT("Dynamic resolution throttling max screen percentage applied at Level 2 PreCliff (0 = don't modify, default 72)."),
		ECVF_Default);

	static TAutoConsoleVariable<float> CVarThermalGovernorEmergencyMaxSP(
		TEXT("r.ThermalGovernor.EmergencyMaxScreenPercentage"),
		60.0f,
		TEXT("Dynamic resolution throttling max screen percentage applied at Level 3 Emergency (0 = don't modify, default 60)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorEarlyLumenInterval(
		TEXT("r.ThermalGovernor.EarlyLumenUpdateInterval"),
		2,
		TEXT("Minimum r.LumenScene.Lighting.UpdateInterval at Level 1 EarlyHeadroom (0 = don't modify, default 2)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorPreCliffLumenInterval(
		TEXT("r.ThermalGovernor.PreCliffLumenUpdateInterval"),
		3,
		TEXT("Minimum r.LumenScene.Lighting.UpdateInterval at Level 2 PreCliff (0 = don't modify, default 3)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorEmergencyLumenInterval(
		TEXT("r.ThermalGovernor.EmergencyLumenUpdateInterval"),
		4,
		TEXT("Minimum r.LumenScene.Lighting.UpdateInterval at Level 3 Emergency (0 = don't modify, default 4)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorAllowPowerEfficientThreads(
		TEXT("r.ThermalGovernor.AllowPowerEfficientThreads"),
		1,
		TEXT("Allow Level 2+ to hint ADPF PreferPowerEfficiency (Android 15+) and Level 3 to hint Apple PowerEfficientQoS (default 1)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorEnableVRSOnThermal(
		TEXT("r.ThermalGovernor.EnableVRSOnThermal"),
		1,
		TEXT("Allow Level 1+ to activate hardware Contrast-Adaptive VRS (r.VRS.Enable + r.VRS.ContrastAdaptiveShading) when the GPU supports 8x8/16x16 palette attachment VRS (default 1)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorAllowFramePaceStepDown(
		TEXT("r.ThermalGovernor.AllowFramePaceStepDown"),
		1,
		TEXT("Allow Level 3 Emergency to smoothly step down display frame pace rather than stuttering under OS thermal throttling (default 1)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorEmergencyFramePace(
		TEXT("r.ThermalGovernor.EmergencyFramePace"),
		30,
		TEXT("Target frame pace (FPS) stepped down to during Level 3 Emergency when baseline pace is higher (default 30)."),
		ECVF_Default);

	static TAutoConsoleVariable<int32> CVarThermalGovernorEnableDriftFallback(
		TEXT("r.ThermalGovernor.EnableDriftFallback"),
		0,
		TEXT("Enable sustained GPU-over-budget drift detection on platforms lacking OS thermal APIs (default 0)."),
		ECVF_Default);

	static FAutoConsoleCommand CmdDumpThermalGovernorStatus(
		TEXT("r.ThermalGovernor.DumpStatus"),
		TEXT("Logs current FAdaptiveThermalGovernor state, sensor readings, and active mitigation level."),
		FConsoleCommandDelegate::CreateLambda([]()
		{
			const FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
			const FThermalGovernorSample& S = Gov.GetLastSample();
			UE_LOG(LogThermalGovernor, Display,
				TEXT("ThermalGovernor: Active=%d Level=%s DeviceState=%d Headroom=%.3f (SampleId=%llu Thresholds L=%.2f M=%.2f S=%.2f) BatteryMode=%d GpuMs=%.2f/%.2f FramePaceReduced=%d (Baseline=%d Active=%d Effective=%d)"),
				Gov.IsActive() ? 1 : 0,
				FAdaptiveThermalGovernor::LexToString(Gov.GetCurrentLevel()),
				static_cast<int32>(S.DeviceThermalState),
				S.HeadroomForecast,
				static_cast<unsigned long long>(S.HeadroomSampleId),
				S.ThresholdLight,
				S.ThresholdModerate,
				S.ThresholdSevere,
				S.bBatteryMode ? 1 : 0,
				S.GpuFrameTimeMs,
				S.TargetFrameBudgetMs,
				Gov.IsFramePaceReduced() ? 1 : 0,
				Gov.GetBaselineFramePace(),
				Gov.GetActiveEmergencyFramePace(),
				Gov.GetEffectiveFramePace());
		}));

	static EThermalGovernorLevel LevelFromDeviceState(EDeviceThermalState State)
	{
		switch (State)
		{
		case EDeviceThermalState::Light:
			return EThermalGovernorLevel::EarlyHeadroom;
		case EDeviceThermalState::Moderate:
			return EThermalGovernorLevel::PreCliff;
		case EDeviceThermalState::Severe:
		case EDeviceThermalState::Critical:
		case EDeviceThermalState::Emergency:
			return EThermalGovernorLevel::Emergency;
		case EDeviceThermalState::None:
		case EDeviceThermalState::Unsupported:
		default:
			return EThermalGovernorLevel::Nominal;
		}
	}

	static double SanitizeNonNegativeDouble(double Value, double Fallback)
	{
		return FMath::IsFinite(Value) ? FMath::Max(0.0, Value) : Fallback;
	}

	static float SanitizeNonNegativeFloat(float Value, float Fallback)
	{
		return FMath::IsFinite(Value) ? FMath::Max(0.0f, Value) : Fallback;
	}

	static void ComputeEffectiveThresholds(
		const FThermalGovernorSample& Sample,
		const FThermalGovernorConfig& Config,
		float& OutLight,
		float& OutModerate,
		float& OutSevere)
	{
		const float Bias = Sample.bBatteryMode ? SanitizeNonNegativeFloat(Config.BatteryModeHeadroomBias, 0.08f) : 0.0f;
		const float RawSevere = FMath::IsFinite(Sample.ThresholdSevere) ? Sample.ThresholdSevere : 0.95f;
		const float RawModerate = FMath::IsFinite(Sample.ThresholdModerate) ? Sample.ThresholdModerate : 0.85f;
		const float RawLight = FMath::IsFinite(Sample.ThresholdLight) ? Sample.ThresholdLight : 0.75f;
		OutSevere = FMath::Clamp(RawSevere - Bias, 0.50f, 1.0f);
		OutModerate = FMath::Clamp(RawModerate - Bias, 0.40f, OutSevere);
		OutLight = FMath::Clamp(RawLight - Bias, 0.30f, OutModerate);
	}

	static EThermalGovernorLevel EvaluateHeadroomLevel(
		const FThermalGovernorSample& Sample,
		const FThermalGovernorConfig& Config)
	{
		if (!FMath::IsFinite(Sample.HeadroomForecast) || Sample.HeadroomForecast < 0.0f)
		{
			return EThermalGovernorLevel::Nominal;
		}

		float LightT = 0.75f;
		float ModT = 0.85f;
		float SevT = 0.95f;
		ComputeEffectiveThresholds(Sample, Config, LightT, ModT, SevT);

		if (Sample.HeadroomForecast >= SevT)
		{
			return EThermalGovernorLevel::Emergency;
		}
		if (Sample.HeadroomForecast >= ModT)
		{
			return EThermalGovernorLevel::PreCliff;
		}
		if (Sample.HeadroomForecast >= LightT)
		{
			return EThermalGovernorLevel::EarlyHeadroom;
		}
		return EThermalGovernorLevel::Nominal;
	}
} // namespace

// ============================================================================
// FAdaptiveThermalGovernorStateMachine
// ============================================================================

void FAdaptiveThermalGovernorStateMachine::Reset()
{
	CurrentLevel = EThermalGovernorLevel::Nominal;
	LastRawLevel = EThermalGovernorLevel::Nominal;
	PendingHeadroomLevel = EThermalGovernorLevel::Nominal;
	for (int32 Idx = 0; Idx < 4; ++Idx)
	{
		DiscreteEscalationStartTimes[Idx] = 0.0;
		bDiscreteEscalationActive[Idx] = false;
		HeadroomEscalationStartTimes[Idx] = 0.0;
		bHeadroomEscalationActive[Idx] = false;
		HeadroomEscalationStartSampleIds[Idx] = 0;
		HeadroomEscalationStartUpdateSeqs[Idx] = 0;
		bHeadroomEscalationConfirmed[Idx] = false;
	}
	CooldownStartTime = 0.0;
	bCooldownActive = false;
	GpuDriftStartTime = 0.0;
	bGpuDriftActive = false;
	LastUpdateTimeSeconds = 0.0;
	bHasLastUpdateTime = false;
	UpdateSequence = 0;
}

EThermalGovernorLevel FAdaptiveThermalGovernorStateMachine::EvaluateRawLevel(
	const FThermalGovernorSample& Sample,
	const FThermalGovernorConfig& Config)
{
	EThermalGovernorLevel Result = LevelFromDeviceState(Sample.DeviceThermalState);
	const EThermalGovernorLevel HeadroomLevel = EvaluateHeadroomLevel(Sample, Config);
	if (static_cast<uint8>(HeadroomLevel) > static_cast<uint8>(Result))
	{
		Result = HeadroomLevel;
	}
	return Result;
}

bool FAdaptiveThermalGovernorStateMachine::IsBelowCooldownBoundary(
	EThermalGovernorLevel Level,
	EThermalGovernorLevel EffectiveRawLevel,
	const FThermalGovernorSample& Sample,
	const FThermalGovernorConfig& Config)
{
	if (Level == EThermalGovernorLevel::Nominal)
	{
		return false;
	}

	// Effective raw level (including GPU drift fallback) must be strictly lower than current Level
	if (static_cast<uint8>(EffectiveRawLevel) >= static_cast<uint8>(Level))
	{
		return false;
	}

	// Discrete OS thermal state must already be strictly lower than Level
	const EThermalGovernorLevel StateLevel = LevelFromDeviceState(Sample.DeviceThermalState);
	if (static_cast<uint8>(StateLevel) >= static_cast<uint8>(Level))
	{
		return false;
	}

	// If continuous headroom is available, require headroom below (LevelThreshold - HysteresisDeadband)
	if (FMath::IsFinite(Sample.HeadroomForecast) && Sample.HeadroomForecast >= 0.0f)
	{
		float LightT = 0.75f;
		float ModT = 0.85f;
		float SevT = 0.95f;
		ComputeEffectiveThresholds(Sample, Config, LightT, ModT, SevT);

		const float Deadband = SanitizeNonNegativeFloat(Config.HysteresisDeadband, 0.06f);
		float Threshold = LightT;
		if (Level == EThermalGovernorLevel::Emergency)
		{
			Threshold = SevT;
		}
		else if (Level == EThermalGovernorLevel::PreCliff)
		{
			Threshold = ModT;
		}

		if (Sample.HeadroomForecast > (Threshold - Deadband))
		{
			return false;
		}
	}

	return true;
}

EThermalGovernorLevel FAdaptiveThermalGovernorStateMachine::Update(
	const FThermalGovernorSample& Sample,
	double NowSeconds,
	const FThermalGovernorConfig& Config)
{
	if (!FMath::IsFinite(NowSeconds))
	{
		return CurrentLevel;
	}

	// If the caller's clock moves backward relative to the previous accepted update (including partial
	// rollbacks within an active dwell), discard all pending dwell and confirmation evidence while
	// preserving CurrentLevel so pre-rollback telemetry cannot confirm post-rollback transitions.
	if (bHasLastUpdateTime && NowSeconds < LastUpdateTimeSeconds)
	{
		for (int32 Idx = 0; Idx < 4; ++Idx)
		{
			DiscreteEscalationStartTimes[Idx] = 0.0;
			bDiscreteEscalationActive[Idx] = false;
			HeadroomEscalationStartTimes[Idx] = 0.0;
			bHeadroomEscalationActive[Idx] = false;
			HeadroomEscalationStartSampleIds[Idx] = 0;
			HeadroomEscalationStartUpdateSeqs[Idx] = 0;
			bHeadroomEscalationConfirmed[Idx] = false;
		}
		PendingHeadroomLevel = CurrentLevel;
		CooldownStartTime = 0.0;
		bCooldownActive = false;
		GpuDriftStartTime = 0.0;
		bGpuDriftActive = false;
	}
	LastUpdateTimeSeconds = NowSeconds;
	bHasLastUpdateTime = true;
	++UpdateSequence;

	const EThermalGovernorLevel DiscreteStateLevel = LevelFromDeviceState(Sample.DeviceThermalState);
	const bool bHasValidHeadroom = FMath::IsFinite(Sample.HeadroomForecast) && Sample.HeadroomForecast >= 0.0f;
	const EThermalGovernorLevel HeadroomLevel = EvaluateHeadroomLevel(Sample, Config);
	EThermalGovernorLevel NonHeadroomLevel = DiscreteStateLevel;

	// Optional sustained GPU-over-budget fallback for platforms without OS thermal telemetry
	if (Config.bEnableGpuDriftFallback
		&& !bHasValidHeadroom
		&& Sample.DeviceThermalState == EDeviceThermalState::Unsupported
		&& FMath::IsFinite(Sample.TargetFrameBudgetMs) && Sample.TargetFrameBudgetMs > 0.0f
		&& FMath::IsFinite(Sample.GpuFrameTimeMs) && Sample.GpuFrameTimeMs > 0.0f)
	{
		const float DriftRatioThreshold = FMath::IsFinite(Config.GpuDriftRatioThreshold)
			? FMath::Max(1.0f, Config.GpuDriftRatioThreshold)
			: 1.15f;
		const float BatteryBias = SanitizeNonNegativeFloat(Config.BatteryModeHeadroomBias, 0.08f);
		const double DriftHoldSeconds = SanitizeNonNegativeDouble(Config.GpuDriftHoldSeconds, 12.0);
		const float EffectiveDriftRatio = Sample.bBatteryMode
			? FMath::Max(1.02f, DriftRatioThreshold - BatteryBias)
			: DriftRatioThreshold;
		const float Ratio = Sample.GpuFrameTimeMs / Sample.TargetFrameBudgetMs;
		if (Ratio >= EffectiveDriftRatio)
		{
			if (!bGpuDriftActive)
			{
				GpuDriftStartTime = NowSeconds;
				bGpuDriftActive = true;
			}
			else if ((NowSeconds - GpuDriftStartTime) >= DriftHoldSeconds)
			{
				NonHeadroomLevel = EThermalGovernorLevel::EarlyHeadroom;
			}
		}
		else
		{
			bGpuDriftActive = false;
			GpuDriftStartTime = 0.0;
		}
	}
	else
	{
		bGpuDriftActive = false;
		GpuDriftStartTime = 0.0;
	}

	const EThermalGovernorLevel RawLevel = (static_cast<uint8>(HeadroomLevel) > static_cast<uint8>(NonHeadroomLevel))
		? HeadroomLevel
		: NonHeadroomLevel;
	LastRawLevel = RawLevel;

	const uint8 CurrentIdx = static_cast<uint8>(CurrentLevel);
	const uint8 RawIdx = static_cast<uint8>(RawLevel);
	const uint8 NonHeadroomIdx = static_cast<uint8>(NonHeadroomLevel);
	const uint8 HeadroomIdx = static_cast<uint8>(HeadroomLevel);

	// 1. Escalation path (independent discrete/drift & headroom channels so neither inherits the other's dwell timer)
	if (RawIdx > CurrentIdx)
	{
		bCooldownActive = false;
		CooldownStartTime = 0.0;

		const uint8 PendingHeadroomIdx = static_cast<uint8>(PendingHeadroomLevel);
		const bool bHeadroomReceding = bHasValidHeadroom && (HeadroomIdx < PendingHeadroomIdx);
		const bool bHasRecedingHeadroomBaseline = bHeadroomReceding && bHeadroomEscalationActive[PendingHeadroomIdx];
		const uint64 RecedingHeadroomStartUpdateSeq = bHasRecedingHeadroomBaseline ? HeadroomEscalationStartUpdateSeqs[PendingHeadroomIdx] : 0;

		for (uint8 Rung = 0; Rung < 4; ++Rung)
		{
			// Channel A: Discrete OS thermal status / sustained GPU drift fallback
			if (Rung > CurrentIdx && Rung <= NonHeadroomIdx)
			{
				if (!bDiscreteEscalationActive[Rung])
				{
					DiscreteEscalationStartTimes[Rung] = NowSeconds;
					bDiscreteEscalationActive[Rung] = true;
				}
			}
			else
			{
				bDiscreteEscalationActive[Rung] = false;
				DiscreteEscalationStartTimes[Rung] = 0.0;
			}

			// Channel B: Predictive headroom forecast (with single-sample spike guard)
			if (bHasValidHeadroom && Rung > CurrentIdx && Rung <= HeadroomIdx)
			{
				if (!bHeadroomEscalationActive[Rung])
				{
					bHeadroomEscalationActive[Rung] = true;
					HeadroomEscalationStartTimes[Rung] = NowSeconds;
					HeadroomEscalationStartSampleIds[Rung] = Sample.HeadroomSampleId;
					HeadroomEscalationStartUpdateSeqs[Rung] = UpdateSequence;
					bHeadroomEscalationConfirmed[Rung] = false;
				}
				else
				{
					// When headroom is receding (e.g. a cold-start spike settling back down), reset a lower rung
					// ONLY if it is still unconfirmed AND actually started on the exact same update as the receding peak.
					// Comparing StartUpdateSeqs prevents false resets when a cached reading is reclassified across ticks
					// (e.g. battery-bias toggles with an unchanged generation ID) or when equal timestamps repeat.
					const bool bInheritedFromRecedingSpike = bHeadroomReceding
						&& !bHeadroomEscalationConfirmed[Rung]
						&& bHasRecedingHeadroomBaseline
						&& (HeadroomEscalationStartUpdateSeqs[Rung] == RecedingHeadroomStartUpdateSeq);

					if (bInheritedFromRecedingSpike)
					{
						HeadroomEscalationStartTimes[Rung] = NowSeconds;
						HeadroomEscalationStartSampleIds[Rung] = Sample.HeadroomSampleId;
						HeadroomEscalationStartUpdateSeqs[Rung] = UpdateSequence;
						bHeadroomEscalationConfirmed[Rung] = false;
					}
					else if (Sample.HeadroomSampleId != 0)
					{
						if (HeadroomEscalationStartSampleIds[Rung] == 0)
						{
							HeadroomEscalationStartSampleIds[Rung] = Sample.HeadroomSampleId;
						}
						else if (Sample.HeadroomSampleId != HeadroomEscalationStartSampleIds[Rung])
						{
							bHeadroomEscalationConfirmed[Rung] = true;
						}
					}
				}
			}
			else
			{
				bHeadroomEscalationActive[Rung] = false;
				HeadroomEscalationStartTimes[Rung] = 0.0;
				HeadroomEscalationStartSampleIds[Rung] = 0;
				HeadroomEscalationStartUpdateSeqs[Rung] = 0;
				bHeadroomEscalationConfirmed[Rung] = false;
			}
		}

		const double SafeAttack = SanitizeNonNegativeDouble(Config.AttackSeconds, 3.0);
		const double SafeEmergencyAttack = SanitizeNonNegativeDouble(Config.EmergencyAttackSeconds, 1.0);

		// Evaluate from highest demanded rung down to CurrentLevel + 1 so an unconfirmed headroom-only
		// Emergency reading never starves a corroborated lower discrete OS or confirmed lower headroom rung.
		for (uint8 Candidate = RawIdx; Candidate > CurrentIdx; --Candidate)
		{
			const bool bIsEmergency = (Candidate == static_cast<uint8>(EThermalGovernorLevel::Emergency));

			const double DiscreteRequiredAttack = bIsEmergency ? SafeEmergencyAttack : SafeAttack;
			const bool bDiscreteReady = bDiscreteEscalationActive[Candidate]
				&& ((NowSeconds - DiscreteEscalationStartTimes[Candidate]) >= DiscreteRequiredAttack);

			// Allow the fast Emergency attack timer (1s) on headroom only when already stepping up from PreCliff.
			// A direct jump from Nominal/EarlyHeadroom to Emergency solely on predictive headroom uses the full
			// AttackSeconds window (3s) plus >= 2 distinct headroom samples.
			const double HeadroomRequiredAttack = bIsEmergency
				? ((CurrentLevel == EThermalGovernorLevel::PreCliff)
					? SafeEmergencyAttack
					: FMath::Max(SafeAttack, SafeEmergencyAttack))
				: SafeAttack;
			const bool bHeadroomSampleConfirmed = (Sample.HeadroomSampleId == 0) || bHeadroomEscalationConfirmed[Candidate];
			const bool bHeadroomReady = bHeadroomEscalationActive[Candidate]
				&& bHeadroomSampleConfirmed
				&& ((NowSeconds - HeadroomEscalationStartTimes[Candidate]) >= HeadroomRequiredAttack);

			if (bDiscreteReady || bHeadroomReady)
			{
				CurrentLevel = static_cast<EThermalGovernorLevel>(Candidate);
				for (uint8 ClearRung = 0; ClearRung <= Candidate; ++ClearRung)
				{
					bDiscreteEscalationActive[ClearRung] = false;
					DiscreteEscalationStartTimes[ClearRung] = 0.0;
					bHeadroomEscalationActive[ClearRung] = false;
					HeadroomEscalationStartTimes[ClearRung] = 0.0;
					HeadroomEscalationStartSampleIds[ClearRung] = 0;
					HeadroomEscalationStartUpdateSeqs[ClearRung] = 0;
					bHeadroomEscalationConfirmed[ClearRung] = false;
				}
				break;
			}
		}

		PendingHeadroomLevel = (bHasValidHeadroom && HeadroomIdx > static_cast<uint8>(CurrentLevel))
			? HeadroomLevel
			: CurrentLevel;
		return CurrentLevel;
	}

	// Not escalating
	for (uint8 Rung = 0; Rung < 4; ++Rung)
	{
		bDiscreteEscalationActive[Rung] = false;
		DiscreteEscalationStartTimes[Rung] = 0.0;
		bHeadroomEscalationActive[Rung] = false;
		HeadroomEscalationStartTimes[Rung] = 0.0;
		HeadroomEscalationStartSampleIds[Rung] = 0;
		HeadroomEscalationStartUpdateSeqs[Rung] = 0;
		bHeadroomEscalationConfirmed[Rung] = false;
	}
	PendingHeadroomLevel = CurrentLevel;

	// 2. De-escalation path (one rung at a time, guarded by deadband + CooldownSeconds)
	if (CurrentLevel != EThermalGovernorLevel::Nominal && IsBelowCooldownBoundary(CurrentLevel, RawLevel, Sample, Config))
	{
		const double SafeCooldown = SanitizeNonNegativeDouble(Config.CooldownSeconds, 15.0);
		if (!bCooldownActive)
		{
			CooldownStartTime = NowSeconds;
			bCooldownActive = true;
		}
		else if ((NowSeconds - CooldownStartTime) >= SafeCooldown)
		{
			CurrentLevel = static_cast<EThermalGovernorLevel>(static_cast<uint8>(CurrentLevel) - 1u);
			bCooldownActive = false;
			CooldownStartTime = 0.0;
		}
	}
	else
	{
		bCooldownActive = false;
		CooldownStartTime = 0.0;
	}

	return CurrentLevel;
}

// ============================================================================
// FAdaptiveThermalGovernor
// ============================================================================

FAdaptiveThermalGovernor& FAdaptiveThermalGovernor::Get()
{
	static FAdaptiveThermalGovernor Instance;
	return Instance;
}

const TCHAR* FAdaptiveThermalGovernor::LexToString(EThermalGovernorLevel Level)
{
	switch (Level)
	{
	case EThermalGovernorLevel::Nominal:       return TEXT("Nominal");
	case EThermalGovernorLevel::EarlyHeadroom: return TEXT("EarlyHeadroom");
	case EThermalGovernorLevel::PreCliff:      return TEXT("PreCliff");
	case EThermalGovernorLevel::Emergency:     return TEXT("Emergency");
	default:                                   return TEXT("Unknown");
	}
}

namespace ThermalGovernorPure
{
	static constexpr int32 DefaultLinuxAmbientBaselineMilliC = 45000;

	// Zero-dependency pure C/ASCII helpers shared by both public UE tests and the isolated Linux
	// POSIX worker thread (which performs zero UE allocator, GMalloc, FString, or C++ static calls).
	static inline float ComputeHeadroomFromMilliC(int32 CurrentMilliC, int32 TripMilliC, int32 AmbientBaselineMilliC)
	{
		if (CurrentMilliC <= 0 || CurrentMilliC > 150000 || TripMilliC <= AmbientBaselineMilliC + 10000 || TripMilliC > 150000)
		{
			return -1.0f;
		}
		const float Span = static_cast<float>(TripMilliC - AmbientBaselineMilliC);
		const float Normalized = static_cast<float>(CurrentMilliC - AmbientBaselineMilliC) / Span;
		return (Normalized < 0.0f) ? 0.0f : ((Normalized > 1.25f) ? 1.25f : Normalized);
	}

	static inline char AsciiToLower(char C)
	{
		return (C >= 'A' && C <= 'Z') ? static_cast<char>(C + ('a' - 'A')) : C;
	}

	static inline bool AsciiIsSpace(char C)
	{
		return C == ' ' || C == '\t' || C == '\r' || C == '\n' || C == '\v' || C == '\f';
	}

	static inline void AsciiTrimAndLower(const char* Src, char* OutBuf, size_t OutCap)
	{
		if (!OutBuf || OutCap == 0)
		{
			return;
		}
		OutBuf[0] = '\0';
		if (!Src)
		{
			return;
		}
		while (*Src && AsciiIsSpace(*Src))
		{
			++Src;
		}
		size_t Len = 0;
		while (Src[Len] != '\0')
		{
			++Len;
		}
		while (Len > 0 && AsciiIsSpace(Src[Len - 1]))
		{
			--Len;
		}
		const size_t CopyLen = (Len < (OutCap - 1)) ? Len : (OutCap - 1);
		for (size_t Idx = 0; Idx < CopyLen; ++Idx)
		{
			OutBuf[Idx] = AsciiToLower(Src[Idx]);
		}
		OutBuf[CopyLen] = '\0';
	}

	static inline bool AsciiContainsLower(const char* LowerHaystack, const char* LowerNeedle)
	{
		if (!LowerHaystack || !LowerNeedle || !LowerNeedle[0])
		{
			return false;
		}
		for (size_t i = 0; LowerHaystack[i] != '\0'; ++i)
		{
			size_t j = 0;
			while (LowerNeedle[j] != '\0' && LowerHaystack[i + j] == LowerNeedle[j])
			{
				++j;
			}
			if (LowerNeedle[j] == '\0')
			{
				return true;
			}
		}
		return false;
	}

	static inline bool AsciiEqualsLower(const char* LowerA, const char* LowerB)
	{
		if (!LowerA || !LowerB)
		{
			return false;
		}
		size_t i = 0;
		while (LowerA[i] != '\0' && LowerB[i] != '\0')
		{
			if (LowerA[i] != LowerB[i])
			{
				return false;
			}
			++i;
		}
		return LowerA[i] == '\0' && LowerB[i] == '\0';
	}

	static inline bool IsEligibleLinuxThermalZoneTypeAscii(const char* ZoneType)
	{
		char Lower[256];
		AsciiTrimAndLower(ZoneType, Lower, sizeof(Lower));
		if (Lower[0] == '\0')
		{
			return false;
		}
		if (AsciiContainsLower(Lower, "wifi") || AsciiContainsLower(Lower, "iwl") || AsciiContainsLower(Lower, "nvme")
			|| AsciiContainsLower(Lower, "battery") || AsciiContainsLower(Lower, "charger") || AsciiContainsLower(Lower, "skin")
			|| AsciiContainsLower(Lower, "ambient") || AsciiContainsLower(Lower, "pch") || AsciiContainsLower(Lower, "b0d4"))
		{
			return false;
		}
		return AsciiContainsLower(Lower, "x86_pkg") || AsciiContainsLower(Lower, "coretemp") || AsciiContainsLower(Lower, "k10temp")
			|| AsciiContainsLower(Lower, "zenpower") || AsciiContainsLower(Lower, "amdgpu") || AsciiContainsLower(Lower, "radeon")
			|| AsciiContainsLower(Lower, "nouveau") || AsciiContainsLower(Lower, "cpu") || AsciiContainsLower(Lower, "gpu")
			|| AsciiContainsLower(Lower, "soc") || AsciiContainsLower(Lower, "apu") || AsciiContainsLower(Lower, "tdie")
			|| AsciiContainsLower(Lower, "tctl") || AsciiContainsLower(Lower, "tsens");
	}

	static inline bool IsSystemBatteryPowerSupplyAscii(const char* SupplyType, const char* Scope)
	{
		char LowerType[64];
		AsciiTrimAndLower(SupplyType, LowerType, sizeof(LowerType));
		if (!AsciiEqualsLower(LowerType, "battery"))
		{
			return false;
		}
		char LowerScope[64];
		AsciiTrimAndLower(Scope, LowerScope, sizeof(LowerScope));
		return (LowerScope[0] == '\0') || AsciiEqualsLower(LowerScope, "system");
	}
}

float FAdaptiveThermalGovernor::ComputeThermalHeadroomFromMilliC(int32 CurrentMilliC, int32 TripMilliC, int32 AmbientBaselineMilliC)
{
	return ThermalGovernorPure::ComputeHeadroomFromMilliC(CurrentMilliC, TripMilliC, AmbientBaselineMilliC);
}

bool FAdaptiveThermalGovernor::IsEligibleLinuxThermalZoneType(const FString& ZoneType)
{
	return ThermalGovernorPure::IsEligibleLinuxThermalZoneTypeAscii(TCHAR_TO_UTF8(*ZoneType));
}

bool FAdaptiveThermalGovernor::IsSystemBatteryPowerSupply(const FString& SupplyType, const FString& Scope)
{
	return ThermalGovernorPure::IsSystemBatteryPowerSupplyAscii(TCHAR_TO_UTF8(*SupplyType), TCHAR_TO_UTF8(*Scope));
}

bool FAdaptiveThermalGovernor::IsWindowsOnBatteryOrSaver(uint8 ACLineStatus, uint8 SystemStatusFlag)
{
	// Win32 SYSTEM_POWER_STATUS:
	//   ACLineStatus: 0 = Offline (DC battery), 1 = Online (AC power), 255 = Unknown
	//   SystemStatusFlag: bit 0 (1) = Battery Saver is on, 0 = Battery Saver is off
	const bool bDischargingOnBattery = (ACLineStatus == 0);
	const bool bBatterySaverOn = ((SystemStatusFlag & 0x1u) != 0u);
	return bDischargingOnBattery || bBatterySaverOn;
}

#if PLATFORM_LINUX
namespace LinuxThermalAsync
{
	static constexpr int32_t kMaxZones = 32;
	static constexpr int32_t kMaxBatteries = 8;
	static constexpr size_t kMaxPathLen = 256;

	struct FCachedLinuxThermalZone
	{
		char TempPath[kMaxPathLen];
		int32_t TripMilliC;
	};

	static uint64_t PackHeadroomSample(float Headroom, uint32_t Generation)
	{
		static_assert(sizeof(float) == sizeof(uint32_t), "Expected 32-bit IEEE 754 float.");
		uint32_t FloatBits = 0;
		::memcpy(&FloatBits, &Headroom, sizeof(uint32_t));
		return (static_cast<uint64_t>(Generation) << 32) | static_cast<uint64_t>(FloatBits);
	}

	static float UnpackHeadroomSample(uint64_t Packed, uint64& OutGeneration)
	{
		static_assert(sizeof(float) == sizeof(uint32_t), "Expected 32-bit IEEE 754 float.");
		const uint32_t Gen32 = static_cast<uint32_t>(Packed >> 32);
		const uint32_t FloatBits = static_cast<uint32_t>(Packed & 0xFFFFFFFFull);
		float Headroom = -1.0f;
		::memcpy(&Headroom, &FloatBits, sizeof(float));
		OutGeneration = static_cast<uint64>(Gen32);
		return Headroom;
	}

	// Direct-mmap state shared with an isolated POSIX pthread (never on UE TaskGraph; worker body
	// performs zero UE allocator/GMalloc/FString/TArray/FPlatformTime/opendir calls).
	// Explicitly placement-constructed via `new (RawMem) FLinuxThermalAsyncState()` and explicitly
	// destroyed prior to `::munmap()` to satisfy C++20 object-lifetime rules for std::atomic fields.
	// On normal exit, ShutdownAsyncPoll wakes and joins the thread cleanly; if a wedged kernel ACPI
	// driver stalls read() past the 250ms CV wait budget, ShutdownAsyncPoll detaches the thread and
	// drops its ref so engine exit never hangs.
	struct FLinuxThermalAsyncState
	{
		FCachedLinuxThermalZone CachedZones[kMaxZones]{};
		int32_t NumCachedZones = 0;
		char CachedBatteryStatusPaths[kMaxBatteries][kMaxPathLen]{};
		int32_t NumCachedBatteries = 0;
		double LastDiscoveryMonoSec = -1000.0;
		int32_t ConsecutiveReadFailures = 0;
		uint32_t NextThermalGeneration = 0u;
		bool bHasCompletedDiscovery = false;
		bool bBatteryDiscoverySucceeded = false;

		pthread_mutex_t Mutex{};
		pthread_cond_t WakeCV{};
		pthread_cond_t ExitCV{};
		bool bPollRequested = false;
		bool bThreadExited = false;

		std::atomic<bool> bShutdown{ false };
		std::atomic<uint32_t> RefCount{ 2u };
		std::atomic<uint64_t> CachedHeadroomPacked{ PackHeadroomSample(-1.0f, 0u) };
		std::atomic<bool> CachedBattery{ false };
		std::atomic<double> LastThermalSampleMonoSec{ -1000.0 };
		std::atomic<double> LastBatterySampleMonoSec{ -1000.0 };
	};

	// Raw trivial globals only (zero non-trivial static destructors).
	static FLinuxThermalAsyncState* GState = nullptr;
	static pthread_t GWorkerThread{};
	static bool GHasWorkerThread = false;
	static bool GShutdownRequested = false;

	static double GetMonotonicSeconds()
	{
		struct timespec Ts{};
		if (::clock_gettime(CLOCK_MONOTONIC, &Ts) != 0)
		{
			return 0.0;
		}
		return static_cast<double>(Ts.tv_sec) + (static_cast<double>(Ts.tv_nsec) * 1e-9);
	}

	static void DestroyAndUnmapState(FLinuxThermalAsyncState* State)
	{
		if (!State)
		{
			return;
		}
		State->~FLinuxThermalAsyncState();
		::munmap(State, sizeof(FLinuxThermalAsyncState));
	}

	static void ReleaseState(FLinuxThermalAsyncState* State)
	{
		if (!State)
		{
			return;
		}
		if (State->RefCount.fetch_sub(1, std::memory_order_acq_rel) == 1u)
		{
			::pthread_cond_destroy(&State->ExitCV);
			::pthread_cond_destroy(&State->WakeCV);
			::pthread_mutex_destroy(&State->Mutex);
			DestroyAndUnmapState(State);
		}
	}

	enum class ELinuxSysfsReadResult : uint8
	{
		Ok,
		NotFound,
		Error
	};

	// Linux /sys/ pseudo-files report st_size == PAGE_SIZE (4096) via fstat() while returning only
	// a few bytes from read(). Read directly with POSIX open/read into a stack buffer (zero heap alloc).
	static ELinuxSysfsReadResult ReadLinuxSysfsSmallFileEx(const char* Path, char* OutBuf, size_t OutCap)
	{
		if (!Path || !OutBuf || OutCap < 2)
		{
			return ELinuxSysfsReadResult::Error;
		}
		OutBuf[0] = '\0';
		errno = 0;
		const int Fd = ::open(Path, O_RDONLY | O_CLOEXEC);
		if (Fd < 0)
		{
			return (errno == ENOENT || errno == ENOTDIR) ? ELinuxSysfsReadResult::NotFound : ELinuxSysfsReadResult::Error;
		}
		char RawBuf[256];
		const ssize_t BytesRead = ::read(Fd, RawBuf, sizeof(RawBuf) - 1);
		const int ReadErrno = errno;
		::close(Fd);
		if (BytesRead <= 0)
		{
			return (BytesRead < 0 && (ReadErrno == ENOENT || ReadErrno == ENOTDIR))
				? ELinuxSysfsReadResult::NotFound
				: ELinuxSysfsReadResult::Error;
		}
		if (static_cast<size_t>(BytesRead) >= (sizeof(RawBuf) - 1))
		{
			// Reject potentially truncated sysfs attributes rather than guessing from partial text.
			return ELinuxSysfsReadResult::Error;
		}
		RawBuf[BytesRead] = '\0';

		const char* Start = RawBuf;
		while (*Start && ThermalGovernorPure::AsciiIsSpace(*Start))
		{
			++Start;
		}
		size_t Len = ::strlen(Start);
		while (Len > 0 && ThermalGovernorPure::AsciiIsSpace(Start[Len - 1]))
		{
			--Len;
		}
		if (Len == 0 || Len >= OutCap)
		{
			return ELinuxSysfsReadResult::Error;
		}
		::memcpy(OutBuf, Start, Len);
		OutBuf[Len] = '\0';
		return ELinuxSysfsReadResult::Ok;
	}

	static bool ReadLinuxSysfsSmallFile(const char* Path, char* OutBuf, size_t OutCap)
	{
		return ReadLinuxSysfsSmallFileEx(Path, OutBuf, OutCap) == ELinuxSysfsReadResult::Ok;
	}

	static bool ParseInt32Strict(const char* Str, int32_t& OutVal)
	{
		if (!Str || !Str[0])
		{
			return false;
		}
		char* EndPtr = nullptr;
		errno = 0;
		const long Val = ::strtol(Str, &EndPtr, 10);
		if (EndPtr == Str || *EndPtr != '\0' || errno == ERANGE || Val < INT32_MIN || Val > INT32_MAX)
		{
			return false;
		}
		OutVal = static_cast<int32_t>(Val);
		return true;
	}

	struct FLinuxDirent64
	{
		uint64_t d_ino;
		int64_t d_off;
		unsigned short d_reclen;
		unsigned char d_type;
		char d_name[1];
	};

	// Enumerate sysfs directory entries directly via SYS_getdents64 into a stack buffer (zero malloc/opendir).
	// Returns true iff the directory opened and enumerated to EOF without error.
	template <typename CallbackType>
	static bool ForEachLinuxSysfsDirEntry(const char* DirPath, const char* PrefixFilter, const FLinuxThermalAsyncState& State, CallbackType&& Callback)
	{
		const int DirFd = ::open(DirPath, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (DirFd < 0)
		{
			return false;
		}
		bool bEnumeratedOk = true;
		const size_t PrefixLen = PrefixFilter ? ::strlen(PrefixFilter) : 0;
		alignas(8) char DentBuf[4096];
		while (!State.bShutdown.load(std::memory_order_acquire))
		{
			const long BytesRead = ::syscall(SYS_getdents64, DirFd, DentBuf, sizeof(DentBuf));
			if (BytesRead < 0)
			{
				bEnumeratedOk = false;
				break;
			}
			if (BytesRead == 0)
			{
				break;
			}
			long Pos = 0;
			while (Pos < BytesRead && !State.bShutdown.load(std::memory_order_acquire))
			{
				const FLinuxDirent64* Entry = reinterpret_cast<const FLinuxDirent64*>(DentBuf + Pos);
				if (Entry->d_reclen == 0 || (Pos + static_cast<long>(Entry->d_reclen)) > BytesRead)
				{
					bEnumeratedOk = false;
					break;
				}
				const char* Name = Entry->d_name;
				if (Name[0] != '\0' && Name[0] != '.')
				{
					if (PrefixLen == 0 || ::strncmp(Name, PrefixFilter, PrefixLen) == 0)
					{
						Callback(Name);
					}
				}
				Pos += static_cast<long>(Entry->d_reclen);
			}
		}
		::close(DirFd);
		return bEnumeratedOk && !State.bShutdown.load(std::memory_order_acquire);
	}

	static void DiscoverLinuxSysfs(FLinuxThermalAsyncState& State)
	{
		if (State.bShutdown.load(std::memory_order_acquire))
		{
			return;
		}

		State.NumCachedZones = 0;
		State.NumCachedBatteries = 0;
		State.bBatteryDiscoverySucceeded = false;

		ForEachLinuxSysfsDirEntry("/sys/class/thermal", "thermal_zone", State, [&State](const char* ZoneName)
		{
			if (State.NumCachedZones >= kMaxZones || State.bShutdown.load(std::memory_order_acquire))
			{
				return;
			}
			char PathBuf[kMaxPathLen];
			const int TypeLen = ::snprintf(PathBuf, sizeof(PathBuf), "/sys/class/thermal/%s/type", ZoneName);
			if (TypeLen <= 0 || static_cast<size_t>(TypeLen) >= sizeof(PathBuf))
			{
				return;
			}
			char ZoneType[128];
			if (!ReadLinuxSysfsSmallFile(PathBuf, ZoneType, sizeof(ZoneType))
				|| !ThermalGovernorPure::IsEligibleLinuxThermalZoneTypeAscii(ZoneType))
			{
				return;
			}

			int32_t HighestPassiveTrip = 0;
			int32_t LowestCriticalTrip = 0;
			for (int32_t TripIdx = 0; TripIdx < 8 && !State.bShutdown.load(std::memory_order_acquire); ++TripIdx)
			{
				char TripTypePath[kMaxPathLen];
				char TripTempPath[kMaxPathLen];
				const int L1 = ::snprintf(TripTypePath, sizeof(TripTypePath), "/sys/class/thermal/%s/trip_point_%d_type", ZoneName, TripIdx);
				const int L2 = ::snprintf(TripTempPath, sizeof(TripTempPath), "/sys/class/thermal/%s/trip_point_%d_temp", ZoneName, TripIdx);
				if (L1 <= 0 || static_cast<size_t>(L1) >= sizeof(TripTypePath)
					|| L2 <= 0 || static_cast<size_t>(L2) >= sizeof(TripTempPath))
				{
					continue;
				}
				char TripType[64];
				char TripTempStr[64];
				if (!ReadLinuxSysfsSmallFile(TripTypePath, TripType, sizeof(TripType))
					|| !ReadLinuxSysfsSmallFile(TripTempPath, TripTempStr, sizeof(TripTempStr)))
				{
					continue;
				}
				int32_t TripMilliC = 0;
				if (!ParseInt32Strict(TripTempStr, TripMilliC) || TripMilliC < 75000 || TripMilliC > 125000)
				{
					continue;
				}
				char LowerTripType[64];
				ThermalGovernorPure::AsciiTrimAndLower(TripType, LowerTripType, sizeof(LowerTripType));
				if (ThermalGovernorPure::AsciiEqualsLower(LowerTripType, "passive"))
				{
					if (TripMilliC > HighestPassiveTrip)
					{
						HighestPassiveTrip = TripMilliC;
					}
				}
				else if (ThermalGovernorPure::AsciiEqualsLower(LowerTripType, "critical")
					|| ThermalGovernorPure::AsciiEqualsLower(LowerTripType, "hot"))
				{
					if (LowestCriticalTrip == 0 || TripMilliC < LowestCriticalTrip)
					{
						LowestCriticalTrip = TripMilliC;
					}
				}
			}

			const int32_t SelectedTrip = (HighestPassiveTrip > 0) ? HighestPassiveTrip
				: ((LowestCriticalTrip > 0) ? LowestCriticalTrip : 95000);
			FCachedLinuxThermalZone& OutZone = State.CachedZones[State.NumCachedZones];
			const int TempLen = ::snprintf(OutZone.TempPath, sizeof(OutZone.TempPath), "/sys/class/thermal/%s/temp", ZoneName);
			if (TempLen > 0 && static_cast<size_t>(TempLen) < sizeof(OutZone.TempPath))
			{
				OutZone.TripMilliC = SelectedTrip;
				++State.NumCachedZones;
			}
		});

		bool bBatteryDiscoveryComplete = true;
		const bool bPowerSupplyDirOk = ForEachLinuxSysfsDirEntry("/sys/class/power_supply", nullptr, State, [&State, &bBatteryDiscoveryComplete](const char* SupplyName)
		{
			if (State.bShutdown.load(std::memory_order_acquire))
			{
				return;
			}
			char TypePath[kMaxPathLen];
			const int TypeLen = ::snprintf(TypePath, sizeof(TypePath), "/sys/class/power_supply/%s/type", SupplyName);
			if (TypeLen <= 0 || static_cast<size_t>(TypeLen) >= sizeof(TypePath))
			{
				bBatteryDiscoveryComplete = false;
				return;
			}
			char TypeStr[64];
			if (!ReadLinuxSysfsSmallFile(TypePath, TypeStr, sizeof(TypeStr)))
			{
				bBatteryDiscoveryComplete = false;
				return;
			}
			char ScopePath[kMaxPathLen];
			char ScopeStr[64];
			ScopeStr[0] = '\0';
			const int ScopeLen = ::snprintf(ScopePath, sizeof(ScopePath), "/sys/class/power_supply/%s/scope", SupplyName);
			if (ScopeLen <= 0 || static_cast<size_t>(ScopeLen) >= sizeof(ScopePath))
			{
				bBatteryDiscoveryComplete = false;
				return;
			}
			const ELinuxSysfsReadResult ScopeRes = ReadLinuxSysfsSmallFileEx(ScopePath, ScopeStr, sizeof(ScopeStr));
			if (ScopeRes == ELinuxSysfsReadResult::Error)
			{
				// Distinguish unreadable/truncated /scope (could be a peripheral "Device" battery)
				// from a genuinely absent optional attribute (ENOENT defaults to System per Linux ABI).
				bBatteryDiscoveryComplete = false;
				return;
			}
			if (ThermalGovernorPure::IsSystemBatteryPowerSupplyAscii(TypeStr, ScopeStr))
			{
				if (State.NumCachedBatteries >= kMaxBatteries)
				{
					// More system batteries exist than kMaxBatteries can track: mark discovery incomplete
					// so we never falsely publish an AC-power negative sample while untracked batteries exist.
					bBatteryDiscoveryComplete = false;
					return;
				}
				char* OutStatusPath = State.CachedBatteryStatusPaths[State.NumCachedBatteries];
				const int StatusLen = ::snprintf(OutStatusPath, kMaxPathLen, "/sys/class/power_supply/%s/status", SupplyName);
				if (StatusLen > 0 && static_cast<size_t>(StatusLen) < kMaxPathLen)
				{
					++State.NumCachedBatteries;
				}
				else
				{
					bBatteryDiscoveryComplete = false;
				}
			}
		});

		// Distinguish complete discovery (dir opened, all entries readable, no battery overflow or path truncation)
		// from partial/failed discovery so a negative AC sample is never stamped over unseen batteries.
		State.bBatteryDiscoverySucceeded = bPowerSupplyDirOk && bBatteryDiscoveryComplete;
		State.LastDiscoveryMonoSec = GetMonotonicSeconds();
		State.ConsecutiveReadFailures = 0;
		State.bHasCompletedDiscovery = true;
	}

	static void* WorkerThreadProc(void* Arg)
	{
		FLinuxThermalAsyncState* State = static_cast<FLinuxThermalAsyncState*>(Arg);
		while (!State->bShutdown.load(std::memory_order_acquire))
		{
			::pthread_mutex_lock(&State->Mutex);
			while (!State->bPollRequested && !State->bShutdown.load(std::memory_order_acquire))
			{
				::pthread_cond_wait(&State->WakeCV, &State->Mutex);
			}
			const bool bStop = State->bShutdown.load(std::memory_order_acquire);
			State->bPollRequested = false;
			::pthread_mutex_unlock(&State->Mutex);
			if (bStop)
			{
				break;
			}

			const double NowMono = GetMonotonicSeconds();
			const bool bNeedsRediscovery = !State->bHasCompletedDiscovery
				|| State->ConsecutiveReadFailures >= 3
				|| ((NowMono - State->LastDiscoveryMonoSec) >= 60.0);
			if (bNeedsRediscovery)
			{
				DiscoverLinuxSysfs(*State);
			}

			if (State->bShutdown.load(std::memory_order_acquire))
			{
				break;
			}

			float WorstHeadroom = -1.0f;
			double WorstHeadroomAcquireMono = -1.0;
			int32_t ValidZoneReads = 0;
			for (int32_t Idx = 0; Idx < State->NumCachedZones; ++Idx)
			{
				if (State->bShutdown.load(std::memory_order_acquire))
				{
					break;
				}
				char TempStr[64];
				int32_t MilliC = 0;
				if (!ReadLinuxSysfsSmallFile(State->CachedZones[Idx].TempPath, TempStr, sizeof(TempStr))
					|| !ParseInt32Strict(TempStr, MilliC))
				{
					continue;
				}
				// Capture acquisition time immediately after this sensor's read succeeds so a later
				// blocked sensor read cannot artificially freshen an earlier measurement.
				const double ZoneAcquireMono = GetMonotonicSeconds();
				const float ZoneHeadroom = ThermalGovernorPure::ComputeHeadroomFromMilliC(
					MilliC,
					State->CachedZones[Idx].TripMilliC,
					ThermalGovernorPure::DefaultLinuxAmbientBaselineMilliC);
				if (ZoneHeadroom >= 0.0f)
				{
					++ValidZoneReads;
					if (ZoneHeadroom >= WorstHeadroom)
					{
						WorstHeadroom = ZoneHeadroom;
						WorstHeadroomAcquireMono = ZoneAcquireMono;
					}
				}
			}
			if (State->NumCachedZones > 0 && ValidZoneReads == 0)
			{
				++State->ConsecutiveReadFailures;
			}
			else
			{
				State->ConsecutiveReadFailures = 0;
			}
			if (ValidZoneReads > 0 && WorstHeadroomAcquireMono >= 0.0)
			{
				++State->NextThermalGeneration;
				if (State->NextThermalGeneration == 0u)
				{
					State->NextThermalGeneration = 1u;
				}
				State->CachedHeadroomPacked.store(
					PackHeadroomSample(WorstHeadroom, State->NextThermalGeneration),
					std::memory_order_release);
				State->LastThermalSampleMonoSec.store(WorstHeadroomAcquireMono, std::memory_order_release);
			}
			else
			{
				// Explicitly invalidate thermal cache when no valid thermal sensor was read.
				State->CachedHeadroomPacked.store(PackHeadroomSample(-1.0f, 0u), std::memory_order_release);
				State->LastThermalSampleMonoSec.store(-1.0, std::memory_order_release);
			}

			bool bDischarging = false;
			int32_t ValidBatteryReads = 0;
			double BatteryAcquireMono = -1.0;
			for (int32_t Idx = 0; Idx < State->NumCachedBatteries; ++Idx)
			{
				if (State->bShutdown.load(std::memory_order_acquire))
				{
					break;
				}
				char StatusStr[64];
				if (ReadLinuxSysfsSmallFile(State->CachedBatteryStatusPaths[Idx], StatusStr, sizeof(StatusStr)))
				{
					const double ReadMono = GetMonotonicSeconds();
					char LowerStatus[64];
					ThermalGovernorPure::AsciiTrimAndLower(StatusStr, LowerStatus, sizeof(LowerStatus));
					if (ThermalGovernorPure::AsciiEqualsLower(LowerStatus, "discharging"))
					{
						++ValidBatteryReads;
						BatteryAcquireMono = ReadMono;
						bDischarging = true;
						break;
					}
					else if (ThermalGovernorPure::AsciiEqualsLower(LowerStatus, "charging")
						|| ThermalGovernorPure::AsciiEqualsLower(LowerStatus, "full")
						|| ThermalGovernorPure::AsciiEqualsLower(LowerStatus, "not charging"))
					{
						// Only recognized non-discharging Linux power_supply states count as a valid negative read
						// ("Unknown" or unrecognized driver strings leave ValidBatteryReads short and invalidate AC).
						++ValidBatteryReads;
						BatteryAcquireMono = ReadMono;
					}
				}
			}
			if (bDischarging && BatteryAcquireMono >= 0.0)
			{
				// At least one system battery is actively discharging (definitive positive sample).
				State->CachedBattery.store(true, std::memory_order_release);
				State->LastBatterySampleMonoSec.store(BatteryAcquireMono, std::memory_order_release);
			}
			else if (State->bBatteryDiscoverySucceeded && State->NumCachedBatteries == 0)
			{
				// Confirmed complete empty /sys/class/power_supply enumeration (desktop/server on AC power).
				State->CachedBattery.store(false, std::memory_order_release);
				State->LastBatterySampleMonoSec.store(GetMonotonicSeconds(), std::memory_order_release);
			}
			else if (State->bBatteryDiscoverySucceeded
				&& State->NumCachedBatteries > 0
				&& ValidBatteryReads == State->NumCachedBatteries
				&& BatteryAcquireMono >= 0.0)
			{
				// Complete discovery AND every system battery read cleanly with none discharging.
				State->CachedBattery.store(false, std::memory_order_release);
				State->LastBatterySampleMonoSec.store(BatteryAcquireMono, std::memory_order_release);
			}
			else
			{
				// Incomplete battery discovery or unreadable battery status without a confirmed discharging signal:
				// invalidate battery cache rather than stamping a fresh AC-power result.
				State->CachedBattery.store(false, std::memory_order_release);
				State->LastBatterySampleMonoSec.store(-1.0, std::memory_order_release);
			}
		}

		// Signal exit BEFORE releasing the final POD mmap ref; zero UE objects or C++ destructors exist on this stack.
		::pthread_mutex_lock(&State->Mutex);
		State->bThreadExited = true;
		::pthread_cond_broadcast(&State->ExitCV);
		::pthread_mutex_unlock(&State->Mutex);

		ReleaseState(State);
		return nullptr;
	}

	static void PrepareForInit()
	{
		GShutdownRequested = false;
	}

	static bool EnsureWorkerStarted()
	{
		if (GState != nullptr)
		{
			return true;
		}
		if (GShutdownRequested || !FPlatformProcess::SupportsMultithreading())
		{
			return false;
		}

		void* RawMem = ::mmap(nullptr, sizeof(FLinuxThermalAsyncState), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (RawMem == MAP_FAILED || RawMem == nullptr)
		{
			UE_LOG(LogThermalGovernor, Warning, TEXT("LinuxThermalAsync: mmap failed (%d); disabling background sysfs thermal polling."), errno);
			return false;
		}

		FLinuxThermalAsyncState* State = ::new (RawMem) FLinuxThermalAsyncState();

		if (::pthread_mutex_init(&State->Mutex, nullptr) != 0)
		{
			DestroyAndUnmapState(State);
			return false;
		}
		if (::pthread_cond_init(&State->WakeCV, nullptr) != 0)
		{
			::pthread_mutex_destroy(&State->Mutex);
			DestroyAndUnmapState(State);
			return false;
		}
		pthread_condattr_t ExitAttr;
		bool bExitCVInit = false;
		if (::pthread_condattr_init(&ExitAttr) == 0)
		{
			if (::pthread_condattr_setclock(&ExitAttr, CLOCK_MONOTONIC) == 0)
			{
				bExitCVInit = (::pthread_cond_init(&State->ExitCV, &ExitAttr) == 0);
			}
			::pthread_condattr_destroy(&ExitAttr);
		}
		if (!bExitCVInit)
		{
			::pthread_cond_destroy(&State->WakeCV);
			::pthread_mutex_destroy(&State->Mutex);
			DestroyAndUnmapState(State);
			return false;
		}

		pthread_t Thread{};
		const int CreateRc = ::pthread_create(&Thread, nullptr, &WorkerThreadProc, State);
		if (CreateRc != 0)
		{
			UE_LOG(LogThermalGovernor, Warning, TEXT("LinuxThermalAsync: pthread_create failed (%d); continuing without Linux sysfs thermal polling."), CreateRc);
			::pthread_cond_destroy(&State->ExitCV);
			::pthread_cond_destroy(&State->WakeCV);
			::pthread_mutex_destroy(&State->Mutex);
			DestroyAndUnmapState(State);
			return false;
		}

		GState = State;
		GWorkerThread = Thread;
		GHasWorkerThread = true;
		return true;
	}

	static void KickAsyncPoll()
	{
		if (!EnsureWorkerStarted() || !GState)
		{
			return;
		}
		if (GState->bShutdown.load(std::memory_order_acquire))
		{
			return;
		}
		::pthread_mutex_lock(&GState->Mutex);
		GState->bPollRequested = true;
		::pthread_cond_signal(&GState->WakeCV);
		::pthread_mutex_unlock(&GState->Mutex);
	}

	static float GetCachedHeadroomWithGeneration(double MaxStaleSeconds, uint64& OutGeneration)
	{
		OutGeneration = 0;
		if (!GState)
		{
			return -1.0f;
		}
		const double LastMono = GState->LastThermalSampleMonoSec.load(std::memory_order_acquire);
		if (LastMono < 0.0 || (GetMonotonicSeconds() - LastMono) > MaxStaleSeconds)
		{
			return -1.0f;
		}
		const uint64_t Packed = GState->CachedHeadroomPacked.load(std::memory_order_acquire);
		const float Value = UnpackHeadroomSample(Packed, OutGeneration);
		if (!FMath::IsFinite(Value) || Value < 0.0f)
		{
			OutGeneration = 0;
			return -1.0f;
		}
		return Value;
	}

	static bool GetCachedBattery(double MaxStaleSeconds)
	{
		if (!GState)
		{
			return false;
		}
		const double LastMono = GState->LastBatterySampleMonoSec.load(std::memory_order_acquire);
		if (LastMono < 0.0 || (GetMonotonicSeconds() - LastMono) > MaxStaleSeconds)
		{
			return false;
		}
		return GState->CachedBattery.load(std::memory_order_acquire);
	}

	static void ShutdownAsyncPoll()
	{
		GShutdownRequested = true;
		FLinuxThermalAsyncState* State = GState;
		GState = nullptr;
		const bool bHasThread = GHasWorkerThread;
		GHasWorkerThread = false;
		const pthread_t Thread = GWorkerThread;
		if (!State)
		{
			return;
		}

		::pthread_mutex_lock(&State->Mutex);
		State->bShutdown.store(true, std::memory_order_release);
		::pthread_cond_broadcast(&State->WakeCV);

		// Bounded monotonic CV wait (250 ms max): normal runs wake and join cleanly; if a wedged
		// kernel ACPI driver stalls read(), detach cleanly so engine exit never hangs.
		struct timespec Deadline{};
		bool bHaveDeadline = (::clock_gettime(CLOCK_MONOTONIC, &Deadline) == 0);
		if (bHaveDeadline)
		{
			Deadline.tv_nsec += 250L * 1000000L;
			if (Deadline.tv_nsec >= 1000000000L)
			{
				Deadline.tv_sec += 1;
				Deadline.tv_nsec -= 1000000000L;
			}
		}
		while (!State->bThreadExited && bHaveDeadline)
		{
			const int WaitRc = ::pthread_cond_timedwait(&State->ExitCV, &State->Mutex, &Deadline);
			if (WaitRc != 0 && WaitRc != EINTR)
			{
				break;
			}
		}
		const bool bExitedInTime = State->bThreadExited;
		::pthread_mutex_unlock(&State->Mutex);

		if (bHasThread)
		{
			if (bExitedInTime)
			{
				::pthread_join(Thread, nullptr);
			}
			else
			{
				::pthread_detach(Thread);
			}
		}
		ReleaseState(State);
	}
}
#endif

void FAdaptiveThermalGovernor::Init()
{
	if (bInitialized)
	{
		return;
	}
	bInitialized = true;
	bFirstGameplayFrameSignaled = false;
	LastPollTimeSeconds = -1.0;
	StateMachine.Reset();

#if PLATFORM_ANDROID
	// Signal loading state to Android 13+ GameManager so cold boot / map loads / PSO warmup get full CPU boost
	if (ShouldGovernCurrentSession())
	{
		FAndroidPlatformPerformanceHint::SetGameState(true, FAndroidPlatformPerformanceHint::EGameStateMode::GameplayInterruptible);
	}

	PreLoadMapHandle = FCoreUObjectDelegates::PreLoadMap.AddLambda([this](const FString&)
	{
		if (ShouldGovernCurrentSession())
		{
			FAndroidPlatformPerformanceHint::SetGameState(true, FAndroidPlatformPerformanceHint::EGameStateMode::GameplayInterruptible);
		}
	});
	PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddLambda([this](UWorld*)
	{
		if (ShouldGovernCurrentSession())
		{
			FAndroidPlatformPerformanceHint::SetGameState(false, FAndroidPlatformPerformanceHint::EGameStateMode::GameplayInterruptible);
		}
	});
#endif
#if PLATFORM_LINUX
	LinuxThermalAsync::PrepareForInit();
	// Lazy-spawn the Linux thermal worker only when this session is actually governed.
	if (ShouldGovernCurrentSession())
	{
		LinuxThermalAsync::KickAsyncPoll();
	}
#endif
}

void FAdaptiveThermalGovernor::Shutdown()
{
	if (!bInitialized)
	{
		return;
	}

#if PLATFORM_LINUX
	LinuxThermalAsync::ShutdownAsyncPoll();
#endif

	if (PreLoadMapHandle.IsValid())
	{
		FCoreUObjectDelegates::PreLoadMap.Remove(PreLoadMapHandle);
		PreLoadMapHandle.Reset();
	}
	if (PostLoadMapHandle.IsValid())
	{
		FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
		PostLoadMapHandle.Reset();
	}

	// Silent teardown: LaunchEngineLoop::Exit() calls Shutdown() after GIsRunning=0 and before
	// UEngineSubsystem::Deinitialize(), so restore actuators cleanly without firing gameplay/UI delegates.
	StateMachine.Reset();
	LastSample = FThermalGovernorSample();
	RestoreAllActuators();
	bIsActive = false;
	bLastNotifiedFramePaceReduced = false;
	LastNotifiedBaselineFramePace = 0;
	LastNotifiedEmergencyFramePace = 0;
	bDeferFramePaceOverrideBroadcast = false;
	bFramePaceMutatedDuringDefer = false;
	bInitialized = false;
}

bool FAdaptiveThermalGovernor::ShouldGovernCurrentSession() const
{
	if (CVarThermalGovernorEnable.GetValueOnGameThread() == 0)
	{
		return false;
	}

	if (GIsEditor || IsRunningDedicatedServer() || IsRunningCommandlet())
	{
		return false;
	}

	if (UE::AgentMode::IsAgentEditorEnabled())
	{
		return false;
	}

	// Defer cleanly to XR runtimes (e.g. OpenXRMetaQuest AdaptiveScaler) whenever an XR system is present
	if (GEngine && GEngine->XRSystem.IsValid())
	{
		return false;
	}

	return true;
}

FThermalGovernorSample FAdaptiveThermalGovernor::CollectSample() const
{
	FThermalGovernorSample Sample;
	Sample.DeviceThermalState = FPlatformMisc::GetDeviceThermalState();

#if PLATFORM_ANDROID
	// Prefer 10-second forecast so we trim GPU load proactively before the OS hard-throttles
	uint64 HeadroomSampleId = 0;
	float Headroom = FAndroidPlatformThermal::GetThermalStressWithGeneration(FAndroidPlatformThermal::EForecastPeriod::TEN_SEC, HeadroomSampleId);
	if (!FMath::IsFinite(Headroom) || Headroom < 0.0f)
	{
		Headroom = FAndroidPlatformThermal::GetThermalStressWithGeneration(FAndroidPlatformThermal::EForecastPeriod::FIVE_SEC, HeadroomSampleId);
	}
	Sample.HeadroomForecast = FMath::IsFinite(Headroom) ? Headroom : -1.0f;
	Sample.HeadroomSampleId = (Sample.HeadroomForecast >= 0.0f) ? HeadroomSampleId : 0;

	const FAndroidPlatformThermal::FThermalHeadroomThresholds Thresholds = FAndroidPlatformThermal::GetThermalHeadroomThresholds();
	Sample.ThresholdLight = Thresholds.Light;
	Sample.ThresholdModerate = Thresholds.Moderate;
	// Trigger Emergency slightly ahead of hard Severe=1.0 (0.95) unless OEM severe threshold is already lower
	Sample.ThresholdSevere = FMath::Min(Thresholds.Severe, 0.95f);

	Sample.bBatteryMode = (FAndroidPlatformPerformanceHint::GetGameMode() == FAndroidPlatformPerformanceHint::EGameMode::Battery);
#elif PLATFORM_WINDOWS
	SYSTEM_POWER_STATUS PowerStatus{};
	if (::GetSystemPowerStatus(&PowerStatus) != 0)
	{
		Sample.bBatteryMode = IsWindowsOnBatteryOrSaver(PowerStatus.ACLineStatus, PowerStatus.SystemStatusFlag);
	}
#elif PLATFORM_LINUX
	// Scale staleness horizon with configured poll interval so long poll intervals (>15s)
	// never invalidate healthy cached readings before kicking the next refresh.
	const double RawPollInterval = static_cast<double>(CVarThermalGovernorPollIntervalSeconds.GetValueOnGameThread());
	const double PollInterval = FMath::IsFinite(RawPollInterval) ? FMath::Max<double>(0.25, RawPollInterval) : 1.0;
	const double MaxStaleSeconds = FMath::Max<double>(15.0, PollInterval * 2.5 + 5.0);
	Sample.HeadroomForecast = LinuxThermalAsync::GetCachedHeadroomWithGeneration(MaxStaleSeconds, Sample.HeadroomSampleId);
	Sample.bBatteryMode = LinuxThermalAsync::GetCachedBattery(MaxStaleSeconds);
	// Refresh cached sysfs sensors asynchronously on the isolated POSIX worker (zero GameThread ACPI stall).
	LinuxThermalAsync::KickAsyncPoll();
#endif

	const uint32 GpuCycles = RHIGetGPUFrameCycles();
	if (GpuCycles > 0)
	{
		Sample.GpuFrameTimeMs = static_cast<float>(FPlatformTime::ToMilliseconds(GpuCycles));
	}

	if (IConsoleVariable* BudgetCVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.FrameTimeBudget")))
	{
		Sample.TargetFrameBudgetMs = BudgetCVar->GetFloat();
	}

	return Sample;
}

FThermalGovernorConfig FAdaptiveThermalGovernor::ReadConfig() const
{
	FThermalGovernorConfig Config;
	Config.AttackSeconds = SanitizeNonNegativeDouble(CVarThermalGovernorAttackSeconds.GetValueOnGameThread(), 3.0);
	Config.EmergencyAttackSeconds = SanitizeNonNegativeDouble(CVarThermalGovernorEmergencyAttackSeconds.GetValueOnGameThread(), 1.0);
	Config.CooldownSeconds = SanitizeNonNegativeDouble(CVarThermalGovernorCooldownSeconds.GetValueOnGameThread(), 15.0);
	const float RawDeadband = CVarThermalGovernorDeadband.GetValueOnGameThread();
	Config.HysteresisDeadband = FMath::IsFinite(RawDeadband) ? FMath::Clamp(RawDeadband, 0.0f, 0.25f) : 0.06f;
	Config.bEnableGpuDriftFallback = (CVarThermalGovernorEnableDriftFallback.GetValueOnGameThread() != 0);
	return Config;
}

void FAdaptiveThermalGovernor::Tick(float DeltaSeconds)
{
	(void)DeltaSeconds;
	if (!bInitialized)
	{
		return;
	}

	if (!ShouldGovernCurrentSession())
	{
		if (bIsActive || StateMachine.GetCurrentLevel() != EThermalGovernorLevel::Nominal)
		{
			ResetToNominal();
		}
		SetActiveInternal(false, true);
		return;
	}

#if PLATFORM_ANDROID
	if (!bFirstGameplayFrameSignaled)
	{
		bFirstGameplayFrameSignaled = true;
		FAndroidPlatformPerformanceHint::SetGameState(false, FAndroidPlatformPerformanceHint::EGameStateMode::GameplayInterruptible);
	}
#endif

	SetActiveInternal(true, true);

	const double NowSeconds = FPlatformTime::Seconds();
	const double RawPollInterval = static_cast<double>(CVarThermalGovernorPollIntervalSeconds.GetValueOnGameThread());
	const double PollInterval = FMath::IsFinite(RawPollInterval) ? FMath::Max<double>(0.25, RawPollInterval) : 1.0;
	if (LastPollTimeSeconds >= 0.0 && NowSeconds >= LastPollTimeSeconds && (NowSeconds - LastPollTimeSeconds) < PollInterval)
	{
		return;
	}
	LastPollTimeSeconds = NowSeconds;

	LastSample = CollectSample();
	const FThermalGovernorConfig Config = ReadConfig();
	const EThermalGovernorLevel OldLevel = StateMachine.GetCurrentLevel();
	const EThermalGovernorLevel NewLevel = StateMachine.Update(LastSample, NowSeconds, Config);

	if (NewLevel != OldLevel)
	{
		ApplyLevel(NewLevel);
		UE_LOG(LogThermalGovernor, Log,
			TEXT("ThermalGovernor transition: %s -> %s (DeviceState=%d, Headroom=%.3f, GpuMs=%.2f, FramePaceReduced=%d [%d->%d])"),
			LexToString(OldLevel),
			LexToString(NewLevel),
			static_cast<int32>(LastSample.DeviceThermalState),
			LastSample.HeadroomForecast,
			LastSample.GpuFrameTimeMs,
			bModifiedFramePace ? 1 : 0,
			GetBaselineFramePace(),
			GetActiveEmergencyFramePace());
		BroadcastLevelChangeWithDeferredOverride(OldLevel, NewLevel);
	}
	else if (NewLevel != EThermalGovernorLevel::Nominal)
	{
		// Reconcile live actuator toggle changes (e.g. r.ThermalGovernor.EnableVRSOnThermal=0,
		// r.ThermalGovernor.AllowFramePaceStepDown=0, or external pace changes) without waiting for another transition
		ApplyLevel(NewLevel);
		NotifyFramePaceOverrideIfChanged();
	}
}

void FAdaptiveThermalGovernor::SetActiveInternal(bool bNewActive, bool bAllowBroadcast)
{
	if (bIsActive != bNewActive)
	{
		bIsActive = bNewActive;
		if (bAllowBroadcast)
		{
			OnActiveChanged.Broadcast(bIsActive);
		}
	}
}

void FAdaptiveThermalGovernor::BroadcastLevelChangeWithDeferredOverride(EThermalGovernorLevel OldLevel, EThermalGovernorLevel NewLevel)
{
	const bool bPrevDefer = bDeferFramePaceOverrideBroadcast;
	bDeferFramePaceOverrideBroadcast = true;
	bFramePaceMutatedDuringDefer = false;
	OnLevelChanged.Broadcast(OldLevel, NewLevel);
	bDeferFramePaceOverrideBroadcast = bPrevDefer;
	NotifyFramePaceOverrideIfChanged();
}

void FAdaptiveThermalGovernor::ResetToNominal()
{
	const EThermalGovernorLevel OldLevel = StateMachine.GetCurrentLevel();
	const bool bWasActive = bIsActive;
	StateMachine.Reset();
	LastSample = FThermalGovernorSample();
	RestoreAllActuators();
	bIsActive = false;
	if (OldLevel != EThermalGovernorLevel::Nominal)
	{
		BroadcastLevelChangeWithDeferredOverride(OldLevel, EThermalGovernorLevel::Nominal);
	}
	else
	{
		NotifyFramePaceOverrideIfChanged();
	}
	if (bWasActive)
	{
		OnActiveChanged.Broadcast(false);
	}
}

void FAdaptiveThermalGovernor::ApplyLevelForTesting(EThermalGovernorLevel TargetLevel)
{
	const EThermalGovernorLevel OldLevel = StateMachine.GetCurrentLevel();
	StateMachine.SetLevelForTesting(TargetLevel);
	ApplyLevel(TargetLevel);
	if (TargetLevel != OldLevel)
	{
		BroadcastLevelChangeWithDeferredOverride(OldLevel, TargetLevel);
	}
	else
	{
		NotifyFramePaceOverrideIfChanged();
	}
}

namespace
{
#if WITH_APPLICATION_CORE
	static int32 GetMaxFPSCVarRoundedInt()
	{
		if (IConsoleVariable* MaxFpsVar = IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS")))
		{
			const float Val = MaxFpsVar->GetFloat();
			if (FMath::IsFinite(Val) && Val > 0.0f)
			{
				return FMath::RoundToInt(Val);
			}
		}
		return 0;
	}
#endif

#if WITH_APPLICATION_CORE && PLATFORM_ANDROID
	static bool IsAndroidFramePaceSupported(int32 QueryFramePace)
	{
		// Android Swappy/Vulkan SupportsFramePaceInternal computes (Rate % QueryFramePace), so <= 0 is invalid/UB.
		if (QueryFramePace <= 0 || !FAndroidPlatformRHIFramePacer::IsEnabled())
		{
			return false;
		}
		return FPlatformRHIFramePacer::SupportsFramePace(QueryFramePace);
	}

	static bool IsAndroidLegacySyncIntervalLockedByConsole()
	{
		if (FAndroidPlatformRHIFramePacer::CVarUseSwappyForFramePacing.GetValueOnGameThread() == 0)
		{
			if (IConsoleVariable* SyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("rhi.SyncInterval")))
			{
				return (SyncVar->GetFlags() & ECVF_SetByMask) >= ECVF_SetByConsole;
			}
		}
		return false;
	}
#endif

#if WITH_APPLICATION_CORE && PLATFORM_IOS
	static int32 GetIOSLiveFramePace()
	{
		int32 Pace = 0;
		if (IConsoleVariable* PrefVar = IConsoleManager::Get().FindConsoleVariable(TEXT("ios.PreferredFrameRate")))
		{
			if (PrefVar->GetInt() > 0)
			{
				Pace = FIOSPlatformRHIFramePacer::GetFramePace();
			}
		}
		if (Pace <= 0)
		{
			// Avoid reading non-atomic FIOSPlatformRHIFramePacer::Pace (mutated asynchronously on CADisplayLink thread).
			// When r.VSync or ios.PresentPacing is active, GetFramePace() reads rhi.SyncInterval on GameThread;
			// otherwise derive from init-once immutable MinFrameInterval (respects IOSRuntimeSettings.FrameRateLock=PUFRL_30).
			bool bUsesSyncInterval = false;
			if (IConsoleVariable* VSyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync")))
			{
				bUsesSyncInterval = (VSyncVar->GetInt() > 0);
			}
			if (!bUsesSyncInterval)
			{
				if (IConsoleVariable* PresentVar = IConsoleManager::Get().FindConsoleVariable(TEXT("ios.PresentPacing")))
				{
					bUsesSyncInterval = (PresentVar->GetInt() > 0);
				}
			}
			if (bUsesSyncInterval)
			{
				Pace = FIOSPlatformRHIFramePacer::GetFramePace();
			}
			else if (FIOSPlatformRHIFramePacer::IsEnabled())
			{
				const uint32 MaxRefresh = FIOSPlatformRHIFramePacer::GetMaxRefreshRate();
				if (MaxRefresh > 0)
				{
					Pace = static_cast<int32>(MaxRefresh / FMath::Max<uint32>(1u, FIOSPlatformRHIFramePacer::MinFrameInterval));
				}
			}
		}
		const int32 MaxFps = GetMaxFPSCVarRoundedInt();
		if (MaxFps > 0 && (Pace <= 0 || MaxFps < Pace))
		{
			Pace = MaxFps;
		}
		return Pace;
	}
#endif
}

int32 FAdaptiveThermalGovernor::GetEffectiveFramePace() const
{
#if WITH_APPLICATION_CORE
#if PLATFORM_ANDROID
	int32 Pace = FPlatformRHIFramePacer::GetFramePace();
	const int32 MaxFps = GetMaxFPSCVarRoundedInt();
	if (MaxFps > 0 && (Pace <= 0 || MaxFps < Pace))
	{
		Pace = MaxFps;
	}
	return Pace;
#elif PLATFORM_IOS
	return GetIOSLiveFramePace();
#else
	// Desktop (macOS / Windows / Linux): t.MaxFPS is the universal presenter-independent cap.
	// On Windows/Linux when t.MaxFPS == 0 (uncapped) and r.VSync > 0, report the VSync frame pace.
	const int32 MaxFps = GetMaxFPSCVarRoundedInt();
	if (MaxFps > 0)
	{
		return MaxFps;
	}
#if !PLATFORM_MAC
	if (IConsoleVariable* VSyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VSync")))
	{
		if (VSyncVar->GetInt() > 0)
		{
			return FPlatformRHIFramePacer::GetFramePace();
		}
	}
#endif
	return 0;
#endif
#else
	return 0;
#endif
}

int32 FAdaptiveThermalGovernor::SetTargetFramePace(int32 TargetFramePace)
{
#if WITH_APPLICATION_CORE
	if (TargetFramePace < 0 || IsRunningDedicatedServer())
	{
		return GetEffectiveFramePace();
	}

	const bool bEmergencyClampActive =
		(StateMachine.GetCurrentLevel() == EThermalGovernorLevel::Emergency)
		&& (CVarThermalGovernorAllowFramePaceStepDown.GetValueOnGameThread() != 0);
	const int32 RequestedEmergencyPace = FMath::Clamp(CVarThermalGovernorEmergencyFramePace.GetValueOnGameThread(), 20, 60);

#if PLATFORM_ANDROID
	if (!IsAndroidFramePaceSupported(TargetFramePace))
	{
		return GetEffectiveFramePace();
	}

	if (!bEmergencyClampActive)
	{
		const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(TargetFramePace);
		if (AppliedPace > 0)
		{
			bModifiedFramePace = false;
			BaselineFramePace = 0;
			AppliedEmergencyFramePace = 0;
			LastRequestedEmergencyPace = 0;
			LastRejectedEmergencyPace = 0;
			bSavedAndroidSyncInterval = false;
			SavedAndroidSyncInterval = 0;
			NotifyFramePaceOverrideIfChanged();
		}
		return GetEffectiveFramePace();
	}

	// Case A: Player explicitly selected a finite target <= emergency cap (e.g. switched Settings 60 -> 30 or 20).
	if (TargetFramePace <= RequestedEmergencyPace)
	{
		const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(TargetFramePace);
		if (AppliedPace > 0)
		{
			bModifiedFramePace = false;
			BaselineFramePace = 0;
			AppliedEmergencyFramePace = 0;
			LastRequestedEmergencyPace = 0;
			LastRejectedEmergencyPace = 0;
			bSavedAndroidSyncInterval = false;
			SavedAndroidSyncInterval = 0;
			NotifyFramePaceOverrideIfChanged();
		}
		return GetEffectiveFramePace();
	}

	// Case C: Player selected a target > emergency cap (e.g. 60/90/120 FPS) while hot in Emergency.
	const int32 MaxFpsCap = GetMaxFPSCVarRoundedInt();
	if ((MaxFpsCap > 0 && MaxFpsCap <= RequestedEmergencyPace) || IsAndroidLegacySyncIntervalLockedByConsole())
	{
		FPlatformRHIFramePacer::SetFramePace(TargetFramePace);
		bModifiedFramePace = false;
		BaselineFramePace = 0;
		AppliedEmergencyFramePace = 0;
		LastRequestedEmergencyPace = 0;
		bSavedAndroidSyncInterval = false;
		SavedAndroidSyncInterval = 0;
		NotifyFramePaceOverrideIfChanged();
		return GetEffectiveFramePace();
	}

	const bool bExistingClampStillValid =
		bModifiedFramePace
		&& (FPlatformRHIFramePacer::GetFramePace() == AppliedEmergencyFramePace)
		&& (AppliedEmergencyFramePace > 0)
		&& (AppliedEmergencyFramePace < TargetFramePace);

	bool bRequestedEmergencySupported = false;
	if (!bExistingClampStillValid || RequestedEmergencyPace != LastRequestedEmergencyPace)
	{
		if (RequestedEmergencyPace != LastRejectedEmergencyPace)
		{
			bRequestedEmergencySupported = IsAndroidFramePaceSupported(RequestedEmergencyPace);
			if (!bRequestedEmergencySupported)
			{
				LastRejectedEmergencyPace = RequestedEmergencyPace;
			}
		}
	}

	if (bExistingClampStillValid && !bRequestedEmergencySupported)
	{
		if (BaselineFramePace != TargetFramePace)
		{
			BaselineFramePace = TargetFramePace;
			NotifyFramePaceOverrideIfChanged();
		}
		return GetEffectiveFramePace();
	}

	if (bRequestedEmergencySupported)
	{
		if (!bSavedAndroidSyncInterval)
		{
			if (IConsoleVariable* SyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("rhi.SyncInterval")))
			{
				SavedAndroidSyncInterval = SyncVar->GetInt();
				bSavedAndroidSyncInterval = true;
			}
		}
		const int32 PriorPace = FPlatformRHIFramePacer::GetFramePace();
		const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(RequestedEmergencyPace);
		const int32 ObservedPace = FPlatformRHIFramePacer::GetFramePace();
		if (AppliedPace > 0 && ObservedPace > 0 && ObservedPace < TargetFramePace)
		{
			BaselineFramePace = TargetFramePace;
			AppliedEmergencyFramePace = ObservedPace;
			LastRequestedEmergencyPace = RequestedEmergencyPace;
			LastRejectedEmergencyPace = 0;
			bModifiedFramePace = true;
			NotifyFramePaceOverrideIfChanged();
			return GetEffectiveFramePace();
		}
		LastRejectedEmergencyPace = RequestedEmergencyPace;
		if (ObservedPace != PriorPace && PriorPace > 0 && IsAndroidFramePaceSupported(PriorPace))
		{
			FPlatformRHIFramePacer::SetFramePace(PriorPace);
		}
		if (bExistingClampStillValid)
		{
			if (BaselineFramePace != TargetFramePace)
			{
				BaselineFramePace = TargetFramePace;
				NotifyFramePaceOverrideIfChanged();
			}
			return GetEffectiveFramePace();
		}
	}

	bModifiedFramePace = false;
	BaselineFramePace = 0;
	AppliedEmergencyFramePace = 0;
	LastRequestedEmergencyPace = 0;
	bSavedAndroidSyncInterval = false;
	SavedAndroidSyncInterval = 0;
	FPlatformRHIFramePacer::SetFramePace(TargetFramePace);
	NotifyFramePaceOverrideIfChanged();
	return GetEffectiveFramePace();

#elif PLATFORM_IOS
	// iOS CADisplayLink requires positive FPS targets (0 means default FrameRateLock, not unpaced).
	if (TargetFramePace <= 0)
	{
		return GetEffectiveFramePace();
	}

	IConsoleVariable* IosPrefVar = SavedIOSPreferredFrameRate.CVar
		? SavedIOSPreferredFrameRate.CVar
		: IConsoleManager::Get().FindConsoleVariable(TEXT("ios.PreferredFrameRate"));
	if (!IosPrefVar)
	{
		return GetEffectiveFramePace();
	}

	const uint32 CurrentSetBy = IosPrefVar->GetFlags() & ECVF_SetByMask;
	if ((!SavedIOSPreferredFrameRate.bModified && CurrentSetBy > ECVF_SetByGameOverride)
		|| (SavedIOSPreferredFrameRate.bModified && CurrentSetBy >= ECVF_SetByConsole))
	{
		return GetEffectiveFramePace();
	}

	const bool bHadActiveOverride = SavedIOSPreferredFrameRate.bModified;
	const int32 PrevEmergencyApplied = AppliedEmergencyFramePace;
	if (bHadActiveOverride)
	{
		RestoreSlot(SavedIOSPreferredFrameRate);
		if ((IosPrefVar->GetFlags() & ECVF_SetByMask) > ECVF_SetByGameOverride)
		{
			// Underlying priority (e.g. ConsoleVariables.ini / Hotfix / Preview) outranks GameOverride;
			// preserve the existing Emergency clamp cleanly instead of dropping protection.
			if (bEmergencyClampActive && PrevEmergencyApplied > 0)
			{
				SnapshotAndSetInt(SavedIOSPreferredFrameRate, TEXT("ios.PreferredFrameRate"), PrevEmergencyApplied);
				if (SavedIOSPreferredFrameRate.bModified && IosPrefVar->GetInt() != PrevEmergencyApplied)
				{
					RestoreSlot(SavedIOSPreferredFrameRate);
				}
			}
			if (!SavedIOSPreferredFrameRate.bModified)
			{
				bModifiedFramePace = false;
				BaselineFramePace = 0;
				AppliedEmergencyFramePace = 0;
				LastRequestedEmergencyPace = 0;
				LastRejectedEmergencyPace = 0;
				NotifyFramePaceOverrideIfChanged();
			}
			return GetEffectiveFramePace();
		}
	}

	const int32 MaxFpsCap = GetMaxFPSCVarRoundedInt();
	const bool bAlreadyCappedByMaxFPS = (MaxFpsCap > 0 && MaxFpsCap <= RequestedEmergencyPace);

	if (!bEmergencyClampActive || TargetFramePace <= RequestedEmergencyPace || bAlreadyCappedByMaxFPS || !FIOSPlatformRHIFramePacer::IsEnabled())
	{
		IosPrefVar->Set(TargetFramePace, ECVF_SetByGameOverride);
		bModifiedFramePace = false;
		BaselineFramePace = 0;
		AppliedEmergencyFramePace = 0;
		LastRequestedEmergencyPace = 0;
		LastRejectedEmergencyPace = 0;
		NotifyFramePaceOverrideIfChanged();
		return GetEffectiveFramePace();
	}

	// Emergency active and player selected TargetFramePace > RequestedEmergencyPace:
	// Update underlying GameOverride baseline, then re-layer ECVF_SetByTemp emergency cap.
	IosPrefVar->Set(TargetFramePace, ECVF_SetByGameOverride);
	const int32 EffectiveTarget = GetIOSLiveFramePace();
	if (EffectiveTarget > RequestedEmergencyPace)
	{
		SnapshotAndSetInt(SavedIOSPreferredFrameRate, TEXT("ios.PreferredFrameRate"), RequestedEmergencyPace);
		if (SavedIOSPreferredFrameRate.bModified && IosPrefVar->GetInt() == RequestedEmergencyPace)
		{
			BaselineFramePace = EffectiveTarget;
			AppliedEmergencyFramePace = RequestedEmergencyPace;
			LastRequestedEmergencyPace = RequestedEmergencyPace;
			LastRejectedEmergencyPace = 0;
			bModifiedFramePace = true;
			NotifyFramePaceOverrideIfChanged();
			return GetEffectiveFramePace();
		}
		RestoreSlot(SavedIOSPreferredFrameRate);
	}

	bModifiedFramePace = false;
	BaselineFramePace = 0;
	AppliedEmergencyFramePace = 0;
	LastRequestedEmergencyPace = 0;
	NotifyFramePaceOverrideIfChanged();
	return GetEffectiveFramePace();

#else
	// Desktop (macOS / Windows / Linux): drive t.MaxFPS cleanly via ECVF_SetByGameOverride + ECVF_SetByTemp.
	IConsoleVariable* MaxFpsVar = SavedMaxFPS.CVar
		? SavedMaxFPS.CVar
		: IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"));
	if (!MaxFpsVar)
	{
		return GetEffectiveFramePace();
	}

	const uint32 CurrentSetBy = MaxFpsVar->GetFlags() & ECVF_SetByMask;
	if ((!SavedMaxFPS.bModified && CurrentSetBy > ECVF_SetByGameOverride)
		|| (SavedMaxFPS.bModified && CurrentSetBy >= ECVF_SetByConsole))
	{
		return GetEffectiveFramePace();
	}

	const bool bHadActiveOverride = SavedMaxFPS.bModified;
	const int32 PrevEmergencyApplied = AppliedEmergencyFramePace;
	if (bHadActiveOverride)
	{
		RestoreSlot(SavedMaxFPS);
		if ((MaxFpsVar->GetFlags() & ECVF_SetByMask) > ECVF_SetByGameOverride)
		{
			// Underlying priority (e.g. ConsoleVariables.ini / Hotfix / Preview) outranks GameOverride;
			// preserve the existing Emergency clamp cleanly instead of dropping protection.
			if (bEmergencyClampActive && PrevEmergencyApplied > 0)
			{
				SnapshotAndSetFloat(SavedMaxFPS, TEXT("t.MaxFPS"), static_cast<float>(PrevEmergencyApplied));
				if (SavedMaxFPS.bModified && FMath::RoundToInt(MaxFpsVar->GetFloat()) != PrevEmergencyApplied)
				{
					RestoreSlot(SavedMaxFPS);
				}
			}
			if (!SavedMaxFPS.bModified)
			{
				bModifiedFramePace = false;
				BaselineFramePace = 0;
				AppliedEmergencyFramePace = 0;
				LastRequestedEmergencyPace = 0;
				LastRejectedEmergencyPace = 0;
				NotifyFramePaceOverrideIfChanged();
			}
			return GetEffectiveFramePace();
		}
	}

	if (!bEmergencyClampActive || (TargetFramePace > 0 && TargetFramePace <= RequestedEmergencyPace))
	{
		MaxFpsVar->Set(static_cast<float>(TargetFramePace), ECVF_SetByGameOverride);
		bModifiedFramePace = false;
		BaselineFramePace = 0;
		AppliedEmergencyFramePace = 0;
		LastRequestedEmergencyPace = 0;
		LastRejectedEmergencyPace = 0;
		NotifyFramePaceOverrideIfChanged();
		return GetEffectiveFramePace();
	}

	// Emergency active and player selected TargetFramePace == 0 (uncapped) or > RequestedEmergencyPace:
	// Update underlying GameOverride baseline and enforce ECVF_SetByTemp cap until cooldown.
	MaxFpsVar->Set(static_cast<float>(TargetFramePace), ECVF_SetByGameOverride);
	const int32 EffectiveBaseline = GetMaxFPSCVarRoundedInt();
	const int32 LiveEffective = GetEffectiveFramePace();
	if (LiveEffective == 0 || LiveEffective > RequestedEmergencyPace)
	{
		SnapshotAndSetFloat(SavedMaxFPS, TEXT("t.MaxFPS"), static_cast<float>(RequestedEmergencyPace));
		if (SavedMaxFPS.bModified && FMath::RoundToInt(MaxFpsVar->GetFloat()) == RequestedEmergencyPace)
		{
			BaselineFramePace = EffectiveBaseline;
			AppliedEmergencyFramePace = RequestedEmergencyPace;
			LastRequestedEmergencyPace = RequestedEmergencyPace;
			LastRejectedEmergencyPace = 0;
			bModifiedFramePace = true;
			NotifyFramePaceOverrideIfChanged();
			return GetEffectiveFramePace();
		}
		RestoreSlot(SavedMaxFPS);
	}
	bModifiedFramePace = false;
	BaselineFramePace = 0;
	AppliedEmergencyFramePace = 0;
	LastRequestedEmergencyPace = 0;
	NotifyFramePaceOverrideIfChanged();
	return GetEffectiveFramePace();
#endif
#else
	(void)TargetFramePace;
	return 0;
#endif
}

void FAdaptiveThermalGovernor::NotifyFramePaceOverrideIfChanged()
{
	if (bDeferFramePaceOverrideBroadcast)
	{
		bFramePaceMutatedDuringDefer = true;
		return;
	}
	if (bIsBroadcastingFramePaceOverride)
	{
		return;
	}

	bIsBroadcastingFramePaceOverride = true;
	constexpr int32 MaxBroadcastPasses = 8;
	int32 Pass = 0;
	for (; Pass < MaxBroadcastPasses; ++Pass)
	{
		const bool bNowReduced = bModifiedFramePace;
		const int32 NowBaseline = bModifiedFramePace ? BaselineFramePace : 0;
		const int32 NowEmergency = bModifiedFramePace ? AppliedEmergencyFramePace : 0;
		const bool bForceDeferredSync = (Pass == 0) && bFramePaceMutatedDuringDefer;
		bFramePaceMutatedDuringDefer = false;

		if (!bForceDeferredSync
			&& bNowReduced == bLastNotifiedFramePaceReduced
			&& NowBaseline == LastNotifiedBaselineFramePace
			&& NowEmergency == LastNotifiedEmergencyFramePace)
		{
			break;
		}

		bLastNotifiedFramePaceReduced = bNowReduced;
		LastNotifiedBaselineFramePace = NowBaseline;
		LastNotifiedEmergencyFramePace = NowEmergency;
		OnFramePaceOverrideChanged.Broadcast(bNowReduced, NowBaseline, NowEmergency);
	}
	if (Pass == MaxBroadcastPasses)
	{
		const bool bFinalReduced = bModifiedFramePace;
		const int32 FinalBaseline = bModifiedFramePace ? BaselineFramePace : 0;
		const int32 FinalEmergency = bModifiedFramePace ? AppliedEmergencyFramePace : 0;
		if (bFinalReduced != bLastNotifiedFramePaceReduced
			|| FinalBaseline != LastNotifiedBaselineFramePace
			|| FinalEmergency != LastNotifiedEmergencyFramePace)
		{
			UE_LOG(LogThermalGovernor, Warning, TEXT("ThermalGovernor: OnFramePaceOverrideChanged hit %d-pass re-entrancy cap; resyncing cache to live state."), MaxBroadcastPasses);
			bLastNotifiedFramePaceReduced = bFinalReduced;
			LastNotifiedBaselineFramePace = FinalBaseline;
			LastNotifiedEmergencyFramePace = FinalEmergency;
		}
	}
	bIsBroadcastingFramePaceOverride = false;
}

void FAdaptiveThermalGovernor::RestoreFramePaceActuator()
{
#if WITH_APPLICATION_CORE
	LastRejectedEmergencyPace = 0;
#if PLATFORM_ANDROID
	if (bModifiedFramePace)
	{
		const int32 LivePace = FPlatformRHIFramePacer::GetFramePace();
		// Only restore BaselineFramePace if nothing external overrode the platform pace behind our back.
		if (BaselineFramePace > 0 && LivePace == AppliedEmergencyFramePace)
		{
			int32 RestorePace = 0;
			if (IsAndroidFramePaceSupported(BaselineFramePace))
			{
				RestorePace = BaselineFramePace;
			}
			else
			{
				// Display refresh capability shrunk while hot (e.g. foldable closed / Battery Saver dropped 120Hz -> 60Hz).
				// Pick highest supported fallback below BaselineFramePace rather than passing unsupported pace (which zeroes InternalFramePace).
				static constexpr int32 FallbackPaces[] = { 90, 60, 45 };
				for (int32 Candidate : FallbackPaces)
				{
					if (Candidate < BaselineFramePace && Candidate > AppliedEmergencyFramePace && IsAndroidFramePaceSupported(Candidate))
					{
						RestorePace = Candidate;
						break;
					}
				}
			}

			if (RestorePace > 0)
			{
				FPlatformRHIFramePacer::SetFramePace(RestorePace);
				// On 90Hz/120Hz/45Hz baselines, SetFramePaceToSyncInterval(RestorePace) leaves stale rhi.SyncInterval=2
				// because generic MaxRefreshRate=60 isn't divisible by RestorePace. Restore original SyncInterval cleanly.
				if (bSavedAndroidSyncInterval && (60 % RestorePace) != 0)
				{
					if (IConsoleVariable* SyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("rhi.SyncInterval")))
					{
						if ((SyncVar->GetFlags() & ECVF_SetByMask) < ECVF_SetByConsole)
						{
							SyncVar->Set(SavedAndroidSyncInterval, ECVF_SetByCode);
						}
					}
				}
			}
		}
		bModifiedFramePace = false;
		BaselineFramePace = 0;
		AppliedEmergencyFramePace = 0;
		LastRequestedEmergencyPace = 0;
		bSavedAndroidSyncInterval = false;
		SavedAndroidSyncInterval = 0;
	}
#elif PLATFORM_IOS
	RestoreSlot(SavedIOSPreferredFrameRate);
	bModifiedFramePace = false;
	BaselineFramePace = 0;
	AppliedEmergencyFramePace = 0;
	LastRequestedEmergencyPace = 0;
#else
	RestoreSlot(SavedMaxFPS);
	bModifiedFramePace = false;
	BaselineFramePace = 0;
	AppliedEmergencyFramePace = 0;
	LastRequestedEmergencyPace = 0;
#endif
#endif
}

namespace
{
	static const FName GThermalGovernorCVarTag(TEXT("AdaptiveThermalGovernor"));
}

void FAdaptiveThermalGovernor::SnapshotAndSetFloat(FSavedCVar& Slot, const TCHAR* Name, float NewValue)
{
	if (!Slot.CVar)
	{
		Slot.CVar = IConsoleManager::Get().FindConsoleVariable(Name);
	}
	if (!Slot.CVar)
	{
		return;
	}

	// Never override explicit command-line, code, or console overrides set by users/developers
	const uint32 CurrentSetBy = Slot.CVar->GetFlags() & ECVF_SetByMask;
	if (!Slot.bModified && CurrentSetBy >= ECVF_SetByCommandline)
	{
		return;
	}
	if (Slot.bModified && CurrentSetBy >= ECVF_SetByConsole)
	{
		return;
	}

	if (!Slot.bModified)
	{
		Slot.BaselineFloat = Slot.CVar->GetFloat();
		Slot.bModified = true;
	}
	else if (FMath::IsNearlyEqual(Slot.LastAppliedFloat, NewValue, 1e-4f))
	{
		return;
	}

	// Layer cleanly using ECVF_SetByTemp with a dedicated tag so Unset() restores the exact underlying
	// value, priority, tag history, and any intervening scalability/settings changes without SETBY_ERROR.
	Slot.CVar->Set(NewValue, static_cast<EConsoleVariableFlags>(ECVF_SetByTemp | ECVF_Set_ReplaceExistingTag), GThermalGovernorCVarTag);
	Slot.LastAppliedFloat = NewValue;
}

void FAdaptiveThermalGovernor::SnapshotAndSetInt(FSavedCVar& Slot, const TCHAR* Name, int32 NewValue)
{
	if (!Slot.CVar)
	{
		Slot.CVar = IConsoleManager::Get().FindConsoleVariable(Name);
	}
	if (!Slot.CVar)
	{
		return;
	}

	const uint32 CurrentSetBy = Slot.CVar->GetFlags() & ECVF_SetByMask;
	if (!Slot.bModified && CurrentSetBy >= ECVF_SetByCommandline)
	{
		return;
	}
	if (Slot.bModified && CurrentSetBy >= ECVF_SetByConsole)
	{
		return;
	}

	if (!Slot.bModified)
	{
		Slot.BaselineInt = Slot.CVar->GetInt();
		Slot.bModified = true;
	}
	else if (Slot.LastAppliedInt == NewValue)
	{
		return;
	}

	Slot.CVar->Set(NewValue, static_cast<EConsoleVariableFlags>(ECVF_SetByTemp | ECVF_Set_ReplaceExistingTag), GThermalGovernorCVarTag);
	Slot.LastAppliedInt = NewValue;
}

void FAdaptiveThermalGovernor::RestoreSlot(FSavedCVar& Slot)
{
	if (Slot.bModified && Slot.CVar)
	{
		Slot.CVar->Unset(ECVF_SetByTemp, GThermalGovernorCVarTag);
	}
	Slot.bModified = false;
}

void FAdaptiveThermalGovernor::RestoreAllActuators()
{
	RestoreSlot(SavedDrsThrottlingMaxSP);
	RestoreSlot(SavedWorkerSpinCycles);
	RestoreSlot(SavedLumenUpdateInterval);
	const bool bWasApplePowerEff = SavedApplePowerEfficientQoS.bModified;
	RestoreSlot(SavedApplePowerEfficientQoS);
#if PLATFORM_MAC || PLATFORM_IOS
	if (bWasApplePowerEff && GIsThreadedRendering)
	{
		ENQUEUE_RENDER_COMMAND(RestoreAppleRenderThreadQoS)([](FRHICommandListImmediate&)
		{
			FPlatformProcess::SetupRenderThread();
		});
	}
#else
	(void)bWasApplePowerEff;
#endif
	RestoreSlot(SavedVRSEnable);
	RestoreSlot(SavedVRSContrastAdaptiveShading);

#if PLATFORM_ANDROID
	if (bAppliedAdpfPowerEfficiency)
	{
		FAndroidPlatformPerformanceHint::SetPreferPowerEfficiency(false);
		bAppliedAdpfPowerEfficiency = false;
	}
#endif

	RestoreFramePaceActuator();
}

void FAdaptiveThermalGovernor::ApplyLevel(EThermalGovernorLevel NewLevel)
{
	if (NewLevel == EThermalGovernorLevel::Nominal)
	{
		RestoreAllActuators();
		return;
	}

	// 1. Dynamic Resolution throttling ceiling (zero render-target reallocation)
	float TargetMaxSP = 0.0f;
	if (NewLevel == EThermalGovernorLevel::EarlyHeadroom)
	{
		TargetMaxSP = CVarThermalGovernorEarlyMaxSP.GetValueOnGameThread();
	}
	else if (NewLevel == EThermalGovernorLevel::PreCliff)
	{
		TargetMaxSP = CVarThermalGovernorPreCliffMaxSP.GetValueOnGameThread();
	}
	else
	{
		TargetMaxSP = CVarThermalGovernorEmergencyMaxSP.GetValueOnGameThread();
	}

	if (TargetMaxSP > 0.0f)
	{
		IConsoleVariable* DrsThrottleVar = SavedDrsThrottlingMaxSP.CVar
			? SavedDrsThrottlingMaxSP.CVar
			: IConsoleManager::Get().FindConsoleVariable(TEXT("r.DynamicRes.ThrottlingMaxScreenPercentage"));
		const float ExistingCeiling = SavedDrsThrottlingMaxSP.bModified
			? SavedDrsThrottlingMaxSP.BaselineFloat
			: (DrsThrottleVar ? DrsThrottleVar->GetFloat() : 0.0f);
		// Never raise a tighter pre-existing throttling ceiling
		const float EffectiveMaxSP = (ExistingCeiling > 0.0f) ? FMath::Min(ExistingCeiling, TargetMaxSP) : TargetMaxSP;
		SnapshotAndSetFloat(SavedDrsThrottlingMaxSP, TEXT("r.DynamicRes.ThrottlingMaxScreenPercentage"), EffectiveMaxSP);
	}
	else
	{
		RestoreSlot(SavedDrsThrottlingMaxSP);
	}

	// 2. Eliminate CPU worker busy-spin under any thermal pressure (Level 1+)
	SnapshotAndSetInt(SavedWorkerSpinCycles, TEXT("TaskGraph.WorkerSpinCycles"), 0);

	// 2b. Engage hardware Contrast-Adaptive VRS under thermal pressure (Level 1+) when supported by GPU & renderer.
	// Exclude ES3.1 mobile forward platforms (where ContrastAdaptiveImageGenerator rejects IsMobilePlatform) so we
	// never flip r.VRS.Enable=1 and trigger a needless static-mesh update hitch.
	const bool bCanUseHardwareCASVRS =
		(CVarThermalGovernorEnableVRSOnThermal.GetValueOnGameThread() != 0)
		&& !IsMobilePlatform(GMaxRHIShaderPlatform)
		&& GRHISupportsAttachmentVariableRateShading
		&& (GRHIVariableRateShadingImageDataType == VRSImage_Palette)
		&& (GRHIVariableRateShadingImageTileMinWidth == GRHIVariableRateShadingImageTileMinHeight)
		&& (GRHIVariableRateShadingImageTileMinWidth == 8 || GRHIVariableRateShadingImageTileMinWidth == 16);
	if (bCanUseHardwareCASVRS)
	{
		SnapshotAndSetInt(SavedVRSEnable, TEXT("r.VRS.Enable"), 1);
		SnapshotAndSetInt(SavedVRSContrastAdaptiveShading, TEXT("r.VRS.ContrastAdaptiveShading"), 1);
	}
	else
	{
		RestoreSlot(SavedVRSEnable);
		RestoreSlot(SavedVRSContrastAdaptiveShading);
	}

	// 3. Widen Lumen Surface Cache update stride if Lumen CVar is present
	int32 TargetLumenInterval = 0;
	if (NewLevel == EThermalGovernorLevel::EarlyHeadroom)
	{
		TargetLumenInterval = CVarThermalGovernorEarlyLumenInterval.GetValueOnGameThread();
	}
	else if (NewLevel == EThermalGovernorLevel::PreCliff)
	{
		TargetLumenInterval = CVarThermalGovernorPreCliffLumenInterval.GetValueOnGameThread();
	}
	else
	{
		TargetLumenInterval = CVarThermalGovernorEmergencyLumenInterval.GetValueOnGameThread();
	}

	if (TargetLumenInterval > 1)
	{
		IConsoleVariable* LumenVar = SavedLumenUpdateInterval.CVar
			? SavedLumenUpdateInterval.CVar
			: IConsoleManager::Get().FindConsoleVariable(TEXT("r.LumenScene.Lighting.UpdateInterval"));
		const int32 BaselineInterval = SavedLumenUpdateInterval.bModified
			? SavedLumenUpdateInterval.BaselineInt
			: (LumenVar ? LumenVar->GetInt() : 1);
		SnapshotAndSetInt(SavedLumenUpdateInterval, TEXT("r.LumenScene.Lighting.UpdateInterval"), FMath::Max(BaselineInterval, TargetLumenInterval));
	}
	else
	{
		RestoreSlot(SavedLumenUpdateInterval);
	}

	// 4. OS scheduler efficiency hints (Android API 35 ADPF at Level 2+, Apple QoS at Level 3)
	const bool bAllowPowerEff = (CVarThermalGovernorAllowPowerEfficientThreads.GetValueOnGameThread() != 0);
#if PLATFORM_ANDROID
	const bool bWantAdpfPowerEff = bAllowPowerEff && (static_cast<uint8>(NewLevel) >= static_cast<uint8>(EThermalGovernorLevel::PreCliff));
	if (bWantAdpfPowerEff != bAppliedAdpfPowerEfficiency)
	{
		FAndroidPlatformPerformanceHint::SetPreferPowerEfficiency(bWantAdpfPowerEff);
		bAppliedAdpfPowerEfficiency = bWantAdpfPowerEff;
	}
#endif

	const bool bPrevApplePowerEff = SavedApplePowerEfficientQoS.bModified;
	if (bAllowPowerEff && NewLevel == EThermalGovernorLevel::Emergency)
	{
		SnapshotAndSetInt(SavedApplePowerEfficientQoS, TEXT("r.AppleSilicon.PowerEfficientQoS"), 1);
	}
	else
	{
		RestoreSlot(SavedApplePowerEfficientQoS);
	}
#if PLATFORM_MAC || PLATFORM_IOS
	if (SavedApplePowerEfficientQoS.bModified != bPrevApplePowerEff && GIsThreadedRendering)
	{
		ENQUEUE_RENDER_COMMAND(UpdateAppleRenderThreadQoS)([](FRHICommandListImmediate&)
		{
			FPlatformProcess::SetupRenderThread();
		});
	}
#else
	(void)bPrevApplePowerEff;
#endif

	// 5. Smooth emergency frame-pace step-down (Level 3 only, platform-truthful actuator)
#if WITH_APPLICATION_CORE
	if (NewLevel == EThermalGovernorLevel::Emergency && CVarThermalGovernorAllowFramePaceStepDown.GetValueOnGameThread() != 0)
	{
		const int32 RequestedEmergencyPace = FMath::Clamp(CVarThermalGovernorEmergencyFramePace.GetValueOnGameThread(), 20, 60);

#if PLATFORM_ANDROID
		const int32 MaxFpsCap = GetMaxFPSCVarRoundedInt();
		if ((MaxFpsCap > 0 && MaxFpsCap <= RequestedEmergencyPace) || IsAndroidLegacySyncIntervalLockedByConsole())
		{
			if (bModifiedFramePace)
			{
				RestoreFramePaceActuator();
			}
		}
		else
		{
			const int32 LivePace = FPlatformRHIFramePacer::GetFramePace();
			if (!bModifiedFramePace)
			{
				if (LivePace > RequestedEmergencyPace && RequestedEmergencyPace != LastRejectedEmergencyPace)
				{
					if (IsAndroidFramePaceSupported(RequestedEmergencyPace))
					{
						if (!bSavedAndroidSyncInterval)
						{
							if (IConsoleVariable* SyncVar = IConsoleManager::Get().FindConsoleVariable(TEXT("rhi.SyncInterval")))
							{
								SavedAndroidSyncInterval = SyncVar->GetInt();
								bSavedAndroidSyncInterval = true;
							}
						}
						const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(RequestedEmergencyPace);
						const int32 ObservedPace = FPlatformRHIFramePacer::GetFramePace();
						if (AppliedPace > 0 && ObservedPace > 0 && ObservedPace < LivePace)
						{
							BaselineFramePace = LivePace;
							AppliedEmergencyFramePace = ObservedPace;
							LastRequestedEmergencyPace = RequestedEmergencyPace;
							LastRejectedEmergencyPace = 0;
							bModifiedFramePace = true;
						}
						else
						{
							LastRejectedEmergencyPace = RequestedEmergencyPace;
							bSavedAndroidSyncInterval = false;
							SavedAndroidSyncInterval = 0;
							if (ObservedPace != LivePace && LivePace > 0 && IsAndroidFramePaceSupported(LivePace))
							{
								FPlatformRHIFramePacer::SetFramePace(LivePace);
							}
						}
					}
					else
					{
						LastRejectedEmergencyPace = RequestedEmergencyPace;
					}
				}
			}
			else if (LivePace != AppliedEmergencyFramePace)
			{
				if (LivePace <= 0 || LivePace <= RequestedEmergencyPace)
				{
					bModifiedFramePace = false;
					BaselineFramePace = 0;
					AppliedEmergencyFramePace = 0;
					LastRequestedEmergencyPace = 0;
					LastRejectedEmergencyPace = 0;
					bSavedAndroidSyncInterval = false;
					SavedAndroidSyncInterval = 0;
				}
				else if (RequestedEmergencyPace != LastRejectedEmergencyPace && IsAndroidFramePaceSupported(RequestedEmergencyPace))
				{
					const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(RequestedEmergencyPace);
					const int32 ObservedPace = FPlatformRHIFramePacer::GetFramePace();
					if (AppliedPace > 0 && ObservedPace > 0 && ObservedPace < LivePace)
					{
						BaselineFramePace = LivePace;
						AppliedEmergencyFramePace = ObservedPace;
						LastRequestedEmergencyPace = RequestedEmergencyPace;
						LastRejectedEmergencyPace = 0;
						bModifiedFramePace = true;
					}
					else
					{
						LastRejectedEmergencyPace = RequestedEmergencyPace;
						if (ObservedPace != LivePace && IsAndroidFramePaceSupported(LivePace))
						{
							FPlatformRHIFramePacer::SetFramePace(LivePace);
						}
						bModifiedFramePace = false;
						BaselineFramePace = 0;
						AppliedEmergencyFramePace = 0;
						LastRequestedEmergencyPace = 0;
						bSavedAndroidSyncInterval = false;
						SavedAndroidSyncInterval = 0;
					}
				}
				else
				{
					if (RequestedEmergencyPace != LastRejectedEmergencyPace)
					{
						LastRejectedEmergencyPace = RequestedEmergencyPace;
					}
					bModifiedFramePace = false;
					BaselineFramePace = 0;
					AppliedEmergencyFramePace = 0;
					LastRequestedEmergencyPace = 0;
					bSavedAndroidSyncInterval = false;
					SavedAndroidSyncInterval = 0;
				}
			}
			else if (RequestedEmergencyPace != LastRequestedEmergencyPace)
			{
				if (RequestedEmergencyPace >= BaselineFramePace)
				{
					RestoreFramePaceActuator();
				}
				else if (RequestedEmergencyPace != LastRejectedEmergencyPace)
				{
					if (IsAndroidFramePaceSupported(RequestedEmergencyPace))
					{
						const int32 PrevApplied = AppliedEmergencyFramePace;
						const int32 AppliedPace = FPlatformRHIFramePacer::SetFramePace(RequestedEmergencyPace);
						const int32 ObservedPace = FPlatformRHIFramePacer::GetFramePace();
						if (AppliedPace > 0 && ObservedPace > 0 && ObservedPace < BaselineFramePace)
						{
							AppliedEmergencyFramePace = ObservedPace;
							LastRequestedEmergencyPace = RequestedEmergencyPace;
							LastRejectedEmergencyPace = 0;
						}
						else
						{
							LastRejectedEmergencyPace = RequestedEmergencyPace;
							if (ObservedPace != PrevApplied && PrevApplied > 0 && IsAndroidFramePaceSupported(PrevApplied))
							{
								FPlatformRHIFramePacer::SetFramePace(PrevApplied);
							}
						}
					}
					else
					{
						LastRejectedEmergencyPace = RequestedEmergencyPace;
					}
				}
			}
		}
#elif PLATFORM_IOS
		IConsoleVariable* IosPrefVar = SavedIOSPreferredFrameRate.CVar
			? SavedIOSPreferredFrameRate.CVar
			: IConsoleManager::Get().FindConsoleVariable(TEXT("ios.PreferredFrameRate"));
		const int32 MaxFpsCap = GetMaxFPSCVarRoundedInt();
		const bool bBlockedByMaxFPS = (MaxFpsCap > 0 && MaxFpsCap <= RequestedEmergencyPace);

		if (!IosPrefVar || !FIOSPlatformRHIFramePacer::IsEnabled() || bBlockedByMaxFPS)
		{
			if (bModifiedFramePace)
			{
				RestoreFramePaceActuator();
			}
		}
		else if (!bModifiedFramePace)
		{
			const int32 LivePace = GetIOSLiveFramePace();
			if (LivePace > RequestedEmergencyPace)
			{
				SnapshotAndSetInt(SavedIOSPreferredFrameRate, TEXT("ios.PreferredFrameRate"), RequestedEmergencyPace);
				if (SavedIOSPreferredFrameRate.bModified && IosPrefVar->GetInt() == RequestedEmergencyPace)
				{
					BaselineFramePace = LivePace;
					AppliedEmergencyFramePace = RequestedEmergencyPace;
					LastRequestedEmergencyPace = RequestedEmergencyPace;
					bModifiedFramePace = true;
				}
				else
				{
					RestoreSlot(SavedIOSPreferredFrameRate);
				}
			}
		}
		else
		{
			const uint32 CurrentSetBy = IosPrefVar->GetFlags() & ECVF_SetByMask;
			if (CurrentSetBy >= ECVF_SetByConsole || IosPrefVar->GetInt() != AppliedEmergencyFramePace)
			{
				RestoreFramePaceActuator();
			}
			else if (RequestedEmergencyPace != LastRequestedEmergencyPace)
			{
				if (RequestedEmergencyPace >= BaselineFramePace)
				{
					RestoreFramePaceActuator();
				}
				else
				{
					SnapshotAndSetInt(SavedIOSPreferredFrameRate, TEXT("ios.PreferredFrameRate"), RequestedEmergencyPace);
					if (SavedIOSPreferredFrameRate.bModified && IosPrefVar->GetInt() == RequestedEmergencyPace)
					{
						AppliedEmergencyFramePace = RequestedEmergencyPace;
						LastRequestedEmergencyPace = RequestedEmergencyPace;
					}
				}
			}
		}
#else
		// Desktop (macOS / Windows / Linux): cap via t.MaxFPS layered with ECVF_SetByTemp so it works
		// uniformly across Metal, D3D12, D3D11, Vulkan, VSync on/off, and arbitrary monitor refresh rates.
		IConsoleVariable* MaxFpsVar = SavedMaxFPS.CVar
			? SavedMaxFPS.CVar
			: IConsoleManager::Get().FindConsoleVariable(TEXT("t.MaxFPS"));
		if (!MaxFpsVar)
		{
			if (bModifiedFramePace)
			{
				RestoreFramePaceActuator();
			}
		}
		else if (!bModifiedFramePace)
		{
			const int32 LiveMaxFPS = GetMaxFPSCVarRoundedInt();
			const int32 LiveEffective = GetEffectiveFramePace();
			if (LiveEffective == 0 || LiveEffective > RequestedEmergencyPace)
			{
				SnapshotAndSetFloat(SavedMaxFPS, TEXT("t.MaxFPS"), static_cast<float>(RequestedEmergencyPace));
				if (SavedMaxFPS.bModified && FMath::RoundToInt(MaxFpsVar->GetFloat()) == RequestedEmergencyPace)
				{
					BaselineFramePace = LiveMaxFPS;
					AppliedEmergencyFramePace = RequestedEmergencyPace;
					LastRequestedEmergencyPace = RequestedEmergencyPace;
					bModifiedFramePace = true;
				}
				else
				{
					RestoreSlot(SavedMaxFPS);
				}
			}
		}
		else
		{
			const uint32 CurrentSetBy = MaxFpsVar->GetFlags() & ECVF_SetByMask;
			if (CurrentSetBy >= ECVF_SetByConsole || FMath::RoundToInt(MaxFpsVar->GetFloat()) != AppliedEmergencyFramePace)
			{
				RestoreFramePaceActuator();
			}
			else if (RequestedEmergencyPace != LastRequestedEmergencyPace)
			{
				if (BaselineFramePace > 0 && RequestedEmergencyPace >= BaselineFramePace)
				{
					RestoreFramePaceActuator();
				}
				else
				{
					SnapshotAndSetFloat(SavedMaxFPS, TEXT("t.MaxFPS"), static_cast<float>(RequestedEmergencyPace));
					if (SavedMaxFPS.bModified && FMath::RoundToInt(MaxFpsVar->GetFloat()) == RequestedEmergencyPace)
					{
						AppliedEmergencyFramePace = RequestedEmergencyPace;
						LastRequestedEmergencyPace = RequestedEmergencyPace;
					}
				}
			}
		}
#endif
	}
	else if (bModifiedFramePace || LastRejectedEmergencyPace != 0)
	{
		RestoreFramePaceActuator();
	}
#endif
}
