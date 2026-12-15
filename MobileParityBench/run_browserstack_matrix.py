#!/usr/bin/env python3
"""Upload Android APK and/or iOS IPA builds of UE 5.9 MobileParityBench to
BrowserStack App Automate, run a timed Nanite + Lumen + VSM benchmark matrix
across Android & iOS real devices, capture screenshots, fetch device logs +
live logcat/syslog, parse UE_MOBILE_PARITY_CAPS and UE_MOBILE_PARITY_BENCH
telemetry, detect fatal/GPU/Metal/Vulkan errors, and emit JSON + Markdown reports."""

import argparse
import base64
import json
import os
import re
import statistics
import subprocess
import sys
import time
import urllib.error
import urllib.request


FATAL_PATTERNS = [
    (re.compile(r"LowLevelFatalError", re.IGNORECASE), "LowLevelFatalError"),
    (re.compile(r"Fatal error:", re.IGNORECASE), "FatalError"),
    (re.compile(r"Assertion failed:", re.IGNORECASE), "AssertionFailed"),
    (re.compile(r"\bSIGSEGV\b"), "SIGSEGV"),
    (re.compile(r"\bSIGABRT\b"), "SIGABRT"),
    (re.compile(r"\bSIGBUS\b"), "SIGBUS"),
    (re.compile(r"EXC_BAD_ACCESS|EXC_CRASH"), "iOSExceptionCrash"),
    (re.compile(r"VK_ERROR_DEVICE_LOST", re.IGNORECASE), "VulkanDeviceLost"),
    (re.compile(r"VK_ERROR_OUT_OF_(DEVICE|HOST)_MEMORY", re.IGNORECASE), "VulkanOOM"),
    (re.compile(r"MTLCommandBufferStatusError|MTLCommandBufferError|IOGPU.*error|AGX.*fault", re.IGNORECASE), "MetalGPUError"),
    (re.compile(r"Metal.*command buffer.*failed|failed assertion.*Metal", re.IGNORECASE), "MetalAssertionOrFailure"),
    (re.compile(r"ANR in com\.antigravity\.mobileparitybench", re.IGNORECASE), "AndroidANR"),
    (re.compile(r"(killed by jetsam|jetsam reason|EXC_RESOURCE|jetsam.*killing|killing.*mobileparitybench.*jetsam)", re.IGNORECASE), "iOSJetsamOOM"),
    (re.compile(r"FUnixPlatformProcess|CrashReportClient|Ensure condition failed", re.IGNORECASE), "EngineEnsureOrCrash"),
]

KV_TOKEN_RE = re.compile(r'([A-Za-z0-9_.]+)=("[^"]*"|\S+)')


def load_browserstack_creds():
    env = dict(os.environ)
    env_path = os.path.expanduser("~/.browserstack.env")
    if os.path.exists(env_path):
        with open(env_path, "r", encoding="utf-8") as f:
            for line in f:
                line = line.strip()
                if line and not line.startswith("#") and "=" in line:
                    k, v = line.split("=", 1)
                    k = k.replace("export ", "").strip()
                    v = v.strip().strip('"').strip("'")
                    env[k] = v
    user = env.get("BROWSERSTACK_USERNAME") or env.get("BROWSERSTACK_USER")
    key = env.get("BROWSERSTACK_ACCESS_KEY") or env.get("BROWSERSTACK_KEY")
    if not user or not key:
        raise RuntimeError("Missing BROWSERSTACK_USERNAME / BROWSERSTACK_ACCESS_KEY (checked env and ~/.browserstack.env)")
    return user, key


def auth_header(user, key):
    token = base64.b64encode(f"{user}:{key}".encode("utf-8")).decode("ascii")
    return {"Authorization": f"Basic {token}"}


