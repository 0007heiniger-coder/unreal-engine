// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "Apple/IOSJetsamMemoryController.h"

#if PLATFORM_IOS

#include "CoreGlobals.h"
#include "HAL/IConsoleManager.h"
#include "HAL/MemoryBase.h"
#include "HAL/PlatformMath.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformTime.h"
#include "IOS/IOSPlatformMemory.h"
#include "Logging/LogMacros.h"
#include "Math/UnrealMathUtility.h"
#include "Misc/CoreDelegates.h"
#include "RenderTargetPool.h"
#include "RenderGraphUtils.h"
#include "RenderingThread.h"
#include "RHICommandList.h"
#include "UObject/NameTypes.h"

#include "Apple/PreAppleSystemHeaders.h"
#include <os/proc.h>
#include "Apple/PostAppleSystemHeaders.h"

#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogIOSJetsamMemory, Log, All);

static TAutoConsoleVariable<int32> CVarIOSEnableJetsamBudgetController(
	TEXT("ios.EnableJetsamBudgetController"),
	1,
	TEXT("When non-zero on iOS, monitors os_proc_available_memory() and Darwin memory pressure to proactively reclaim unused allocator/RHI caches and run immediate background trim before Jetsam termination, while preserving 100% stock visual quality by default."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarIOSJetsamAllowQualityReduction(
	TEXT("ios.JetsamAllowQualityReduction"),
	0,
	TEXT("Opt-in emergency policy (default 0 for strict 100% visual parity). When non-zero, also contracts r.Streaming.PoolSize under verified memory pressure or critical Jetsam headroom."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarIOSJetsamWarnHeadroomMB(
	TEXT("ios.JetsamWarnHeadroomMB"),
	256,
	TEXT("Remaining Jetsam headroom threshold in MiB below which opt-in streaming contraction scales once Darwin pressure warning or critical headroom occurs (default: 256 MiB)."),
	ECVF_Default);

static TAutoConsoleVariable<int32> CVarIOSJetsamCriticalHeadroomMB(
	TEXT("ios.JetsamCriticalHeadroomMB"),
	128,
	TEXT("Remaining Jetsam headroom threshold in MiB below which critical-tier cache reclamation and RHI resource flushes trigger (default: 128 MiB)."),
	ECVF_Default);

namespace UE::IOSJetsamMemory::Private
{
	constexpr double PollIntervalSeconds = 0.5; // 2 Hz
	constexpr double WarnTrimCooldownSeconds = 10.0;
	constexpr double CriticalTrimCooldownSeconds = 5.0;
	constexpr float DeadbandFraction = 0.12f;
	constexpr int32 RecoveryHysteresisMB = 64;
	constexpr int32 MinStreamingPoolMB = 64;

	enum class EPressureTier : uint8
	{
		Healthy,
		Warning,
		CriticalOrBackground
	};

	static const FName& GetManagedCVarTag()
	{
		static const FName Tag(TEXT("IOSJetsamUMA"));
		return Tag;
	}

	struct FManagedIntCVarState
	{
		const TCHAR* Name = nullptr;
		IConsoleVariable* CVar = nullptr;
		int32 SavedIntValue = 0;
		bool bHasSnapshot = false;
		bool bModifiedWithTempTag = false;

		void Snapshot()
		{
			CVar = IConsoleManager::Get().FindConsoleVariable(Name, false);
			bModifiedWithTempTag = false;
			bHasSnapshot = (CVar != nullptr);
			if (CVar != nullptr)
			{
				SavedIntValue = CVar->GetInt();
			}
		}

		int32 GetCurrentInt()
		{
			if (!bHasSnapshot)
			{
				Snapshot();
			}
			return (CVar != nullptr) ? CVar->GetInt() : 0;
		}

		void ApplyInt(int32 NewValue)
		{
			if (!bHasSnapshot)
			{
				Snapshot();
			}
			if (CVar == nullptr || CVar->GetInt() == NewValue)
			{
				return;
			}

			// Only overlay using our tagged ECVF_SetByTemp slot so user console commands and
			// scalability/profile updates are never overwritten or permanently promoted on restore.
			const EConsoleVariableFlags CurrentPriority = static_cast<EConsoleVariableFlags>(CVar->GetFlags() & ECVF_SetByMask);
			if (CurrentPriority <= ECVF_SetByTemp)
			{
				CVar->Set(NewValue, ECVF_SetByTemp, GetManagedCVarTag());
				bModifiedWithTempTag = true;
			}
		}

		void Restore()
		{
			if (bModifiedWithTempTag && CVar != nullptr)
			{
				// Unset cleanly pops only our temporary overlay and restores whatever underlying
				// priority value is currently active (including newer scalability/profile updates).
				CVar->Unset(ECVF_SetByTemp, GetManagedCVarTag());
			}
			ResetState();
		}

		void ResetState()
		{
			CVar = nullptr;
			SavedIntValue = 0;
			bHasSnapshot = false;
			bModifiedWithTempTag = false;
		}
	};

	struct FControllerState
	{
		bool bWasEnabled = false;
		bool bDelegatesBound = false;
		bool bContracted = false;
		bool bHasCapturedPoolBaseline = false;
		int32 CapturedBaselinePoolMB = 0;
		EPressureTier CurrentTier = EPressureTier::Healthy;

		std::atomic<bool> bInBackground{false};
		std::atomic<bool> bForceImmediatePoll{false};
		bool bHasPolled = false;
		double LastPollTimeSeconds = 0.0;

		FManagedIntCVarState PoolSizeCVar{ TEXT("r.Streaming.PoolSize") };
		FManagedIntCVarState MaxRetainedMipsCVar{ TEXT("r.Streaming.MaxRetainedMipsMB") };
		FManagedIntCVarState VerseHeapMinTriggerCVar{ TEXT("verse.HeapMinimumTrigger") };

		void EnsureDelegatesBound()
		{
			if (bDelegatesBound)
			{
				return;
			}
			bDelegatesBound = true;

			FCoreDelegates::ApplicationWillEnterBackgroundDelegate.AddLambda([this]()
			{
				bInBackground.store(true, std::memory_order_relaxed);
				bForceImmediatePoll.store(true, std::memory_order_relaxed);

				// Execute background trim synchronously while UIBackgroundTask is active because
				// iOS suspends the process before UEngine::UpdateTimeAndHandleMaxTickRate() ticks again.
				if (CVarIOSEnableJetsamBudgetController.GetValueOnAnyThread() != 0
					&& !IsEngineExitRequested()
					&& GIsGameThreadIdInitialized
					&& IsInGameThread())
				{
					HandleEnterBackgroundOnGameThread();
				}
			});

			FCoreDelegates::ApplicationHasEnteredForegroundDelegate.AddLambda([this]()
			{
				bInBackground.store(false, std::memory_order_relaxed);
				bForceImmediatePoll.store(true, std::memory_order_relaxed);
			});
		}

		void SnapshotAll()
		{
			PoolSizeCVar.Snapshot();
			MaxRetainedMipsCVar.Snapshot();
			VerseHeapMinTriggerCVar.Snapshot();

			// Capture the effective streaming pool baseline ONCE on entry into contraction so
			// percentage-based (-1) pools never ratchet down across polls and unlimited (0) pools
			// are preserved without clamping.
			bHasCapturedPoolBaseline = false;
			CapturedBaselinePoolMB = 0;
			if (PoolSizeCVar.bHasSnapshot)
			{
				if (PoolSizeCVar.SavedIntValue > 0)
				{
					CapturedBaselinePoolMB = PoolSizeCVar.SavedIntValue;
					bHasCapturedPoolBaseline = true;
				}
				else if (PoolSizeCVar.SavedIntValue == -1)
				{
					const int32 EffectiveMB = static_cast<int32>(GTexturePoolSize / (1024LL * 1024LL));
					if (EffectiveMB > 0)
					{
						CapturedBaselinePoolMB = EffectiveMB;
						bHasCapturedPoolBaseline = true;
					}
				}
				// SavedIntValue == 0 means unlimited streaming pool -> leave untouched.
			}
		}

		void RestoreAll()
		{
			PoolSizeCVar.Restore();
			MaxRetainedMipsCVar.Restore();
			VerseHeapMinTriggerCVar.Restore();
			bContracted = false;
			bHasCapturedPoolBaseline = false;
			CapturedBaselinePoolMB = 0;
		}

		void ApplyDeadbandInt(FManagedIntCVarState& CVarState, int32 TargetValue, bool bForceImmediate)
		{
			const int32 CurValue = CVarState.GetCurrentInt();
			const bool bExceedsDeadband = FMath::Abs(TargetValue - CurValue) > (DeadbandFraction * static_cast<float>(FMath::Max(1, CurValue)));
			if (bForceImmediate || CurValue <= 0 || bExceedsDeadband)
			{
				CVarState.ApplyInt(TargetValue);
			}
		}

		void TriggerTrim(double NowSeconds, bool bCritical, bool bFlushRenderTargets)
		{
			if (!FIOSJetsamMemoryController::TryAcquireMemoryTrimCooldown(NowSeconds, bCritical, WarnTrimCooldownSeconds, CriticalTrimCooldownSeconds))
			{
				return;
			}

			// FMemory::Trim(true) runs safely on GameThread and broadcasts GetMemoryTrimDelegate().
			FMemory::Trim(true);
			FCoreDelegates::GetLowLevelAllocatorMemoryTrimDelegate().Broadcast();
			if (bCritical && bInBackground.load(std::memory_order_relaxed))
			{
				FCoreDelegates::ApplicationShouldUnloadResourcesDelegate.Broadcast();
			}

			if (bFlushRenderTargets && GIsRHIInitialized && !IsEngineExitRequested())
			{
				ENQUEUE_RENDER_COMMAND(IOSJetsamBudgetTrimRT)(
					[bCritical](FRHICommandListImmediate& RHICmdList)
					{
						GRenderTargetPool.FreeUnusedResources();
						GRenderTargetPool.TickPoolElements();
						RDGFreeUnusedBufferPoolResources();
						if (bCritical)
						{
							RHICmdList.ImmediateFlush(EImmediateFlushType::FlushRHIThreadFlushResources);
						}
					});
				if (bCritical)
				{
					// Ensure GPU pool release finishes before iOS suspends the process on background/critical trim.
					FlushRenderingCommands();
				}
			}
		}

		void ApplyContractedState(EPressureTier Tier, int32 AvailableMB, bool bHasAvailableMB, int32 WarnMB, int32 CritMB, double NowSeconds, bool bTierWorsened, bool bAllowQualityReduction)
		{
			if (!bContracted)
			{
				SnapshotAll();
				bContracted = true;
			}

			// Always enable zero-visual-impact memory reclamation controls under pressure.
			// Reclaiming extra non-wanted retained mips preserves 100% of visible/wanted mips.
			if (MaxRetainedMipsCVar.bHasSnapshot)
			{
				MaxRetainedMipsCVar.ApplyInt(0);
			}
			// NOTE: Do NOT force rhi.Metal.ResourcePurgeInPool=1 under memory warnings: marking
			// pooled Metal buffers/textures Volatile during active rendering lets Darwin evict
			// backing pages to Empty and trigger IOGPU hangs under heavy scenes.
			if (VerseHeapMinTriggerCVar.bHasSnapshot && VerseHeapMinTriggerCVar.SavedIntValue > 0)
			{
				const int32 TargetVerseTrigger = (Tier == EPressureTier::CriticalOrBackground)
					? FMath::Min(VerseHeapMinTriggerCVar.SavedIntValue, 16 * 1024 * 1024)
					: FMath::Min(VerseHeapMinTriggerCVar.SavedIntValue, 24 * 1024 * 1024);
				ApplyDeadbandInt(VerseHeapMinTriggerCVar, TargetVerseTrigger, bTierWorsened);
			}

			// Opt-in only: never alter streaming texture mip budgets in strict 100%-parity mode.
			if (bAllowQualityReduction && bHasCapturedPoolBaseline && CapturedBaselinePoolMB > 0)
			{
				if (Tier == EPressureTier::CriticalOrBackground)
				{
					const int32 TargetPoolMB = FMath::Min(CapturedBaselinePoolMB, MinStreamingPoolMB);
					ApplyDeadbandInt(PoolSizeCVar, TargetPoolMB, bTierWorsened);
				}
				else
				{
					const float SpanMB = static_cast<float>(FMath::Max(1, WarnMB - CritMB));
					const float Alpha = bHasAvailableMB
						? FMath::Clamp(static_cast<float>(AvailableMB - CritMB) / SpanMB, 0.0f, 1.0f)
						: 0.5f;
					const float Scale = 0.25f + 0.35f * Alpha; // [0.25, 0.60] of captured baseline
					const int32 TargetPoolMB = FMath::Clamp(
						FMath::RoundToInt(static_cast<float>(CapturedBaselinePoolMB) * Scale),
						FMath::Min(CapturedBaselinePoolMB, MinStreamingPoolMB),
						CapturedBaselinePoolMB);
					ApplyDeadbandInt(PoolSizeCVar, TargetPoolMB, bTierWorsened);
				}
			}

			// Trim once on tier worsening (rather than hitching every 5 s in steady foreground play),
			// and only flush pooled render targets on Critical/Background so RDG does not immediately reallocate them.
			if (bTierWorsened)
			{
				const bool bCritical = (Tier == EPressureTier::CriticalOrBackground);
				TriggerTrim(NowSeconds, bCritical, bCritical);
			}
		}

		void HandleEnterBackgroundOnGameThread()
		{
			const double NowSeconds = FPlatformTime::Seconds();
			const bool bTierWorsened = (CurrentTier != EPressureTier::CriticalOrBackground);
			CurrentTier = EPressureTier::CriticalOrBackground;

			const int32 CritMB = FMath::Clamp(CVarIOSJetsamCriticalHeadroomMB.GetValueOnGameThread(), 32, 1024);
			const int32 WarnMB = FMath::Max(CritMB + 32, FMath::Clamp(CVarIOSJetsamWarnHeadroomMB.GetValueOnGameThread(), 64, 2048));
			const bool bAllowQualityReduction = (CVarIOSJetsamAllowQualityReduction.GetValueOnGameThread() != 0);

			ApplyContractedState(EPressureTier::CriticalOrBackground, 0, false, WarnMB, CritMB, NowSeconds, bTierWorsened, bAllowQualityReduction);
		}

		void DisableAndReset()
		{
			if (bContracted)
			{
				RestoreAll();
			}
			bWasEnabled = false;
			CurrentTier = EPressureTier::Healthy;
			bHasPolled = false;
			bForceImmediatePoll.store(false, std::memory_order_relaxed);
			LastPollTimeSeconds = 0.0;
		}
	};

	static FControllerState& GetState()
	{
		static FControllerState State;
		return State;
	}
} // namespace UE::IOSJetsamMemory::Private

bool FIOSJetsamMemoryController::TryAcquireMemoryTrimCooldown(double NowSeconds, bool bCritical, double WarnCooldownSeconds, double CriticalCooldownSeconds)
{
	static std::atomic<double> SharedLastWarnTrimTime{-100.0};
	static std::atomic<double> SharedLastCriticalTrimTime{-100.0};

	std::atomic<double>& ActiveClock = bCritical ? SharedLastCriticalTrimTime : SharedLastWarnTrimTime;
	const double MinCooldown = bCritical ? CriticalCooldownSeconds : WarnCooldownSeconds;
	double PrevTrimTime = ActiveClock.load(std::memory_order_relaxed);
	if ((NowSeconds - PrevTrimTime) < MinCooldown)
	{
		return false;
	}
	if (!ActiveClock.compare_exchange_strong(PrevTrimTime, NowSeconds, std::memory_order_acq_rel))
	{
		return false;
	}
	if (bCritical)
	{
		// Critical trim also satisfies any pending Warning window so a Warning tick right after does not double-trim.
		SharedLastWarnTrimTime.store(NowSeconds, std::memory_order_relaxed);
	}
	return true;
}

void FIOSJetsamMemoryController::Tick(float DeltaSeconds)
{
	(void)DeltaSeconds;

	if (IsEngineExitRequested() || !GIsGameThreadIdInitialized || !IsInGameThread() || IsRunningDedicatedServer())
	{
		return;
	}

	using namespace UE::IOSJetsamMemory::Private;

	FControllerState& State = GetState();
	const bool bEnabled = (CVarIOSEnableJetsamBudgetController.GetValueOnGameThread() != 0);
	if (!bEnabled)
	{
		if (State.bWasEnabled)
		{
			State.DisableAndReset();
		}
		return;
	}

	State.EnsureDelegatesBound();
	State.bWasEnabled = true;

	const double NowSeconds = FPlatformTime::Seconds();
	const bool bForced = State.bForceImmediatePoll.exchange(false, std::memory_order_relaxed);
	if (!bForced && State.bHasPolled && (NowSeconds - State.LastPollTimeSeconds) < PollIntervalSeconds)
	{
		return;
	}
	State.LastPollTimeSeconds = NowSeconds;
	State.bHasPolled = true;

	const int32 CritMB = FMath::Clamp(CVarIOSJetsamCriticalHeadroomMB.GetValueOnGameThread(), 32, 1024);
	const int32 WarnMB = FMath::Max(CritMB + 32, FMath::Clamp(CVarIOSJetsamWarnHeadroomMB.GetValueOnGameThread(), 64, 2048));
	const bool bAllowQualityReduction = (CVarIOSJetsamAllowQualityReduction.GetValueOnGameThread() != 0);

	bool bHasAvailableMB = false;
	int32 AvailableMB = -1;
#if !WITH_IOS_SIMULATOR
	// On physical iOS, os_proc_available_memory() returning 0 indicates the process is AT/OVER
	// its Jetsam limit — NEVER treat 0 as unavailable/healthy.
	const size_t AvailableBytes = os_proc_available_memory();
	bHasAvailableMB = true;
	AvailableMB = static_cast<int32>(FMath::Min<uint64>(AvailableBytes / (1024ULL * 1024ULL), static_cast<uint64>(MAX_int32)));
#endif

	// Read Darwin pressure status directly via atomic load (avoiding full FPlatformMemory::GetStats() syscalls at 2 Hz).
	const FGenericPlatformMemoryStats::EMemoryPressureStatus PressureStatus = FIOSPlatformMemory::GetMemoryPressureStatus();
	const bool bInBackground = State.bInBackground.load(std::memory_order_relaxed);

	EPressureTier NextTier = EPressureTier::Healthy;
	if (bInBackground
		|| PressureStatus == FGenericPlatformMemoryStats::EMemoryPressureStatus::Critical
		|| (bHasAvailableMB && AvailableMB < CritMB))
	{
		NextTier = EPressureTier::CriticalOrBackground;
	}
	else if (PressureStatus == FGenericPlatformMemoryStats::EMemoryPressureStatus::Warning)
	{
		// Require an actual Darwin Warning pressure notification (rather than a static <256 MiB
		// headroom number that is normal on 4–6 GB devices) before entering Warning tier.
		NextTier = EPressureTier::Warning;
	}
	else if (State.bContracted && bHasAvailableMB && AvailableMB < (WarnMB + RecoveryHysteresisMB))
	{
		// Hysteresis band prevents thrashing right after recovering from Warning/Critical pressure.
		NextTier = EPressureTier::Warning;
	}

	const EPressureTier PrevTier = State.CurrentTier;
	const bool bTierWorsened = (static_cast<uint8>(NextTier) > static_cast<uint8>(PrevTier));
	State.CurrentTier = NextTier;

	if (NextTier == EPressureTier::Healthy)
	{
		if (State.bContracted)
		{
			State.RestoreAll();
			UE_LOG(LogIOSJetsamMemory, Log, TEXT("iOS Jetsam headroom healthy (%d MiB available); restored stock Metal/streaming CVars."), AvailableMB);
		}
		return;
	}

	State.ApplyContractedState(NextTier, AvailableMB, bHasAvailableMB, WarnMB, CritMB, NowSeconds, bTierWorsened, bAllowQualityReduction);

	if (NextTier != PrevTier)
	{
		UE_LOG(LogIOSJetsamMemory, Log,
			TEXT("iOS Jetsam tier -> %s (available=%d MiB, pressure=%d, background=%d, qualityReduction=%d)"),
			(NextTier == EPressureTier::CriticalOrBackground) ? TEXT("Critical/Background") : TEXT("Warning"),
			AvailableMB,
			static_cast<int32>(PressureStatus),
			bInBackground ? 1 : 0,
			bAllowQualityReduction ? 1 : 0);
	}
}

#endif // PLATFORM_IOS
