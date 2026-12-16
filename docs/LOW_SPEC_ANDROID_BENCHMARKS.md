# Unreal Engine 5.9 — Low-Spec 2021 Android Optimization & Benchmarks

> **Independently Maintained Fork Notice (UE EULA Section 7 & Section 3):**
> This repository (`call-me-sensei-app/unreal-engine`) is an independently maintained fork of Unreal&reg; Engine 5.9 (`5.9.0-release`, base commit `3eff6772`) and is not affiliated with or maintained by Epic Games, Inc. All Unreal Engine source code and Modified Code is governed exclusively by the Unreal Engine End User License Agreement in [LICENSE.txt](../LICENSE.txt) (https://www.unrealengine.com/eula).

---

## 1. Real-Device BrowserStack Benchmarks

Tested `LowSpecBench` (**6 animated skeletal characters** — 1 LOD0 Hero + 5 orbiting URO NPCs — plus 31 plaza props, real-time single-cascade 1×1 PCF CSM shadows, Forward GLES 3.2, Lean HDR + TonemapSubpass, `MCSF=0.75`) for 35 seconds per device across the lowest-spec physical Android phones available on BrowserStack:

| Device (Android) | GPU | Active DeviceProfile | Render Res (`MCSF`) | Steady Mean FPS (Range) | Mean Frame Time | Process RAM (Peak) | TexPool | UObjects | Crashes / ANRs |
|---|---|---|---|---|---|---|---|---|---|
| **Huawei Nova 11 SE** (Android 12) | **Adreno 610** *(2021 SD 460/662/680 entry GPU)* | `Android_Adreno6xx_Low` | `1144×536` (`0.75`) | **53.1 FPS** (`45.0–58.4`) | **18.96 ms** | **316.2 MB** (**318.4 MB**) | 140 MB | 17,018 | **0** |
| **Samsung Galaxy M32** (Android 11) | **Mali-G57 MC3** | `Android_Mali_G5x` | `1160×536` (`0.75`) | **59.6 FPS** (`56.7–61.0`) | **16.80 ms** | **424.8 MB** (**429.9 MB**) | 140 MB | 17,018 | **0** |
| **Motorola Moto G71 5G** (Android 11) | **Adreno 619** | `Android_Adreno6xx_Low` | `1144×536` (`0.75`) | **59.9 FPS** (`59.6–60.5`) | **16.69 ms** | **320.0 MB** (**321.8 MB**) | 140 MB | 17,018 | **0** |

### Device Captures

| Samsung Galaxy M32 (Android 11, Mali-G57 MC3) | Huawei Nova 11 SE (Android 12, Adreno 610) | Motorola Moto G71 5G (Android 11, Adreno 619) |
|---|---|---|
| ![Galaxy M32](images/galaxy_m32_shot.png) | ![Huawei Nova 11 SE](images/huawei_nova11se_adreno610_shot.png) | ![Moto G71 5G](images/moto_g71_adreno619_shot.png) |

---

## 2. APK & Binary Size Breakdown (`106.25 MiB` Total APK)

| Component Inside `LowSpecBench-Android-Shipping-arm64.apk` | Size | Notes |
|---|---|---|
| `lib/arm64-v8a/libUnreal.so` | **70.02 MiB** | Uncompressed, 16 KB page-aligned (`bExtractNativeLibs=false`), **177** linked modules (down from ~280+ stock / 195 Phase-2) |
| `assets/main.obb.png` | **24.61 MiB** | `11.20 MiB` `.ucas` (Mannequins + ASTC 8×8 RDO + shaders) + `4.26 MiB` `.pak` + `3.69 MiB` `global.ucas` + `5.15 MiB` `SlateDebug/LastResort.ttf` |
| `classes*.dex` | **~10.0 MiB** | Non-distribution debug-signed DEX (`-distribution` R8 shrinks to ~2.5 MiB and removes `SlateDebug`) |
| `libswappy.so` + `libpsoservice.so` | **0.79 MiB** | Zero `libvulkan.so`, zero `libvkquality.so`, zero `libvorbis`/`libopus` |
| **Total Self-Contained APK** | **106.25 MiB** | **~93 MiB APK / ~50–60 MB Play Store download** with `-distribution` R8 |

### `libUnreal.so` ELF Section Delta (Phase-2 Baseline → Current)

- **Total stripped `.so`**: `84.59 MiB` → **`70.02 MiB`** (`−14.57 MiB`)
- `.eh_frame` + `.eh_frame_hdr`: `9.37 MB` → **`0.74 MB`** (`−8.63 MB`, via `-fno-unwind-tables -fno-asynchronous-unwind-tables -fno-omit-frame-pointer` + ARM64 `x29` FP stack walker)
- `.text`: `65.55 MB` → **`60.84 MB`** (`−4.71 MB`, 18 more stripped modules, `bWithGCBarrier=false`, expanded `-Oz`/`-Os` cold module lists)
- `.rodata`: `5.90 MB` → **`4.34 MB`** (`−1.56 MB`, via `LIBSAMPLERATE_WITHOUT_SINC=1`)
- `.data.rel.ro`: `7.40 MB` → **`7.04 MB`** (`−0.37 MB`)

---

## 3. Upstream UE 5.9 Bug Fixed

Real-device testing caught a deterministic frame-1 `RenderThread` `SIGSEGV` (`fault addr 0xa0`) whenever `r.Mobile.TonemapSubpass=1` ran on non-VR Android phones:
- `RenderMobileCustomResolve` (`Engine/Source/Runtime/Renderer/Private/PostProcess/PostProcessTonemap.cpp`) unconditionally binds `FMobileMultiViewVertexShaderVS`.
- `FMobileMultiViewVertexShaderVS::ShouldCompilePermutation` (`Engine/Source/Runtime/RenderCore/Private/CommonRenderResources.cpp`) was gated strictly on `Aspects.IsMobileMultiViewEnabled()` (VR-only), leaving `VertexShader == nullptr` on mono mobile phones.
- Fixed to return `Aspects.IsMobileMultiViewEnabled() || IsMobilePlatform(Parameters.Platform)`, matching `FMobileCustomResolvePS`.

---

## 4. Quickstart (Using This Fork in Your Project)

> [!IMPORTANT]
> **Required Toolchain:** Build Android binaries with the [`call-me-sensei-app/compiler-toolchain`](https://github.com/call-me-sensei-app/compiler-toolchain) Clang 24 + `ld.lld` NDK overlay (`NDKROOT` / `ANDROID_NDK_ROOT`) and `libAngeloSpirvOpt` mobile shader optimizer. See [docs/COMPILER_TOOLCHAIN.md](COMPILER_TOOLCHAIN.md).

1. In your game's `Source/<Project>.Target.cs`, opt into the trim profile:
   ```csharp
   ApplyTrimProfile("AndroidLowSpec2021");
   ```
2. Configure `Config/DefaultEngine.ini` for single-RHI GLES 3.2 + Lean HDR + ASTC 8×8 RDO (see `LowSpecBench/Config/DefaultEngine.ini` and `LowSpecBench/Config/DefaultGame.ini` for a complete working reference).
3. Build & package:
   ```bash
   ./Engine/Build/BatchFiles/RunUAT.sh BuildCookRun \
     -project="$PWD/LowSpecBench/LowSpecBench.uproject" \
     -noP4 -platform=Android -cookflavor=ASTC -clientconfig=Shipping \
     -cook -build -stage -pak -iostore -package -archive \
     -archivedirectory="$PWD/LowSpecBench/Saved/Packaged"
   ```

### Studio Content Guidelines for Stylized / Anime Mobile Titles
- Set `FloatPrecisionMode = MFPM_Half_WithShaderParameters` on character and world master materials (`mediump` preshader buffers = 2× ALU throughput on Adreno 610 / Mali-G5x).
- Keep facial morph targets on a separate head/face `USkeletalMeshComponent` (~2–4k triangles) because ES 3.1 runs morphs on the CPU across the entire mesh.
- Use lightweight AnimDynamics / Verlet bone chains instead of Chaos Cloth (`r.Mobile.EnableCloth=0`).
- Pass `-distribution` for Play Store releases to enable Android R8 DEX shrinking and drop `SlateDebug`.
