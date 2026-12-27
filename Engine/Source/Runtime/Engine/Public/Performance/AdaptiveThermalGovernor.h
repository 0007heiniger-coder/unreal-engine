// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Delegates/Delegate.h"
#include "GenericPlatform/GenericPlatformMisc.h"

/** Graduated proactive thermal mitigation level driven by FAdaptiveThermalGovernor. */
enum class EThermalGovernorLevel : uint8
{
	/** Cool / nominal — 100% baseline CVars and frame pacing untouched. */
	Nominal = 0,

	/** Early headroom warning — trim DRS ceiling, stop worker busy-spin, widen Lumen update stride. */
	EarlyHeadroom = 1,

	/** Approaching OS throttle cliff — further tighten DRS ceiling, Lumen stride, and efficiency hints. */
	PreCliff = 2,

	/** Severe/critical thermal stress — smoothly step frame-rate target down instead of stuttering under OS throttling. */
	Emergency = 3
};

/** Input telemetry snapshot evaluated by FAdaptiveThermalGovernorStateMachine. */
struct ENGINE_API FThermalGovernorSample
{
	/** Normalized predictive headroom (e.g. Android AThermal_getThermalHeadroom(10): 0.0=cool, 1.0=severe), or < 0 if unavailable. */
	float HeadroomForecast = -1.0f;

	/** OEM-calibrated or default thresholds corresponding to HeadroomForecast. */
	float ThresholdLight = 0.75f;
	float ThresholdModerate = 0.85f;
	float ThresholdSevere = 0.95f;

	/** Discrete OS thermal state (iOS/macOS NSProcessInfoThermalState or Android AThermalStatus). */
	EDeviceThermalState DeviceThermalState = EDeviceThermalState::Unsupported;

	/** True when the OS explicitly indicates Battery Saver / Android GameMode BATTERY. */
	bool bBatteryMode = false;

	/** Optional measured GPU frame duration and target budget in milliseconds for sustained-drift fallback. */
	float GpuFrameTimeMs = 0.0f;
	float TargetFrameBudgetMs = 0.0f;

	/**
	 * Optional non-zero wrapping identifier of the underlying OS headroom reading (monotonic over cache/worker lifetimes).
	 * Appended at the end of the struct to preserve positional aggregate initialization for existing callers.
	 * When non-zero, headroom-driven escalations require at least one fresh sample (a different HeadroomSampleId)
	 * before committing, preventing a single rate-limited cached OEM spike from double-firing across consecutive ticks.
	 * Leave at 0 when the source does not track sample generations (e.g. discrete-only platforms or synthetic unit tests).
	 */
	uint64 HeadroomSampleId = 0;
};

/** Tunable policy parameters for FAdaptiveThermalGovernorStateMachine. */
struct ENGINE_API FThermalGovernorConfig
{
	/** Seconds a higher thermal level must persist before escalating (Nominal -> Early/PreCliff). */
	double AttackSeconds = 3.0;

	/** Faster escalation timer when entering Emergency (Severe/Critical). */
	double EmergencyAttackSeconds = 1.0;

	/** Seconds conditions must remain safely below threshold before stepping down one level. */
	double CooldownSeconds = 15.0;

	/** Headroom deadband subtracted from thresholds during cooldown to prevent oscillation. */
	float HysteresisDeadband = 0.06f;

	/** Headroom threshold reduction applied when the user/OS selects Battery mode. */
	float BatteryModeHeadroomBias = 0.08f;

	/** Optional fallback for platforms without OS thermal APIs (Windows/Linux laptops). */
	bool bEnableGpuDriftFallback = false;

	/** Sustained GPU/budget ratio above which drift fallback enters EarlyHeadroom. */
	float GpuDriftRatioThreshold = 1.15f;

	/** Continuous seconds of over-budget GPU frames before drift fallback triggers. */
	double GpuDriftHoldSeconds = 12.0;
};

/**
 * Pure deterministic hysteresis state machine for thermal level selection.
 * Exposed publicly so automation tests can verify all transitions without OS/device mocks.
 */
