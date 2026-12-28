#!/usr/bin/env bash
# Packages a Tier 1 Tree-Grown iOS UnrealNano bundle into a drop-in Unreal-as-a-Library (UEAL)
# dual-slice XCFramework (`UnrealEngine.xcframework` + `UnrealEngine.podspec`) using Angelo Clang 24 + ld64.lld.
#
# Drop-in compatible with native Swift/Obj-C hosts AND `Extras/UnrealEmbed/expo-unreal-embed`
# (exposes the exact UnrealEngineHost + UnrealEmbedView API, PrivacyInfo.xcprivacy, and module.modulemap!).
#
# Usage:
#   build_native_xcframework.sh <ios_dist_dir> <out_dir> [framework_name] [extra_assets_dir]
set -euo pipefail

DIST_DIR="${1:?Usage: $0 <ios_dist_dir> <out_dir> [framework_name] [extra_assets_dir]}"
OUT_DIR="${2:?Usage: $0 <ios_dist_dir> <out_dir> [framework_name] [extra_assets_dir]}"
FRAMEWORK_NAME="${3:-UnrealEngine}"
EXTRA_ASSETS="${4:-}"

if ! [[ "$FRAMEWORK_NAME" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]]; then
  echo "Invalid framework_name '$FRAMEWORK_NAME' (must match ^[A-Za-z_][A-Za-z0-9_]*$)" >&2
  exit 2
fi

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
NANO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
ENGINE_ROOT="$(cd "$NANO_ROOT/../.." && pwd)"

EMBED_PUBLIC_IOS="$ENGINE_ROOT/Engine/Source/Runtime/UnrealEmbed/Public/IOS"
PRIVACY_MANIFEST="$ENGINE_ROOT/Engine/Build/IOS/Resources/UEMetadata/PrivacyInfo.xcprivacy"
MANIFEST_H="$DIST_DIR/ue59_grown_manifest.h"

[ -f "$MANIFEST_H" ] || { echo "Missing $MANIFEST_H (run ue59_auto_trim.py --target ios first)" >&2; exit 1; }
[ -f "$EMBED_PUBLIC_IOS/UnrealEngineHost.h" ] || { echo "Missing $EMBED_PUBLIC_IOS/UnrealEngineHost.h" >&2; exit 1; }
[ -f "$EMBED_PUBLIC_IOS/UnrealEmbedView.h" ] || { echo "Missing $EMBED_PUBLIC_IOS/UnrealEmbedView.h" >&2; exit 1; }
[ -f "$PRIVACY_MANIFEST" ] || { echo "Missing $PRIVACY_MANIFEST" >&2; exit 1; }

RUNTIME_KIND=""
CORE_ARCHIVE=""
CORE_SRC=""
if [ -f "$DIST_DIR/libue59_scene_core.a" ]; then
  RUNTIME_KIND="scene"
  CORE_ARCHIVE="$DIST_DIR/libue59_scene_core.a"
  CORE_SRC="$NANO_ROOT/Runtime/core/ue59_scene_core.cpp"
elif [ -f "$DIST_DIR/libue59_core.a" ]; then
  RUNTIME_KIND="pbr"
  CORE_ARCHIVE="$DIST_DIR/libue59_core.a"
  CORE_SRC="$NANO_ROOT/Showcase/UE59StudioPBR/ue59_pbr_core.cpp"
else
  echo "Missing $DIST_DIR/libue59_core.a or $DIST_DIR/libue59_scene_core.a" >&2
  exit 1
fi

# Resolve Angelo LLVM/Clang 24 + ld64.lld
LLVM_DIR="${COMPILER_TOOLCHAIN_LLVM_DIR:-$HOME/.compiler-toolchain/llvm}"
CLANGXX="$LLVM_DIR/bin/clang++"
[ -x "$CLANGXX" ] || { echo "Angelo Clang 24 not found at $CLANGXX (install call-me-sensei-app/compiler-toolchain)" >&2; exit 1; }

IOS_SDK="$(xcrun --sdk iphoneos --show-sdk-path)"
SIM_SDK="$(xcrun --sdk iphonesimulator --show-sdk-path 2>/dev/null || true)"
MIN_IOS="15.0"

