// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AudioDevice.h"
#include "AudioDeviceHandle.h"
#include "AudioDeviceManager.h"
#include "AudioThread.h"
#include "HAL/PlatformProcess.h"
#include "HAL/PlatformTime.h"
#include "Misc/Optional.h"
#include "Sound/SoundSubmix.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#include <atomic>

extern CORE_API std::atomic<bool> GIsAudioThreadSuspended;

namespace AudioDeviceTeardownTest
{
	static FAudioDeviceHandle RequestUniqueNonRealtimeDevice(FAudioDeviceManager& DeviceManager)
	{
		// Creating a device still needs the audio thread suspended. Only the teardown is under test.
		FAudioThreadSuspendContext AudioThreadSuspend;

		FAudioDeviceParams Params;
		Params.Scope = EAudioDeviceScope::Unique;
		Params.RenderMode = Audio::EDeviceRenderMode::NonRealtime;

		// A device class that isn't multiclient shares an existing device, whose last handle the test wouldn't own.
		const uint8 NumDevicesBefore = DeviceManager.GetNumActiveAudioDevices();
		FAudioDeviceHandle Handle = DeviceManager.RequestAudioDevice(Params);
		return DeviceManager.GetNumActiveAudioDevices() > NumDevicesBefore ? MoveTemp(Handle) : FAudioDeviceHandle();
	}

	// Destroy listeners run right before the device's subsystems deinitialize, so this sees what Deinitialize does.
	class FSuspendedAtDestroy
	{
	public:
		UE_NONCOPYABLE(FSuspendedAtDestroy);

		explicit FSuspendedAtDestroy(Audio::FDeviceId InDeviceID)
		{
			DelegateHandle = FAudioDeviceManagerDelegates::OnAudioDeviceDestroyed.AddLambda([this, InDeviceID](Audio::FDeviceId DestroyedID)
			{
				if (DestroyedID == InDeviceID)
				{
					bSuspended = GIsAudioThreadSuspended.load();
				}
			});
		}

		~FSuspendedAtDestroy()
		{
			FAudioDeviceManagerDelegates::OnAudioDeviceDestroyed.Remove(DelegateHandle);
		}

		bool WasSuspended() const
		{
			return bSuspended.Get(false);
		}

	private:
		FDelegateHandle DelegateHandle;
		TOptional<bool> bSuspended;
	};

	static void WaitForAudioThread()
	{
		FAudioCommandFence Fence;
		Fence.BeginFence();
		Fence.Wait();
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAudioDeviceTeardownWithSubmixesTest,
	"Audio.Engine.AudioDeviceManager.TeardownWithAudioThreadRunning",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FAudioDeviceTeardownWithSubmixesTest::RunTest(const FString& Parameters)
{
	using namespace AudioDeviceTeardownTest;

	FAudioDeviceManager* DeviceManager = FAudioDeviceManager::Get();
	if (!DeviceManager)
	{
		AddInfo(TEXT("Audio is disabled in this process; skipping."));
		return true;
	}

	if (!IsAudioThreadRunning())
	{
		AddInfo(TEXT("No audio thread in this process, so teardown can't race it; skipping."));
		return true;
	}

	// Teardown unregisters every loaded submix, and each unregister posts an audio-thread command.
	TArray<TStrongObjectPtr<USoundSubmix>> Submixes;
	for (int32 Index = 0; Index < 8; ++Index)
	{
		Submixes.Emplace(NewObject<USoundSubmix>(GetTransientPackage()));
	}

	for (int32 Round = 0; Round < 16; ++Round)
	{
		FAudioDeviceHandle Device = RequestUniqueNonRealtimeDevice(*DeviceManager);
		if (!TestTrue(TEXT("Created its own NonRealtime device"), Device.IsValid()))
		{
			return false;
		}

		{
			FAudioThreadSuspendContext AudioThreadSuspend;
			for (const TStrongObjectPtr<USoundSubmix>& Submix : Submixes)
			{
				Device->RegisterSoundSubmix(Submix.Get(), true);
			}
		}

		const Audio::FDeviceId DeviceID = Device.GetDeviceID();
		FSuspendedAtDestroy SuspendedAtDestroy(DeviceID);
		Device.Reset();
		WaitForAudioThread();

		if (!TestFalse(*FString::Printf(TEXT("Round %d: the device is gone once its last handle is released"), Round), DeviceManager->IsValidAudioDevice(DeviceID)))
		{
			return false;
		}
		if (!TestTrue(*FString::Printf(TEXT("Round %d: the audio thread is suspended before the device deinitializes"), Round), SuspendedAtDestroy.WasSuspended()))
		{
			return false;
		}
	}

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FAudioDeviceTeardownFromAudioThreadTest,
	"Audio.Engine.AudioDeviceManager.LastHandleReleasedOnAudioThread",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FAudioDeviceTeardownFromAudioThreadTest::RunTest(const FString& Parameters)
{
	using namespace AudioDeviceTeardownTest;

	FAudioDeviceManager* DeviceManager = FAudioDeviceManager::Get();
	if (!DeviceManager)
	{
		AddInfo(TEXT("Audio is disabled in this process; skipping."));
		return true;
	}

	if (!IsAudioThreadRunning())
	{
		AddInfo(TEXT("No audio thread in this process; skipping."));
		return true;
	}

	// An audio-thread command that holds a device handle, as AAudioVolume's proxy commands do, can end up
	// holding the last one. Releasing it there hands the release to the game thread.
	FAudioDeviceHandle Device = RequestUniqueNonRealtimeDevice(*DeviceManager);
	if (!TestTrue(TEXT("Created its own NonRealtime device"), Device.IsValid()))
	{
		return false;
	}

	const Audio::FDeviceId DeviceID = Device.GetDeviceID();
	FSuspendedAtDestroy SuspendedAtDestroy(DeviceID);
	// Polled rather than fenced, so the game thread can't pick up the command and run it itself. Shared, so a late
	// command after a timeout doesn't touch this frame.
	TSharedRef<std::atomic<bool>> bReleased = MakeShared<std::atomic<bool>>(false);
	FAudioThread::RunCommandOnAudioThread([Device = MoveTemp(Device), bReleased]() mutable
	{
		Device.Reset();
		bReleased->store(true);
	});
	// Game-thread commands are batched until flushed.
	FAudioThread::ProcessAllCommands();

	const double TimeoutSeconds = FPlatformTime::Seconds() + 10.0;
	while (!bReleased->load() && FPlatformTime::Seconds() < TimeoutSeconds)
	{
		FPlatformProcess::Sleep(0.001f);
	}

	if (!TestTrue(TEXT("The audio thread ran the release within 10 seconds"), bReleased->load()))
	{
		return false;
	}
	TestTrue(TEXT("The release waits for the game thread, so the device is still there"), DeviceManager->IsValidAudioDevice(DeviceID));

	// The game thread runs it on its next device update. True, as -game ticks, so game-only audio isn't paused.
	DeviceManager->UpdateActiveAudioDevices(true);
	TestFalse(TEXT("The device is gone once the game thread has run the release"), DeviceManager->IsValidAudioDevice(DeviceID));
	TestTrue(TEXT("The audio thread is suspended before the device deinitializes"), SuspendedAtDestroy.WasSuspended());

	return true;
}

#endif // WITH_DEV_AUTOMATION_TESTS
