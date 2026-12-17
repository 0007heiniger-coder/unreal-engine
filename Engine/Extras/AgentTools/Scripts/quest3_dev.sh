#!/usr/bin/env bash
# Meta Quest 3 / Horizon OS build, inspect, deploy, and self-test helper for UE 5.9 (call-me-sensei-app/unreal-engine)
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ENGINE_ROOT="$(cd "${SCRIPT_DIR}/../../../.." && pwd)"

# Default Android SDK / Angelo NDK overlay / JDK discovery
export ANDROID_HOME="${ANDROID_HOME:-$HOME/Library/Android/sdk}"
export ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-$ANDROID_HOME}"
if [[ -z "${NDKROOT:-}" && -d "$HOME/android-ndk-angelo/27.2.12479018" ]]; then
  export NDKROOT="$HOME/android-ndk-angelo/27.2.12479018"
fi
export ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:-${NDKROOT:-}}"
if [[ -z "${JAVA_HOME:-}" ]]; then
  for candidate in \
    "/opt/homebrew/opt/openjdk@21/libexec/openjdk.jdk/Contents/Home" \
    "/opt/homebrew/opt/openjdk@17/libexec/openjdk.jdk/Contents/Home" \
    "/Applications/Android Studio.app/Contents/jbr/Contents/Home"; do
    if [[ -d "$candidate" ]]; then
      export JAVA_HOME="$candidate"
      export PATH="$JAVA_HOME/bin:$PATH"
      break
    fi
  done
fi

ADB="${ADB:-$(command -v adb || echo "$ANDROID_HOME/platform-tools/adb")}"
AAPT2="${AAPT2:-$(find "$ANDROID_HOME/build-tools" -maxdepth 2 -name aapt2 2>/dev/null | sort -V | tail -n 1 || true)}"
ZIPALIGN="${ZIPALIGN:-$(find "$ANDROID_HOME/build-tools" -maxdepth 2 -name zipalign 2>/dev/null | sort -V | tail -n 1 || true)}"
LLVM_READELF="${LLVM_READELF:-$(find "${NDKROOT:-/nonexistent}/toolchains/llvm/prebuilt" -maxdepth 3 -name llvm-readelf 2>/dev/null | head -n 1 || command -v llvm-readelf || true)}"

usage() {
  cat <<'EOF'
Usage: quest3_dev.sh <command> [args...]

Commands:
  doctor
      Verify Angelo Android NDK overlay (Clang 24 + ld.lld), Android SDK, JDK,
      libAngeloSpirvOpt, bundled libopenxr_loader.so, and connected Quest 3 ADB devices.
      Exits non-zero if required toolchain components are missing.

  build <Project.uproject> [Development|Shipping|Distribution] [OutputDir] [Extra UAT args...]
      Build, cook (Android_OpenXR), and package a Quest 3 APK using the Angelo
      Clang 24 + ld.lld Android NDK overlay and libAngeloSpirvOpt.
      Use 'Distribution' to pass -clientconfig=Shipping -distribution for Horizon Store.

  inspect-apk <path/to/app.apk>
      Audit merged AndroidManifest.xml (supportedDevices with exact 'quest3' token,
      VR intent, headtracking, focusaware, excludeFromRecents, OPENXR/OPENXR_SYSTEM,
      <queries> runtime_broker + OpenXRRuntimeService + OpenXRApiLayerService,
      targetSdkVersion in [29, 34], minSdkVersion in [29, 34], absence of Horizon
      Store disallowed permissions including CHECK_LICENSE), plus 16 KB ZIP & ELF
      PT_LOAD alignment of bundled arm64-v8a .so libraries.

  deploy <path/to/app.apk> [package.name] [--test-permissions]
      Sideload the APK (and matching sibling .obb file if present) to a connected
      Quest 3 via ADB (Developer Mode enabled) and optionally launch the app.
      Pass --test-permissions to omit 'adb install -g' so runtime permission prompts
      (such as Horizon OS USE_SCENE) are exercised.

  selftest <package.name> [seconds=20]
      Launch the app on Quest 3 without overriding UECommandLine.txt, wait for
      OpenXR session startup, trigger 'xr.MetaQuest.SelfTest' via Unreal's
      ConsoleCmdReceiver broadcast, verify '[MetaQuest3SelfTest] COMPLETE: ... Overall=PASS',
      and exit non-zero on failure or missing completion.
EOF
}

