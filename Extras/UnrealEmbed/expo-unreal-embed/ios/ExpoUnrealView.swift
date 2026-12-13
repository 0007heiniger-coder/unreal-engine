// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

import ExpoModulesCore
import UIKit

#if canImport(UnrealEngine)
import UnrealEngine
#endif

public class ExpoUnrealView: ExpoView {
  let onReady = EventDispatcher()
  let onMessage = EventDispatcher()

  #if canImport(UnrealEngine)
  private let embedView: UnrealEmbedView
  #endif

  public required init(appContext: AppContext? = nil) {
    #if canImport(UnrealEngine)
    self.embedView = UnrealEmbedView(frame: .zero)
    #endif
    super.init(appContext: appContext)

    #if canImport(UnrealEngine)
    embedView.autoresizingMask = [.flexibleWidth, .flexibleHeight]
    embedView.frame = bounds
    embedView.onReady = { [weak self] in
      self?.onReady([:])
    }
    embedView.onMessage = { [weak self] target, method, payload in
      self?.onMessage([
        "messageTarget": target,
        "target": target,
        "method": method,
        "payload": payload
      ])
    }
    addSubview(embedView)
    #else
    backgroundColor = UIColor(red: 0.08, green: 0.1, blue: 0.14, alpha: 1.0)
    let label = UILabel()
    label.text = "UnrealEngine.xcframework not linked"
    label.textColor = .white
    label.textAlignment = .center
    label.numberOfLines = 0
    label.autoresizingMask = [.flexibleWidth, .flexibleHeight]
    label.frame = bounds
    addSubview(label)
    #endif
  }

  public override func layoutSubviews() {
    super.layoutSubviews()
    #if canImport(UnrealEngine)
    embedView.frame = bounds
    #endif
  }

  func setExtraCommandLine(_ cmdLine: String?) {
    #if canImport(UnrealEngine)
    embedView.extraCommandLine = cmdLine ?? ""
    #endif
  }

  func setPaused(_ paused: Bool) {
    #if canImport(UnrealEngine)
    embedView.isRenderingPaused = paused
    #endif
  }

  func setAutoTrimOnDetach(_ enabled: Bool) {
    #if canImport(UnrealEngine)
    embedView.autoTrimOnDetach = enabled
    #endif
  }

  func setForwardTouchEvents(_ enabled: Bool) {
    #if canImport(UnrealEngine)
    embedView.isUserInteractionEnabled = enabled
    #endif
  }
}
