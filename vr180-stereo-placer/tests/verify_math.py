#!/usr/bin/env python3
"""Unit tests for VR180 Stereo Placer ray-plane projection math & offset formulas."""
import math
import sys

def project_center_lon_lat(eye_x: float, yaw_deg: float, pitch_deg: float, dist_m: float):
    """Exact ray from eye (eye_x, 0, 0) to billboard center P0 at (yaw, pitch, dist)."""
    y = math.radians(yaw_deg)
    p = math.radians(pitch_deg)
    fwdx = math.cos(p) * math.sin(y)
    fwdy = math.sin(p)
    fwdz = math.cos(p) * math.cos(y)
    p0x, p0y, p0z = dist_m * fwdx, dist_m * fwdy, dist_m * fwdz
    vx, vy, vz = p0x - eye_x, p0y, p0z
    length = math.sqrt(vx * vx + vy * vy + vz * vz)
    lon = math.atan2(vx, vz)
    lat = math.asin(vy / length)
    return math.degrees(lon), math.degrees(lat)

def build_basis(yaw_deg: float, pitch_deg: float, roll_deg: float):
    y = math.radians(yaw_deg)
    p = math.radians(pitch_deg)
    r = math.radians(roll_deg)
    cy, sy = math.cos(y), math.sin(y)
    cp, sp = math.cos(p), math.sin(p)
    cr, sr = math.cos(r), math.sin(r)
    fwd = (cp * sy, sp, cp * cy)
    r2  = (cy, 0.0, -sy)
    u2  = (-sp * sy, cp, -sp * cy)
    rt  = tuple(r2[i] * cr - u2[i] * sr for i in range(3))
    up  = tuple(r2[i] * sr + u2[i] * cr for i in range(3))
    return rt, up, fwd

def dot(a, b):
    return sum(a[i] * b[i] for i in range(3))

def test_all():
    # 1. Orthonormality across arbitrary angles
    for yaw in (-80, -35, 0, 22.5, 75):
        for pitch in (-70, -20, 0, 15, 65):
            for roll in (-135, -30, 0, 45, 90):
                rt, up, fwd = build_basis(yaw, pitch, roll)
                assert abs(dot(rt, rt) - 1.0) < 1e-12
                assert abs(dot(up, up) - 1.0) < 1e-12
                assert abs(dot(fwd, fwd) - 1.0) < 1e-12
                assert abs(dot(rt, up)) < 1e-12
                assert abs(dot(rt, fwd)) < 1e-12
                assert abs(dot(up, fwd)) < 1e-12

    # 2. Positive yaw turns RIGHT, positive pitch tilts UP
    lon, lat = project_center_lon_lat(0.0, 20.0, 15.0, 3.0)
    assert lon > 0 and lat > 0, f"Unexpected yaw/pitch sign: {lon}, {lat}"

    # 3. Positive clockwise viewer-relative roll rotates UP -> RIGHT, RIGHT -> DOWN
    rt, up, _ = build_basis(0.0, 0.0, 90.0)
    assert abs(up[0] - 1.0) < 1e-12 and abs(up[1]) < 1e-12, f"Unexpected up after +90 roll: {up}"
    assert abs(rt[1] + 1.0) < 1e-12 and abs(rt[0]) < 1e-12, f"Unexpected rt after +90 roll: {rt}"

    # 4. Crossed disparity at finite distance: Left eye shifts RIGHT (+), Right eye shifts LEFT (-)
    ipd = 0.063
    for d in (1.0, 1.5, 2.0, 3.0, 5.0):
        lon_l, _ = project_center_lon_lat(-0.5 * ipd, 0.0, 0.0, d)
        lon_r, _ = project_center_lon_lat(+0.5 * ipd, 0.0, 0.0, d)
        expected = math.degrees(math.atan(ipd / (2.0 * d)))
        assert abs(lon_l - expected) < 1e-9
        assert abs(lon_r + expected) < 1e-9

    # 5. Infinity lock (IPD = 0) yields zero disparity
    lon_l, _ = project_center_lon_lat(0.0, 0.0, 0.0, 1.0)
    lon_r, _ = project_center_lon_lat(0.0, 0.0, 0.0, 1.0)
    assert lon_l == 0.0 and lon_r == 0.0

    # 6. Manual 8192x4096 pixel offset table check
    alpha = math.atan(0.063 / (2.0 * 3.0))
    dx_8k = round((8192 / (2.0 * math.pi)) * alpha)
    assert dx_8k == 14, f"Expected 14px at 3.0m on 8192x4096, got {dx_8k}"

    # 7. Closer distance increases disparity monotonically
    prev = 0.0
    for d in (10.0, 5.0, 3.0, 2.0, 1.5, 1.0):
        lon_l, _ = project_center_lon_lat(-0.5 * ipd, 0.0, 0.0, d)
        assert lon_l > prev
        prev = lon_l

    print("All 7 VR180 Stereo Placer math verification suites passed.")

if __name__ == "__main__":
    test_all()
