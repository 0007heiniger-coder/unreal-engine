// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"

struct FOpenXRMetaQuestAdaptiveScaleConfig
{
	bool bEnableDynamicResolution = false;
	bool bEnableAdaptiveFoveation = true;

	float MinResolutionScale = 0.75f;
	float MaxResolutionScale = 1.0f;

	/** Fraction of the refresh-rate frame period used as target GPU ceiling (e.g. 0.85 -> 9.44ms at 90Hz). */
	float TargetGPUBudgetFraction = 0.85f;
	/** Lower headroom hysteresis band (fraction of TargetGPUBudgetFraction) below which scale can step up. */
	float HeadroomScaleUpRatio = 0.82f;

	/** EWMA alpha for GPU frame time smoothing. */
	float SmoothingAlpha = 0.20f;
	/** Step down / up resolution increments per adjustment. */
	float StepDownDelta = 0.05f;
	float StepUpDelta = 0.025f;

	/** Minimum frames between adjustments to avoid oscillation. */
	int32 DownCooldownFrames = 4;
	int32 UpCooldownFrames = 24;

	/** Foveation level bounds (0=None, 1=Low, 2=Medium, 3=High). */
	int32 MinFoveationLevel = 1;
	int32 MaxFoveationLevel = 3;
};

struct FOpenXRMetaQuestAdaptiveScaleStepResult
{
	float ResolutionScale = 1.0f;
	int32 FoveationLevel = 2;
	float SmoothedGPUTimeMs = 0.0f;
	float BudgetMs = 0.0f;
	bool bScaleChanged = false;
	bool bFoveationChanged = false;
};

/**
 * Deterministic GPU-frametime-driven Dynamic Resolution and Adaptive Foveation controller.
 * Designed for zero-reallocation OpenXR compositor sub-rect scaling (xr.MobilePrimaryScalingMode=2)
 * paired with Vulkan Fragment Density Map foveation (xr.OpenXRFBFoveationLevel).
 */
class OPENXRMETAQUEST_API FOpenXRMetaQuestAdaptiveScaler
{
public:
	FOpenXRMetaQuestAdaptiveScaler();

	void Reset(float InitialResolutionScale = 1.0f, int32 InitialFoveationLevel = 2);

	FOpenXRMetaQuestAdaptiveScaleStepResult Update(
		float SampledGPUTimeMs,
		float RefreshRateHz,
		const FOpenXRMetaQuestAdaptiveScaleConfig& Config);

	float GetCurrentResolutionScale() const { return CurrentResolutionScale; }
	int32 GetCurrentFoveationLevel() const { return CurrentFoveationLevel; }
	float GetSmoothedGPUTimeMs() const { return SmoothedGPUTimeMs; }

private:
	float CurrentResolutionScale = 1.0f;
	int32 CurrentFoveationLevel = 2;
	float SmoothedGPUTimeMs = 0.0f;
	bool bHasSample = false;
	int32 FramesSinceLastChange = 0;
};
