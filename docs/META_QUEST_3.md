# Meta Quest 3 / Quest 3S Support & Optimization Guide (UE 5.9)

> [!IMPORTANT]
> **UE EULA Notice:** All Unreal Engine source code and modifications in this repository are governed by the Unreal Engine End User License Agreement in [LICENSE.txt](../LICENSE.txt).

This fork (`call-me-sensei-app/unreal-engine`) adds native **Meta Quest 3 / Quest 3S (Horizon OS)** packaging, a first-party **`OpenXRMetaQuest`** runtime OpenXR plugin, an opt-in **`MetaQuest3`** TrimProfile, and **Snapdragon XR2 Gen 2 / Adreno 740** VR fixes & optimizations — while isolating Quest settings from **PC (Windows/macOS/Linux), Consoles, iOS, non-Quest Android OpenXR headsets (such as `Valve_Frame_Lepton`), and standard Android phone targets**.

---

## 1. Platform Isolation Guarantee

| Mechanism | Scope |
| --- | --- |
| `[Meta_Quest_Base DeviceProfile]`, `[Meta_Quest_3 DeviceProfile]`, `[Meta_Quest_3S DeviceProfile]` in `Engine/Config/BaseDeviceProfiles.ini` | Matched only on Quest headsets (`DeviceMake == "Oculus"` + exact `HMDSystemName`); `[Android_OpenXR DeviceProfile]` stays stock so `Valve_Frame_Lepton` and original `Oculus_Quest` are unaffected |
| `OpenXR_APL.xml`, `OpenXRMetaQuest_APL.xml`, & `UEDeployAndroid.cs` Horizon OS rules | Active only on `arm64-v8a` when `bPackageForMetaQuest=True` or cooking `-cookflavor=OpenXR` (`_OpenXR` / `_OpenXRClient`) |
| `OpenXRMetaQuest` plugin (`EnabledByDefault: false`) | Opt-in per project; runtime hooks also verify an active Quest/Oculus/Meta OpenXR system before applying Quest CVar/perf/refresh requests |
| `Engine/Config/TrimProfiles/MetaQuest3.json` | Opt-in per dedicated Quest `.Target.cs` via `ApplyTrimProfile("MetaQuest3")` |
| `r.Vulkan.Android.AllowNullPixelShaderOnES31` | Default `0`; enabled only on `Meta_Quest_3` / `Meta_Quest_3S` (Adreno 740) |

> [!TIP]
> **Multi-platform projects (phones + Quest in the same repo):** Use a dedicated Quest target (e.g., `Source/MyGameQuest.Target.cs`) for `ApplyTrimProfile("MetaQuest3")` instead of applying it inside a shared `Target.Platform == Android` branch, and keep Quest-only `DefaultEngine.ini` overrides in a Quest config or dedicated packaging profile.

---

## 2. Quickstart (3 Steps)

### Step 1: Enable `OpenXR` + `OpenXRMetaQuest` (and optionally opt into `MetaQuest3` TrimProfile)
Enable `"OpenXR"` and `"OpenXRMetaQuest"` in your `.uproject` (so Editor/Cook hosts resolve Blueprint and input assets), and in a dedicated Quest target (`Source/MyGameQuest.Target.cs`):

```csharp
if (Target.Platform == UnrealTargetPlatform.Android)
{
    ApplyTrimProfile("MetaQuest3");
}
```

This keeps hot XR, OpenXR, VulkanRHI, Renderer, Core, Physics, Load-Path, and Animation modules at `-O3`, strips unused desktop/server/phone plugins, and enables ThinLTO + Shipping trims. (If you need hand tracking, also enable `"OpenXRHandTracking"` in your `.uproject`; it transitively pulls in `LiveLink`.)

### Step 2: Configure Meta Quest 3 Packaging & Rendering
In `Config/DefaultEngine.ini`:

```ini
[/Script/AndroidRuntimeSettings.AndroidRuntimeSettings]
bPackageForMetaQuest=True
bBuildForArm64=True
bBuildForX8664=False
bSupportsVulkan=True
bBuildForES31=False
bSupportsVulkanSM5=False
TargetSDKVersion=34
MinSDKVersion=29
InstallLocation=Auto

[/Script/Engine.RendererSettings]
vr.MobileMultiView=True
r.MobileHDR=False
r.Mobile.AntiAliasing=3
r.MSAACount=4

[/Script/OpenXRHMD.OpenXRHMDSettings]
bIsFBFoveationEnabled=True
```

