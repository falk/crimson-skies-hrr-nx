#pragma once
// Small helpers for reading files, shared by the DLC import and the campaign planes mod.
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

namespace file_tools {

// a whole file; false when it cannot be read
inline bool ReadFile(const std::filesystem::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff size = f.tellg();
    if (size < 0) return false;
    out.resize(size_t(size));
    f.seekg(0);
    return size == 0 || !f.read(reinterpret_cast<char*>(out.data()), size).fail();
}

// a little-endian number in a file, 0 past its end
inline uint32_t U32(const std::vector<uint8_t>& b, size_t at) {
    uint32_t v = 0;
    if (at <= b.size() && b.size() - at >= 4) std::memcpy(&v, b.data() + at, 4);
    return v;
}

}  // namespace file_tools
