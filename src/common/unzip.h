#pragma once
// Unpacks a zip with miniz (MIT, third_party/miniz): Wine and Proton have no tar.exe, so the updater cannot rely on it.
#include <filesystem>
#include <string>

namespace unzip {
// zip unpacked into dir; only: one member's (or folder's) path inside it, empty for all.
// Entry names may use '/' or '\' (zips of 1.18.3 and before use backslashes); names that leave dir, name a Windows
// device or clash are refused. Returns "" on success, else what went wrong.
std::string Extract(const std::filesystem::path& zip, const std::filesystem::path& dir, const std::wstring& only);
}  // namespace unzip
