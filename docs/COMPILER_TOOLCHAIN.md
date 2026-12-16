# Required Build Toolchain (`call-me-sensei-app/compiler-toolchain`)

> [!IMPORTANT]
> **Independently Maintained Fork Notice (UE EULA Section 7 & Section 3):**
> This repository (`call-me-sensei-app/unreal-engine`) is an independently maintained fork of Unreal&reg; Engine 5.9 and is not affiliated with, endorsed by, or maintained by Epic Games, Inc. All Unreal Engine source code and Modified Code is governed exclusively by the Unreal Engine End User License Agreement in [LICENSE.txt](../LICENSE.txt) (https://www.unrealengine.com/eula).

**All C++ builds and mobile shader cooks in this fork should use [`call-me-sensei-app/compiler-toolchain`](https://github.com/call-me-sensei-app/compiler-toolchain)** (Angelo LLVM/Clang 24 + `ld64.lld`/`ld.lld` + `SPIRV-Tools`/`SPIRV-Cross` mobile shader optimizer).

Every optimization in the toolchain preserves **strict IEEE-754 semantics (zero `-ffast-math`)** and emits standard validated Mach-O / ELF / Vulkan SPIR-V / GLES / Apple Metal bytecode with 100% parity.

---

## 1. Install Once (Dev Machines & CI)

Install the prebuilt pinned release (`llvm` + `shaders`) into the canonical default path `~/.compiler-toolchain`:

```bash
curl -fsSL https://raw.githubusercontent.com/call-me-sensei-app/compiler-toolchain/main/scripts/install.sh \
  | bash -s -- --version v2026.12.1 --components llvm,shaders --prefix "$HOME/.compiler-toolchain"
source "$HOME/.compiler-toolchain/env.sh"
```

Once installed at `~/.compiler-toolchain/llvm`, **UnrealBuildTool (UBT) auto-detects and uses it automatically** on macOS and Linux via `CompilerToolchainOverlay` — no extra shell variables are required in new shells or agent sessions.

If you installed LLVM in a custom path (e.g., a local worktree or CI cache), point UBT to it explicitly:

```bash
export COMPILER_TOOLCHAIN_LLVM_DIR="/path/to/compiler-toolchain/llvm"
```

---

## 2. How Each Platform Uses `compiler-toolchain`

| Target Platform | What UBT / Cooker Uses | Activation | Verified Gains |
| --- | --- | --- | --- |
| **macOS** (`UnrealEditor`, `AgentEditor`, `<Project>Editor`) | Angelo **`ld64.lld`** (`--ld-path=...`) for Development/Debug links (Shipping keeps Apple `ld` unless `UE_MAC_FORCE_LLD=1`) | **Automatic** when `~/.compiler-toolchain/llvm/bin/ld64.lld` exists (or `COMPILER_TOOLCHAIN_LLVM_DIR` is set) | **`1.38–1.50×`** faster Mach-O linking, up to **`-34%`** peak linker RAM |
| **Linux** (`AgentEditor`, server/editor, cross-compile) | Angelo **Clang 24 + `ld.lld` + `llvm-ar` + `llvm-objcopy`** overlaid cleanly onto `LINUX_MULTIARCH_ROOT` (`v26_clang-20.1.8-rockylinux8`) glibc/`libc++` sysroot | **Automatic** when `~/.compiler-toolchain/llvm/bin` exists (or `COMPILER_TOOLCHAIN_LLVM_DIR` is set) | Faster compiles/links, Clang 24 codegen (`+30.9%` C++20 geomean), Clang 24 resource dir headers & sanitizers |
| **Android ARM64** (`.apk`, `.aab`, UEAL `.aar`) | Angelo **Clang 24 + `ld.lld`** via non-destructive Android NDK overlay | Run `overlay-android-ndk.sh` once and export `NDKROOT` / `ANDROID_NDK_ROOT` (see Section 3) | **`2.43×`** faster `libUnreal.so` link (`73.3s -> 30.1s`), **`-42.3 MiB`** unstripped `.so`, **`-99.59%`** AAELF64 mapping symbols, **`+30.9%`** C++20 runtime |
| **Mobile Shaders** (Android Vulkan/GLES + iOS Metal) | **`libAngeloSpirvOpt`** (`SPIRV-Tools` `angelo/main` Mode 2 post-`-O` pass) inside `ShaderConductorContext` | **Automatic** when `Engine/Binaries/ThirdParty/ShaderConductor/Mac/libAngeloSpirvOpt.dylib` is present (`UE_ANGELO_SPIRV_OPT=0` to disable for A/B) | **`-10.58%`** Android SPIR-V words (`-2.01 MiB` `.ucas`/OBB), **`-22.5%`** mobile GPU register pressure, **`-9.7%`** iOS Metal `.air` bytecode |

---

## 3. Android NDK Overlay Setup (Required for Android Builds)

UBT locates the Android compiler/linker via `NDKROOT` / `ANDROID_NDK_ROOT`. Create a non-destructive overlay once using `overlay-android-ndk.sh` from `call-me-sensei-app/compiler-toolchain`:

```bash
curl -fsSL https://raw.githubusercontent.com/call-me-sensei-app/compiler-toolchain/main/scripts/overlay-android-ndk.sh -o /tmp/overlay-android-ndk.sh
chmod +x /tmp/overlay-android-ndk.sh

/tmp/overlay-android-ndk.sh \
  --base-ndk "$ANDROID_HOME/ndk/27.2.12479018" \
  --llvm "${COMPILER_TOOLCHAIN_LLVM_DIR:-$HOME/.compiler-toolchain/llvm}" \
  --output "$HOME/android-ndk-angelo/27.2.12479018" \
  --symlink

export NDKROOT="$HOME/android-ndk-angelo/27.2.12479018"
export ANDROID_NDK_ROOT="$NDKROOT"
```

---

## 4. Mobile Shader Optimizer (`libAngeloSpirvOpt`)

`FShaderConductorContext` automatically loads `Engine/Binaries/ThirdParty/ShaderConductor/Mac/libAngeloSpirvOpt.dylib` during Android (`VULKAN_SM5_ANDROID`, `VULKAN_ES31_ANDROID`, `GLSL_ES3_1_ANDROID`) and iOS (`METAL_SM5_IOS`, `METAL_ES3_1_IOS`) shader cooking and hashes its version into the mobile shader DDC key.

To rebuild `libAngeloSpirvOpt.dylib` after updating `~/.compiler-toolchain/shaders`:

```bash
Engine/Source/ThirdParty/ShaderConductor/AngeloSpirvOpt/Build_AngeloSpirvOpt_Mac.sh
```

---

## 5. Verification, CI Enforcement & Escape Hatches

### Verify the Toolchain Is Active
Every UBT build prints a version diagnostic line at startup:
- **macOS:** `Using Angelo compiler-toolchain Mach-O linker: .../ld64.lld`
- **Linux:** `Using Angelo compiler-toolchain overlay (clang: '.../clang++' [overlay], lld: '.../ld.lld')`
- **Android:** `Using Angelo compiler-toolchain Android NDK overlay (Clang 24.0.0, '.../clang++')`

If UBT falls back to the stock toolchain, it prints a `NOTE: call-me-sensei-app/compiler-toolchain ... not detected` diagnostic.

### Environment Controls (All Tracked in UBT Build Metadata)

| Variable | Effect |
| --- | --- |
| `COMPILER_TOOLCHAIN_LLVM_DIR` | Override LLVM/LLD directory (also accepts `UE_COMPILER_TOOLCHAIN_LLVM`, `UE_ANGELO_LLVM_DIR`, or `COMPILER_TOOLCHAIN_DIR` -> `<dir>/llvm`) |
| `UE_REQUIRE_COMPILER_TOOLCHAIN=1` | **Strict CI / agent enforcement:** abort UBT immediately with an error if the Angelo toolchain overlay is missing |
| `UE_DISABLE_COMPILER_TOOLCHAIN=1` | Explicit opt-out: force stock Apple/Linux/Android toolchain and silence the missing-toolchain notice |
| `UE_MAC_USE_SYSTEM_LD=1` | Keep stock Apple `ld` on macOS even when `~/.compiler-toolchain/llvm` is installed |
| `UE_MAC_FORCE_LLD=1` | Also use Angelo `ld64.lld` for macOS Shipping links (default keeps Apple `ld` for App Store compatibility) |
| `UE_ANGELO_SPIRV_OPT=0` | Disable `libAngeloSpirvOpt` mobile SPIR-V optimization (for A/B debugging only) |

All overlay paths, binary fingerprints, and toggle variables are included in `UEBuildPlatform.GetExternalBuildMetadata()` so UBT automatically invalidates cached makefiles whenever you install, upgrade, or switch toolchains.
