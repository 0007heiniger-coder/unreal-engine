// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

NS_ASSUME_NONNULL_BEGIN

typedef void (^UnrealEmbedMessageCallback)(NSString *target, NSString *method, NSString *payload);
typedef void (^UnrealEmbedReadyCallback)(void);

/**
 * Pure Objective-C / Swift-importable singleton runtime host for embedding Unreal Engine
 * as a dynamic iOS framework (UnrealEngine.xcframework) inside any UIKit, SwiftUI,
 * React Native, Expo, or Flutter host application.
 *
 * Host apps do NOT need to subclass IOSAppDelegate or modify AppDelegate.swift:
 * UnrealEngineHost automatically observes UIApplication lifecycle and memory-warning notifications.
 */
__attribute__((visibility("default")))
@interface UnrealEngineHost : NSObject

+ (instancetype)shared;
- (instancetype)init NS_UNAVAILABLE;
+ (instancetype)new NS_UNAVAILABLE;

/**
 * Lazily boots the Unreal Engine runtime once per process.
 * Safe to call repeatedly across view mounts/unmounts.
 */
- (void)startIfNeededWithCommandLine:(nullable NSString *)commandLine
                              bundle:(nullable NSBundle *)assetBundle;

/** Returns YES once the Unreal Engine runtime has been started. */
- (BOOL)isStarted;

/** Returns YES once GameInstance initialization has finished and messaging is ready. */
- (BOOL)isReady;

/** Send a message (typically JSON payload) from iOS/Swift/JS into Unreal's Game Thread. */
- (void)sendMessageToUnreal:(NSString *)target
                     method:(NSString *)method
                    payload:(NSString *)payload;

/** Pause or resume Unreal rendering and ticking without tearing down the engine or scene. */
- (void)setRenderingPaused:(BOOL)paused;

/** Trigger Unreal GC and allocator trim (recommended when unmounting or backgrounding). */
- (void)trimMemory;

/** Register/unregister listeners for Unreal -> Host messages and ready notifications. */
- (id)addMessageListener:(UnrealEmbedMessageCallback)callback;
- (void)removeMessageListener:(id)token;

- (id)addReadyListener:(UnrealEmbedReadyCallback)callback;
- (void)removeReadyListener:(id)token;

/** Optional idempotent lifecycle forwarding hooks (normally handled automatically via NSNotificationCenter). */
- (void)onWillResignActive;
- (void)onDidEnterBackground;
- (void)onWillEnterForeground;
- (void)onDidBecomeActive;
- (void)onDidReceiveMemoryWarning;

@end

NS_ASSUME_NONNULL_END
