// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "LowSpecEditor/LowSpecEditorHost.h"

#include "AssetCompilingManager.h"
#include "AssetRegistry/IAssetRegistry.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "Editor/EditorPerformanceSettings.h"
#include "EditorViewportClient.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/IConsoleManager.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformTime.h"
#include "HAL/UnrealMemory.h"
#include "Misc/AgentMode.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/CoreDelegates.h"
#include "Misc/LowSpecEditor.h"
#include "Misc/Parse.h"
#include "Modules/ModuleManager.h"
#include "RHI.h"
#include "RHIGlobals.h"
#include "RenderTargetPool.h"
#include "Rendering/SlateRenderer.h"
#include "RenderingThread.h"
#include "SEditorViewport.h"
#include "Settings/EditorProjectSettings.h"
#include "ShaderCompiler.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UnrealClient.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SWindow.h"

#if WITH_LIVE_CODING
#include "ILiveCodingModule.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogLowSpecEditor, Log, All);

#define LOCTEXT_NAMESPACE "LowSpecEditor"

namespace UE::LowSpecEditor
{
	namespace Private
	{
		static TAutoConsoleVariable<float> CVarLowSpecMaxEditFPS(
			TEXT("Editor.LowSpec.MaxEditFPS"),
			0.0f,
			TEXT("Maximum Edit Mode tick rate (Hz) when LowSpecEditor is active (0 = auto: 45 Hz on UMA/-LiteEditor, 60 Hz otherwise; <0 disables cap). Never caps PIE."),
			ECVF_Default);

		static TAutoConsoleVariable<float> CVarLowSpecIdleTickRate(
			TEXT("Editor.LowSpec.IdleTickRate"),
			15.0f,
			TEXT("Idle Edit Mode tick rate (Hz) after Editor.LowSpec.IdleDelaySeconds without user input (0 disables idle throttling). Wakes immediately on input."),
			ECVF_Default);

		static TAutoConsoleVariable<float> CVarLowSpecIdleDelaySeconds(
			TEXT("Editor.LowSpec.IdleDelaySeconds"),
			2.5f,
			TEXT("Seconds without Slate input before Edit Mode drops to Editor.LowSpec.IdleTickRate."),
			ECVF_Default);

