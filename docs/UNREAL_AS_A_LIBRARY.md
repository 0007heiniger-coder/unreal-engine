# Unreal-as-a-Library (UEAL) — Embed Unreal Engine 5.9 inside Android, iOS, & React Native / Expo Apps

> [!IMPORTANT]
> All Unreal Engine source code and modifications are governed by the **Unreal Engine End User License Agreement (EULA)** in [LICENSE.txt](../LICENSE.txt) (https://www.unrealengine.com/eula). This feature is part of the independently maintained fork `call-me-sensei-app/unreal-engine` and is not affiliated with or endorsed by Epic Games, Inc.

This fork adds a **100% generic, opt-in Unreal-as-a-Library (UEAL)** embedding layer to Unreal Engine 5.9 so any native Android (Kotlin/Java), native iOS (Swift/Objective-C), React Native, or Expo application can embed a live 3D Unreal Engine 5.9 viewport directly inside a normal 2D view hierarchy — with zero impact on standalone APK/IPA builds when `bBuildAsLibrary` is not enabled.

---

## Verified Real-Device Results (`Samples/UnrealEmbedExpo`)

Both Android and iOS were built from the exact same `LowSpecBench` UE 5.9 project and tested live on physical hardware on BrowserStack (full-bleed 3D UE 5.9 scene with 6 animated skeletal characters + real-time CSM shadows rendered natively behind a translucent 2D React Native HUD):

| Platform & Physical Device | GPU / RHI | Library Artifact Size | Full Expo App Size | Live FPS (Frame Time) | Process RAM | JS ↔ UE Ping RTT | Unmount / Remount |
|---|---|---|---|---|---|---|---|
| **Android** — Motorola Moto G71 5G (Android 11) | Adreno 619 / GLES 3.2 | **47 MB** `.aar` (`libUnreal.so` + `main.obb.png`) | **95.4 MiB** Release `.apk` | **59.4–60.7 FPS** (`16.5–16.8 ms`) | **346–367 MB** (auto-trimmed on unmount) | **15–50 ms** | 0% idle ticks, instant recovery, 0 crashes |
| **iOS** — iPhone 15 (iOS 17) | Apple A16 GPU / Metal ES3.1 | **122 MB** uncompressed `.xcframework` (`89 MB` dylib + `33 MB` IoStore) | **62 MB** Release `.ipa` | **29.9–30.2 FPS** (`33.4 ms`, default iOS 30 fps cap) | **176–195 MB** (auto-trimmed on unmount) | **1–5 ms** | 0% idle ticks, instant recovery, 0 crashes |

### Visual Proof on Physical Devices

| Android (Moto G71 5G — Boot, 60 FPS) | Android (Moto G71 5G — Controls: Jog + Cam Close) | Android (Moto G71 5G — Remounted + Trimmed RAM) |
|---|---|---|
| ![Moto G71 Boot](images/expo_ue59_motog71_boot.png) | ![Moto G71 Controls](images/expo_ue59_motog71_controls.png) | ![Moto G71 Remounted](images/expo_ue59_motog71_remounted.png) |

| iOS (iPhone 15 — Boot, 187 MB RAM, 5 ms RTT) | iOS (iPhone 15 — Controls: Jog + Cam Close) | iOS (iPhone 15 — Remounted, 182 MB RAM) |
|---|---|---|
| ![iPhone 15 Boot](images/expo_ue59_iphone15_boot.png) | ![iPhone 15 Controls](images/expo_ue59_iphone15_controls.png) | ![iPhone 15 Remounted](images/expo_ue59_iphone15_remounted.png) |

---

## Architecture Overview

1. **Cross-Platform C++ Bridge (`Engine/Source/Runtime/UnrealEmbed/`)**
   - `FUnrealEmbedBridge`: Lock-protected bidirectional message queue (`Target`, `Method`, `Payload`), startup message buffering (messages sent before `UGameInstance` init are flushed cleanly once ready), and built-in `__embed` system commands (`ping`, `getMetrics`, `trimMemory`, `setPause`).
   - `UUnrealEmbedSubsystem` (`UGameInstanceSubsystem`): Exposes `OnHostMessage` (BlueprintAssignable) and `SendMessageToHost(Target, Method, Payload)` (BlueprintCallable) to any Unreal Actor, GameInstance, or Blueprint.
2. **Android Library Packaging & Host (`bBuildAsLibrary` / `-BuildAsLibrary`)**
   - Emits a self-contained `<Project>-Android-<Config>-arm64.aar` + `.dependencies.gradle` sidecar bundling `libUnreal.so`, `assets/main.obb.png` (cooked assets), stripped library `AndroidManifest.xml`, `proguard.txt`, and `UnrealEmbedHost` / `UnrealEmbedView` Java classes.
   - `UnrealEmbedView` (`FrameLayout` wrapping a `SurfaceView`) feeds native surface, touch, lifecycle, pause, and trim events directly over a real Unix pipe into `AndroidEventThreadWorker`, so the host `Activity` does **not** need to subclass `GameActivity`.
   - Runtime-gated (`FAndroidMisc::IsEmbeddedMode()`): standalone APK builds are 100% unaffected.
3. **iOS Library Packaging & Host (`bBuildAsLibrary` / `-BuildAsLibrary`)**
   - Compiles Unreal Engine as a monolithic `@rpath/<FrameworkName>.framework/<FrameworkName>` Mach-O dynamic library (`UE_BUILD_IOS_LIBRARY=1`, `BUILD_EMBEDDED_APP=1`) and packages `UnrealEngine.xcframework` + `UnrealEngine.podspec` with bundled `cookeddata/`, `uecommandline.txt`, `mute.caf`, pure Objective-C/Swift headers (`UnrealEngineHost.h`, `UnrealEmbedView.h`), and `Modules/module.modulemap`.
   - `FIOSPlatformMisc::GetUnrealBundlePath()` resolves cooked assets from `[NSBundle bundleForClass:[FUECoreBundleAnchor class]]` inside the dynamic framework rather than `mainBundle`.
   - `UnrealEngineHost` observes `UIApplication` lifecycle & memory-warning notifications automatically and owns a persistent `FIOSView` that reparents cleanly across `UnrealEmbedView` mount/unmount cycles — host apps do **not** need to subclass `IOSAppDelegate` or touch `AppDelegate.swift`.
4. **Generic Expo / React Native Module (`Extras/UnrealEmbed/expo-unreal-embed/`)**
   - Cross-platform `<UnrealView />` + `UnrealEmbed` JS/TS API + `withUnrealEngine` Expo Config Plugin wiring both Android `.aar` and iOS `.xcframework` / `.podspec` automatically during `expo prebuild`.
5. **Runnable Sample App (`Samples/UnrealEmbedExpo/`)**
   - Complete Expo SDK 52 TypeScript demo showing translucent 2D React Native HUD controls composited natively above the 3D Unreal viewport, live telemetry, ping RTT, animation/camera switching, pause, memory trim, and mount/unmount stress testing.

---

## Building Library Artifacts from Your UE 5.9 Project

### 1. Android Self-Contained `.aar`

Enable via CLI `-BuildAsLibrary` (or set `bBuildAsLibrary=True` under `[/Script/AndroidRuntimeSettings.AndroidRuntimeSettings]` in `DefaultEngine.ini`):

```bash
./Engine/Build/BatchFiles/RunUAT.sh BuildCookRun \
  -project="$PWD/LowSpecBench/LowSpecBench.uproject" \
  -noP4 -platform=Android -cookflavor=ASTC -clientconfig=Shipping \
  -build -cook -stage -pak -package -archive \
  -archivedirectory="$PWD/LowSpecBench/Saved/LibraryAAR" \
  -BuildAsLibrary -ubtargs="-NoUBA -BuildAsLibrary" \
  -nocompileeditor -skipbuildeditor -utf8output
```

Output:
- `LowSpecBench/Saved/LibraryAAR/Android_ASTC/LowSpecBench-Android-Shipping-arm64.aar`
- `LowSpecBench/Saved/LibraryAAR/Android_ASTC/LowSpecBench-Android-Shipping-arm64.dependencies.gradle`

### 2. iOS Self-Contained `.xcframework` + `.podspec`

Enable via CLI `-BuildAsLibrary` (or set `bBuildAsLibrary=True` under `[/Script/IOSRuntimeSettings.IOSRuntimeSettings]` in `DefaultEngine.ini`; optional `-LibraryFrameworkName=UnrealEngine`):

```bash
./Engine/Build/BatchFiles/RunUAT.sh BuildCookRun \
  -project="$PWD/LowSpecBench/LowSpecBench.uproject" \
  -noP4 -platform=IOS -clientconfig=Shipping \
  -build -cook -stage -pak -package -archive \
  -archivedirectory="$PWD/LowSpecBench/Saved/LibraryXCFramework" \
  -BuildAsLibrary -ubtargs="-NoUBA -BuildAsLibrary" \
  -nocompileeditor -skipbuildeditor -utf8output
```

Output:
- `LowSpecBench/Saved/LibraryXCFramework/IOS/UnrealEngine.xcframework`
- `LowSpecBench/Saved/LibraryXCFramework/IOS/UnrealEngine.podspec`

---

## Using in React Native / Expo (`expo-unreal-embed`)

### 1. Configure `app.json`

```json
{
  "expo": {
    "plugins": [
      [
        "expo-unreal-embed",
        {
          "androidAarPath": "../../LowSpecBench/Saved/LibraryAAR/Android_ASTC/LowSpecBench-Android-Shipping-arm64.aar",
          "iosXcframeworkPath": "../../LowSpecBench/Saved/LibraryXCFramework/IOS/UnrealEngine.xcframework",
          "iosPodspecPath": "../../LowSpecBench/Saved/LibraryXCFramework/IOS/UnrealEngine.podspec",
          "iosFrameworkName": "UnrealEngine"
        }
      ]
    ]
  }
}
```

### 2. Render 3D Behind 2D React Native UI

```tsx
import { StyleSheet, View } from 'react-native';
import { UnrealEmbed, UnrealView } from 'expo-unreal-embed';

export function My3DScreen() {
  return (
    <View style={StyleSheet.absoluteFill}>
      <UnrealView
        style={StyleSheet.absoluteFill}
        autoTrimOnDetach
        onReady={() => UnrealEmbed.ping()}
        onMessage={({ nativeEvent: { target, method, payload } }) => {
          console.log('From UE:', target, method, payload);
        }}
      />
      {/* Standard React Native 2D UI composites directly on top */}
    </View>
  );
}
```

### 3. Prebuild & Build the Included Demo (`Samples/UnrealEmbedExpo`)

```bash
cd Samples/UnrealEmbedExpo
npm install

# Android Release APK
npx expo prebuild --platform android --clean
(cd android && ./gradlew assembleRelease)

# iOS Release (Xcode)
npx expo prebuild --platform ios --clean --no-install
(cd ios && pod install)
open ios/UnrealEmbedDemo.xcworkspace
```

---

## Using from Native Android / iOS / Unreal C++

### Unreal C++ / Blueprints

```cpp
if (UUnrealEmbedSubsystem* Embed = GetGameInstance()->GetSubsystem<UUnrealEmbedSubsystem>())
{
    Embed->OnHostMessage.AddDynamic(this, &AMyActor::HandleHostMessage);
    Embed->SendMessageToHost(TEXT("MyScene"), TEXT("stateChanged"), TEXT("{\"ready\":true}"));
}
```

### Native Android (Kotlin)

```kotlin
val view = com.epicgames.unreal.UnrealEmbedView(activity)
view.setHostActivity(activity)
view.setReadyListener { UnrealEmbedHost.sendMessageToUnreal("MyScene", "setPose", "wave") }
container.addView(view)
```

### Native iOS (Swift)

```swift
import UnrealEngine

let view = UnrealEmbedView(frame: container.bounds)
view.onReady = {
    UnrealEngineHost.shared().sendMessage(toUnreal: "MyScene", method: "setPose", payload: "wave")
}
container.addSubview(view)
```
