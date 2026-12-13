// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#if PLATFORM_IOS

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
@property (nonatomic, retain) NSMutableDictionary<NSUUID *, UnrealEmbedMessageCallback> *messageListeners;
@property (nonatomic, retain) NSMutableDictionary<NSUUID *, UnrealEmbedReadyCallback> *readyListeners;
@property (nonatomic, assign) BOOL startedFlag;
@property (nonatomic, assign) BOOL inisReadyFlag;
@property (nonatomic, assign) BOOL readyFlag;
@property (nonatomic, assign) BOOL explicitPaused;
@property (nonatomic, assign) BOOL observersRegistered;
@end

@implementation UnrealEngineHost

+ (instancetype)shared
{
	static UnrealEngineHost *SharedInstance = nil;
	static dispatch_once_t OnceToken;
	dispatch_once(&OnceToken, ^{
		SharedInstance = [[UnrealEngineHost alloc] init];
	});
	return SharedInstance;
}

- (instancetype)init
{
	self = [super init];
	if (self)
	{
		_messageListeners = [[NSMutableDictionary alloc] init];
		_readyListeners = [[NSMutableDictionary alloc] init];
		_startedFlag = NO;
		_inisReadyFlag = NO;
		_readyFlag = NO;
		_explicitPaused = NO;
		_observersRegistered = NO;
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
		AppDelegate.RootView = HostView;
	}
	else if (AppDelegate.RootView == nil)
	{
		AppDelegate.RootView = IOSView;
	}
	AppDelegate.IOSView = IOSView;
	[AppDelegate CacheScreenProperties];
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

	if (assetBundle != nil)
	{
		FIOSPlatformMisc::SetUnrealAssetBundlePath(FString([assetBundle bundlePath]));
	}

	if (self.startedFlag)
	{
		return;
	}
	self.startedFlag = YES;

	FUnrealEmbedBridge::SetEmbeddedMode(true);

	UnrealEngineHost *HostSingleton = self;
	FUnrealEmbedBridge::RegisterHostMessageSender([HostSingleton](const FString& Target, const FString& Method, const FString& Payload)
	{
		NSString *NSTarget = [Target.GetNSString() copy];
		NSString *NSMethod = [Method.GetNSString() copy];
		NSString *NSPayload = [Payload.GetNSString() copy];
		dispatch_async(dispatch_get_main_queue(), ^{
			NSArray<UnrealEmbedMessageCallback> *Snapshot = [[HostSingleton.messageListeners allValues] copy];
			for (UnrealEmbedMessageCallback Listener in Snapshot)
			{
				Listener(NSTarget, NSMethod, NSPayload);
			}
			[Snapshot release];
			[NSTarget release];
			[NSMethod release];
			[NSPayload release];
		});
	});

	FUnrealEmbedBridge::RegisterHostReadyCallback([HostSingleton]()
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			HostSingleton.readyFlag = YES;
			NSArray<UnrealEmbedReadyCallback> *Snapshot = [[HostSingleton.readyListeners allValues] copy];
			for (UnrealEmbedReadyCallback Listener in Snapshot)
			{
				Listener();
			}
			[Snapshot release];
		});
	});

	FUnrealEmbedBridge::RegisterPlatformPauseHandler([HostSingleton](bool bPaused)
	{
		dispatch_async(dispatch_get_main_queue(), ^{
			[HostSingleton applyPausedState:(bPaused ? YES : NO)];
		});
	});

	// Wait for GConfig to be initialized before instantiating FIOSView (FIOSView::initInternal reads GConfig).
	FEmbeddedDelegates::GetEmbeddedToNativeParamsDelegateForSubsystem(TEXT("native")).AddLambda(
		[HostSingleton](const FEmbeddedCallParamsHelper& Params)
		{
			if (Params.Command == TEXT("inisareready"))
			{
				dispatch_async(dispatch_get_main_queue(), ^{
					[HostSingleton createPersistentIOSViewAfterIniReady];
				});
			}
		});

	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = ([UIApplication sharedApplication].applicationState == UIApplicationStateActive);
	[AppDelegate CacheScreenProperties];

	FString ExtraArgs = commandLine != nil ? FString(commandLine) : FString();
	FIOSCommandLineHelper::InitCommandArgs(ExtraArgs);
	[AppDelegate NoUrlCommandLine];

	FEmbeddedCommunication::KeepAwake(TEXT("HostView"), true);
	[AppDelegate StartGameThread];
}

- (BOOL)isStarted
{
	return self.startedFlag;
}

- (BOOL)isReady
{
	return self.readyFlag;
}

- (void)sendMessageToUnreal:(NSString *)target method:(NSString *)method payload:(NSString *)payload
{
	FString TargetStr = target ? FString(target) : FString();
	FString MethodStr = method ? FString(method) : FString();
	FString PayloadStr = payload ? FString(payload) : FString();
	FUnrealEmbedBridge::DispatchHostMessage(TargetStr, MethodStr, PayloadStr);
}

