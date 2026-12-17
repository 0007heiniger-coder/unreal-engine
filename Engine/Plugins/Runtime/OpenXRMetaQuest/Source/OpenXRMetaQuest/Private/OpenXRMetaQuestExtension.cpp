// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "OpenXRMetaQuestExtension.h"
#include "OpenXRMetaQuestSettings.h"

#include "DynamicRHI.h"
#include "Engine/Engine.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformTime.h"
#include "HeadMountedDisplayTypes.h"
#include "InputCoreTypes.h"
#include "IOpenXRHMDModule.h"
#include "IXRTrackingSystem.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/ScopeLock.h"
#include "OpenXRAssetDirectory.h"
#include "OpenXRCore.h"
#include "RenderUtils.h"
#include "RenderingThread.h"
#include "SceneView.h"

#if defined(OPENXRMETAQUEST_HAVE_VULKAN) && OPENXRMETAQUEST_HAVE_VULKAN
#ifndef XR_USE_GRAPHICS_API_VULKAN
#define XR_USE_GRAPHICS_API_VULKAN 1
#endif
#include "IVulkanDynamicRHI.h"
#if PLATFORM_WINDOWS
#include "Windows/AllowWindowsPlatformTypes.h"
#endif
#if PLATFORM_ANDROID
#ifndef XR_USE_PLATFORM_ANDROID
#define XR_USE_PLATFORM_ANDROID 1
#endif
#include <android_native_app_glue.h>
#endif
#include <openxr/openxr_platform.h>
#if PLATFORM_WINDOWS
#include "Windows/HideWindowsPlatformTypes.h"
#endif
#endif // OPENXRMETAQUEST_HAVE_VULKAN

DEFINE_LOG_CATEGORY(LogOpenXRMetaQuest);

#define LOCTEXT_NAMESPACE "OpenXRMetaQuest"

namespace OpenXRMetaQuestKeys
{
	const FKey TouchPlus_Left_Trigger_Force("MetaTouchPlus_Left_Trigger_Force");
	const FKey TouchPlus_Right_Trigger_Force("MetaTouchPlus_Right_Trigger_Force");
	const FKey TouchPlus_Left_Trigger_Curl("MetaTouchPlus_Left_Trigger_Curl");
	const FKey TouchPlus_Right_Trigger_Curl("MetaTouchPlus_Right_Trigger_Curl");
	const FKey TouchPlus_Left_Trigger_Slide("MetaTouchPlus_Left_Trigger_Slide");
	const FKey TouchPlus_Right_Trigger_Slide("MetaTouchPlus_Right_Trigger_Slide");
	const FKey TouchPlus_Left_Trigger_Proximity("MetaTouchPlus_Left_Trigger_Proximity");
	const FKey TouchPlus_Right_Trigger_Proximity("MetaTouchPlus_Right_Trigger_Proximity");
	const FKey TouchPlus_Left_Thumb_Proximity("MetaTouchPlus_Left_Thumb_Proximity");
	const FKey TouchPlus_Right_Thumb_Proximity("MetaTouchPlus_Right_Thumb_Proximity");
}

static TAutoConsoleVariable<float> CVarMetaQuestRefreshRate(
	TEXT("xr.MetaQuest.RefreshRate"),
	-1.0f,
	TEXT("Desired Meta Quest display refresh rate in Hz (e.g. 72, 80, 90, 120). < 0 uses Project Settings."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestCPULevel(
	TEXT("xr.MetaQuest.CPULevel"),
	-1,
	TEXT("Meta Quest CPU performance hint via XR_EXT_performance_settings (0=PowerSavings, 1=SustainedLow, 2=SustainedHigh, 3=Boost, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestGPULevel(
	TEXT("xr.MetaQuest.GPULevel"),
	-1,
	TEXT("Meta Quest GPU performance hint via XR_EXT_performance_settings (0=PowerSavings, 1=SustainedLow, 2=SustainedHigh, 3=Boost, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestColorSpace(
	TEXT("xr.MetaQuest.ColorSpace"),
	-1,
	TEXT("Meta Quest target color space via XR_FB_color_space (0=Unmanaged, 1=Rec2020, 2=Rec709, 5=Quest, 6=P3, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestPassthrough(
	TEXT("xr.MetaQuest.Passthrough"),
	-1,
	TEXT("Toggle XR_FB_passthrough (0=Off, 1=On, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestPassthroughPlacement(
	TEXT("xr.MetaQuest.PassthroughPlacement"),
	-1,
	TEXT("Passthrough layer placement (-1=Project Settings, 0=Underlay behind UE projection layer, 1=Overlay in front)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestEnvironmentDepth(
	TEXT("xr.MetaQuest.EnvironmentDepth"),
	-1,
	TEXT("Toggle XR_META_environment_depth (0=Off, 1=On, -1=Project Settings). Requires Horizon OS USE_SCENE runtime permission."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestDynamicResolution(
	TEXT("xr.MetaQuest.DynamicResolution"),
	-1,
	TEXT("Enable zero-reallocation compositor sub-rect Dynamic Resolution (0=Off, 1=On, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarMetaQuestMinResScale(
	TEXT("xr.MetaQuest.DynamicResolutionMinScale"),
	-1.0f,
	TEXT("Minimum resolution scale factor for Meta Quest Dynamic Resolution (< 0 uses Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<float> CVarMetaQuestMaxResScale(
	TEXT("xr.MetaQuest.DynamicResolutionMaxScale"),
	-1.0f,
	TEXT("Maximum resolution scale factor for Meta Quest Dynamic Resolution (clamped <= 1.0 for RawOutput; < 0 uses Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestAdaptiveFoveation(
	TEXT("xr.MetaQuest.AdaptiveFoveation"),
	-1,
	TEXT("Enable adaptive hardware Vulkan FDM foveation stepping when runtime xr.OpenXRFBFoveationDynamic is off (0=Off, 1=On, -1=Project Settings)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarMetaQuestSpaceWarp(
	TEXT("xr.MetaQuest.SpaceWarp"),
	-1,
	TEXT("Enable Application SpaceWarp runtime frame synthesis when cooked with r.Velocity.DirectlyRenderOpenXRMotionVectors=1 (0=Off, 1=On, -1=Project Settings)."),
	ECVF_Default);

static constexpr const ANSICHAR* GMetaTouchPlusInteractionProfileStr = "/interaction_profiles/meta/touch_controller_plus";

FOpenXRMetaQuestModule::FOpenXRMetaQuestModule()
{
	FMemory::Memzero(PassthroughSubmissionLayerRHI);
}

FOpenXRMetaQuestModule::~FOpenXRMetaQuestModule()
{
}

void FOpenXRMetaQuestModule::StartupModule()
{
	RegisterTouchPlusKeys();
	RegisterOpenXRExtensionModularFeature();
	RegisterConsoleCommands();

	CVarMetaQuestRefreshRate->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const float Rate = Var->GetFloat();
		if (Rate > 0.0f && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			RequestDisplayRefreshRate(Rate);
		}
	}));

	CVarMetaQuestCPULevel->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Level = Var->GetInt();
		if (Level >= 0 && Level <= 3 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			SetPerformanceLevel(EOpenXRMetaQuestPerfDomain::CPU, static_cast<EOpenXRMetaQuestPerfLevel>(Level));
		}
	}));

	CVarMetaQuestGPULevel->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Level = Var->GetInt();
		if (Level >= 0 && Level <= 3 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			SetPerformanceLevel(EOpenXRMetaQuestPerfDomain::GPU, static_cast<EOpenXRMetaQuestPerfLevel>(Level));
		}
	}));

	CVarMetaQuestColorSpace->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Space = Var->GetInt();
		if (Space >= 0 && Space <= 7 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			SetColorSpace(static_cast<EOpenXRMetaQuestColorSpace>(Space));
		}
	}));

	CVarMetaQuestPassthrough->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Enable = Var->GetInt();
		if (Enable >= 0 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			if (Enable > 0)
			{
				const int32 PlacementCVar = CVarMetaQuestPassthroughPlacement->GetInt();
				const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
				const EOpenXRMetaQuestPassthroughPlacement Placement = (PlacementCVar >= 0)
					? ((PlacementCVar == 1) ? EOpenXRMetaQuestPassthroughPlacement::Overlay : EOpenXRMetaQuestPassthroughPlacement::Underlay)
					: (Settings ? Settings->DefaultPassthroughPlacement : EOpenXRMetaQuestPassthroughPlacement::Underlay);
				StartPassthrough(Placement);
			}
			else
			{
				StopPassthrough();
			}
		}
	}));

	CVarMetaQuestPassthroughPlacement->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 PlacementCVar = Var->GetInt();
		if (PlacementCVar >= 0 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			const EOpenXRMetaQuestPassthroughPlacement Placement = (PlacementCVar == 1)
				? EOpenXRMetaQuestPassthroughPlacement::Overlay
				: EOpenXRMetaQuestPassthroughPlacement::Underlay;
			SetPassthroughPlacement(Placement);
		}
	}));

	CVarMetaQuestEnvironmentDepth->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Enable = Var->GetInt();
		if (Enable >= 0 && Session != XR_NULL_HANDLE && bIsMetaQuestRuntime)
		{
			const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
			if (Enable > 0)
			{
				StartEnvironmentDepth(Settings ? Settings->bEnvironmentDepthHandRemoval : true);
			}
			else
			{
				StopEnvironmentDepth();
			}
		}
	}));

	CVarMetaQuestDynamicResolution->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		if (Var->GetInt() == 0)
		{
			RestoreScreenPercentageOverride();
		}
	}));

	CVarMetaQuestSpaceWarp->SetOnChangedCallback(FConsoleVariableDelegate::CreateLambda([this](IConsoleVariable* Var)
	{
		const int32 Enable = Var->GetInt();
		if (Enable >= 0 && bIsMetaQuestRuntime)
		{
			SetSpaceWarpEnabled(Enable > 0);
		}
	}));
}

void FOpenXRMetaQuestModule::ClearCVarCallbacks()
{
	CVarMetaQuestRefreshRate->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestCPULevel->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestGPULevel->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestColorSpace->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestPassthrough->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestPassthroughPlacement->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestEnvironmentDepth->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestDynamicResolution->SetOnChangedCallback(FConsoleVariableDelegate());
	CVarMetaQuestSpaceWarp->SetOnChangedCallback(FConsoleVariableDelegate());
}

void FOpenXRMetaQuestModule::ShutdownModule()
{
	ClearCVarCallbacks();
	UnregisterConsoleCommands();
	RestoreScreenPercentageOverride();
	DestroyEnvironmentDepthResources(/*bFlushRenderThread=*/true);
	DestroyPassthroughResources(/*bFlushRenderThread=*/true);
	UnregisterOpenXRExtensionModularFeature();
}

