# Low-Spec PC & Full-UI Lite Editor (`LowSpecEditor` / `-LiteEditor`)

This fork automatically optimizes the **full Unreal Editor UI** (Level Editor, Content Browser, Details, Outliner, Blueprint/Material Editors, PIE/SIE) to run smoothly on low-spec PCs and laptops—such as **8–16 GB unified-memory laptops with integrated GPUs** (e.g., Intel Core Ultra 5 125H / Intel Arc 7-Xe, Intel Iris Xe/UHD, AMD Radeon 780M/680M/Vega, 8–16 GB Apple Silicon) and **4–6 GB discrete GPUs**—without forcing users to downgrade to DX11 or give up the full editor UI.

> **100% visual parity by default.** All automatic optimizations preserve full rendering quality and authoring features. Opt-in quality reductions (`-LiteEditorLowQuality`) and extended plugin trimming (`-LiteEditor`) are cleanly separated.

---

## Two Tiers

| Tier | How It Activates | What Changes |
| --- | --- | --- |
| **Automatic Low-Spec Adaptation** *(100% full UI + 100% visual parity + all authoring tools)* | Automatically on desktop interactive editor launches (**pre-RHI** when **RAM ≤ 16 GB**; **post-RHI** GPU/VRAM budgets on **Windows/Linux integrated GPUs ≤ 32 GB RAM** or **≤ 6 GB discrete GPUs**; forceable via `-LowSpecEditor` / `UE_LOW_SPEC_EDITOR=1`; opt out with `-NoLowSpecEditor` / `UE_LOW_SPEC_EDITOR=0`; suppressed on commandlets, `-game`, `-server`, `-unattended` CI, `-MoviePipelineConfig`, and `-AgentEditor`) | **Pre-RHI (≤16 GB / explicit):** pure telemetry/Insights/wrong-OS plugin trimming, skips `UnrealTraceServer` (`-notraceserver -traceautostart=0 -tracetailmb=0`) & startup `UBT ValidatePlatforms` (when AutoSDK is off), lazy-loads CEF3 `WebBrowser` on first use, caps `UndoBufferSize` (`64`/`128 MB`), debounces Material Editor live-preview compiles (`350 ms`), caps DDC `FMemoryCacheStore`, caps `ShaderCompileWorker` RAM (`r.ShaderCompiler.MemoryLimit` + `MEMORY_PRIORITY_LOW` + battery/non-blocking EcoQoS), and caps UBT ≤16 GB C++ compile actions. **Post-RHI (UMA / ≤6 GB VRAM / `-LiteEditor`):** D3D12 UMA reservation cap + safe background eviction, on-demand VSM/Lumen/Nanite/VT pools, non-destructive High-DPI viewport guardrail (crisp native Slate UI, ≤1080p 3D viewport), Content Browser thumbnail pool scaling (`512`/`1024`), Edit Mode FPS cap & idle throttling (preserving stock 3 Hz background throttle), state-transition viewport pausing (unblocking `Slate.AllowSlateToSleep=1`), and safe transition/OS-pressure memory trimming. |
| **Explicit Full-UI `-LiteEditor`** *(maximum full-UI RAM/boot diet)* | `-LiteEditor`, `UE_LITE_EDITOR=1`, or launching a `LiteEditor` executable | Everything above **plus** trims Engine plugins down to **~94–98 mounted plugins (~213–222 loaded modules)** (disabling `Fab`/`Bridge` CEF3, experimental AI/toolsets, enterprise/film importers, `Cascade`/`ImgMedia`/`Takes`/`TmvMedia`, `ChaosEditor`/`UVEditor`/`Paper2D`/`Online*`, unused mobile/VCS/IDE suites, and binary-safe transitive pruning of `RewindDebugger*`/`SlateIM`/`DebugDraw`/`UdpMessaging`/`ChaosCachingEditor`/unused TEDS modules — preserving 100% of `.uproject` plugins and core authoring tools), restricts TargetPlatforms to the **host platform only** by default (opt-in via `-LiteEditorPreset=mobile`, `-LiteEditorAllPreviewPlatforms`, or `-LiteEditorTargetPlatforms=`), and defers startup `UncontrolledChangelists` scans. |

---

## What Was Fixed & Optimized