- (void)applyPausedState:(BOOL)paused
{
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	if (!self.startedFlag)
	{
		return;
	}

	if (paused)
	{
		FViewport::SetGameRenderingEnabled(false);
		FEmbeddedCommunication::AllowSleep(TEXT("HostView"));
		[AppDelegate ToggleSuspend:true];
		if (FTaskGraphInterface::IsRunning() && GIsThreadedRendering)
		{
			FFunctionGraphTask::CreateAndDispatchWhenReady([]()
			{
				ENQUEUE_RENDER_COMMAND(UnrealEmbedIOSDrainGPU)([](FRHICommandListImmediate& RHICmdList)
				{
					RHICmdList.SubmitAndBlockUntilGPUIdle();
				});
				FlushRenderingCommands();
			}, TStatId(), nullptr, ENamedThreads::GameThread);
		}
	}
	else if (self.activeHostView != nil && self.activeHostView.window != nil && !self.explicitPaused)
	{
		FEmbeddedCommunication::KeepAwake(TEXT("HostView"), true);
		FViewport::SetGameRenderingEnabled(true);
		[AppDelegate ToggleSuspend:false];
		[AppDelegate SyncToSceneGeometry];
	}
}

- (void)setRenderingPaused:(BOOL)paused
{
	self.explicitPaused = paused;
	FUnrealEmbedBridge::SetRenderingPaused(paused ? true : false);
}

- (void)trimMemory
{
	if (self.startedFlag)
	{
		FUnrealEmbedBridge::TrimMemoryForBackground();
	}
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
	return Token;
}

- (void)removeReadyListener:(id)token
{
	if (![token isKindOfClass:[NSUUID class]])
	{
		return;
	}
	NSUUID *UUID = (NSUUID *)token;
	[UUID retain];
	dispatch_async(dispatch_get_main_queue(), ^{
		[self.readyListeners removeObjectForKey:UUID];
		[UUID release];
	});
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
	}
	[AppDelegate CacheScreenProperties];

	if (self.inisReadyFlag && !self.explicitPaused && !hostView.isRenderingPaused)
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
	if (autoTrim)
	{
		[self trimMemory];
	}
	// Pause rendering & drain GPU before detaching FIOSView so MetalViewport never spins on nil drawable.
	[self applyPausedState:YES];
	if (self.persistentIOSView.superview == hostView)
	{
		[self.persistentIOSView removeFromSuperview];
	}
	self.activeHostView = nil;
}

- (void)onWillResignActive
{
	if (!self.startedFlag) { return; }
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = false;
	[AppDelegate handleWillResignActive];
}

- (void)onDidEnterBackground
{
	if (!self.startedFlag) { return; }
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = false;
	[AppDelegate handleDidEnterBackground];
}

- (void)onWillEnterForeground
{
	if (!self.startedFlag) { return; }
	[[IOSAppDelegate GetDelegate] handleWillEnterForeground];
}

- (void)onDidBecomeActive
{
	if (!self.startedFlag) { return; }
	IOSAppDelegate *AppDelegate = [IOSAppDelegate GetDelegate];
	AppDelegate.bHostAppIsActive = true;
	if (self.activeHostView != nil && self.activeHostView.window != nil && !self.explicitPaused)
	{
		[AppDelegate handleDidBecomeActive];
	}
}

- (void)onDidReceiveMemoryWarning
{
	if (!self.startedFlag) { return; }
	[self trimMemory];
	[[IOSAppDelegate GetDelegate] applicationDidReceiveMemoryWarning:[UIApplication sharedApplication]];
}

@end

@interface UnrealEmbedView ()
@property (nonatomic, retain, nullable) id messageToken;
@property (nonatomic, retain, nullable) id readyToken;
@end

@implementation UnrealEmbedView

- (instancetype)initWithFrame:(CGRect)frame
{
	self = [super initWithFrame:frame];
	if (self)
	{
		_extraCommandLine = [@"" copy];
		_autoTrimOnDetach = YES;
		_renderingPaused = NO;
		self.backgroundColor = [UIColor blackColor];
		self.clipsToBounds = YES;
	}
	return self;
}

- (void)setOnMessage:(nullable UnrealEmbedMessageCallback)onMessage
{
	if (self.messageToken != nil)
	{
		[[UnrealEngineHost shared] removeMessageListener:self.messageToken];
		self.messageToken = nil;
	}
	[_onMessage release];
	_onMessage = [onMessage copy];
	if (_onMessage != nil)
	{
		self.messageToken = [[UnrealEngineHost shared] addMessageListener:_onMessage];
	}
}

- (void)setOnReady:(nullable UnrealEmbedReadyCallback)onReady
{
	if (self.readyToken != nil)
	{
		[[UnrealEngineHost shared] removeReadyListener:self.readyToken];
		self.readyToken = nil;
	}
	[_onReady release];
	_onReady = [onReady copy];
	if (_onReady != nil)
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
		[[UnrealEngineHost shared] attachHostView:self];
	}
	else
	{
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
	[[UnrealEngineHost shared] detachHostView:self autoTrim:self.autoTrimOnDetach];
	[_extraCommandLine release];
	[_onReady release];
	[_onMessage release];
	[_messageToken release];
	[_readyToken release];
	[super dealloc];
}

@end

#endif // PLATFORM_IOS