void FOpenXRMetaQuestModule::RegisterTouchPlusKeys()
{
	static const FName MetaTouchPlusCategory = TEXT("MetaTouchPlus");
	EKeys::AddMenuCategoryDisplayInfo(MetaTouchPlusCategory, LOCTEXT("MetaTouchPlusSubCategory", "Meta Quest Touch Plus"), TEXT("GraphEditor.PadEvent_16x"));

	auto RegisterKeyIfMissing = [](const FKey& Key, const FText& DisplayName, uint32 Flags)
	{
		if (!EKeys::GetKeyDetails(Key).IsValid())
		{
			// Include NotBlueprintBindableKey to match built-in OpenXR keys so both Enhanced Input and legacy OpenXRInput recognize them.
			EKeys::AddKey(FKeyDetails(Key, DisplayName, Flags | FKeyDetails::NotBlueprintBindableKey, MetaTouchPlusCategory));
		}
	};

	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Force, LOCTEXT("TouchPlus_L_TriggerForce", "Meta Touch Plus (L) Trigger Force"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Force, LOCTEXT("TouchPlus_R_TriggerForce", "Meta Touch Plus (R) Trigger Force"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Curl, LOCTEXT("TouchPlus_L_TriggerCurl", "Meta Touch Plus (L) Trigger Curl"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Curl, LOCTEXT("TouchPlus_R_TriggerCurl", "Meta Touch Plus (R) Trigger Curl"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Slide, LOCTEXT("TouchPlus_L_TriggerSlide", "Meta Touch Plus (L) Trigger Slide"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Slide, LOCTEXT("TouchPlus_R_TriggerSlide", "Meta Touch Plus (R) Trigger Slide"), FKeyDetails::GamepadKey | FKeyDetails::Axis1D);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Proximity, LOCTEXT("TouchPlus_L_TriggerProx", "Meta Touch Plus (L) Trigger Proximity"), FKeyDetails::GamepadKey);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Proximity, LOCTEXT("TouchPlus_R_TriggerProx", "Meta Touch Plus (R) Trigger Proximity"), FKeyDetails::GamepadKey);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Left_Thumb_Proximity, LOCTEXT("TouchPlus_L_ThumbProx", "Meta Touch Plus (L) Thumb Proximity"), FKeyDetails::GamepadKey);
	RegisterKeyIfMissing(OpenXRMetaQuestKeys::TouchPlus_Right_Thumb_Proximity, LOCTEXT("TouchPlus_R_ThumbProx", "Meta Touch Plus (R) Thumb Proximity"), FKeyDetails::GamepadKey);
}

void FOpenXRMetaQuestModule::RegisterConsoleCommands()
{
	SelfTestCmd = IConsoleManager::Get().RegisterConsoleCommand(
		TEXT("xr.MetaQuest.SelfTest"),
		TEXT("Run a read-only on-device diagnostic sweep of active Meta Quest 3 OpenXR extensions, Touch Plus keys, and renderer CVars."),
		FConsoleCommandDelegate::CreateLambda([this]()
		{
			RunHardwareSelfTest(/*bRequireActiveSession=*/true);
		}),
		ECVF_Default);
}

void FOpenXRMetaQuestModule::UnregisterConsoleCommands()
{
	if (SelfTestCmd != nullptr)
	{
		IConsoleManager::Get().UnregisterConsoleObject(SelfTestCmd);
		SelfTestCmd = nullptr;
	}
}

bool FOpenXRMetaQuestModule::GetOptionalExtensions(TArray<const ANSICHAR*>& OutExtensions)
{
	OutExtensions.Add(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME);
	OutExtensions.Add(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME);
	OutExtensions.Add(XR_EXT_THERMAL_QUERY_EXTENSION_NAME);
	OutExtensions.Add(XR_FB_COLOR_SPACE_EXTENSION_NAME);
	OutExtensions.Add(XR_FB_PASSTHROUGH_EXTENSION_NAME);
	OutExtensions.Add(XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME);

	// Read raw GConfig here because GetOptionalExtensions() runs during PreInitHMDDevice(),
	// BEFORE ProcessNewlyLoadedUObjects() registers UOpenXRMetaQuestSettings CDOs.
	bool bEnableTouchPlus = true;
	if (GConfig != nullptr)
	{
		GConfig->GetBool(
			TEXT("/Script/OpenXRMetaQuest.OpenXRMetaQuestSettings"),
			TEXT("bEnableTouchPlusProfile"),
			bEnableTouchPlus,
			GEngineIni);
	}
	if (bEnableTouchPlus)
	{
		OutExtensions.Add(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);
	}

	return true;
}

void FOpenXRMetaQuestModule::PostCreateInstance(XrInstance InInstance)
{
	Instance = InInstance;

	// Reset all instance-scoped flags, proc pointers, and cached XrPaths cleanly for instance recreation.
	bIsMetaQuestRuntime = false;
	bDisplayRefreshRateSupported = false;
	bPerformanceSettingsSupported = false;
	bThermalQuerySupported = false;
	bColorSpaceSupported = false;
	bPassthroughSupported = false;
	bColorPassthroughSupported = false;
	bEnvironmentDepthSupported = false;
	bEnvironmentDepthHandRemovalSupported = false;
	bTouchPlusSupported = false;

	pfnEnumerateDisplayRefreshRatesFB = nullptr;
	pfnGetDisplayRefreshRateFB = nullptr;
	pfnRequestDisplayRefreshRateFB = nullptr;
	pfnPerfSettingsSetPerformanceLevelEXT = nullptr;
	pfnThermalGetTemperatureTrendEXT = nullptr;
	pfnEnumerateColorSpacesFB = nullptr;
	pfnSetColorSpaceFB = nullptr;
	pfnCreatePassthroughFB = nullptr;
	pfnDestroyPassthroughFB = nullptr;
	pfnPassthroughStartFB = nullptr;
	pfnPassthroughPauseFB = nullptr;
	pfnCreatePassthroughLayerFB = nullptr;
	pfnDestroyPassthroughLayerFB = nullptr;
	pfnPassthroughLayerPauseFB = nullptr;
	pfnPassthroughLayerResumeFB = nullptr;
	pfnPassthroughLayerSetStyleFB = nullptr;
	pfnCreateEnvironmentDepthProviderMETA = nullptr;
	pfnDestroyEnvironmentDepthProviderMETA = nullptr;
	pfnStartEnvironmentDepthProviderMETA = nullptr;
	pfnStopEnvironmentDepthProviderMETA = nullptr;
	pfnCreateEnvironmentDepthSwapchainMETA = nullptr;
	pfnDestroyEnvironmentDepthSwapchainMETA = nullptr;
	pfnEnumerateEnvironmentDepthSwapchainImagesMETA = nullptr;
	pfnGetEnvironmentDepthSwapchainStateMETA = nullptr;
	pfnAcquireEnvironmentDepthImageMETA = nullptr;
	pfnSetEnvironmentDepthHandRemovalMETA = nullptr;

	TouchPlusProfilePath = XR_NULL_PATH;
	LeftHandPath = XR_NULL_PATH;
	RightHandPath = XR_NULL_PATH;

	if (Instance == XR_NULL_HANDLE)
	{
		return;
	}

	IOpenXRHMDModule* OpenXRHMDModule = IOpenXRHMDModule::IsAvailable() ? &IOpenXRHMDModule::Get() : nullptr;
	auto IsExtEnabled = [OpenXRHMDModule](const ANSICHAR* ExtName) -> bool
	{
		return OpenXRHMDModule != nullptr && OpenXRHMDModule->IsExtensionEnabled(ANSI_TO_TCHAR(ExtName));
	};

	auto LoadProc = [this](const ANSICHAR* Name, auto& OutFn)
	{
		OutFn = nullptr;
		const XrResult Res = xrGetInstanceProcAddr(Instance, Name, reinterpret_cast<PFN_xrVoidFunction*>(&OutFn));
		return XR_SUCCEEDED(Res) && OutFn != nullptr;
	};

	// XR_FB_display_refresh_rate
	if (IsExtEnabled(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME))
	{
		bDisplayRefreshRateSupported =
			LoadProc("xrEnumerateDisplayRefreshRatesFB", pfnEnumerateDisplayRefreshRatesFB) &&
			LoadProc("xrGetDisplayRefreshRateFB", pfnGetDisplayRefreshRateFB) &&
			LoadProc("xrRequestDisplayRefreshRateFB", pfnRequestDisplayRefreshRateFB);
	}

	// XR_EXT_performance_settings
	if (IsExtEnabled(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME))
	{
		bPerformanceSettingsSupported =
			LoadProc("xrPerfSettingsSetPerformanceLevelEXT", pfnPerfSettingsSetPerformanceLevelEXT);
	}

	// XR_EXT_thermal_query
	if (IsExtEnabled(XR_EXT_THERMAL_QUERY_EXTENSION_NAME))
	{
		bThermalQuerySupported =
			LoadProc("xrThermalGetTemperatureTrendEXT", pfnThermalGetTemperatureTrendEXT);
	}

	// XR_FB_color_space
	if (IsExtEnabled(XR_FB_COLOR_SPACE_EXTENSION_NAME))
	{
		bColorSpaceSupported =
			LoadProc("xrEnumerateColorSpacesFB", pfnEnumerateColorSpacesFB) &&
			LoadProc("xrSetColorSpaceFB", pfnSetColorSpaceFB);
	}

	// XR_FB_passthrough
	if (IsExtEnabled(XR_FB_PASSTHROUGH_EXTENSION_NAME))
	{
		bPassthroughSupported =
			LoadProc("xrCreatePassthroughFB", pfnCreatePassthroughFB) &&
			LoadProc("xrDestroyPassthroughFB", pfnDestroyPassthroughFB) &&
			LoadProc("xrPassthroughStartFB", pfnPassthroughStartFB) &&
			LoadProc("xrPassthroughPauseFB", pfnPassthroughPauseFB) &&
			LoadProc("xrCreatePassthroughLayerFB", pfnCreatePassthroughLayerFB) &&
			LoadProc("xrDestroyPassthroughLayerFB", pfnDestroyPassthroughLayerFB) &&
			LoadProc("xrPassthroughLayerPauseFB", pfnPassthroughLayerPauseFB) &&
			LoadProc("xrPassthroughLayerResumeFB", pfnPassthroughLayerResumeFB) &&
			LoadProc("xrPassthroughLayerSetStyleFB", pfnPassthroughLayerSetStyleFB);
	}

	// XR_META_environment_depth
	if (IsExtEnabled(XR_META_ENVIRONMENT_DEPTH_EXTENSION_NAME))
	{
		bEnvironmentDepthSupported =
			LoadProc("xrCreateEnvironmentDepthProviderMETA", pfnCreateEnvironmentDepthProviderMETA) &&
			LoadProc("xrDestroyEnvironmentDepthProviderMETA", pfnDestroyEnvironmentDepthProviderMETA) &&
			LoadProc("xrStartEnvironmentDepthProviderMETA", pfnStartEnvironmentDepthProviderMETA) &&
			LoadProc("xrStopEnvironmentDepthProviderMETA", pfnStopEnvironmentDepthProviderMETA) &&
			LoadProc("xrCreateEnvironmentDepthSwapchainMETA", pfnCreateEnvironmentDepthSwapchainMETA) &&
			LoadProc("xrDestroyEnvironmentDepthSwapchainMETA", pfnDestroyEnvironmentDepthSwapchainMETA) &&
			LoadProc("xrEnumerateEnvironmentDepthSwapchainImagesMETA", pfnEnumerateEnvironmentDepthSwapchainImagesMETA) &&
			LoadProc("xrGetEnvironmentDepthSwapchainStateMETA", pfnGetEnvironmentDepthSwapchainStateMETA) &&
			LoadProc("xrAcquireEnvironmentDepthImageMETA", pfnAcquireEnvironmentDepthImageMETA) &&
			LoadProc("xrSetEnvironmentDepthHandRemovalMETA", pfnSetEnvironmentDepthHandRemovalMETA);
	}

	// XR_META_touch_controller_plus (verify actually enabled on XrInstance, not merely advertised)
	bTouchPlusSupported = IsExtEnabled(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);
	if (bTouchPlusSupported)
	{
		xrStringToPath(Instance, GMetaTouchPlusInteractionProfileStr, &TouchPlusProfilePath);
		xrStringToPath(Instance, "/user/hand/left", &LeftHandPath);
		xrStringToPath(Instance, "/user/hand/right", &RightHandPath);
	}

	UE_LOG(LogOpenXRMetaQuest, Log,
		TEXT("PostCreateInstance: RefreshRate=%d Perf=%d Thermal=%d ColorSpace=%d Passthrough=%d EnvDepth=%d TouchPlus=%d"),
		bDisplayRefreshRateSupported, bPerformanceSettingsSupported, bThermalQuerySupported,
		bColorSpaceSupported, bPassthroughSupported, bEnvironmentDepthSupported, bTouchPlusSupported);
}

void FOpenXRMetaQuestModule::PostGetSystem(XrInstance InInstance, XrSystemId InSystem)
{
	Instance = InInstance;
	SystemId = InSystem;
	if (Instance == XR_NULL_HANDLE || SystemId == XR_NULL_SYSTEM_ID)
	{
		return;
	}

	XrSystemProperties SystemProps{ XR_TYPE_SYSTEM_PROPERTIES };
	SystemProps.next = nullptr;

	XrSystemPassthroughProperties2FB PassthroughProps2{ XR_TYPE_SYSTEM_PASSTHROUGH_PROPERTIES2_FB };
	if (bPassthroughSupported)
	{
		PassthroughProps2.next = SystemProps.next;
		SystemProps.next = &PassthroughProps2;
	}

	XrSystemEnvironmentDepthPropertiesMETA EnvDepthProps{ XR_TYPE_SYSTEM_ENVIRONMENT_DEPTH_PROPERTIES_META };
	if (bEnvironmentDepthSupported)
	{
		EnvDepthProps.next = SystemProps.next;
		SystemProps.next = &EnvDepthProps;
	}

	const XrResult Res = xrGetSystemProperties(Instance, SystemId, &SystemProps);
	if (XR_SUCCEEDED(Res))
	{
		const FString SystemName = UTF8_TO_TCHAR(SystemProps.systemName);
		bIsMetaQuestRuntime =
			SystemName.Contains(TEXT("Quest"), ESearchCase::IgnoreCase) ||
			SystemName.Contains(TEXT("Oculus"), ESearchCase::IgnoreCase) ||
			SystemName.Contains(TEXT("Meta"), ESearchCase::IgnoreCase);

		if (bPassthroughSupported)
		{
			bPassthroughSupported = (PassthroughProps2.capabilities & XR_PASSTHROUGH_CAPABILITY_BIT_FB) != 0;
			bColorPassthroughSupported = (PassthroughProps2.capabilities & XR_PASSTHROUGH_CAPABILITY_COLOR_BIT_FB) != 0;
		}
		if (bEnvironmentDepthSupported)
		{
			bEnvironmentDepthSupported = (EnvDepthProps.supportsEnvironmentDepth == XR_TRUE);
			bEnvironmentDepthHandRemovalSupported = (EnvDepthProps.supportsHandRemoval == XR_TRUE);
		}
		UE_LOG(LogOpenXRMetaQuest, Log,
			TEXT("System '%s' (IsMetaQuest=%d): Passthrough=%d (Color=%d), EnvDepth=%d (HandRemoval=%d)"),
			*SystemName, bIsMetaQuestRuntime,
			bPassthroughSupported, bColorPassthroughSupported,
			bEnvironmentDepthSupported, bEnvironmentDepthHandRemovalSupported);
	}
}

void FOpenXRMetaQuestModule::PostCreateSession(XrSession InSession)
{
	Session = InSession;
	bPendingApplySessionSettings = false;
	ConsecutiveZeroGPUFrameCount = 0;
	bLoggedZeroGPUTimeWarning = false;

	if (bIsMetaQuestRuntime)
	{
		RefreshSupportedDisplayRates();
	}
}

const void* FOpenXRMetaQuestModule::OnBeginSession(XrSession InSession, const void* InNext)
{
	Session = InSession;
	// OnBeginSession fires BEFORE xrBeginSession(); defer active session API calls until
	// XR_SESSION_STATE_READY / FOCUSED arrives in OnEvent().
	if (bIsMetaQuestRuntime)
	{
		bPendingApplySessionSettings = true;
	}
	return InNext;
}

void FOpenXRMetaQuestModule::OnDestroySession(XrSession InSession)
{
	// FOpenXRHMD::DestroySession already flushed rendering commands before calling OnDestroySession.
	RestoreScreenPercentageOverride();
	DestroyEnvironmentDepthResources(/*bFlushRenderThread=*/false);
	DestroyPassthroughResources(/*bFlushRenderThread=*/false);

	{
		FScopeLock Lock(&DisplayStateMutex);
		SupportedRefreshRates.Reset();
		ConfirmedRefreshRate = 90.0f;
	}

	bPendingApplySessionSettings = false;
	Session = XR_NULL_HANDLE;
}

void FOpenXRMetaQuestModule::OnEvent(XrSession InSession, const XrEventDataBaseHeader* InHeader)
{
	if (!InHeader || !bIsMetaQuestRuntime)
	{
		return;
	}

	switch (InHeader->type)
	{
	case XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED:
	{
		const XrEventDataSessionStateChanged* StateEvent = reinterpret_cast<const XrEventDataSessionStateChanged*>(InHeader);
		if (StateEvent->session == Session && bPendingApplySessionSettings &&
			(StateEvent->state == XR_SESSION_STATE_READY || StateEvent->state == XR_SESSION_STATE_SYNCHRONIZED || StateEvent->state == XR_SESSION_STATE_FOCUSED))
		{
			bPendingApplySessionSettings = false;
			ApplySessionSettings();
		}
		break;
	}

	case XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB:
	{
		const XrEventDataDisplayRefreshRateChangedFB* RateEvent = reinterpret_cast<const XrEventDataDisplayRefreshRateChangedFB*>(InHeader);
		{
			FScopeLock Lock(&DisplayStateMutex);
			ConfirmedRefreshRate = RateEvent->toDisplayRefreshRate;
		}
		UE_LOG(LogOpenXRMetaQuest, Log, TEXT("Display refresh rate changed: %.1f Hz -> %.1f Hz"),
			RateEvent->fromDisplayRefreshRate, RateEvent->toDisplayRefreshRate);
		break;
	}

	case XR_TYPE_EVENT_DATA_PERF_SETTINGS_EXT:
	{
		const XrEventDataPerfSettingsEXT* PerfEvent = reinterpret_cast<const XrEventDataPerfSettingsEXT*>(InHeader);
		UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("Performance/thermal event: domain=%d subDomain=%d %d->%d"),
			static_cast<int32>(PerfEvent->domain),
			static_cast<int32>(PerfEvent->subDomain),
			static_cast<int32>(PerfEvent->fromLevel),
			static_cast<int32>(PerfEvent->toLevel));
		break;
	}

	case XR_TYPE_EVENT_DATA_PASSTHROUGH_STATE_CHANGED_FB:
	{
		const XrEventDataPassthroughStateChangedFB* PtEvent = reinterpret_cast<const XrEventDataPassthroughStateChangedFB*>(InHeader);
		UE_LOG(LogOpenXRMetaQuest, Log, TEXT("Passthrough state changed: flags=0x%llx"),
			static_cast<unsigned long long>(PtEvent->flags));
		if ((PtEvent->flags & XR_PASSTHROUGH_STATE_CHANGED_REINIT_REQUIRED_BIT_FB) != 0 && bPassthroughRunning)
		{
			const EOpenXRMetaQuestPassthroughPlacement SavedPlacement = PassthroughPlacement;
			DestroyPassthroughResources(/*bFlushRenderThread=*/true);
			StartPassthrough(SavedPlacement);
		}
		break;
	}

	default:
		break;
	}
}

