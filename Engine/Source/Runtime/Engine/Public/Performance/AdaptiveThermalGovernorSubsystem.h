// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Performance/AdaptiveThermalGovernor.h"
#include "Subsystems/EngineSubsystem.h"
#include "AdaptiveThermalGovernorSubsystem.generated.h"

/**
 * Blueprint-exposed mirror of EThermalGovernorLevel.
 * Kept strictly 1:1 in sync with EThermalGovernorLevel via static_assert.
 */
UENUM(BlueprintType)
enum class EAdaptiveThermalLevel : uint8
{
	/** Cool / nominal — 100% baseline CVars and frame pacing untouched. */
	Nominal = 0       UMETA(DisplayName = "Nominal"),

	/** Early headroom warning — silent proactive GPU/CPU trimming (no FPS step-down). */
	EarlyHeadroom = 1 UMETA(DisplayName = "Early Headroom"),

	/** Approaching OS throttle cliff — stronger silent trimming and OS power-efficiency hints. */
	PreCliff = 2      UMETA(DisplayName = "Pre-Cliff"),

	/** Severe/critical thermal stress — may step down frame pace to avoid OS hard-throttle stutter. */
	Emergency = 3     UMETA(DisplayName = "Emergency")
};

static_assert(static_cast<uint8>(EAdaptiveThermalLevel::Nominal) == static_cast<uint8>(EThermalGovernorLevel::Nominal), "EAdaptiveThermalLevel::Nominal mismatch");
static_assert(static_cast<uint8>(EAdaptiveThermalLevel::EarlyHeadroom) == static_cast<uint8>(EThermalGovernorLevel::EarlyHeadroom), "EAdaptiveThermalLevel::EarlyHeadroom mismatch");
static_assert(static_cast<uint8>(EAdaptiveThermalLevel::PreCliff) == static_cast<uint8>(EThermalGovernorLevel::PreCliff), "EAdaptiveThermalLevel::PreCliff mismatch");
static_assert(static_cast<uint8>(EAdaptiveThermalLevel::Emergency) == static_cast<uint8>(EThermalGovernorLevel::Emergency), "EAdaptiveThermalLevel::Emergency mismatch");

/**
 * Coherent UI/Settings/telemetry snapshot of FAdaptiveThermalGovernor state.
 * Designed so UMG / CommonUI Settings screens and optional HUD badges can bind a single struct
 * without writing C++ glue or showing false thermal notices when frame pace was not actually reduced.
 */
USTRUCT(BlueprintType)
struct FAdaptiveThermalStatus
{
	GENERATED_BODY()

	/** Current hysteresis-filtered thermal mitigation level. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	EAdaptiveThermalLevel Level = EAdaptiveThermalLevel::Nominal;

	/** True when the governor is actively monitoring this session (false in Editor, Dedicated Server, XR, or when disabled). */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	bool bIsGovernorActive = false;

	/**
	 * True ONLY when the governor has actively stepped down display frame pace below the baseline
	 * (e.g. 60 -> 30 FPS in Emergency). False during silent L1/L2 trimming or when already running at/below emergency FPS.
	 */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	bool bIsFramePaceReduced = false;

	/** Saved pre-throttle target FPS when bIsFramePaceReduced is true (e.g. 60 or 120), or 0 if baseline was uncapped or not reduced. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	int32 BaselineFramePace = 0;

	/** Active reduced FPS cap enforced by the governor when bIsFramePaceReduced is true (e.g. 30); 0 otherwise. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	int32 ActiveEmergencyFramePace = 0;

	/** Current effective platform frame pace (FPS), or 0 if unpaced/unknown. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	int32 EffectiveFramePace = 0;

	/** Most recent normalized predictive thermal headroom (0.0 = cool, >= 1.0 = severe), or < 0 if unavailable. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	float HeadroomForecast = -1.0f;

	/** True when the OS reports Battery Saver, Android Battery GameMode, or discharging battery. */
	UPROPERTY(BlueprintReadOnly, Category = "Performance|Thermal")
	bool bBatteryMode = false;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(
	FOnAdaptiveThermalLevelChangedBP,
	EAdaptiveThermalLevel, OldLevel,
	EAdaptiveThermalLevel, NewLevel);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(
	FOnAdaptiveThermalStatusChangedBP,
	const FAdaptiveThermalStatus&, Status);

DECLARE_MULTICAST_DELEGATE_OneParam(
	FOnAdaptiveThermalStatusChangedNative,
	const FAdaptiveThermalStatus& /*Status*/);

/**
 * Lightweight Engine Subsystem exposing FAdaptiveThermalGovernor to Blueprints and UMG/CommonUI.
 *
 * The engine never renders unsolicited thermal popups; instead, games and Settings menus can bind
 * OnThermalStatusChanged or query GetThermalStatus() to surface passive, truthful indicators ONLY
 * when frame pace is actually reduced (bIsFramePaceReduced == true), or to drive game-specific load
 * shedding (crowds, VFX, AI tick rate) cleanly from Blueprints.
 */
UCLASS(BlueprintType, DisplayName = "Adaptive Thermal Governor Subsystem", MinimalAPI)
class UAdaptiveThermalGovernorSubsystem : public UEngineSubsystem
{
	GENERATED_BODY()

public:
	ENGINE_API virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	ENGINE_API virtual void Deinitialize() override;

