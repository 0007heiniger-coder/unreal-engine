// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "OpenXRMetaQuestAdaptiveScaler.h"

FOpenXRMetaQuestAdaptiveScaler::FOpenXRMetaQuestAdaptiveScaler()
{
	Reset(1.0f, 2);
}

void FOpenXRMetaQuestAdaptiveScaler::Reset(float InitialResolutionScale, int32 InitialFoveationLevel)
{
	CurrentResolutionScale = FMath::Clamp(InitialResolutionScale, 0.5f, 1.0f);
	CurrentFoveationLevel = FMath::Clamp(InitialFoveationLevel, 0, 3);
	SmoothedGPUTimeMs = 0.0f;
	bHasSample = false;
	FramesSinceLastChange = 0;
}

FOpenXRMetaQuestAdaptiveScaleStepResult FOpenXRMetaQuestAdaptiveScaler::Update(
	float SampledGPUTimeMs,
	float RefreshRateHz,
	const FOpenXRMetaQuestAdaptiveScaleConfig& Config)
{
	FOpenXRMetaQuestAdaptiveScaleStepResult Result;

	const float SafeRefreshRate = (RefreshRateHz >= 30.0f && RefreshRateHz <= 240.0f) ? RefreshRateHz : 90.0f;
	const float FramePeriodMs = 1000.0f / SafeRefreshRate;
	const float TargetBudgetFraction = FMath::Clamp(Config.TargetGPUBudgetFraction, 0.55f, 0.96f);
	const float HighThresholdMs = FramePeriodMs * TargetBudgetFraction;
	const float LowThresholdMs = HighThresholdMs * FMath::Clamp(Config.HeadroomScaleUpRatio, 0.5f, 0.95f);

	// xr.MobilePrimaryScalingMode=2 (RawOutput) only supports spatial upscaling <= 100% inside the allocated swapchain.
	const float MinScale = FMath::Clamp(Config.MinResolutionScale, 0.5f, 1.0f);
	const float MaxScale = FMath::Clamp(FMath::Max(MinScale, Config.MaxResolutionScale), MinScale, 1.0f);
	const int32 MinFov = FMath::Clamp(Config.MinFoveationLevel, 0, 3);
	const int32 MaxFov = FMath::Clamp(FMath::Max(MinFov, Config.MaxFoveationLevel), MinFov, 3);

	const float PrevScale = CurrentResolutionScale;
	const int32 PrevFov = CurrentFoveationLevel;

	// Ensure current state respects updated config bounds immediately.
	if (Config.bEnableDynamicResolution)
	{
		CurrentResolutionScale = FMath::Clamp(CurrentResolutionScale, MinScale, MaxScale);
	}
	if (Config.bEnableAdaptiveFoveation)
	{
		CurrentFoveationLevel = FMath::Clamp(CurrentFoveationLevel, MinFov, MaxFov);
	}

	if (SampledGPUTimeMs > 0.01f && FMath::IsFinite(SampledGPUTimeMs))
	{
		const float Alpha = FMath::Clamp(Config.SmoothingAlpha, 0.02f, 1.0f);
		if (!bHasSample)
		{
			SmoothedGPUTimeMs = SampledGPUTimeMs;
			bHasSample = true;
		}
		else
		{
			SmoothedGPUTimeMs = FMath::Lerp(SmoothedGPUTimeMs, SampledGPUTimeMs, Alpha);
		}

		++FramesSinceLastChange;

		if (SmoothedGPUTimeMs > HighThresholdMs)
		{
			const int32 DownCooldown = FMath::Max(1, Config.DownCooldownFrames);
			if (FramesSinceLastChange >= DownCooldown)
			{
				bool bAdjusted = false;

				// Prefer raising hardware FDM foveation before dropping resolution if we are still below max foveation
				// and the overload is mild; on severe overload (> 98% of frame period), step down resolution immediately too.
				const bool bSevereOverload = SmoothedGPUTimeMs > (FramePeriodMs * 0.98f);
				if (Config.bEnableAdaptiveFoveation && CurrentFoveationLevel < MaxFov)
				{
					CurrentFoveationLevel = FMath::Min(CurrentFoveationLevel + 1, MaxFov);
					bAdjusted = true;
				}

				if (Config.bEnableDynamicResolution && CurrentResolutionScale > MinScale && (!bAdjusted || bSevereOverload))
				{
					const float Delta = bSevereOverload ? (Config.StepDownDelta * 1.5f) : Config.StepDownDelta;
					CurrentResolutionScale = FMath::Max(MinScale, CurrentResolutionScale - FMath::Max(0.01f, Delta));
					bAdjusted = true;
				}

				if (bAdjusted)
				{
					FramesSinceLastChange = 0;
				}
			}
		}
		else if (SmoothedGPUTimeMs < LowThresholdMs)
		{
			const int32 UpCooldown = FMath::Max(1, Config.UpCooldownFrames);
			if (FramesSinceLastChange >= UpCooldown)
			{
				bool bAdjusted = false;

				// Restore resolution first (sharper center vision), then relax foveation once resolution has recovered.
				if (Config.bEnableDynamicResolution && CurrentResolutionScale < MaxScale)
				{
					CurrentResolutionScale = FMath::Min(MaxScale, CurrentResolutionScale + FMath::Max(0.005f, Config.StepUpDelta));
					bAdjusted = true;
				}
				else if (Config.bEnableAdaptiveFoveation && CurrentFoveationLevel > MinFov)
				{
					CurrentFoveationLevel = FMath::Max(MinFov, CurrentFoveationLevel - 1);
					bAdjusted = true;
				}

				if (bAdjusted)
				{
					FramesSinceLastChange = 0;
				}
			}
		}
	}

	Result.ResolutionScale = CurrentResolutionScale;
	Result.FoveationLevel = CurrentFoveationLevel;
	Result.SmoothedGPUTimeMs = SmoothedGPUTimeMs;
	Result.BudgetMs = HighThresholdMs;
	Result.bScaleChanged = !FMath::IsNearlyEqual(CurrentResolutionScale, PrevScale, 1e-4f);
	Result.bFoveationChanged = (CurrentFoveationLevel != PrevFov);
	return Result;
}
