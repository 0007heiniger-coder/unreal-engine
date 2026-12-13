// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "UnrealEmbedModule.h"
#include "UnrealEmbedSubsystem.h"

#include "Async/Async.h"
#include "Async/TaskGraphInterfaces.h"
#include "Engine/Engine.h"
#include "HAL/PlatformMemory.h"
#include "HAL/PlatformMisc.h"
#include "HAL/UnrealMemory.h"
#include "Misc/App.h"
#include "Misc/ScopeLock.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "UObject/UObjectArray.h"
#include "UObject/WeakObjectPtr.h"

#include <atomic>

extern ENGINE_API float GAverageFPS;
extern ENGINE_API float GAverageMS;

DEFINE_LOG_CATEGORY_STATIC(LogUnrealEmbed, Log, All);

namespace UnrealEmbedPrivate
{
	struct FPendingHostMessage
	{
		FString Target;
		FString Method;
		FString Payload;
	};

	static FCriticalSection GBridgeLock;
	static std::atomic<bool> GIsEmbeddedMode{ false };
	static std::atomic<bool> GIsRenderingPaused{ false };
	static std::atomic<bool> GHasNotifiedReady{ false };

	static TFunction<void(const FString&, const FString&, const FString&)> GHostMessageSender;
	static TFunction<void()> GHostReadyCallback;
	static TFunction<void(bool)> GPlatformPauseHandler;

	static TArray<TWeakObjectPtr<UUnrealEmbedSubsystem>> GSubsystems;
	static TArray<FPendingHostMessage> GPendingMessages;
	static FOnUnrealEmbedNativeMessage GOnHostMessageNative;

	static constexpr int32 MaxPendingMessages = 128;

	static FString EscapeJsonString(const FString& In)
	{
		FString Out;
		Out.Reserve(In.Len() + 8);
		for (const TCHAR Ch : In)
		{
			switch (Ch)
			{
			case TEXT('"'):  Out += TEXT("\\\""); break;
			case TEXT('\\'): Out += TEXT("\\\\"); break;
			case TEXT('\n'): Out += TEXT("\\n"); break;
			case TEXT('\r'): Out += TEXT("\\r"); break;
			case TEXT('\t'): Out += TEXT("\\t"); break;
			default:         Out.AppendChar(Ch); break;
			}
		}
		return Out;
	}

	static bool TryHandleBuiltInSystemMessage(const FString& Target, const FString& Method, const FString& Payload)
	{
		if (!Target.Equals(TEXT("__embed"), ESearchCase::IgnoreCase))
		{
			return false;
		}

		if (Method.Equals(TEXT("ping"), ESearchCase::IgnoreCase))
		{
			FUnrealEmbedBridge::SendMessageToHost(TEXT("__embed"), TEXT("pong"), FUnrealEmbedBridge::GetRuntimeMetricsJson());
			return true;
		}
		if (Method.Equals(TEXT("getMetrics"), ESearchCase::IgnoreCase))
		{
			FUnrealEmbedBridge::SendMessageToHost(TEXT("__embed"), TEXT("metrics"), FUnrealEmbedBridge::GetRuntimeMetricsJson());
			return true;
		}
		if (Method.Equals(TEXT("trimMemory"), ESearchCase::IgnoreCase))
		{
			FUnrealEmbedBridge::TrimMemoryForBackground();
			FUnrealEmbedBridge::SendMessageToHost(TEXT("__embed"), TEXT("memoryTrimmed"), FUnrealEmbedBridge::GetRuntimeMetricsJson());
			return true;
		}
		if (Method.Equals(TEXT("setPause"), ESearchCase::IgnoreCase))
		{
			const bool bPause = Payload.Equals(TEXT("true"), ESearchCase::IgnoreCase) || Payload.Equals(TEXT("1"));
			FUnrealEmbedBridge::SetRenderingPaused(bPause);
			FUnrealEmbedBridge::SendMessageToHost(
				TEXT("__embed"),
				TEXT("pauseChanged"),
				FString::Printf(TEXT("{\"paused\":%s}"), bPause ? TEXT("true") : TEXT("false")));
			return true;
		}

		return false;
	}