class ENGINE_API FAdaptiveThermalGovernorStateMachine
{
public:
	void Reset();

	/** Advances the state machine using the provided sample and monotonic timestamp (seconds). */
	EThermalGovernorLevel Update(const FThermalGovernorSample& Sample, double NowSeconds, const FThermalGovernorConfig& Config);

	EThermalGovernorLevel GetCurrentLevel() const { return CurrentLevel; }
	EThermalGovernorLevel GetRawSampleLevel() const { return LastRawLevel; }

	/** Forces the internal level directly for automation tests without bypassing level tracking. */
	void SetLevelForTesting(EThermalGovernorLevel TargetLevel)
	{
		CurrentLevel = TargetLevel;
		LastRawLevel = TargetLevel;
		PendingHeadroomLevel = TargetLevel;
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

	/** Computes the instantaneous raw thermal level implied by Sample (without hysteresis). */
	static EThermalGovernorLevel EvaluateRawLevel(const FThermalGovernorSample& Sample, const FThermalGovernorConfig& Config);

private:
	/** Returns true if Sample is safely below the de-escalation boundary for CurrentLevel (including deadband). */
	static bool IsBelowCooldownBoundary(EThermalGovernorLevel Level, EThermalGovernorLevel EffectiveRawLevel, const FThermalGovernorSample& Sample, const FThermalGovernorConfig& Config);

	EThermalGovernorLevel CurrentLevel = EThermalGovernorLevel::Nominal;
	EThermalGovernorLevel LastRawLevel = EThermalGovernorLevel::Nominal;
	EThermalGovernorLevel PendingHeadroomLevel = EThermalGovernorLevel::Nominal;

	double DiscreteEscalationStartTimes[4] = { 0.0, 0.0, 0.0, 0.0 };
	bool bDiscreteEscalationActive[4] = { false, false, false, false };

	double HeadroomEscalationStartTimes[4] = { 0.0, 0.0, 0.0, 0.0 };
	bool bHeadroomEscalationActive[4] = { false, false, false, false };
	uint64 HeadroomEscalationStartSampleIds[4] = { 0, 0, 0, 0 };
	uint64 HeadroomEscalationStartUpdateSeqs[4] = { 0, 0, 0, 0 };
	bool bHeadroomEscalationConfirmed[4] = { false, false, false, false };

	double CooldownStartTime = 0.0;
	bool bCooldownActive = false;
	double GpuDriftStartTime = 0.0;
	bool bGpuDriftActive = false;

	double LastUpdateTimeSeconds = 0.0;
	bool bHasLastUpdateTime = false;
	uint64 UpdateSequence = 0;
};

DECLARE_MULTICAST_DELEGATE_TwoParams(FOnThermalGovernorLevelChanged, EThermalGovernorLevel /*OldLevel*/, EThermalGovernorLevel /*NewLevel*/);
DECLARE_MULTICAST_DELEGATE_ThreeParams(FOnThermalGovernorFramePaceOverrideChanged, bool /*bIsFramePaceReduced*/, int32 /*BaselineFramePace*/, int32 /*ActiveEmergencyFramePace*/);
DECLARE_MULTICAST_DELEGATE_OneParam(FOnThermalGovernorActiveChanged, bool /*bIsActive*/);

/**
 * Cross-platform proactive thermal & power governor.
 *
 * Bridges standard OS thermal APIs (Android native AThermalManager headroom/thresholds,
 * iOS/macOS NSProcessInfo.thermalState, and optional GPU drift fallback) to reversible
 * engine actuators (r.DynamicRes.ThrottlingMaxScreenPercentage, TaskGraph.WorkerSpinCycles,
 * r.LumenScene.Lighting.UpdateInterval, ADPF power-efficiency hint, and emergency frame pace)
 * so hardware stays below the OS hard-throttle cliff with 100% baseline parity when cool.
 */
class ENGINE_API FAdaptiveThermalGovernor
{
public:
	static FAdaptiveThermalGovernor& Get();

	/** Initializes delegates and GameManager loading state hooks. Call once after GEngine->Init(). */
	void Init();

	/** Restores all modified baseline CVars/frame-pace settings and unbinds delegates. */
	void Shutdown();

