// NHL_CP_PROF=1: sampling profiler of the GPU command-processor thread (see cp_prof.cpp).
#pragma once

namespace nhl::dev {

// Call from the command-processor thread (cheap after the first call). Starts the
// sampler on first use when NHL_CP_PROF is set; does nothing otherwise.
void CpProfRegister();

}  // namespace nhl::dev