void FOpenXRMetaQuestModule::UpdateDeviceLocations(XrSession InSession, XrTime DisplayTime, XrSpace TrackingSpace)
{
	// Cache the active tracking space and WorldToMeters scale for PostBeginFrame_RHIThread()
	// (xrAcquireEnvironmentDepthImageMETA MUST be called between xrBeginFrame and xrEndFrame per OpenXR spec).
	float WorldToMeters = 100.0f;
	if (GEngine && GEngine->XRSystem.IsValid())
	{
		WorldToMeters = GEngine->XRSystem->GetWorldToMetersScale();
	}

	FScopeLock Lock(&DepthAcquireMutex);
	DepthAcquireTrackingSpace = TrackingSpace;
	DepthAcquireWorldToMeters = WorldToMeters;
}

void FOpenXRMetaQuestModule::PostBeginFrame_RHIThread(XrTime PredictedDisplayTime)
{
	// Acquire environment depth strictly between xrBeginFrame() and xrEndFrame() on the RHI thread.
	XrEnvironmentDepthProviderMETA LocalProvider = XR_NULL_HANDLE;
	XrSpace LocalTrackingSpace = XR_NULL_HANDLE;
	float WorldToMeters = 100.0f;
	uint32 LocalWidth = 0;
	uint32 LocalHeight = 0;
	int32 LocalImageCount = 0;
	{
		FScopeLock Lock(&DepthAcquireMutex);
		if (!bEnvironmentDepthActiveForRHI || DepthProviderForRHI == XR_NULL_HANDLE || DepthAcquireTrackingSpace == XR_NULL_HANDLE)
		{
			return;
		}
		LocalProvider = DepthProviderForRHI;
		LocalTrackingSpace = DepthAcquireTrackingSpace;
		WorldToMeters = DepthAcquireWorldToMeters;
		LocalWidth = DepthSwapchainWidthForRHI;
		LocalHeight = DepthSwapchainHeightForRHI;
		LocalImageCount = DepthSwapchainImageCountForRHI;
	}

	if (!pfnAcquireEnvironmentDepthImageMETA || PredictedDisplayTime <= 0)
	{
		return;
	}

	XrEnvironmentDepthImageAcquireInfoMETA AcquireInfo{ XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_ACQUIRE_INFO_META };
	AcquireInfo.space = LocalTrackingSpace;
	AcquireInfo.displayTime = PredictedDisplayTime;

	XrEnvironmentDepthImageMETA DepthImage{ XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_META };
	DepthImage.views[0].type = XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META;
	DepthImage.views[1].type = XR_TYPE_ENVIRONMENT_DEPTH_IMAGE_VIEW_META;

	const XrResult Res = pfnAcquireEnvironmentDepthImageMETA(LocalProvider, &AcquireInfo, &DepthImage);
	if (Res != XR_SUCCESS)
	{
		// Invalidate cached frame on XR_ENVIRONMENT_DEPTH_NOT_AVAILABLE_META or any error so consumers never read stale frames.
		FScopeLock Lock(&DepthFrameMutex);
		LatestDepthFrame.bValid = false;
		return;
	}

	FOpenXRMetaQuestEnvironmentDepthFrame Frame;
	Frame.bValid = true;
	Frame.SwapchainIndex = static_cast<int32>(DepthImage.swapchainIndex);
	Frame.SwapchainImageCount = LocalImageCount;
	Frame.PredictedDisplayTime = static_cast<int64>(PredictedDisplayTime);
	Frame.Width = static_cast<int32>(LocalWidth);
	Frame.Height = static_cast<int32>(LocalHeight);
	Frame.NearZ = DepthImage.nearZ;
	Frame.FarZ = DepthImage.farZ;

	auto ConvertView = [WorldToMeters](const XrEnvironmentDepthImageViewMETA& Src, FOpenXRMetaQuestEnvironmentDepthView& Dst)
	{
		Dst.Pose = ToFTransform(Src.pose, WorldToMeters);
		Dst.FovLeft = Src.fov.angleLeft;
		Dst.FovRight = Src.fov.angleRight;
		Dst.FovUp = Src.fov.angleUp;
		Dst.FovDown = Src.fov.angleDown;
	};
	ConvertView(DepthImage.views[0], Frame.LeftView);
	ConvertView(DepthImage.views[1], Frame.RightView);

	FScopeLock Lock(&DepthFrameMutex);
	LatestDepthFrame = Frame;
}

void FOpenXRMetaQuestModule::OnBeginRendering_GameThread(XrSession InSession, FSceneViewFamily& InViewFamily, TArrayView<const uint32> VisibleLayers)
{
	if (!bIsMetaQuestRuntime)
	{
		return;
	}
	TickAdaptiveScaling();
}

const void* FOpenXRMetaQuestModule::OnEndProjectionLayer_RHIThread(XrSession InSession, int32 InLayerIndex, const void* InNext, XrCompositionLayerFlags& OutFlags)
{
	// Atomically snapshot GameThread desired passthrough state ONCE per frame into RHI-thread-only storage
	// so projection alpha flags and UpdateCompositionLayers_RHIThread() always agree and xrEndFrame() never races.
	bPassthroughSubmittedThisFrame = false;
	FMemory::Memzero(PassthroughSubmissionLayerRHI);

	{
		FScopeLock Lock(&PassthroughRHIMutex);
		if (bPassthroughDesiredActiveRHI && PassthroughDesiredLayerHandleRHI != XR_NULL_HANDLE)
		{
			bPassthroughSubmittedThisFrame = true;
			PassthroughSubmittedPlacementThisFrame = PassthroughDesiredPlacementRHI;
			PassthroughSubmissionLayerRHI.type = XR_TYPE_COMPOSITION_LAYER_PASSTHROUGH_FB;
			PassthroughSubmissionLayerRHI.next = nullptr;
			PassthroughSubmissionLayerRHI.flags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
			PassthroughSubmissionLayerRHI.space = XR_NULL_HANDLE;
			PassthroughSubmissionLayerRHI.layerHandle = PassthroughDesiredLayerHandleRHI;
		}
	}

	if (bPassthroughSubmittedThisFrame && PassthroughSubmittedPlacementThisFrame == EOpenXRMetaQuestPassthroughPlacement::Underlay)
	{
		OutFlags |= XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
	}
	return InNext;
}

