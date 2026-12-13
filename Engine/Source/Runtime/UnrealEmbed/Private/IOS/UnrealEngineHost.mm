// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#if PLATFORM_IOS && (!defined(PLATFORM_TVOS) || !PLATFORM_TVOS) && (!defined(PLATFORM_VISIONOS) || !PLATFORM_VISIONOS)

#include "UnrealEmbedModule.h"
#import "IOS/UnrealEngineHost.h"
#import "IOS/UnrealEmbedView.h"

#include "IOS/IOSAppDelegate.h"
#include "IOS/IOSView.h"
#include "IOS/IOSCommandLineHelper.h"
#include "IOS/IOSPlatformMisc.h"
#include "Misc/EmbeddedCommunication.h"
#include "Async/TaskGraphInterfaces.h"
#include "RenderingThread.h"
#include "RHI.h"
#include "UnrealClient.h"

#include <atomic>

@interface UnrealEngineHost ()
@property (nonatomic, retain, nullable) FIOSView *persistentIOSView;
@property (nonatomic, assign, nullable) UnrealEmbedView *activeHostView;
@property (nonatomic, assign, nullable) UIWindow *attachedHostWindow;
@property (nonatomic, retain) NSMutableDictionary<NSUUID *, UnrealEmbedMessageCallback> *messageListeners;
@property (nonatomic, retain) NSMutableDictionary<NSUUID *, UnrealEmbedReadyCallback> *readyListeners;
@property (nonatomic, assign) BOOL startedFlag;
@property (nonatomic, assign) BOOL inisReadyFlag;
@property (nonatomic, assign) BOOL engineRunningFlag;
@property (nonatomic, assign) BOOL readyFlag;
@property (nonatomic, assign) BOOL explicitPaused;
@property (nonatomic, assign) BOOL observersRegistered;
@property (nonatomic, assign) BOOL hostViewAwakeHeld;
@property (nonatomic, assign) BOOL engineSuspendedByHost;
@property (nonatomic, assign) BOOL appResignedActive;
@property (nonatomic, assign) BOOL forwardedResignToDelegate;
@property (nonatomic, assign) BOOL pendingAudioReactivation;
@property (nonatomic, assign) BOOL appInBackground;
@end

@implementation UnrealEngineHost
{
	std::atomic<bool> _startedAtomic;
	std::atomic<bool> _readyAtomic;
	std::atomic<bool> _explicitPausedAtomic;
}

+ (instancetype)shared
{
	static UnrealEngineHost *SharedInstance = nil;
	static dispatch_once_t OnceToken;
	dispatch_once(&OnceToken, ^{
		SharedInstance = [[UnrealEngineHost alloc] initPrivate];
	});
	return SharedInstance;
}

- (instancetype)initPrivate
{
	self = [super init];
	if (self)
	{
		_messageListeners = [[NSMutableDictionary alloc] init];
		_readyListeners = [[NSMutableDictionary alloc] init];
		_startedFlag = NO;
		_inisReadyFlag = NO;
		_engineRunningFlag = NO;
		_readyFlag = NO;
		_explicitPaused = NO;
		_observersRegistered = NO;
		_hostViewAwakeHeld = NO;
		_engineSuspendedByHost = NO;
		_appResignedActive = NO;
		_forwardedResignToDelegate = NO;
		_pendingAudioReactivation = NO;
		_appInBackground = NO;
		_startedAtomic.store(false, std::memory_order_relaxed);
		_readyAtomic.store(false, std::memory_order_relaxed);
		_explicitPausedAtomic.store(false, std::memory_order_relaxed);
	}
	return self;
}

- (void)dealloc
{
	[[NSNotificationCenter defaultCenter] removeObserver:self];
	[_persistentIOSView release];
	[_messageListeners release];
	[_readyListeners release];
	[super dealloc];
}

- (void)setHostViewAwake:(BOOL)awake
{
	if (awake && !self.hostViewAwakeHeld)
	{
		self.hostViewAwakeHeld = YES;
		FEmbeddedCommunication::KeepAwake(TEXT("HostView"), true);
	}
	else if (!awake && self.hostViewAwakeHeld)
	{
		self.hostViewAwakeHeld = NO;
		FEmbeddedCommunication::AllowSleep(TEXT("HostView"));
	}
}

