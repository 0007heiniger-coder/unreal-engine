// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "Performance/AdaptiveThermalGovernorSubsystem.h"

#include "CoreGlobals.h"
#include "Logging/LogMacros.h"
#include "Math/UnrealMathUtility.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(AdaptiveThermalGovernorSubsystem)

DEFINE_LOG_CATEGORY_STATIC(LogThermalGovernorSubsystem, Log, All);

namespace
{
	static inline EAdaptiveThermalLevel ToBlueprintLevel(EThermalGovernorLevel Level)
	{
		return static_cast<EAdaptiveThermalLevel>(static_cast<uint8>(Level));
	}
}

void UAdaptiveThermalGovernorSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
	LastBroadcastLevel = ToBlueprintLevel(Gov.GetCurrentLevel());
	bLastBroadcastGovernorActive = Gov.IsActive();
	bLastBroadcastFramePaceReduced = Gov.IsFramePaceReduced();
	LastBroadcastBaselineFramePace = Gov.GetBaselineFramePace();
	LastBroadcastEmergencyFramePace = Gov.GetActiveEmergencyFramePace();
	LastBroadcastEffectiveFramePace = Gov.GetEffectiveFramePace();

	LevelChangedHandle = Gov.OnLevelChanged.AddUObject(this, &UAdaptiveThermalGovernorSubsystem::HandleLevelChanged);
	FramePaceOverrideChangedHandle = Gov.OnFramePaceOverrideChanged.AddUObject(this, &UAdaptiveThermalGovernorSubsystem::HandleFramePaceOverrideChanged);
	ActiveChangedHandle = Gov.OnActiveChanged.AddUObject(this, &UAdaptiveThermalGovernorSubsystem::HandleActiveChanged);
}

void UAdaptiveThermalGovernorSubsystem::Deinitialize()
{
	FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
	if (LevelChangedHandle.IsValid())
	{
		Gov.OnLevelChanged.Remove(LevelChangedHandle);
		LevelChangedHandle.Reset();
	}
	if (FramePaceOverrideChangedHandle.IsValid())
	{
		Gov.OnFramePaceOverrideChanged.Remove(FramePaceOverrideChangedHandle);
		FramePaceOverrideChangedHandle.Reset();
	}
	if (ActiveChangedHandle.IsValid())
	{
		Gov.OnActiveChanged.Remove(ActiveChangedHandle);
		ActiveChangedHandle.Reset();
	}

	Super::Deinitialize();
}

FAdaptiveThermalStatus UAdaptiveThermalGovernorSubsystem::GetThermalStatus() const
{
	const FAdaptiveThermalGovernor& Gov = FAdaptiveThermalGovernor::Get();
	const FThermalGovernorSample& Sample = Gov.GetLastSample();

	FAdaptiveThermalStatus Status;
	Status.Level = ToBlueprintLevel(Gov.GetCurrentLevel());
	Status.bIsGovernorActive = Gov.IsActive();
	Status.bIsFramePaceReduced = Gov.IsFramePaceReduced();
	Status.BaselineFramePace = Gov.GetBaselineFramePace();
	Status.ActiveEmergencyFramePace = Gov.GetActiveEmergencyFramePace();
	Status.EffectiveFramePace = Gov.GetEffectiveFramePace();
	Status.HeadroomForecast = FMath::IsFinite(Sample.HeadroomForecast) ? Sample.HeadroomForecast : -1.0f;
	Status.bBatteryMode = Sample.bBatteryMode;
	return Status;
}

EAdaptiveThermalLevel UAdaptiveThermalGovernorSubsystem::GetCurrentLevel() const
{
	return ToBlueprintLevel(FAdaptiveThermalGovernor::Get().GetCurrentLevel());
}

bool UAdaptiveThermalGovernorSubsystem::IsFramePaceReduced() const
{
	return FAdaptiveThermalGovernor::Get().IsFramePaceReduced();
}

int32 UAdaptiveThermalGovernorSubsystem::GetBaselineFramePace() const
{
	return FAdaptiveThermalGovernor::Get().GetBaselineFramePace();
}

int32 UAdaptiveThermalGovernorSubsystem::GetActiveEmergencyFramePace() const
{
	return FAdaptiveThermalGovernor::Get().GetActiveEmergencyFramePace();
}

int32 UAdaptiveThermalGovernorSubsystem::GetEffectiveFramePace() const
{
	return FAdaptiveThermalGovernor::Get().GetEffectiveFramePace();
}

