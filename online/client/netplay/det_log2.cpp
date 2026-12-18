// Correctly rounded log2f built from IEEE double +, -, * and / only (no libm), so every
// platform and CPU gives the same bits. See online/client/netplay/det_log2.h; tools/tests/test_det_log2.ps1 checks
// every positive float against a high-precision reference.

#include <bit>
#include <cstdint>

// Keep a*b+c as two roundings: the error bound below assumes it.
#pragma clang fp contract(off)

namespace nhl::det {

// log2(x) for a positive normal float, within about 2^-51 relative error.
double Log2Double(float x) {
  const uint32_t bits = std::bit_cast<uint32_t>(x);
  int e = int(bits >> 23) - 127;
  const uint32_t mant = bits & 0x7FFFFF;
  double m = std::bit_cast<float>(mant | 0x3F800000);  // [1, 2)
  if (mant > 0x3504F3) {  // m > sqrt(2): use [sqrt(1/2), sqrt(2)) so |s| stays small
    m *= 0.5;
    ++e;
  }
  // log2(m) = 2/ln2 * atanh(s), s = (m-1)/(m+1); m-1 and m+1 are exact in double.
  const double s = (m - 1.0) / (m + 1.0);
  const double s2 = s * s;  // <= 0.0295, so the series below is truncated at ~2^-60
  double p = 1.0 / 23;
  for (int k = 21; k >= 3; k -= 2) p = p * s2 + 1.0 / k;
  const double atanh_s = s + (s * s2) * p;
  return double(e) + atanh_s * 2.8853900817779268147;  // 2/ln2
}

}  // namespace nhl::det

// vlogefp semantics on top of log2f: denormal inputs are flushed (the codegen runs these
// sites in flush-to-zero mode), and NaNs follow the PowerPC rules (quiet the input NaN,
// default NaN 0x7FC00000) so the bits do not depend on the host.
extern "C" float nhl_det_log2f(float x) {
  const uint32_t bits = std::bit_cast<uint32_t>(x);
  const uint32_t mag = bits & 0x7FFFFFFF;
  if (mag > 0x7F800000) return std::bit_cast<float>(bits | 0x400000);
  if (mag < 0x00800000) return -__builtin_huge_valf();
  if (bits >> 31) return std::bit_cast<float>(0x7FC00000u);
  if (mag == 0x7F800000) return x;
  return float(nhl::det::Log2Double(x));
}