- (BOOL)isHostApplicationActive
{
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	return AppDelegate != nil
		&& AppDelegate.bHostAppIsActive
		&& ([UIApplication sharedApplication].applicationState == UIApplicationStateActive);
}

- (BOOL)shouldRenderNow
{
	return self.startedFlag
		&& self.inisReadyFlag
		&& self.activeHostView != nil
		&& self.activeHostView.window != nil
		&& !self.explicitPaused
		&& [self isHostApplicationActive];
}

- (void)enqueueGpuDrainAndOptionalTrim:(BOOL)bAutoTrim
{
	if (!self.startedFlag)
	{
		return;
	}
	bool bTrim = bAutoTrim ? true : false;
	FEmbeddedCommunication::RunOnGameThread(0, [bTrim]()
	{
		IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
		if (AppDelegate == nil || !AppDelegate.bEngineInit)
		{
			return;
		}
		if (FTaskGraphInterface::IsRunning() && GIsThreadedRendering)
		{
			ENQUEUE_RENDER_COMMAND(UnrealEmbedIOSDrainGPU)([](FRHICommandListImmediate& RHICmdList)
			{
				if (!RHICmdList.Bypass())
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				}
			});
			FlushRenderingCommands();
		}
		if (bTrim)
		{
			FUnrealEmbedBridge::TrimMemoryForBackground();
		}
	});
	FEmbeddedCommunication::WakeGameThread();
}

- (void)registerLifecycleObserversIfNeeded
{
	if (self.observersRegistered)
	{
		return;
	}
	self.observersRegistered = YES;

	NSNotificationCenter *Center = [NSNotificationCenter defaultCenter];
	[Center addObserver:self selector:@selector(onWillResignActive) name:UIApplicationWillResignActiveNotification object:nil];
	[Center addObserver:self selector:@selector(onDidEnterBackground) name:UIApplicationDidEnterBackgroundNotification object:nil];
	[Center addObserver:self selector:@selector(onWillEnterForeground) name:UIApplicationWillEnterForegroundNotification object:nil];
	[Center addObserver:self selector:@selector(onDidBecomeActive) name:UIApplicationDidBecomeActiveNotification object:nil];
	[Center addObserver:self selector:@selector(onDidReceiveMemoryWarning) name:UIApplicationDidReceiveMemoryWarningNotification object:nil];
}

- (FIOSView *)ensurePersistentIOSViewWithFrame:(CGRect)InitialFrame
{
	if (self.persistentIOSView == nil && self.inisReadyFlag)
	{
		CGRect SafeFrame = (InitialFrame.size.width >= 1.0 && InitialFrame.size.height >= 1.0)
			? InitialFrame
			: [[UIScreen mainScreen] bounds];
		SafeFrame.origin = CGPointZero;
		self.persistentIOSView = [[[FIOSView alloc] initWithFrame:SafeFrame] autorelease];
		self.persistentIOSView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
		self.persistentIOSView.multipleTouchEnabled = YES;
	}
	return self.persistentIOSView;
}

- (void)reconcileRenderState
{
	if (!self.startedFlag || !self.inisReadyFlag)
	{
		return;
	}
	if ([self shouldRenderNow])
	{
		[self applyPausedState:NO];
	}
	else
	{
		[self applyPausedState:YES];
	}
}

- (void)createPersistentIOSViewAfterIniReady
{
	self.inisReadyFlag = YES;
	UnrealEmbedView *HostView = self.activeHostView;
	CGRect TargetBounds = (HostView != nil && HostView.bounds.size.width >= 1.0 && HostView.bounds.size.height >= 1.0)
		? HostView.bounds
		: [[UIScreen mainScreen] bounds];

	FIOSView *IOSView = [self ensurePersistentIOSViewWithFrame:TargetBounds];
	if (IOSView == nil)
	{
		return;
	}

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	if (HostView != nil && HostView.window != nil)
	{
		if (IOSView.superview != HostView)
		{
			[IOSView removeFromSuperview];
			IOSView.frame = HostView.bounds;
			[HostView insertSubview:IOSView atIndex:0];
		}
		AppDelegate.Window = HostView.window;
		self.attachedHostWindow = HostView.window;
		AppDelegate.RootView = HostView;
		AppDelegate.bEmbedViewAttached = true;
	}
	else
	{
		AppDelegate.bEmbedViewAttached = false;
		if (AppDelegate.RootView == nil)
		{
			AppDelegate.RootView = IOSView;
		}
	}
	AppDelegate.IOSView = IOSView;
	[AppDelegate CacheScreenProperties];

	[self reconcileRenderState];
}

