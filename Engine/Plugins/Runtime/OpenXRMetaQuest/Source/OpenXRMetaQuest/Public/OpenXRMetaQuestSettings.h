// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "OpenXRMetaQuestTypes.h"
#include "OpenXRMetaQuestSettings.generated.h"

/**
 * Project settings for the native OpenXR Meta Quest 3 / Horizon OS integration.
 */
UCLASS(config = Engine, defaultconfig, meta = (DisplayName = "OpenXR Meta Quest"))
class OPENXRMETAQUEST_API UOpenXRMetaQuestSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UOpenXRMetaQuestSettings();

	virtual FName GetCategoryName() const override { return TEXT("Plugins"); }

	/** Desired Quest display refresh rate in Hz (e.g. 72, 80, 90, 120). Set to 0 to keep system default. */
	UPROPERTY(config, EditAnywhere, Category = "Display & Performance", meta = (ClampMin = "0.0", ClampMax = "120.0"))
	float DefaultRefreshRate = 90.0f;

	/** Default CPU performance level hint requested via XR_EXT_performance_settings. */
	UPROPERTY(config, EditAnywhere, Category = "Display & Performance")
	EOpenXRMetaQuestPerfLevel DefaultCPULevel = EOpenXRMetaQuestPerfLevel::SustainedHigh;

	/** Default GPU performance level hint requested via XR_EXT_performance_settings. */
	UPROPERTY(config, EditAnywhere, Category = "Display & Performance")
	EOpenXRMetaQuestPerfLevel DefaultGPULevel = EOpenXRMetaQuestPerfLevel::SustainedHigh;

	/** Target color space requested via XR_FB_color_space (Rec709 matches standard sRGB-authored UE content). */
	UPROPERTY(config, EditAnywhere, Category = "Display & Performance")
	EOpenXRMetaQuestColorSpace DefaultColorSpace = EOpenXRMetaQuestColorSpace::Rec709;

	/** Register the Meta Quest 3 Touch Plus interaction profile (/interaction_profiles/meta/touch_controller_plus). */
	UPROPERTY(config, EditAnywhere, Category = "Input")
	bool bEnableTouchPlusProfile = true;

	/** Enable Passthrough support (Underlay mode also requires r.Mobile.PropagateAlpha=1 and xr.OpenXRInvertAlpha=1 in DefaultEngine.ini before cooking). */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality")
	bool bEnablePassthrough = false;

	/** Automatically start XR_FB_passthrough once the OpenXR session becomes ready. */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality")
	bool bAutoStartPassthrough = false;

	/** Default passthrough composition layer placement (Underlay behind virtual scene or Overlay in front). */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality")
	EOpenXRMetaQuestPassthroughPlacement DefaultPassthroughPlacement = EOpenXRMetaQuestPassthroughPlacement::Underlay;

	/** Enable XR_META_environment_depth and inject Horizon OS USE_SCENE manifest permissions via APL (runtime user permission must still be granted before calling StartEnvironmentDepth). */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality")
	bool bEnableEnvironmentDepth = false;

	/** Automatically start XR_META_environment_depth on session ready (only enable if USE_SCENE runtime permission is already granted). */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality", meta = (EditCondition = "bEnableEnvironmentDepth"))
	bool bAutoStartEnvironmentDepth = false;

	/** Remove user hands from environment depth maps to prevent virtual objects from falsely occluding hands. */
	UPROPERTY(config, EditAnywhere, Category = "Mixed Reality", meta = (EditCondition = "bEnableEnvironmentDepth"))
	bool bEnvironmentDepthHandRemoval = true;

	/** Enable zero-reallocation compositor sub-rect Dynamic Resolution driven by GPU frame time (requires r.Android.SupportsTimestampQueries=1). */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling")
	bool bEnableDynamicResolution = false;

	/** Minimum screen percentage scale factor when Dynamic Resolution is enabled (e.g. 0.75 = 75%). */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling", meta = (ClampMin = "0.5", ClampMax = "1.0"))
	float MinResolutionScale = 0.75f;

	/** Maximum screen percentage scale factor under xr.MobilePrimaryScalingMode=2 RawOutput (must be <= 1.0 to fit the allocated swapchain; use xr.SecondaryScreenPercentage.HMDRenderTarget for supersampling). */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling", meta = (ClampMin = "0.5", ClampMax = "1.0"))
	float MaxResolutionScale = 1.0f;

	/** Fraction of the frame period targeted by GPU time before scaling down (e.g. 0.85 = 85% of 11.1ms at 90Hz). */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling", meta = (ClampMin = "0.6", ClampMax = "0.95"))
	float TargetGPUBudgetFraction = 0.85f;

	/** Step hardware Vulkan FDM foveation level (xr.OpenXRFBFoveationLevel) dynamically when runtime xr.OpenXRFBFoveationDynamic is disabled. */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling")
	bool bEnableAdaptiveFoveation = true;

	/** Enable Application SpaceWarp (XR_FB_space_warp) runtime frame synthesis when cooked with r.Velocity.DirectlyRenderOpenXRMotionVectors=1 and vr.MobileMultiView=True. */
	UPROPERTY(config, EditAnywhere, Category = "Adaptive Scaling")
	bool bEnableSpaceWarp = false;
};