	static void DeliverMessageOnGameThread(const FString& Target, const FString& Method, const FString& Payload)
	{
		check(IsInGameThread());

		if (TryHandleBuiltInSystemMessage(Target, Method, Payload))
		{
			return;
		}

		bool bDelivered = false;
		if (GOnHostMessageNative.IsBound())
		{
			GOnHostMessageNative.Broadcast(Target, Method, Payload);
			bDelivered = true;
		}

		TArray<TWeakObjectPtr<UUnrealEmbedSubsystem>> SubsystemsSnapshot;
		{
			FScopeLock Lock(&GBridgeLock);
			GSubsystems.RemoveAll([](const TWeakObjectPtr<UUnrealEmbedSubsystem>& Ptr) { return !Ptr.IsValid(); });
			SubsystemsSnapshot = GSubsystems;
		}

		for (const TWeakObjectPtr<UUnrealEmbedSubsystem>& WeakSub : SubsystemsSnapshot)
		{
			if (UUnrealEmbedSubsystem* Sub = WeakSub.Get())
			{
				if (Sub->OnHostMessage.IsBound())
				{
					Sub->HandleHostMessage(Target, Method, Payload);
					bDelivered = true;
				}
			}
		}

		if (!bDelivered)
		{
			FScopeLock Lock(&GBridgeLock);
			if (GPendingMessages.Num() >= MaxPendingMessages)
			{
				GPendingMessages.RemoveAt(0);
			}
			GPendingMessages.Add({ Target, Method, Payload });
		}
	}
}

class FUnrealEmbedModule : public IUnrealEmbedModule
{
public:
	virtual void StartupModule() override
	{
		UE_LOG(LogUnrealEmbed, Log, TEXT("UnrealEmbed module initialized (embedded=%s)"),
			FUnrealEmbedBridge::IsEmbeddedMode() ? TEXT("true") : TEXT("false"));
	}

	virtual void ShutdownModule() override
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		UnrealEmbedPrivate::GSubsystems.Empty();
		UnrealEmbedPrivate::GPendingMessages.Empty();
	}
};

IMPLEMENT_MODULE(FUnrealEmbedModule, UnrealEmbed)

void FUnrealEmbedBridge::SetEmbeddedMode(bool bInEmbedded)
{
	UnrealEmbedPrivate::GIsEmbeddedMode.store(bInEmbedded, std::memory_order_release);
}

bool FUnrealEmbedBridge::IsEmbeddedMode()
{
	return UnrealEmbedPrivate::GIsEmbeddedMode.load(std::memory_order_acquire);
}

void FUnrealEmbedBridge::RegisterHostMessageSender(TFunction<void(const FString&, const FString&, const FString&)> InSender)
{
	FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
	UnrealEmbedPrivate::GHostMessageSender = MoveTemp(InSender);
}

void FUnrealEmbedBridge::RegisterHostReadyCallback(TFunction<void()> InCallback)
{
	bool bAlreadyReady = false;
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		UnrealEmbedPrivate::GHostReadyCallback = MoveTemp(InCallback);
		bAlreadyReady = UnrealEmbedPrivate::GHasNotifiedReady.load(std::memory_order_acquire);
	}

	if (bAlreadyReady)
	{
		TFunction<void()> CallbackCopy;
		{
			FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
			CallbackCopy = UnrealEmbedPrivate::GHostReadyCallback;
		}
		if (CallbackCopy)
		{
			CallbackCopy();
		}
	}
}

void FUnrealEmbedBridge::RegisterPlatformPauseHandler(TFunction<void(bool)> InHandler)
{
	FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
	UnrealEmbedPrivate::GPlatformPauseHandler = MoveTemp(InHandler);
}