void FOpenXRMetaQuestModule::UpdateCompositionLayers_RHIThread(XrSession InSession, TArray<XrCompositionLayerBaseHeader*>& Headers)
{
	// Use the immutable RHI-thread snapshot captured in OnEndProjectionLayer_RHIThread (no lock needed;
	// only the RHI submission thread touches PassthroughSubmissionLayerRHI).
	if (!bPassthroughSubmittedThisFrame || PassthroughSubmissionLayerRHI.layerHandle == XR_NULL_HANDLE)
	{
		return;
	}

	XrCompositionLayerBaseHeader* LayerHeader = reinterpret_cast<XrCompositionLayerBaseHeader*>(&PassthroughSubmissionLayerRHI);
	if (PassthroughSubmittedPlacementThisFrame == EOpenXRMetaQuestPassthroughPlacement::Underlay)
	{
		Headers.Insert(LayerHeader, 0);
	}
	else
	{
		Headers.Add(LayerHeader);
	}
}

bool FOpenXRMetaQuestModule::GetInteractionProfiles(XrInstance InInstance, TArray<FString>& OutKeyPrefixes, TArray<XrPath>& OutPaths, TArray<bool>& OutHasHaptics)
{
	const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
	if (!bTouchPlusSupported || (Settings && !Settings->bEnableTouchPlusProfile) || TouchPlusProfilePath == XR_NULL_PATH)
	{
		return false;
	}

	OutKeyPrefixes.Add(TEXT("MetaTouchPlus"));
	OutPaths.Add(TouchPlusProfilePath);
	OutHasHaptics.Add(true);
	return true;
}