# Extract exact #define UE59_FEAT_* macros from ue59_grown_manifest.h so simulator slice matches device slice 100%
DEFINE_FLAGS=()
while IFS= read -r line; do
  if [[ "$line" =~ ^#define[[:space:]]+(UE59_FEAT_[A-Z0-9_]+)[[:space:]]+([01]) ]]; then
    DEFINE_FLAGS+=("-D${BASH_REMATCH[1]}=${BASH_REMATCH[2]}")
  fi
done < "$MANIFEST_H"

RUNTIME_DEF="-DUE59_NANO_RUNTIME_PBR=1"
if [ "$RUNTIME_KIND" = "scene" ]; then
  RUNTIME_DEF="-DUE59_NANO_RUNTIME_SCENE=1"
fi

# Detect optional grown side-module archives present in DIST_DIR
resolve_side_src() {
  local stem="$1"
  local fallback="$2"
  if [ -n "${UE59_NANO_PROJECT_DIR:-}" ] && [ -f "${UE59_NANO_PROJECT_DIR}/Source/NanoModules/${stem}.cpp" ]; then
    echo "${UE59_NANO_PROJECT_DIR}/Source/NanoModules/${stem}.cpp"
  else
    echo "$fallback"
  fi
}

SIDE_DEFINES=()
DEVICE_SIDE_ARCHIVES=()
SIM_SIDE_SOURCES=()
for side_a in "$DIST_DIR"/libnano_*.a; do
  [ -f "$side_a" ] || continue
  DEVICE_SIDE_ARCHIVES+=("$side_a")
  base="$(basename "$side_a" .a)"
  stem="${base#lib}"
  case "$stem" in
    nano_particles)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_PARTICLES=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_particles.cpp")")
      ;;
    nano_vfx_billboards)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_VFX_BILLBOARDS=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_vfx_billboards.cpp")")
      ;;
    nano_physics)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_PHYSICS=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_physics.cpp")")
      ;;
    nano_net)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_NET=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_net.cpp")")
      ;;
    nano_audio)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_AUDIO=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_audio.cpp")")
      ;;
    nano_spring)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_SPRING=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Showcase/ChidoriShrine/nano_spring.cpp")")
      ;;
    nano_cloth)
      SIDE_DEFINES+=("-DUE59_NANO_HAS_SIDE_CLOTH=1")
      SIM_SIDE_SOURCES+=("$(resolve_side_src "$stem" "$NANO_ROOT/Runtime/modules/nano_cloth.cpp")")
      ;;
  esac
done

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$OUT_DIR"
OUT_ABS="$(cd "$OUT_DIR" && pwd)"

ASSETS_SRC=""
if [ -n "$EXTRA_ASSETS" ] && [ -d "$EXTRA_ASSETS" ]; then
  ASSETS_SRC="$EXTRA_ASSETS"
elif [ -d "$DIST_DIR/assets" ]; then
  ASSETS_SRC="$DIST_DIR/assets"
fi

BUNDLE_ID_SEG="$(echo "$FRAMEWORK_NAME" | tr '[:upper:]_' '[:lower:]-' | sed 's/[^a-z0-9-]//g')"
[ -n "$BUNDLE_ID_SEG" ] || BUNDLE_ID_SEG="unrealengine"
BUNDLE_ID="com.unrealengine.${BUNDLE_ID_SEG}.nano"

