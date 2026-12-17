// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "IOpenXRExtensionPlugin.h"
#include "IOpenXRMetaQuestModule.h"
#include "OpenXRMetaQuestAdaptiveScaler.h"
#include "OpenXRMetaQuestTypes.h"

DECLARE_LOG_CATEGORY_EXTERN(LogOpenXRMetaQuest, Log, All);

class FOpenXRMetaQuestModule
	: public IOpenXRMetaQuestModule
	, public IOpenXRExtensionPlugin
{
public:
	FOpenXRMetaQuestModule();
	virtual ~FOpenXRMetaQuestModule() override;

	//~ IModuleInterface
	virtual void StartupModule() override;
	virtual void ShutdownModule() override;

	//~ IOpenXRExtensionPlugin
	virtual FString GetDisplayName() override { return TEXT("OpenXRMetaQuest"); }
	virtual bool GetOptionalExtensions(TArray<const ANSICHAR*>& OutExtensions) override;
	virtual void PostCreateInstance(XrInstance InInstance) override;
	virtual void PostGetSystem(XrInstance InInstance, XrSystemId InSystem) override;
	virtual void PostCreateSession(XrSession InSession) override;
	virtual const void* OnBeginSession(XrSession InSession, const void* InNext) override;
	virtual void OnDestroySession(XrSession InSession) override;
	virtual void OnEvent(XrSession InSession, const XrEventDataBaseHeader* InHeader) override;
	virtual void UpdateDeviceLocations(XrSession InSession, XrTime DisplayTime, XrSpace TrackingSpace) override;
	virtual void OnBeginRendering_GameThread(XrSession InSession, FSceneViewFamily& InViewFamily, TArrayView<const uint32> VisibleLayers) override;
	virtual void PostBeginFrame_RHIThread(XrTime PredictedDisplayTime) override;
	virtual void UpdateCompositionLayers_RHIThread(XrSession InSession, TArray<XrCompositionLayerBaseHeader*>& Headers) override;
	virtual const void* OnEndProjectionLayer_RHIThread(XrSession InSession, int32 InLayerIndex, const void* InNext, XrCompositionLayerFlags& OutFlags) override;
	virtual bool GetInteractionProfiles(XrInstance InInstance, TArray<FString>& OutKeyPrefixes, TArray<XrPath>& OutPaths, TArray<bool>& OutHasHaptics) override;
	virtual bool GetInputKeyOverrides(TArray<FInputKeyOpenXRProperties>& OutOverrides) override;
	virtual bool GetControllerModel(XrInstance InInstance, XrPath InInteractionProfile, XrPath InDevicePath, FSoftObjectPath& OutPath) override;
	virtual void GetControllerModelsForCooking(TArray<FSoftObjectPath>& OutPaths) override;

	//~ IOpenXRMetaQuestModule
	virtual FOpenXRMetaQuestCapabilities GetCapabilities() const override;
	virtual TArray<float> GetSupportedDisplayRefreshRates() const override;
	virtual float GetDisplayRefreshRate() const override;
	virtual bool RequestDisplayRefreshRate(float RefreshRateHz) override;
	virtual bool SetPerformanceLevel(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestPerfLevel Level) override;
	virtual bool GetThermalTrend(EOpenXRMetaQuestPerfDomain Domain, EOpenXRMetaQuestThermalNotificationLevel& OutNotificationLevel, float& OutTempHeadroom, float& OutTempSlope) const override;
	virtual TArray<EOpenXRMetaQuestColorSpace> GetSupportedColorSpaces() const override;
	virtual bool SetColorSpace(EOpenXRMetaQuestColorSpace ColorSpace) override;
	virtual bool StartPassthrough(EOpenXRMetaQuestPassthroughPlacement Placement) override;
	virtual bool StopPassthrough() override;
	virtual bool IsPassthroughActive() const override;
	virtual bool SetPassthroughPlacement(EOpenXRMetaQuestPassthroughPlacement Placement) override;
	virtual bool SetPassthroughStyle(const FOpenXRMetaQuestPassthroughStyle& Style) override;
	virtual bool StartEnvironmentDepth(bool bRemoveHands) override;
	virtual bool StopEnvironmentDepth() override;
	virtual bool IsEnvironmentDepthActive() const override;
	virtual bool SetEnvironmentDepthHandRemoval(bool bRemoveHands) override;
	virtual bool GetLatestEnvironmentDepthFrame(FOpenXRMetaQuestEnvironmentDepthFrame& OutFrame) const override;
	virtual FTextureRHIRef GetEnvironmentDepthSwapchainTexture(int32 SwapchainIndex) const override;
	virtual void SetDynamicResolutionEnabled(bool bEnabled, float MinScale = 0.75f, float MaxScale = 1.0f) override;
	virtual float GetActiveDynamicResolutionScale() const override;
	virtual void SetFoveationLevel(int32 Level, bool bDynamic) override;
	virtual bool SetSpaceWarpEnabled(bool bEnabled) override;
	virtual FOpenXRMetaQuestSelfTestResult RunHardwareSelfTest(bool bRequireActiveSession = false) override;

	// Conversion helpers (exposed for unit tests)
	static XrPerfSettingsDomainEXT ToXrPerfDomain(EOpenXRMetaQuestPerfDomain Domain);
	static XrPerfSettingsLevelEXT ToXrPerfLevel(EOpenXRMetaQuestPerfLevel Level);
	static EOpenXRMetaQuestThermalNotificationLevel FromXrThermalNotificationLevel(XrPerfSettingsNotificationLevelEXT Level);
	static XrColorSpaceFB ToXrColorSpace(EOpenXRMetaQuestColorSpace ColorSpace);
	static EOpenXRMetaQuestColorSpace FromXrColorSpace(XrColorSpaceFB ColorSpace);
	static bool TryFromXrColorSpace(XrColorSpaceFB ColorSpace, EOpenXRMetaQuestColorSpace& OutColorSpace);

private:
	void RegisterTouchPlusKeys();
	void RegisterConsoleCommands();
	void UnregisterConsoleCommands();
	void ClearCVarCallbacks();
	void ApplySessionSettings();
	void DestroyPassthroughResources(bool bFlushRenderThread);
	void DestroyEnvironmentDepthResources(bool bFlushRenderThread);
	void RefreshSupportedDisplayRates();
	void SyncPassthroughDesiredRHIState();
	void TickAdaptiveScaling();
	void RestoreScreenPercentageOverride();

private:
	XrInstance Instance = XR_NULL_HANDLE;
	XrSystemId SystemId = XR_NULL_SYSTEM_ID;
	XrSession Session = XR_NULL_HANDLE;
	bool bIsMetaQuestRuntime = false;
	bool bPendingApplySessionSettings = false;
	bool bHasAppliedInitialSettings = false;

	// Extension support flags
	bool bDisplayRefreshRateSupported = false;
	bool bPerformanceSettingsSupported = false;
	bool bThermalQuerySupported = false;
	bool bColorSpaceSupported = false;
	bool bPassthroughSupported = false;
	bool bColorPassthroughSupported = false;
	bool bEnvironmentDepthSupported = false;
	bool bEnvironmentDepthHandRemovalSupported = false;
	bool bTouchPlusSupported = false;

	// Function pointers: XR_FB_display_refresh_rate
	PFN_xrEnumerateDisplayRefreshRatesFB pfnEnumerateDisplayRefreshRatesFB = nullptr;
	PFN_xrGetDisplayRefreshRateFB pfnGetDisplayRefreshRateFB = nullptr;
	PFN_xrRequestDisplayRefreshRateFB pfnRequestDisplayRefreshRateFB = nullptr;

	// Function pointers: XR_EXT_performance_settings & XR_EXT_thermal_query
	PFN_xrPerfSettingsSetPerformanceLevelEXT pfnPerfSettingsSetPerformanceLevelEXT = nullptr;
	PFN_xrThermalGetTemperatureTrendEXT pfnThermalGetTemperatureTrendEXT = nullptr;

	// Function pointers: XR_FB_color_space
	PFN_xrEnumerateColorSpacesFB pfnEnumerateColorSpacesFB = nullptr;
	PFN_xrSetColorSpaceFB pfnSetColorSpaceFB = nullptr;

	// Function pointers: XR_FB_passthrough
	PFN_xrCreatePassthroughFB pfnCreatePassthroughFB = nullptr;
	PFN_xrDestroyPassthroughFB pfnDestroyPassthroughFB = nullptr;
	PFN_xrPassthroughStartFB pfnPassthroughStartFB = nullptr;
	PFN_xrPassthroughPauseFB pfnPassthroughPauseFB = nullptr;
	PFN_xrCreatePassthroughLayerFB pfnCreatePassthroughLayerFB = nullptr;
	PFN_xrDestroyPassthroughLayerFB pfnDestroyPassthroughLayerFB = nullptr;
	PFN_xrPassthroughLayerPauseFB pfnPassthroughLayerPauseFB = nullptr;
	PFN_xrPassthroughLayerResumeFB pfnPassthroughLayerResumeFB = nullptr;
	PFN_xrPassthroughLayerSetStyleFB pfnPassthroughLayerSetStyleFB = nullptr;

	// Function pointers: XR_META_environment_depth
	PFN_xrCreateEnvironmentDepthProviderMETA pfnCreateEnvironmentDepthProviderMETA = nullptr;
	PFN_xrDestroyEnvironmentDepthProviderMETA pfnDestroyEnvironmentDepthProviderMETA = nullptr;
	PFN_xrStartEnvironmentDepthProviderMETA pfnStartEnvironmentDepthProviderMETA = nullptr;
	PFN_xrStopEnvironmentDepthProviderMETA pfnStopEnvironmentDepthProviderMETA = nullptr;
	PFN_xrCreateEnvironmentDepthSwapchainMETA pfnCreateEnvironmentDepthSwapchainMETA = nullptr;
	PFN_xrDestroyEnvironmentDepthSwapchainMETA pfnDestroyEnvironmentDepthSwapchainMETA = nullptr;
	PFN_xrEnumerateEnvironmentDepthSwapchainImagesMETA pfnEnumerateEnvironmentDepthSwapchainImagesMETA = nullptr;
	PFN_xrGetEnvironmentDepthSwapchainStateMETA pfnGetEnvironmentDepthSwapchainStateMETA = nullptr;
	PFN_xrAcquireEnvironmentDepthImageMETA pfnAcquireEnvironmentDepthImageMETA = nullptr;
	PFN_xrSetEnvironmentDepthHandRemovalMETA pfnSetEnvironmentDepthHandRemovalMETA = nullptr;

	// Display & runtime-retained user preferences (preserved across session restarts)
	mutable FCriticalSection DisplayStateMutex;
	TArray<float> SupportedRefreshRates;
	float ConfirmedRefreshRate = 90.0f;
	float RequestedRefreshRate = 0.0f;
	bool bHasRequestedCPULevel = false;
	EOpenXRMetaQuestPerfLevel RequestedCPULevel = EOpenXRMetaQuestPerfLevel::SustainedHigh;
	bool bHasRequestedGPULevel = false;
	EOpenXRMetaQuestPerfLevel RequestedGPULevel = EOpenXRMetaQuestPerfLevel::SustainedHigh;
	bool bHasRequestedColorSpace = false;
	EOpenXRMetaQuestColorSpace RequestedColorSpace = EOpenXRMetaQuestColorSpace::Rec709;
	bool bHasRequestedPassthrough = false;
	bool bRequestedPassthroughActive = false;

	// Passthrough state (Game Thread) -> Desired RHI state (locked) -> Submission-thread-only snapshot
	XrPassthroughFB PassthroughHandle = XR_NULL_HANDLE;
	XrPassthroughLayerFB PassthroughLayerHandle = XR_NULL_HANDLE;
	bool bPassthroughRunning = false;
	EOpenXRMetaQuestPassthroughPlacement PassthroughPlacement = EOpenXRMetaQuestPassthroughPlacement::Underlay;

	mutable FCriticalSection PassthroughRHIMutex;
	bool bPassthroughDesiredActiveRHI = false;
	EOpenXRMetaQuestPassthroughPlacement PassthroughDesiredPlacementRHI = EOpenXRMetaQuestPassthroughPlacement::Underlay;
	XrPassthroughLayerFB PassthroughDesiredLayerHandleRHI = XR_NULL_HANDLE;

	// Owned exclusively by the RHI submission thread (snapped in OnEndProjectionLayer_RHIThread, submitted in UpdateCompositionLayers_RHIThread)
	bool bPassthroughSubmittedThisFrame = false;
	EOpenXRMetaQuestPassthroughPlacement PassthroughSubmittedPlacementThisFrame = EOpenXRMetaQuestPassthroughPlacement::Underlay;
	XrCompositionLayerPassthroughFB PassthroughSubmissionLayerRHI{};

	// Environment depth state (acquired in PostBeginFrame_RHIThread between xrBeginFrame and xrEndFrame)
	XrEnvironmentDepthProviderMETA DepthProviderHandle = XR_NULL_HANDLE;
	XrEnvironmentDepthSwapchainMETA DepthSwapchainHandle = XR_NULL_HANDLE;
	bool bEnvironmentDepthRunning = false;
	bool bEnvironmentDepthHandRemovalActive = true;
	uint32 DepthSwapchainWidth = 0;
	uint32 DepthSwapchainHeight = 0;

	mutable FCriticalSection DepthAcquireMutex;
	XrEnvironmentDepthProviderMETA DepthProviderForRHI = XR_NULL_HANDLE;
	bool bEnvironmentDepthActiveForRHI = false;
	XrSpace DepthAcquireTrackingSpace = XR_NULL_HANDLE;
	float DepthAcquireWorldToMeters = 100.0f;
	uint32 DepthSwapchainWidthForRHI = 0;
	uint32 DepthSwapchainHeightForRHI = 0;
	int32 DepthSwapchainImageCountForRHI = 0;

	mutable FCriticalSection DepthFrameMutex;
	FOpenXRMetaQuestEnvironmentDepthFrame LatestDepthFrame;
	TArray<FTextureRHIRef> EnvironmentDepthTextures;

	// Touch Plus controller paths
	XrPath TouchPlusProfilePath = XR_NULL_PATH;
	XrPath LeftHandPath = XR_NULL_PATH;
	XrPath RightHandPath = XR_NULL_PATH;

	// Adaptive dynamic resolution + foveation
	FOpenXRMetaQuestAdaptiveScaler AdaptiveScaler;
	bool bDynamicResRuntimeOverrideSet = false;
	bool bDynamicResRuntimeOverride = false;
	float DynamicResMinOverride = 0.75f;
	float DynamicResMaxOverride = 1.0f;
	bool bAppliedScreenPercentageOverride = false;
	float SavedScreenPercentage = 100.0f;
	int32 ConsecutiveZeroGPUFrameCount = 0;
	bool bLoggedZeroGPUTimeWarning = false;

	// Console command handles
	IConsoleObject* SelfTestCmd = nullptr;
};