And in `Config/DefaultGame.ini`:

```ini
[/Script/EngineSettings.GeneralProjectSettings]
bStartInVR=True
```

**Optional feature cook-time requirements:**
- **Underlay Mixed Reality Passthrough (`XR_FB_passthrough`):** Add `r.Mobile.PropagateAlpha=1` and `xr.OpenXRInvertAlpha=1` to `[/Script/Engine.RendererSettings]` / `[ConsoleVariables]` before cooking, and clear your background with alpha `0`.
- **Environment Depth (`XR_META_environment_depth`):** Enable `bEnableEnvironmentDepth=True` in `[/Script/OpenXRMetaQuest.OpenXRMetaQuestSettings]` (injects Horizon OS `USE_SCENE` manifest permissions), request `com.oculus.permission.USE_SCENE` / `horizonos.permission.USE_SCENE` at runtime via `AndroidPermission` before calling `StartEnvironmentDepth()`, and retrieve the wrapped 2-layer Vulkan `D16_UNORM` stereo texture via `IOpenXRMetaQuestModule::GetEnvironmentDepthSwapchainTexture(Frame.SwapchainIndex)`.
- **Application SpaceWarp (`XR_FB_space_warp`):** Add `r.Velocity.DirectlyRenderOpenXRMotionVectors=1` to `DefaultEngine.ini` **before cooking** (it selects cooked velocity shader permutations and allocates motion-vector swapchains). Once cooked in, toggle synthesis at runtime via `SetSpaceWarpEnabled()` or `xr.OpenXRFrameSynthesis`.

### Step 3: Build, Inspect, Deploy & Self-Test (Angelo Android NDK Overlay)
See [COMPILER_TOOLCHAIN.md](COMPILER_TOOLCHAIN.md) for one-time Angelo Clang 24 + `ld.lld` overlay installation, then run:

```bash
export ANDROID_HOME="$HOME/Library/Android/sdk"
export NDKROOT="$HOME/android-ndk-angelo/27.2.12479018"
export ANDROID_NDK_ROOT="$NDKROOT"

Engine/Extras/AgentTools/Scripts/quest3_dev.sh doctor
Engine/Extras/AgentTools/Scripts/quest3_dev.sh build /path/to/MyVRGame.uproject Development
# For Horizon Store submission builds:
# Engine/Extras/AgentTools/Scripts/quest3_dev.sh build /path/to/MyVRGame.uproject Distribution

Engine/Extras/AgentTools/Scripts/quest3_dev.sh inspect-apk /path/to/MyVRGame-arm64.apk
Engine/Extras/AgentTools/Scripts/quest3_dev.sh deploy /path/to/MyVRGame-arm64.apk com.example.MyVRGame
Engine/Extras/AgentTools/Scripts/quest3_dev.sh selftest com.example.MyVRGame 20
```

---

## 3. What Was Fixed & Optimized