bool FOpenXRMetaQuestModule::GetInputKeyOverrides(TArray<FInputKeyOpenXRProperties>& OutOverrides)
{
	const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
	if (!bTouchPlusSupported || (Settings && !Settings->bEnableTouchPlusProfile))
	{
		return false;
	}

	const FString ProfileName = TEXT("MetaTouchPlus");
	// Exact Khronos XR_META_touch_controller_plus component paths:
	// trigger/force (two-stage pressure), trigger/curl_meta, trigger/slide_meta, trigger/proximity_meta, thumb_meta/proximity_meta.
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Force.ToString(), ProfileName, TEXT("/user/hand/left/input/trigger/force") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Force.ToString(), ProfileName, TEXT("/user/hand/right/input/trigger/force") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Curl.ToString(), ProfileName, TEXT("/user/hand/left/input/trigger/curl_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Curl.ToString(), ProfileName, TEXT("/user/hand/right/input/trigger/curl_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Slide.ToString(), ProfileName, TEXT("/user/hand/left/input/trigger/slide_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Slide.ToString(), ProfileName, TEXT("/user/hand/right/input/trigger/slide_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Proximity.ToString(), ProfileName, TEXT("/user/hand/left/input/trigger/proximity_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Proximity.ToString(), ProfileName, TEXT("/user/hand/right/input/trigger/proximity_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Left_Thumb_Proximity.ToString(), ProfileName, TEXT("/user/hand/left/input/thumb_meta/proximity_meta") });
	OutOverrides.Add({ OpenXRMetaQuestKeys::TouchPlus_Right_Thumb_Proximity.ToString(), ProfileName, TEXT("/user/hand/right/input/thumb_meta/proximity_meta") });
	return true;
}

bool FOpenXRMetaQuestModule::GetControllerModel(XrInstance InInstance, XrPath InInteractionProfile, XrPath InDevicePath, FSoftObjectPath& OutPath)
{
	if (!bTouchPlusSupported || TouchPlusProfilePath == XR_NULL_PATH || InInteractionProfile != TouchPlusProfilePath)
	{
		return false;
	}

	// Fallback approximation using engine's built-in OculusTouchV3 meshes until a dedicated Touch Plus mesh asset is bundled.
	if (InDevicePath == LeftHandPath)
	{
		OutPath = FOpenXRAssetDirectory::OculusTouchV3Left;
		return true;
	}
	if (InDevicePath == RightHandPath)
	{
		OutPath = FOpenXRAssetDirectory::OculusTouchV3Right;
		return true;
	}
	return false;
}

void FOpenXRMetaQuestModule::GetControllerModelsForCooking(TArray<FSoftObjectPath>& OutPaths)
{
	OutPaths.AddUnique(FOpenXRAssetDirectory::OculusTouchV3Left);
	OutPaths.AddUnique(FOpenXRAssetDirectory::OculusTouchV3Right);
}

void FOpenXRMetaQuestModule::RefreshSupportedDisplayRates()
{
	if (!bDisplayRefreshRateSupported || Session == XR_NULL_HANDLE || !pfnEnumerateDisplayRefreshRatesFB || !pfnGetDisplayRefreshRateFB)
	{
		return;
	}

	TArray<float> NewRates;
	uint32_t RateCount = 0;
	if (XR_SUCCEEDED(pfnEnumerateDisplayRefreshRatesFB(Session, 0, &RateCount, nullptr)) && RateCount > 0)
	{
		NewRates.SetNumZeroed(RateCount);
		if (!XR_SUCCEEDED(pfnEnumerateDisplayRefreshRatesFB(Session, RateCount, &RateCount, NewRates.GetData())))
		{
			NewRates.Reset();
		}
	}

	float Current = 0.0f;
	const bool bGotCurrent = XR_SUCCEEDED(pfnGetDisplayRefreshRateFB(Session, &Current)) && Current > 0.0f;

	{
		FScopeLock Lock(&DisplayStateMutex);
		SupportedRefreshRates = MoveTemp(NewRates);
		if (bGotCurrent)
		{
			ConfirmedRefreshRate = Current;
		}
	}
}

void FOpenXRMetaQuestModule::ApplySessionSettings()
{
	if (!bIsMetaQuestRuntime || Session == XR_NULL_HANDLE)
	{
		return;
	}

	const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
	const bool bFirstSession = !bHasAppliedInitialSettings;
	bHasAppliedInitialSettings = true;

	// Refresh rate: preserve user Blueprint request across session restarts; on first session prefer CVar >= 0 else Project Settings.
	float TargetRefresh = RequestedRefreshRate;
	if (bFirstSession || TargetRefresh <= 0.0f)
	{
		TargetRefresh = (CVarMetaQuestRefreshRate->GetFloat() > 0.0f)
			? CVarMetaQuestRefreshRate->GetFloat()
			: (Settings ? Settings->DefaultRefreshRate : 90.0f);
	}
	if (TargetRefresh > 0.0f && bDisplayRefreshRateSupported)
	{
		RequestDisplayRefreshRate(TargetRefresh);
	}

	// CPU / GPU performance hints
	if (bPerformanceSettingsSupported)
	{
		const EOpenXRMetaQuestPerfLevel TargetCPU = (!bFirstSession && bHasRequestedCPULevel)
			? RequestedCPULevel
			: ((CVarMetaQuestCPULevel->GetInt() >= 0)
				? static_cast<EOpenXRMetaQuestPerfLevel>(FMath::Clamp(CVarMetaQuestCPULevel->GetInt(), 0, 3))
				: (Settings ? Settings->DefaultCPULevel : EOpenXRMetaQuestPerfLevel::SustainedHigh));
		SetPerformanceLevel(EOpenXRMetaQuestPerfDomain::CPU, TargetCPU);

		const EOpenXRMetaQuestPerfLevel TargetGPU = (!bFirstSession && bHasRequestedGPULevel)
			? RequestedGPULevel
			: ((CVarMetaQuestGPULevel->GetInt() >= 0)
				? static_cast<EOpenXRMetaQuestPerfLevel>(FMath::Clamp(CVarMetaQuestGPULevel->GetInt(), 0, 3))
				: (Settings ? Settings->DefaultGPULevel : EOpenXRMetaQuestPerfLevel::SustainedHigh));
		SetPerformanceLevel(EOpenXRMetaQuestPerfDomain::GPU, TargetGPU);
	}

	// Color space
	if (bColorSpaceSupported)
	{
		const EOpenXRMetaQuestColorSpace TargetColorSpace = (!bFirstSession && bHasRequestedColorSpace)
			? RequestedColorSpace
			: ((CVarMetaQuestColorSpace->GetInt() >= 0)
				? static_cast<EOpenXRMetaQuestColorSpace>(FMath::Clamp(CVarMetaQuestColorSpace->GetInt(), 0, 7))
				: (Settings ? Settings->DefaultColorSpace : EOpenXRMetaQuestColorSpace::Rec709));
		SetColorSpace(TargetColorSpace);
	}

	// Passthrough
	const bool bWantPassthrough = (!bFirstSession && bHasRequestedPassthrough)
		? bRequestedPassthroughActive
		: ((CVarMetaQuestPassthrough->GetInt() >= 0)
			? (CVarMetaQuestPassthrough->GetInt() > 0)
			: (Settings && Settings->bAutoStartPassthrough));
	if (bWantPassthrough && bPassthroughSupported)
	{
		const int32 PlacementCVar = CVarMetaQuestPassthroughPlacement->GetInt();
		const EOpenXRMetaQuestPassthroughPlacement Placement = (!bFirstSession && bHasRequestedPassthrough)
			? PassthroughPlacement
			: ((PlacementCVar >= 0)
				? ((PlacementCVar == 1) ? EOpenXRMetaQuestPassthroughPlacement::Overlay : EOpenXRMetaQuestPassthroughPlacement::Underlay)
				: (Settings ? Settings->DefaultPassthroughPlacement : EOpenXRMetaQuestPassthroughPlacement::Underlay));
		StartPassthrough(Placement);
	}

	// Environment depth (only auto-start if explicitly requested via bAutoStartEnvironmentDepth or CVar;
	// Horizon OS requires runtime USE_SCENE consent first).
	const bool bWantDepth = (CVarMetaQuestEnvironmentDepth->GetInt() >= 0)
		? (CVarMetaQuestEnvironmentDepth->GetInt() > 0)
		: (Settings && Settings->bEnableEnvironmentDepth && Settings->bAutoStartEnvironmentDepth);
	if (bWantDepth && bEnvironmentDepthSupported)
	{
		StartEnvironmentDepth(Settings ? Settings->bEnvironmentDepthHandRemoval : true);
	}

	// Application SpaceWarp (runtime synthesis toggle only; requires cook-time r.Velocity.DirectlyRenderOpenXRMotionVectors=1)
	const bool bWantSpaceWarp = (CVarMetaQuestSpaceWarp->GetInt() >= 0)
		? (CVarMetaQuestSpaceWarp->GetInt() > 0)
		: (Settings && Settings->bEnableSpaceWarp);
	if (bWantSpaceWarp)
	{
		SetSpaceWarpEnabled(true);
	}

	// Initialize adaptive scaler state from current foveation CVar
	int32 InitialFov = 2;
	if (IConsoleVariable* FovVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationLevel")))
	{
		InitialFov = FMath::Clamp(FovVar->GetInt(), 0, 3);
	}
	AdaptiveScaler.Reset(1.0f, InitialFov);
}

void FOpenXRMetaQuestModule::RestoreScreenPercentageOverride()
{
	if (!bAppliedScreenPercentageOverride)
	{
		return;
	}

	if (IConsoleVariable* ScreenPctVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage")))
	{
		ScreenPctVar->Set(SavedScreenPercentage, ECVF_SetByCode);
	}
	bAppliedScreenPercentageOverride = false;
}

void FOpenXRMetaQuestModule::TickAdaptiveScaling()
{
	if (Session == XR_NULL_HANDLE)
	{
		return;
	}

	const UOpenXRMetaQuestSettings* Settings = GetDefault<UOpenXRMetaQuestSettings>();
	const bool bDynResEnabled = bDynamicResRuntimeOverrideSet
		? bDynamicResRuntimeOverride
		: ((CVarMetaQuestDynamicResolution->GetInt() >= 0)
			? (CVarMetaQuestDynamicResolution->GetInt() > 0)
			: (Settings && Settings->bEnableDynamicResolution));

	bool bAdaptFovEnabled = (CVarMetaQuestAdaptiveFoveation->GetInt() >= 0)
		? (CVarMetaQuestAdaptiveFoveation->GetInt() > 0)
		: (Settings && Settings->bEnableAdaptiveFoveation);

	// Avoid fighting Horizon OS's built-in GPU-driven dynamic foveation when xr.OpenXRFBFoveationDynamic is active.
	if (bAdaptFovEnabled)
	{
		if (IConsoleVariable* RuntimeDynFovVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationDynamic")))
		{
			if (RuntimeDynFovVar->GetBool())
			{
				bAdaptFovEnabled = false;
			}
		}
	}

	if (!bDynResEnabled)
	{
		RestoreScreenPercentageOverride();
	}

	if (!bDynResEnabled && !bAdaptFovEnabled)
	{
		return;
	}

	const uint32 GPUCycles = RHIGetGPUFrameCycles();
	if (GPUCycles == 0)
	{
		++ConsecutiveZeroGPUFrameCount;
		if (!bLoggedZeroGPUTimeWarning && ConsecutiveZeroGPUFrameCount == 60)
		{
			bLoggedZeroGPUTimeWarning = true;
			UE_LOG(LogOpenXRMetaQuest, Warning,
				TEXT("Adaptive scaling received 60 consecutive zero GPU timestamp samples (RHIGetGPUFrameCycles()==0). Verify r.Android.SupportsTimestampQueries=1 is active on this device profile."));
		}
		return;
	}
	ConsecutiveZeroGPUFrameCount = 0;

	const float GPUTimeMs = static_cast<float>(FPlatformTime::ToMilliseconds(GPUCycles));

	FOpenXRMetaQuestAdaptiveScaleConfig Config;
	Config.bEnableDynamicResolution = bDynResEnabled;
	Config.bEnableAdaptiveFoveation = bAdaptFovEnabled;
	Config.MinResolutionScale = bDynamicResRuntimeOverrideSet
		? DynamicResMinOverride
		: ((CVarMetaQuestMinResScale->GetFloat() > 0.0f) ? CVarMetaQuestMinResScale->GetFloat() : (Settings ? Settings->MinResolutionScale : 0.75f));
	// Strictly <= 1.0f for xr.MobilePrimaryScalingMode=2 RawOutput safety.
	Config.MaxResolutionScale = FMath::Min(1.0f, bDynamicResRuntimeOverrideSet
		? DynamicResMaxOverride
		: ((CVarMetaQuestMaxResScale->GetFloat() > 0.0f) ? CVarMetaQuestMaxResScale->GetFloat() : (Settings ? Settings->MaxResolutionScale : 1.0f)));
	Config.TargetGPUBudgetFraction = Settings ? Settings->TargetGPUBudgetFraction : 0.85f;

	const float ActiveHz = GetDisplayRefreshRate();
	const FOpenXRMetaQuestAdaptiveScaleStepResult Step = AdaptiveScaler.Update(GPUTimeMs, ActiveHz, Config);

	if (bDynResEnabled && Step.bScaleChanged)
	{
		if (IConsoleVariable* ScreenPctVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.ScreenPercentage")))
		{
			if (!bAppliedScreenPercentageOverride)
			{
				SavedScreenPercentage = ScreenPctVar->GetFloat();
				bAppliedScreenPercentageOverride = true;
			}
			ScreenPctVar->Set(Step.ResolutionScale * 100.0f, ECVF_SetByCode);
		}
	}

	if (bAdaptFovEnabled && Step.bFoveationChanged)
	{
		if (IConsoleVariable* FovVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationLevel")))
		{
			FovVar->Set(Step.FoveationLevel, ECVF_SetByCode);
		}
	}
}

void FOpenXRMetaQuestModule::SyncPassthroughDesiredRHIState()
{
	FScopeLock Lock(&PassthroughRHIMutex);
	bPassthroughDesiredActiveRHI = bPassthroughRunning && (PassthroughLayerHandle != XR_NULL_HANDLE);
	PassthroughDesiredPlacementRHI = PassthroughPlacement;
	PassthroughDesiredLayerHandleRHI = bPassthroughDesiredActiveRHI ? PassthroughLayerHandle : XR_NULL_HANDLE;
}

void FOpenXRMetaQuestModule::DestroyPassthroughResources(bool bFlushRenderThread)
{
	// 1. Stop new submissions from picking up the handle BEFORE flushing the RHI thread.
	bPassthroughRunning = false;
	SyncPassthroughDesiredRHIState();

	// 2. Ensure no in-flight xrEndFrame() on the RHI thread still references PassthroughLayerHandle.
	if (bFlushRenderThread && (PassthroughLayerHandle != XR_NULL_HANDLE || PassthroughHandle != XR_NULL_HANDLE))
	{
		FlushRenderingCommands();
	}

	// 3. Destroy layer before parent passthrough handle per XR_FB_passthrough spec.
	if (PassthroughLayerHandle != XR_NULL_HANDLE && pfnDestroyPassthroughLayerFB)
	{
		pfnDestroyPassthroughLayerFB(PassthroughLayerHandle);
		PassthroughLayerHandle = XR_NULL_HANDLE;
	}
	if (PassthroughHandle != XR_NULL_HANDLE && pfnDestroyPassthroughFB)
	{
		pfnDestroyPassthroughFB(PassthroughHandle);
		PassthroughHandle = XR_NULL_HANDLE;
	}
}

void FOpenXRMetaQuestModule::DestroyEnvironmentDepthResources(bool bFlushRenderThread)
{
	// 1. Disable RHI acquisition before flushing so PostBeginFrame_RHIThread won't touch the provider.
	bEnvironmentDepthRunning = false;
	{
		FScopeLock Lock(&DepthAcquireMutex);
		bEnvironmentDepthActiveForRHI = false;
		DepthProviderForRHI = XR_NULL_HANDLE;
		DepthSwapchainWidthForRHI = 0;
		DepthSwapchainHeightForRHI = 0;
		DepthSwapchainImageCountForRHI = 0;
	}

	if (bFlushRenderThread && (DepthProviderHandle != XR_NULL_HANDLE || DepthSwapchainHandle != XR_NULL_HANDLE))
	{
		FlushRenderingCommands();
	}

	{
		FScopeLock Lock(&DepthFrameMutex);
		LatestDepthFrame = FOpenXRMetaQuestEnvironmentDepthFrame();
		EnvironmentDepthTextures.Reset();
	}

	if (DepthProviderHandle != XR_NULL_HANDLE && pfnStopEnvironmentDepthProviderMETA)
	{
		pfnStopEnvironmentDepthProviderMETA(DepthProviderHandle);
	}
	if (DepthSwapchainHandle != XR_NULL_HANDLE && pfnDestroyEnvironmentDepthSwapchainMETA)
	{
		pfnDestroyEnvironmentDepthSwapchainMETA(DepthSwapchainHandle);
		DepthSwapchainHandle = XR_NULL_HANDLE;
	}
	if (DepthProviderHandle != XR_NULL_HANDLE && pfnDestroyEnvironmentDepthProviderMETA)
	{
		pfnDestroyEnvironmentDepthProviderMETA(DepthProviderHandle);
		DepthProviderHandle = XR_NULL_HANDLE;
	}
	DepthSwapchainWidth = 0;
	DepthSwapchainHeight = 0;
}

FOpenXRMetaQuestCapabilities FOpenXRMetaQuestModule::GetCapabilities() const
{
	FOpenXRMetaQuestCapabilities Caps;
	Caps.bSessionActive = (Session != XR_NULL_HANDLE);
	Caps.bDisplayRefreshRateSupported = bDisplayRefreshRateSupported;
	Caps.bPerformanceSettingsSupported = bPerformanceSettingsSupported;
	Caps.bThermalQuerySupported = bThermalQuerySupported;
	Caps.bColorSpaceSupported = bColorSpaceSupported;
	Caps.bPassthroughSupported = bPassthroughSupported;
	Caps.bColorPassthroughSupported = bColorPassthroughSupported;
	Caps.bEnvironmentDepthSupported = bEnvironmentDepthSupported;
	Caps.bEnvironmentDepthHandRemovalSupported = bEnvironmentDepthHandRemovalSupported;
	Caps.bTouchPlusSupported = bTouchPlusSupported;
	{
		FScopeLock Lock(&DisplayStateMutex);
		Caps.CurrentRefreshRate = ConfirmedRefreshRate;
		Caps.SupportedRefreshRates = SupportedRefreshRates;
	}
	return Caps;
}

TArray<float> FOpenXRMetaQuestModule::GetSupportedDisplayRefreshRates() const
{
	FScopeLock Lock(&DisplayStateMutex);
	return SupportedRefreshRates;
}

float FOpenXRMetaQuestModule::GetDisplayRefreshRate() const
{
	if (bDisplayRefreshRateSupported && Session != XR_NULL_HANDLE && pfnGetDisplayRefreshRateFB)
	{
		float Rate = 0.0f;
		if (XR_SUCCEEDED(pfnGetDisplayRefreshRateFB(Session, &Rate)) && Rate > 0.0f)
		{
			return Rate;
		}
	}
	FScopeLock Lock(&DisplayStateMutex);
	return ConfirmedRefreshRate;
}

bool FOpenXRMetaQuestModule::RequestDisplayRefreshRate(float RefreshRateHz)
{
	if (!bDisplayRefreshRateSupported || Session == XR_NULL_HANDLE || !pfnRequestDisplayRefreshRateFB)
	{
		return false;
	}

	bool bNeedRefresh = false;
	{
		FScopeLock Lock(&DisplayStateMutex);
		bNeedRefresh = SupportedRefreshRates.IsEmpty();
	}
	if (bNeedRefresh)
	{
		RefreshSupportedDisplayRates();
	}

	float ChosenRate = RefreshRateHz;
	{
		FScopeLock Lock(&DisplayStateMutex);
		if (RefreshRateHz > 0.0f && !SupportedRefreshRates.IsEmpty())
		{
			float BestRate = SupportedRefreshRates[0];
			float BestDiff = FMath::Abs(BestRate - RefreshRateHz);
			for (float Candidate : SupportedRefreshRates)
			{
				const float Diff = FMath::Abs(Candidate - RefreshRateHz);
				if (Diff < BestDiff)
				{
					BestDiff = Diff;
					BestRate = Candidate;
				}
			}
			ChosenRate = BestRate;
		}
	}

	const XrResult Res = pfnRequestDisplayRefreshRateFB(Session, ChosenRate);
	if (XR_SUCCEEDED(Res))
	{
		RequestedRefreshRate = ChosenRate;
		// Do not optimistically overwrite ConfirmedRefreshRate; query runtime or wait for DISPLAY_REFRESH_RATE_CHANGED_FB.
		float Actual = 0.0f;
		if (pfnGetDisplayRefreshRateFB && XR_SUCCEEDED(pfnGetDisplayRefreshRateFB(Session, &Actual)) && Actual > 0.0f)
		{
			FScopeLock Lock(&DisplayStateMutex);
			ConfirmedRefreshRate = Actual;
		}
		UE_LOG(LogOpenXRMetaQuest, Log, TEXT("Requested display refresh rate %.1f Hz (input %.1f Hz)"), ChosenRate, RefreshRateHz);
		return true;
	}

	UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrRequestDisplayRefreshRateFB(%.1f) failed: %s"), ChosenRate, OpenXRResultToString(Res));
	return false;
}

bool FOpenXRMetaQuestModule::SetPerformanceLevel(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestPerfLevel Level)
{
	if (!bPerformanceSettingsSupported || Session == XR_NULL_HANDLE || !pfnPerfSettingsSetPerformanceLevelEXT)
	{
		return false;
	}

	const XrResult Res = pfnPerfSettingsSetPerformanceLevelEXT(Session, ToXrPerfDomain(Domain), ToXrPerfLevel(Level));
	if (XR_SUCCEEDED(Res))
	{
		if (Domain == EOpenXRMetaQuestPerfDomain::CPU)
		{
			bHasRequestedCPULevel = true;
			RequestedCPULevel = Level;
		}
		else
		{
			bHasRequestedGPULevel = true;
			RequestedGPULevel = Level;
		}
		return true;
	}

	UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPerfSettingsSetPerformanceLevelEXT failed: %s"), OpenXRResultToString(Res));
	return false;
}

bool FOpenXRMetaQuestModule::GetThermalTrend(
	EOpenXRMetaQuestPerfDomain Domain,
	EOpenXRMetaQuestThermalNotificationLevel& OutNotificationLevel,
	float& OutTempHeadroom,
	float& OutTempSlope) const
{
	OutNotificationLevel = EOpenXRMetaQuestThermalNotificationLevel::Normal;
	OutTempHeadroom = 0.0f;
	OutTempSlope = 0.0f;

	if (!bThermalQuerySupported || Session == XR_NULL_HANDLE || !pfnThermalGetTemperatureTrendEXT)
	{
		return false;
	}

	XrPerfSettingsNotificationLevelEXT XrLevel = XR_PERF_SETTINGS_NOTIF_LEVEL_NORMAL_EXT;
	const XrResult Res = pfnThermalGetTemperatureTrendEXT(
		Session,
		ToXrPerfDomain(Domain),
		&XrLevel,
		&OutTempHeadroom,
		&OutTempSlope);
	if (XR_SUCCEEDED(Res))
	{
		OutNotificationLevel = FromXrThermalNotificationLevel(XrLevel);
		return true;
	}

	return false;
}

TArray<EOpenXRMetaQuestColorSpace> FOpenXRMetaQuestModule::GetSupportedColorSpaces() const
{
	TArray<EOpenXRMetaQuestColorSpace> Result;
	if (!bColorSpaceSupported || Session == XR_NULL_HANDLE || !pfnEnumerateColorSpacesFB)
	{
		return Result;
	}

	uint32_t Count = 0;
	if (XR_SUCCEEDED(pfnEnumerateColorSpacesFB(Session, 0, &Count, nullptr)) && Count > 0)
	{
		TArray<XrColorSpaceFB> RawSpaces;
		RawSpaces.SetNumZeroed(Count);
		if (XR_SUCCEEDED(pfnEnumerateColorSpacesFB(Session, Count, &Count, RawSpaces.GetData())))
		{
			Result.Reserve(Count);
			for (XrColorSpaceFB Raw : RawSpaces)
			{
				EOpenXRMetaQuestColorSpace Mapped;
				if (TryFromXrColorSpace(Raw, Mapped))
				{
					Result.AddUnique(Mapped);
				}
			}
		}
	}
	return Result;
}

bool FOpenXRMetaQuestModule::SetColorSpace(EOpenXRMetaQuestColorSpace ColorSpace)
{
	if (!bColorSpaceSupported || Session == XR_NULL_HANDLE || !pfnSetColorSpaceFB)
	{
		return false;
	}

	const TArray<EOpenXRMetaQuestColorSpace> Supported = GetSupportedColorSpaces();
	if (!Supported.IsEmpty() && !Supported.Contains(ColorSpace))
	{
		UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("Requested color space %d is not in runtime-supported set (%d spaces)."),
			static_cast<int32>(ColorSpace), Supported.Num());
		return false;
	}

	const XrResult Res = pfnSetColorSpaceFB(Session, ToXrColorSpace(ColorSpace));
	if (XR_SUCCEEDED(Res))
	{
		bHasRequestedColorSpace = true;
		RequestedColorSpace = ColorSpace;
		return true;
	}

	UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrSetColorSpaceFB(%d) failed: %s"),
		static_cast<int32>(ColorSpace), OpenXRResultToString(Res));
	return false;
}

bool FOpenXRMetaQuestModule::StartPassthrough(EOpenXRMetaQuestPassthroughPlacement Placement)
{
	if (!bPassthroughSupported || Session == XR_NULL_HANDLE || !pfnCreatePassthroughFB || !pfnCreatePassthroughLayerFB || !pfnPassthroughStartFB)
	{
		return false;
	}

	if (Placement == EOpenXRMetaQuestPassthroughPlacement::Underlay)
	{
		const IConsoleVariable* PropagateAlphaVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Mobile.PropagateAlpha"));
		const IConsoleVariable* InvertAlphaVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRInvertAlpha"));
		const IConsoleVariable* InvertPassVar = IConsoleManager::Get().FindConsoleVariable(TEXT("OpenXR.AlphaInvertPass"));
		if (!PropagateAlphaVar || !PropagateAlphaVar->GetBool())
		{
			UE_LOG(LogOpenXRMetaQuest, Warning,
				TEXT("StartPassthrough(Underlay): r.Mobile.PropagateAlpha is 0! Underlay passthrough requires r.Mobile.PropagateAlpha=1 in DefaultEngine.ini (cooked) and a transparent clear color."));
		}
		if ((!InvertAlphaVar || !InvertAlphaVar->GetBool()) && (!InvertPassVar || !InvertPassVar->GetBool()))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning,
				TEXT("StartPassthrough(Underlay): neither xr.OpenXRInvertAlpha=1 nor OpenXR.AlphaInvertPass=1 is enabled; UE alpha convention may invert passthrough transparency."));
		}
	}

	PassthroughPlacement = Placement;

	if (PassthroughHandle == XR_NULL_HANDLE)
	{
		XrPassthroughCreateInfoFB CreateInfo{ XR_TYPE_PASSTHROUGH_CREATE_INFO_FB };
		CreateInfo.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
		const XrResult Res = pfnCreatePassthroughFB(Session, &CreateInfo, &PassthroughHandle);
		if (!XR_SUCCEEDED(Res))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrCreatePassthroughFB failed: %s"), OpenXRResultToString(Res));
			PassthroughHandle = XR_NULL_HANDLE;
			return false;
		}
	}
	else
	{
		const XrResult StartRes = pfnPassthroughStartFB(PassthroughHandle);
		if (!XR_SUCCEEDED(StartRes) && StartRes != XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB)
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPassthroughStartFB failed: %s"), OpenXRResultToString(StartRes));
			return false;
		}
	}

	if (PassthroughLayerHandle == XR_NULL_HANDLE)
	{
		XrPassthroughLayerCreateInfoFB LayerInfo{ XR_TYPE_PASSTHROUGH_LAYER_CREATE_INFO_FB };
		LayerInfo.passthrough = PassthroughHandle;
		LayerInfo.flags = XR_PASSTHROUGH_IS_RUNNING_AT_CREATION_BIT_FB;
		LayerInfo.purpose = XR_PASSTHROUGH_LAYER_PURPOSE_RECONSTRUCTION_FB;
		const XrResult Res = pfnCreatePassthroughLayerFB(Session, &LayerInfo, &PassthroughLayerHandle);
		if (!XR_SUCCEEDED(Res))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrCreatePassthroughLayerFB failed: %s"), OpenXRResultToString(Res));
			DestroyPassthroughResources(/*bFlushRenderThread=*/false);
			return false;
		}
	}
	else if (pfnPassthroughLayerResumeFB)
	{
		const XrResult ResumeRes = pfnPassthroughLayerResumeFB(PassthroughLayerHandle);
		if (!XR_SUCCEEDED(ResumeRes) && ResumeRes != XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB)
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPassthroughLayerResumeFB failed: %s"), OpenXRResultToString(ResumeRes));
			return false;
		}
	}

	bPassthroughRunning = true;
	bHasRequestedPassthrough = true;
	bRequestedPassthroughActive = true;
	SyncPassthroughDesiredRHIState();
	return true;
}

