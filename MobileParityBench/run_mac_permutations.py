#!/usr/bin/env python3
"""Run all 11 MobileParityBench quality/feature permutations locally on macOS Metal SM6.

Captures deterministic Frame-120 screenshots (at 1468x746 to match iPhone 15/16 aspect),
parses MobileParityBench telemetry (FPS, GPU ms, CPU ms, Peak RAM), and runs pixel-by-pixel
PSNR/MAE comparisons against the Desktop Epic reference (`both` and `lumen_only`).
"""

import argparse
import json
import os
import re
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path("/Users/juminoz/CascadeProjects/unreal-engine")
EDITOR_BIN = ROOT / "Engine/Binaries/Mac/UnrealEditor.app/Contents/MacOS/UnrealEditor"
UPROJECT = ROOT / "MobileParityBench/MobileParityBench.uproject"
COMPARE_SCRIPT = ROOT / "MobileParityBench/compare_parity_png.py"

sys.path.insert(0, str(ROOT / "MobileParityBench"))
from run_browserstack_matrix import MODE_LAUNCH_ARGS, parse_telemetry_and_errors

MODE_ORDER = [
    "both",
    "lumen_only",
    "nanite_only",
    "lumen_high",
    "both_medium",
    "lumen_medium_refl",
    "lumen_medium",
    "both_mobile_low",
    "lumen_mobile_low",
    "baseline",
    "baseline_mobile",
]

MODE_META = {
    "both": ("T4-Full (Epic)", "sg=3 Epic", "ON", "GI@3 (SPG 16x)", "ON (Full)", "VSM", "TSR 200%"),
    "lumen_only": ("T4-Lumen (Epic)", "sg=3 Epic", "OFF", "GI@3 (SPG 16x)", "ON (Full)", "VSM", "TSR 200%"),
    "nanite_only": ("T4-Nanite (Epic)", "sg=3 Epic", "ON", "OFF", "OFF", "VSM", "TSR 200%"),
    "lumen_high": ("T3 (Lumen High)", "sg.GI=2 Refl=2", "OFF", "GI@2 (SPG 32x)", "ON (High)", "VSM", "TSR 100%"),
    "both_medium": ("T2+Nanite (Medium)", "sg.GI=1 Refl=1", "ON", "GI@1 (IFG 64)", "OFF", "VSM", "TSR 100%"),
    "lumen_medium_refl": ("T2+Refl (Medium)", "sg.GI=1 Refl=1", "OFF", "GI@1 (IFG 64)", "ON (Med)", "CSM", "TSR 100%"),
    "lumen_medium": ("T2 (Lumen Medium)", "sg.GI=1 Refl=1", "OFF", "GI@1 (IFG 64)", "OFF", "CSM", "TSR 100%"),
    "both_mobile_low": ("T1+Nanite (Mob Low)", "sg.GI=1 Custom", "ON", "GI@1 (IFG 48/8)", "OFF", "CSM", "TSR 100%"),
    "lumen_mobile_low": ("T1 (Mob Lumen Low)", "sg.GI=1 Custom", "OFF", "GI@1 (IFG 48/8)", "OFF", "CSM", "TSR 100%"),
    "baseline": ("T0 (Epic Deferred)", "sg=3 Epic", "OFF", "OFF", "OFF (SSR)", "CSM", "TSR 200%"),
    "baseline_mobile": ("T0-Mob (Clean Def)", "Mobile Tuned", "OFF", "OFF", "OFF", "CSM", "TSR 100%"),
}