- (void)onEngineRunning
{
	self.engineRunningFlag = YES;
	[self reconcileRenderState];
}

- (void)startIfNeededWithCommandLine:(nullable NSString *)commandLine
                              bundle:(nullable NSBundle *)assetBundle
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self startIfNeededWithCommandLine:commandLine bundle:assetBundle];
		});
		return;
	}

	[self registerLifecycleObserversIfNeeded];

	if (self.startedFlag)
	{
		if (assetBundle != nil)
		{
			NSLog(@"[UnrealEngineHost] Ignoring assetBundle override '%@' after engine startup.", [assetBundle bundlePath]);
		}
		return;
	}

	if (assetBundle != nil)
	{
		FIOSPlatformMisc::SetUnrealAssetBundlePath(FString([assetBundle bundlePath]));
	}

	self.startedFlag = YES;
	_startedAtomic.store(true, std::memory_order_release);

	FUnrealEmbedBridge::SetEmbeddedMode(true);

	UnrealEngineHost *HostSingleton = self;
	FUnrealEmbedBridge::RegisterHostMessageSender([HostSingleton](const FString& Target, const FString& Method, const FString& Payload)
	{
		NSString *NSTarget = nil;
		NSString *NSMethod = nil;
		NSString *NSPayload = nil;
		@autoreleasepool
		{
			NSTarget = [Target.GetNSString() copy];
			NSMethod = [Method.GetNSString() copy];
			NSPayload = [Payload.GetNSString() copy];
		}
		dispatch_async(dispatch_get_main_queue(), ^{
			NSArray<NSUUID *> *Keys = [[HostSingleton.messageListeners allKeys] copy];
			for (NSUUID *Key in Keys)
			{
				UnrealEmbedMessageCallback Listener = HostSingleton.messageListeners[Key];
				if (Listener != nil)
				{
					Listener(NSTarget, NSMethod, NSPayload);
				}
			}
			[Keys release];
			[NSTarget release];
			[NSMethod release];
			[NSPayload release];
		});
	});

	FUnrealEmbedBridge::RegisterHostReadyCallback([HostSingleton]()
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			HostSingleton.readyFlag = YES;
			HostSingleton->_readyAtomic.store(true, std::memory_order_release);
			NSArray<NSUUID *> *Keys = [[HostSingleton.readyListeners allKeys] copy];
			for (NSUUID *Key in Keys)
			{
				UnrealEmbedReadyCallback Listener = HostSingleton.readyListeners[Key];
				if (Listener != nil)
				{
					Listener();
				}
			}
			[Keys release];
		});
	});

	FUnrealEmbedBridge::RegisterPlatformPauseHandler([HostSingleton](bool bPaused)
	{
		HostSingleton->_explicitPausedAtomic.store(bPaused, std::memory_order_release);
		dispatch_async(dispatch_get_main_queue(), ^{
			HostSingleton.explicitPaused = bPaused ? YES : NO;
			[HostSingleton reconcileRenderState];
		});
	});

	// Propagate any pre-boot explicit pause request into the bridge now that embedded mode is active.
	if (self.explicitPaused || _explicitPausedAtomic.load(std::memory_order_acquire))
	{
		self.explicitPaused = YES;
		_explicitPausedAtomic.store(true, std::memory_order_release);
		FUnrealEmbedBridge::SyncPlatformPauseState(true);
	}

	// Wait for GConfig to be initialized before instantiating FIOSView (FIOSView::initInternal reads GConfig),
	// and reconcile initial pause/detach state once the main engine loop starts ("engineisrunning").
	FEmbeddedDelegates::GetEmbeddedToNativeParamsDelegateForSubsystem(TEXT("native")).AddLambda(
		[HostSingleton](const FEmbeddedCallParamsHelper& Params)
		{
			if (Params.Command == TEXT("inisareready"))
			{
				dispatch_async(dispatch_get_main_queue(), ^{
					[HostSingleton createPersistentIOSViewAfterIniReady];
				});
			}
			else if (Params.Command == TEXT("engineisrunning"))
			{
				dispatch_async(dispatch_get_main_queue(), ^{
					[HostSingleton onEngineRunning];
				});
			}
		});

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	BOOL bAppActiveNow = ([UIApplication sharedApplication].applicationState == UIApplicationStateActive);
	AppDelegate.bHostAppIsActive = bAppActiveNow ? true : false;
	self.appResignedActive = !bAppActiveNow;
	[AppDelegate CacheScreenProperties];

	FString ExtraArgs = commandLine != nil ? FString(commandLine) : FString();
	FIOSCommandLineHelper::InitCommandArgs(ExtraArgs);
	[AppDelegate NoUrlCommandLine];

	[self setHostViewAwake:YES];
	[AppDelegate StartGameThread];
}

