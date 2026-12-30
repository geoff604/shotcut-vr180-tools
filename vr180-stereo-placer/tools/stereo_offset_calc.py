#!/usr/bin/env python3
"""CLI calculator for manual Shotcut dual-track VR180 stereo text offsets."""
import argparse
import math

PRESETS = [
    ("8192x4096", 8192, 4096),
    ("8640x4320", 8640, 4320),
    ("7680x3840", 7680, 3840),
    ("4096x2048", 4096, 2048),
]


def calc_offset(width: int, distance_m: float, ipd_mm: float = 63.0):
    if math.isinf(distance_m):
        alpha_rad = 0.0
    else:
        alpha_rad = math.atan((ipd_mm / 1000.0) / (2.0 * distance_m))
    alpha_deg = math.degrees(alpha_rad)
    dx_exact = (width / (2.0 * math.pi)) * alpha_rad
    dx = round(dx_exact)
    left_x = -(width // 4) + dx
    right_x = +(width // 4) - dx
    return {
        "alpha_deg": alpha_deg,
        "dx_exact": dx_exact,
        "dx": dx,
        "total_disparity_px": round(2.0 * dx_exact),
        "left_x": left_x,
        "right_x": right_x,
        "left_crop_x": 0,
        "right_crop_x": width // 2,
        "crop_w": width // 2,
    }


def match_subject_dx(width: int, z_xl: float, z_xr: float) -> float:
    return ((width / 2.0) - (z_xr - z_xl)) / 2.0


def main():
    p = argparse.ArgumentParser(description="VR180 SBS Shotcut stereo text offset calculator.")
    p.add_argument("--width", type=int, default=8192, help="Full SBS frame width (default: 8192)")
    p.add_argument("--distance", type=float, default=None, help="Target distance in meters (use 'inf' for infinity)")
    p.add_argument("--ipd", type=float, default=63.0, help="Viewer IPD in mm (default: 63.0)")
    p.add_argument("--table", action="store_true", help="Print the multi-resolution reference table")
    p.add_argument("--match", nargs=2, type=float, metavar=("Z_XL", "Z_XR"),
                   help="Compute per-eye Δx to match a real subject's L/R full-frame X coordinates")
    args = p.parse_args()

    if args.match is not None:
        z_xl, z_xr = args.match
        dx = match_subject_dx(args.width, z_xl, z_xr)
        print(f"Width: {args.width}px | Subject X: L={z_xl:.1f}, R={z_xr:.1f}")
        print(f"Matched per-eye shift Δx: {dx:+.2f} px (rounded: {round(dx):+d} px)")
        print(f"Left eye Pos X:  {-(args.width // 4) + round(dx)}")
        print(f"Right eye Pos X: {+(args.width // 4) - round(dx):+d}")
        return

    if args.table or args.distance is None:
        distances = [math.inf, 5.0, 3.0, 2.0, 1.5, 1.0]
        print(f"VR180 Stereo Offset Reference Table (IPD = {args.ipd:.1f} mm)")
        print(f"{'Distance':<10} {'Angle':>7}  {'8192x4096 (L/R)':>20}  {'8640x4320 (L/R)':>20}  {'7680 dx':>7}  {'4096 dx':>7}")
        print("-" * 82)
        for d in distances:
            d_label = "Infinity" if math.isinf(d) else f"{d:.1f} m"
            r8192 = calc_offset(8192, d, args.ipd)
            r8640 = calc_offset(8640, d, args.ipd)
            r7680 = calc_offset(7680, d, args.ipd)
            r4096 = calc_offset(4096, d, args.ipd)
            s8192 = f"{r8192['dx']}px ({r8192['left_x']}/{r8192['right_x']:+d})"
            s8640 = f"{r8640['dx']}px ({r8640['left_x']}/{r8640['right_x']:+d})"
            print(f"{d_label:<10} {r8192['alpha_deg']:>6.2f}°  {s8192:>20}  {s8640:>20}  {r7680['dx']:>5}px  {r4096['dx']:>5}px")
        return

    res = calc_offset(args.width, args.distance, args.ipd)
    d_str = "Infinity" if math.isinf(args.distance) else f"{args.distance:.2f} m"
    print(f"Resolution width: {args.width}px | Distance: {d_str} | IPD: {args.ipd:.1f} mm")
    print(f"  Eye convergence angle α : ±{res['alpha_deg']:.3f}°")
    print(f"  Per-eye shift Δx        : {res['dx_exact']:.2f} px (rounded: {res['dx']} px)")
    print(f"  Total disparity 2Δx     : {res['total_disparity_px']} px")
    print(f"  Left eye Position X     : {res['left_x']}")
    print(f"  Right eye Position X    : {res['right_x']:+d}")
    print(f"  Crop: Rectangle L / R   : x={res['left_crop_x']} / x={res['right_crop_x']}, w={res['crop_w']}")


if __name__ == "__main__":
    main()