### Layer 1 — Manifest, Packaging, SDK & DeviceProfile Fixes
- **Android 11+ Khronos OpenXR Broker Visibility (`OpenXR_APL.xml`):** Injects `org.khronos.openxr.permission.OPENXR`, `OPENXR_SYSTEM`, and `<queries>` for `org.khronos.openxr.runtime_broker;org.khronos.openxr.system_runtime_broker`, `OpenXRRuntimeService`, and `OpenXRApiLayerService` on `arm64-v8a` for Meta Quest (`bPackageForMetaQuest`, `_OpenXR`, `_OpenXRClient`) and Android XR.
- **Horizon OS Release Manifest & SDK Rules (`UEDeployAndroid.cs`, `AndroidRuntimeSettings.cpp`):** Clamps `targetSdkVersion` to `34` and raises `minSdkVersion` to `29` on Quest ARM64 builds, emits `android:excludeFromRecents="true"` and `com.oculus.supportedDevices="quest2|questpro|quest3|quest3s"`, and omits Google Play's `com.android.vending.CHECK_LICENSE`.
- **Fixed Hardware Vulkan FDM Foveation (`OpenXRHMD_Swapchain.cpp`, `FBFoveationImageGenerator`, `OpenXRHMD.cpp`, `BaseDeviceProfiles.ini`):**
  - Fixed stock UE's `FOpenXRSwapchain::GetFragmentDensityMaps` single-struct aliasing bug (all swapchain slots previously shared one stack `XrSwapchainImageFoveationVulkanFB`).
  - Fixed `FFBFoveationImageGenerator` function-local `static` cache bug and failure retry-loop hazard.
  - Enabled `r.VRS.Enable=1`, `xr.OpenXRFBFoveationLevel=2`, `xr.OpenXRFBFoveationDynamic=1` on `[Meta_Quest_Base]` and allowed `OpenXRHMD` to construct the FB foveation generator when `xr.OpenXRFBFoveationLevel > 0` or `bIsFBFoveationEnabled=True`.
- **Fixed Stock UE 5.9 `XR_FB_space_warp` Bugs (`OpenXRHMDModule.cpp`, `OpenXRHMD.cpp`):**
  - Selects `XR_FB_space_warp` early at `xrCreateInstance` when packaged for Meta Quest (`AndroidThunkCpp_IsOculusMobileApplication()`).
  - Computes `appSpaceDeltaPose` once per frame (instead of per-eye) in OpenXR meters (`GetWorldToMetersScale()`), preserves the `DepthLayer` `next` chain, re-links `PipelinedLayerStateRHI` `next` pointers after copy, and releases motion-vector swapchains in `DestroySession()`.
- **Fixed Inherited Phone Profile Regressions (`BaseDeviceProfiles.ini`):**
  - Isolated all Quest tuning into `[Meta_Quest_Base DeviceProfile]` (leaving `[Android_OpenXR]` stock).
  - Kept `r.Vulkan.EnablePipelineLRUCache=1` for remote PSO compilation while setting `r.Vulkan.PSOLRUEvictAfterUnusedFrames=0` to stop 2-second VR head-turn age evictions.
  - Overrode `Android_Mid` FXAA (which degrades to zero AA in Mobile LDR) with `r.Mobile.AntiAliasing=3`, `r.MSAACount=4`, `r.MaxAnisotropy=4`, enabled `r.Android.SupportsTimestampQueries=1` on Quest 3/3S so `RHIGetGPUFrameCycles()` works, and raised 6-core/8 GB I/O & PSO worker counts.

### Layer 2 — Native `OpenXRMetaQuest` Plugin & Touch Plus Input
Implemented in `Engine/Plugins/Runtime/OpenXRMetaQuest/` using pure OpenXR extensions:

| Capability | OpenXR Extension | Blueprint / C++ / CVar |
| --- | --- | --- |
| Display Refresh Rate (72/80/90/120 Hz) | `XR_FB_display_refresh_rate` | `RequestDisplayRefreshRate`, `GetDisplayRefreshRate`, `xr.MetaQuest.RefreshRate` |
| CPU / GPU Clock Level Hints | `XR_EXT_performance_settings` | `SetPerformanceLevel`, `xr.MetaQuest.CPULevel`, `xr.MetaQuest.GPULevel` |
| Thermal Headroom Telemetry (°C, °C/s) | `XR_EXT_thermal_query` | `GetThermalTrend` |
| Color Space / Gamut Calibration | `XR_FB_color_space` | `GetSupportedColorSpaces`, `SetColorSpace`, `xr.MetaQuest.ColorSpace` (default Rec.709) |
| Mixed Reality Passthrough (Underlay/Overlay + Styling) | `XR_FB_passthrough` | `StartPassthrough`, `StopPassthrough`, `SetPassthroughPlacement`, `SetPassthroughStyle`, `xr.MetaQuest.Passthrough` |
| Environment Depth (Stereo D16_UNORM Vulkan Texture + Poses/FOV + Hand Removal) | `XR_META_environment_depth` | `StartEnvironmentDepth`, `GetLatestEnvironmentDepthFrame`, `GetEnvironmentDepthSwapchainTexture` (C++), `xr.MetaQuest.EnvironmentDepth` |
| Quest 3 Touch Plus Controllers | `XR_META_touch_controller_plus` | Auto-mirrors `OculusTouch_*` Enhanced Input bindings + adds 10 `OpenXRMetaQuestKeys::TouchPlus_*` (`trigger/force`, `curl_meta`, `slide_meta`, `proximity_meta`, `thumb_meta/proximity_meta`) with full Triggers/Modifiers preservation |
| Zero-Reallocation Dynamic Resolution (`<= 100%` RawOutput) + Adaptive Foveation | `xr.MobilePrimaryScalingMode=2` + `XR_FB_foveation_vulkan` | `SetDynamicResolutionEnabled`, `xr.MetaQuest.DynamicResolution=1` (for supersampling > 100%, set `xr.SecondaryScreenPercentage.HMDRenderTarget` at allocation) |
| Application SpaceWarp Runtime Toggle | `XR_FB_space_warp` | `SetSpaceWarpEnabled` (requires cook-time `r.Velocity.DirectlyRenderOpenXRMotionVectors=1`) |
| Read-Only Hardware Self-Test | All active extensions | `RunHardwareSelfTest(bRequireActiveSession)`, console command `xr.MetaQuest.SelfTest` |

