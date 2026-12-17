// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "OpenXRMetaQuestTypes.h"
#include "OpenXRMetaQuestBlueprintLibrary.generated.h"

/**
 * Blueprint API for native Meta Quest 3 / Horizon OS OpenXR extensions and adaptive performance controls.
 */
UCLASS()
class OPENXRMETAQUEST_API UOpenXRMetaQuestBlueprintLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest")
	static FOpenXRMetaQuestCapabilities GetCapabilities();

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|Display")
	static TArray<float> GetSupportedDisplayRefreshRates();

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|Display")
	static float GetDisplayRefreshRate();

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Display")
	static bool RequestDisplayRefreshRate(float RefreshRateHz);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Performance")
	static bool SetPerformanceLevel(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestPerfLevel Level);

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|Performance")
	static bool GetThermalTrend(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestThermalNotificationLevel& OutNotificationLevel, float& OutTempHeadroom, float& OutTempSlope);

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|Display")
	static TArray<EOpenXRMetaQuestColorSpace> GetSupportedColorSpaces();

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Display")
	static bool SetColorSpace(EOpenXRMetaQuestColorSpace ColorSpace);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Passthrough")
	static bool StartPassthrough(EOpenXRMetaQuestPassthroughPlacement Placement = EOpenXRMetaQuestPassthroughPlacement::Underlay);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Passthrough")
	static bool StopPassthrough();

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|Passthrough")
	static bool IsPassthroughActive();

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Passthrough")
	static bool SetPassthroughPlacement(EOpenXRMetaQuestPassthroughPlacement Placement);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Passthrough")
	static bool SetPassthroughStyle(const FOpenXRMetaQuestPassthroughStyle& Style);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	static bool StartEnvironmentDepth(bool bRemoveHands = true);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	static bool StopEnvironmentDepth();

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	static bool IsEnvironmentDepthActive();

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	static bool SetEnvironmentDepthHandRemoval(bool bRemoveHands);

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	static bool GetLatestEnvironmentDepthFrame(FOpenXRMetaQuestEnvironmentDepthFrame& OutFrame);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|AdaptiveScaling")
	static void SetDynamicResolutionEnabled(bool bEnabled, float MinScale = 0.75f, float MaxScale = 1.0f);

	UFUNCTION(BlueprintPure, Category = "OpenXR|MetaQuest|AdaptiveScaling")
	static float GetActiveDynamicResolutionScale();

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|AdaptiveScaling")
	static void SetFoveationLevel(int32 Level = 2, bool bDynamic = true);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|AdaptiveScaling")
	static bool SetSpaceWarpEnabled(bool bEnabled);

	UFUNCTION(BlueprintCallable, Category = "OpenXR|MetaQuest|Diagnostics")
	static FOpenXRMetaQuestSelfTestResult RunHardwareSelfTest(bool bRequireActiveSession = false);
};
