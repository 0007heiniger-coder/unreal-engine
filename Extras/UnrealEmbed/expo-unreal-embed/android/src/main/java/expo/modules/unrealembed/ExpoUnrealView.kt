// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

package expo.modules.unrealembed

import android.content.Context
import android.view.ViewGroup
import com.epicgames.unreal.UnrealEmbedView
import expo.modules.kotlin.AppContext
import expo.modules.kotlin.viewevent.EventDispatcher
import expo.modules.kotlin.views.ExpoView

class ExpoUnrealView(context: Context, appContext: AppContext) : ExpoView(context, appContext) {
  override val shouldUseAndroidLayout: Boolean = true

  val onReady by EventDispatcher()
  val onMessage by EventDispatcher()

  internal val embedView: UnrealEmbedView = UnrealEmbedView(context)

  init {
    appContext.currentActivity?.let { embedView.setHostActivity(it) }

    addView(
      embedView,
      LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
    )
  }

  override fun onAttachedToWindow() {
    appContext.currentActivity?.let { embedView.setHostActivity(it) }
    embedView.setReadyListener {
      if (isAttachedToWindow) {
        onReady(mapOf<String, Any>())
      }
    }
    embedView.setMessageListener { target, method, payload ->
      if (isAttachedToWindow) {
        onMessage(
          mapOf(
            "messageTarget" to target,
            "target" to target,
            "method" to method,
            "payload" to payload
          )
        )
      }
    }
    super.onAttachedToWindow()
  }

  override fun onDetachedFromWindow() {
    embedView.setReadyListener(null)
    embedView.setMessageListener(null)
    super.onDetachedFromWindow()
  }

  fun setExtraCommandLine(cmdLine: String?) {
    embedView.setExtraCommandLine(cmdLine ?: "")
  }

  fun setPaused(paused: Boolean) {
    embedView.setPaused(paused)
  }

  fun setAutoTrimOnDetach(enabled: Boolean) {
    embedView.setAutoTrimOnDetach(enabled)
  }

  fun setForwardTouchEvents(enabled: Boolean) {
    embedView.setForwardTouchEvents(enabled)
  }
}
