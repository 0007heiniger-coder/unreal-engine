// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreTypes.h"

/**
 * Proactive Jetsam unified-memory headroom controller for iOS (standalone & Unreal-as-a-Library).
 * Polls os_proc_available_memory() and Darwin memory-pressure state on the game thread,
 * preserving 100% stock budgets at healthy headroom and contracting streaming/pool caches
 * smoothly before Jetsam termination or while backgrounded.
 */
class FIOSJetsamMemoryController
{
public:
	/** Advances the iOS Jetsam memory controller on the game thread (no-op when disabled or non-iOS). */
	ENGINE_API static void Tick(float DeltaSeconds);

	/**
	 * Shared cooldown gate across iOS memory-warning handlers and the Jetsam controller so a single
	 * Darwin pressure event does not trigger duplicate trims, while still allowing immediate
	 * Warning -> Critical escalation.
	 */
	ENGINE_API static bool TryAcquireMemoryTrimCooldown(double NowSeconds, bool bCritical, double WarnCooldownSeconds = 5.0, double CriticalCooldownSeconds = 2.0);
};
