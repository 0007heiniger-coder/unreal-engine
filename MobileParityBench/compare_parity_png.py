#!/usr/bin/env python3
"""Pixel-by-pixel PNG parity comparator for UE 5.9 MobileParityBench.

Uses Pillow + NumPy when installed, with a pure-Python stdlib (struct + zlib)
PNG decoder & encoder fallback so it runs in any Python 3 environment with
zero external dependencies.

Reports dimensions, exact-match %, mean absolute error (0-255), max channel
diff, RMSE, PSNR (dB), per-channel MAE, and optionally saves an amplified
visual diff PNG image.
"""

import argparse
import json
import math
import os
import struct
import sys
import zlib

try:
    from PIL import Image as _PILImage
except ImportError:
    _PILImage = None

try:
    import numpy as _np
except ImportError:
    _np = None


PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _paeth_predictor(a, b, c):
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _decode_png_pure(path):
    """Decode non-interlaced 8-bit PNG into (width, height, rgb_bytes)."""
    with open(path, "rb") as f:
        data = f.read()

    if not data.startswith(PNG_SIGNATURE):
        raise ValueError(f"{path}: Not a valid PNG file")

    pos = 8
    width = height = bit_depth = color_type = interlace = None
    idat_parts = []
    palette = None

    while pos + 8 <= len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        ctype = data[pos + 4:pos + 8]
        chunk_data = data[pos + 8:pos + 8 + length]
        pos += 12 + length

        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, flt, interlace = struct.unpack(">IIBBBBB", chunk_data)
            if comp != 0 or flt != 0:
                raise ValueError(f"{path}: Unsupported PNG compression/filter method")
            if interlace != 0:
                raise ValueError(f"{path}: Interlaced PNG not supported in pure-Python fallback (install Pillow)")
            if bit_depth != 8:
                raise ValueError(f"{path}: Only 8-bit PNG supported in pure-Python fallback (got {bit_depth}-bit)")
        elif ctype == b"PLTE":
            palette = chunk_data
        elif ctype == b"IDAT":
            idat_parts.append(chunk_data)
        elif ctype == b"IEND":
            break

    if width is None or height is None:
        raise ValueError(f"{path}: Missing IHDR chunk")

    bpp_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if color_type not in bpp_map:
        raise ValueError(f"{path}: Unsupported PNG color_type={color_type}")
    bpp = bpp_map[color_type]
    stride = width * bpp

    raw = zlib.decompress(b"".join(idat_parts))
    expected_len = height * (1 + stride)
    if len(raw) < expected_len:
        raise ValueError(f"{path}: Truncated IDAT stream ({len(raw)} < {expected_len})")

    recon = bytearray(height * stride)
    src = 0
    for y in range(height):
        flt_type = raw[src]
        src += 1
        row_off = y * stride
        prev_off = (y - 1) * stride

        if flt_type == 0:  # None
            recon[row_off:row_off + stride] = raw[src:src + stride]
        elif flt_type == 1:  # Sub
            for x in range(stride):
                a = recon[row_off + x - bpp] if x >= bpp else 0
                recon[row_off + x] = (raw[src + x] + a) & 0xFF
        elif flt_type == 2:  # Up
            for x in range(stride):
                b = recon[prev_off + x] if y > 0 else 0
                recon[row_off + x] = (raw[src + x] + b) & 0xFF
        elif flt_type == 3:  # Average
            for x in range(stride):
                a = recon[row_off + x - bpp] if x >= bpp else 0
                b = recon[prev_off + x] if y > 0 else 0
                recon[row_off + x] = (raw[src + x] + ((a + b) >> 1)) & 0xFF
        elif flt_type == 4:  # Paeth
            for x in range(stride):
                a = recon[row_off + x - bpp] if x >= bpp else 0
                b = recon[prev_off + x] if y > 0 else 0
                c = recon[prev_off + x - bpp] if (y > 0 and x >= bpp) else 0
                recon[row_off + x] = (raw[src + x] + _paeth_predictor(a, b, c)) & 0xFF
        else:
            raise ValueError(f"{path}: Invalid PNG filter type {flt_type} on row {y}")
        src += stride

    if color_type == 2:  # RGB
        return width, height, bytes(recon)

    rgb = bytearray(width * height * 3)
    if color_type == 6:  # RGBA -> drop A
        rgb[0::3] = recon[0::4]
        rgb[1::3] = recon[1::4]
        rgb[2::3] = recon[2::4]
    elif color_type == 0:  # Grayscale
        rgb[0::3] = recon
        rgb[1::3] = recon
        rgb[2::3] = recon
    elif color_type == 4:  # Gray+Alpha
        gray = recon[0::2]
        rgb[0::3] = gray
        rgb[1::3] = gray
        rgb[2::3] = gray
    elif color_type == 3:  # Indexed PLTE
        if not palette:
            raise ValueError(f"{path}: Indexed PNG missing PLTE chunk")
        out_i = 0
        for idx in recon:
            p_off = idx * 3
            rgb[out_i:out_i + 3] = palette[p_off:p_off + 3]
            out_i += 3

    return width, height, bytes(rgb)


