// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#import <UIKit/UIKit.h>
#import "UnrealEngineHost.h"

NS_ASSUME_NONNULL_BEGIN

/**
 * Drop-in UIView hosting Unreal Engine's Metal CAMetalLayer viewport inside any
 * UIKit, SwiftUI (UIViewRepresentable), React Native / Expo (ExpoView), or Flutter view hierarchy.
 *
 * Host 2D UI views added as siblings above UnrealEmbedView composite natively via CoreAnimation
 * on top of the 3D Metal viewport with zero texture copy.
 */
__attribute__((visibility("default")))
@interface UnrealEmbedView : UIView

/** Optional extra Unreal command-line arguments appended on first engine startup. */
@property (nonatomic, copy) NSString *extraCommandLine;

/** Pause or resume Unreal rendering while this view is mounted. */
@property (nonatomic, assign, getter=isRenderingPaused) BOOL renderingPaused;

/** Automatically trim engine memory when this view detaches from a window (default: YES). */
@property (nonatomic, assign) BOOL autoTrimOnDetach;

/** Invoked on the main queue once Unreal Engine is initialized and ready. */
@property (nonatomic, copy, nullable) UnrealEmbedReadyCallback onReady;

/** Invoked on the main queue whenever Unreal sends a message to the host app. */
@property (nonatomic, copy, nullable) UnrealEmbedMessageCallback onMessage;

/** Convenience helper forwarding a message into Unreal Engine. */
- (void)postMessage:(NSString *)target method:(NSString *)method payload:(NSString *)payload;

@end

NS_ASSUME_NONNULL_END
