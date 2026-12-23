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

CXX_BIN="${CXX:-}"
if [[ -z "$CXX_BIN" ]]; then
    if [[ -x "$HOME/.compiler-toolchain/llvm/bin/clang++" ]]; then
        CXX_BIN="$HOME/.compiler-toolchain/llvm/bin/clang++"
    else
        CXX_BIN="clang++"
    fi
fi

EXTRA_FLAGS=()
CXX_DIR="$(dirname "$(command -v "$CXX_BIN" 2>/dev/null || echo "$CXX_BIN")")"
if [[ -x "$CXX_DIR/ld64.lld" ]]; then
    EXTRA_FLAGS+=(-fuse-ld=lld "--ld-path=$CXX_DIR/ld64.lld")
    SDK_PATH="$(xcrun --show-sdk-path 2>/dev/null || true)"
    if [[ -n "$SDK_PATH" ]]; then
        EXTRA_FLAGS+=(-isysroot "$SDK_PATH")
    fi
fi

mkdir -p "$(dirname "$OUT_DYLIB")"
echo "Building $OUT_DYLIB against $SHADERS_PREFIX using $CXX_BIN ..."
"$CXX_BIN" -std=c++17 -O3 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden -dynamiclib \
    -mmacosx-version-min=13.0 \
    ${EXTRA_FLAGS[@]+"${EXTRA_FLAGS[@]}"} \
    -I"$SHADERS_PREFIX/include" \
    "$SCRIPT_DIR/AngeloSpirvOpt.cpp" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools-opt.a" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools.a" \
    -Wl,-dead_strip \
    -Wl,-exported_symbol,_AngeloSpirvOpt_GetVersion \
    -Wl,-exported_symbol,_AngeloSpirvOpt_Optimize \
    -Wl,-exported_symbol,_AngeloSpirvOpt_Free \
    -Wl,-mllvm,-enable-ext-tsp-block-placement=1 \
    -Wl,-install_name,@rpath/libAngeloSpirvOpt.dylib \
    -o "$OUT_DYLIB"

strip -x "$OUT_DYLIB"
chmod +x "$OUT_DYLIB"
ls -lh "$OUT_DYLIB"
EXPORTED_SYMS="$(nm -gU "$OUT_DYLIB")"
echo "$EXPORTED_SYMS"
EXPORTED_COUNT="$(printf "%s\n" "$EXPORTED_SYMS" | grep -c .)"
if [[ "$EXPORTED_COUNT" -ne 3 ]]; then
    echo "ERROR: Expected exactly 3 exported symbols in $OUT_DYLIB, found $EXPORTED_COUNT" >&2
    exit 1
fi