	/** Fires on GameThread whenever the hysteresis-filtered thermal mitigation level changes. */
	UPROPERTY(BlueprintAssignable, Category = "Performance|Thermal")
	FOnAdaptiveThermalLevelChangedBP OnThermalLevelChanged;

	/**
	 * Fires on GameThread whenever the thermal level or frame-pace override state changes
	 * (deduplicated so a combined transition like PreCliff -> Emergency + 60->30 FPS fires once).
	 */
	UPROPERTY(BlueprintAssignable, Category = "Performance|Thermal")
	FOnAdaptiveThermalStatusChangedBP OnThermalStatusChanged;

	/** Native C++ counterpart to OnThermalStatusChanged (for non-UObject Slate/C++ listeners). */
	FOnAdaptiveThermalStatusChangedNative OnThermalStatusChangedNative;

	/** Returns a coherent snapshot of current thermal level, frame-pace override state, and headroom hints. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API FAdaptiveThermalStatus GetThermalStatus() const;

	/** Returns the current hysteresis-filtered thermal mitigation level. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API EAdaptiveThermalLevel GetCurrentLevel() const;

	/** Returns true ONLY when the governor has actively reduced display frame pace below the baseline target. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API bool IsFramePaceReduced() const;

	/** Returns the saved pre-throttle target FPS when IsFramePaceReduced() is true (e.g. 60), or 0 otherwise. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API int32 GetBaselineFramePace() const;

	/** Returns the active reduced FPS cap when IsFramePaceReduced() is true (e.g. 30), or 0 otherwise. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API int32 GetActiveEmergencyFramePace() const;

	/** Returns the effective platform frame pace currently running (FPS), or 0 if unpaced/unknown. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API int32 GetEffectiveFramePace() const;

	/** Returns true when the thermal governor is actively monitoring this session. */
	UFUNCTION(BlueprintPure, Category = "Performance|Thermal")
	ENGINE_API bool IsGovernorActive() const;

	/**
	 * Sets the player/game's desired target frame pace (FPS) without fighting thermal emergency protection.
	 * - When cool (or not thermally clamped), applies immediately.
	 * - When thermally clamped in Emergency:
	 *   - Choosing a target <= emergency cap (e.g. 30 FPS) applies immediately and releases the override so
	 *     cooldown will NOT snap back to the old higher FPS.
	 *   - Choosing a target > emergency cap (e.g. 60/120 FPS) saves it as the post-cooldown restore baseline
	 *     while keeping thermal protection active until the device cools.
	 * @return Effective frame pace currently running (FPS).
	 */
	UFUNCTION(BlueprintCallable, Category = "Performance|Thermal")
	ENGINE_API int32 SetTargetFramePace(int32 TargetFramePace);

private:
	void HandleLevelChanged(EThermalGovernorLevel OldLevel, EThermalGovernorLevel NewLevel);
	void HandleFramePaceOverrideChanged(bool bIsReduced, int32 BaselinePace, int32 EmergencyPace);
	void HandleActiveChanged(bool bIsActive);
	void BroadcastStatusIfChanged();

	FDelegateHandle LevelChangedHandle;
	FDelegateHandle FramePaceOverrideChangedHandle;
	FDelegateHandle ActiveChangedHandle;

	EAdaptiveThermalLevel LastBroadcastLevel = EAdaptiveThermalLevel::Nominal;
	bool bLastBroadcastGovernorActive = false;
	bool bLastBroadcastFramePaceReduced = false;
	int32 LastBroadcastBaselineFramePace = 0;
	int32 LastBroadcastEmergencyFramePace = 0;
	int32 LastBroadcastEffectiveFramePace = 0;
	bool bIsBroadcastingStatus = false;
};
