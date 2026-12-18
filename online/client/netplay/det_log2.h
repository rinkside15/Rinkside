// Deterministic log2f for the recompiled vlogefp/vlogefp128 (NHLLEGACY_DET_LOG2).
//
// The SDK codegen emits each vlogefp lane as a plain `log2f(x)` call into the host CRT,
// whose results differ between Windows, Wine and Linux. With the CMake option on, this
// header is force-included (-include) into every generated source: the CRT math headers
// are pulled in first, so their declarations keep the real name, and the codegen's
// later `log2f(...)` calls then resolve to nhl_det_log2f (online/client/netplay/det_log2.cpp).
#pragma once

#include <cmath>
#include <math.h>

extern "C" float nhl_det_log2f(float x);

#define log2f nhl_det_log2f