cmd_doctor() {
  local FAIL=0
  echo "=== Meta Quest 3 Dev Environment Check ==="
  echo "Engine root      : $ENGINE_ROOT"
  if [[ -d "${ANDROID_HOME:-}" ]]; then
    echo "ANDROID_HOME     : $ANDROID_HOME [OK]"
  else
    echo "ANDROID_HOME     : ${ANDROID_HOME:-<unset>} [MISSING]"
    FAIL=1
  fi

  if [[ -d "${NDKROOT:-}" ]]; then
    echo "NDKROOT          : $NDKROOT [OK]"
    if [[ -f "$NDKROOT/TOOLCHAIN_OVERLAY.txt" ]]; then
      echo "Angelo NDK info  : $(tr '\n' ' ' < "$NDKROOT/TOOLCHAIN_OVERLAY.txt")"
    else
      echo "Angelo NDK info  : [WARN - TOOLCHAIN_OVERLAY.txt not found]"
    fi
    local CLANG_BIN
    CLANG_BIN="$(find "$NDKROOT/toolchains/llvm/prebuilt" -maxdepth 3 -name clang++ 2>/dev/null | head -n 1 || true)"
    if [[ -x "${CLANG_BIN:-}" ]]; then
      local CLANG_VER
      CLANG_VER="$("$CLANG_BIN" --version | head -n 1)"
      echo "NDK Clang        : $CLANG_VER"
      if ! grep -q "clang version 24" <<<"$CLANG_VER"; then
        echo "  [WARN] Expected Angelo Clang 24 overlay (see docs/COMPILER_TOOLCHAIN.md)"
      fi
    else
      echo "NDK Clang        : [MISSING]"
      FAIL=1
    fi
  else
    echo "NDKROOT          : ${NDKROOT:-<unset>} [MISSING]"
    FAIL=1
  fi

  if command -v java >/dev/null 2>&1; then
    local JAVA_VER
    JAVA_VER="$(java -version 2>&1 | head -n 1)"
    echo "JAVA_HOME        : ${JAVA_HOME:-<PATH>} [$JAVA_VER]"
  else
    echo "JAVA_HOME        : ${JAVA_HOME:-<unset>} [MISSING - required for Gradle APK]"
    FAIL=1
  fi

  if [[ -f "$ENGINE_ROOT/Engine/Binaries/ThirdParty/ShaderConductor/Mac/libAngeloSpirvOpt.dylib" ]]; then
    echo "AngeloSpirvOpt   : [OK]"
  else
    echo "AngeloSpirvOpt   : [MISSING]"
    FAIL=1
  fi

  if [[ -f "$ENGINE_ROOT/Engine/Binaries/ThirdParty/OpenXR/Android/arm64-v8a/libopenxr_loader.so" ]]; then
    echo "OpenXR arm64 .so : [OK]"
  else
    echo "OpenXR arm64 .so : [MISSING]"
    FAIL=1
  fi

  if [[ -x "$ADB" ]]; then
    echo "ADB              : $ADB"
    "$ADB" devices -l
  else
    echo "ADB              : [MISSING]"
  fi
  return "$FAIL"
}