def _encode_png_pure(path, width, height, rgb_bytes):
    """Write 8-bit RGB PNG using pure-Python stdlib struct + zlib."""
    def make_chunk(chunk_type, payload):
        crc = zlib.crc32(chunk_type + payload) & 0xFFFFFFFF
        return struct.pack(">I", len(payload)) + chunk_type + payload + struct.pack(">I", crc)

    ihdr = struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)
    stride = width * 3
    scanlines = bytearray(height * (1 + stride))
    dst = 0
    for y in range(height):
        scanlines[dst] = 0  # Filter None
        dst += 1
        row_start = y * stride
        scanlines[dst:dst + stride] = rgb_bytes[row_start:row_start + stride]
        dst += stride

    compressed = zlib.compress(bytes(scanlines), level=6)
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    with open(path, "wb") as f:
        f.write(PNG_SIGNATURE)
        f.write(make_chunk(b"IHDR", ihdr))
        f.write(make_chunk(b"IDAT", compressed))
        f.write(make_chunk(b"IEND", b""))


def load_rgb(path):
    if _PILImage is not None:
        img = _PILImage.open(path).convert("RGB")
        w, h = img.size
        return w, h, img.tobytes()
    return _decode_png_pure(path)


def save_rgb(path, width, height, rgb_bytes):
    parent = os.path.dirname(os.path.abspath(path))
    if parent:
        os.makedirs(parent, exist_ok=True)
    if _PILImage is not None:
        img = _PILImage.frombytes("RGB", (width, height), rgb_bytes)
        img.save(path, format="PNG")
    else:
        _encode_png_pure(path, width, height, rgb_bytes)


def compare_images(path_a, path_b, diff_out=None, amplify=8.0):
    wa, ha, bytes_a = load_rgb(path_a)
    wb, hb, bytes_b = load_rgb(path_b)
    if (wa, ha) != (wb, hb):
        raise ValueError(f"Dimension mismatch: {path_a} is {wa}x{ha}, {path_b} is {wb}x{hb}")

    num_pixels = wa * ha

    if _np is not None:
        arr_a = _np.frombuffer(bytes_a, dtype=_np.uint8).reshape((ha, wa, 3)).astype(_np.int16)
        arr_b = _np.frombuffer(bytes_b, dtype=_np.uint8).reshape((ha, wa, 3)).astype(_np.int16)
        diff = _np.abs(arr_a - arr_b)

        max_per_pixel = diff.max(axis=2)
        exact_pixels = int(_np.count_nonzero(max_per_pixel == 0))
        within_1_pixels = int(_np.count_nonzero(max_per_pixel <= 1))
        within_2_pixels = int(_np.count_nonzero(max_per_pixel <= 2))

        mae = float(diff.mean())
        mae_r = float(diff[:, :, 0].mean())
        mae_g = float(diff[:, :, 1].mean())
        mae_b = float(diff[:, :, 2].mean())
        max_diff = int(diff.max())
        mse = float((diff.astype(_np.float64) ** 2).mean())
        rmse = math.sqrt(mse)
        psnr = float("inf") if mse == 0.0 else (20.0 * math.log10(255.0 / rmse))

        if diff_out:
            amp = _np.clip(diff.astype(_np.float32) * float(amplify), 0, 255).astype(_np.uint8)
            save_rgb(diff_out, wa, ha, amp.tobytes())
    else:
        exact_pixels = 0
        within_1_pixels = 0
        within_2_pixels = 0
        sum_r = sum_g = sum_b = 0
        sum_sq = 0
        max_diff = 0
        diff_buf = bytearray(len(bytes_a)) if diff_out else None

        for i in range(0, len(bytes_a), 3):
            dr = abs(bytes_a[i] - bytes_b[i])
            dg = abs(bytes_a[i + 1] - bytes_b[i + 1])
            db = abs(bytes_a[i + 2] - bytes_b[i + 2])

            m = dr if dr >= dg else dg
            if db > m:
                m = db

            if m == 0:
                exact_pixels += 1
                within_1_pixels += 1
                within_2_pixels += 1
            elif m <= 1:
                within_1_pixels += 1
                within_2_pixels += 1
            elif m <= 2:
                within_2_pixels += 1

            if m > max_diff:
                max_diff = m

            sum_r += dr
            sum_g += dg
            sum_b += db
            sum_sq += dr * dr + dg * dg + db * db

            if diff_buf is not None:
                diff_buf[i] = min(255, int(dr * amplify))
                diff_buf[i + 1] = min(255, int(dg * amplify))
                diff_buf[i + 2] = min(255, int(db * amplify))

        mae_r = sum_r / num_pixels
        mae_g = sum_g / num_pixels
        mae_b = sum_b / num_pixels
        mae = (sum_r + sum_g + sum_b) / (num_pixels * 3.0)
        mse = sum_sq / (num_pixels * 3.0)
        rmse = math.sqrt(mse)
        psnr = float("inf") if mse == 0.0 else (20.0 * math.log10(255.0 / rmse))

        if diff_out:
            save_rgb(diff_out, wa, ha, bytes(diff_buf))

    return {
        "image_a": path_a,
        "image_b": path_b,
        "width": wa,
        "height": ha,
        "total_pixels": num_pixels,
        "exact_match_pixels": exact_pixels,
        "exact_match_pct": round((exact_pixels * 100.0) / num_pixels, 4),
        "within_1_pct": round((within_1_pixels * 100.0) / num_pixels, 4),
        "within_2_pct": round((within_2_pixels * 100.0) / num_pixels, 4),
        "mae": round(mae, 6),
        "mae_rgb": [round(mae_r, 6), round(mae_g, 6), round(mae_b, 6)],
        "max_channel_diff": max_diff,
        "rmse": round(rmse, 6),
        "psnr_db": None if math.isinf(psnr) else round(psnr, 4),
        "psnr_inf": math.isinf(psnr),
        "diff_image": diff_out,
        "amplify": amplify if diff_out else None,
        "backend": "pil+numpy" if (_PILImage and _np) else ("numpy" if _np else ("pil" if _PILImage else "pure-python")),
    }