	/** Called once per frame on GameThread; internally rate-limited so steady-state overhead is negligible. */
	void Tick(float DeltaSeconds);

	/** Forces immediate restoration of all baseline CVars and resets state to Nominal. */
	void ResetToNominal();

	/** Applies a specific governor level directly (also used by automation tests to verify CVar snapshot/restore). */
	void ApplyLevelForTesting(EThermalGovernorLevel TargetLevel);

	EThermalGovernorLevel GetCurrentLevel() const { return StateMachine.GetCurrentLevel(); }
	const FThermalGovernorSample& GetLastSample() const { return LastSample; }
	bool IsActive() const { return bIsActive; }

	/**
	 * Returns true ONLY when the governor has actively reduced frame pace below the baseline
	 * (e.g. 60 -> 30 FPS or uncapped -> 30 FPS in Emergency). Returns false during silent L1/L2 trimming,
	 * when already capped at or below the emergency pace (including via t.MaxFPS or iOS FrameRateLock),
	 * when AllowFramePaceStepDown=0, or if the platform/console override prevented the step-down.
	 */
	bool IsFramePaceReduced() const { return bModifiedFramePace; }

	/**
	 * Returns the saved pre-throttle target FPS when IsFramePaceReduced() is true (e.g. 60 or 120),
	 * or 0 if the baseline was uncapped (desktop t.MaxFPS=0) or IsFramePaceReduced() is false.
	 */
	int32 GetBaselineFramePace() const { return bModifiedFramePace ? BaselineFramePace : 0; }

	/** Returns the active reduced FPS cap enforced by the governor when IsFramePaceReduced() is true (e.g. 30), or 0 otherwise. */
	int32 GetActiveEmergencyFramePace() const { return bModifiedFramePace ? AppliedEmergencyFramePace : 0; }

	/** Returns the effective frame pace currently running (FPS), or 0 if uncapped/unknown. */
	int32 GetEffectiveFramePace() const;

	/**
	 * Sets the player/game's desired target frame pace (FPS) in a thermal-governor-aware way.
	 * Must be called on the GameThread (no-op on Dedicated Servers).
	 * - Android: drives FAndroidPlatformRHIFramePacer (positive supported rates only).
	 * - iOS: drives ios.PreferredFrameRate (positive rates only; CADisplayLink 60Hz/120Hz ProMotion).
	 * - Desktop (macOS/Windows/Linux): drives t.MaxFPS via ECVF_SetByGameOverride (0 = uncapped, or positive FPS).
	 * - When in Emergency with AllowFramePaceStepDown != 0:
	 *   - If TargetFramePace > 0 and <= emergency cap (e.g. player switches Settings 60 -> 30 FPS), applies
	 *     immediately and clears the thermal override so cooldown never overwrites the player's explicit choice.
	 *   - If TargetFramePace > emergency cap (or 0=uncapped on Desktop), updates the saved post-cooldown
	 *     baseline while keeping thermal protection active until cooldown.
	 * @return The effective frame pace currently running (FPS).
	 */
	int32 SetTargetFramePace(int32 TargetFramePace);

	/** Returns human-readable name for a governor level. */
	static const TCHAR* LexToString(EThermalGovernorLevel Level);

	/**
	 * Pure deterministic converter from Linux sysfs millidegree-Celsius sensor readings
	 * into normalized [0.0, 1.0+] thermal headroom forecast (returns -1.0f if invalid).
	 */
	static float ComputeThermalHeadroomFromMilliC(int32 CurrentMilliC, int32 TripMilliC, int32 AmbientBaselineMilliC = 45000);

	/** Returns true if a Linux /sys/class/thermal/thermal_zoneN/type string represents a CPU/GPU/SoC package sensor. */
	static bool IsEligibleLinuxThermalZoneType(const FString& ZoneType);

	/** Returns true if a Linux /sys/class/power_supply/<name> entry represents a system battery (excluding wireless peripherals). */
	static bool IsSystemBatteryPowerSupply(const FString& SupplyType, const FString& Scope);