		static TAutoConsoleVariable<float> CVarLowSpecIdleViewportPauseSeconds(
			TEXT("Editor.LowSpec.IdleViewportPauseSeconds"),
			4.0f,
			TEXT("Seconds without Slate input before idle Level Viewports pause continuous realtime redraw (0 disables). Any input or property change redraws immediately."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarLowSpecPauseInactivePreviewViewports(
			TEXT("Editor.LowSpec.PauseInactivePreviewViewports"),
			1,
			TEXT("When 1 (default in LowSpecEditor), pauses continuous realtime rendering on hidden, background-window, or idle secondary asset-editor preview viewports (Material/Mesh/Blueprint tabs)."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarLowSpecDisableHighDPIViewport(
			TEXT("Editor.LowSpec.DisableHighDPIViewport"),
			1,
			TEXT("When 1 (default on UMA/low-VRAM/-LiteEditor), keeps Slate UI crisp at native High-DPI while rendering 3D editor viewports at standard DPI / <=1080p unless user overrides in Editor Preferences."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarLowSpecTrimMemoryOnTransition(
			TEXT("Editor.LowSpec.TrimMemoryOnTransition"),
			1,
			TEXT("When 1, runs deferred GC + render flush + allocator trim after stopping PIE, loading a map, or closing asset editors."),
			ECVF_Default);

		static TAutoConsoleVariable<int32> CVarLowSpecMemoryPressureTrimMB(
			TEXT("Editor.LowSpec.MemoryPressureTrimMB"),
			0,
			TEXT("Available physical RAM threshold (MB) that triggers an automatic low-memory trim in Edit Mode when idle (0 = auto: 768 MB on <=8 GB RAM, 1536 MB otherwise; <0 disables)."),
			ECVF_Default);

		static TAutoConsoleVariable<float> CVarLowSpecTrimCooldownSeconds(
			TEXT("Editor.LowSpec.TrimCooldownSeconds"),
			15.0f,
			TEXT("Minimum seconds between automatic LowSpecEditor transition memory trims (OS pressure trims use >=60s with backoff)."),
			ECVF_Default);

		static const FText& GetInactivePreviewOverrideReason()
		{
			static const FText Reason = LOCTEXT("LowSpec_InactivePreview", "LowSpec: Inactive Preview Viewport");
			return Reason;
		}

		static const FText& GetIdleLevelViewportOverrideReason()
		{
			static const FText Reason = LOCTEXT("LowSpec_IdleViewport", "LowSpec: Idle Viewport");
			return Reason;
		}

		static bool HasExternalForceRealtimeOverride(const FEditorViewportClient& ViewportClient)
		{
			const bool bHasLowSpecOverride =
				ViewportClient.HasRealtimeOverride(GetInactivePreviewOverrideReason()) ||
				ViewportClient.HasRealtimeOverride(GetIdleLevelViewportOverrideReason());
			// If LowSpec has no override on this viewport, an active override + IsRealtime()==true means an external
			// system (Sequencer, MRQ, Stats Display, MediaProfile, MetaHuman, etc.) forced realtime ON.
			// If LowSpec DOES have a false override on this viewport, IsRealtime()==true can only happen if a newer
			// external true override was pushed on top of ours (or RealTimeUntilFrameNumber is active).
			return bHasLowSpecOverride
				? ViewportClient.IsRealtime()
				: (ViewportClient.IsRealtimeOverrideSet() && ViewportClient.IsRealtime());
		}

		static FAutoConsoleCommand CmdLowSpecTrimMemory(
			TEXT("Editor.LowSpec.TrimMemory"),
			TEXT("Immediately run Garbage Collection, flush rendering commands, release unused RTs/Slate font cache, and trim allocator pages back to the OS."),
			FConsoleCommandDelegate::CreateLambda([]()
			{
				double BeforeMB = 0.0;
				double AfterMB = 0.0;
				FLowSpecEditorHost::Get().TrimMemoryNow(TEXT("console"), /*bCollectGarbage=*/true, /*bFlushRendering=*/true, BeforeMB, AfterMB, /*bFlushSlateCaches=*/true);
			}));

		static FAutoConsoleCommand CmdLowSpecStatus(
			TEXT("Editor.LowSpec.Status"),
			TEXT("Log current LowSpecEditor / -LiteEditor hardware detection and runtime budget status."),
			FConsoleCommandDelegate::CreateLambda([]()
			{
				const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
				UE_LOG(LogLowSpecEditor, Display,
					TEXT("LowSpecEditor Status: Enabled=%s LiteMode=%s Suppressed=%s RAM=%uGB iGPU=%s DedicatedVRAM=%lluMB HighDPIGuard=%s MaxResGuard=%d UsedPhys=%.1fMB AvailPhys=%.1fMB"),
					UE::LowSpecEditor::IsEnabled() ? TEXT("true") : TEXT("false"),
					UE::LowSpecEditor::IsLiteMode() ? TEXT("true") : TEXT("false"),
					UE::LowSpecEditor::IsSuppressed() ? TEXT("true") : TEXT("false"),
					UE::LowSpecEditor::GetEffectivePhysicalRAMGB(),
					UE::LowSpecEditor::IsIntegratedGPU() ? TEXT("true") : TEXT("false"),
					UE::LowSpecEditor::GetReportedDedicatedVRAMMB(),
					FLowSpecEditorHost::ShouldGuardHighDPIViewport() ? TEXT("true") : TEXT("false"),
					FLowSpecEditorHost::GetViewportMaxResolutionGuard(),
					static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0),
					static_cast<double>(MemStats.AvailablePhysical) / (1024.0 * 1024.0));
			}));
	}

	FLowSpecEditorHost& FLowSpecEditorHost::Get()
	{
		static FLowSpecEditorHost Instance;
		return Instance;
	}

	bool FLowSpecEditorHost::ShouldGuardHighDPIViewport()
	{
		if (!UE::LowSpecEditor::IsEnabled() || UE::AgentMode::IsAgentEditorEnabled())
		{
			return false;
		}
		if (Private::CVarLowSpecDisableHighDPIViewport.GetValueOnAnyThread() == 0)
		{
			return false;
		}
		if (FCommandLine::IsInitialized() && FParse::Param(FCommandLine::Get(), TEXT("AllowHighDPIViewport")))
		{
			return false;
		}
		return UE::LowSpecEditor::IsIntegratedOrLowVRAM() || UE::LowSpecEditor::IsLiteMode();
	}

	int32 FLowSpecEditorHost::GetViewportMaxResolutionGuard()
	{
		if (!ShouldGuardHighDPIViewport())
		{
			return 0;
		}
		return UE::LowSpecEditor::IsVeryLowRAM() ? 900 : 1080;
	}

	bool FLowSpecEditorHost::HasUserSavedConfigKey(const FString& IniFilename, const TCHAR* Section, FName Key)
	{
		if (!GConfig || IniFilename.IsEmpty() || !Section || Key.IsNone())
		{
			return false;
		}
		if (FConfigFile* ConfigFile = GConfig->FindConfigFile(IniFilename))
		{
			if (const FConfigBranch* Branch = ConfigFile->Branch)
			{
				auto LayerHasKey = [Section, Key](const FConfigCommandStream& Layer) -> bool
				{
					if (const FConfigCommandStreamSection* Sec = Layer.Find(Section))
					{
						return Sec->Find(Key) != nullptr;
					}
					return false;
				};
				return LayerHasKey(Branch->SavedLayer) ||
					LayerHasKey(Branch->CommandLineOverrides) ||
					LayerHasKey(Branch->RuntimeChanges);
			}
		}
		return false;
	}

	void FLowSpecEditorHost::Initialize()
	{
		if (bInitialized || UE::AgentMode::IsAgentEditorEnabled() || IsRunningCommandlet() || IsRunningGame())
		{
			return;
		}

		// Ensure RHI hardware properties are registered (universal fallback for any RHI).
#if PLATFORM_MAC && PLATFORM_CPU_ARM_FAMILY
		const bool bIsIntegratedGPU = true;
#else
		const bool bIsIntegratedGPU = GRHIDeviceIsIntegrated;
#endif
		UE::LowSpecEditor::NotifyRHIInitialized(bIsIntegratedGPU, GRHIGlobals.GpuInfo.DedicatedVideoMemory);

		if (!UE::LowSpecEditor::IsEnabled())
		{
			return;
		}

		bInitialized = true;

		// Re-apply runtime VRAM/memory budgets now that all Engine/Renderer CVars are registered.
		UE::LowSpecEditor::ApplyRuntimeCVars();

		// Re-export editor viewport resolution/HighDPI settings so post-RHI iGPU detection takes effect cleanly.
		// IMPORTANT: Never mutate UEditorPerformanceSettings CDO config properties directly (SaveConfig() would
		// permanently poison EditorSettings.ini and break -NoLowSpecEditor opt-out). Drive r.Editor.Viewport.HighDPI
		// purely via CVar unless the user explicitly saved a preference in their SavedLayer EditorSettings.ini.
		if (ShouldGuardHighDPIViewport())
		{
			const bool bUserSavedHighDPI = HasUserSavedConfigKey(
				GEditorSettingsIni,
				TEXT("/Script/UnrealEd.EditorPerformanceSettings"),
				FName(TEXT("bDisplayHighDPIViewports")));
			if (!bUserSavedHighDPI)
			{
				if (IConsoleVariable* HighDPICVar = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Editor.Viewport.HighDPI")))
				{
					const EConsoleVariableFlags SetBy = static_cast<EConsoleVariableFlags>(HighDPICVar->GetFlags() & ECVF_SetByMask);
					if (SetBy <= ECVF_SetByProjectSetting)
					{
						HighDPICVar->Set(0, ECVF_SetByProjectSetting);
					}
				}
			}
			UEditorPerformanceProjectSettings::ExportResolutionValuesToConsoleVariables();
		}

		EndPIEHandle = FEditorDelegates::EndPIE.AddRaw(this, &FLowSpecEditorHost::OnEndPIE);
		PostLoadMapHandle = FCoreUObjectDelegates::PostLoadMapWithWorld.AddRaw(this, &FLowSpecEditorHost::OnPostLoadMap);

		UE_LOG(LogLowSpecEditor, Display,
			TEXT("LowSpecEditor active for Full UI Editor (LiteMode=%s, RAM=%u GB, iGPU=%s, DedicatedVRAM=%llu MB, HighDPIGuard=%s, MaxViewportRes=%d). Override with -NoLowSpecEditor."),
			UE::LowSpecEditor::IsLiteMode() ? TEXT("true") : TEXT("false"),
			UE::LowSpecEditor::GetEffectivePhysicalRAMGB(),
			UE::LowSpecEditor::IsIntegratedGPU() ? TEXT("true") : TEXT("false"),
			UE::LowSpecEditor::GetReportedDedicatedVRAMMB(),
			ShouldGuardHighDPIViewport() ? TEXT("true") : TEXT("false"),
			GetViewportMaxResolutionGuard());
	}

	void FLowSpecEditorHost::OnEditorInitialized()
	{
		if (!bInitialized || bAssetEditorHooked || !GEditor)
		{
			return;
		}

		if (UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
		{
			AssetClosedHandle = AssetEditorSubsystem->OnAssetClosedInEditor().AddRaw(this, &FLowSpecEditorHost::OnAssetClosedInEditor);
			bAssetEditorHooked = true;
		}
	}

	void FLowSpecEditorHost::Shutdown()
	{
		if (!bInitialized)
		{
			return;
		}

		if (EndPIEHandle.IsValid())
		{
			FEditorDelegates::EndPIE.Remove(EndPIEHandle);
			EndPIEHandle.Reset();
		}
		if (PostLoadMapHandle.IsValid())
		{
			FCoreUObjectDelegates::PostLoadMapWithWorld.Remove(PostLoadMapHandle);
			PostLoadMapHandle.Reset();
		}
		if (AssetClosedHandle.IsValid() && GEditor)
		{
			if (UAssetEditorSubsystem* AssetEditorSubsystem = GEditor->GetEditorSubsystem<UAssetEditorSubsystem>())
			{
				AssetEditorSubsystem->OnAssetClosedInEditor().Remove(AssetClosedHandle);
			}
			AssetClosedHandle.Reset();
		}

		// Cleanly release any LowSpec realtime overrides on remaining viewports.
		if (GEditor)
		{
			const FText& InactiveReason = Private::GetInactivePreviewOverrideReason();
			const FText& IdleReason = Private::GetIdleLevelViewportOverrideReason();
			for (FEditorViewportClient* const ViewportClient : GEditor->GetAllViewportClients())
			{
				if (ViewportClient)
				{
					if (ViewportClient->HasRealtimeOverride(InactiveReason))
					{
						ViewportClient->RemoveRealtimeOverride(InactiveReason, /*bCheckMissingOverride=*/false);
					}
					if (ViewportClient->HasRealtimeOverride(IdleReason))
					{
						ViewportClient->RemoveRealtimeOverride(IdleReason, /*bCheckMissingOverride=*/false);
					}
				}
			}
		}

		bAssetEditorHooked = false;
		bPendingTrim = false;
		bPendingTrimGC = false;
		bPendingTrimFlush = false;
		PendingTrimReason.Reset();
		bInitialized = false;
	}

	bool FLowSpecEditorHost::IsBusyOrInteractiveWorkActive() const
	{
		if (IsEngineExitRequested())
		{
			return true;
		}
		if (!GEditor || GEditor->PlayWorld != nullptr || GIsPlayInEditorWorld || GEditor->IsVRPreviewActive() || GEnableVREditorHacks)
		{
			return true;
		}
		if (IsRunningCommandlet() || FApp::IsBenchmarking() || GIsAutomationTesting || GIntraFrameDebuggingGameThread)
		{
			return true;
		}
		if (FSlateApplication::IsInitialized() &&
			(FSlateApplication::Get().IsDragDropping() || FSlateApplication::Get().HasAnyMouseCaptor()))
		{
			return true;
		}
		if (GShaderCompilingManager && GShaderCompilingManager->IsCompiling())
		{
			return true;
		}
		if (FAssetCompilingManager::Get().GetNumRemainingAssets() > 0)
		{
			return true;
		}
		if (IAssetRegistry* AssetRegistry = IAssetRegistry::Get())
		{
			if (AssetRegistry->IsLoadingAssets())
			{
				return true;
			}
		}
#if WITH_LIVE_CODING
		if (ILiveCodingModule* LiveCoding = FModuleManager::GetModulePtr<ILiveCodingModule>(LIVE_CODING_MODULE_NAME))
		{
			if (LiveCoding->IsCompiling())
			{
				return true;
			}
		}
#endif
		for (FEditorViewportClient* const ViewportClient : GEditor->GetAllViewportClients())
		{
			if (ViewportClient && ViewportClient->IsMovingCamera())
			{
				return true;
			}
		}
		return false;
	}

	bool FLowSpecEditorHost::IsSafeForMemoryTrim() const
	{
		if (!IsInGameThread() || bInTrimMemory || IsEngineExitRequested())
		{
			return false;
		}
		if (IsBusyOrInteractiveWorkActive() || UE::IsSavingPackage() || IsGarbageCollecting() || IsAsyncLoading())
		{
			return false;
		}
		if (GUndo != nullptr || (GEditor && GEditor->IsTransactionActive()))
		{
			return false;
		}
		if (FSlateApplication::IsInitialized() && FSlateApplication::Get().AnyMenusVisible())
		{
			return false;
		}
		return true;
	}

	double FLowSpecEditorHost::GetSecondsSinceLastUserInput() const
	{
		if (!FSlateApplication::IsInitialized())
		{
			return 0.0;
		}
		const double Now = FSlateApplication::Get().GetCurrentTime();
		const double LastInput = FSlateApplication::Get().GetLastUserInteractionTime();
		return FMath::Max(0.0, Now - LastInput);
	}

	float FLowSpecEditorHost::GetDesiredMaxTickRate() const
	{
		if (!bInitialized || !UE::LowSpecEditor::IsEnabled() || UE::AgentMode::IsAgentEditorEnabled())
		{
			return 0.0f;
		}
		if (IsBusyOrInteractiveWorkActive())
		{
			return 0.0f;
		}

		// Do not drop to idle tick rate if any visible viewport has an external realtime-true override
		// (e.g., Sequencer playback, Movie Render Pipeline, Stats Display, MediaProfile, MetaHuman).
		bool bHasActiveExternalRealtimeViewport = false;
		if (GEditor)
		{
			for (FEditorViewportClient* const ViewportClient : GEditor->GetAllViewportClients())
			{
				if (ViewportClient && ViewportClient->IsVisible() && Private::HasExternalForceRealtimeOverride(*ViewportClient))
				{
					bHasActiveExternalRealtimeViewport = true;
					break;
				}
			}
		}

		if (!bHasActiveExternalRealtimeViewport)
		{
			const double IdleSeconds = GetSecondsSinceLastUserInput();
			const float IdleDelay = Private::CVarLowSpecIdleDelaySeconds.GetValueOnGameThread();
			const float IdleRate = Private::CVarLowSpecIdleTickRate.GetValueOnGameThread();
			if (IdleRate > 0.0f && IdleDelay >= 0.0f && IdleSeconds >= static_cast<double>(IdleDelay))
			{
				return FMath::Clamp(IdleRate, 1.0f, 60.0f);
			}
		}

		float MaxEditFPS = Private::CVarLowSpecMaxEditFPS.GetValueOnGameThread();
		if (MaxEditFPS < 0.0f)
		{
			return 0.0f;
		}
		if (MaxEditFPS == 0.0f)
		{
			// Prevent 28-40W high-refresh laptops (e.g. 120 Hz OLED) from burning full TDP in Edit Mode.
			MaxEditFPS = (UE::LowSpecEditor::IsIntegratedGPU() || UE::LowSpecEditor::IsLiteMode()) ? 45.0f : 60.0f;
		}
		return FMath::Clamp(MaxEditFPS, 10.0f, 240.0f);
	}

	void FLowSpecEditorHost::UpdateViewportRealtimeOverrides(const TArray<FEditorViewportClient*>& AllViewportClients) const
	{
		if (!bInitialized || !UE::LowSpecEditor::IsEnabled() || UE::AgentMode::IsAgentEditorEnabled())
		{
			return;
		}

		const FText& InactivePreviewReason = Private::GetInactivePreviewOverrideReason();
		const FText& IdleLevelViewportReason = Private::GetIdleLevelViewportOverrideReason();

		const bool bBusy = IsBusyOrInteractiveWorkActive();
		const bool bPauseInactivePreviews = !bBusy && (Private::CVarLowSpecPauseInactivePreviewViewports.GetValueOnGameThread() != 0);

		const float IdlePauseThreshold = Private::CVarLowSpecIdleViewportPauseSeconds.GetValueOnGameThread();
		const double IdleSeconds = GetSecondsSinceLastUserInput();
		const bool bIdleThresholdReached = !bBusy && IdlePauseThreshold > 0.0f && IdleSeconds >= static_cast<double>(IdlePauseThreshold);

		const TSharedPtr<SWindow> ActiveTopWindow = FSlateApplication::IsInitialized()
			? FSlateApplication::Get().GetActiveTopLevelWindow()
			: nullptr;

		for (FEditorViewportClient* const ViewportClient : AllViewportClients)
		{
			if (!ViewportClient)
			{
				continue;
			}

			const bool bHasInactiveOverride = ViewportClient->HasRealtimeOverride(InactivePreviewReason);
			const bool bHasIdleOverride = ViewportClient->HasRealtimeOverride(IdleLevelViewportReason);

			// Never override external systems that forced realtime ON (Sequencer, MRQ, Stats Display, etc.)
			// or a viewport whose camera is currently flying/orbiting.
			const bool bExternalForceRealtime = Private::HasExternalForceRealtimeOverride(*ViewportClient);
			const bool bViewportBlocked = bBusy || bExternalForceRealtime || ViewportClient->IsMovingCamera();

			bool bWantInactiveOverride = false;
			bool bWantIdleOverride = false;

			if (!bViewportBlocked)
			{
				const bool bIsLevelViewport = ViewportClient->IsLevelEditorClient();
				if (!bIsLevelViewport)
				{
					if (bPauseInactivePreviews)
					{
						// Only pause secondary asset-editor preview viewports when hidden (tab not visible),
						// hosted in a non-active top-level window, or after whole-editor idle timeout.
						// Never freeze Persona/Niagara/Material previews just because cursor moved to Details/Graph in the same tab.
						const bool bIsVisible = ViewportClient->IsVisible();
						bool bInActiveWindow = true;
						if (bIsVisible && FSlateApplication::IsInitialized())
						{
							const TSharedPtr<SEditorViewport> Widget = ViewportClient->GetEditorViewportWidget();
							if (Widget.IsValid())
							{
								const TSharedPtr<SWindow> ParentWin = FSlateApplication::Get().FindWidgetWindow(Widget.ToSharedRef());
								if (ParentWin.IsValid())
								{
									bInActiveWindow = ParentWin->IsActive() || (ActiveTopWindow.IsValid() && ParentWin == ActiveTopWindow);
								}
							}
						}
						const bool bShouldPausePreview = !bIsVisible || !bInActiveWindow || bIdleThresholdReached;
						// Avoid stacking an override on viewports that are already non-realtime (keeps Ctrl+R & toolbar clean).
						bWantInactiveOverride = bShouldPausePreview && (bHasInactiveOverride || ViewportClient->IsRealtime());
					}
				}
				else if (bIdleThresholdReached)
				{
					bWantIdleOverride = (bHasIdleOverride || ViewportClient->IsRealtime());
				}
			}

			// State-transition-only updates: never remove+re-add every tick (avoids bShouldInvalidateViewportWidget spam
			// that otherwise defeats Slate.AllowSlateToSleep and allocates FText strings per frame).
			if (bHasInactiveOverride && !bWantInactiveOverride)
			{
				ViewportClient->RemoveRealtimeOverride(InactivePreviewReason, /*bCheckMissingOverride=*/false);
			}
			if (bHasIdleOverride && !bWantIdleOverride)
			{
				ViewportClient->RemoveRealtimeOverride(IdleLevelViewportReason, /*bCheckMissingOverride=*/false);
			}
			if (!bHasInactiveOverride && bWantInactiveOverride)
			{
				ViewportClient->AddRealtimeOverride(/*bShouldBeRealtime=*/false, InactivePreviewReason);
			}
			if (!bHasIdleOverride && bWantIdleOverride)
			{
				ViewportClient->AddRealtimeOverride(/*bShouldBeRealtime=*/false, IdleLevelViewportReason);
			}
		}
	}

	void FLowSpecEditorHost::ScheduleDeferredTrim(const TCHAR* Reason, bool bCollectGarbage, bool bFlushRendering)
	{
		if (!bInitialized || IsEngineExitRequested() ||
			Private::CVarLowSpecTrimMemoryOnTransition.GetValueOnGameThread() == 0)
		{
			return;
		}

		if (!bPendingTrim)
		{
			bPendingTrimGC = bCollectGarbage;
			bPendingTrimFlush = bFlushRendering;
		}
		else
		{
			bPendingTrimGC = bPendingTrimGC || bCollectGarbage;
			bPendingTrimFlush = bPendingTrimFlush || bFlushRendering;
		}
		bPendingTrim = true;
		PendingTrimDelayFrames = FMath::Max(PendingTrimDelayFrames, 3);
		PendingTrimReason = Reason ? Reason : TEXT("transition");
	}

	void FLowSpecEditorHost::TrimMemoryNow(const TCHAR* Reason, bool bCollectGarbage, bool bFlushRendering, double& OutBeforeMB, double& OutAfterMB, bool bFlushSlateCaches)
	{
		OutBeforeMB = 0.0;
		OutAfterMB = 0.0;

		if (!IsInGameThread() || bInTrimMemory || IsEngineExitRequested())
		{
			return;
		}

		TGuardValue<bool> ReentrancyGuard(bInTrimMemory, true);

		const FPlatformMemoryStats BeforeStats = FPlatformMemory::GetStats();
		OutBeforeMB = static_cast<double>(BeforeStats.UsedPhysical) / (1024.0 * 1024.0);

		const bool bCanSafelyGC = bCollectGarbage &&
			!IsGarbageCollecting() &&
			!IsAsyncLoading() &&
			!UE::IsSavingPackage() &&
			(GUndo == nullptr) &&
			(!GEditor || !GEditor->IsTransactionActive());

		if (bCanSafelyGC)
		{
			CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);
		}

		// Notify engine & editor listeners (e.g. FAssetThumbnailPool idle cache trim).
		FCoreDelegates::GetMemoryTrimDelegate().Broadcast();

		if (bFlushSlateCaches && FSlateApplication::IsInitialized())
		{
			if (FSlateRenderer* SlateRenderer = FSlateApplication::Get().GetRenderer())
			{
				SlateRenderer->FlushFontCache(TEXT("LowSpecEditor.TrimMemory"));
			}
		}

		if (bFlushRendering)
		{
			ENQUEUE_RENDER_COMMAND(LowSpecEditorFreeUnusedRenderTargets)(
				[](FRHICommandListImmediate& RHICmdList)
				{
					GRenderTargetPool.FreeUnusedResources();
				});
			FlushRenderingCommands();
		}
		FMemory::Trim(/*bTrimThreadCaches=*/true);

		const FPlatformMemoryStats AfterStats = FPlatformMemory::GetStats();
		OutAfterMB = static_cast<double>(AfterStats.UsedPhysical) / (1024.0 * 1024.0);
		LastTrimTimeSec = FPlatformTime::Seconds();

		UE_LOG(LogLowSpecEditor, Log,
			TEXT("LowSpecEditor TrimMemory (%s, gc=%s, flush=%s, slate=%s): %.1f MB -> %.1f MB (delta %.1f MB, OS avail %.1f MB)."),
			Reason ? Reason : TEXT("manual"),
			bCanSafelyGC ? TEXT("true") : TEXT("false"),
			bFlushRendering ? TEXT("true") : TEXT("false"),
			bFlushSlateCaches ? TEXT("true") : TEXT("false"),
			OutBeforeMB,
			OutAfterMB,
			OutAfterMB - OutBeforeMB,
			static_cast<double>(AfterStats.AvailablePhysical) / (1024.0 * 1024.0));
	}

	void FLowSpecEditorHost::Tick(float DeltaSeconds)
	{
		if (!bInitialized || !UE::LowSpecEditor::IsEnabled() || UE::AgentMode::IsAgentEditorEnabled() ||
			IsEngineExitRequested())
		{
			return;
		}

		const double NowSec = FPlatformTime::Seconds();
		const double TransitionCooldownSec = FMath::Max(1.0, static_cast<double>(Private::CVarLowSpecTrimCooldownSeconds.GetValueOnGameThread()));

		// Execute pending transition trim once safe and past cooldown.
		if (bPendingTrim)
		{
			if (PendingTrimDelayFrames > 0)
			{
				--PendingTrimDelayFrames;
			}
			else if (IsSafeForMemoryTrim())
			{
				if ((NowSec - LastTrimTimeSec) >= TransitionCooldownSec || LastTrimTimeSec == 0.0)
				{
					const bool bDoGC = bPendingTrimGC;
					const bool bDoFlush = bPendingTrimFlush;
					const FString ReasonCopy = PendingTrimReason;
					bPendingTrim = false;
					bPendingTrimGC = false;
					bPendingTrimFlush = false;
					PendingTrimReason.Reset();

					double BeforeMB = 0.0;
					double AfterMB = 0.0;
					TrimMemoryNow(*ReasonCopy, bDoGC, bDoFlush, BeforeMB, AfterMB, /*bFlushSlateCaches=*/false);
					if ((BeforeMB - AfterMB) >= 32.0)
					{
						CurrentPressureCooldownSec = FMath::Max(60.0, TransitionCooldownSec);
					}
				}
			}
		}

		// Lightweight periodic OS memory pressure check (every 5 seconds, Edit Mode only).
		// Uses >=60s cooldown with exponential backoff (60s -> 180s -> 300s) when <32 MB is reclaimed,
		// and requires >=2s user idle for non-critical low AvailablePhysical so active editing never hitches.
		const int32 ConfiguredThresholdMB = Private::CVarLowSpecMemoryPressureTrimMB.GetValueOnGameThread();
		if (ConfiguredThresholdMB >= 0 && (NowSec - LastPressurePollTimeSec) >= 5.0)
		{
			LastPressurePollTimeSec = NowSec;

			const double EffectivePressureCooldown = FMath::Max(CurrentPressureCooldownSec, TransitionCooldownSec);
			const bool bPastPressureCooldown = (LastPressureTrimTimeSec == 0.0) || ((NowSec - LastPressureTrimTimeSec) >= EffectivePressureCooldown);

			if (bPastPressureCooldown && IsSafeForMemoryTrim())
			{
				const FPlatformMemoryStats Stats = FPlatformMemory::GetStats();
				const uint64 ThresholdMB = (ConfiguredThresholdMB > 0)
					? static_cast<uint64>(ConfiguredThresholdMB)
					: (UE::LowSpecEditor::IsVeryLowRAM() ? 768ull : 1536ull);
				const uint64 ThresholdBytes = ThresholdMB * 1024ull * 1024ull;

				const bool bCriticalOSPressure = (Stats.GetMemoryPressureStatus() == FPlatformMemoryStats::EMemoryPressureStatus::Critical);
				const bool bLowAvailPhys = (Stats.AvailablePhysical > 0 && Stats.AvailablePhysical < ThresholdBytes);
				const bool bUserIdleEnough = (GetSecondsSinceLastUserInput() >= 2.0);

				if (bCriticalOSPressure || (bLowAvailPhys && bUserIdleEnough))
				{
					double BeforeMB = 0.0;
					double AfterMB = 0.0;
					TrimMemoryNow(bCriticalOSPressure ? TEXT("os_memory_pressure") : TEXT("low_available_ram"),
						/*bCollectGarbage=*/true, /*bFlushRendering=*/true, BeforeMB, AfterMB, /*bFlushSlateCaches=*/true);

					LastPressureTrimTimeSec = FPlatformTime::Seconds();
					const double ReclaimedMB = BeforeMB - AfterMB;
					if (ReclaimedMB < 32.0)
					{
						CurrentPressureCooldownSec = (CurrentPressureCooldownSec < 180.0) ? 180.0 : 300.0;
					}
					else
					{
						CurrentPressureCooldownSec = FMath::Max(60.0, TransitionCooldownSec);
					}
				}
			}
		}
	}

	void FLowSpecEditorHost::OnEndPIE(const bool bIsSimulating)
	{
		ScheduleDeferredTrim(bIsSimulating ? TEXT("end_sie") : TEXT("end_pie"), /*bCollectGarbage=*/true, /*bFlushRendering=*/true);
	}

	void FLowSpecEditorHost::OnPostLoadMap(UWorld* LoadedWorld)
	{
		if (LoadedWorld && LoadedWorld->WorldType == EWorldType::Editor)
		{
			ScheduleDeferredTrim(TEXT("load_map"), /*bCollectGarbage=*/false, /*bFlushRendering=*/true);
		}
	}

	void FLowSpecEditorHost::OnAssetClosedInEditor(UObject* Asset, IAssetEditorInstance* EditorInstance)
	{
		if (IsEngineExitRequested())
		{
			return;
		}
		ScheduleDeferredTrim(TEXT("close_asset_editor"), /*bCollectGarbage=*/true, /*bFlushRendering=*/false);
	}
}

#undef LOCTEXT_NAMESPACE