- (BOOL)isStarted
{
	return _startedAtomic.load(std::memory_order_acquire) ? YES : NO;
}

- (BOOL)isReady
{
	return _readyAtomic.load(std::memory_order_acquire) ? YES : NO;
}

- (void)sendMessageToUnreal:(NSString *)target method:(NSString *)method payload:(NSString *)payload
{
	FString TargetStr = target ? FString(target) : FString();
	FString MethodStr = method ? FString(method) : FString();
	FString PayloadStr = payload ? FString(payload) : FString();
	FUnrealEmbedBridge::DispatchHostMessage(TargetStr, MethodStr, PayloadStr);
}

- (void)pauseEngineWithAutoTrim:(BOOL)bAutoTrim
{
	if (!self.startedFlag)
	{
		return;
	}

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];

	// Never call ToggleSuspend:true before inisareready + engineisrunning (avoids cold-boot deadlock).
	if (self.inisReadyFlag)
	{
		FViewport::SetGameRenderingEnabled(false);
	}
	if (!self.inisReadyFlag || !self.engineRunningFlag)
	{
		return;
	}

	if (self.engineSuspendedByHost)
	{
		if (bAutoTrim)
		{
			[self trimMemory];
		}
		return;
	}

	self.engineSuspendedByHost = YES;
	FUnrealEmbedBridge::SyncPlatformPauseState(true);
	// Queue GPU drain (and optional trim) on the embedded GT queue BEFORE suspending so it runs
	// immediately instead of stalling until the next resume.
	[self enqueueGpuDrainAndOptionalTrim:bAutoTrim];
	[self setHostViewAwake:NO];
	[AppDelegate ToggleSuspend:true];
}

- (void)applyPausedState:(BOOL)paused
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self applyPausedState:paused];
		});
		return;
	}

	if (!self.startedFlag)
	{
		return;
	}

	if (paused)
	{
		[self pauseEngineWithAutoTrim:NO];
		return;
	}

	if (![self shouldRenderNow])
	{
		return;
	}

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	[self setHostViewAwake:YES];
	FViewport::SetGameRenderingEnabled(true);

	if (self.engineSuspendedByHost || AppDelegate.bIsSuspended)
	{
		self.engineSuspendedByHost = NO;
		FUnrealEmbedBridge::SyncPlatformPauseState(false);
		[AppDelegate ToggleSuspend:false];
		if (self.pendingAudioReactivation)
		{
			self.pendingAudioReactivation = NO;
			[AppDelegate reactivateAudioAfterDeferredBecomeActive];
		}
	}
	[AppDelegate SyncToSceneGeometry];
}

- (void)setRenderingPaused:(BOOL)paused
{
	_explicitPausedAtomic.store(paused ? true : false, std::memory_order_release);
	dispatch_block_t ApplyBlock = ^{
		self.explicitPaused = paused;
		FUnrealEmbedBridge::SyncPlatformPauseState(paused ? true : false);
		if (self.startedFlag)
		{
			[self reconcileRenderState];
		}
	};
	if ([NSThread isMainThread])
	{
		ApplyBlock();
	}
	else
	{
		dispatch_async(dispatch_get_main_queue(), ApplyBlock);
	}
}

- (void)trimMemory
{
	if (!_startedAtomic.load(std::memory_order_acquire))
	{
		return;
	}
	FEmbeddedCommunication::RunOnGameThread(0, []()
	{
		IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
		if (AppDelegate != nil && AppDelegate.bEngineInit)
		{
			FUnrealEmbedBridge::TrimMemoryForBackground();
		}
	});
	FEmbeddedCommunication::WakeGameThread();
}

