// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreTypes.h"

/**
 * Low-Spec & Full-UI Lite Editor support (`-LiteEditor`, `-LowSpecEditor`, and automatic hardware adaptation).
 *
 * Unlike `-AgentEditor` (which strips all Slate UI chrome for headless/agentic single-viewport operation),
 * `LowSpecEditor` / `-LiteEditor` preserves the full Unreal Editor UI (Level Editor, Content Browser,
 * Details, Blueprint/Material Editors, PIE/SIE) while drastically lowering RAM, VRAM, shader-compile,
 * High-DPI viewport, plugin, and idle CPU/GPU overhead on low-spec laptops and integrated GPUs
 * (e.g. 8-16 GB RAM, Intel Arc/UHD, AMD Radeon iGPU, 4-6 GB dGPUs).
 *
 * Modes:
 * - Automatic (on desktop interactive editor launches unless `-NoLowSpecEditor` / `UE_LOW_SPEC_EDITOR=0`):
 *     - Early (pre-RHI): activates automatically when physical RAM <= 16 GB.
 *     - Post-RHI: activates GPU/DPI/memory budgets when an integrated GPU (Windows/Linux <= 32 GB RAM)
 *       or low-VRAM discrete GPU (<= 6 GB VRAM) is detected.
 *     - Preserves 100% visual parity and all authoring tools; trims only telemetry/Insights/diagnostic/wrong-OS
 *       plugins, UnrealTraceServer auto-start, UBT ValidatePlatforms, SCW memory spikes, D3D12 UMA over-reservation,
 *       upfront desktop VRAM pools, High-DPI viewport over-rendering, and idle CPU/GPU burn.
 * - Explicit `-LiteEditor` (or `UE_LITE_EDITOR=1` or launching `LiteEditor` executable):
 *     - Enables everything in LowSpecEditor plus an aggressive full-UI plugin diet (disables Fab/Bridge CEF3,
 *       experimental AI/toolsets, enterprise/film importers, unused mobile/VCS/IDE suites — all opt-in via
 *       `-LiteEditorPreset=`, `-LiteEditorPlugins=`, `[LiteEditor.Plugins]`, or `.uproject`), TargetPlatform
 *       culling, and UncontrolledChangelists startup scan suppression.
 */
namespace UE::LowSpecEditor
{
	/** True when any low-spec full-UI editor optimization tier is active (explicit or auto-detected). */
	CORE_API bool IsEnabled();

	/** True when explicit full-UI `-LiteEditor` mode is active (`-LiteEditor`, `UE_LITE_EDITOR=1`, or `LiteEditor` exe). */
	CORE_API bool IsLiteMode();

	/** True when explicitly disabled via `-NoLowSpecEditor`, `-DisableLowSpecEditor`, or `UE_LOW_SPEC_EDITOR=0`. */
	CORE_API bool IsSuppressed();

	/** True when running on <= 16 GB physical RAM (or explicit `-LiteEditor` / `-LowSpecEditor`). */
	CORE_API bool IsLowRAM();

	/** True when running on <= 8 GB physical RAM. */
	CORE_API bool IsVeryLowRAM();

	/** True after RHI init when running on an integrated GPU (UMA) or low-VRAM discrete GPU (<= 6 GB). */
	CORE_API bool IsIntegratedOrLowVRAM();

	/** True when an integrated GPU (UMA) was reported by RHI or simulated via `-SimulateIntegratedGPU`. */
	CORE_API bool IsIntegratedGPU();

	/** Effective physical RAM in GB (honors `-SimulateLowSpecRAMGB=<N>` for testing). */
	CORE_API uint32 GetEffectivePhysicalRAMGB();

	/** Effective dedicated VRAM in MB reported by RHI (0 for UMA / unknown). */
	CORE_API uint64 GetReportedDedicatedVRAMMB();

	/** True when automatic telemetry/Insights/diagnostic plugin culling should run for the full UI editor. */
	CORE_API bool ShouldCullTelemetryPlugins();

	/** True when full-UI `-LiteEditor` extended plugin culling (Fab/Bridge CEF3, enterprise, etc.) should run. */
	CORE_API bool ShouldCullLitePlugins();

	/** True when startup UBT ValidatePlatforms / cross-platform TargetPlatform discovery should be trimmed. */
	CORE_API bool ShouldTrimTargetPlatforms();

	/** True when opt-in GPU quality reduction (`-LiteEditorLowQuality`, `-LowSpecEditorLowQuality`, or `Editor.LowSpec.LowQuality=1`) is requested. */
	CORE_API bool IsLowQualityRequested();

	/**
	 * Called after RHI initialization (from D3D12/D3D11/Vulkan/Metal or UnrealEd) to feed actual GPU properties
	 * into low-spec detection. Safe to call multiple times; idempotent once initialized.
	 */
	CORE_API void NotifyRHIInitialized(bool bInIsIntegratedGPU, uint64 InDedicatedVideoMemoryBytes);

	/**
	 * Applies 100%-visual-parity runtime budgets separated by resource domain:
	 * - RAM budgets (`IsLowRAM()`): SCW memory limit & job-cache cap, streaming temp cap, Slate font-atlas cap.
	 * - VRAM/GPU budgets (`IsIntegratedOrLowVRAM() || IsLiteMode()`): dynamic on-demand VSM/Lumen/Nanite pools,
	 *   compact Nanite scratch buffers, exact RT sizing, VT pool scaling with auto-grow, safe texture pool cap.
	 * - Opt-in quality reduction (`-LiteEditorLowQuality` / `-LowSpecEditorLowQuality` / live `Editor.LowSpec.LowQuality`).
	 * Safe to call multiple times (early post-RHI + post-editor-init); respects higher-priority overrides and preserves
	 * Editor Scalability menu functionality.
	 */
	CORE_API void ApplyRuntimeCVars();

	namespace Private
	{
		/**
		 * Called by FCommandLine::Set with its buffer right after AgentMode::Private::ApplyToCommandLine.
		 * Detects `-LiteEditor` / `-LowSpecEditor` and low-RAM hosts, and appends safe switches (e.g.
		 * `-notraceserver -traceautostart=0 -tracetailmb=0`) when appropriate. Returns true if switches were appended.
		 */
		CORE_API bool ApplyToCommandLine(TCHAR* CommandLine, int32 Capacity);
	}
}
