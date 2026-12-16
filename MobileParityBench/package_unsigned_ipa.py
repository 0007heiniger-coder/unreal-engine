#!/usr/bin/env python3
"""
Assembles an unsigned iOS .ipa from a linked UE arm64 binary + staged cookeddata.
BrowserStack App Automate re-signs unsigned IPAs automatically upon upload.
"""

import argparse
import os
import plistlib
import shutil
import stat
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path


def main() -> int:
    parser = argparse.ArgumentParser(description="Package unsigned UE5 iOS .ipa")
    parser.add_argument("--repo-root", default="/Users/juminoz/CascadeProjects/unreal-engine")
    parser.add_argument("--project", default="MobileParityBench")
    parser.add_argument("--bundle-id", default="com.antigravity.mobileparitybench")
    parser.add_argument("--out-ipa", default="MobileParityBench/Saved/Packaged/IOS/MobileParityBench.ipa")
    parser.add_argument("--exe-name", default=None, help="Binary filename under Binaries/IOS/ (default: <project>)")
    args = parser.parse_args()

    root = Path(args.repo_root)
    proj = root / args.project
    exe_src = proj / "Binaries" / "IOS" / (args.exe_name or args.project)
    plist_src = proj / "Intermediate" / "IOS" / f"{args.project}-Info.plist"
    staged_dir = proj / "Saved" / "StagedBuilds" / "IOS"
    cooked_src = staged_dir / "cookeddata"
    cmdline_src = staged_dir / "uecommandline.txt"
    launch_src = root / "Engine" / "Build" / "IOS" / "Resources" / "Interface" / "LaunchScreen.storyboardc"
    privacy_src = root / "Engine" / "Build" / "IOS" / "Resources" / "UEMetadata" / "PrivacyInfo.xcprivacy"
    out_ipa = Path(args.out_ipa) if Path(args.out_ipa).is_absolute() else root / args.out_ipa

    for req in [exe_src, plist_src, cooked_src]:
        if not req.exists():
            print(f"ERROR: Missing required input: {req}", file=sys.stderr)
            return 1

    out_ipa.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="ue_ipa_") as tmp:
        payload_dir = Path(tmp) / "Payload"
        app_dir = payload_dir / f"{args.project}.app"
        app_dir.mkdir(parents=True)

        # 1. Executable
        exe_dst = app_dir / args.project
        shutil.copy2(exe_src, exe_dst)
        exe_dst.chmod(exe_dst.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

        # 2. Info.plist (merge required CFBundle/DT keys)
        with open(plist_src, "rb") as f:
            plist_data = plistlib.load(f)

        plist_data.update({
            "CFBundleDevelopmentRegion": "en",
            "CFBundleExecutable": args.project,
            "CFBundleIdentifier": args.bundle_id,
            "CFBundleInfoDictionaryVersion": "6.0",
            "CFBundleName": args.project,
            "CFBundlePackageType": "APPL",
            "CFBundleShortVersionString": "1.0",
            "CFBundleVersion": "1",
            "CFBundleSupportedPlatforms": ["iPhoneOS"],
            "DTPlatformName": "iphoneos",
            "DTSDKName": "iphoneos",
            "LSRequiresIPhoneOS": True,
            "MinimumOSVersion": "17.0",
            "UISupportedInterfaceOrientations": [
                "UIInterfaceOrientationLandscapeLeft",
                "UIInterfaceOrientationLandscapeRight",
            ],
        })
        with open(app_dir / "Info.plist", "wb") as f:
            plistlib.dump(plist_data, f, fmt=plistlib.FMT_BINARY)

        # 3. PkgInfo
        (app_dir / "PkgInfo").write_bytes(b"APPL????")

        # 4. LaunchScreen & PrivacyInfo & embedded frameworks (e.g. libmetalirconverter)
        if launch_src.exists():
            shutil.copytree(launch_src, app_dir / "LaunchScreen.storyboardc")
        if privacy_src.exists():
            shutil.copy2(privacy_src, app_dir / "PrivacyInfo.xcprivacy")

        ir_fw = root / "Engine" / "Intermediate" / "UnzippedFrameworks" / "libmetalirconverter" / "libmetalirconverter.embeddedframework" / "libmetalirconverter.framework"
        if ir_fw.exists():
            fw_dir = app_dir / "Frameworks"
            fw_dir.mkdir(exist_ok=True)
            shutil.copytree(ir_fw, fw_dir / "libmetalirconverter.framework")

        # 5. Staged cookeddata + uecommandline.txt
        shutil.copytree(cooked_src, app_dir / "cookeddata")
        if cmdline_src.exists():
            shutil.copy2(cmdline_src, app_dir / "uecommandline.txt")
        else:
            (app_dir / "uecommandline.txt").write_text(
                f'../../../{args.project}/{args.project}.uproject\n', encoding="utf-8"
            )

        # Also copy any extra staged top-level files (e.g. manifest/pak/etc.) if present
        for item in staged_dir.iterdir():
            if item.name in ("cookeddata", "uecommandline.txt", "Payload") or item.name.endswith(".app") or item.name.endswith(".ipa"):
                continue
            dst = app_dir / item.name
            if item.is_dir():
                shutil.copytree(item, dst, dirs_exist_ok=True)
            else:
                shutil.copy2(item, dst)

        # 6. Zip into .ipa using system zip (fast, preserves executable perms)
        if out_ipa.exists():
            out_ipa.unlink()
        subprocess.run(
            ["zip", "-qry", str(out_ipa), "Payload"],
            cwd=tmp,
            check=True,
        )

    size_mb = out_ipa.stat().st_size / (1024.0 * 1024.0)
    print(f"SUCCESS: Packaged unsigned IPA -> {out_ipa} ({size_mb:.1f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