def main():
    parser = argparse.ArgumentParser(description="Compare two PNG screenshots pixel-by-pixel for rendering parity.")
    parser.add_argument("image_a", help="Reference PNG image path")
    parser.add_argument("image_b", help="Candidate PNG image path")
    parser.add_argument("--diff-out", help="Optional output path for amplified diff PNG")
    parser.add_argument("--amplify", type=float, default=8.0, help="Diff amplification multiplier (default: 8.0)")
    parser.add_argument("--json", dest="json_out", help="Optional path to write JSON metrics")
    parser.add_argument("--max-mae", type=float, default=None, help="Fail (exit 2) if MAE exceeds this value (0-255)")
    parser.add_argument("--min-psnr", type=float, default=None, help="Fail (exit 2) if PSNR (dB) is below this value")
    args = parser.parse_args()

    res = compare_images(args.image_a, args.image_b, diff_out=args.diff_out, amplify=args.amplify)
    psnr_str = "inf (identical)" if res["psnr_inf"] else f"{res['psnr_db']:.4f} dB"

    print(f"Parity Comparison ({res['backend']}):")
    print(f"  Image A          : {res['image_a']}")
    print(f"  Image B          : {res['image_b']}")
    print(f"  Dimensions       : {res['width']}x{res['height']} ({res['total_pixels']:,} px)")
    print(f"  Exact Match      : {res['exact_match_pct']:.4f}% ({res['exact_match_pixels']:,} / {res['total_pixels']:,})")
    print(f"  Within +/-1 / 2  : {res['within_1_pct']:.4f}% / {res['within_2_pct']:.4f}%")
    print(f"  Mean Abs Error   : {res['mae']:.6f} / 255  (R={res['mae_rgb'][0]:.4f}, G={res['mae_rgb'][1]:.4f}, B={res['mae_rgb'][2]:.4f})")
    print(f"  Max Channel Diff : {res['max_channel_diff']} / 255")
    print(f"  RMSE             : {res['rmse']:.6f}")
    print(f"  PSNR             : {psnr_str}")
    if res["diff_image"]:
        print(f"  Diff Image ({args.amplify:.1f}x) : {res['diff_image']}")

    if args.json_out:
        with open(args.json_out, "w", encoding="utf-8") as f:
            json.dump(res, f, indent=2)

    failed = False
    if args.max_mae is not None and res["mae"] > args.max_mae:
        print(f"FAIL: MAE {res['mae']:.6f} > max-mae {args.max_mae}", file=sys.stderr)
        failed = True
    if args.min_psnr is not None and not res["psnr_inf"] and res["psnr_db"] < args.min_psnr:
        print(f"FAIL: PSNR {res['psnr_db']:.4f} dB < min-psnr {args.min_psnr} dB", file=sys.stderr)
        failed = True

    sys.exit(2 if failed else 0)


if __name__ == "__main__":
    main()
