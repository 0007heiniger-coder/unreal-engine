// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Delegates/IDelegateInstance.h"

class FEditorViewportClient;
class IAssetEditorInstance;
class UObject;
class UWorld;

namespace UE::LowSpecEditor
{
	/**
	 * Runtime coordinator for Low-Spec & Full-UI `-LiteEditor` sessions inside UnrealEd.
	 *
	 * Preserves the full Slate Level Editor UI while coordinating:
	 * - Post-RHI runtime CVar budgets & High-DPI viewport guardrails
	 * - Smart Edit Mode FPS cap & idle tick throttling (instant 0ms wake on input; never throttles PIE/compiles)
	 * - Pausing continuous realtime rendering on unfocused/unhovered secondary preview viewports & idle level viewports
	 * - Deferred allocator & GPU memory trimming after PIE stop, map transitions, and closing asset editors
	 * - Lightweight OS memory-pressure polling (Windows LowMemoryResourceNotification + AvailablePhysical threshold)
	 */
	class FLowSpecEditorHost
	{
	public:
		static FLowSpecEditorHost& Get();

		/** Called during EditorInit after RHI & GEditor exist (skipped in -AgentEditor mode). */
		void Initialize();

		/** Called once MainFrame and editor subsystems are initialized. */
		void OnEditorInitialized();

		/** Called during EditorExit to detach delegates cleanly. */
		void Shutdown();

		/** Called each frame from UEditorEngine::Tick to run deferred trims and periodic OS memory pressure checks. */
		void Tick(float DeltaSeconds);

		/**
		 * Returns desired Edit Mode max tick rate (Hz) when LowSpecEditor throttling applies, or 0.0f to leave uncapped.
		 * Always returns 0.0f during PIE/SIE, shader/asset compilation, drag-and-drop, benchmarking, or automation.
		 */
		float GetDesiredMaxTickRate() const;

		/**
		 * Applies non-destructive realtime overrides to pause unfocused/unhovered secondary preview viewports
		 * and idle level viewports, handing shared laptop TDP back to the CPU when the user is not interacting with 3D.
		 */
		void UpdateViewportRealtimeOverrides(const TArray<FEditorViewportClient*>& AllViewportClients) const;

		/** Schedule a deferred memory trim on a subsequent safe editor tick (coalesced with cooldown). */
		void ScheduleDeferredTrim(const TCHAR* Reason, bool bCollectGarbage = true, bool bFlushRendering = true);

		/** Execute GC (optional) + memory trim delegate + RT pool free + render flush (optional) + FMemory::Trim(true) immediately. */
		void TrimMemoryNow(const TCHAR* Reason, bool bCollectGarbage, bool bFlushRendering, double& OutBeforeMB, double& OutAfterMB, bool bFlushSlateCaches = false);

		/** True if High-DPI viewport down-guard should apply (integrated/low-VRAM GPU or -LiteEditor). */
		static bool ShouldGuardHighDPIViewport();

		/** Maximum viewport rendering resolution guardrail (900 for <=8 GB, 1080 for >8 GB UMA/low-VRAM/-LiteEditor, or 0 if inactive). */
		static int32 GetViewportMaxResolutionGuard();

		/**
		 * Returns true ONLY if the user explicitly saved Key in the user SavedLayer (or CLI/RuntimeChanges)
		 * of IniFilename, ignoring Base/Default static INI layers.
		 */
		static bool HasUserSavedConfigKey(const FString& IniFilename, const TCHAR* Section, FName Key);

	private:
		FLowSpecEditorHost() = default;

		bool IsBusyOrInteractiveWorkActive() const;
		bool IsSafeForMemoryTrim() const;
		double GetSecondsSinceLastUserInput() const;

		void OnEndPIE(const bool bIsSimulating);
		void OnPostLoadMap(UWorld* LoadedWorld);
		void OnAssetClosedInEditor(UObject* Asset, IAssetEditorInstance* EditorInstance);

		bool bInitialized = false;
		bool bAssetEditorHooked = false;
		bool bInTrimMemory = false;

		// Deferred trim state
		bool bPendingTrim = false;
		bool bPendingTrimGC = false;
		bool bPendingTrimFlush = false;
		int32 PendingTrimDelayFrames = 0;
		FString PendingTrimReason;
		double LastTrimTimeSec = 0.0;
		double LastPressurePollTimeSec = 0.0;
		double LastPressureTrimTimeSec = 0.0;
		double CurrentPressureCooldownSec = 60.0;

		FDelegateHandle EndPIEHandle;
		FDelegateHandle PostLoadMapHandle;
		FDelegateHandle AssetClosedHandle;
	};
}
