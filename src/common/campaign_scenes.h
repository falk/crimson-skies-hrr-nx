#pragma once
// The landing and take-off scenes for the added planes (campaign_planes.h switches them; without that nothing changes).
// The hooks are in config/game.toml.
#include <cstdint>
#include <vector>

namespace campaign_scenes {

// is every place that is changed as in the known versions of the program, on its own or with the title update merged in
bool Fits(const std::vector<uint8_t>& xbe);
void Set(uint32_t planes);  // one bit for each plane (campaign_build.h) that is there

}  // namespace campaign_scenes
