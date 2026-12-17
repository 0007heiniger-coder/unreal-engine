// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "OpenXRMetaQuestTypes.generated.h"

/** Public FKey definitions for Meta Quest 3 Touch Plus extra inputs (XR_META_touch_controller_plus). */
namespace OpenXRMetaQuestKeys
{
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Left_Trigger_Force;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Right_Trigger_Force;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Left_Trigger_Curl;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Right_Trigger_Curl;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Left_Trigger_Slide;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Right_Trigger_Slide;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Left_Trigger_Proximity;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Right_Trigger_Proximity;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Left_Thumb_Proximity;
	extern OPENXRMETAQUEST_API const FKey TouchPlus_Right_Thumb_Proximity;
}

UENUM(BlueprintType)
enum class EOpenXRMetaQuestPerfDomain : uint8
{
	CPU = 0,
	GPU = 1
};

UENUM(BlueprintType)
enum class EOpenXRMetaQuestPerfLevel : uint8
{
	PowerSavings = 0,
	SustainedLow = 1,
	SustainedHigh = 2,
	Boost = 3
};

UENUM(BlueprintType)
enum class EOpenXRMetaQuestThermalNotificationLevel : uint8
{
	Normal = 0,
	Warning = 1,
	Impaired = 2
};

UENUM(BlueprintType)
enum class EOpenXRMetaQuestColorSpace : uint8
{
	Unmanaged = 0,
	Rec2020 = 1,
	Rec709 = 2,
	RiftCV1 = 3,
	RiftS = 4,
	Quest = 5,
	P3 = 6,
	AdobeRGB = 7
};

UENUM(BlueprintType)
enum class EOpenXRMetaQuestPassthroughPlacement : uint8
{
	/** Render passthrough behind the UE projection layer (transparent alpha reveals real world). */
	Underlay = 0,
	/** Render passthrough on top of the UE projection layer. */
	Overlay = 1
};

USTRUCT(BlueprintType)
struct OPENXRMETAQUEST_API FOpenXRMetaQuestPassthroughStyle
{
	GENERATED_BODY()

	/** Opacity factor in [0.0, 1.0]. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float Opacity = 1.0f;

	/** Enable edge highlighting around detected real-world contours. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough")
	bool bEnableEdgeRendering = false;

	/** Edge color (RGBA) when edge rendering is enabled. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough")
	FLinearColor EdgeColor = FLinearColor(0.0f, 0.0f, 0.0f, 0.0f);

	/** Apply brightness/contrast/saturation adjustment when true. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough")
	bool bApplyColorAdjustment = false;

	/** Brightness adjustment in [-100.0, 100.0] (0 = neutral). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough", meta = (ClampMin = "-100.0", ClampMax = "100.0"))
	float Brightness = 0.0f;

	/** Contrast multiplier in [0.0, 2.0] (1 = neutral). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Contrast = 1.0f;

	/** Saturation multiplier in [0.0, 2.0] (1 = neutral). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OpenXR|MetaQuest|Passthrough", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Saturation = 1.0f;
};

USTRUCT(BlueprintType)
struct OPENXRMETAQUEST_API FOpenXRMetaQuestEnvironmentDepthView
{
	GENERATED_BODY()

	/** View pose in UE tracking-space coordinates (centimeters). */
	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	FTransform Pose = FTransform::Identity;

	/** Asymmetric signed frustum angles in radians (OpenXR XrFovf: left/right/up/down). */
	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float FovLeft = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float FovRight = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float FovUp = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float FovDown = 0.0f;
};

USTRUCT(BlueprintType)
struct OPENXRMETAQUEST_API FOpenXRMetaQuestEnvironmentDepthFrame
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	bool bValid = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	int32 SwapchainIndex = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	int32 SwapchainImageCount = 0;

	/** OpenXR predicted display time (nanoseconds) for which this depth image was acquired. */
	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	int64 PredictedDisplayTime = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	int32 Width = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	int32 Height = 0;

	/** Near clip plane distance in OpenXR meters. */
	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float NearZ = 0.0f;

	/** Far clip plane distance in OpenXR meters (may be infinite per XR_META_environment_depth spec). */
	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	float FarZ = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	FOpenXRMetaQuestEnvironmentDepthView LeftView;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest|EnvironmentDepth")
	FOpenXRMetaQuestEnvironmentDepthView RightView;
};

USTRUCT(BlueprintType)
struct OPENXRMETAQUEST_API FOpenXRMetaQuestCapabilities
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bSessionActive = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bDisplayRefreshRateSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bPerformanceSettingsSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bThermalQuerySupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bColorSpaceSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bPassthroughSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bColorPassthroughSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bEnvironmentDepthSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bEnvironmentDepthHandRemovalSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bTouchPlusSupported = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	float CurrentRefreshRate = 0.0f;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	TArray<float> SupportedRefreshRates;
};

USTRUCT(BlueprintType)
struct OPENXRMETAQUEST_API FOpenXRMetaQuestSelfTestResult
{
	GENERATED_BODY()

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	bool bPassed = false;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	int32 PassedChecks = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	int32 SkippedChecks = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	int32 FailedChecks = 0;

	UPROPERTY(BlueprintReadOnly, Category = "OpenXR|MetaQuest")
	FString Summary;
};