def upload_app(app_path, user, key):
    if not os.path.exists(app_path):
        raise FileNotFoundError(f"App binary not found: {app_path}")
    size_mb = os.path.getsize(app_path) / (1024 * 1024)
    print(f"[BrowserStack] Uploading {app_path} ({size_mb:.2f} MB)...")
    cmd = [
        "curl", "-sS", "-u", f"{user}:{key}",
        "-X", "POST", "https://api-cloud.browserstack.com/app-automate/upload",
        "-F", f"file=@{app_path}",
    ]
    out = subprocess.check_output(cmd, text=True)
    data = json.loads(out)
    if "app_url" not in data:
        raise RuntimeError(f"Upload failed: {out}")
    print(f"[BrowserStack] Uploaded -> {data['app_url']}")
    return data["app_url"]


def http_json(url, headers, method="GET", payload=None, timeout=180):
    req_headers = dict(headers)
    body = None
    if payload is not None:
        body = json.dumps(payload).encode("utf-8")
        req_headers["Content-Type"] = "application/json"
    req = urllib.request.Request(url, data=body, headers=req_headers, method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        err_body = e.read().decode("utf-8", errors="replace")
        raise RuntimeError(f"HTTP {e.code} {method} {url}: {err_body}")


def parse_kv_pairs(text):
    out = {}
    for m in KV_TOKEN_RE.finditer(text):
        key = m.group(1)
        val = m.group(2)
        if len(val) >= 2 and val[0] == '"' and val[-1] == '"':
            val = val[1:-1]
        out[key] = val
    return out


def try_float(val):
    try:
        return float(val)
    except (TypeError, ValueError):
        return None


def parse_telemetry_and_errors(log_text):
    caps_lines = []
    caps_parsed = {}
    bench_lines = []
    bench_samples = []
    errors = []
    engine_highlights = []
    seen_error_lines = set()

    for raw_line in log_text.splitlines():
        line = raw_line.strip()
        if not line:
            continue

        if "UE_MOBILE_PARITY_CAPS:" in line:
            caps_lines.append(line)
            payload = line.split("UE_MOBILE_PARITY_CAPS:", 1)[1].strip()
            if not payload.startswith("["):
                caps_parsed.update(parse_kv_pairs(payload))
        elif "UE_MOBILE_PARITY_BENCH:" in line:
            bench_lines.append(line)
            payload = line.split("UE_MOBILE_PARITY_BENCH:", 1)[1].strip()
            kv = parse_kv_pairs(payload)
            if kv:
                bench_samples.append(kv)

        for pat, err_tag in FATAL_PATTERNS:
            if pat.search(line):
                if line not in seen_error_lines and len(errors) < 80:
                    seen_error_lines.add(line)
                    errors.append({"type": err_tag, "line": line[:400]})
                break

        if any(tok in line for tok in [
            "Selected Device Profile:",
            "Active Device Profile",
            "VulkanRHI",
            "MetalRHI",
            "ShaderPlatform",
            "Nanite",
            "Lumen",
            "VirtualShadowMap",
            "mobileparitybench",
            "UE_MOBILE_PARITY_SCREENSHOT",
        ]):
            if len(engine_highlights) < 150:
                engine_highlights.append(line[:400])

    # Aggregate numeric bench stats (skip first warmup sample if >= 3 samples exist)
    steady = bench_samples[1:] if len(bench_samples) >= 3 else bench_samples
    fps_vals = [v for s in steady if (v := try_float(s.get("FPS"))) is not None]
    avg_ms_vals = [v for s in steady if (v := try_float(s.get("AvgMs"))) is not None]
    gpu_ms_vals = [v for s in steady if (v := try_float(s.get("GpuMs"))) is not None]
    used_mb_vals = [v for s in bench_samples if (v := try_float(s.get("UsedMB"))) is not None]
    peak_mb_vals = [v for s in bench_samples if (v := try_float(s.get("PeakUsedMB"))) is not None]

    last_sample = bench_samples[-1] if bench_samples else {}
    metrics = {
        "sample_count": len(bench_samples),
        "avg_fps": round(statistics.mean(fps_vals), 2) if fps_vals else None,
        "min_fps": round(min(fps_vals), 2) if fps_vals else None,
        "max_fps": round(max(fps_vals), 2) if fps_vals else None,
        "avg_frame_ms": round(statistics.mean(avg_ms_vals), 2) if avg_ms_vals else None,
        "avg_gpu_ms": round(statistics.mean(gpu_ms_vals), 2) if gpu_ms_vals else None,
        "avg_used_mb": round(statistics.mean(used_mb_vals), 1) if used_mb_vals else None,
        "peak_used_mb": round(max(peak_mb_vals), 1) if peak_mb_vals else None,
        "res": last_sample.get("Res"),
        "nanite_active": last_sample.get("NaniteActive"),
        "nanite_mode": last_sample.get("NaniteMode"),
        "lumen_gi": last_sample.get("LumenGI"),
        "profile": last_sample.get("Profile") or caps_parsed.get("Profile"),
        "rhi": last_sample.get("RHI") or caps_parsed.get("RHI"),
        "gpu": last_sample.get("GPU") or caps_parsed.get("GPU"),
        "shader_platform": caps_parsed.get("ShaderPlatform"),
        "feature_level": caps_parsed.get("FeatureLevel"),
    }

    return {
        "caps_parsed": caps_parsed,
        "caps_lines": caps_lines,
        "bench_lines": bench_lines,
        "bench_samples": bench_samples,
        "metrics": metrics,
        "errors": errors,
        "engine_highlights": engine_highlights[:60],
    }


MODE_LAUNCH_ARGS = {
    # T4-Full: Round 1 Desktop Epic Parity (Nanite + Lumen GI@3 + Full-Res Refl + VSM + Epic TSR)
    "both": [],
    # T4-Nanite: Desktop Epic Nanite + VSM, Lumen OFF
    "nanite_only": [
        "-ForceDPCVars=r.Nanite=1,r.DynamicGlobalIlluminationMethod=0,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=0,r.Lumen.Reflections.Allow=0"
    ],
    # T4-Lumen: Desktop Epic Lumen GI@3 + Full-Res Refl + VSM, Nanite OFF
    "lumen_only": [
        "-ForceDPCVars=r.Nanite=0,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=1"
    ],
    # T0: Desktop-Epic SM5 Deferred Baseline (Nanite OFF, Lumen OFF, VSM OFF; Epic TSR/SSR/DF intact)
    "baseline": [
        "-ForceDPCVars=r.Nanite=0,r.DynamicGlobalIlluminationMethod=0,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=0,r.Lumen.Reflections.Allow=0,r.Shadow.Virtual.Enable=0"
    ],
    # T0-Mob: Mobile-Tuned SM5 Deferred Baseline (Nanite OFF, Lumen OFF, VSM OFF, TSR 100%, SSR OFF, DFAO/DFShadow OFF)
    "baseline_mobile": [
        "-ForceDPCVars=r.Nanite=0,r.DynamicGlobalIlluminationMethod=0,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=0,r.Lumen.Reflections.Allow=0,r.Shadow.Virtual.Enable=0,r.TSR.History.ScreenPercentage=100,r.SSR.Quality=0,r.DistanceFieldAO=0,r.DistanceFieldShadowing=0"
    ],
    # T1: Custom Mobile Lumen Low (IrradianceFieldGather Grid=48, ProbeRes=8, AtlasProbes=64, Budget=50, SurfaceAtlas=1024, GlobalSDF=128, No MeshSDF, No ShortRangeAO, No LumenRefl, CSM, TSR 100%)
    "lumen_mobile_low": [
        "-ForceDPCVars=r.Nanite=0,sg.GlobalIlluminationQuality=1,sg.ReflectionQuality=0,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=0,r.Lumen.FinalGatherMethod=0,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=1024,r.LumenScene.SurfaceCache.InitialAtlasSize=1024,r.LumenScene.GlobalSDF.Resolution=128,r.Lumen.IrradianceFieldGather.GridResolution=48,r.Lumen.IrradianceFieldGather.ProbeResolution=8,r.Lumen.IrradianceFieldGather.OcclusionProbeResolution=8,r.Lumen.IrradianceFieldGather.ProbeAtlasResolutionInProbes=64,r.Lumen.IrradianceFieldGather.NumProbesToTraceBudget=50,r.Lumen.ScreenProbeGather.ShortRangeAO=0,r.Shadow.Virtual.Enable=0,r.TSR.History.ScreenPercentage=100,r.SSR.Quality=0"
    ],
    # T2: UE Stock Lumen Medium GI@1 (IrradianceFieldGather Grid=64, Atlas=2048, GlobalSDF=252, No MeshSDF, No LumenRefl, CSM, TSR 100%)
    "lumen_medium": [
        "-ForceDPCVars=r.Nanite=0,sg.GlobalIlluminationQuality=1,sg.ReflectionQuality=1,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=0,r.Lumen.FinalGatherMethod=0,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=2048,r.Shadow.Virtual.Enable=0,r.TSR.History.ScreenPercentage=100"
    ],
    # T2+Refl: UE Stock Lumen Medium GI@1 + Lumen Reflections, CSM, TSR 100%
    "lumen_medium_refl": [
        "-ForceDPCVars=r.Nanite=0,sg.GlobalIlluminationQuality=1,sg.ReflectionQuality=1,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=1,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=1,r.Lumen.FinalGatherMethod=0,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=2048,r.Shadow.Virtual.Enable=0,r.TSR.History.ScreenPercentage=100"
    ],
    # T3: UE Stock Lumen High GI@2 (ScreenProbeGather 32x, No MeshSDF, Atlas=3584, LumenRefl High, VSM, TSR 100%)
    "lumen_high": [
        "-ForceDPCVars=r.Nanite=0,sg.GlobalIlluminationQuality=2,sg.ReflectionQuality=2,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=1,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=1,r.Lumen.FinalGatherMethod=1,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=3584,r.Lumen.ScreenProbeGather.DownsampleFactor=32,r.Shadow.Virtual.Enable=1,r.TSR.History.ScreenPercentage=100"
    ],
    # T1+Nanite: Nanite ON + Custom Mobile Lumen Low (CSM, TSR 100%)
    "both_mobile_low": [
        "-ForceDPCVars=r.Nanite=1,sg.GlobalIlluminationQuality=1,sg.ReflectionQuality=0,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=0,r.Lumen.FinalGatherMethod=0,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=1024,r.LumenScene.SurfaceCache.InitialAtlasSize=1024,r.LumenScene.GlobalSDF.Resolution=128,r.Lumen.IrradianceFieldGather.GridResolution=48,r.Lumen.IrradianceFieldGather.ProbeResolution=8,r.Lumen.IrradianceFieldGather.OcclusionProbeResolution=8,r.Lumen.IrradianceFieldGather.ProbeAtlasResolutionInProbes=64,r.Lumen.IrradianceFieldGather.NumProbesToTraceBudget=50,r.Lumen.ScreenProbeGather.ShortRangeAO=0,r.Shadow.Virtual.Enable=0,r.TSR.History.ScreenPercentage=100,r.SSR.Quality=0"
    ],
    # T2+Nanite: Nanite ON + UE Lumen Medium GI@1 + VSM + TSR 100%
    "both_medium": [
        "-ForceDPCVars=r.Nanite=1,sg.GlobalIlluminationQuality=1,sg.ReflectionQuality=1,r.DynamicGlobalIlluminationMethod=1,r.ReflectionMethod=0,r.Lumen.DiffuseIndirect.Allow=1,r.Lumen.Reflections.Allow=0,r.Lumen.FinalGatherMethod=0,r.Lumen.TraceMeshSDFs.Allow=0,r.LumenScene.SurfaceCache.AtlasSize=2048,r.Shadow.Virtual.Enable=1,r.TSR.History.ScreenPercentage=100"
    ],
}


def build_capabilities(platform, app_url, device_name, os_version, project_name, build_name, launch_args, mode="both"):
    is_ios = (platform == "ios")
    always_match = {
        "platformName": "ios" if is_ios else "android",
        "appium:deviceName": device_name,
        "appium:platformVersion": os_version,
        "appium:app": app_url,
        "appium:automationName": "XCUITest" if is_ios else "UiAutomator2",
        "bstack:options": {
            "projectName": project_name,
            "buildName": build_name,
            "sessionName": f"MobileParityBench [{platform.upper()}:{mode}] {device_name} ({os_version})",
            "deviceLogs": True,
            "video": True,
            "appiumVersion": "2.0.1",
        },
    }

    effective_args = list(MODE_LAUNCH_ARGS.get(mode, [])) + list(launch_args or [])
    if is_ios:
        always_match["appium:autoAcceptAlerts"] = True
        if effective_args:
            always_match["appium:processArguments"] = {"args": effective_args}
    else:
        always_match["appium:autoGrantPermissions"] = True
        if effective_args:
            # GameActivity replaces UECommandLine.txt when -e cmdline is passed, so preserve -project=...
            android_args = ["-project=../../../MobileParityBench/MobileParityBench.uproject"] + effective_args
            joined = " ".join(android_args)
            always_match["appium:optionalIntentArguments"] = f'-e cmdline "{joined}"'

    return {"capabilities": {"alwaysMatch": always_match}}


def run_device_session(platform, app_url, device_name, os_version, duration_sec, out_dir, user, key, project_name, build_name, launch_args, mode="both"):
    os.makedirs(out_dir, exist_ok=True)
    mode_suffix = "" if mode == "both" else f"_{mode}"
    safe_tag = re.sub(r"[^A-Za-z0-9_.-]+", "_", f"{platform}_{device_name}_{os_version}{mode_suffix}")
    headers = auth_header(user, key)

    caps = build_capabilities(platform, app_url, device_name, os_version, project_name, build_name, launch_args, mode=mode)
    print(f"[BrowserStack] Starting {platform.upper()} ({mode}) session on {device_name} ({os_version})...")
    session_resp = http_json(
        "https://hub-cloud.browserstack.com/wd/hub/session",
        headers,
        method="POST",
        payload=caps,
        timeout=240,
    )
    session_id = session_resp.get("value", {}).get("sessionId") or session_resp.get("sessionId")
    if not session_id:
        raise RuntimeError(f"Failed to start session: {session_resp}")
    print(f"[BrowserStack] Session active: {session_id}")

    screenshots = []
    live_log_text = ""
    try:
        steps = max(3, int(duration_sec // 10))
        step_sleep = duration_sec / steps
        for i in range(steps):
            time.sleep(step_sleep)
            try:
                ss = http_json(
                    f"https://hub-cloud.browserstack.com/wd/hub/session/{session_id}/screenshot",
                    headers,
                    method="GET",
                    timeout=60,
                )
                b64_png = ss.get("value", "")
                if b64_png:
                    ss_path = os.path.join(out_dir, f"{safe_tag}_shot_{i+1}.png")
                    with open(ss_path, "wb") as f:
                        f.write(base64.b64decode(b64_png))
                    screenshots.append(ss_path)
                    print(f"[BrowserStack] Saved screenshot {i+1}/{steps}: {ss_path}")
            except Exception as e:
                print(f"[BrowserStack] Screenshot {i+1} warning: {e}")

        # Fetch live logcat (Android) or syslog (iOS) before session closes
        log_type = "syslog" if platform == "ios" else "logcat"
        try:
            log_resp = http_json(
                f"https://hub-cloud.browserstack.com/wd/hub/session/{session_id}/se/log",
                headers,
                method="POST",
                payload={"type": log_type},
                timeout=60,
            )
            entries = log_resp.get("value", [])
            if entries:
                lines = [f"{item.get('timestamp', '')} {item.get('message', '')}" for item in entries]
                live_log_text = "\n".join(lines) + "\n"
                live_log_path = os.path.join(out_dir, f"{safe_tag}_live_{log_type}.txt")
                with open(live_log_path, "w", encoding="utf-8") as f:
                    f.write(live_log_text)
                print(f"[BrowserStack] Saved live {log_type} ({len(entries)} lines): {live_log_path}")
        except Exception as e:
            print(f"[BrowserStack] Live {log_type} note: {e}")
    finally:
        try:
            http_json(
                f"https://hub-cloud.browserstack.com/wd/hub/session/{session_id}",
                headers,
                method="DELETE",
                timeout=60,
            )
            print(f"[BrowserStack] Closed session {session_id}")
        except Exception as e:
            print(f"[BrowserStack] Session close warning: {e}")

    # Poll BrowserStack session API for device_logs_url & dashboard metadata
    time.sleep(8)
    meta = http_json(
        f"https://api-cloud.browserstack.com/app-automate/sessions/{session_id}.json",
        headers,
        method="GET",
        timeout=60,
    )
    sess = meta.get("automation_session", {})
    device_logs_url = sess.get("device_logs_url")
    browser_url = sess.get("browser_url")
    video_url = sess.get("video_url")
    print(f"[BrowserStack] Dashboard: {browser_url}")
    print(f"[BrowserStack] Video: {video_url}")

    device_log_text = ""
    if device_logs_url:
        for _ in range(8):
            try:
                req = urllib.request.Request(device_logs_url, headers=headers)
                with urllib.request.urlopen(req, timeout=60) as r:
                    device_log_text = r.read().decode("utf-8", errors="replace")
                if device_log_text:
                    break
            except Exception:
                time.sleep(5)
        if device_log_text:
            log_path = os.path.join(out_dir, f"{safe_tag}_device_logs.txt")
            with open(log_path, "w", encoding="utf-8") as f:
                f.write(device_log_text)
            print(f"[BrowserStack] Saved device_logs ({len(device_log_text.splitlines())} lines): {log_path}")

    combined_logs = "\n".join(part for part in [device_log_text, live_log_text] if part)
    parsed = parse_telemetry_and_errors(combined_logs)

    has_fatal = len(parsed["errors"]) > 0
    has_telemetry = parsed["metrics"]["sample_count"] > 0 or bool(parsed["caps_parsed"])
    status = "CRASH/ERROR" if has_fatal else ("PASS" if has_telemetry else "NO_TELEMETRY")

    summary = {
        "platform": platform,
        "mode": mode,
        "device": device_name,
        "os_version": os_version,
        "status": status,
        "session_id": session_id,
        "browser_url": browser_url,
        "video_url": video_url,
        "screenshots": screenshots,
        "metrics": parsed["metrics"],
        "caps": parsed["caps_parsed"],
        "caps_lines": parsed["caps_lines"],
        "bench_lines": parsed["bench_lines"],
        "errors": parsed["errors"],
        "engine_highlights": parsed["engine_highlights"],
    }
    summary_path = os.path.join(out_dir, f"{safe_tag}_summary.json")
    with open(summary_path, "w", encoding="utf-8") as f:
        json.dump(summary, f, indent=2)

    m = parsed["metrics"]
    print(f"\n=== [{platform.upper()}:{mode}] {device_name} ({os_version}) -> {status} ===")
    print(f"  RHI={m['rhi']} | SP={m['shader_platform']} | GPU={m['gpu']} | Nanite={m['nanite_active']} ({m['nanite_mode']}) | LumenGI={m['lumen_gi']}")
    print(f"  Samples={m['sample_count']} | AvgFPS={m['avg_fps']} | AvgMs={m['avg_frame_ms']} | GpuMs={m['avg_gpu_ms']} | PeakMB={m['peak_used_mb']} | Res={m['res']}")
    if parsed["errors"]:
        print(f"  ERRORS ({len(parsed['errors'])}):")
        for err in parsed["errors"][:10]:
            print(f"    [{err['type']}] {err['line']}")
    return summary


def write_markdown_report(results, md_path):
    lines = [
        "# UE 5.9 MobileParityBench — BrowserStack Device Matrix Report",
        "",
        "| Platform | Mode | Device | OS | Status | ShaderPlatform | GPU | Nanite | LumenGI | Avg FPS | Avg ms | GPU ms | Peak MB | Res | Errors |",
        "|---|---|---|---|---|---|---|---|---|---:|---:|---:|---:|---|---:|",
    ]

    for r in results:
        plat = r.get("platform", "?").upper()
        mode = r.get("mode", "both")
        dev = r.get("device", "?")
        osv = r.get("os_version", "?")
        if "error" in r and "metrics" not in r:
            lines.append(f"| {plat} | {mode} | {dev} | {osv} | ERROR | - | - | - | - | - | - | - | - | - | {r['error'][:60]} |")
            continue

        m = r.get("metrics", {})
        nanite_str = f"{m.get('nanite_active', '?')} ({m.get('nanite_mode', '?')})"
        lines.append(
            f"| {plat} | {mode} | {dev} | {osv} | {r.get('status', '?')} | {m.get('shader_platform') or '-'} | "
            f"{m.get('gpu') or '-'} | {nanite_str} | {m.get('lumen_gi') if m.get('lumen_gi') is not None else '-'} | "
            f"{m.get('avg_fps') if m.get('avg_fps') is not None else '-'} | "
            f"{m.get('avg_frame_ms') if m.get('avg_frame_ms') is not None else '-'} | "
            f"{m.get('avg_gpu_ms') if m.get('avg_gpu_ms') is not None else '-'} | "
            f"{m.get('peak_used_mb') if m.get('peak_used_mb') is not None else '-'} | "
            f"{m.get('res') or '-'} | {len(r.get('errors', []))} |"
        )

    lines.append("")
    lines.append("## Per-Device Capability Census & Links")
    lines.append("")
    for r in results:
        plat = r.get("platform", "?").upper()
        mode = r.get("mode", "both")
        dev = r.get("device", "?")
        osv = r.get("os_version", "?")
        lines.append(f"### [{plat}:{mode}] {dev} ({osv}) — {r.get('status', 'ERROR')}")
        if r.get("browser_url"):
            lines.append(f"- Dashboard: {r['browser_url']}")
        if r.get("video_url"):
            lines.append(f"- Video: {r['video_url']}")
        if r.get("screenshots"):
            lines.append(f"- Screenshots: {', '.join(os.path.basename(p) for p in r['screenshots'])}")
        if r.get("caps_lines"):
            lines.append("- Startup Capability Census:")
            lines.append("```text")
            for cl in r["caps_lines"][:10]:
                lines.append(cl)
            lines.append("```")
        if r.get("errors"):
            lines.append(f"- Fatal / GPU Errors ({len(r['errors'])}):")
            lines.append("```text")
            for err in r["errors"][:15]:
                lines.append(f"[{err['type']}] {err['line']}")
            lines.append("```")
        if r.get("error"):
            lines.append(f"- Session Error: `{r['error']}`")
        lines.append("")

    with open(md_path, "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print(f"[BrowserStack] Wrote Markdown report -> {md_path}")


def parse_device_specs(args):
    jobs = []

    def infer_platform(raw_spec):
        lower = raw_spec.lower()
        if lower.startswith("android:"):
            return "android", raw_spec[len("android:"):]
        if lower.startswith("ios:"):
            return "ios", raw_spec[len("ios:"):]
        if args.apk and not args.ipa:
            return "android", raw_spec
        if args.ipa and not args.apk:
            return "ios", raw_spec
        if "iphone" in lower or "ipad" in lower:
            return "ios", raw_spec
        return "android", raw_spec

    for spec in (args.devices or []):
        plat, rest = infer_platform(spec)
        if ":" not in rest:
            raise ValueError(f"Invalid device spec '{spec}'. Expected 'Device:OS' or 'android:Device:OS' / 'ios:Device:OS'.")
        dev, ver = rest.rsplit(":", 1)
        jobs.append((plat, dev.strip(), ver.strip()))

    for spec in (args.android_devices or []):
        dev, ver = spec.rsplit(":", 1)
        jobs.append(("android", dev.strip(), ver.strip()))

    for spec in (args.ios_devices or []):
        dev, ver = spec.rsplit(":", 1)
        jobs.append(("ios", dev.strip(), ver.strip()))

    if not jobs:
        if args.apk:
            jobs.extend([
                ("android", "Samsung Galaxy S24", "14.0"),
                ("android", "Google Pixel 9", "15.0"),
            ])
        if args.ipa:
            jobs.extend([
                ("ios", "iPhone 15 Pro", "17"),
                ("ios", "iPhone 16 Pro", "18"),
            ])

    return jobs


def main():
    parser = argparse.ArgumentParser(description="Run UE 5.9 MobileParityBench on BrowserStack App Automate (Android & iOS).")
    parser.add_argument("--apk", help="Path to Android .apk binary")
    parser.add_argument("--ipa", help="Path to iOS .ipa binary")
    parser.add_argument("--app-url-android", help="Pre-uploaded BrowserStack bs:// URL for Android")
    parser.add_argument("--app-url-ios", help="Pre-uploaded BrowserStack bs:// URL for iOS")
    parser.add_argument("--modes", nargs="+", default=["both"], choices=list(MODE_LAUNCH_ARGS.keys()),
                        help="Feature isolation and quality-tier modes to run per device (default: both)")
    parser.add_argument("--out-dir", required=True, help="Directory for screenshots, logs, JSON and Markdown reports")
    parser.add_argument("--duration", type=int, default=45, help="Session capture duration in seconds (default: 45)")
    parser.add_argument("--devices", nargs="+", help="Device specs: 'Device:OS' or 'android:Device:OS' / 'ios:Device:OS'")
    parser.add_argument("--android-devices", nargs="+", help="Explicit Android devices ('Device:OS')")
    parser.add_argument("--ios-devices", nargs="+", help="Explicit iOS devices ('Device:OS')")
    parser.add_argument("--project-name", default="UE59-MobileParityBench")
    parser.add_argument("--build-name", default="MobileParityBench-Matrix")
    parser.add_argument("--launch-arg", action="append", default=[], help="Extra launch CLI arg passed to app (repeatable)")
    args = parser.parse_args()

    if not args.apk and not args.ipa and not args.app_url_android and not args.app_url_ios:
        parser.error("Provide at least one of --apk, --ipa, --app-url-android, or --app-url-ios")

    jobs = parse_device_specs(args)
    user, key = load_browserstack_creds()

    app_urls = {}
    if args.app_url_android:
        app_urls["android"] = args.app_url_android
    elif args.apk:
        app_urls["android"] = upload_app(args.apk, user, key)
    if args.app_url_ios:
        app_urls["ios"] = args.app_url_ios
    elif args.ipa:
        app_urls["ios"] = upload_app(args.ipa, user, key)

    results = []
    for plat, dev, ver in jobs:
        if plat not in app_urls:
            msg = f"No binary uploaded for platform '{plat}' (missing --{'apk' if plat == 'android' else 'ipa'})"
            print(f"[BrowserStack] SKIP {dev} ({ver}): {msg}", file=sys.stderr)
            results.append({"platform": plat, "mode": "both", "device": dev, "os_version": ver, "status": "SKIPPED", "error": msg})
            continue
        for mode in args.modes:
            try:
                res = run_device_session(
                    plat, app_urls[plat], dev, ver, args.duration, args.out_dir,
                    user, key, args.project_name, args.build_name, args.launch_arg, mode=mode,
                )
                results.append(res)
            except Exception as e:
                print(f"[BrowserStack] ERROR on [{plat.upper()}:{mode}] {dev} ({ver}): {e}", file=sys.stderr)
                results.append({"platform": plat, "mode": mode, "device": dev, "os_version": ver, "status": "ERROR", "error": str(e)})

    os.makedirs(args.out_dir, exist_ok=True)
    json_path = os.path.join(args.out_dir, "matrix_report.json")
    with open(json_path, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=2)
    print(f"[BrowserStack] Wrote JSON report -> {json_path}")

    md_path = os.path.join(args.out_dir, "matrix_report.md")
    write_markdown_report(results, md_path)


if __name__ == "__main__":
    main()
