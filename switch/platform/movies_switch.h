#pragma once

#include <cstdint>

namespace gpu::movies {

// The movie player's XYZRHW, diffuse, UV triangle strip.
struct Vertex {
    float x, y, z, rhw;
    uint32_t color;
    float u, v;
};
static_assert(sizeof(Vertex) == 28);

// Fit the picture before the title draws subtitles. Returns the aspect to present.
float FitPicture(Vertex (&quad)[4]);

}  // namespace gpu::movies