	/**
	 * Pure deterministic interpreter for Win32 SYSTEM_POWER_STATUS fields.
	 * Returns true ONLY when actively discharging on battery (ACLineStatus == 0) or Windows Battery Saver is on (SystemStatusFlag & 1).
	 * Plugged-in laptops/handhelds on AC power with a charging battery (ACLineStatus == 1, SystemStatusFlag == 0) return false.
	 */
	static bool IsWindowsOnBatteryOrSaver(uint8 ACLineStatus, uint8 SystemStatusFlag);

	/** Fires on GameThread whenever the active thermal level changes. */
	FOnThermalGovernorLevelChanged OnLevelChanged;

	/**
	 * Fires on GameThread whenever the active frame-pace override state changes
	 * (IsFramePaceReduced, BaselineFramePace, or ActiveEmergencyFramePace).
	 * Always fires after OnLevelChanged when both change on the same transition, and also fires
	 * independently when SetTargetFramePace() or live CVar changes alter the override in-place.
	 */
	FOnThermalGovernorFramePaceOverrideChanged OnFramePaceOverrideChanged;

	/** Fires on GameThread whenever IsActive() changes (e.g. session becomes governed, disabled, or XR attaches). */
	FOnThermalGovernorActiveChanged OnActiveChanged;

private:
	FAdaptiveThermalGovernor() = default;

	bool ShouldGovernCurrentSession() const;
	FThermalGovernorSample CollectSample() const;
	FThermalGovernorConfig ReadConfig() const;
	void ApplyLevel(EThermalGovernorLevel NewLevel);
	void RestoreAllActuators();
	void RestoreFramePaceActuator();
	void BroadcastLevelChangeWithDeferredOverride(EThermalGovernorLevel OldLevel, EThermalGovernorLevel NewLevel);
	void NotifyFramePaceOverrideIfChanged();
	void SetActiveInternal(bool bNewActive, bool bAllowBroadcast);

	struct FSavedCVar
	{
		IConsoleVariable* CVar = nullptr;
		float BaselineFloat = 0.0f;
		int32 BaselineInt = 0;
		float LastAppliedFloat = 0.0f;
		int32 LastAppliedInt = 0;
		bool bModified = false;
	};

	void SnapshotAndSetFloat(FSavedCVar& Slot, const TCHAR* Name, float NewValue);
	void SnapshotAndSetInt(FSavedCVar& Slot, const TCHAR* Name, int32 NewValue);
	void RestoreSlot(FSavedCVar& Slot);

	FAdaptiveThermalGovernorStateMachine StateMachine;
	FThermalGovernorSample LastSample;

	FSavedCVar SavedDrsThrottlingMaxSP;
	FSavedCVar SavedWorkerSpinCycles;
	FSavedCVar SavedLumenUpdateInterval;
	FSavedCVar SavedApplePowerEfficientQoS;
	FSavedCVar SavedVRSEnable;
	FSavedCVar SavedVRSContrastAdaptiveShading;
	FSavedCVar SavedMaxFPS;
	FSavedCVar SavedIOSPreferredFrameRate;

	int32 BaselineFramePace = 0;
	int32 AppliedEmergencyFramePace = 0;
	int32 LastRequestedEmergencyPace = 0;
	int32 LastRejectedEmergencyPace = 0;
	int32 SavedAndroidSyncInterval = 0;
	bool bSavedAndroidSyncInterval = false;
	bool bModifiedFramePace = false;
	bool bAppliedAdpfPowerEfficiency = false;

	bool bLastNotifiedFramePaceReduced = false;
	int32 LastNotifiedBaselineFramePace = 0;
	int32 LastNotifiedEmergencyFramePace = 0;
	bool bDeferFramePaceOverrideBroadcast = false;
	bool bFramePaceMutatedDuringDefer = false;
	bool bIsBroadcastingFramePaceOverride = false;

	bool bInitialized = false;
	bool bIsActive = false;
	bool bFirstGameplayFrameSignaled = false;
	double LastPollTimeSeconds = -1.0;

	FDelegateHandle PreLoadMapHandle;
	FDelegateHandle PostLoadMapHandle;
};
