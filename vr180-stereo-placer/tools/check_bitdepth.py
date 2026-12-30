#!/usr/bin/env python3
"""Compare two 16-bit PNG frames (e.g. from ffmpeg -pix_fmt rgb48be) inside the
same smooth background region to detect whether a Shotcut composite dropped
from 10-bit to 8-bit.

Uses a direct PNG chunk decoder (stdlib + zlib + NumPy) because Pillow converts
16-bit RGB PNGs silently to 8-bit uint8.
"""
import argparse
import struct
import zlib
import numpy as np


def _paeth(a: int, b: int, c: int) -> int:
    p = a + b - c
    pa = abs(p - a)
    pb = abs(p - b)
    pc = abs(p - c)
    if pa <= pb and pa <= pc:
        return a
    if pb <= pc:
        return b
    return c


def _unfilter_scanlines(raw: bytes, height: int, stride: int, bpp: int, max_rows: int = None) -> np.ndarray:
    rows = height if max_rows is None else min(height, max_rows)
    out = np.empty((rows, stride), dtype=np.uint8)
    pos = 0
    row_len = stride + 1
    for y in range(rows):
        filt = raw[pos]
        line = np.frombuffer(raw, dtype=np.uint8, count=stride, offset=pos + 1).copy()
        pos += row_len
        if filt == 0:
            out[y] = line
        elif filt == 1:  # Sub
            for i in range(bpp, stride):
                line[i] = (int(line[i]) + int(line[i - bpp])) & 0xFF
            out[y] = line
        elif filt == 2:  # Up
            if y > 0:
                out[y] = ((line.astype(np.uint16) + out[y - 1].astype(np.uint16)) & 0xFF).astype(np.uint8)
            else:
                out[y] = line
        elif filt == 3:  # Average
            prev = out[y - 1] if y > 0 else np.zeros(stride, dtype=np.uint8)
            for i in range(stride):
                a = int(line[i - bpp]) if i >= bpp else 0
                b = int(prev[i])
                line[i] = (int(line[i]) + ((a + b) >> 1)) & 0xFF
            out[y] = line
        elif filt == 4:  # Paeth
            prev = out[y - 1] if y > 0 else np.zeros(stride, dtype=np.uint8)
            for i in range(stride):
                a = int(line[i - bpp]) if i >= bpp else 0
                b = int(prev[i])
                c = int(prev[i - bpp]) if i >= bpp else 0
                line[i] = (int(line[i]) + _paeth(a, b, c)) & 0xFF
            out[y] = line
        else:
            raise ValueError(f"Unsupported PNG filter type {filt} at row {y}")
    return out


def load_png_exact(path: str, max_rows: int = None):
    """Load non-interlaced 8-bit or 16-bit PNG preserving native uint8/uint16 precision."""
    with open(path, "rb") as f:
        data = f.read()

    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{path} is not a PNG file")

    pos = 8
    idat_parts = []
    width = height = bit_depth = color_type = interlace = None

    while pos < len(data):
        length = struct.unpack(">I", data[pos:pos + 4])[0]
        ctype = data[pos + 4:pos + 8]
        cdata = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if ctype == b"IHDR":
            width, height, bit_depth, color_type, comp, flt, interlace = struct.unpack(">IIBBBBB", cdata)
            if comp != 0 or flt != 0 or interlace != 0:
                raise ValueError("Only standard non-interlaced PNGs are supported")
        elif ctype == b"IDAT":
            idat_parts.append(cdata)
        elif ctype == b"IEND":
            break

    channels_map = {0: 1, 2: 3, 4: 2, 6: 4}
    if color_type not in channels_map or bit_depth not in (8, 16):
        raise ValueError(f"Unsupported PNG format: bit_depth={bit_depth}, color_type={color_type}")

    channels = channels_map[color_type]
    bytes_per_sample = bit_depth // 8
    bpp = channels * bytes_per_sample
    stride = width * bpp

    raw = zlib.decompress(b"".join(idat_parts))
    expected = height * (stride + 1)
    if len(raw) != expected:
        raise ValueError(f"Unexpected decompressed PNG size: got {len(raw)}, expected {expected}")

    bytes_arr = _unfilter_scanlines(raw, height, stride, bpp, max_rows=max_rows)
    rows = bytes_arr.shape[0]
    if bit_depth == 16:
        arr = bytes_arr.view(dtype=">u2").astype(np.uint16).reshape((rows, width, channels))
    else:
        arr = bytes_arr.reshape((rows, width, channels))
    return arr, bit_depth