bool UAdaptiveThermalGovernorSubsystem::IsGovernorActive() const
{
	return FAdaptiveThermalGovernor::Get().IsActive();
}

int32 UAdaptiveThermalGovernorSubsystem::SetTargetFramePace(int32 TargetFramePace)
{
	const int32 Result = FAdaptiveThermalGovernor::Get().SetTargetFramePace(TargetFramePace);
	BroadcastStatusIfChanged();
	return Result;
}

void UAdaptiveThermalGovernorSubsystem::HandleLevelChanged(EThermalGovernorLevel OldLevel, EThermalGovernorLevel NewLevel)
{
	if (IsEngineExitRequested() || HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed))
	{
		return;
	}
	OnThermalLevelChanged.Broadcast(ToBlueprintLevel(OldLevel), ToBlueprintLevel(NewLevel));
	BroadcastStatusIfChanged();
}

void UAdaptiveThermalGovernorSubsystem::HandleFramePaceOverrideChanged(bool bIsReduced, int32 BaselinePace, int32 EmergencyPace)
{
	(void)bIsReduced;
	(void)BaselinePace;
	(void)EmergencyPace;
	BroadcastStatusIfChanged();
}

void UAdaptiveThermalGovernorSubsystem::HandleActiveChanged(bool bIsActive)
{
	(void)bIsActive;
	BroadcastStatusIfChanged();
}

void UAdaptiveThermalGovernorSubsystem::BroadcastStatusIfChanged()
{
	if (bIsBroadcastingStatus || IsEngineExitRequested() || HasAnyFlags(RF_BeginDestroyed | RF_FinishDestroyed))
	{
		return;
	}

	bIsBroadcastingStatus = true;
	constexpr int32 MaxBroadcastPasses = 8;
	int32 Pass = 0;
	for (; Pass < MaxBroadcastPasses; ++Pass)
	{
		const FAdaptiveThermalStatus Status = GetThermalStatus();
		if (Status.Level == LastBroadcastLevel
			&& Status.bIsGovernorActive == bLastBroadcastGovernorActive
			&& Status.bIsFramePaceReduced == bLastBroadcastFramePaceReduced
			&& Status.BaselineFramePace == LastBroadcastBaselineFramePace
			&& Status.ActiveEmergencyFramePace == LastBroadcastEmergencyFramePace
			&& Status.EffectiveFramePace == LastBroadcastEffectiveFramePace)
		{
			break;
		}

		LastBroadcastLevel = Status.Level;
		bLastBroadcastGovernorActive = Status.bIsGovernorActive;
		bLastBroadcastFramePaceReduced = Status.bIsFramePaceReduced;
		LastBroadcastBaselineFramePace = Status.BaselineFramePace;
		LastBroadcastEmergencyFramePace = Status.ActiveEmergencyFramePace;
		LastBroadcastEffectiveFramePace = Status.EffectiveFramePace;
		OnThermalStatusChangedNative.Broadcast(Status);
		OnThermalStatusChanged.Broadcast(Status);
	}
	if (Pass == MaxBroadcastPasses)
	{
		const FAdaptiveThermalStatus FinalStatus = GetThermalStatus();
		if (FinalStatus.Level != LastBroadcastLevel
			|| FinalStatus.bIsGovernorActive != bLastBroadcastGovernorActive
			|| FinalStatus.bIsFramePaceReduced != bLastBroadcastFramePaceReduced
			|| FinalStatus.BaselineFramePace != LastBroadcastBaselineFramePace
			|| FinalStatus.ActiveEmergencyFramePace != LastBroadcastEmergencyFramePace
			|| FinalStatus.EffectiveFramePace != LastBroadcastEffectiveFramePace)
		{
			UE_LOG(LogThermalGovernorSubsystem, Warning, TEXT("AdaptiveThermalGovernorSubsystem: OnThermalStatusChanged hit %d-pass re-entrancy cap; resyncing cache to live state."), MaxBroadcastPasses);
			LastBroadcastLevel = FinalStatus.Level;
			bLastBroadcastGovernorActive = FinalStatus.bIsGovernorActive;
			bLastBroadcastFramePaceReduced = FinalStatus.bIsFramePaceReduced;
			LastBroadcastBaselineFramePace = FinalStatus.BaselineFramePace;
			LastBroadcastEmergencyFramePace = FinalStatus.ActiveEmergencyFramePace;
			LastBroadcastEffectiveFramePace = FinalStatus.EffectiveFramePace;
		}
	}
	bIsBroadcastingStatus = false;
}
