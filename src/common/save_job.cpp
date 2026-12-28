#include "save_job.h"
#include "save_import.h"

#ifndef NOMINMAX
#define NOMINMAX  // the runtime headers use std::min and std::max
#endif
#include <windows.h>
#include <shellapi.h>

#include <cstdlib>
#include <fstream>
#include <string>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace fs = std::filesystem;

namespace save_job {

namespace {

fs::path g_source;

// a request left by the setup step, one line: the folder (UTF-8), empty for the Store's
fs::path Pending() { return app::ExeDir() / "save-import.pending"; }

bool HasArgument(const wchar_t* name) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; i++)
        if (std::wstring(argv[i]) == name) found = true;
    if (argv) LocalFree(argv);
    return found;
}

// --import-save [folder] on the command line
bool Argument(fs::path& source) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--import-save") {
            found = true;
            if (i + 1 < argc && std::wstring(argv[i + 1]).rfind(L"--", 0) != 0) source = argv[i + 1];
        } else if (a.rfind(L"--import-save=", 0) == 0) {
            found = true;
            source = a.substr(14);
        }
    }
    if (argv) LocalFree(argv);
    return found;
}

void Tell(const std::wstring& text, UINT icon) {
    MessageBoxW(nullptr, text.c_str(), L"Crimson Skies: import a save", MB_OK | MB_SETFOREGROUND | MB_TOPMOST | icon);
}

}  // namespace

void Request(const fs::path& source) { g_source = source; }
bool Requested() { return !g_source.empty(); }

void Defer() {
    fs::path source;
    if (!HasArgument(L"--prepare")) return;
    if (!Argument(source)) {  // unticked since: the request goes
        std::error_code ec;
        fs::remove(Pending(), ec);
        return;
    }
    std::u8string u = source.u8string();
    std::ofstream(Pending(), std::ios::binary | std::ios::trunc) << std::string(u.begin(), u.end()) << "\n";
}

fs::path FindStore() {
    const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
    if (!local) return {};
    for (auto& wgs : save_import::FindStoreSaves(local)) {
        std::vector<std::string> why;
        if (save_import::HasSaves(wgs, 0x4D530021, &why)) return wgs;
        for (auto& line : why) LOGR("save import: Store folder: %s", line.c_str());
    }
    return {};
}

void Loaded() {
    fs::path source = g_source;
    g_source.clear();
    bool chosen = !source.empty();  // the launcher's row: always answered
    if (!chosen) {
        std::error_code ec;
        std::ifstream pending(Pending(), std::ios::binary);
        if (pending) {
            std::string line;
            std::getline(pending, line);
            pending.close();
            fs::remove(Pending(), ec);  // once
            chosen = true;              // the player ticked it: answered, like the launcher's row
            try {
                source = fs::path(std::u8string(line.begin(), line.end()));
            } catch (const std::exception&) {
                return LOGR("save import: the pending request is damaged");
            }
        } else if (HasArgument(L"--relaunched") || !Argument(source)) {
            return;
        }
        if (source.empty()) source = FindStore();
        if (source.empty()) {  // none usable: import from what is there, so the log says why
            const wchar_t* local = _wgetenv(L"LOCALAPPDATA");
            auto found = local ? save_import::FindStoreSaves(local) : std::vector<fs::path>();
            if (!found.empty()) source = found.front();
        }
    }
    uint32_t cert = kernel::R32(0x10118);  // XBE header: the certificate
    if (source.empty()) return Tell(L"No Xbox Store saves were found on this PC.", MB_ICONWARNING);
    if (!cert) return;
    uint8_t key[16];
    std::memcpy(key, kernel::HostPtr(cert + 0xC0), sizeof key);
    std::wstring hdd = app::Instance() > 1 ? L"hdd" + std::to_wstring(app::Instance()) : L"hdd";  // as main.cpp
    save_import::Report r = save_import::Import(source, app::ExeDir() / hdd, kernel::R32(cert + 8), key, chosen);
    for (auto& line : r.lines) LOGR("save import: %s", line.c_str());
    LOGR("save import: %d imported, %d already there, %d kept, %d failed", r.imported, r.present, r.conflicts, r.failed);
    if (!r.Found()) return Tell(L"No saves of this game were found in that folder.", MB_ICONWARNING);
    if (!chosen && !r.imported && !r.conflicts && !r.failed) return;  // nothing new: no box at every start with --import-save
    std::wstring text = std::to_wstring(r.imported) + L" save(s) imported.";
    if (r.imported) text += L" Pick the player in Select a Player.";
    if (r.present) text += L"\n\n" + std::to_wstring(r.present) + L" save(s) were imported before.";
    if (r.conflicts)
        text += L"\n\n" + std::to_wstring(r.conflicts) +
                L" save(s) were not imported: a different save of the same player is already here and was left alone.";
    if (r.failed) text += L"\n\n" + std::to_wstring(r.failed) + L" save(s) could not be imported; see the log.";
    Tell(text, r.failed || r.conflicts ? MB_ICONWARNING : MB_ICONINFORMATION);
}

}  // namespace save_job