bool FOpenXRMetaQuestModule::StopPassthrough()
{
	if (!bPassthroughRunning)
	{
		return true;
	}

	// Stop RHI submission FIRST and flush in-flight xrEndFrame() before pausing the layer handle.
	bPassthroughRunning = false;
	bHasRequestedPassthrough = true;
	bRequestedPassthroughActive = false;
	SyncPassthroughDesiredRHIState();
	FlushRenderingCommands();

	if (PassthroughLayerHandle != XR_NULL_HANDLE && pfnPassthroughLayerPauseFB)
	{
		const XrResult Res = pfnPassthroughLayerPauseFB(PassthroughLayerHandle);
		if (!XR_SUCCEEDED(Res) && Res != XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB)
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPassthroughLayerPauseFB failed: %s"), OpenXRResultToString(Res));
		}
	}
	if (PassthroughHandle != XR_NULL_HANDLE && pfnPassthroughPauseFB)
	{
		const XrResult Res = pfnPassthroughPauseFB(PassthroughHandle);
		if (!XR_SUCCEEDED(Res) && Res != XR_ERROR_UNEXPECTED_STATE_PASSTHROUGH_FB)
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPassthroughPauseFB failed: %s"), OpenXRResultToString(Res));
		}
	}

	return true;
}

bool FOpenXRMetaQuestModule::IsPassthroughActive() const
{
	return bPassthroughRunning && PassthroughLayerHandle != XR_NULL_HANDLE;
}

bool FOpenXRMetaQuestModule::SetPassthroughPlacement(EOpenXRMetaQuestPassthroughPlacement Placement)
{
	PassthroughPlacement = Placement;
	SyncPassthroughDesiredRHIState();
	return true;
}

bool FOpenXRMetaQuestModule::SetPassthroughStyle(const FOpenXRMetaQuestPassthroughStyle& Style)
{
	if (PassthroughLayerHandle == XR_NULL_HANDLE || !pfnPassthroughLayerSetStyleFB)
	{
		return false;
	}

	XrPassthroughStyleFB XrStyle{ XR_TYPE_PASSTHROUGH_STYLE_FB };
	XrStyle.textureOpacityFactor = FMath::Clamp(Style.Opacity, 0.0f, 1.0f);
	XrStyle.edgeColor = Style.bEnableEdgeRendering
		? XrColor4f{ Style.EdgeColor.R, Style.EdgeColor.G, Style.EdgeColor.B, Style.EdgeColor.A }
		: XrColor4f{ 0.0f, 0.0f, 0.0f, 0.0f };

	XrPassthroughBrightnessContrastSaturationFB Bcs{ XR_TYPE_PASSTHROUGH_BRIGHTNESS_CONTRAST_SATURATION_FB };
	if (Style.bApplyColorAdjustment)
	{
		Bcs.brightness = FMath::Clamp(Style.Brightness, -100.0f, 100.0f);
		Bcs.contrast = FMath::Clamp(Style.Contrast, 0.0f, 2.0f);
		Bcs.saturation = FMath::Clamp(Style.Saturation, 0.0f, 2.0f);
		XrStyle.next = &Bcs;
	}

	const XrResult Res = pfnPassthroughLayerSetStyleFB(PassthroughLayerHandle, &XrStyle);
	if (!XR_SUCCEEDED(Res))
	{
		UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrPassthroughLayerSetStyleFB failed: %s"), OpenXRResultToString(Res));
		return false;
	}
	return true;
}

bool FOpenXRMetaQuestModule::StartEnvironmentDepth(bool bRemoveHands)
{
	if (!bEnvironmentDepthSupported || Session == XR_NULL_HANDLE ||
		!pfnCreateEnvironmentDepthProviderMETA || !pfnCreateEnvironmentDepthSwapchainMETA ||
		!pfnStartEnvironmentDepthProviderMETA || !pfnGetEnvironmentDepthSwapchainStateMETA)
	{
		return false;
	}

	if (bEnvironmentDepthRunning)
	{
		if (bRemoveHands != bEnvironmentDepthHandRemovalActive)
		{
			SetEnvironmentDepthHandRemoval(bRemoveHands);
		}
		return true;
	}

	if (DepthProviderHandle == XR_NULL_HANDLE)
	{
		XrEnvironmentDepthProviderCreateInfoMETA CreateInfo{ XR_TYPE_ENVIRONMENT_DEPTH_PROVIDER_CREATE_INFO_META };
		const XrResult Res = pfnCreateEnvironmentDepthProviderMETA(Session, &CreateInfo, &DepthProviderHandle);
		if (!XR_SUCCEEDED(Res))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrCreateEnvironmentDepthProviderMETA failed: %s (check Horizon OS USE_SCENE runtime permission)"),
				OpenXRResultToString(Res));
			DepthProviderHandle = XR_NULL_HANDLE;
			return false;
		}
	}

	if (DepthSwapchainHandle == XR_NULL_HANDLE)
	{
		XrEnvironmentDepthSwapchainCreateInfoMETA SwapchainInfo{ XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_CREATE_INFO_META };
		const XrResult Res = pfnCreateEnvironmentDepthSwapchainMETA(DepthProviderHandle, &SwapchainInfo, &DepthSwapchainHandle);
		if (!XR_SUCCEEDED(Res))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrCreateEnvironmentDepthSwapchainMETA failed: %s"), OpenXRResultToString(Res));
			DestroyEnvironmentDepthResources(/*bFlushRenderThread=*/false);
			return false;
		}

		XrEnvironmentDepthSwapchainStateMETA State{ XR_TYPE_ENVIRONMENT_DEPTH_SWAPCHAIN_STATE_META };
		if (XR_SUCCEEDED(pfnGetEnvironmentDepthSwapchainStateMETA(DepthSwapchainHandle, &State)))
		{
			DepthSwapchainWidth = State.width;
			DepthSwapchainHeight = State.height;
		}

		// Enumerate & wrap Vulkan 2-layer D16_UNORM stereo environment depth swapchain images into RHI textures.
		TArray<FTextureRHIRef> WrappedTextures;
