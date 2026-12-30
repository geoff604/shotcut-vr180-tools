#!/usr/bin/env python3
"""Cross-check Dubois Q14 integer coefficients & Rec.709 luma against float matrices."""
import math

DUBOIS_F = {
    "r": ( 0.456100,  0.500484,  0.176381, -0.0434706, -0.0879388, -0.00155529),
    "g": (-0.0400822,-0.0378246,-0.0157589, 0.378476,   0.733640,  -0.0184503),
    "b": (-0.0152161,-0.0205971,-0.00546856,-0.0721527,-0.112961,   1.226400),
}
DUBOIS_Q14 = {
    "r": ( 7473,  8200,  2890,  -712, -1441,   -25),
    "g": ( -657,  -620,  -258,  6201, 12020,  -302),
    "b": ( -249,  -337,   -90, -1182, -1851, 20093),
}
LUMA_Q14 = (3483, 11718, 1183)

def check():
    for ch in ("r", "g", "b"):
        for f, q in zip(DUBOIS_F[ch], DUBOIS_Q14[ch]):
            assert round(f * 16384) == q, f"Mismatch {ch}: {f}*16384={f*16384} vs {q}"

    assert sum(LUMA_Q14) == 16384, f"Luma Q14 sum = {sum(LUMA_Q14)}"

    # Check worst-case u16 intermediate overflow
    max_pos_u16 = max(sum(c for c in DUBOIS_Q14[ch] if c > 0) for ch in ("r", "g", "b")) * 65535 + 8192
    max_neg_u16 = min(sum(c for c in DUBOIS_Q14[ch] if c < 0) for ch in ("r", "g", "b")) * 65535
    assert max_pos_u16 < (1 << 31) - 1, f"Positive overflow: {max_pos_u16}"
    assert max_neg_u16 > -(1 << 31), f"Negative overflow: {max_neg_u16}"

    # Check max Q14 vs float error across a dense grid of 8-bit values
    max_err_u8 = 0
    max_err_u16 = 0
    vals8 = [0, 17, 64, 128, 191, 255]
    for lr in vals8:
        for lg in vals8:
            for lb in (0, 128, 255):
                for rr in (0, 128, 255):
                    for rg in (0, 128, 255):
                        for rb in (0, 128, 255):
                            for ch in ("r", "g", "b"):
                                cf = DUBOIS_F[ch]
                                cq = DUBOIS_Q14[ch]
                                vf = (cf[0]*lr + cf[1]*lg + cf[2]*lb + cf[3]*rr + cf[4]*rg + cf[5]*rb)
                                vf = max(0.0, min(255.0, vf))
                                vq = (cq[0]*lr + cq[1]*lg + cq[2]*lb + cq[3]*rr + cq[4]*rg + cq[5]*rb + 8192) >> 14
                                vq = max(0, min(255, vq))
                                max_err_u8 = max(max_err_u8, abs(vq - round(vf)))

    # Sample u16 extremes
    vals16 = [0, 16384, 32768, 49152, 65535]
    for lr in vals16:
        for rg in vals16:
            for ch in ("r", "g", "b"):
                cf = DUBOIS_F[ch]
                cq = DUBOIS_Q14[ch]
                vf = max(0.0, min(65535.0, cf[0]*lr + cf[4]*rg))
                vq = max(0, min(65535, (cq[0]*lr + cq[4]*rg + 8192) >> 14))
                max_err_u16 = max(max_err_u16, abs(vq - round(vf)))

    print(f"OK: Dubois Q14 coefficients exact; max u8 err={max_err_u8} LSB, max u16 sample err={max_err_u16} LSB")
    print(f"OK: u16 intermediate range [{max_neg_u16}, {max_pos_u16}] fits signed 32-bit int")

if __name__ == "__main__":
    check()