def analyze_patch(arr: np.ndarray, bit_depth: int):
    rgb = arr[..., :3]
    flat = rgb.reshape(-1, rgb.shape[-1])
    unique_rgb = len(np.unique(flat, axis=0))
    unique_ch = [len(np.unique(flat[:, c])) for c in range(flat.shape[1])]
    # Count exact 8-bit grid alignment when stored as 16-bit (n * 257 == (n << 8) | n)
    eight_bit_aligned = False
    if bit_depth == 16:
        vals = np.unique(flat)
        eight_bit_aligned = bool(np.all((vals % 257) == 0))
    return unique_rgb, unique_ch, eight_bit_aligned


def main():
    p = argparse.ArgumentParser(description="Detect 10-bit -> 8-bit compositing drops in two 16-bit PNGs.")
    p.add_argument("no_text_png", help="16-bit PNG frame with V1 only (before overlay)")
    p.add_argument("with_text_png", help="16-bit PNG frame with V1 + V2 overlay")
    p.add_argument("--box", nargs=4, type=int, metavar=("X", "Y", "W", "H"),
                   help="Crop box inside a smooth background region away from text")
    args = p.parse_args()

    max_rows = (args.box[1] + args.box[3]) if args.box else 256
    a, depth_a = load_png_exact(args.no_text_png, max_rows=max_rows)
    b, depth_b = load_png_exact(args.with_text_png, max_rows=max_rows)

    if depth_a != 16 or depth_b != 16:
        print(f"WARNING: Expected 16-bit PNGs (ffmpeg -pix_fmt rgb48be), got {depth_a}-bit and {depth_b}-bit.")

    h = min(a.shape[0], b.shape[0])
    w = min(a.shape[1], b.shape[1])
    if args.box:
        x, y, bw, bh = args.box
    else:
        x, y = 0, 0
        bw, bh = min(256, max(16, w // 8)), min(256, max(16, h // 8))

    crop_a = a[y:y + bh, x:x + bw]
    crop_b = b[y:y + bh, x:x + bw]
    if crop_a.size == 0 or crop_b.size == 0:
        raise SystemExit(f"Invalid --box {x} {y} {bw} {bh} for image size {w}x{h}")

    u_a, ch_a, align_a = analyze_patch(crop_a, depth_a)
    u_b, ch_b, align_b = analyze_patch(crop_b, depth_b)
    ratio = (u_b / u_a) if u_a > 0 else 1.0

    print(f"Patch tested      : x={x}, y={y}, w={bw}, h={bh}")
    print(f"V1 only           : {depth_a}-bit PNG | unique RGB={u_a} | per-channel={ch_a} | 8-bit grid={align_a}")
    print(f"V1 + V2 overlay   : {depth_b}-bit PNG | unique RGB={u_b} | per-channel={ch_b} | 8-bit grid={align_b}")
    print(f"Unique RGB ratio  : {ratio:.3f}")

    if align_b and not align_a:
        print("RESULT: Quantized to EXACT 8-bit grid during overlay (8-bit drop confirmed).")
    elif u_a >= 16 and ratio < 0.55:
        print("RESULT: LIKELY 8-BIT DROP (unique RGB values dropped sharply during overlay).")
    elif u_a < 16:
        print("RESULT: INCONCLUSIVE (patch is too flat; pick a smooth sky/wall gradient with --box).")
    else:
        print("RESULT: HIGH BIT DEPTH PRESERVED (no sharp drop in unique values).")


if __name__ == "__main__":
    main()