1. **D3D12 UMA Shared-Memory Reservation Fix & Vulkan VRAM Detection (`WindowsD3D12Device.cpp`, `D3D12Adapter.cpp`, `VulkanRHI.cpp`):**
   - Stock UE 5.9 D3D12 reserves ~90% of WDDM's shared budget (~7.2 GB on a 16 GB laptop) on UMA iGPUs, and VulkanRHI leaves `GRHIGlobals.GpuInfo.DedicatedVideoMemory` at `0`.
   - Strictly gated to interactive LowSpec Editor sessions (`GIsEditor && !IsRunningCommandlet() && UE::LowSpecEditor::IsEnabled()`), our fork caps DXGI `SetVideoMemoryReservation` (`1536 MB` on ≤8 GB, `3072 MB` on ≤16 GB, `6144 MB` on ≤32 GB, overridable via `r.D3D12.UMABudgetCapMB` or `-D3D12NoUMABudgetCap`) without artificially choking per-frame residency, and enables automatic background eviction **only** when all visible top-level Editor windows are minimized (never churning unfocused MRQ/PIE/commandlet renders). On Vulkan/Linux, sums `VK_MEMORY_HEAP_DEVICE_LOCAL_BIT` heaps (excluding `<=256 MB` BAR heaps) into `DedicatedVideoMemory` so `<=6 GB` discrete GPUs auto-detect accurately.
2. **100%-Parity Dynamic On-Demand GPU & VT Pools (`LowSpecEditor.cpp`, `LaunchEngineLoop.cpp`):**
   - Separates RAM-only budgets (`IsLowRAM()`) from GPU/VRAM budgets (`IsIntegratedOrLowVRAM() || IsLiteMode()`) so 16 GB desktops with 8–12 GB discrete GPUs don't lose VRAM headroom unnecessarily:
     - Dynamic VSM initial pool (`r.Shadow.Virtual.InitialPhysicalPages=256`; single-slab `StaticSeparate=0` on ≤8 GB or LowQuality, keeping `StaticSeparate=1` on 16 GB for faster iGPU frame times)
     - Dynamic Lumen Surface Cache (`r.LumenScene.SurfaceCache.InitialAtlasSize=1024`) + single-slab Global SDF (`r.AOGlobalDistanceFieldCacheMostlyStaticSeparately=0`)
     - Dynamic Nanite streaming (`r.Nanite.Streaming.InitialStreamingPoolSize=32`, `NumInitialRootPages=256`, `MaxPendingPages=64`) + compact scratch buffers
     - Exact RT sizing (`r.RenderTargetPoolMin=128`, `r.SceneRenderTargetResizeMethod=0`)
     - Virtual Texturing & streaming temp memory (`r.VT.PoolSizeScale=0.5/0.7` with `r.VT.PoolAutoGrow=1`, `r.Streaming.MaxTempMemoryAllowed=16/25`), safe `r.Streaming.PoolSize` cap (`512` / `768` / `1000 MB`, preserving Editor Scalability overrides)
     - `Slate.AllowSlateToSleep=1`, `Slate.SleepBufferPostInput=1.0`, `Slate.MaxFontAtlasPagesBeforeFlush=2/3`.
3. **Memory-Safe `ShaderCompileWorker` & Hybrid CPU Hints (`ShaderCompiler.cpp`, `WindowsPlatformProcess.cpp`):**
   - Configures UE's native `r.ShaderCompiler.MemoryLimit` (`2048 MB` on ≤8 GB, `4096 MB` on ≤16 GB RAM), trims `r.ShaderCompiler.MaxJobCacheMemoryPercent=2`, sets a gentle worker cap (`3` on ≤8 GB, `6` on ≤16 GB) with `12s` TTL, tags SCW with Windows `MEMORY_PRIORITY_LOW` (0% clock penalty; OS trims SCW pages before Editor pages), and applies Windows **EcoQoS** selectively on battery or non-blocking PIE/background compiles.
4. **Non-Destructive High-DPI 2.8K/4K Viewport Guardrail (`EditorPerformanceSettings.cpp`, `EditorProjectSettings.cpp`, `LowSpecEditorHost.cpp`):**
   - Keeps Slate UI, Blueprints, and fonts razor-sharp at native 2.8K/4K while defaulting 3D editor viewports to standard DPI (`r.Editor.Viewport.HighDPI=0`) and ≤1080p (`≤900p` on ≤8 GB RAM) via runtime CVar **without** mutating `UEditorPerformanceSettings` CDO config fields (so `SaveConfig()` never poisons `EditorSettings.ini` and `-NoLowSpecEditor` always restores stock High-DPI cleanly). Respects explicit user preferences saved in `SavedLayer` `EditorSettings.ini`, live Editor Preferences toggles, and `-AllowHighDPIViewport`.
