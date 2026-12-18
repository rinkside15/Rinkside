// Standalone check that a desync-trace body copy stops at the body's own size.
//   clang++ -std=c++20 -UNDEBUG tools/tests/test_trajectory_body.cpp -o %TEMP%\tb.exe && %TEMP%\tb.exe
#include "../../online/client/diagnostics/trajectory_body.h"

#include <cassert>
#include <cstdio>

using namespace nhl::trajectory;

static void Check(uint32_t vtable, uint32_t size) {
  uint8_t heap[512];
  std::memset(heap, 0xAA, sizeof(heap));  // the body, then its heap neighbours
  heap[0] = uint8_t(vtable >> 24), heap[1] = uint8_t(vtable >> 16), heap[2] = uint8_t(vtable >> 8), heap[3] = uint8_t(vtable);
  uint8_t out[256];
  std::memset(out, 0x55, sizeof(out));
  CopyBody(heap, out, sizeof(out));
  for (uint32_t i = 0; i < sizeof(out); ++i) assert(out[i] == (i < size ? heap[i] : 0));
}

int main() {
  Check(kSkelVtable, 0xD0);
  Check(kPuckVtable, 0xE0);
  Check(0x82000000, 0);  // an unknown type: nothing copied
  assert(BodySize(kSkelVtable) == 0xD0 && BodySize(kPuckVtable) == 0xE0);
  std::puts("trajectory body copy: ok");
  return 0;
}
