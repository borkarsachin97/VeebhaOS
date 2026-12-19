#!/usr/bin/env python3
"""
VeebhaOS Visual Regression Diff Tool (standard-library BMP comparator)

Usage:
    python3 tools/ui_diff.py baseline.bmp candidate.bmp [--max-pct 0.5] [--out diff.bmp]
    python3 tools/ui_diff.py baseline_dir/ candidate_dir/ [--max-pct 0.5]

Supports 24-bit and 32-bit uncompressed BMP files (top-down or bottom-up).
Exits 0 if all compared frames are within threshold, 1 otherwise.

SPDX-License-Identifier: MIT
"""

import argparse
import os
import struct
import sys


def load_bmp(path):
    with open(path, "rb") as f:
        data = f.read()
    if len(data) < 54 or data[:2] != b"BM":
        raise ValueError(f"{path}: not a BMP file")
    pixel_off = struct.unpack_from("<I", data, 10)[0]
    w, h = struct.unpack_from("<ii", data, 18)
    bpp = struct.unpack_from("<H", data, 28)[0]
    comp = struct.unpack_from("<I", data, 30)[0]
    if comp != 0 or bpp not in (24, 32):
        raise ValueError(f"{path}: unsupported BMP format (bpp={bpp}, comp={comp})")
    top_down = h < 0
    h = abs(h)
    bytes_pp = bpp // 8
    stride = ((w * bytes_pp + 3) // 4) * 4
    pixels = []
    for y in range(h):
        sy = y if top_down else (h - 1 - y)
        row_off = pixel_off + sy * stride
        row = []
        for x in range(w):
            p = row_off + x * bytes_pp
            b, g, r = data[p], data[p + 1], data[p + 2]
            row.append((r, g, b))
        pixels.append(row)
    return w, h, pixels


def save_bmp(path, w, h, pixels):
    stride = ((w * 3 + 3) // 4) * 4
    pad = b"\x00" * (stride - w * 3)
    body = bytearray()
    for y in range(h - 1, -1, -1):
        for r, g, b in pixels[y]:
            body.extend((b, g, r))
        body.extend(pad)
    file_size = 54 + len(body)
    hdr = struct.pack("<2sIHHI", b"BM", file_size, 0, 0, 54)
    dib = struct.pack("<IiiHHIIiiII", 40, w, h, 1, 24, 0, len(body), 2835, 2835, 0, 0)
    with open(path, "wb") as f:
        f.write(hdr + dib + body)


def compare_pair(path_a, path_b, tol=0, out_path=None):
    wa, ha, pa = load_bmp(path_a)
    wb, hb, pb = load_bmp(path_b)
    if (wa, ha) != (wb, hb):
        return 100.0, wa * ha, wa * ha, f"size mismatch {wa}x{ha} vs {wb}x{hb}"
    total = wa * ha
    diff_px = 0
    diff_img = [] if out_path else None
    for y in range(ha):
        row = [] if out_path else None
        for x in range(wa):
            ra, ga, ba = pa[y][x]
            rb, gb, bb = pb[y][x]
            d = max(abs(ra - rb), abs(ga - gb), abs(ba - bb))
            if d > tol:
                diff_px += 1
                if out_path:
                    row.append((255, 0, 128))
            elif out_path:
                lum = (ra + ga + ba) // 6
                row.append((lum, lum, lum))
        if out_path:
            diff_img.append(row)
    if out_path and diff_px > 0:
        save_bmp(out_path, wa, ha, diff_img)
    pct = (diff_px * 100.0 / total) if total else 0.0
    return pct, diff_px, total, "ok"


def main():
    ap = argparse.ArgumentParser(description="Compare VeebhaOS BMP screenshots.")
    ap.add_argument("baseline", help="Baseline BMP file or directory")
    ap.add_argument("candidate", help="Candidate BMP file or directory")
    ap.add_argument("--tol", type=int, default=0, help="Per-channel tolerance (0..255)")
    ap.add_argument("--max-pct", type=float, default=0.0, help="Max allowed changed pixel %%")
    ap.add_argument("--out", help="Write visual diff BMP (single-file mode)")
    args = ap.parse_args()

    failed = False
    if os.path.isdir(args.baseline) and os.path.isdir(args.candidate):
        names = sorted(n for n in os.listdir(args.baseline) if n.lower().endswith(".bmp"))
        if not names:
            print("No .bmp files found in baseline directory", file=sys.stderr)
            return 1
        for name in names:
            pa = os.path.join(args.baseline, name)
            pb = os.path.join(args.candidate, name)
            if not os.path.exists(pb):
                print(f"[MISSING] {name}")
                failed = True
                continue
            pct, dpx, tot, note = compare_pair(pa, pb, args.tol)
            status = "PASS" if pct <= args.max_pct else "FAIL"
            if status == "FAIL":
                failed = True
            print(f"[{status}] {name}: {dpx}/{tot} px ({pct:.3f}%) [{note}]")
    else:
        pct, dpx, tot, note = compare_pair(args.baseline, args.candidate, args.tol, args.out)
        status = "PASS" if pct <= args.max_pct else "FAIL"
        if status == "FAIL":
            failed = True
        print(f"[{status}] {os.path.basename(args.candidate)}: {dpx}/{tot} px ({pct:.3f}%) [{note}]")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