#if defined(OPENXRMETAQUEST_HAVE_VULKAN) && OPENXRMETAQUEST_HAVE_VULKAN
		if (pfnEnumerateEnvironmentDepthSwapchainImagesMETA && DepthSwapchainWidth > 0 && DepthSwapchainHeight > 0)
		{
			IVulkanDynamicRHI* VulkanRHI = (GDynamicRHI && GDynamicRHI->GetInterfaceType() == ERHIInterfaceType::Vulkan)
				? GetIVulkanDynamicRHI()
				: nullptr;
			uint32_t ImageCount = 0;
			if (VulkanRHI &&
				XR_SUCCEEDED(pfnEnumerateEnvironmentDepthSwapchainImagesMETA(DepthSwapchainHandle, 0, &ImageCount, nullptr)) &&
				ImageCount > 0)
			{
				TArray<XrSwapchainImageVulkanKHR> VkImages;
				VkImages.AddZeroed(ImageCount);
				for (XrSwapchainImageVulkanKHR& Img : VkImages)
				{
					Img.type = XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR;
					Img.next = nullptr;
				}
				if (XR_SUCCEEDED(pfnEnumerateEnvironmentDepthSwapchainImagesMETA(
					DepthSwapchainHandle, ImageCount, &ImageCount,
					reinterpret_cast<XrSwapchainImageBaseHeader*>(VkImages.GetData()))))
				{
					WrappedTextures.Reserve(ImageCount);
					for (uint32_t Idx = 0; Idx < ImageCount; ++Idx)
					{
						if (VkImages[Idx].image != VK_NULL_HANDLE)
						{
							WrappedTextures.Add(static_cast<FTextureRHIRef>(
								VulkanRHI->RHICreateTexture2DArrayFromResource(
									GPixelFormats[PF_ShadowDepth].UnrealFormat,
									DepthSwapchainWidth,
									DepthSwapchainHeight,
									2, 1, 1,
									VkImages[Idx].image,
									TexCreate_ShaderResource | TexCreate_DepthStencilTargetable,
									FClearValueBinding::DepthFar)));
						}
					}
				}
			}
		}
#endif
		{
			FScopeLock Lock(&DepthFrameMutex);
			EnvironmentDepthTextures = MoveTemp(WrappedTextures);
		}
	}

	if (bEnvironmentDepthHandRemovalSupported && pfnSetEnvironmentDepthHandRemovalMETA)
	{
		XrEnvironmentDepthHandRemovalSetInfoMETA HandInfo{ XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META };
		HandInfo.enabled = bRemoveHands ? XR_TRUE : XR_FALSE;
		pfnSetEnvironmentDepthHandRemovalMETA(DepthProviderHandle, &HandInfo);
		bEnvironmentDepthHandRemovalActive = bRemoveHands;
	}

	const XrResult StartRes = pfnStartEnvironmentDepthProviderMETA(DepthProviderHandle);
	if (!XR_SUCCEEDED(StartRes))
	{
		UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrStartEnvironmentDepthProviderMETA failed: %s"), OpenXRResultToString(StartRes));
		DestroyEnvironmentDepthResources(/*bFlushRenderThread=*/false);
		return false;
	}

	int32 NumTextures = 0;
	{
		FScopeLock Lock(&DepthFrameMutex);
		NumTextures = EnvironmentDepthTextures.Num();
	}

	bEnvironmentDepthRunning = true;
	{
		FScopeLock Lock(&DepthAcquireMutex);
		DepthProviderForRHI = DepthProviderHandle;
		DepthSwapchainWidthForRHI = DepthSwapchainWidth;
		DepthSwapchainHeightForRHI = DepthSwapchainHeight;
		DepthSwapchainImageCountForRHI = NumTextures;
		bEnvironmentDepthActiveForRHI = true;
	}

	UE_LOG(LogOpenXRMetaQuest, Log, TEXT("Started XR_META_environment_depth (%ux%u, SwapchainTextures=%d, HandRemoval=%d)"),
		DepthSwapchainWidth, DepthSwapchainHeight, NumTextures, bRemoveHands ? 1 : 0);
	return true;
}

bool FOpenXRMetaQuestModule::StopEnvironmentDepth()
{
	if (!bEnvironmentDepthRunning)
	{
		return true;
	}

	bEnvironmentDepthRunning = false;
	{
		FScopeLock Lock(&DepthAcquireMutex);
		bEnvironmentDepthActiveForRHI = false;
	}

	// Flush RHI thread so no in-flight PostBeginFrame_RHIThread() acquires while stopping.
	FlushRenderingCommands();

	{
		FScopeLock Lock(&DepthFrameMutex);
		LatestDepthFrame.bValid = false;
	}

	if (DepthProviderHandle != XR_NULL_HANDLE && pfnStopEnvironmentDepthProviderMETA)
	{
		const XrResult Res = pfnStopEnvironmentDepthProviderMETA(DepthProviderHandle);
		if (!XR_SUCCEEDED(Res))
		{
			UE_LOG(LogOpenXRMetaQuest, Warning, TEXT("xrStopEnvironmentDepthProviderMETA failed: %s"), OpenXRResultToString(Res));
		}
	}
	return true;
}

bool FOpenXRMetaQuestModule::IsEnvironmentDepthActive() const
{
	return bEnvironmentDepthRunning && DepthProviderHandle != XR_NULL_HANDLE;
}

bool FOpenXRMetaQuestModule::SetEnvironmentDepthHandRemoval(bool bRemoveHands)
{
	if (!bEnvironmentDepthHandRemovalSupported || DepthProviderHandle == XR_NULL_HANDLE || !pfnSetEnvironmentDepthHandRemovalMETA)
	{
		return false;
	}

	XrEnvironmentDepthHandRemovalSetInfoMETA HandInfo{ XR_TYPE_ENVIRONMENT_DEPTH_HAND_REMOVAL_SET_INFO_META };
	HandInfo.enabled = bRemoveHands ? XR_TRUE : XR_FALSE;
	if (XR_SUCCEEDED(pfnSetEnvironmentDepthHandRemovalMETA(DepthProviderHandle, &HandInfo)))
	{
		bEnvironmentDepthHandRemovalActive = bRemoveHands;
		return true;
	}
	return false;
}

bool FOpenXRMetaQuestModule::GetLatestEnvironmentDepthFrame(FOpenXRMetaQuestEnvironmentDepthFrame& OutFrame) const
{
	FScopeLock Lock(&DepthFrameMutex);
	OutFrame = LatestDepthFrame;
	return OutFrame.bValid;
}

FTextureRHIRef FOpenXRMetaQuestModule::GetEnvironmentDepthSwapchainTexture(int32 SwapchainIndex) const
{
	FScopeLock Lock(&DepthFrameMutex);
	return EnvironmentDepthTextures.IsValidIndex(SwapchainIndex) ? EnvironmentDepthTextures[SwapchainIndex] : FTextureRHIRef();
}

void FOpenXRMetaQuestModule::SetDynamicResolutionEnabled(bool bEnabled, float MinScale, float MaxScale)
{
	bDynamicResRuntimeOverrideSet = true;
	bDynamicResRuntimeOverride = bEnabled;
	DynamicResMinOverride = FMath::Clamp(MinScale, 0.5f, 1.0f);
	// xr.MobilePrimaryScalingMode=2 (RawOutput) only supports spatial upscaling <= 1.0 inside the allocated swapchain.
	if (MaxScale > 1.0f + 1e-3f)
	{
		UE_LOG(LogOpenXRMetaQuest, Warning,
			TEXT("SetDynamicResolutionEnabled: clamping MaxScale %.2f -> 1.00 (xr.MobilePrimaryScalingMode=2 RawOutput only supports <= 100%%; use xr.SecondaryScreenPercentage.HMDRenderTarget for supersampling)."),
			MaxScale);
	}
	DynamicResMaxOverride = FMath::Clamp(FMath::Max(DynamicResMinOverride, MaxScale), DynamicResMinOverride, 1.0f);

	if (!bEnabled)
	{
		RestoreScreenPercentageOverride();
	}
}

float FOpenXRMetaQuestModule::GetActiveDynamicResolutionScale() const
{
	return AdaptiveScaler.GetCurrentResolutionScale();
}

