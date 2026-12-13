// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

import React from 'react';
import { View, ViewProps } from 'react-native';
import { requireNativeModule, requireNativeViewManager } from 'expo-modules-core';

export interface UnrealMessageEvent {
  target: string;
  method: string;
  payload: string;
}

export interface UnrealViewProps extends ViewProps {
  /** Optional command-line flags appended on first Unreal Engine boot. */
  extraCommandLine?: string;
  /** Pause or resume Unreal rendering/ticking without tearing down the engine or scene. */
  paused?: boolean;
  /** Run Unreal GC + memory trim automatically when this view unmounts/detaches (default: true). */
  autoTrimOnDetach?: boolean;
  /** Forward touch events from this view into Unreal's touch input queue (default: true). */
  forwardTouchEvents?: boolean;
  /** Fired once the embedded Unreal Engine runtime and GameInstance are ready. */
  onReady?: () => void;
  /** Fired whenever Unreal calls UUnrealEmbedSubsystem::SendMessageToHost / FUnrealEmbedBridge::SendMessageToHost. */
  onMessage?: (event: { nativeEvent: UnrealMessageEvent }) => void;
}

interface NativeUnrealMessageEvent {
  target?: string | number;
  messageTarget?: string;
  method: string;
  payload: string;
}

interface NativeUnrealViewProps extends Omit<UnrealViewProps, 'onMessage'> {
  onMessage?: (event: { nativeEvent: NativeUnrealMessageEvent }) => void;
}

interface ExpoUnrealEmbedNativeModule {
  postMessage(target: string, method: string, payload: string): void;
  setPaused(paused: boolean): void;
  trimMemory(): void;
  isReady(): boolean;
}

let cachedNativeModule: ExpoUnrealEmbedNativeModule | null | undefined;
let cachedNativeView:
  | React.ComponentType<NativeUnrealViewProps & React.RefAttributes<unknown>>
  | null
  | undefined;

function getNativeModule(): ExpoUnrealEmbedNativeModule | null {
  if (cachedNativeModule !== undefined) {
    return cachedNativeModule;
  }
  try {
    cachedNativeModule = requireNativeModule<ExpoUnrealEmbedNativeModule>('ExpoUnrealEmbed');
  } catch {
    cachedNativeModule = null;
  }
  return cachedNativeModule;
}

function getNativeUnrealView(): React.ComponentType<
  NativeUnrealViewProps & React.RefAttributes<unknown>
> | null {
  if (cachedNativeView !== undefined) {
    return cachedNativeView;
  }
  try {
    cachedNativeView = requireNativeViewManager<NativeUnrealViewProps>(
      'ExpoUnrealEmbed'
    ) as React.ComponentType<NativeUnrealViewProps & React.RefAttributes<unknown>>;
  } catch {
    cachedNativeView = null;
  }
  return cachedNativeView;
}

export const UnrealView = React.forwardRef<View, UnrealViewProps>(function UnrealView(props, ref) {
  const {
    onMessage,
    extraCommandLine,
    paused,
    autoTrimOnDetach,
    forwardTouchEvents,
    onReady,
    ...viewProps
  } = props;

  const handleNativeMessage = React.useCallback(
    (event: { nativeEvent: NativeUnrealMessageEvent }) => {
      if (!onMessage) {
        return;
      }
      const ne = event.nativeEvent;
      // On React Native iOS, EventDispatcher reserves `nativeEvent.target` for the numeric reactTag.
      const resolvedTarget =
        typeof ne.messageTarget === 'string' ? ne.messageTarget : String(ne.target ?? '');
      onMessage({
        nativeEvent: {
          target: resolvedTarget,
          method: ne.method,
          payload: ne.payload,
        },
      });
    },
    [onMessage]
  );

  const NativeView = getNativeUnrealView();
  if (!NativeView) {
    return React.createElement(View, { ...viewProps, ref });
  }

  return React.createElement(NativeView, {
    ...viewProps,
    ref,
    extraCommandLine,
    paused,
    autoTrimOnDetach,
    forwardTouchEvents,
    onReady,
    onMessage: onMessage ? handleNativeMessage : undefined,
  });
});

export const UnrealEmbed = {
  /**
   * Send a message from JavaScript/TypeScript into Unreal Engine (delivered on Game Thread
   * to UUnrealEmbedSubsystem::OnHostMessage and FUnrealEmbedBridge::OnHostMessage()).
   */
  postMessage(target: string, method: string, payload: string | Record<string, unknown> = ''): void {
    const serialized = typeof payload === 'string' ? payload : JSON.stringify(payload);
    getNativeModule()?.postMessage(target, method, serialized);
  },

  /** Request a built-in health & telemetry roundtrip from Unreal's "__embed" target. */
  ping(): void {
    getNativeModule()?.postMessage('__embed', 'ping', '');
  },

  /** Request live FPS / RAM / RHI telemetry JSON from Unreal's "__embed" target. */
  requestMetrics(): void {
    getNativeModule()?.postMessage('__embed', 'getMetrics', '');
  },

  /** Pause or resume Unreal rendering/ticking globally. */
  setPaused(paused: boolean): void {
    getNativeModule()?.setPaused(paused);
  },

  /** Trim Unreal memory (GC + pool trim) e.g. when navigating away from the 3D screen. */
  trimMemory(): void {
    getNativeModule()?.trimMemory();
  },

  /** Returns true once Unreal Engine has finished booting and GameInstance is ready. */
  isReady(): boolean {
    return getNativeModule()?.isReady() ?? false;
  },
};

export default UnrealView;
