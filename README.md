# Unreal Engine 5.9 — Low-Spec Mobile & Unreal-as-a-Library (UEAL) Fork (`call-me-sensei-app/unreal-engine`)

> [!IMPORTANT]
> **Independently Maintained Fork Notice (UE EULA Section 7 & Section 3):**
> This repository is an **independently maintained fork of Unreal&reg; Engine 5.9** maintained by `call-me-sensei-app`, and is **not** affiliated with, endorsed by, or maintained by Epic Games, Inc.
>
> All Unreal Engine source code and Modified Code in this repository is governed exclusively by the **Unreal Engine End User License Agreement (EULA)** in [LICENSE.txt](LICENSE.txt) (also at https://www.unrealengine.com/eula). Recipients are licensed to use this source code **only as Licensed Technology under the terms of that EULA** (including applicable royalty and seat obligations). Third-party software notices and licenses remain in `/Engine/Source/ThirdParty/Licenses` and `/Engine/Extras/ThirdPartyNotUE`.

---

## Headline Features of This Fork

1. **[Required Build Toolchain (`call-me-sensei-app/compiler-toolchain`)](docs/COMPILER_TOOLCHAIN.md)** — Integrated Angelo LLVM/Clang 24 + `ld64.lld`/`ld.lld` UBT overlay (auto-detected from `~/.compiler-toolchain/llvm`) + `libAngeloSpirvOpt` mobile SPIR-V shader optimizer (strict IEEE-754, 100% parity).
2. **[Low-Spec PC & Full-UI Lite Editor (`LowSpecEditor` / `-LiteEditor`)](docs/LOW_SPEC_EDITOR.md)** — Automatic full-UI Unreal Editor optimizations for 8–16 GB RAM laptops & integrated/low-VRAM GPUs (D3D12 UMA reservation cap, 100%-parity dynamic VSM/Lumen/Nanite/VT pools, memory-capped SCW + `MEMORY_PRIORITY_LOW` & selective EcoQoS, non-destructive High-DPI 2.8K/4K viewport guardrail, lazy CEF3 `WebBrowser`, Content Browser thumbnail & Undo buffer caps, Material Editor compile debounce, ~98-plugin `-LiteEditor` diet, true Slate sleep + idle throttling, and guarded memory trimming).
3. **[Lightweight AgentEditor Mode (`-AgentEditor` / `AgentEditor`)](Engine/Extras/AgentTools/Skills/unreal-agent-editor/SKILL.md)** — Single-viewport, UI-chrome-free Unreal Editor mode (plus standalone trimmed `AgentEditor` target & server-side WebRTC/HTTP thin-client gateway) built for coding agents and cloud GPU hosting with ~300 unused plugins culled and full GPU rendering + in-window PIE/SIE.
4. **[Unreal-as-a-Library (UEAL)](docs/UNREAL_AS_A_LIBRARY.md)** — Opt-in `-BuildAsLibrary` / `bBuildAsLibrary=True` packaging that builds any UE 5.9 project into a self-contained **Android `.aar`** or **iOS `.xcframework` + `.podspec`**, plus a drop-in **React Native / Expo module (`expo-unreal-embed`)** so existing 2D mobile apps can embed live 3D Unreal Engine 5.9 viewports natively behind 2D UI.
5. **[Low-Spec Android Optimizations (`AndroidLowSpec2021`)](docs/LOW_SPEC_ANDROID_BENCHMARKS.md)** — Reusable UBT `TrimProfile`, lean Forward HDR rendering, 2–3 GB RAM LMK protection, and a sub-110 MiB self-contained APK diet for entry-level Android GPUs.
6. **[Mobile Nanite + Real-Time Lumen + HW-RT MegaLights Benchmarks (18 Real Phones)](docs/MOBILE_NANITE_LUMEN_MEGALIGHTS_BENCHMARKS.md)** — Full `VULKAN_SM5_ANDROID` (`VK_KHR_ray_query` inline RT, Wave64 fix, write-only additive composite, `fp16` spatial denoising) and `METAL_SM6_IOS` / `METAL_SM5_IOS` optimizations bringing Nanite + Lumen + 28-light MegaLights to iPhone 17 Pro (`46.3 FPS`) & Galaxy S25 (`21.4 ms` GPU, `1.22 GB`), Lumen + MegaLights to Galaxy S23/S24 & iPhone 16 (`30–60 FPS`), and Real-Time Lumen GI down to 2020 4 GB iPhone 12 (`30.2 FPS`) & 2021 Galaxy S21 (`30.5 FPS`), with clean 53–60 FPS GLES 3.1 auto-fallback on low-spec Android.

---

## Required Build Toolchain (`call-me-sensei-app/compiler-toolchain`)

> [!IMPORTANT]
> **Use [`call-me-sensei-app/compiler-toolchain`](https://github.com/call-me-sensei-app/compiler-toolchain) for all C++ builds (macOS, Linux, Android) and mobile shader cooks in this fork.**

```bash
# Install pinned LLVM/Clang 24 + LLD + SPIRV-Tools/SPIRV-Cross into ~/.compiler-toolchain
curl -fsSL https://raw.githubusercontent.com/call-me-sensei-app/compiler-toolchain/main/scripts/install.sh \
  | bash -s -- --version v2026.12.1 --components llvm,shaders --prefix "$HOME/.compiler-toolchain"
source "$HOME/.compiler-toolchain/env.sh"
```

- **macOS & Linux:** UBT auto-detects `~/.compiler-toolchain/llvm` automatically (or set `COMPILER_TOOLCHAIN_LLVM_DIR`) and logs `Using Angelo compiler-toolchain ...`. Set `UE_REQUIRE_COMPILER_TOOLCHAIN=1` in CI to fail fast if missing (or `UE_DISABLE_COMPILER_TOOLCHAIN=1` to opt out).
- **Android:** Overlay your Android NDK with `scripts/overlay-android-ndk.sh` and export `NDKROOT` / `ANDROID_NDK_ROOT`.
- **Mobile Shaders:** `libAngeloSpirvOpt` runs automatically during Android Vulkan/GLES and iOS Metal shader cooks.

See **[docs/COMPILER_TOOLCHAIN.md](docs/COMPILER_TOOLCHAIN.md)** for full setup, platform matrix, and verification details.

---

## Unreal-as-a-Library (UEAL) — Android `.aar` + iOS `.xcframework` + React Native / Expo

Embed live 3D Unreal Engine 5.9 scenes natively behind 2D UI inside existing **native Android (Kotlin/Java)**, **native iOS (Swift/Objective-C)**, **React Native**, or **Expo** applications (replacing Unity-as-a-Library), enabled opt-in via `-BuildAsLibrary` / `bBuildAsLibrary=True`:

- **Generic C++ Runtime Module (`Engine/Source/Runtime/UnrealEmbed/`)**: Thread-safe bidirectional host bridge (`FUnrealEmbedBridge` + Blueprint-callable `UUnrealEmbedSubsystem`) with startup message buffering and built-in `ping`, `getMetrics`, `trimMemory`, and `setPause`.
- **Android Self-Contained `.aar`**: Verified live on **Motorola Moto G71 5G (Android 11, Adreno 619, GLES 3.2)** inside Expo SDK 52 — **`46.92 MiB`** `.aar` (**`96.28 MiB`** full Expo Release `.apk`), **`59.2–60.6 FPS`** (`16.5–16.9 ms`), **`357–365 MB`** process RAM, **`11–39 ms`** JS↔UE ping RTT, and verified Pause→Unmount→Mount→Resume with automatic warm-remount `onReady` and memory trim.
- **iOS Self-Contained `.xcframework` + `.podspec`**: Verified live on **iPhone 15 (iOS 17, Apple A16 GPU, Metal ES3.1)** inside Expo SDK 52 — **`122.26 MiB`** uncompressed `.xcframework` (bundling Apple `PrivacyInfo.xcprivacy`; **`61.85 MiB`** unsigned Expo Release `.ipa`), **`29.9–30.2 FPS`** (`33.1–33.4 ms`, default iOS 30 fps cap), **`166–204 MB`** process RAM (`-26 MB` auto-trim on detach), **`11–33 ms`** JS↔UE ping RTT, and verified Pause→Unmount→Mount→Resume with automatic warm-remount `onReady` and zero `AppDelegate` subclassing.
- **Drop-In Expo Module & Runnable Demo**: [`Extras/UnrealEmbed/expo-unreal-embed/`](Extras/UnrealEmbed/expo-unreal-embed/) (Config Plugin applying the generated `.dependencies.gradle` sidecar & wiring `UnrealEngine.xcframework`) and [`Samples/UnrealEmbedExpo/`](Samples/UnrealEmbedExpo/).

See [docs/UNREAL_AS_A_LIBRARY.md](docs/UNREAL_AS_A_LIBRARY.md) for build commands, API usage, architecture, and real-device screenshots for both Android and iOS.

---

## Low-Spec Android Optimizations (`AndroidLowSpec2021`)

Engine-level C++, UBT, RHI, shader, allocator, and device-profile optimizations targeting **entry-level 2021 Android devices** (2–3 GB RAM, Adreno 610 / Mali-G52 / Mali-G57 / PowerVR GE8320, Android 11+, GLES 3.2 primary) for **stylized/anime 3D character + world games**:

- **Reusable TrimProfile (`Engine/Config/TrimProfiles/AndroidLowSpec2021.json`)**: Opt in from any project `Target.cs` via `ApplyTrimProfile("AndroidLowSpec2021");` — strips 90+ default plugins, single-RHI GLES 3.2 linking (strips `VulkanRHI` & `VKQuality`), removes 18 additional runtime bloat modules (Chaos Destruction/Dataflow, `BuildPatchServices`, `MassEntity`, `EyeTracker`, `MovieSceneCapture`, Vorbis/Opus/RadAudio), strips Shipping unwind tables while preserving ARM64 `x29` frame-pointer stack walking (`-fno-unwind-tables -fno-asynchronous-unwind-tables -fno-omit-frame-pointer`), disables `bWithGCBarrier`, strips `UELibSampleRate` sinc tables (`LIBSAMPLERATE_WITHOUT_SINC=1`), keeps hot modules at `-O3`, and optimizes 70+ cold modules with `-Oz`/`-Os` + ThinLTO + `--icf=all`.
- **Lean Rendering & Shaders**: Forward Shading + Lean HDR (`r.MobileHDR=1`, `PF_FloatR11G11B10`, `r.Mobile.PropagateAlpha=0`, `r.Mobile.TonemapSubpass=1`), opt-in `r.Shaders.MobileReducedGlobalShaders=1`, per-`ViewKey` 4-slot LUT cache for 3D UI portraits, and upstream fix for `FMobileMultiViewVertexShaderVS` crash on non-VR phones using `r.Mobile.TonemapSubpass=1`.
- **2–3 GB RAM Survival & LMK Protection**: Halved Android `MallocBinned3` pool metadata (1024 → 512 MB), wired `FMallocBinned3::Trim()` OS page freeing, active Android `EngineMemoryWarningHandler` + Java `onLowMemory()` forwarding, fixed `EPlatformMemorySizeBucket::Tiniest` TextureLOD handling, wired `SRC_TotalPhysicalGB` device profile rules, dedicated `Android_Adreno6xx_Low` / `Android_Mali_G5x` / `Android_PowerVR_GE8xxx` / `Android_LowRAM_Entry` profiles, unified-RAM Vulkan 4 MB staging pages, and `VolumetricCloudComponent::OnCookEvent` gating (eliminating 32.7 MB of leaked `NeverStream` cloud textures).
- **Sub-200 MiB APK Diet**: ASTC 8×8 + ASTC RDO (`bFinalUsesRDO=true`), Mermaid level 7, stripped desktop/debug startup textures & Slate editor assets — verified **`106.25 MiB`** self-contained APK (`70.02 MiB` stripped `libUnreal.so`, `24.61 MiB` cooked OBB; ~93 MiB APK / ~50–60 MiB Play Store download with `-distribution` R8).

### Verified Real-Device Benchmarks (`LowSpecBench`, 6 animated skeletal characters + real-time CSM shadows)

| Device (Android) | GPU | Active Profile | Steady Mean FPS (Range) | Avg Frame Time | Process RAM (Peak) |
|---|---|---|---|---|---|
| **Huawei Nova 11 SE** (Android 12) | **Adreno 610** | `Android_Adreno6xx_Low` | **53.1 FPS** (`45.0–58.4`) | **18.96 ms** | **316 MB** (**318 MB**) |
| **Samsung Galaxy M32** (Android 11) | **Mali-G57 MC3** | `Android_Mali_G5x` | **59.6 FPS** (`56.7–61.0`) | **16.80 ms** | **425 MB** (**430 MB**) |
| **Motorola Moto G71 5G** (Android 11) | **Adreno 619** | `Android_Adreno6xx_Low` | **59.9 FPS** (`59.6–60.5`) | **16.69 ms** | **320 MB** (**322 MB**) |

See [docs/LOW_SPEC_ANDROID_BENCHMARKS.md](docs/LOW_SPEC_ANDROID_BENCHMARKS.md) for the complete changelog, ELF/APK breakdown, screenshots, and studio guidelines.

---

Unreal Engine
=============

Unreal&reg; Engine, Copyright 1998 - 2026, Epic Games, Inc. All rights reserved.

Welcome to the Unreal Engine source code!

> [!IMPORTANT]
> UE 5.9 introduced a new EULA that will govern this and subsequent releases. Depending on how you use Unreal Engine, you may be obligated to pay Epic either royalty payments, or seat subscription fees, or a combination. Please review the [EULA here](https://www.unrealengine.com/eula), or in [LICENSE.txt](LICENSE.txt) in the root of this repository, and make sure you understand how it applies to you. By downloading or using UE 5.9 or later, or by otherwise indicating your acceptance of the EULA, you are agreeing to be bound by its terms. If you do not or cannot agree to the terms of the EULA, please do not download or use Unreal Engine 5.9 or later. 

With the code in this repository, you can build the Unreal Editor for Windows, Mac, and Linux; compile Unreal Engine games for a variety of target platforms, including desktop, consoles, mobile, and embedded devices; and build tools like Unreal Lightmass and Unreal Frontend. Modify the code in any way you can imagine, and share your changes with others as the EULA allows!

We have a vast amount of [official documentation](https://docs.unrealengine.com) available for the engine. If you're looking for the answer to something, you may want to start in one of these places:

*   [Programming and Scripting in Unreal Engine](https://docs.unrealengine.com/unreal-engine-programming-and-scripting)
*   [Development Setup](https://docs.unrealengine.com/setting-up-your-development-environment-for-cplusplus-in-unreal-engine/)
*   [Working with the GitHub source code distribution](https://docs.unrealengine.com/downloading-unreal-engine-source-code)
*   [Unreal Engine C++ API Reference](https://docs.unrealengine.com/API)

If you need more, just ask! Many Epic developers read the [Discussion](https://forums.unrealengine.com/latest?exclude_tag=question) and [Q&A](https://forums.unrealengine.com/tag/question) forums on the [Epic Games Dev Community](https://dev.epicgames.com/community/) site, and we're proud to be part of a well-meaning, friendly, and welcoming community of thousands.


Branches
--------

We publish source for the engine in several branches:

*   Numbered branches identify past and upcoming official releases, and the **[release](../../tree/release)** branch always reflects the current official release. These are extensively tested by our QA team, so they make a great starting point for learning Unreal Engine and for making your own games. We work hard to make releases stable and reliable, and aim to publish a new release every few months.

*   Most active development on UE5 happens in the **[ue5-main](../../tree/ue5-main)** branch. This branch reflects the cutting edge of the engine and may be buggy - it may not even compile. We make it available for battle-hardened developers eager to test new features or work in lock-step with us.

    If you choose to work in this branch, be aware that it is likely to be **ahead** of the branches for the current official release and the next upcoming release. Therefore, content and code that you create to work with the ue5-main branch may not be compatible with public releases until we create a new branch directly from ue5-main for a future official release.

*   The **[master branch](../../tree/master)** is the hub of changes to UE4 from all our engine development teams. It's not subject to as much testing as release branches, so if you're using UE4 this may not be the best choice for you.

*   Branches whose names contain `dev`, `staging`, and `test` are typically for internal Epic processes, and are rarely useful for end users.

Other short-lived branches may pop-up from time to time as we stabilize new releases or hotfixes.


Getting up and running
----------------------

The steps below take you through cloning the repository, then compiling and running the editor yourself:

### Windows

1.  Install **[GitHub Desktop for Windows](https://desktop.github.com/)** then **[clone our repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository)**. 

    Other options:

    -   To use Git from the command line, see the [Setting up Git](https://help.github.com/articles/set-up-git/) and [Cloning a repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository) articles.

    -   If you'd prefer not to use Git, you can get the source with the **Download ZIP** button on the right. Note that the zip utility built in to Windows marks the contents of .zip files downloaded from the Internet as unsafe to execute, so right-click the .zip file and select **Properties...** and **Unblock** before decompressing it.

1.  Install **Visual Studio 2022**.

    All desktop editions of Visual Studio 2022, **17.4** or later, **17.8** recommended, can build UE5, including [Visual Studio Community](https://www.visualstudio.com/products/visual-studio-community-vs), which is free for small teams and individual developers.

    To install the correct components for UE5 development, please see [Setting Up Visual Studio](https://docs.unrealengine.com/en-US/setting-up-visual-studio-development-environment-for-cplusplus-projects-in-unreal-engine/).

1.  Open your source folder in Windows Explorer and run **Setup.bat**. This will download binary content for the engine, install prerequisites, and set up Unreal file associations.

    On Windows, a warning from SmartScreen may appear. Click **More info**, then **Run anyway** to continue.

    A clean download of the engine binaries is currently 18+ GiB, which may take some time to complete. Subsequent runs will be much faster, as they only download new and updated content.

1.  Run **GenerateProjectFiles.bat** to create project files for the engine. It should take less than a minute to complete.  

1.  Load the project into Visual Studio by double-clicking the new **UE5.sln** file.

1.  Set your solution configuration to **Development Editor** and your solution platform to **Win64**, then right click the **UE5** target and select **Build**. It may take anywhere between 10 and 40 minutes to finish compiling, depending on your system specs.

1.  After compiling finishes, you can run the editor from Visual Studio by setting your startup project to **UE5** and pressing **F5** to start debugging.


### Mac

1.  Install **[GitHub Desktop for Mac](https://desktop.github.com/)** then **[clone our repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository)**. 

    Other options:

    -   To use Git from the Terminal, see the [Setting up Git](https://help.github.com/articles/set-up-git/) and [Cloning a repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository) articles.

    -   If you'd prefer not to use Git, use the **Download ZIP** button on the right to get the source directly.

1.  Install the latest version of [Xcode](https://itunes.apple.com/us/app/xcode/id497799835).

1.  Open your source folder in Finder and double-click **Setup.command** to download binary content for the engine. You can close the Terminal window afterwards.

    If you downloaded the source as a .zip file, you may see a warning about it being from an unidentified developer, because .zip files on GitHub aren't digitally signed. To work around this, right-click **Setup.command**, select **Open**, then click the **Open** button.

1.  In the same folder, double-click **GenerateProjectFiles.command**. It should take less than a minute to complete.  

1.  Load the project into Xcode by double-clicking the **UE5.xcworkspace** file. Select the **ShaderCompileWorker** for **My Mac** target in the title bar, then select the **Product > Build** menu item. When Xcode finishes building, do the same for the **UE5** for **My Mac** target. Compiling may take anywhere between 15 and 40 minutes, depending on your system specs.

1.  After compiling finishes, select the **Product > Run** menu item to load the editor.


### Linux

1.  Install a **[visual Git client](https://git-scm.com/download/gui/linux)**, then **[clone our repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository)**.

    Other options:
    
    -   To use Git from the command line instead, see the [Setting up Git](https://help.github.com/articles/set-up-git/) and [Cloning a repository](https://docs.github.com/en/repositories/creating-and-managing-repositories/cloning-a-repository) articles.

    -   If you'd prefer not to use Git, use the **Download ZIP** button on the right to get the source as a zip file.

1.  Open your source folder and run **Setup.sh** to download binary content for the engine.

1.  Both cross-compiling and native builds are supported.

    -   **Cross-compiling** is handy for Windows developers who want to package a game for Linux with minimal hassle. It requires a cross-compiler toolchain to be installed. See the [Linux cross-compiling page in the documentation](https://docs.unrealengine.com/linux-development-requirements-for-unreal-engine/).

    -   **Native compilation** is discussed in [a separate README](Engine/Build/BatchFiles/Linux/README.md) and [community wiki page](https://unrealcommunity.wiki/building-on-linux-qr8t0si2).


### Additional target platforms

*   **Android** support will be downloaded by the setup script if you have the Android NDK installed. See the [Android Quick Start guide](https://docs.unrealengine.com/setting-up-unreal-engine-projects-for-android-development/).

*   **iOS** development requires a Mac. Instructions are in the [iOS Quick Start guide](https://docs.unrealengine.com/setting-up-an-unreal-engine-project-for-ios/).

*   Development for consoles and other platforms with restricted access, like **Sony PlayStation**, **Microsoft Xbox**, and **Nintendo Switch**, is only possible if you have a registered developer account with those third-party vendors.

    Depending on the platform, additional documentation or guidance may be available in the [Unreal Developer Network support site](https://udn.unrealengine.com/s/), or as a downloadable archive in the section of the [Unreal Engine Forums](https://forums.unrealengine.com/c/development-discussion/platforms/130) that is dedicated to your platform.

    If you don't have access to these resources, first register a developer account with the third party vendor. Then contact your Epic Games account manager if you have one, or fill out and submit the [Console Development Request form](https://forms.unrealengine.com/s/form-console-access-request) for Unreal Engine if you don't. Epic will contact you with a formal agreement to digitally sign. Once this is approved, you will receive instructions on how to access source code, binaries, and additional instructions for your platform.


Licensing
---------

Your access to and use of Unreal Engine on GitHub is governed by the Unreal Engine End User License Agreement (EULA), which is in [LICENSE.txt](LICENSE.txt) in the root of this repository. For the latest terms and conditions, see the license and FAQ on the [Unreal Engine download page](https://www.unrealengine.com/download). If you don't agree to the terms in the EULA, you are not permitted to access or use Unreal Engine.

Contributions
-------------

We welcome contributions to Unreal Engine development through [pull requests](../../pulls) on GitHub. You only need a [fork](https://help.github.com/articles/fork-a-repo/) of this repository if you want to submit a pull request.

We prefer to take pull requests in our active development branches, particularly for new features. For UE5, use the **ue5-main** branch; for UE4, use the **master** branch. Please make sure that all new code adheres to the [Epic coding standards](https://docs.unrealengine.com/epic-cplusplus-coding-standard-for-unreal-engine/).

For more information on the process and expectations, see [the documentation](https://docs.unrealengine.com/contributing-to-the-unreal-engine/).

All contributions are governed by the terms of the EULA, including Section 5. Please read [CONTRIBUTING.md](CONTRIBUTING.md) before you submit a pull request.


Additional Notes
----------------

The first time you start the editor from a fresh source build, you may experience long load times. The engine is optimizing content for your platform and storing it in the _[derived data cache](https://docs.unrealengine.com/derived-data-cache/)_. This should only happen once.
