---
name: unreal-agent-editor
description: Launch, configure, and drive the lightweight single-viewport -AgentEditor mode in Unreal Engine 5.9 (CLI + live GPU renderer + in-window PIE/SIE + opt-in MCP). Use when a coding agent or developer needs accurate rendered frames, scene inspection/editing, or playable PIE/SIE without loading the full Unreal Editor UI chrome or 300+ unused engine plugins, or when choosing which optional plugins/presets to enable.
---

# Lightweight AgentEditor Mode (`-AgentEditor`)

`-AgentEditor` (or `UE_AGENT_EDITOR=1`) launches Unreal Engine 5.9 with only the **renderer, single chromeless viewport (with in-window PIE/SIE), and JSON-RPC 2.0 CLI (+ optional MCP)** — stripping Slate editor chrome (Content Browser, Details, Outliner, Toolbar, Status Bar, HomeScreen/CEF3), skipping `UBT ValidatePlatforms` / cross-platform target SDKs / UncontrolledChangelists / UnrealTraceServer, throttling idle Edit Mode ticks (`15 Hz`), and disabling ~300 unused default Engine plugins.

**Rule for coding agents:** Start with the lean default and **only enable the exact preset or plugin your task needs.** Disabled plugins are *not* loaded lazily at runtime — if a map/asset needs an Engine plugin that is not listed in `.uproject`, enable only that plugin or preset at launch.

---

## 1. Choosing the Right Mode

| Goal | Recommended launch flags | Typical footprint (Mac arm64, `LowSpecBench`) |
| --- | --- | --- |
| Pure static-mesh / lighting / material render check (no skeletal anims) | `-AgentEditor -AgentEditorPreset=static -RenderOffScreen -NoSound` | **3 plugins**, ~2.1–2.2 GB RSS, ~8–11s warm boot |
| Default scene inspection, actor editing, viewport capture, PIE/SIE | `-AgentEditor -RenderOffScreen -NoSound` | **11 plugins**, ~2.2 GB RSS, ~10–12s warm boot |
| Low-RAM / high-density cloud session (`384 MB` tex pool + lean RT/CSM) | `-AgentEditor -AgentEditorLowMem -RenderOffScreen -NoSound` | Tighter VRAM/tex pool + auto GC trim on map/PIE |
| Interactive agent session with MCP + SceneCapture + FileSystem + Python | `-AgentEditor -RenderOffScreen -NoSound -ModelContextProtocolPort=38921` | **19 plugins**, ~2.2 GB RSS, ~9–10s warm boot |
| Playable local preview window (visible GPU window for human + agent) | `-AgentEditor -ResX=1280 -ResY=720` *(omit `-RenderOffScreen`)* | 1 bare resizable window, full PIE input |
| Standalone trimmed `AgentEditor` binary (auto-enables `-AgentEditor`) | `Engine/Binaries/<Platform>/AgentEditor MyProject.uproject -RenderOffScreen` | Built via `AgentEditor.Target.cs` (no `UnrealEditor` handoff) |
| Remote thin-client WebRTC + HTTP gateway (server GPU -> browser) | `python3 Engine/Extras/AgentTools/AgentEditorServer/agent_editor_gateway.py --binary ... --project ...` | Browser viewer + PIE play + peer-aware idle scaling |
| Blueprint/Material/Interchange MCP tools (`EditorToolset`) | `-AgentEditor -RenderOffScreen -ModelContextProtocolPort=38921 -AgentEditorPreset=full-mcp` | ~61 plugins (+Interchange/Niagara/HairStrands/Modeling) |
| Non-visual commandlet / cook / Python batch with zero rendering | See `unreal-headless-run` (`-AgentMode -nullrhi`) | Fastest when no GPU frames are needed |

---

## 2. Pick-and-Choose Plugin & Subsystem Options

All plugins declared in `<Project>.uproject` (`"Plugins"`) and `<Project>/Plugins/` are **always loaded automatically**. The options below control Engine plugins and editor subsystems:

### Named Presets (`-AgentEditorPreset=<comma-list>`)

Combine freely, e.g. `-AgentEditorPreset=vfx,audio` or `-AgentEditorPreset=static,mcp`:

| Preset | Engine plugins enabled / disabled | Use when your task involves… |
| --- | --- | --- |
| `minimal` *(default)* | `EnhancedInput`, `ACLPlugin`, `AnimationData`, `ExampleDeviceProfileSelector` | General maps, characters/animations, PIE/SIE |
| `static` | Disables `AnimationData` (drops `ControlRig`/`RigVM`/`PythonScriptPlugin`/`GameplayInsights`) | Pure static-mesh / lighting / shader scenes (no `UAnimSequence`) |
| `mcp` | `ModelContextProtocol`, `ToolsetRegistry`, `SceneCaptureToolset`, `FileSystemToolset` | Live HTTP MCP server (`/mcp`) without heavy `EditorToolset` bloat (auto-enabled by `-ModelContextProtocolPort=<N>`) |
| `full-mcp` | `mcp` + `EditorToolset` *(also `-AgentEditorFullMCP`)* | MCP tools that edit Blueprints, Materials, or Interchange assets (~44 extra transitive plugins) |
| `vfx` *(alias `niagara`)* | `Niagara` | Levels containing Niagara particle systems |
| `audio` *(alias `metasound`)* | `Metasound`, `AudioSynesthesia` | MetaSounds or audio analysis (omit `-NoSound` if testing audio output) |
| `python` | `PythonScriptPlugin`, `EditorScriptingUtilities` | Running editor Python scripts without enabling MCP |
| `import` *(alias `interchange`)* | `Interchange`, `InterchangeEditor` | Importing GLTF/FBX/USD/textures via Interchange |
| `sequencer` | `LevelSequenceEditor`, `SequencerScripting`, `MovieRenderPipeline` | Cinematics, Level Sequences, or Movie Render Queue |
| `pcg` | `PCG` | Procedural Content Generation graphs |
| `streaming` *(alias `pixelstreaming`)* | `PixelStreaming2` | WebRTC streaming to remote browser thin clients (auto-enabled by `-PixelStreamingURL=` / `-PixelStreamingIP=`) |
| `modeling` | `ModelingToolsEditorMode`, `MeshModelingToolset` | Procedural/mesh modeling operations |
| `cloth` | `ChaosCloth`, `ChaosClothEditor` | Chaos Cloth simulation assets |
| `gameplay-abilities` *(alias `gas`)* | `GameplayAbilities` | GAS attributes, abilities, and gameplay effects |
| `water` | `Water` | UE Water bodies / rivers / oceans |

### Fine-Grained CLI & INI Flags

| Flag / INI Key | Effect |
| --- | --- |
| `-AgentEditorPlugins=Foo,Bar` | Enable specific `.uplugin` names on top of the allowlist/presets |
| `-AgentEditorDisablePlugins=Foo,Bar` | Explicitly exclude specific `.uplugin` names (even from the default core allowlist) |
| `-AgentEditorAllPlugins` | Disable plugin culling and load all 300+ default Engine plugins (keeps chromeless single-viewport UI) |
| `-AgentEditorIncludeTestModules` | Also load `*Tests` modules inside enabled plugins (skipped by default) |
| `-AgentEditorAllTargetPlatforms` | Load all cross-platform TargetPlatform/ShaderFormat modules and allow `UBT ValidatePlatforms` (host-only by default) |
| `-AgentEditorEnableTrace` | Re-enable `UnrealTraceServer` / trace auto-start (disabled by default) |
| `-AgentEditorIdleHz=<N>` | Set idle Edit Mode tick cap in Hz (default `15`; `0` disables throttling; CVar `AgentEditor.IdleTickRate`) |
| `-AgentEditorLowMem` | Apply tight VRAM/texture/render-target/shadow pool caps (`384 MB` tex pool, `128 MB` RT pool min, CVar `AgentEditor.LowMem`) |
| `-AgentEditorTexturePoolMB=<N>` | Cap `r.Streaming.PoolSize` to `<N>` MB (CVar `AgentEditor.TexturePoolSizeMB`) |
| `-AgentEditorNoTrimMemory` | Disable automatic GC + allocator trim on `stop_pie` and `load_map` |
| `-ResX=<W> -ResY=<H>` | Exact single-viewport size (defaults to `1280x720`) |
| `-RenderOffScreen` | Headless GPU render target without popping up an OS window |

### Project-Level Persistent Config (`Config/DefaultEngine.ini`)

If a project always relies on specific default-enabled Engine plugins without listing them in `.uproject`, configure them once:

```ini
[AgentEditor.Plugins]
+EnablePresets=vfx
+EnablePlugins=Niagara
+DisablePlugins=AnimationData
```

Or for dedicated compiled builds (Phase 2/3 trimmed editor binaries), opt in from `<Project>Editor.Target.cs`:

```csharp
ApplyTrimProfile("AgentEditor");
```

See `Engine/Config/TrimProfiles/AgentEditor.json`.