- (id)addMessageListener:(UnrealEmbedMessageCallback)callback
{
	NSUUID *Token = [NSUUID UUID];
	UnrealEmbedMessageCallback CopyBlock = [callback copy];
	if ([NSThread isMainThread])
	{
		self.messageListeners[Token] = CopyBlock;
		[CopyBlock release];
	}
	else
	{
		[Token retain];
		dispatch_async(dispatch_get_main_queue(), ^{
			self.messageListeners[Token] = CopyBlock;
			[CopyBlock release];
			[Token release];
		});
	}
	return Token;
}

- (void)removeMessageListener:(id)token
{
	if (![token isKindOfClass:[NSUUID class]])
	{
		return;
	}
	NSUUID *UUID = (NSUUID *)token;
	if ([NSThread isMainThread])
	{
		[self.messageListeners removeObjectForKey:UUID];
	}
	else
	{
		[UUID retain];
		dispatch_async(dispatch_get_main_queue(), ^{
			[self.messageListeners removeObjectForKey:UUID];
			[UUID release];
		});
	}
}

- (id)addReadyListener:(UnrealEmbedReadyCallback)callback
{
	NSUUID *Token = [NSUUID UUID];
	UnrealEmbedReadyCallback CopyBlock = [callback copy];
	if ([NSThread isMainThread])
	{
		self.readyListeners[Token] = CopyBlock;
		[CopyBlock release];
		if (self.readyFlag)
		{
			[Token retain];
			dispatch_async(dispatch_get_main_queue(), ^{
				UnrealEmbedReadyCallback ActiveListener = self.readyListeners[Token];
				if (ActiveListener != nil)
				{
					ActiveListener();
				}
				[Token release];
			});
		}
	}
	else
	{
		[Token retain];
		dispatch_async(dispatch_get_main_queue(), ^{
			self.readyListeners[Token] = CopyBlock;
			if (self.readyFlag)
			{
				CopyBlock();
			}
			[CopyBlock release];
			[Token release];
		});
	}
	return Token;
}

- (void)removeReadyListener:(id)token
{
	if (![token isKindOfClass:[NSUUID class]])
	{
		return;
	}
	NSUUID *UUID = (NSUUID *)token;
	if ([NSThread isMainThread])
	{
		[self.readyListeners removeObjectForKey:UUID];
	}
	else
	{
		[UUID retain];
		dispatch_async(dispatch_get_main_queue(), ^{
			[self.readyListeners removeObjectForKey:UUID];
			[UUID release];
		});
	}
}

- (void)attachHostView:(UnrealEmbedView *)hostView
{
	if (hostView == nil || hostView.window == nil)
	{
		return;
	}

	[self startIfNeededWithCommandLine:hostView.extraCommandLine bundle:nil];

	self.activeHostView = hostView;
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.Window = hostView.window;
	self.attachedHostWindow = hostView.window;
	AppDelegate.RootView = hostView;

	FIOSView *IOSView = [self ensurePersistentIOSViewWithFrame:hostView.bounds];
	if (IOSView != nil)
	{
		if (IOSView.superview != hostView)
		{
			[IOSView removeFromSuperview];
			IOSView.frame = hostView.bounds;
			[hostView insertSubview:IOSView atIndex:0];
		}
		AppDelegate.IOSView = IOSView;
		AppDelegate.bEmbedViewAttached = true;
	}
	[AppDelegate CacheScreenProperties];

	if (self.inisReadyFlag && [self shouldRenderNow])
	{
		[self applyPausedState:NO];
	}
}

- (void)resizeHostView:(UnrealEmbedView *)hostView
{
	if (self.activeHostView != hostView || self.persistentIOSView == nil)
	{
		return;
	}
	if (hostView.bounds.size.width < 1.0 || hostView.bounds.size.height < 1.0)
	{
		return;
	}
	self.persistentIOSView.frame = hostView.bounds;
	[[IOSAppDelegate GetDelegate] SyncToSceneGeometry];
}

