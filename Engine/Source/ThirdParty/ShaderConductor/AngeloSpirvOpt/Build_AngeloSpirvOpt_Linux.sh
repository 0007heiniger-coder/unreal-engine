#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../../../../.." && pwd)"
SHADERS_PREFIX="${ANGELO_SHADERS_PREFIX:-$HOME/.compiler-toolchain/shaders}"

HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
    x86_64|amd64) TARGET_TRIPLE="x86_64-unknown-linux-gnu" ;;
    aarch64|arm64) TARGET_TRIPLE="aarch64-unknown-linux-gnu" ;;
    *)
        echo "ERROR: Unsupported Linux architecture: $HOST_ARCH" >&2
        exit 1
        ;;
esac

OUT_DIR="$REPO_ROOT/Engine/Binaries/ThirdParty/ShaderConductor/Linux/$TARGET_TRIPLE"
OUT_SO="$OUT_DIR/libAngeloSpirvOpt.so"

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

mkdir -p "$OUT_DIR"
VERSION_SCRIPT="$(mktemp)"
trap 'rm -f "$VERSION_SCRIPT"' EXIT
cat > "$VERSION_SCRIPT" <<'EOF'
{
  global:
    AngeloSpirvOpt_GetVersion;
    AngeloSpirvOpt_Optimize;
    AngeloSpirvOpt_Free;
  local:
    *;
};
EOF

EXTRA_LINK_FLAGS=()
if command -v ld.lld >/dev/null 2>&1 || [[ -x "$(dirname "$CXX_BIN")/ld.lld" ]]; then
    EXTRA_LINK_FLAGS+=(-fuse-ld=lld)
fi

echo "Building $OUT_SO against $SHADERS_PREFIX using $CXX_BIN ..."
"$CXX_BIN" -std=c++17 -O3 -fPIC -fvisibility=hidden -fvisibility-inlines-hidden \
    -ffunction-sections -fdata-sections -shared \
    -I"$SHADERS_PREFIX/include" \
    "$SCRIPT_DIR/AngeloSpirvOpt.cpp" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools-opt.a" \
    "$SHADERS_PREFIX/lib/libSPIRV-Tools.a" \
    "${EXTRA_LINK_FLAGS[@]}" \
    -Wl,--gc-sections \
    -Wl,--exclude-libs,ALL \
    -Wl,-Bsymbolic \
    -Wl,--version-script="$VERSION_SCRIPT" \
    -Wl,-soname,libAngeloSpirvOpt.so \
    -o "$OUT_SO"

if command -v llvm-strip >/dev/null 2>&1; then
    llvm-strip --strip-unneeded "$OUT_SO"
elif command -v strip >/dev/null 2>&1; then
    strip --strip-unneeded "$OUT_SO"
fi
chmod +x "$OUT_SO"
ls -lh "$OUT_SO"
EXPORTED_SYMS="$(nm -D --defined-only "$OUT_SO" | awk '$2 == "T" || $2 == "W" { print $3 }')"
echo "$EXPORTED_SYMS"
EXPORTED_COUNT="$(printf "%s\n" "$EXPORTED_SYMS" | grep -c .)"
if [[ "$EXPORTED_COUNT" -ne 3 ]]; then
    echo "ERROR: Expected exactly 3 exported symbols in $OUT_SO, found $EXPORTED_COUNT" >&2
    exit 1
fi
