#!/usr/bin/env bash
# Build the trimmed Linux AgentEditor binary using call-me-sensei-app/compiler-toolchain
# (Angelo Clang 24 + ld.lld overlay on top of UE 5.9's LINUX_MULTIARCH_ROOT glibc sysroot).
#
# Usage:
#   export LINUX_MULTIARCH_ROOT=/path/to/v25_clang-20.1.8-rockylinux8
#   export COMPILER_TOOLCHAIN_LLVM_DIR="$HOME/.compiler-toolchain/llvm"
#   ./Engine/Extras/AgentTools/AgentEditorServer/build_linux_agent_editor.sh [Development|Shipping] [Linux|LinuxArm64]

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENGINE_ROOT="$(cd "$SCRIPT_DIR/../../../.." && pwd)"

CONFIG="${1:-Development}"
PLATFORM="${2:-Linux}"

if [[ -z "${COMPILER_TOOLCHAIN_LLVM_DIR:-}" && -d "$HOME/.compiler-toolchain/llvm/bin" ]]; then
    export COMPILER_TOOLCHAIN_LLVM_DIR="$HOME/.compiler-toolchain/llvm"
fi

# Full compile-time trimming via Engine/Config/TrimProfiles/AgentEditor.json (strips CEF3,
# ChaosVD, RewindDebugger, PerfCounters, IoStoreOnDemand, GameplayDebugger, test modules,
# and ~300 unused default Engine plugins).
export UE_AGENT_EDITOR_UNIQUE_BUILD="${UE_AGENT_EDITOR_UNIQUE_BUILD:-1}"

echo "Building AgentEditor ($PLATFORM $CONFIG)..."
echo "  ENGINE_ROOT                 = $ENGINE_ROOT"
echo "  UE_AGENT_EDITOR_UNIQUE_BUILD= $UE_AGENT_EDITOR_UNIQUE_BUILD"
echo "  COMPILER_TOOLCHAIN_LLVM_DIR = ${COMPILER_TOOLCHAIN_LLVM_DIR:-<stock>}"
echo "  LINUX_MULTIARCH_ROOT        = ${LINUX_MULTIARCH_ROOT:-<host/unset>}"

HOST_OS="$(uname -s)"
if [[ "$HOST_OS" == "Darwin" ]]; then
    BUILD_SH="$ENGINE_ROOT/Engine/Build/BatchFiles/Mac/Build.sh"
else
    BUILD_SH="$ENGINE_ROOT/Engine/Build/BatchFiles/Linux/Build.sh"
fi

"$BUILD_SH" AgentEditor "$PLATFORM" "$CONFIG" -WaitMutex -NoHotReload

echo "Built trimmed AgentEditor binary under: $ENGINE_ROOT/Engine/Binaries/$PLATFORM/"