5. **Full-UI Plugin, Lazy CEF3, & Startup Daemon Trimming (`PluginManager.cpp`, `WebBrowserModule.cpp`, `TargetPlatformManagerModule.cpp`, `UncontrolledChangelistsModule.cpp`, `UnrealEdMisc.cpp`):**
   - **Automatic (≤16 GB RAM):** disables ~30–36 pure telemetry, Insights, diagnostic, test, and wrong-OS plugins, skips `UnrealTraceServer` (`-tracetailmb=0`), `BeginPerformanceSurvey`/`TickPerformanceAnalytics`, `*Tests` Engine modules, and startup `UBT ValidatePlatforms` (when AutoSDK is off; explicit single-platform SDK refresh still works), and **lazy-loads CEF3 Chromium** in `WebBrowserModule` until a web tab (`Fab`/`Bridge`/`AIAssistant`) is actually opened.
   - **`-LiteEditor`:** trims mounted Engine plugins from **~302–318** down to **~94–98** (~213–222 loaded modules; verified 0 broken dynamic links across Win/Mac/Linux) while preserving 100% of `.uproject` plugins and full authoring tools.
6. **Content Browser Thumbnail Pool, Undo Buffer Cap, Material Preview Debounce, & DDC Memory Cap (`ThumbnailManager.cpp`, `AssetThumbnail.cpp`, `EditorServer.cpp`, `MaterialEditor.cpp`, `MemoryCacheStore.cpp`):**
   - Scales `SharedThumbnailPool` from `4096` → `512` (≤8 GB) / `1024` (≤16 GB), caps live thumbnail renders to `1/frame`, and evicts idle thumbnails/RTs on `FCoreDelegates::GetMemoryTrimDelegate()`.
   - Caps default `UndoBufferSize` from `256 MB` → `64 MB` (≤8 GB) / `128 MB` (≤16 GB) unless user-customized (`Editor.LowSpec.UndoBufferMB`).
   - Debounces Material Editor live-preview shader recompiles by `350 ms` (`Editor.LowSpec.MaterialPreviewDebounceMs`) while wiring nodes (flushed immediately on Apply/Save).
   - Caps unbounded DDC `FMemoryCacheStore` (`64`/`128 MB`).
7. **Smart Edit Mode Idle Throttling, State-Transition Viewport Pausing, & Safe Memory Trimming (`LowSpecEditorHost.cpp`, `EditorEngine.cpp`):**
   - Clamps Edit Mode FPS downwards only (`45 Hz` on UMA/`-LiteEditor`, `60 Hz` otherwise; **never** caps PIE/VR, **never** overrides lower `t.MaxFPS`, and preserves stock **3 Hz** background throttling via `ShouldThrottleCPUUsage()`).
   - Drops to `15 Hz` after `2.5s` without input and pauses idle viewports after `4.0s` using **state-transition-only** realtime overrides so `Slate.AllowSlateToSleep=1` actually sleeps. Never interrupts Sequencer, Movie Render Pipeline, Stats Display, camera flight/orbit (`WASD`/RMB), Live Coding, or active Persona/Niagara/Material preview tabs while working in that window.
   - Runs guarded deferred `GC + GetMemoryTrimDelegate + GRenderTargetPool.FreeUnusedResources + FlushRenderingCommands + FMemory::Trim(true)` (skipping active undo transactions, async loading, saving, menus, and shutdown) with `60s → 180s → 300s` exponential backoff on OS memory pressure (requiring ≥2s user idle for non-critical low `AvailablePhysical`).
8. **UBT Low-RAM C++ Build Guardrail (`Utils.cs`):**
   - Queries OS physical memory directly on ≤16 GB systems without an explicit `-MaxParallelActions`, reserving 3 GiB OS headroom and enforcing ≥2 GiB per parallel compile action so C++ builds don't OOM/thrash swap.

---

## CLI Flags, Presets, INI, & Console Commands

