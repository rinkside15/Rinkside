// Checks online/client/netplay/det_log2.cpp (run tools/tests/test_det_log2.ps1). Scans every positive normal float:
// where the double result is farther than kBound from a rounding midpoint, the float it
// rounds to is the correctly rounded log2. Writes the rest (the ambiguous inputs), a share of
// the inputs where the CRT's log2f disagrees, and a spread sample to argv[1], one line each:
// "x_bits det_bits crt_bits double_bits". tools/tests/test_det_log2.py checks those lines
// against a 40-digit decimal reference.
#include <bit>
#include <cstdlib>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "online/client/netplay/det_log2.cpp"

namespace {

// Relative bound on Log2Double's error, from analysis rather than from the Python rows alone:
// |s| <= (sqrt2-1)/(sqrt2+1) = 0.1716, so the series tail after the s^23 term is below
// s2^12/25 ~ 2^-66 of s. The roundings that remain are the division, the final sum in
// atanh_s and the constant and product, each at most 2^-53 relative (the Horner part is
// <= 1% of s, so its roundings are negligible): atanh_s*2/ln2 is within ~2^-51. Adding e
// cannot amplify that: e == 0 adds nothing, and e != 0 leaves |log2 m| <= 0.5 with a
// result >= 0.5 (m in [sqrt(1/2), sqrt2)), so the relative error stays below 2^-50. The
// measured worst case is 2^-51.79. kBound = 2^-46 leaves 16x of margin on that bound.
constexpr double kBound = 0x1p-46;
constexpr uint32_t kSampleStride = 104729;  // ~20k spread inputs
constexpr uint64_t kCrtStride = 128;        // keep every 128th CRT disagreement

uint32_t Bits(float f) { return std::bit_cast<uint32_t>(f); }
float Float(uint32_t b) { return std::bit_cast<float>(b); }

void Check(bool ok, const char* what) {
  if (!ok) {
    std::printf("FAIL: %s\n", what);
    std::exit(1);
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  FILE* out = std::fopen(argv[1], "w");
  if (!out) return 2;

  // Edge cases.
  Check(Bits(nhl_det_log2f(1.0f)) == 0, "log2(1) == +0");
  for (int k = -126; k <= 127; ++k)
    Check(nhl_det_log2f(std::ldexp(1.0f, k)) == float(k), "log2(2^k) == k");
  Check(nhl_det_log2f(0.0f) == -INFINITY && nhl_det_log2f(-0.0f) == -INFINITY, "log2(+-0) == -inf");
  Check(nhl_det_log2f(Float(1)) == -INFINITY && nhl_det_log2f(Float(0x807FFFFF)) == -INFINITY,
        "denormals flush to -inf");
  Check(nhl_det_log2f(INFINITY) == INFINITY, "log2(inf) == inf");
  Check(Bits(nhl_det_log2f(-INFINITY)) == 0x7FC00000 && Bits(nhl_det_log2f(-1.0f)) == 0x7FC00000,
        "negative -> default NaN");
  Check(Bits(nhl_det_log2f(Float(0x7F800001))) == 0x7FC00001 &&
            Bits(nhl_det_log2f(Float(0xFFC00123))) == 0xFFC00123,
        "NaN in -> quieted NaN out");
  Check(nhl_det_log2f(Float(0x7F7FFFFF)) == 128.0f, "log2(FLT_MAX) rounds to 128");

  uint64_t n = 0, ambiguous = 0, crt_diff = 0, crt_wrong = 0;
  for (uint32_t b = 0x00800000; b < 0x7F800000; ++b) {
    const float x = Float(b);
    const double d = nhl::det::Log2Double(x);
    const float f = nhl_det_log2f(x);
    Check(f == float(d), "nhl_det_log2f == float(Log2Double)");
    const double up = (double(f) + double(std::nextafter(f, INFINITY))) / 2;
    const double dn = (double(f) + double(std::nextafter(f, -INFINITY))) / 2;
    const bool amb = std::fmin(std::fabs(d - up), std::fabs(d - dn)) <= std::fabs(d) * kBound;
    const float c = log2f(x);
    ++n;
    ambiguous += amb;
    bool keep = amb || b % kSampleStride == 0;
    if (Bits(c) != Bits(f)) {
      keep |= crt_diff++ % kCrtStride == 0;
      crt_wrong += !amb;
    }
    if (keep)
      std::fprintf(out, "%08x %08x %08x %016llx\n", b, Bits(f), Bits(c),
                   (unsigned long long)std::bit_cast<uint64_t>(d));
  }
  // A few hand-picked inputs near 1, where the result is tiny.
  for (uint32_t b : {0x3F7FFFFFu, 0x3F800001u, 0x3F7FFFFEu, 0x3F800002u, 0x3F3504F3u, 0x3FB504F3u})
    std::fprintf(out, "%08x %08x %08x %016llx\n", b, Bits(nhl_det_log2f(Float(b))),
                 Bits(log2f(Float(b))),
                 (unsigned long long)std::bit_cast<uint64_t>(nhl::det::Log2Double(Float(b))));
  std::fclose(out);

  std::printf("positive normal floats: %llu\n", (unsigned long long)n);
  std::printf("ambiguous (left to the decimal reference): %llu\n", (unsigned long long)ambiguous);
  std::printf("CRT log2f differs: %llu (%.4f%%), of which provably misrounded by the CRT: %llu\n",
              (unsigned long long)crt_diff, 100.0 * double(crt_diff) / double(n),
              (unsigned long long)crt_wrong);
  return 0;
}
