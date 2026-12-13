// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

import ExpoModulesCore
import Foundation

#if canImport(UnrealEngine)
import UnrealEngine
#endif

public class ExpoUnrealEmbedModule: Module {
  public func definition() -> ModuleDefinition {
    Name("ExpoUnrealEmbed")

    Function("postMessage") { (target: String, method: String, payload: String) in
      #if canImport(UnrealEngine)
      UnrealEngineHost.shared().sendMessage(toUnreal: target, method: method, payload: payload)
      #endif
    }

    Function("setPaused") { (paused: Bool) in
      #if canImport(UnrealEngine)
      DispatchQueue.main.async {
        UnrealEngineHost.shared().setRenderingPaused(paused)
      }
      #endif
    }

    Function("trimMemory") {
      #if canImport(UnrealEngine)
      DispatchQueue.main.async {
        UnrealEngineHost.shared().trimMemory()
      }
      #endif
    }

    Function("isReady") { () -> Bool in
      #if canImport(UnrealEngine)
      return UnrealEngineHost.shared().isReady()
      #else
      return false
      #endif
    }

    View(ExpoUnrealView.self) {
      Events("onReady", "onMessage")

      Prop("extraCommandLine") { (view: ExpoUnrealView, cmdLine: String?) in
        view.setExtraCommandLine(cmdLine)
      }

      Prop("paused") { (view: ExpoUnrealView, paused: Bool?) in
        view.setPaused(paused ?? false)
      }

      Prop("autoTrimOnDetach") { (view: ExpoUnrealView, enabled: Bool?) in
        view.setAutoTrimOnDetach(enabled ?? true)
      }

      Prop("forwardTouchEvents") { (view: ExpoUnrealView, enabled: Bool?) in
        view.setForwardTouchEvents(enabled ?? true)
      }
    }
  }
}
