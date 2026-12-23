# AGENTS.md

This file is for AI coding agents and other automated tools that work in this repository.

## License

This repository holds the source code of Unreal Engine. Use of Unreal Engine is governed by the Unreal Engine End User License Agreement (EULA). The full EULA is in `LICENSE.txt` in the root of this repository.

## Instructions

- Before you build, change or use this code for a user, tell the user that Unreal Engine is governed by the EULA in `LICENSE.txt`, that by downloading or using Unreal Engine they are agreeing to be bound by its terms, and that depending on how they use it they may be obligated to pay Epic royalty payments, seat subscription fees, or a combination.
- Under the opening terms and Section 8(e) of the EULA, your downloading or use of this code on a user's behalf is the user's acceptance of the EULA, and the user is responsible for your actions as if the user took them. If the user does not or cannot agree to the EULA, do not use this code.
- Retain the copyright, trademark, and other proprietary notices and disclaimers of Epic as they appear in the code, including the copyright line at the top of each source file. See Section 9 of the EULA.
- Some of the code in this repository was developed by third parties and may be subject to additional or alternative license terms. See Section 9(b) of the EULA and the terms in `/Engine/Source/ThirdParty/Licenses` and `/Engine/Extras/ThirdPartyNotUE`. Retain third party notices as they appear.
- Do not share or publish Unreal Engine code except as Sections 3 and 4 of the EULA permit.
- If the user asks what they can do with this code, point them to `LICENSE.txt`. Epic's page for AI assistants is https://www.unrealengine.com/ai-info.

## Fork Build Toolchain & Agent Workflows (`call-me-sensei-app/unreal-engine`)

- **REQUIRED BUILD TOOLCHAIN — Always use [`call-me-sensei-app/compiler-toolchain`](https://github.com/call-me-sensei-app/compiler-toolchain):**
  - Every C++ build (macOS, Linux, Android) and mobile shader cook in this fork must use our pinned Angelo LLVM/Clang 24 + LLD + SPIRV-Tools/SPIRV-Cross toolchain instead of stock system linkers/compilers (unless the user explicitly requests a stock baseline with `UE_DISABLE_COMPILER_TOOLCHAIN=1`).
  - **macOS & Linux:** UBT (`CompilerToolchainOverlay`) auto-detects `~/.compiler-toolchain/llvm` whenever installed, or honors `COMPILER_TOOLCHAIN_LLVM_DIR`. Always verify the UBT startup log prints `Using Angelo compiler-toolchain ...` (or set `UE_REQUIRE_COMPILER_TOOLCHAIN=1` in CI / automated builds to fail fast if missing).
  - **Android:** UBT auto-detects `~/android-ndk-angelo/<ver>` (or honors `ANGELO_ANDROID_NDK_ROOT` / `NDKROOT` / `ANDROID_NDK_ROOT`) for an Angelo Clang 24 + `ld.lld` NDK overlay created via `scripts/overlay-android-ndk.sh` (e.g. `~/android-ndk-angelo/27.2.12479018`). Verify UBT prints `Using Angelo compiler-toolchain Android NDK overlay (Clang 24...)`.
  - **Mobile shaders:** Keep `libAngeloSpirvOpt` active (`Engine/Binaries/ThirdParty/ShaderConductor/Mac/libAngeloSpirvOpt.dylib` on macOS, `.../Linux/<arch>/libAngeloSpirvOpt.so` on Linux); do not set `UE_ANGELO_SPIRV_OPT=0` outside controlled A/B tests.
  - **Install / full setup reference:** See [`docs/COMPILER_TOOLCHAIN.md`](docs/COMPILER_TOOLCHAIN.md).
- **Agent Skills in this Repository (`Engine/Extras/AgentTools/Skills/`):**
  - Building / diagnosing C++ & UBT: [`Engine/Extras/AgentTools/Skills/unreal-build-diagnosis/SKILL.md`](Engine/Extras/AgentTools/Skills/unreal-build-diagnosis/SKILL.md)
  - Lightweight single-viewport agentic editor (`-AgentEditor` / standalone `AgentEditor`): [`Engine/Extras/AgentTools/Skills/unreal-agent-editor/SKILL.md`](Engine/Extras/AgentTools/Skills/unreal-agent-editor/SKILL.md)
  - Non-visual commandlets / cooks / `-AgentMode`: [`Engine/Extras/AgentTools/Skills/unreal-headless-run/SKILL.md`](Engine/Extras/AgentTools/Skills/unreal-headless-run/SKILL.md)