void FOpenXRMetaQuestModule::SetFoveationLevel(int32 Level, bool bDynamic)
{
	const int32 Clamped = FMath::Clamp(Level, 0, 3);
	if (IConsoleVariable* LevelVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationLevel")))
	{
		LevelVar->Set(Clamped, ECVF_SetByCode);
	}
	if (IConsoleVariable* DynVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationDynamic")))
	{
		DynVar->Set(bDynamic, ECVF_SetByCode);
	}
}

bool FOpenXRMetaQuestModule::SetSpaceWarpEnabled(bool bEnabled)
{
	// NEVER mutate cook-time ECVF_ReadOnly r.Velocity.DirectlyRenderOpenXRMotionVectors at runtime.
	if (bEnabled)
	{
		if (!PlatformSupportsOpenXRMotionVectors(GMaxRHIShaderPlatform))
		{
			UE_LOG(LogOpenXRMetaQuest, Error,
				TEXT("SetSpaceWarpEnabled(true) refused: project was not cooked with r.Velocity.DirectlyRenderOpenXRMotionVectors=1. Enable it in DefaultEngine.ini before cooking."));
			return false;
		}
		IOpenXRHMDModule* OpenXRHMDModule = IOpenXRHMDModule::IsAvailable() ? &IOpenXRHMDModule::Get() : nullptr;
		const bool bHasSynthesisExt = OpenXRHMDModule && (
			OpenXRHMDModule->IsExtensionEnabled(ANSI_TO_TCHAR(XR_FB_SPACE_WARP_EXTENSION_NAME)) ||
			OpenXRHMDModule->IsExtensionEnabled(ANSI_TO_TCHAR(XR_EXT_FRAME_SYNTHESIS_EXTENSION_NAME)));
		if (!bHasSynthesisExt)
		{
			UE_LOG(LogOpenXRMetaQuest, Warning,
				TEXT("SetSpaceWarpEnabled(true) refused: neither XR_FB_space_warp nor XR_EXT_frame_synthesis is enabled on this OpenXR instance."));
			return false;
		}
	}

	if (IConsoleVariable* SynthVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFrameSynthesis")))
	{
		SynthVar->Set(bEnabled, ECVF_SetByCode);
		return true;
	}
	return false;
}

FOpenXRMetaQuestSelfTestResult FOpenXRMetaQuestModule::RunHardwareSelfTest(bool bRequireActiveSession)
{
	// Strictly read-only diagnostic sweep (never mutates CPU/GPU levels, refresh rate, or renderer state).
	FOpenXRMetaQuestSelfTestResult Result;
	TArray<FString> Lines;

	auto Record = [&Result, &Lines](const TCHAR* CheckName, const TCHAR* Status, const FString& Detail)
	{
		if (FCString::Strcmp(Status, TEXT("PASS")) == 0)
		{
			++Result.PassedChecks;
		}
		else if (FCString::Strcmp(Status, TEXT("SKIP")) == 0)
		{
			++Result.SkippedChecks;
		}
		else
		{
			++Result.FailedChecks;
		}
		const FString Line = FString::Printf(TEXT("[MetaQuest3SelfTest] %-28s : %-4s | %s"), CheckName, Status, *Detail);
		Lines.Add(Line);
		UE_LOG(LogOpenXRMetaQuest, Display, TEXT("%s"), *Line);
	};

	// 1. OpenXR session check
	if (Session != XR_NULL_HANDLE)
	{
		Record(TEXT("OpenXRSession"), TEXT("PASS"),
			FString::Printf(TEXT("Active OpenXR session handle valid (IsMetaQuest=%d)"), bIsMetaQuestRuntime ? 1 : 0));
	}
	else if (bRequireActiveSession)
	{
		Record(TEXT("OpenXRSession"), TEXT("FAIL"), TEXT("No active OpenXR session (required for hardware self-test)"));
	}
	else
	{
		Record(TEXT("OpenXRSession"), TEXT("SKIP"), TEXT("No active OpenXR session (headless / editor mode)"));
	}

	// 2. Display refresh rate enumeration & current rate (read-only)
	if (bDisplayRefreshRateSupported && Session != XR_NULL_HANDLE)
	{
		RefreshSupportedDisplayRates();
		const TArray<float> Rates = GetSupportedDisplayRefreshRates();
		const float CurrentHz = GetDisplayRefreshRate();
		const bool bOk = !Rates.IsEmpty() && CurrentHz > 0.0f;
		Record(TEXT("DisplayRefreshRate"), bOk ? TEXT("PASS") : TEXT("FAIL"),
			FString::Printf(TEXT("Current=%.1fHz SupportedCount=%d"), CurrentHz, Rates.Num()));
	}
	else
	{
		Record(TEXT("DisplayRefreshRate"), TEXT("SKIP"), TEXT("XR_FB_display_refresh_rate not active"));
	}

	// 3. Performance settings capability check (read-only)
	if (bPerformanceSettingsSupported && Session != XR_NULL_HANDLE)
	{
		Record(TEXT("PerformanceSettings"), TEXT("PASS"), TEXT("XR_EXT_performance_settings proc loaded and active"));
	}
	else
	{
		Record(TEXT("PerformanceSettings"), TEXT("SKIP"), TEXT("XR_EXT_performance_settings not active"));
	}

	// 4. Thermal query (Khronos XR_EXT_thermal_query: headroom in deg C, slope in deg C/s)
	if (bThermalQuerySupported && Session != XR_NULL_HANDLE)
	{
		EOpenXRMetaQuestThermalNotificationLevel Level;
		float HeadroomC = 0.0f;
		float SlopeCPerSec = 0.0f;
		const bool bOk = GetThermalTrend(EOpenXRMetaQuestPerfDomain::GPU, Level, HeadroomC, SlopeCPerSec);
		Record(TEXT("ThermalQueryGPU"), bOk ? TEXT("PASS") : TEXT("FAIL"),
			FString::Printf(TEXT("Level=%d Headroom=%.2fC Slope=%.3fC/s"), static_cast<int32>(Level), HeadroomC, SlopeCPerSec));
	}
	else
	{
		Record(TEXT("ThermalQueryGPU"), TEXT("SKIP"), TEXT("XR_EXT_thermal_query not active"));
	}

	// 5. Color space enumeration (read-only)
	if (bColorSpaceSupported && Session != XR_NULL_HANDLE)
	{
		const TArray<EOpenXRMetaQuestColorSpace> Spaces = GetSupportedColorSpaces();
		const bool bOk = !Spaces.IsEmpty();
		Record(TEXT("ColorSpace"), bOk ? TEXT("PASS") : TEXT("FAIL"),
			FString::Printf(TEXT("SupportedSpaces=%d"), Spaces.Num()));
	}
	else
	{
		Record(TEXT("ColorSpace"), TEXT("SKIP"), TEXT("XR_FB_color_space not active"));
	}

	// 6. All 10 Touch Plus key registrations check
	const FKey AllTouchPlusKeys[] = {
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Force,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Force,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Curl,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Curl,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Slide,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Slide,
		OpenXRMetaQuestKeys::TouchPlus_Left_Trigger_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Right_Trigger_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Left_Thumb_Proximity,
		OpenXRMetaQuestKeys::TouchPlus_Right_Thumb_Proximity,
	};
	int32 RegisteredCount = 0;
	for (const FKey& Key : AllTouchPlusKeys)
	{
		if (EKeys::GetKeyDetails(Key).IsValid())
		{
			++RegisteredCount;
		}
	}
	const bool bAllKeysRegistered = (RegisteredCount == UE_ARRAY_COUNT(AllTouchPlusKeys));
	Record(TEXT("TouchPlusInputKeys"), bAllKeysRegistered ? TEXT("PASS") : TEXT("FAIL"),
		FString::Printf(TEXT("Registered=%d/%d RuntimeEnabled=%d"), RegisteredCount, static_cast<int32>(UE_ARRAY_COUNT(AllTouchPlusKeys)), bTouchPlusSupported ? 1 : 0));

	// 7. Passthrough & Underlay alpha pipeline check (read-only)
	if (bPassthroughSupported && Session != XR_NULL_HANDLE)
	{
		const IConsoleVariable* PropagateAlphaVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Mobile.PropagateAlpha"));
		const bool bPropagateAlpha = PropagateAlphaVar && PropagateAlphaVar->GetBool();
		const bool bUnderlayMissingAlpha = IsPassthroughActive() &&
			PassthroughPlacement == EOpenXRMetaQuestPassthroughPlacement::Underlay &&
			!bPropagateAlpha;
		Record(TEXT("Passthrough"), bUnderlayMissingAlpha ? TEXT("FAIL") : TEXT("PASS"),
			FString::Printf(TEXT("Color=%d Running=%d PropagateAlpha=%d"), bColorPassthroughSupported ? 1 : 0, IsPassthroughActive() ? 1 : 0, bPropagateAlpha ? 1 : 0));
	}
	else
	{
		Record(TEXT("Passthrough"), TEXT("SKIP"), TEXT("XR_FB_passthrough not active"));
	}

	// 8. Environment depth capability & GPU texture check (read-only)
	if (bEnvironmentDepthSupported && Session != XR_NULL_HANDLE)
	{
		int32 TexCount = 0;
		bool bValidFrame = false;
		{
			FScopeLock Lock(&DepthFrameMutex);
			TexCount = EnvironmentDepthTextures.Num();
			bValidFrame = LatestDepthFrame.bValid;
		}
		Record(TEXT("EnvironmentDepth"), TEXT("PASS"),
			FString::Printf(TEXT("HandRemoval=%d Running=%d Textures=%d LatestValid=%d"),
				bEnvironmentDepthHandRemovalSupported ? 1 : 0, IsEnvironmentDepthActive() ? 1 : 0, TexCount, bValidFrame ? 1 : 0));
	}
	else
	{
		Record(TEXT("EnvironmentDepth"), TEXT("SKIP"), TEXT("XR_META_environment_depth not active"));
	}

	// 9. Quest 3 renderer CVar verification
	const IConsoleVariable* FovLevelVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.OpenXRFBFoveationLevel"));
	const IConsoleVariable* VrsEnableVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.VRS.Enable"));
	const IConsoleVariable* ScaleModeVar = IConsoleManager::Get().FindConsoleVariable(TEXT("xr.MobilePrimaryScalingMode"));
	const IConsoleVariable* TimestampVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Android.SupportsTimestampQueries"));
	const bool bRendererCVarsPresent = (ScaleModeVar != nullptr) && (VrsEnableVar != nullptr);
	Record(TEXT("QuestRendererCVars"), bRendererCVarsPresent ? TEXT("PASS") : TEXT("FAIL"),
		FString::Printf(TEXT("VRS=%d FovLevel=%d PrimaryScaleMode=%d TimestampQueries=%d"),
			VrsEnableVar ? VrsEnableVar->GetInt() : -1,
			FovLevelVar ? FovLevelVar->GetInt() : -1,
			ScaleModeVar ? ScaleModeVar->GetInt() : -1,
			TimestampVar ? TimestampVar->GetInt() : -1));

	Result.bPassed = (Result.FailedChecks == 0);
	const FString FinalLine = FString::Printf(
		TEXT("[MetaQuest3SelfTest] COMPLETE: Passed=%d Skipped=%d Failed=%d Overall=%s"),
		Result.PassedChecks, Result.SkippedChecks, Result.FailedChecks, Result.bPassed ? TEXT("PASS") : TEXT("FAIL"));
	Lines.Add(FinalLine);
	UE_LOG(LogOpenXRMetaQuest, Display, TEXT("%s"), *FinalLine);
	Result.Summary = FString::Join(Lines, TEXT("\n"));
	return Result;
}

XrPerfSettingsDomainEXT FOpenXRMetaQuestModule::ToXrPerfDomain(EOpenXRMetaQuestPerfDomain Domain)
{
	return (Domain == EOpenXRMetaQuestPerfDomain::GPU) ? XR_PERF_SETTINGS_DOMAIN_GPU_EXT : XR_PERF_SETTINGS_DOMAIN_CPU_EXT;
}

XrPerfSettingsLevelEXT FOpenXRMetaQuestModule::ToXrPerfLevel(EOpenXRMetaQuestPerfLevel Level)
{
	switch (Level)
	{
	case EOpenXRMetaQuestPerfLevel::PowerSavings: return XR_PERF_SETTINGS_LEVEL_POWER_SAVINGS_EXT;
	case EOpenXRMetaQuestPerfLevel::SustainedLow: return XR_PERF_SETTINGS_LEVEL_SUSTAINED_LOW_EXT;
	case EOpenXRMetaQuestPerfLevel::SustainedHigh: return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
	case EOpenXRMetaQuestPerfLevel::Boost: return XR_PERF_SETTINGS_LEVEL_BOOST_EXT;
	default: return XR_PERF_SETTINGS_LEVEL_SUSTAINED_HIGH_EXT;
	}
}

EOpenXRMetaQuestThermalNotificationLevel FOpenXRMetaQuestModule::FromXrThermalNotificationLevel(XrPerfSettingsNotificationLevelEXT Level)
{
	switch (Level)
	{
	case XR_PERF_SETTINGS_NOTIF_LEVEL_WARNING_EXT: return EOpenXRMetaQuestThermalNotificationLevel::Warning;
	case XR_PERF_SETTINGS_NOTIF_LEVEL_IMPAIRED_EXT: return EOpenXRMetaQuestThermalNotificationLevel::Impaired;
	default: return EOpenXRMetaQuestThermalNotificationLevel::Normal;
	}
}

XrColorSpaceFB FOpenXRMetaQuestModule::ToXrColorSpace(EOpenXRMetaQuestColorSpace ColorSpace)
{
	switch (ColorSpace)
	{
	case EOpenXRMetaQuestColorSpace::Unmanaged: return XR_COLOR_SPACE_UNMANAGED_FB;
	case EOpenXRMetaQuestColorSpace::Rec2020: return XR_COLOR_SPACE_REC2020_FB;
	case EOpenXRMetaQuestColorSpace::Rec709: return XR_COLOR_SPACE_REC709_FB;
	case EOpenXRMetaQuestColorSpace::RiftCV1: return XR_COLOR_SPACE_RIFT_CV1_FB;
	case EOpenXRMetaQuestColorSpace::RiftS: return XR_COLOR_SPACE_RIFT_S_FB;
	case EOpenXRMetaQuestColorSpace::Quest: return XR_COLOR_SPACE_QUEST_FB;
	case EOpenXRMetaQuestColorSpace::P3: return XR_COLOR_SPACE_P3_FB;
	case EOpenXRMetaQuestColorSpace::AdobeRGB: return XR_COLOR_SPACE_ADOBE_RGB_FB;
	default: return XR_COLOR_SPACE_REC709_FB;
	}
}

bool FOpenXRMetaQuestModule::TryFromXrColorSpace(XrColorSpaceFB ColorSpace, EOpenXRMetaQuestColorSpace& OutColorSpace)
{
	switch (ColorSpace)
	{
	case XR_COLOR_SPACE_UNMANAGED_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::Unmanaged; return true;
	case XR_COLOR_SPACE_REC2020_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::Rec2020; return true;
	case XR_COLOR_SPACE_REC709_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::Rec709; return true;
	case XR_COLOR_SPACE_RIFT_CV1_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::RiftCV1; return true;
	case XR_COLOR_SPACE_RIFT_S_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::RiftS; return true;
	case XR_COLOR_SPACE_QUEST_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::Quest; return true;
	case XR_COLOR_SPACE_P3_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::P3; return true;
	case XR_COLOR_SPACE_ADOBE_RGB_FB: OutColorSpace = EOpenXRMetaQuestColorSpace::AdobeRGB; return true;
	default: return false;
	}
}

EOpenXRMetaQuestColorSpace FOpenXRMetaQuestModule::FromXrColorSpace(XrColorSpaceFB ColorSpace)
{
	EOpenXRMetaQuestColorSpace Mapped = EOpenXRMetaQuestColorSpace::Rec709;
	TryFromXrColorSpace(ColorSpace, Mapped);
	return Mapped;
}

#undef LOCTEXT_NAMESPACE

IMPLEMENT_MODULE(FOpenXRMetaQuestModule, OpenXRMetaQuest)
