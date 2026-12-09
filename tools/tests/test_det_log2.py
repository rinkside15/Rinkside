"""Checks the lines tools/tests/test_det_log2.cpp wrote against a 40-digit decimal log2.

Each line: x_bits det_bits crt_bits double_bits (hex). Fails if any det result is not the
correctly rounded float, or if Log2Double's error exceeds the bound the C++ scan assumed.
"""
import struct
import sys
from decimal import Decimal, getcontext

getcontext().prec = 40
LN2 = Decimal(2).ln()
BOUND = Decimal(2) ** -46


def f32(bits):
    return struct.unpack(">f", struct.pack(">I", bits))[0]


def f64(bits):
    return struct.unpack(">d", struct.pack(">Q", bits))[0]


def nearest_f32_bits(v):
    """The float nearest the Decimal v (ties never occur: log2 of a float is an integer or irrational)."""
    b = struct.unpack(">I", struct.pack(">f", float(v)))[0]
    candidates = [c for c in (b - 1, b, b + 1) if (c & 0x7F800000) != 0x7F800000]
    return min(candidates, key=lambda c: abs(Decimal(f32(c)) - v))


def main(path):
    rows = crt_wrong = det_wrong = 0
    worst = Decimal(0)
    for line in open(path):
        x, det, crt, dbl = (int(t, 16) for t in line.split())
        exact = Decimal(f32(x)).ln() / LN2
        want = nearest_f32_bits(exact) if exact != 0 else 0
        rows += 1
        if det != want:
            det_wrong += 1
            print(f"det misrounded: x={x:08x} det={det:08x} want={want:08x}")
        crt_wrong += crt != want
        if exact != 0:
            worst = max(worst, abs(Decimal(f64(dbl)) - exact) / abs(exact))
    print(f"checked {rows} inputs: det wrong {det_wrong}, CRT wrong {crt_wrong}")
    print(f"worst Log2Double relative error: 2^{float(worst.ln() / LN2):.2f}" if worst else
          "worst Log2Double relative error: 0")
    if det_wrong or worst > BOUND:
        sys.exit(1)


if __name__ == "__main__":
    main(sys.argv[1])
