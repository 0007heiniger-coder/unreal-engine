// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Modules/ModuleInterface.h"
#include "Modules/ModuleManager.h"
#include "RHI.h"
#include "OpenXRMetaQuestTypes.h"

class IOpenXRMetaQuestModule : public IModuleInterface
{
public:
	static inline IOpenXRMetaQuestModule& Get()
	{
		return FModuleManager::LoadModuleChecked<IOpenXRMetaQuestModule>("OpenXRMetaQuest");
	}

	static inline bool IsAvailable()
	{
		return FModuleManager::Get().IsModuleLoaded("OpenXRMetaQuest");
	}

	virtual FOpenXRMetaQuestCapabilities GetCapabilities() const = 0;

	// Display refresh rate (XR_FB_display_refresh_rate)
	virtual TArray<float> GetSupportedDisplayRefreshRates() const = 0;
	virtual float GetDisplayRefreshRate() const = 0;
	virtual bool RequestDisplayRefreshRate(float RefreshRateHz) = 0;

	// Performance hints & thermal query (XR_EXT_performance_settings, XR_EXT_thermal_query)
	virtual bool SetPerformanceLevel(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestPerfLevel Level) = 0;
	virtual bool GetThermalTrend(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestThermalNotificationLevel& OutNotificationLevel, float& OutTempHeadroom, float& OutTempSlope) const = 0;

	// Color space (XR_FB_color_space)
	virtual TArray<EOpenXRMetaQuestColorSpace> GetSupportedColorSpaces() const = 0;
	virtual bool SetColorSpace(EOpenXRMetaQuestColorSpace ColorSpace) = 0;

	// Passthrough (XR_FB_passthrough)
	virtual bool StartPassthrough(EOpenXRMetaQuestPassthroughPlacement Placement) = 0;
	virtual bool StopPassthrough() = 0;
	virtual bool IsPassthroughActive() const = 0;
	virtual bool SetPassthroughPlacement(EOpenXRMetaQuestPassthroughPlacement Placement) = 0;
	virtual bool SetPassthroughStyle(const FOpenXRMetaQuestPassthroughStyle& Style) = 0;

	// Environment depth (XR_META_environment_depth)
	virtual bool StartEnvironmentDepth(bool bRemoveHands) = 0;
	virtual bool StopEnvironmentDepth() = 0;
	virtual bool IsEnvironmentDepthActive() const = 0;
	virtual bool SetEnvironmentDepthHandRemoval(bool bRemoveHands) = 0;
	virtual bool GetLatestEnvironmentDepthFrame(FOpenXRMetaQuestEnvironmentDepthFrame& OutFrame) const = 0;
	/** Returns the wrapped 2-layer Vulkan D16_UNORM stereo environment depth RHI texture for SwapchainIndex (nullptr if unavailable). */
	virtual FTextureRHIRef GetEnvironmentDepthSwapchainTexture(int32 SwapchainIndex) const = 0;

	// Adaptive performance (Dynamic Resolution <= 1.0 for RawOutput, Foveation, SpaceWarp)
	virtual void SetDynamicResolutionEnabled(bool bEnabled, float MinScale = 0.75f, float MaxScale = 1.0f) = 0;
	virtual float GetActiveDynamicResolutionScale() const = 0;
	virtual void SetFoveationLevel(int32 Level, bool bDynamic) = 0;
	/** Toggles xr.OpenXRFrameSynthesis when project was cooked with r.Velocity.DirectlyRenderOpenXRMotionVectors=1; returns true if activated/deactivated. */
	virtual bool SetSpaceWarpEnabled(bool bEnabled) = 0;

	// Read-only hardware diagnostic sweep
	virtual FOpenXRMetaQuestSelfTestResult RunHardwareSelfTest(bool bRequireActiveSession = false) = 0;
};