- (void)detachHostView:(UnrealEmbedView *)hostView autoTrim:(BOOL)autoTrim
{
	if (self.activeHostView != hostView)
	{
		return;
	}

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	// Publish detached state atomically on the main thread before removing the subview so
	// MetalViewport never acquires new drawables or reads UIKit state from the RenderThread.
	AppDelegate.bEmbedViewAttached = false;

	// Drain GPU + trim memory before suspending so autoTrim frees memory on unmount.
	[self pauseEngineWithAutoTrim:autoTrim];

	if (self.persistentIOSView.superview == hostView)
	{
		[self.persistentIOSView removeFromSuperview];
	}

	// Drop retained host view & window references on IOSAppDelegate so detached RN/UIKit subtrees dealloc cleanly.
	if (AppDelegate.RootView == hostView)
	{
		AppDelegate.RootView = self.persistentIOSView;
	}
	if ((self.attachedHostWindow != nil && AppDelegate.Window == self.attachedHostWindow) ||
		(hostView.window != nil && AppDelegate.Window == hostView.window))
	{
		AppDelegate.Window = nil;
	}
	self.attachedHostWindow = nil;
	self.activeHostView = nil;
}

- (void)onWillResignActive
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self onWillResignActive];
		});
		return;
	}
	if (!self.startedFlag || self.appResignedActive)
	{
		return;
	}
	self.appResignedActive = YES;

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = false;

	if (self.inisReadyFlag)
	{
		FViewport::SetGameRenderingEnabled(false);
	}

	// Skip handleWillResignActive when the engine is already suspended or still booting so we avoid
	// 4s main-thread waits on a suspended game thread and avoid sticking GC SetSkipDestroy(true).
	if (!self.engineRunningFlag || !AppDelegate.bEngineInit || self.engineSuspendedByHost)
	{
		self.forwardedResignToDelegate = NO;
		return;
	}

	self.forwardedResignToDelegate = YES;
	[self setHostViewAwake:NO];
	[AppDelegate handleWillResignActive];
	self.engineSuspendedByHost = YES;
	FUnrealEmbedBridge::SyncPlatformPauseState(true);
}

- (void)onDidEnterBackground
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self onDidEnterBackground];
		});
		return;
	}
	if (!self.startedFlag || self.appInBackground)
	{
		return;
	}
	if (!self.appResignedActive)
	{
		[self onWillResignActive];
	}
	self.appInBackground = YES;

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = false;
	if (AppDelegate.bEngineInit)
	{
		[AppDelegate handleDidEnterBackground];
	}
}

- (void)onWillEnterForeground
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self onWillEnterForeground];
		});
		return;
	}
	if (!self.startedFlag || !self.appInBackground)
	{
		return;
	}
	self.appInBackground = NO;

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	if (AppDelegate.bEngineInit)
	{
		[AppDelegate handleWillEnterForeground];
	}
}

- (void)onDidBecomeActive
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self onDidBecomeActive];
		});
		return;
	}
	if (!self.startedFlag)
	{
		return;
	}

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	BOOL bWasResigned = self.appResignedActive;
	self.appResignedActive = NO;
	self.appInBackground = NO;
	AppDelegate.bHostAppIsActive = true;

	if (!bWasResigned && !self.forwardedResignToDelegate)
	{
		[self reconcileRenderState];
		return;
	}

	BOOL bShouldRender = [self shouldRenderNow];
	if (self.forwardedResignToDelegate)
	{
		self.forwardedResignToDelegate = NO;
		if (bShouldRender)
		{
			[self setHostViewAwake:YES];
			self.engineSuspendedByHost = NO;
			self.pendingAudioReactivation = NO;
			FUnrealEmbedBridge::SyncPlatformPauseState(false);
			[AppDelegate handleDidBecomeActiveKeepSuspended:false];
			[AppDelegate SyncToSceneGeometry];
		}
		else
		{
			// Always balance GC SetSkipDestroy(false) and reactivation delegate even when detached/paused,
			// while keeping Metal rendering suspended and deferring audio restart until resume.
			self.pendingAudioReactivation = YES;
			[AppDelegate handleDidBecomeActiveKeepSuspended:true];
		}
	}
	else if (bShouldRender)
	{
		[self applyPausedState:NO];
	}
}