def run_mode(mode, out_dir, resx, resy, frame, force=False):
    png_path = out_dir / f"mac_{mode}.png"
    log_path = out_dir / f"mac_{mode}.log"
    if not force and png_path.exists() and log_path.exists():
        print(f"\n>>> Reusing existing capture for mode: {mode} ({MODE_META[mode][0]})", flush=True)
        log_text = log_path.read_text(errors="replace")
        rc = 0
        elapsed = 0.0
    else:
        if png_path.exists():
            png_path.unlink()

        extra_args = MODE_LAUNCH_ARGS[mode]
        cmd = [
            str(EDITOR_BIN),
            str(UPROJECT),
            "/Game/Maps/NaniteLumenBench",
            "-game",
            "-windowed",
            f"-ResX={resx}",
            f"-ResY={resy}",
            "-nosound",
            "-unattended",
            "-nopause",
            "-FreezeCamera",
            "-FixedCameraAngle=0",
            "-HideHUD",
            f"-AutoScreenshot={png_path}",
            f"-AutoScreenshotFrame={frame}",
            "-AutoExitAfterScreenshot",
            "-stdout",
            "-FullStdOutLogOutput",
            *extra_args,
        ]
        print(f"\n>>> Running Mac Metal SM6 mode: {mode} ({MODE_META[mode][0]})", flush=True)
        t0 = time.time()
        env = os.environ.copy()
        env["TOOLCHAINS"] = "com.apple.dt.toolchain.Metal"
        run_timeout = 900
        with open(log_path, "w") as lf:
            proc = subprocess.Popen(cmd, stdout=lf, stderr=subprocess.STDOUT, text=True, env=env)
            exit_seen_at = None
            while proc.poll() is None:
                now = time.time()
                if png_path.exists() and png_path.stat().st_size > 10000:
                    if exit_seen_at is None:
                        txt = log_path.read_text(errors="replace")
                        if "Exiting cleanly" in txt:
                            exit_seen_at = now
                    elif now - exit_seen_at > 5.0:
                        proc.terminate()
                        try:
                            proc.wait(timeout=5)
                        except subprocess.TimeoutExpired:
                            proc.kill()
                            proc.wait()
                        break
                if now - t0 > run_timeout:
                    proc.kill()
                    proc.wait()
                    break
                time.sleep(1.0)
            rc = 0 if (png_path.exists() and png_path.stat().st_size > 10000) else proc.returncode
        elapsed = time.time() - t0
        log_text = log_path.read_text(errors="replace")

    parsed = parse_telemetry_and_errors(log_text)
    metrics = parsed.get("metrics", {})
    samples = parsed.get("bench_samples", [])
    # Deduplicate stdout+LogTemp duplicate lines by Frame, keep steady pre-screenshot frames
    by_frame = {}
    for s in samples:
        fr = int(float(s.get("Frame", 0) or 0))
        by_frame[fr] = s
    ordered = [by_frame[k] for k in sorted(by_frame.keys())]
    steady = [s for s in ordered if 20 <= int(float(s.get("Frame", 0) or 0)) < frame]
    if not steady:
        steady = ordered[1:] if len(ordered) > 1 else ordered

    def _vals(key):
        out = []
        for s in steady:
            try:
                v = float(s.get(key))
                if v > 0:
                    out.append(v)
            except (TypeError, ValueError):
                pass
        return out

    fps_vals = _vals("FPS")
    gpu_vals = _vals("GpuMs")
    avg_ms_vals = _vals("AvgMs")
    min_ms_vals = _vals("MinMs")
    peak_ram = metrics.get("peak_used_mb")

    avg_fps = sum(fps_vals) / len(fps_vals) if fps_vals else metrics.get("avg_fps")
    avg_gpu = sum(gpu_vals) / len(gpu_vals) if gpu_vals else metrics.get("avg_gpu_ms")
    avg_ms = sum(avg_ms_vals) / len(avg_ms_vals) if avg_ms_vals else metrics.get("avg_frame_ms")
    min_ms = min(min_ms_vals) if min_ms_vals else None

    result = {
        "mode": mode,
        "tier": MODE_META[mode][0],
        "scalability": MODE_META[mode][1],
        "nanite": MODE_META[mode][2],
        "lumen_gi": MODE_META[mode][3],
        "lumen_refl": MODE_META[mode][4],
        "shadows": MODE_META[mode][5],
        "aa": MODE_META[mode][6],
        "rc": rc,
        "elapsed_s": round(elapsed, 1),
        "screenshot_exists": png_path.exists(),
        "screenshot": str(png_path),
        "steady_samples": len(steady),
        "avg_fps": round(avg_fps, 2) if avg_fps is not None else None,
        "avg_ms": round(avg_ms, 2) if avg_ms is not None else None,
        "min_ms": round(min_ms, 2) if min_ms is not None else None,
        "avg_gpu_ms": round(avg_gpu, 2) if avg_gpu is not None else None,
        "peak_ram_mb": round(peak_ram, 1) if peak_ram is not None else None,
        "nanite_active": metrics.get("nanite_active"),
        "lumen_gi_active": metrics.get("lumen_gi"),
        "errors": len(parsed.get("errors", [])),
    }
    print(
        f"    rc={rc} png={png_path.exists()} fps={result['avg_fps']} "
        f"avg_ms={result['avg_ms']} min_ms={result['min_ms']} gpu={result['avg_gpu_ms']}ms "
        f"ram={result['peak_ram_mb']}MB nanite={result['nanite_active']} lumen={result['lumen_gi_active']} errors={result['errors']}",
        flush=True,
    )
    return result


def compare_png(ref_path, test_path):
    if not (Path(ref_path).exists() and Path(test_path).exists()):
        return None
    proc = subprocess.run(
        [sys.executable, str(COMPARE_SCRIPT), str(ref_path), str(test_path), "--json"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    if proc.returncode != 0:
        return None
    try:
        return json.loads(proc.stdout)
    except Exception:
        return None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out-dir", default="/Users/juminoz/.gemini/antigravity/brain/93abd616-830f-42b1-8eff-64c1cd26fe9d/scratch/mac_permutations")
    ap.add_argument("--resx", type=int, default=1468)
    ap.add_argument("--resy", type=int, default=746)
    ap.add_argument("--frame", type=int, default=120)
    ap.add_argument("--modes", nargs="+", default=MODE_ORDER)
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    out_dir = Path(args.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    results = []
    for mode in args.modes:
        results.append(run_mode(mode, out_dir, args.resx, args.resy, args.frame, force=args.force))

    ref_both = out_dir / "mac_both.png"
    ref_lumen = out_dir / "mac_lumen_only.png"
    for r in results:
        if r["screenshot_exists"]:
            if ref_both.exists() and r["mode"] != "both":
                cmp_b = compare_png(ref_both, r["screenshot"])
                if cmp_b:
                    r["psnr_vs_both"] = round(cmp_b.get("psnr_db", 0.0), 2)
                    r["mae_vs_both"] = round(cmp_b.get("mae", 0.0), 2)
            if ref_lumen.exists() and r["mode"] != "lumen_only":
                cmp_l = compare_png(ref_lumen, r["screenshot"])
                if cmp_l:
                    r["psnr_vs_lumen"] = round(cmp_l.get("psnr_db", 0.0), 2)
                    r["mae_vs_lumen"] = round(cmp_l.get("mae", 0.0), 2)

    summary_path = out_dir / "summary.json"
    summary_path.write_text(json.dumps(results, indent=2))
    print("\n=== SUMMARY ===")
    for r in results:
        print(
            f"{r['mode']:18s} | {r['tier']:20s} | FPS={str(r['avg_fps']):>6s} | "
            f"GPU={str(r['avg_gpu_ms']):>5s}ms | RAM={str(r['peak_ram_mb']):>6s}MB | "
            f"PSNR_both={str(r.get('psnr_vs_both','-')):>6s} | MAE_both={str(r.get('mae_vs_both','-')):>5s}"
        )


if __name__ == "__main__":
    main()