cmd_build() {
  local UPROJECT="${1:?Path to .uproject required}"
  local MODE="${2:-Development}"
  local ARCHIVE_DIR="${3:-$(dirname "$UPROJECT")/Saved/StagedBuilds/Quest3_${MODE}}"
  local EXTRA_ARGS=()
  if [[ $# -ge 4 ]]; then
    shift 3
    EXTRA_ARGS+=("$@")
  fi

  if [[ -z "${NDKROOT:-}" || ! -d "$NDKROOT" ]]; then
    echo "ERROR: NDKROOT is not set to a valid Angelo NDK overlay (see docs/COMPILER_TOOLCHAIN.md)." >&2
    exit 1
  fi

  local CONFIG="$MODE"
  if [[ "$MODE" == "Distribution" ]]; then
    CONFIG="Shipping"
    EXTRA_ARGS+=("-distribution")
  fi

  export UE_REQUIRE_COMPILER_TOOLCHAIN="${UE_REQUIRE_COMPILER_TOOLCHAIN:-1}"
  echo "Building Quest 3 (Android_OpenXR, mode=$MODE, config=$CONFIG) using NDKROOT=$NDKROOT ..."
  "$ENGINE_ROOT/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
    -project="$UPROJECT" \
    -noP4 \
    -platform=Android \
    -cookflavor=OpenXR \
    -clientconfig="$CONFIG" \
    "${EXTRA_ARGS[@]}" \
    -build -cook -stage -pak -package -archive \
    -archivedirectory="$ARCHIVE_DIR"
}

cmd_inspect_apk() {
  local APK="${1:?Path to .apk required}"
  if [[ ! -f "$APK" ]]; then
    echo "ERROR: APK not found: $APK" >&2
    exit 1
  fi
  if [[ -z "${AAPT2:-}" || ! -x "$AAPT2" ]]; then
    echo "ERROR: aapt2 not found under $ANDROID_HOME/build-tools" >&2
    exit 1
  fi

  local XML BADGING ZIP_LIST
  XML="$("$AAPT2" dump xmltree --file AndroidManifest.xml "$APK")"
  BADGING="$("$AAPT2" dump badging "$APK")"
  ZIP_LIST="$(unzip -l "$APK")"
  local FAIL=0

  check_present() {
    local LABEL="$1"
    local PATTERN="$2"
    if grep -qE "$PATTERN" <<<"$XML"; then
      echo "[PASS] $LABEL"
    else
      echo "[FAIL] $LABEL missing: $PATTERN"
      FAIL=1
    fi
  }

  check_absent() {
    local LABEL="$1"
    local PATTERN="$2"
    if grep -q "$PATTERN" <<<"$XML"; then
      echo "[FAIL] Disallowed Horizon Store permission present: $LABEL ($PATTERN)"
      FAIL=1
    else
      echo "[PASS] Absent: $LABEL"
    fi
  }

  echo "=== Inspecting Quest 3 APK: $APK ==="
  check_present "Quest supportedDevices metadata" 'com\.oculus\.supportedDevices'
  check_present "Exact Quest 3 device token" '(^|\||")quest3(\||"|$)'
  check_present "VR intent category" 'com\.oculus\.intent\.category\.VR'
  check_present "Headtracking feature" 'android\.hardware\.vr\.headtracking'
  check_present "Focus-aware metadata" 'com\.oculus\.vr\.focusaware'
  # Verify excludeFromRecents=true specifically on GameActivity (not an unrelated AAR activity)
  if awk '
    /E: activity / { if (is_game && has_excl) found=1; in_act=1; is_game=0; has_excl=0; next }
    in_act && /E: (service|receiver|provider) / { if (is_game && has_excl) found=1; in_act=0; is_game=0; has_excl=0; next }
    in_act && /android:name.*="com\.epicgames\.unreal\.GameActivity"/ { is_game=1 }
    in_act && /android:excludeFromRecents.*=(0xffffffff|true)/ { has_excl=1 }
    END { if (is_game && has_excl) found=1; exit (found ? 0 : 1) }
  ' <<<"$XML"; then
    echo "[PASS] GameActivity excludeFromRecents=true"
  else
    echo "[FAIL] GameActivity excludeFromRecents=true missing"
    FAIL=1
  fi
  check_present "OpenXR permission" 'org\.khronos\.openxr\.permission\.OPENXR'
  check_present "OpenXR system permission" 'org\.khronos\.openxr\.permission\.OPENXR_SYSTEM'
  check_present "OpenXR runtime broker query" 'org\.khronos\.openxr\.runtime_broker'
  check_present "OpenXR runtime service query" 'org\.khronos\.openxr\.OpenXRRuntimeService'
  check_present "OpenXR API layer service query" 'org\.khronos\.openxr\.OpenXRApiLayerService'

  check_absent "WAKE_LOCK" "android.permission.WAKE_LOCK"
  check_absent "VIBRATE" "android.permission.VIBRATE"
  check_absent "MODIFY_AUDIO_SETTINGS" "android.permission.MODIFY_AUDIO_SETTINGS"
  check_absent "Google Play CHECK_LICENSE" "com.android.vending.CHECK_LICENSE"

  local MIN_SDK TARGET_SDK
  MIN_SDK="$(sed -nE "s/^(minSdkVersion|sdkVersion):'([0-9]+)'.*/\2/p" <<<"$BADGING" | head -n 1 || true)"
  TARGET_SDK="$(sed -nE "s/^targetSdkVersion:'([0-9]+)'.*/\1/p" <<<"$BADGING" | head -n 1 || true)"
  echo "SDK versions     : minSdkVersion=${MIN_SDK:-<unknown>}, targetSdkVersion=${TARGET_SDK:-<unknown>}"

  if [[ -n "$MIN_SDK" && "$MIN_SDK" -ge 29 && "$MIN_SDK" -le 34 ]]; then
    echo "[PASS] minSdkVersion=$MIN_SDK in Horizon OS range [29, 34]"
  else
    echo "[FAIL] minSdkVersion=${MIN_SDK:-<missing>} outside Horizon OS range [29, 34]"
    FAIL=1
  fi

  if [[ -n "$TARGET_SDK" && "$TARGET_SDK" -ge 29 && "$TARGET_SDK" -le 34 ]]; then
    echo "[PASS] targetSdkVersion=$TARGET_SDK in Horizon OS range [29, 34]"
  else
    echo "[FAIL] targetSdkVersion=${TARGET_SDK:-<missing>} outside Horizon OS range [29, 34]"
    FAIL=1
  fi

  if grep -q "lib/arm64-v8a/libopenxr_loader.so" <<<"$ZIP_LIST"; then
    echo "[PASS] Bundled lib/arm64-v8a/libopenxr_loader.so"
  else
    echo "[FAIL] Missing lib/arm64-v8a/libopenxr_loader.so"
    FAIL=1
  fi

  if grep -q "lib/arm64-v8a/libUnreal.so" <<<"$ZIP_LIST"; then
    echo "[PASS] Bundled lib/arm64-v8a/libUnreal.so"
  else
    echo "[FAIL] Missing lib/arm64-v8a/libUnreal.so"
    FAIL=1
  fi

  # 16 KB APK zipalign verification
  if [[ -n "${ZIPALIGN:-}" && -x "$ZIPALIGN" ]]; then
    if "$ZIPALIGN" -c -P 16 4 "$APK" >/dev/null 2>&1; then
      echo "[PASS] APK 16 KB zipalign verification (zipalign -c -P 16 4)"
    else
      echo "[FAIL] APK failed 16 KB zipalign verification (zipalign -c -P 16 4)"
      FAIL=1
    fi
  else
    echo "[WARN] zipalign not found; skipping APK 16 KB zip alignment check"
  fi

  # 16 KB ELF PT_LOAD alignment check on all arm64-v8a shared libraries
  if [[ -n "${LLVM_READELF:-}" && -x "$LLVM_READELF" ]]; then
    local TMP_SO_DIR
    TMP_SO_DIR="$(mktemp -d)"
    trap 'rm -rf "$TMP_SO_DIR"' RETURN
    unzip -q -o "$APK" 'lib/arm64-v8a/*.so' -d "$TMP_SO_DIR" 2>/dev/null || true
    local SO_BAD=0
    local SO_COUNT=0
    while IFS= read -r -d '' SO_FILE; do
      SO_COUNT=$((SO_COUNT + 1))
      local ALIGNS
      ALIGNS="$("$LLVM_READELF" -lW "$SO_FILE" 2>/dev/null | awk '$1=="LOAD" {print $NF}')"
      while IFS= read -r ALIGN; do
        [[ -z "$ALIGN" ]] && continue
        local ALIGN_DEC=$((ALIGN))
        if (( ALIGN_DEC < 16384 )); then
          echo "[FAIL] ELF PT_LOAD < 16 KB ($ALIGN) in $(basename "$SO_FILE")"
          SO_BAD=1
          FAIL=1
        fi
      done <<<"$ALIGNS"
    done < <(find "$TMP_SO_DIR/lib/arm64-v8a" -name '*.so' -print0 2>/dev/null)
    if [[ "$SO_COUNT" -gt 0 && "$SO_BAD" -eq 0 ]]; then
      echo "[PASS] All $SO_COUNT arm64-v8a .so libraries meet >= 16 KB (0x4000) ELF PT_LOAD alignment"
    fi
  else
    echo "[WARN] llvm-readelf not found; skipping ELF PT_LOAD 16 KB alignment check"
  fi

  return "$FAIL"
}

cmd_deploy() {
  local APK="${1:?Path to .apk required}"
  local PKG="${2:-}"
  local TEST_PERMS="${3:-}"
  local INSTALL_FLAGS=("-r")
  if [[ "$TEST_PERMS" != "--test-permissions" ]]; then
    INSTALL_FLAGS+=("-g")
  fi

  "$ADB" install "${INSTALL_FLAGS[@]}" "$APK"

  # Deploy sibling main.*.obb if present alongside the APK
  local APK_DIR OBB_FILE
  APK_DIR="$(dirname "$APK")"
  OBB_FILE="$(find "$APK_DIR" -maxdepth 1 -name 'main.*.obb' 2>/dev/null | head -n 1 || true)"
  if [[ -n "$OBB_FILE" ]]; then
    local OBB_PKG="$PKG"
    if [[ -z "$OBB_PKG" && -n "${AAPT2:-}" && -x "$AAPT2" ]]; then
      OBB_PKG="$("$AAPT2" dump badging "$APK" | sed -nE "s/^package: name='([^']+)'.*/\1/p" | head -n 1 || true)"
    fi
    if [[ -n "$OBB_PKG" ]]; then
      echo "Pushing expansion OBB $(basename "$OBB_FILE") -> /sdcard/Android/obb/$OBB_PKG/ ..."
      "$ADB" shell mkdir -p "/sdcard/Android/obb/$OBB_PKG"
      "$ADB" push "$OBB_FILE" "/sdcard/Android/obb/$OBB_PKG/$(basename "$OBB_FILE")"
    else
      echo "[WARN] Found $(basename "$OBB_FILE") but could not determine package name; pass <package.name> to deploy OBB."
    fi
  fi

  if [[ -n "$PKG" ]]; then
    "$ADB" shell am start -n "$PKG/com.epicgames.unreal.GameActivity"
  fi
}

