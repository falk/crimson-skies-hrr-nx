// The AI-upscaled movies (runtime/gpu/movies.cpp) decode MP4 through Windows Media Foundation: none on Horizon, so the
// Bink frames are always drawn as they are
#include "gpu/movies.h"

namespace gpu::movies {

void Opened(uint32_t, const char*) {}
void Closed(uint32_t) {}
bool IsMovie(uint32_t, uint32_t) { return false; }
bool Take(uint32_t, Frame&) { return false; }
uint32_t Shown() { return 0; }

}  // namespace gpu::movies