### Launch Flags
- `-LiteEditor` / `UE_LITE_EDITOR=1` — Enable full-UI Lite Editor mode (maximum plugin & daemon diet).
- `-LowSpecEditor` / `UE_LOW_SPEC_EDITOR=1` — Force LowSpecEditor optimizations on >16 GB machines.
- `-NoLowSpecEditor` / `UE_LOW_SPEC_EDITOR=0` — Disable all automatic LowSpecEditor optimizations.
- `-LiteEditorPreset=<csv>` — Re-enable plugin groups in `-LiteEditor`: `fab`, `mobile` *(also restores Android/iOS TargetPlatforms & `TcpMessaging`)*, `pcg`, `cloth`, `chaos`, `modeling`, `takes`, `cascade`, `2d`, `online`, `metahuman`, `enterprise`, `mcp`, `ai`, `insights`.
- `-LiteEditorPlugins=Foo,Bar` — Keep specific plugins enabled in `-LiteEditor` / `LowSpecEditor`.
- `-LiteEditorDisablePlugins=Foo,Bar` — Disable additional Engine plugins (e.g., `Niagara,ControlRig,LevelSequenceEditor`).
- `-LiteEditorAllPlugins` / `-KeepTelemetryPlugins` — Keep all default Engine plugins while retaining memory/DPI/SCW/idle optimizations.
- `-LiteEditorTargetPlatforms=Android,IOS` / `-LiteEditorAllPreviewPlatforms` / `-AllTargetPlatforms` — Control TargetPlatform discovery (in `-LiteEditor`, defaults to **host platform only**; `-LiteEditorPreset=mobile` or `[LiteEditor.Plugins] +EnablePresets=mobile` automatically includes `Android`/`IOS`).
- `-LiteEditorTexturePoolMB=<N>` / `-LowSpecTexturePoolMB=<N>` — Override texture streaming pool cap.
- `-LiteEditorLowQuality` / `-LowSpecEditorLowQuality` — Opt-in quality reduction (disables VSM, Lumen GI/Reflections/HWRT, Ray Tracing BLAS/TLAS, MegaLights, Distance Field AO, Volumetric Fog/Cloud, HairStrands, SSR/DOF/MotionBlur; caps CSM to `1024`/2 cascades; switches AA to TAA) for ultra-weak iGPUs (Intel UHD / Vega 8). Also toggleable live via `Editor.LowSpec.LowQuality`.
- `-AllowHighDPIViewport` — Keep native High-DPI 3D editor viewport rendering on iGPUs.
- `-NoLazyCEF` — Eagerly load CEF3 Chromium in `WebBrowserModule` at startup instead of deferring until first web tab open.
- `-EnableUncontrolledChangelists` — Re-enable startup UncontrolledChangelists scan in `-LiteEditor` (or set `Editor.LowSpec.EnableUncontrolledChangelists 1` at runtime).
- `-NoLowSpecSCWCap` — Restore stock `ShaderCompileWorker` concurrency.
- `-D3D12NoUMABudgetCap` — Restore stock D3D12 DXGI UMA reservation behavior.
- `-SimulateLowSpecRAMGB=<N>` / `-SimulateIntegratedGPU` — Deterministic testing flags on high-spec dev machines.

### Project Persistent Config (`Config/DefaultEngine.ini`)
```ini
[LiteEditor.Plugins]
+EnablePresets=mobile,pcg
+EnablePlugins=Fab
+DisablePlugins=Niagara
```
*(Comma-separated entries and multiple lines are both supported and applied consistently to both `PluginManager` and `TargetPlatformManagerModule`.)*

### Live Console Commands & CVars
- `Editor.LowSpec.Status` — Print active hardware detection, memory stats, and guardrails.
- `Editor.LowSpec.TrimMemory` — Immediately run `GC + GetMemoryTrimDelegate + FreeUnusedResources + FlushFontCache + FlushRenderingCommands + FMemory::Trim(true)`.
- `Editor.LowSpec.LowQuality` (`0`/`1`), `Editor.LowSpec.MaxEditFPS` (`0` = auto `45`/`60`, `<0` = uncapped), `Editor.LowSpec.IdleTickRate` (`15`), `Editor.LowSpec.IdleDelaySeconds` (`2.5`), `Editor.LowSpec.IdleViewportPauseSeconds` (`4.0`), `Editor.LowSpec.PauseInactivePreviewViewports` (`1`), `Editor.LowSpec.DisableHighDPIViewport` (`1`), `Editor.LowSpec.TrimMemoryOnTransition` (`1`), `Editor.LowSpec.MemoryPressureTrimMB` (`0` = auto `768`/`1536`), `Editor.LowSpec.UndoBufferMB` (`0` = auto `64`/`128`, `<0` = disabled), `Editor.LowSpec.MaterialPreviewDebounceMs` (`350`, `0` = disabled), `Editor.LowSpec.EnableUncontrolledChangelists` (`0`/`1`), `r.D3D12.UMABudgetCapMB` (`0` = auto, `-1` = disable).
