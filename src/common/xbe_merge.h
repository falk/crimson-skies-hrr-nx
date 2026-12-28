#pragma once
// Merges the game's title update (the Xbox Live download that adds the DLC's planes and modes) into the disc's own
// default.xbe, from the two files the player owns. The disc's program keeps its layout, so the port's hooks and
// config/game.toml still fit; what the update changed or added goes into two new sections, .updt and .updd.
//
// What to copy and which addresses to bring up to date is listed in config/title_update.txt, which holds addresses and
// sizes only, no byte of either program (docs/dlc-import.md). No Windows and no SDK in here: tools/test_xbe_merge.cpp
// builds it alone.
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace xbe_merge {

using Bytes = std::vector<uint8_t>;
using Sha1 = std::function<std::string(const Bytes&)>;  // lower case hex

// disc: any supported release's default.xbe; update: the title update's. Both and the result are checked against the
// list's SHA-1s. Returns "" on success, else what went wrong; out is only written on success.
std::string Apply(std::string_view list, const Bytes& disc, const Bytes& update, const Sha1& sha1, Bytes& out);

// the SHA-1 of the update's program the list was made for
std::string UpdateSha1(std::string_view list);

}  // namespace xbe_merge
