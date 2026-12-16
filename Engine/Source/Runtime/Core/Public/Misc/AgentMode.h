// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreTypes.h"

/**
 * UE 5.9: agent mode, one switch for "a machine is driving this process".
 *
 * `-AgentMode` on the command line, or `UE_AGENT_MODE=1` in the environment (so child processes inherit it), turns on, when
 * FCommandLine::Set first sees it:
 *   - the switches it implies, appended to the command line when missing: -AgentMode -unattended -nosplash -nopause, and
 *     -RenderOffScreen unless -nullrhi is given; -JsonStdOut (unless -AgentModeTextStdOut) and -FullStdOutLogOutput;
 *   - on Windows the error mode for this process and its children (no "program stopped working" or critical-error boxes);
 *   - UE_AGENT_MODE=1 in the environment, for every process this one starts;
 *   - never-modal dialogs (FWindowsPlatformMisc::MessageBoxExt answers with the default and logs it);
 *   - the run result file and UE_RUN markers (Misc/RunResult.h);
 *   - a logged random seed: after engine init FMath::RandInit/SRandInit get -AgentSeed=<n>, or a seed derived from
 *     the clock, printed as `UE_RUN SEED <n>`, so passing that -AgentSeed= again repeats the run's random choices.
 * Without the switch nothing changes.
 */
namespace UE::AgentMode
{
	/** True when agent mode is on (also inherited). False before FCommandLine::Set has run. */
	CORE_API bool IsEnabled();

	/**
	 * True when lightweight single-viewport agentic editor mode is active (-AgentEditor or UE_AGENT_EDITOR=1).
	 * Strips heavy editor UI chrome (LevelEditor, ContentBrowser, Outliner, Details, StatusBar, etc.) while
	 * keeping UEditorEngine, GPU rendering, in-window PIE, and CLI/MCP control.
	 * Does not force -RenderOffScreen unless -RenderOffScreen, -Headless, or -AgentMode is also specified.
	 */
	CORE_API bool IsAgentEditorEnabled();

	/**
	 * True when this process only inherited agent mode from an agent-mode parent (UE_AGENT_MODE=1 with
	 * UE_AGENT_MODE_PARENT set, no -AgentMode of its own): dialogs and error boxes stay suppressed, but it gets no implied
	 * switches, no result or instance file, no hang default and no mangled-argument exit. -NoAgentMode or UE_AGENT_MODE=0
	 * turns agent mode off entirely.
	 */
	CORE_API bool IsInherited();

	/** The run's seed: -AgentSeed=<n>, or the one derived at start-up. 0 outside agent mode. */
	CORE_API uint32 GetSeed();

	/**
	 * Lightweight cross-module state for PixelStreaming2 / remote viewer integration in -AgentEditor mode.
	 * Avoids hard-linking PixelStreaming2 from Core or UnrealEd while allowing FAgentEditorHost to wake
	 * from idle tick throttling when remote peers connect and drop back to idle when peer count == 0.
	 */
	CORE_API void SetStreamingActive(bool bActive);
	CORE_API bool IsStreamingActive();
	CORE_API void SetStreamingPeerCount(int32 PeerCount);
	CORE_API int32 GetStreamingPeerCount();

	namespace Private
	{
		/**
		 * Called by FCommandLine::Set with its buffer. When agent mode is requested, appends the implied switches (within
		 * Capacity characters, including the terminator) and prepares the process once. Returns true when agent mode is on.
		 */
		CORE_API bool ApplyToCommandLine(TCHAR* CommandLine, int32 Capacity);
	}
}