---

## 3. Driving `-AgentEditor` via JSON-RPC 2.0 CLI

### Interactive Mode (stdin/stdout)

```bash
Engine/Binaries/Mac/UnrealEditor /abs/path/MyProject.uproject \
  -AgentEditor -RenderOffScreen -NoSound \
  -AgentEditorCLI -AgentEditorResponsePrefix=AGENT_RPC: \
  -ResX=960 -ResY=540
```

- Wait for the startup notification line: `AGENT_RPC:{"jsonrpc":"2.0","method":"agent/ready","params":{...}}`.
- Send one JSON-RPC 2.0 request per line on stdin; read the matching `"id"` line prefixed with `AGENT_RPC:`.
- Optional flags:
  - `-AgentEditorOut=/path/out.jsonl` — mirror every JSON-RPC message to a clean JSONL file.
  - `-AgentEditorQuitOnEof` — exit cleanly when stdin closes.

### Batch Script Mode (non-interactive)

```bash
Engine/Binaries/Mac/UnrealEditor /abs/path/MyProject.uproject \
  -AgentEditor -RenderOffScreen -NoSound \
  -AgentEditorScript=/path/commands.jsonl \
  -AgentEditorOut=/path/results.jsonl \
  -ResX=960 -ResY=540
```

Executes each JSON-RPC line sequentially (ignoring blank lines and `#` / `//` comments) and exits automatically after the last command completes.

### Available JSON-RPC 2.0 Methods

| Method | Key params | Description |
| --- | --- | --- |
| `ping` | `{}` | Liveness check + `uptime_sec` |
| `status` | `{}` | Project, map, mode (`edit`/`pie`/`sie`), viewport size, plugin count, tick cap, memory, MCP port |
| `list_plugins` | `{}` | Sorted list of currently enabled plugins + all valid `-AgentEditorPreset=` names |
| `load_map` | `{"path": "/Game/Maps/Main"}` | Load a level in Edit Mode (must not be in PIE) |
| `save_map` | `{}` | Save the current level |
| `get_camera` | `{}` | Get `[x,y,z]`, `[pitch,yaw,roll]`, `fov` |
| `set_camera` | `{"location":[x,y,z], "rotation":[p,y,r], "fov":65}` | Move viewport camera and queue settle frames |
| `set_view_mode` | `{"mode":"lit"|"unlit"|"wireframe"|"detail_lighting"|"lighting_only"|"shader_complexity"|"visualize_buffer", "buffer":"BaseColor"|"Roughness"|"Metallic"|"WorldNormal"|"SceneDepth"|..., "game_view":bool, "grid":bool}` | Configure viewport rendering mode, G-buffer visualization, & overlays |
| `set_realtime` | `{"enabled": true|false}` | Toggle continuous viewport rendering |
| `capture` | `{"path":"/abs/frame.png", "settle_frames":4, "buffer":"BaseColor"}` | Capture exact viewport backbuffer (or one-shot G-buffer visualization) to PNG and return dimensions, byte size, and `non_black_ratio` |
| `list_actors` | `{"limit": 100, "class": "..."}` | List actors in active world (Edit or PIE) |
| `spawn_actor` | `{"class":"StaticMeshActor", "mesh":"/Engine/BasicShapes/Cube.Cube", "location":[...], "rotation":[...], "scale":[...], "label":"MyCube"}` | Spawn actor in active world |
| `set_actor_transform` | `{"name":"MyCube", "location":[...], "rotation":[...], "scale":[...]}` | Move/rotate/scale actor by name or label |
| `get_actor_properties` | `{"name":"MyCube", "component":"", "filter":"", "limit":100}` | Inspect reflected UPROPERTY values on an actor or component |
| `set_actor_property` | `{"name":"MyCube", "component":"", "property":"bHidden", "value":"True"}` | Modify any reflected UPROPERTY via `ImportText_Direct` + `PostEditChangeProperty` |
| `destroy_actor` | `{"name":"MyCube"}` | Destroy actor by name or label |
| `start_pie` | `{"simulate": false, "settle_frames": 8}` | Start in-window PIE (`simulate: false`) or SIE (`simulate: true`) |
| `stop_pie` | `{}` | End PIE/SIE, restore Edit Mode camera, and trim memory |
| `send_key` | `{"key":"W"|"SpaceBar"|..., "action":"press"|"down"|"up", "hold_frames":6}` | Inject keyboard/button input into active PIE or Edit viewport |
| `send_mouse` | `{"action":"move"|"down"|"up"|"click"|"wheel", "x":480, "y":270, "dx":10, "dy":0, "button":"left"}` | Inject mouse position, look delta (`MouseX`/`MouseY`), clicks, or wheel |
| `send_axis` | `{"key":"Gamepad_LeftY"|"MouseX", "value":1.0, "frames":10}` | Hold an analog input axis for N frames, then release to 0 |
| `trim_memory` | `{"flush_rendering": true}` | Trigger GC + render/streaming/allocator trim and report `before_mb`/`after_mb`/`freed_mb` |
| `wait_frames` | `{"frames": 10}` | Advance N rendered frames before replying |
| `exec` | `{"command": "r.ScreenPercentage"}` | Run an Unreal console command and capture output |
| `quit` | `{}` | Graceful clean shutdown (exit code `0`) |

