// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "OpenXRMetaQuestBlueprintLibrary.h"
#include "IOpenXRMetaQuestModule.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(OpenXRMetaQuestBlueprintLibrary)

FOpenXRMetaQuestCapabilities UOpenXRMetaQuestBlueprintLibrary::GetCapabilities()
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().GetCapabilities() : FOpenXRMetaQuestCapabilities();
}

TArray<float> UOpenXRMetaQuestBlueprintLibrary::GetSupportedDisplayRefreshRates()
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().GetSupportedDisplayRefreshRates() : TArray<float>();
}

float UOpenXRMetaQuestBlueprintLibrary::GetDisplayRefreshRate()
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().GetDisplayRefreshRate() : 0.0f;
}

bool UOpenXRMetaQuestBlueprintLibrary::RequestDisplayRefreshRate(float RefreshRateHz)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().RequestDisplayRefreshRate(RefreshRateHz);
}

bool UOpenXRMetaQuestBlueprintLibrary::SetPerformanceLevel(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestPerfLevel Level)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetPerformanceLevel(Domain, Level);
}

bool UOpenXRMetaQuestBlueprintLibrary::GetThermalTrend(
	EOpenXRMetaQuestPerfDomain Domain,
	EOpenXRMetaQuestThermalNotificationLevel& OutNotificationLevel,
	float& OutTempHeadroom,
	float& OutTempSlope)
{
	if (!IOpenXRMetaQuestModule::IsAvailable())
	{
		OutNotificationLevel = EOpenXRMetaQuestThermalNotificationLevel::Normal;
		OutTempHeadroom = 0.0f;
		OutTempSlope = 0.0f;
		return false;
	}
	return IOpenXRMetaQuestModule::Get().GetThermalTrend(Domain, OutNotificationLevel, OutTempHeadroom, OutTempSlope);
}

TArray<EOpenXRMetaQuestColorSpace> UOpenXRMetaQuestBlueprintLibrary::GetSupportedColorSpaces()
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().GetSupportedColorSpaces() : TArray<EOpenXRMetaQuestColorSpace>();
}

bool UOpenXRMetaQuestBlueprintLibrary::SetColorSpace(EOpenXRMetaQuestColorSpace ColorSpace)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetColorSpace(ColorSpace);
}

bool UOpenXRMetaQuestBlueprintLibrary::StartPassthrough(EOpenXRMetaQuestPassthroughPlacement Placement)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().StartPassthrough(Placement);
}

bool UOpenXRMetaQuestBlueprintLibrary::StopPassthrough()
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().StopPassthrough();
}

bool UOpenXRMetaQuestBlueprintLibrary::IsPassthroughActive()
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().IsPassthroughActive();
}

bool UOpenXRMetaQuestBlueprintLibrary::SetPassthroughPlacement(EOpenXRMetaQuestPassthroughPlacement Placement)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetPassthroughPlacement(Placement);
}

bool UOpenXRMetaQuestBlueprintLibrary::SetPassthroughStyle(const FOpenXRMetaQuestPassthroughStyle& Style)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetPassthroughStyle(Style);
}

bool UOpenXRMetaQuestBlueprintLibrary::StartEnvironmentDepth(bool bRemoveHands)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().StartEnvironmentDepth(bRemoveHands);
}

bool UOpenXRMetaQuestBlueprintLibrary::StopEnvironmentDepth()
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().StopEnvironmentDepth();
}

bool UOpenXRMetaQuestBlueprintLibrary::IsEnvironmentDepthActive()
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().IsEnvironmentDepthActive();
}

bool UOpenXRMetaQuestBlueprintLibrary::SetEnvironmentDepthHandRemoval(bool bRemoveHands)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetEnvironmentDepthHandRemoval(bRemoveHands);
}

bool UOpenXRMetaQuestBlueprintLibrary::GetLatestEnvironmentDepthFrame(FOpenXRMetaQuestEnvironmentDepthFrame& OutFrame)
{
	if (!IOpenXRMetaQuestModule::IsAvailable())
	{
		OutFrame = FOpenXRMetaQuestEnvironmentDepthFrame();
		return false;
	}
	return IOpenXRMetaQuestModule::Get().GetLatestEnvironmentDepthFrame(OutFrame);
}

void UOpenXRMetaQuestBlueprintLibrary::SetDynamicResolutionEnabled(bool bEnabled, float MinScale, float MaxScale)
{
	if (IOpenXRMetaQuestModule::IsAvailable())
	{
		IOpenXRMetaQuestModule::Get().SetDynamicResolutionEnabled(bEnabled, MinScale, MaxScale);
	}
}

float UOpenXRMetaQuestBlueprintLibrary::GetActiveDynamicResolutionScale()
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().GetActiveDynamicResolutionScale() : 1.0f;
}

void UOpenXRMetaQuestBlueprintLibrary::SetFoveationLevel(int32 Level, bool bDynamic)
{
	if (IOpenXRMetaQuestModule::IsAvailable())
	{
		IOpenXRMetaQuestModule::Get().SetFoveationLevel(Level, bDynamic);
	}
}

bool UOpenXRMetaQuestBlueprintLibrary::SetSpaceWarpEnabled(bool bEnabled)
{
	return IOpenXRMetaQuestModule::IsAvailable() && IOpenXRMetaQuestModule::Get().SetSpaceWarpEnabled(bEnabled);
}

FOpenXRMetaQuestSelfTestResult UOpenXRMetaQuestBlueprintLibrary::RunHardwareSelfTest(bool bRequireActiveSession)
{
	return IOpenXRMetaQuestModule::IsAvailable() ? IOpenXRMetaQuestModule::Get().RunHardwareSelfTest(bRequireActiveSession) : FOpenXRMetaQuestSelfTestResult();
}
