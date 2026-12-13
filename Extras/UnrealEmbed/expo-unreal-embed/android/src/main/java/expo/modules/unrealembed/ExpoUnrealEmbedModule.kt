// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package expo.modules.unrealembed

import com.epicgames.unreal.UnrealEmbedHost
import expo.modules.kotlin.modules.Module
import expo.modules.kotlin.modules.ModuleDefinition

class ExpoUnrealEmbedModule : Module() {
  override fun definition() = ModuleDefinition {
    Name("ExpoUnrealEmbed")

    Function("postMessage") { target: String, method: String, payload: String ->
      UnrealEmbedHost.sendMessage(target, method, payload)
    }

    Function("setPaused") { paused: Boolean ->
      UnrealEmbedHost.setRenderingPaused(paused)
    }

    Function("trimMemory") {
      UnrealEmbedHost.trimMemory()
    }

    Function("isReady") {
      UnrealEmbedHost.isReady()
    }

    View(ExpoUnrealView::class) {
      Events("onReady", "onMessage")

      Prop("extraCommandLine") { view: ExpoUnrealView, cmdLine: String? ->
        view.setExtraCommandLine(cmdLine)
      }

      Prop("paused") { view: ExpoUnrealView, paused: Boolean? ->
        view.setPaused(paused ?: false)
      }

      Prop("autoTrimOnDetach") { view: ExpoUnrealView, enabled: Boolean? ->
        view.setAutoTrimOnDetach(enabled ?: true)
      }

      Prop("forwardTouchEvents") { view: ExpoUnrealView, enabled: Boolean? ->
        view.setForwardTouchEvents(enabled ?: true)
      }
    }
  }
}