cmd_selftest() {
  local PKG="${1:?Android package name required (e.g. com.example.QuestTest)}"
  local DURATION="${2:-20}"

  echo "=== Running Meta Quest 3 Self-Test on $PKG (wait ${DURATION}s) ==="
  "$ADB" logcat -c
  "$ADB" shell am force-stop "$PKG" || true

  # Launch cleanly WITHOUT --es cmdline so UECommandLine.txt is preserved.
  "$ADB" shell am start -n "$PKG/com.epicgames.unreal.GameActivity"

  # Wait for OpenXR session initialization, then trigger xr.MetaQuest.SelfTest via Unreal's ConsoleCmdReceiver.
  local INIT_WAIT=$(( DURATION > 10 ? 10 : DURATION / 2 ))
  local POST_WAIT=$(( DURATION - INIT_WAIT ))
  sleep "$INIT_WAIT"
  "$ADB" shell am broadcast -a android.intent.action.RUN -e cmd 'xr.MetaQuest.SelfTest' >/dev/null || true
  sleep "$POST_WAIT"

  local LOG_OUT
  LOG_OUT="$("$ADB" logcat -d | grep -E "MetaQuest3SelfTest|LogOpenXRMetaQuest|OpenXRHMDModule|Initialized OpenXR|VrApi" | tail -n 120 || true)"
  echo "--- Self-Test & OpenXR Log Summary ---"
  echo "$LOG_OUT"
  echo "--- Device GPU/Thermal Snapshot ---"
  local THERMAL_OUT
  THERMAL_OUT="$("$ADB" shell dumpsys thermalservice 2>/dev/null || true)"
  head -n 25 <<<"$THERMAL_OUT" || true

  if grep -q "MetaQuest3SelfTest.*COMPLETE:.*Overall=PASS" <<<"$LOG_OUT"; then
    echo "[PASS] Quest 3 hardware self-test completed with Overall=PASS."
    return 0
  else
    echo "[FAIL] Quest 3 hardware self-test did not report Overall=PASS (check logcat above; ensure Development/Test build so ConsoleCmdReceiver is enabled)." >&2
    return 1
  fi
}

case "${1:-}" in
  doctor)      shift; cmd_doctor "$@" ;;
  build)       shift; cmd_build "$@" ;;
  inspect-apk) shift; cmd_inspect_apk "$@" ;;
  deploy)      shift; cmd_deploy "$@" ;;
  selftest)    shift; cmd_selftest "$@" ;;
  *)           usage; exit 1 ;;
esac
