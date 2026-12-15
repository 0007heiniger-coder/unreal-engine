#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../../../.." && pwd)"
SHADERS_PREFIX="${ANGELO_SHADERS_PREFIX:-$HOME/.compiler-toolchain/shaders}"
OUT_DYLIB="$REPO_ROOT/Engine/Binaries/ThirdParty/ShaderConductor/Mac/libAngeloSpirvOpt.dylib"

if [[ ! -f "$SHADERS_PREFIX/lib/libSPIRV-Tools-opt.a" || ! -f "$SHADERS_PREFIX/lib/libSPIRV-Tools.a" ]]; then
    echo "ERROR: Missing SPIRV-Tools static libs under $SHADERS_PREFIX/lib" >&2
    exit 1
fi

echo "Building $OUT_DYLIB against $SHADERS_PREFIX ..."
clang++ -std=c++17 -O3 -fPIC -fvisibility=hidden -dynamiclib \
    -mmacosx-version-min=13.0 \
    -I"$SHADERS_PREFIX/include" \
    "$SCRIPT_DIR/AngeloSpirvOpt.cpp" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools-opt.a" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools.a" \
    -Wl,-install_name,@rpath/libAngeloSpirvOpt.dylib \
    -o "$OUT_DYLIB"

chmod +x "$OUT_DYLIB"
ls -lh "$OUT_DYLIB"
nm -gU "$OUT_DYLIB" | grep AngeloSpirvOpt