void FUnrealEmbedBridge::SendMessageToHost(const FString& Target, const FString& Method, const FString& Payload)
{
	TFunction<void(const FString&, const FString&, const FString&)> SenderCopy;
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		SenderCopy = UnrealEmbedPrivate::GHostMessageSender;
	}

	if (SenderCopy)
	{
		SenderCopy(Target, Method, Payload);
	}
	else
	{
		UE_LOG(LogUnrealEmbed, Verbose, TEXT("SendMessageToHost dropped (no host sender registered): %s.%s"), *Target, *Method);
	}
}

void FUnrealEmbedBridge::DispatchHostMessage(const FString& Target, const FString& Method, const FString& Payload)
{
	if (IsEngineExitRequested())
	{
		return;
	}

	if (!FTaskGraphInterface::IsRunning())
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		if (UnrealEmbedPrivate::GPendingMessages.Num() >= UnrealEmbedPrivate::MaxPendingMessages)
		{
			UnrealEmbedPrivate::GPendingMessages.RemoveAt(0);
		}
		UnrealEmbedPrivate::GPendingMessages.Add({ Target, Method, Payload });
		return;
	}

	if (IsInGameThread())
	{
		UnrealEmbedPrivate::DeliverMessageOnGameThread(Target, Method, Payload);
	}
	else
	{
		AsyncTask(ENamedThreads::GameThread, [Target, Method, Payload]()
		{
			UnrealEmbedPrivate::DeliverMessageOnGameThread(Target, Method, Payload);
		});
	}
}

void FUnrealEmbedBridge::NotifyHostReady()
{
	const bool bFirstNotification = !UnrealEmbedPrivate::GHasNotifiedReady.exchange(true, std::memory_order_acq_rel);

	if (IsInGameThread())
	{
		FlushPendingHostMessages();
	}
	else if (FTaskGraphInterface::IsRunning())
	{
		AsyncTask(ENamedThreads::GameThread, []()
		{
			FUnrealEmbedBridge::FlushPendingHostMessages();
		});
	}

	if (bFirstNotification)
	{
		TFunction<void()> ReadyCopy;
		{
			FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
			ReadyCopy = UnrealEmbedPrivate::GHostReadyCallback;
		}
		if (ReadyCopy)
		{
			ReadyCopy();
		}
		SendMessageToHost(TEXT("__embed"), TEXT("ready"), GetRuntimeMetricsJson());
	}
}

void FUnrealEmbedBridge::SetRenderingPaused(bool bInPaused)
{
	UnrealEmbedPrivate::GIsRenderingPaused.store(bInPaused, std::memory_order_release);

	TFunction<void(bool)> PauseHandlerCopy;
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		PauseHandlerCopy = UnrealEmbedPrivate::GPlatformPauseHandler;
	}

	if (PauseHandlerCopy)
	{
		PauseHandlerCopy(bInPaused);
	}
}

bool FUnrealEmbedBridge::IsRenderingPaused()
{
	return UnrealEmbedPrivate::GIsRenderingPaused.load(std::memory_order_acquire);
}

void FUnrealEmbedBridge::TrimMemoryForBackground()
{
	auto DoTrimOnGameThread = []()
	{
		if (GEngine)
		{
			GEngine->TrimMemory();
			GEngine->ForceGarbageCollection(true);
		}
		FMemory::Trim(true);

		if (GIsThreadedRendering)
		{
			ENQUEUE_RENDER_COMMAND(UnrealEmbedTrimRenderMemory)([](FRHICommandListImmediate&)
			{
				FMemory::Trim(true);
			});
		}
	};

	if (IsInGameThread())
	{
		DoTrimOnGameThread();
	}
	else if (FTaskGraphInterface::IsRunning() && !IsEngineExitRequested())
	{
		AsyncTask(ENamedThreads::GameThread, MoveTemp(DoTrimOnGameThread));
	}
}

