# UnrealNanoWeb — Modular `< 1 MB` Wasm32 WebGPU / WebGL2 Runtime & UE 5.9 Tree-Growing Compiler

`UnrealNanoWeb` is the ultra-lightweight **Tier 1 (Track B)** companion to UE 5.9's shaken full C++ Wasm runtime (**Tier 2 / Track A**, `AutoWebMinimal.json` / `WebLowSpecAndroid`).

While monolithic UE 5.9 C++ (`Core` + `CoreUObject` + `RenderCore` + `RHI` + `WebGPURHI`) starts around `75.34 MiB` raw (`37.68 MiB` raw / `8.31 MiB` Br-11 after Track A shaking), **`UnrealNanoWeb`** starts from a **`~15 KB` Brotli-11** bare PBR seed and **grows only the branches your `.uproject` actually uses**, hitting the **hardware floor (`< 1 MB` uncompressed, `~15–30 KB` Brotli-11 engine code)** for mobile browsers and **in-app Android 10/11/12+ System WebViews** (Adreno 610 / Mali-G57 / Adreno 619, 2–4 GB RAM) with:

- **Zero pthreads, zero COOP/COEP, zero SharedArrayBuffer, zero WasmFS, zero Memory64**
- **WebGPU default with automatic WebGL2 (OpenGL ES 3.0) fallback** — runs native WebGPU (4x MSAA through 1440p SDR / auto-drops to 1x above 1.2M px in HDR Bloom and 4.0M px in SDR for VRAM safety, pre-canvas async WGSL + pipeline validation, `ue59contextlost` canvas event on unexpected device loss, zero-copy straight-alpha DOM/video upload, GPU mipmap generation, batched dynamic uniform ring) on modern browsers/WebViews and seamlessly falls back to WebGL2 on older Android 10/11/12+ / Huawei HMS WebViews
- **Strict per-game modularity (`0 B` when unused):**
  - **General-Purpose 3D Scene Core (`Tier1Runtime: "scene"`, `Runtime/core/ue59_scene_core.cpp` + `Runtime/core/ue59_scene_wgpu_backend.inl` + `Runtime/js/ue59_wgpu_library.js` + `Runtime/include/ue59_scene_abi.h` ABI v2 → `ue59_scene_core.{wasm,so,dylib,a}`):**
    - `WebBackend: "auto"` *(default — WebGPU first + automatic WebGL2 fallback in one binary)*: `68.4–102.0 KB` raw / `25.3–32.5 KB` Br-11 `.wasm` (+ `41.4–46.1 KB` raw / `12.1–13.0 KB` Br-11 `.js`)
    - `WebBackend: "webgpu"` *(WebGPU-only)*: `36.5–64.2 KB` raw / `14.9–23.3 KB` Br-11 `.wasm` (+ `30.8–34.6 KB` raw / `8.5–9.2 KB` Br-11 `.js`)
    - `WebBackend: "webgl2"` *(WebGL2-only)*: `50.3–67.1 KB` raw / `21.1–25.8 KB` Br-11 `.wasm` (+ `15.4–17.2 KB` raw / `5.6–6.1 KB` Br-11 `.js`)
    - Native Android ARM64 `.so`: `44.5–63.9 KB` (zero WebGPU overhead). Game-agnostic instanced WebGPU / WebGL2 / GLES 3.0 / OpenGL 3.3 Core forward 3D renderer with dynamically growable mesh/texture/material/instance/VFX/skinning tables (zero arbitrary caps), 16-bit & 32-bit index buffers, optional normal/metallic-roughness-AO/emissive PBR maps, perspective & orthographic cameras, transparent canvas clear, fog, back-to-front translucent sorting, cel outlines, stylized water, and all 7 `#ifdef UE59_FEAT_*` Tree-Growing gates (`SHADOWS`, `BLOOM`, `MOTES`, `EMBED_BRIDGE`, `SKINNING`, `PLANAR_REFL`, `LOD`) + reusable zero-dep TypeScript kit (`Runtime/js/ue59_scene_kit.ts`, `Runtime/js/ue59_glb_loader.ts`), native Android `SceneBridge` `.aar` packaging (`NativeHost/Android/build_native_apk.sh`), and live macOS GPU conformance harness (`NativeHost/Mac/ue59_scene_mac_smoke.mm`).
  - **AAA UE 5.9 Character PBR Showcase Core (`Tier1Runtime: "pbr"`, `Showcase/UE59StudioPBR/ue59_pbr_core.cpp` → `ue59_core.wasm`, `~36–51 KB` raw / `~15–20 KB` Br-11):** Specialized 2-character (Quinn/Manny) turntable showcase with `RGBA16F` HDR, 5-mip GGX IBL, 16-tap Poisson PCF shadows, 96-bone GPU skinning + SLERP, wet planar reflections, Dual-Kawase Karis bloom, Hill ACES Filmic, FXAA, and `UnrealEmbed` bridge — each `#ifdef UE59_FEAT_*` gated!
  - **Legacy Minimal Core (`Runtime/core/nano_core.cpp` → `nano_core.wasm`, `~42 KB` raw / `~18 KB` Br):** Lightweight stylized showcase core used by `Tools/nano_compile.py`.
  - **Zero-Import `-nostdlib` Wasm32 Side-Modules (`0 B` when omitted):**
    - `nano_physics.wasm` (`~2.5 KB` raw / `~1.4 KB` Br): Chaos-Lite rigid-body integration, gravity & ground collision
    - `nano_particles.wasm` (`~2.0 KB` raw / `~1.1 KB` Br): Niagara-Lite GPU particle emitter & VFX simulation
    - `nano_net.wasm` + `nano_net_transport.js` (`~1.5 KB` raw / `~0.85 KB` Br): Bidirectional binary delta replication (`9`-byte header + `11`-byte actor records) + WebSocket transport (**`0 B` in offline builds; Android APK needs zero `INTERNET` permission!**)
    - `nano_audio.wasm` (`~0.8 KB` raw / `~0.5 KB` Br): Spatial procedural WebAudio synth (**`0 B` when host app owns audio**)
    - `nano_spring.wasm` (`~2.3 KB` raw / `~1.3 KB` Br): Secondary cloth / spring-chain motion