---

## 4. Troubleshooting Missing Plugins

If a log reports missing classes or packages such as:
- `Failed to find script package '/Script/Niagara'` -> add `-AgentEditorPreset=vfx` (or `-AgentEditorPlugins=Niagara`)
- `Failed to find script package '/Script/AnimationData'` -> remove `static` preset / keep `AnimationData` enabled
- `Failed to find script package '/Script/<PluginModule>'` -> pass `-AgentEditorPlugins=<PluginName>` (or add it to `.uproject` `"Plugins"`)
- Unsure what's currently loaded -> call `list_plugins` over CLI or check `LogPluginManager: Mounting Engine plugin` in the log.

---

## 5. Building Fast with `call-me-sensei-app/compiler-toolchain`

UBT integrates our custom LLVM/Clang 24 + LLD toolchain (`https://github.com/call-me-sensei-app/compiler-toolchain`) via `CompilerToolchainOverlay`:

```bash
# Either source ~/.compiler-toolchain/env.sh, or point directly at the LLVM build dir:
export COMPILER_TOOLCHAIN_LLVM_DIR="$HOME/.compiler-toolchain/llvm"
Engine/Build/BatchFiles/Mac/Build.sh MyProjectEditor Mac Development -Project=/abs/path/MyProject.uproject
```

- **macOS:** automatically routes Development/Debug linking through Angelo `ld64.lld` (`--ld-path=...`; Shipping keeps Apple `ld` unless `UE_MAC_FORCE_LLD=1`; opt out with `UE_MAC_USE_SYSTEM_LD=1` or `UE_DISABLE_COMPILER_TOOLCHAIN=1`).
- **Linux:** automatically overlays Angelo Clang 24 + `ld.lld` while preserving the `LINUX_MULTIARCH_ROOT` glibc/`libc++` sysroot.

---

## 6. Standalone Trimmed `AgentEditor` Binary & Server-Side Hosting

- **Build standalone `AgentEditor` binary:**
  ```bash
  COMPILER_TOOLCHAIN_LLVM_DIR="$HOME/.compiler-toolchain/llvm" \
    Engine/Build/BatchFiles/Mac/Build.sh AgentEditor Mac Development
  ```
  Produces `Engine/Binaries/Mac/AgentEditor` (auto-enables `-AgentEditor` without extra flags and never hands off to `UnrealEditor`). For headless Linux GPU containers, run `Engine/Extras/AgentTools/AgentEditorServer/build_linux_agent_editor.sh` (enables `UE_AGENT_EDITOR_UNIQUE_BUILD=1` + `ApplyTrimProfile("AgentEditor")` + Angelo Clang 24 + `ld.lld`).
- **Server-side Gateway + Thin-Client Web Viewer** (`Engine/Extras/AgentTools/AgentEditorServer/`):
  - `agent_editor_gateway.py`: authenticated HTTP gateway (`/healthz`, `/readyz`, `/api/status`, `/api/frame.png`, `POST /api/rpc`) serving `web/index.html` (live viewport + Play/Simulate/Stop + ViewMode/G-buffer switcher + keyboard/mouse play forwarding + interactive JSON-RPC console).
  - **Peer-aware `PixelStreaming2` scaling:** when launched with `-AgentEditorPixelStreaming` / `-PixelStreamingURL=ws://...`, `PixelStreaming2Editor` streams the composited single viewport across Edit Mode & PIE and reports active WebRTC peer count to `FAgentEditorHost` — waking continuous rendering when `peers > 0` and dropping back to idle on-demand `15 Hz` ticks when `peers == 0`.
  - `Dockerfile`: non-root Ubuntu 24.04 Vulkan GPU container mounting read-only `/engine`, CoW `/project`, and shared Zen DDC `/ddc`.