FString FUnrealEmbedBridge::GetRuntimeMetricsJson()
{
	const FPlatformMemoryStats MemStats = FPlatformMemory::GetStats();
	const double UsedMB = static_cast<double>(MemStats.UsedPhysical) / (1024.0 * 1024.0);
	const double FreeMB = static_cast<double>(MemStats.AvailablePhysical) / (1024.0 * 1024.0);
	const double TotalMB = static_cast<double>(MemStats.TotalPhysical) / (1024.0 * 1024.0);
	const double TexPoolMB = static_cast<double>(GTexturePoolSize) / (1024.0 * 1024.0);
	const int32 NumUObjects = GUObjectArray.GetObjectArrayNum();
	const FString RHIName = UnrealEmbedPrivate::EscapeJsonString(FApp::GetGraphicsRHI());
	const FString GPUName = UnrealEmbedPrivate::EscapeJsonString(GRHIAdapterName);

#if PLATFORM_ANDROID
	const TCHAR* PlatformName = TEXT("android");
#elif PLATFORM_IOS
	const TCHAR* PlatformName = TEXT("ios");
#elif PLATFORM_MAC
	const TCHAR* PlatformName = TEXT("macos");
#elif PLATFORM_WINDOWS
	const TCHAR* PlatformName = TEXT("windows");
#else
	const TCHAR* PlatformName = TEXT("other");
#endif

	return FString::Printf(
		TEXT("{\"platform\":\"%s\",\"embedded\":%s,\"paused\":%s,\"fps\":%.1f,\"frameTimeMs\":%.2f,\"usedPhysicalMB\":%.1f,\"availablePhysicalMB\":%.1f,\"totalPhysicalMB\":%.1f,\"texturePoolMB\":%.1f,\"uObjects\":%d,\"rhi\":\"%s\",\"gpu\":\"%s\"}"),
		PlatformName,
		IsEmbeddedMode() ? TEXT("true") : TEXT("false"),
		IsRenderingPaused() ? TEXT("true") : TEXT("false"),
		GAverageFPS,
		GAverageMS,
		UsedMB,
		FreeMB,
		TotalMB,
		TexPoolMB,
		NumUObjects,
		*RHIName,
		*GPUName);
}

FOnUnrealEmbedNativeMessage& FUnrealEmbedBridge::OnHostMessage()
{
	return UnrealEmbedPrivate::GOnHostMessageNative;
}

void FUnrealEmbedBridge::FlushPendingHostMessages()
{
	if (!IsInGameThread())
	{
		if (FTaskGraphInterface::IsRunning() && !IsEngineExitRequested())
		{
			AsyncTask(ENamedThreads::GameThread, []()
			{
				FUnrealEmbedBridge::FlushPendingHostMessages();
			});
		}
		return;
	}

	TArray<UnrealEmbedPrivate::FPendingHostMessage> PendingCopy;
	{
		FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
		PendingCopy = MoveTemp(UnrealEmbedPrivate::GPendingMessages);
		UnrealEmbedPrivate::GPendingMessages.Reset();
	}

	for (const UnrealEmbedPrivate::FPendingHostMessage& Msg : PendingCopy)
	{
		UnrealEmbedPrivate::DeliverMessageOnGameThread(Msg.Target, Msg.Method, Msg.Payload);
	}
}

void FUnrealEmbedBridge::RegisterSubsystem(UUnrealEmbedSubsystem* Subsystem)
{
	if (!Subsystem)
	{
		return;
	}
	FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
	UnrealEmbedPrivate::GSubsystems.AddUnique(Subsystem);
}

void FUnrealEmbedBridge::UnregisterSubsystem(UUnrealEmbedSubsystem* Subsystem)
{
	if (!Subsystem)
	{
		return;
	}
	FScopeLock Lock(&UnrealEmbedPrivate::GBridgeLock);
	UnrealEmbedPrivate::GSubsystems.RemoveAll([Subsystem](const TWeakObjectPtr<UUnrealEmbedSubsystem>& Ptr)
	{
		return !Ptr.IsValid() || Ptr.Get() == Subsystem;
	});
}