## Automatic Build-Time Tree-Growing & Tree-Shaking (Recommended — Zero Manual Flags)

Point [`Tools/ue59_auto_tree_shake.py`](Tools/ue59_auto_tree_shake.py) at any `.uproject` and it statically proves which core render passes and zero-import Wasm32 side-modules the game uses — classifying `TIER_1_NANO_GROWN` (`< 1 MB`) vs `TIER_2_FULL_UE_SHAKEN` (full UE C++ via `<Project>/Config/TrimProfiles/AutoWebMinimal.json`). Full developer control (`ForceInclude`, `ForceStrip`, `Mode: standalone | shared-core | off`, `StrictRuntimeChecks`) lives in `<Project>/Config/WebTreeShake.json`. See [`docs/WEB_AUTO_TREE_SHAKING.md`](../../docs/WEB_AUTO_TREE_SHAKING.md) and [`Engine/Platforms/Wasm/Skills/web-auto-tree-shake/SKILL.md`](../../Engine/Platforms/Wasm/Skills/web-auto-tree-shake/SKILL.md).

```bash
# 1. Inspect detected capabilities, provenance & Tier 1 vs Tier 2 classification (< 0.3 s):
python3 Extras/UnrealNanoWeb/Tools/ue59_auto_tree_shake.py LowSpecBench/LowSpecBench.uproject --analyze-only

# 2. Grow bare-minimum single-game Tier 1 bundle (grows only needed #ifdefs + side-modules + AndroidManifest):
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Extras/UnrealNanoWeb/Tools/ue59_auto_tree_shake.py LowSpecBench/LowSpecBench.uproject \
  --out LowSpecBench/Saved/NanoWeb/auto_lowspecbench

# 3. Build the AAA UE 5.9 Studio PBR Showcase (real SKM_Quinn_Simple + SKM_Manny_Simple + 1K PBR + MoCap):
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Extras/UnrealNanoWeb/Showcase/UE59StudioPBR/build_ue59_pbr.py \
  --raw-export LowSpecBench/Saved/NanoWeb/ue59_raw_export \
  --uproject LowSpecBench/LowSpecBench.uproject \
  --out LowSpecBench/Saved/NanoWeb/dist_ue59_pbr_auto

# 4. Package into a signed Android WebView APK (auto-consumes <dist>/AndroidManifest.xml — 0 permissions when offline!):
Extras/UnrealNanoWeb/Showcase/UE59StudioPBR/AndroidHost/build_apk.sh \
  LowSpecBench/Saved/NanoWeb/dist_ue59_pbr_auto \
  LowSpecBench/Saved/NanoWeb/ue59_pbr_auto.apk

# 5. Native Tier 1 builds (EXACT same C++20 engine compiled natively via Angelo Clang 24 + LLD!):
python3 Engine/Extras/AgentTools/ue59_auto_trim.py LowSpecBench/LowSpecBench.uproject \
  --target android --out LowSpecBench/Saved/NanoWeb/auto_android
Extras/UnrealNanoWeb/NativeHost/Android/build_native_apk.sh \
  LowSpecBench/Saved/NanoWeb/auto_android LowSpecBench/Saved/NanoWeb/UnrealNano.aar

python3 Engine/Extras/AgentTools/ue59_auto_trim.py LowSpecBench/LowSpecBench.uproject \
  --target macos --out LowSpecBench/Saved/NanoWeb/auto_macos

# 6. Multi-game super-app / CDN mode (shared cached ue59_core.wasm + per-game grown side-modules):
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Engine/Extras/AgentTools/ue59_auto_trim.py LowSpecBench/LowSpecBench.uproject \
  --mode shared-core --out LowSpecBench/Saved/NanoWeb/auto_shared

# 7. CI combinatorial #ifdef verification (Wasm across auto/webgpu/webgl2, Android ARM64, macOS ARM64, iOS ARM64):
python3 Engine/Extras/AgentTools/ue59_auto_trim.py --verify-matrix --target android --runtime all
python3 Engine/Extras/AgentTools/ue59_auto_trim.py --verify-matrix --target macos --runtime all
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Engine/Extras/AgentTools/ue59_auto_trim.py --verify-matrix --target wasm --runtime all --web-backend all
```

## Legacy Manual Presets (`nano_core.wasm`)

```bash
# Bare-minimum offline build (core only — 0 bytes physics, particles, net, audio)
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Extras/UnrealNanoWeb/Tools/nano_compile.py \
  --preset minimal-offline \
  --out LowSpecBench/Saved/NanoWeb/dist_minimal_offline

# Offline action build (core + Chaos-Lite physics + Niagara-Lite VFX — STILL 0 bytes net!)
WASM_EMSDK_ROOT=/path/to/emsdk-6.0.10 \
  python3 Extras/UnrealNanoWeb/Tools/nano_compile.py \
  --preset action-offline \
  --out LowSpecBench/Saved/NanoWeb/dist_action_offline

# Pack legacy nano_core bundle into a signed offline Android WebView APK
Extras/UnrealNanoWeb/AndroidHost/build_apk.sh \
  LowSpecBench/Saved/NanoWeb/dist_action_offline \
  LowSpecBench/Saved/NanoWeb/unreal_nanoweb_action_offline.apk
```