### Layer 3 — Adreno 740 / XR2 Gen 2 & Toolchain
- **Zero-Reallocation Sub-Rect Dynamic Resolution (`xr.MobilePrimaryScalingMode=2`):** Scales primary rendering cleanly within `[MinScale, 1.0]` inside the fixed swapchain via `XrSwapchainSubImage::imageRect` (requires `r.Android.SupportsTimestampQueries=1` on Quest 3/3S).
- **Opt-In ES3.1 Adreno 740 Null Pixel Shader (`r.Vulkan.Android.AllowNullPixelShaderOnES31=1` + `VulkanPipeline.cpp` zero `ColorWriteMask` fix):** Scoped to `Meta_Quest_3` / `Meta_Quest_3S`; qualify on target Horizon OS driver builds across depth prepass, shadow maps, MSAA, Multi-View, and FDM.
- **Angelo Compiler Toolchain:** Clang 24 + `ld.lld` Android NDK overlay + `libAngeloSpirvOpt` (see [COMPILER_TOOLCHAIN.md](COMPILER_TOOLCHAIN.md)).

---

## 4. Verification Checklist

1. **Automated (no headset required):**
   - `UnrealBuildTool` + `OpenXRMetaQuest.Build.cs` C# builds (`0 Warning(s), 0 Error(s)`).
   - Mac arm64 + Android ARM64 (Angelo Clang 24, `-Wall -Werror -O3 -flto=thin`) compilation of all modified & new XR/Vulkan/MetaQuest C++ sources.
   - `UnrealPluginLanguage` manifest transform & `UEDeployAndroid` SDK clamping verification across Quest, `_OpenXR`, `_OpenXRClient`, and Android phone (`_ASTC`) targets.
   - `BaseDeviceProfiles.ini` resolution & isolation verification (`Meta_Quest_3`, `Meta_Quest_3S`, `Valve_Frame_Lepton`, `Android_Vulkan_SM5`, `Android_LowRAM_Entry`, `Windows`).
   - Headless automation tests (`XR.OpenXRMetaQuest.AdaptiveScaler`, `XR.OpenXRMetaQuest.ConversionsAndTouchPlusKeys`) and `quest3_dev.sh inspect-apk` (including SDK bounds, exact `quest3` token, `excludeFromRecents`, and 16 KB ZIP + ELF `PT_LOAD` alignment).
2. **On Quest 3 Hardware (via USB/Wi-Fi ADB):**
   - Run `quest3_dev.sh selftest <package.name>` and verify exit code `0` (`[MetaQuest3SelfTest] COMPLETE: ... Failed=0 Overall=PASS`).
   - Capture RenderDoc / OVR Metrics Tool frame-time and GPU-timestamp validation at 90 Hz / 120 Hz across FDM, 4× MSAA, Passthrough Underlay, Environment Depth, and SpaceWarp.