populate_framework_metadata() {
  local fw_dir="$1"
  local supported_plat="$2"
  mkdir -p "$fw_dir/Headers" "$fw_dir/Modules"

  cp "$EMBED_PUBLIC_IOS/UnrealEngineHost.h" "$fw_dir/Headers/UnrealEngineHost.h"
  sed "s|#import \"UnrealEngineHost.h\"|#import <${FRAMEWORK_NAME}/UnrealEngineHost.h>|g" \
    "$EMBED_PUBLIC_IOS/UnrealEmbedView.h" > "$fw_dir/Headers/UnrealEmbedView.h"

  cat > "$fw_dir/Headers/${FRAMEWORK_NAME}.h" <<EOF
// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.
// Auto-generated Tier 1 UnrealNano umbrella header for ${FRAMEWORK_NAME}.framework

#import <Foundation/Foundation.h>
#import <UIKit/UIKit.h>

#import <${FRAMEWORK_NAME}/UnrealEngineHost.h>
#import <${FRAMEWORK_NAME}/UnrealEmbedView.h>
EOF

  cat > "$fw_dir/Modules/module.modulemap" <<EOF
framework module ${FRAMEWORK_NAME} {
  umbrella header "${FRAMEWORK_NAME}.h"

  export *
  module * { export * }
}
EOF

  cat > "$fw_dir/Info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
	<key>CFBundleDevelopmentRegion</key>
	<string>en</string>
	<key>CFBundleExecutable</key>
	<string>${FRAMEWORK_NAME}</string>
	<key>CFBundleIdentifier</key>
	<string>${BUNDLE_ID}</string>
	<key>CFBundleInfoDictionaryVersion</key>
	<string>6.0</string>
	<key>CFBundleName</key>
	<string>${FRAMEWORK_NAME}</string>
	<key>CFBundlePackageType</key>
	<string>FMWK</string>
	<key>CFBundleShortVersionString</key>
	<string>1.0.0</string>
	<key>CFBundleVersion</key>
	<string>1</string>
	<key>MinimumOSVersion</key>
	<string>${MIN_IOS}</string>
	<key>CFBundleSupportedPlatforms</key>
	<array>
		<string>${supported_plat}</string>
	</array>
	<key>UIDeviceFamily</key>
	<array>
		<integer>1</integer>
		<integer>2</integer>
	</array>
</dict>
</plist>
EOF

  cp "$PRIVACY_MANIFEST" "$fw_dir/PrivacyInfo.xcprivacy"

  if [ -n "$ASSETS_SRC" ]; then
    mkdir -p "$fw_dir/assets"
    for f in "$ASSETS_SRC"/*; do
      [ -f "$f" ] || continue
      case "$f" in *.br) continue ;; *) cp "$f" "$fw_dir/assets/" ;; esac
    done
  fi
}

LINK_FRAMEWORKS=(
  -framework Foundation
  -framework UIKit
  -framework QuartzCore
  -framework CoreGraphics
  -framework OpenGLES
)

# 1. Build Device Slice (ios-arm64) using Angelo Clang 24 + ld64.lld
DEV_FW="$WORK/ios-arm64/${FRAMEWORK_NAME}.framework"
mkdir -p "$DEV_FW"
"$CLANGXX" -c -x objective-c++ -std=c++20 -fobjc-arc -Oz -fno-exceptions -fno-objc-exceptions -fno-rtti -fPIC \
  -target "arm64-apple-ios${MIN_IOS}" -isysroot "$IOS_SDK" \
  -Wno-deprecated-declarations \
  "$RUNTIME_DEF" ${SIDE_DEFINES[@]+"${SIDE_DEFINES[@]}"} \
  -I"$DIST_DIR" -I"$EMBED_PUBLIC_IOS" -I"$NANO_ROOT/Runtime/include" -I"$NANO_ROOT/Showcase/UE59StudioPBR" \
  "$SCRIPT_DIR/ue59_nano_ios_host.mm" -o "$WORK/host_ios.o"

"$CLANGXX" -dynamiclib -nostdlib++ \
  -target "arm64-apple-ios${MIN_IOS}" -isysroot "$IOS_SDK" \
  -fuse-ld=lld -Wl,-dead_strip \
  -Wl,-install_name,"@rpath/${FRAMEWORK_NAME}.framework/${FRAMEWORK_NAME}" \
  -Wl,-compatibility_version,1 -Wl,-current_version,1 \
  "$WORK/host_ios.o" "$CORE_ARCHIVE" ${DEVICE_SIDE_ARCHIVES[@]+"${DEVICE_SIDE_ARCHIVES[@]}"} \
  -lobjc "${LINK_FRAMEWORKS[@]}" \
  -o "$DEV_FW/${FRAMEWORK_NAME}"

xcrun strip -x "$DEV_FW/${FRAMEWORK_NAME}"
populate_framework_metadata "$DEV_FW" "iPhoneOS"

XC_ARGS=(-create-xcframework -framework "$DEV_FW")

# 2. Build Simulator Slice (ios-arm64-simulator) when iPhoneSimulator SDK is installed
if [ -n "$SIM_SDK" ] && [ -d "$SIM_SDK" ]; then
  SIM_FW="$WORK/ios-arm64-simulator/${FRAMEWORK_NAME}.framework"
  mkdir -p "$SIM_FW"
  "$CLANGXX" -c -std=c++20 -Oz -fno-exceptions -fno-rtti -fno-math-errno \
    -fvisibility=hidden -ffunction-sections -fdata-sections \
    -target "arm64-apple-ios${MIN_IOS}-simulator" -isysroot "$SIM_SDK" \
    -Wno-deprecated-declarations \
    ${DEFINE_FLAGS[@]+"${DEFINE_FLAGS[@]}"} \
    "$CORE_SRC" -o "$WORK/core_sim.o"

  SIM_SIDE_OBJS=()
  idx=0
  for ssrc in ${SIM_SIDE_SOURCES[@]+"${SIM_SIDE_SOURCES[@]}"}; do
    [ -f "$ssrc" ] || continue
    sobj="$WORK/side_sim_${idx}.o"
    "$CLANGXX" -c -std=c++20 -Oz -fno-exceptions -fno-rtti -fno-math-errno \
      -fvisibility=hidden -ffunction-sections -fdata-sections \
      -target "arm64-apple-ios${MIN_IOS}-simulator" -isysroot "$SIM_SDK" \
      -I"$NANO_ROOT/Runtime/include" \
      "$ssrc" -o "$sobj"
    SIM_SIDE_OBJS+=("$sobj")
    idx=$((idx + 1))
  done

  "$CLANGXX" -c -x objective-c++ -std=c++20 -fobjc-arc -Oz -fno-exceptions -fno-objc-exceptions -fno-rtti -fPIC \
    -target "arm64-apple-ios${MIN_IOS}-simulator" -isysroot "$SIM_SDK" \
    -Wno-deprecated-declarations \
    "$RUNTIME_DEF" ${SIDE_DEFINES[@]+"${SIDE_DEFINES[@]}"} \
    -I"$DIST_DIR" -I"$EMBED_PUBLIC_IOS" -I"$NANO_ROOT/Runtime/include" -I"$NANO_ROOT/Showcase/UE59StudioPBR" \
    "$SCRIPT_DIR/ue59_nano_ios_host.mm" -o "$WORK/host_sim.o"

  "$CLANGXX" -dynamiclib -nostdlib++ \
    -target "arm64-apple-ios${MIN_IOS}-simulator" -isysroot "$SIM_SDK" \
    -fuse-ld=lld -Wl,-dead_strip \
    -Wl,-install_name,"@rpath/${FRAMEWORK_NAME}.framework/${FRAMEWORK_NAME}" \
    -Wl,-compatibility_version,1 -Wl,-current_version,1 \
    "$WORK/host_sim.o" "$WORK/core_sim.o" ${SIM_SIDE_OBJS[@]+"${SIM_SIDE_OBJS[@]}"} \
    -lobjc "${LINK_FRAMEWORKS[@]}" \
    -o "$SIM_FW/${FRAMEWORK_NAME}"

  xcrun strip -x "$SIM_FW/${FRAMEWORK_NAME}"
  populate_framework_metadata "$SIM_FW" "iPhoneSimulator"
  XC_ARGS+=(-framework "$SIM_FW")
fi

# 3. Wrap into XCFramework + CocoaPods .podspec sidecar (100% expo-unreal-embed compatible!)
XCF_OUT="$OUT_ABS/${FRAMEWORK_NAME}.xcframework"
rm -rf "$XCF_OUT"
xcodebuild "${XC_ARGS[@]}" -output "$XCF_OUT"

PODSPEC_OUT="$OUT_ABS/${FRAMEWORK_NAME}.podspec"
cat > "$PODSPEC_OUT" <<EOF
# Auto-generated by UE 5.9 Tier 1 AutoTrim (UnrealNano Library XCFramework)
Pod::Spec.new do |s|
  s.name                  = '${FRAMEWORK_NAME}'
  s.version               = '1.0.0'
  s.summary               = 'Tier 1 Tree-Grown UnrealNano iOS dynamic framework (drop-in Unreal-as-a-Library).'
  s.description           = 'Self-contained < 160 KB/slice Tier 1 UnrealNano ${FRAMEWORK_NAME}.xcframework (runtime=${RUNTIME_KIND}) exposing pure Objective-C/Swift UnrealEngineHost + UnrealEmbedView API and PrivacyInfo.xcprivacy.'
  s.homepage              = 'https://www.unrealengine.com'
  s.license               = { :type => 'Unreal Engine EULA', :text => 'Governed by the Unreal Engine End User License Agreement (https://www.unrealengine.com/eula).' }
  s.author                = { 'Unreal Engine Library' => 'noreply@example.com' }
  s.source                = { :path => '.' }
  s.ios.deployment_target = '${MIN_IOS}'
  s.vendored_frameworks   = '${FRAMEWORK_NAME}.xcframework'
  s.frameworks            = 'OpenGLES', 'QuartzCore', 'UIKit', 'Foundation', 'CoreGraphics'
  s.requires_arc          = true
end
EOF

du -sh "$XCF_OUT"
ls -lh "$PODSPEC_OUT"