- (void)onDidReceiveMemoryWarning
{
	if (![NSThread isMainThread])
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[self onDidReceiveMemoryWarning];
		});
		return;
	}
	if (!self.startedFlag)
	{
		return;
	}
	[self trimMemory];
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	if (AppDelegate.bEngineInit)
	{
		[AppDelegate applicationDidReceiveMemoryWarning:[UIApplication sharedApplication]];
	}
}

@end

@interface UnrealEmbedView ()
@property (nonatomic, retain, nullable) id messageToken;
@property (nonatomic, retain, nullable) id readyToken;
@end

@implementation UnrealEmbedView

- (void)commonInit
{
	_extraCommandLine = [@"" copy];
	_autoTrimOnDetach = YES;
	_renderingPaused = NO;
	self.backgroundColor = [UIColor blackColor];
	self.clipsToBounds = YES;
}

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (self)
	{
		[self commonInit];
	}
	return self;
}

- (nullable instancetype)initWithCoder:(NSCoder *)coder
{
	self = [super initWithCoder:coder];
	if (self)
	{
		[self commonInit];
	}
	return self;
}

- (void)registerListenersIfAttached
{
	if (self.window == nil)
	{
		return;
	}
	if (_onMessage != nil && self.messageToken == nil)
	{
		self.messageToken = [[UnrealEngineHost shared] addMessageListener:_onMessage];
	}
	if (_onReady != nil && self.readyToken == nil)
	{
		self.readyToken = [[UnrealEngineHost shared] addReadyListener:_onReady];
	}
}

- (void)unregisterListeners
{
	if (self.messageToken != nil)
	{
		[[UnrealEngineHost shared] removeMessageListener:self.messageToken];
		self.messageToken = nil;
	}
	if (self.readyToken != nil)
	{
		[[UnrealEngineHost shared] removeReadyListener:self.readyToken];
		self.readyToken = nil;
	}
}

- (void)setOnMessage:(nullable UnrealEmbedMessageCallback)onMessage
{
	UnrealEmbedMessageCallback NewBlock = [onMessage copy];
	if (self.messageToken != nil)
	{
		[[UnrealEngineHost shared] removeMessageListener:self.messageToken];
		self.messageToken = nil;
	}
	[_onMessage release];
	_onMessage = NewBlock;
	if (_onMessage != nil && self.window != nil)
	{
		self.messageToken = [[UnrealEngineHost shared] addMessageListener:_onMessage];
	}
}

- (void)setOnReady:(nullable UnrealEmbedReadyCallback)onReady
{
	UnrealEmbedReadyCallback NewBlock = [onReady copy];
	if (self.readyToken != nil)
	{
		[[UnrealEngineHost shared] removeReadyListener:self.readyToken];
		self.readyToken = nil;
	}
	[_onReady release];
	_onReady = NewBlock;
	if (_onReady != nil && self.window != nil)
	{
		self.readyToken = [[UnrealEngineHost shared] addReadyListener:_onReady];
	}
}

- (void)setRenderingPaused:(BOOL)renderingPaused
{
	_renderingPaused = renderingPaused;
	[[UnrealEngineHost shared] setRenderingPaused:renderingPaused];
}

- (void)postMessage:(NSString *)target method:(NSString *)method payload:(NSString *)payload
{
	[[UnrealEngineHost shared] sendMessageToUnreal:target method:method payload:payload];
}

- (void)didMoveToWindow
{
	[super didMoveToWindow];
	if (self.window != nil)
	{
		[self registerListenersIfAttached];
		[[UnrealEngineHost shared] attachHostView:self];
	}
	else
	{
		[self unregisterListeners];
		[[UnrealEngineHost shared] detachHostView:self autoTrim:self.autoTrimOnDetach];
	}
}

- (void)layoutSubviews
{
	[super layoutSubviews];
	if (self.window != nil)
	{
		[[UnrealEngineHost shared] resizeHostView:self];
	}
}

- (void)dealloc
{
	[self unregisterListeners];
	[[UnrealEngineHost shared] detachHostView:self autoTrim:self.autoTrimOnDetach];
	[_extraCommandLine release];
	[_onReady release];
	[_onMessage release];
	[_messageToken release];
	[_readyToken release];
	[super dealloc];
}

@end

#endif // PLATFORM_IOS && !PLATFORM_TVOS && !PLATFORM_VISIONOS
