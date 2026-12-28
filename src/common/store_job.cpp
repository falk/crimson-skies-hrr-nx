#include "store_job.h"
#include "store_import.h"

#include <windows.h>
#include <shellapi.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <thread>

#include "app/app.h"
#include "core/log.h"

extern const char kImageSha1[];  // the xbe recompiled into this executable, written by CMake

namespace fs = std::filesystem;

namespace store_job {

namespace {

std::mutex g_mu;  // g_message, g_iso
std::string g_message;
fs::path g_iso;
std::atomic<bool> g_running{false}, g_failed{false}, g_cancel{false};
std::atomic<double> g_progress{0};
std::thread g_thread;

std::string Utf8(const fs::path& p) {
    std::u8string u = p.u8string();
    return std::string(reinterpret_cast<const char*>(u.data()), u.size());
}

void Options(store_import::Options& o) {
    o.xbe_sha1.push_back(kImageSha1);
    for (auto& [xbe, sha] : app::kGame.releases)
        if (std::string_view(xbe) == "default.xbe") o.xbe_sha1.push_back(sha);
    o.cancel = &g_cancel;
    o.log = [](const std::string& s) { LOGR("store import: %s", s.c_str()); };
}

fs::path Dest() {
    fs::path d = app::DefaultGamePath();
    return d.empty() ? app::ExeDir() / "assets" : d;
}

void Say(const std::string& s) {
    std::lock_guard<std::mutex> lock(g_mu);
    g_message = s;
}

store_import::Result Do(const fs::path& package, bool verify_only, bool print) {
    store_import::Options opt;
    try {
        Options(opt);
    } catch (...) {
        store_import::Result r;
        r.status = store_import::Status::WriteFailed;
        r.message = "The import could not be set up.";
        return r;
    }
    opt.verify_only = verify_only;
    opt.progress = [&](uint64_t done, uint64_t total) {
        double f = total ? double(done) / double(total) : 0;
        g_progress = f;
        char b[96];
        std::snprintf(b, sizeof b, "Converting %d%%", int(f * 100));
        Say(b);
        if (print) std::printf("progress %.3f %s\n", f, b), std::fflush(stdout);
    };
    LOGR("store import: %s %s", verify_only ? "checking" : "importing", Utf8(package).c_str());
    store_import::Result r;
    try {
        r = store_import::Import(package, Dest(), opt);
    } catch (const std::exception& ex) {
        r.status = store_import::Status::WriteFailed;
        r.message = std::string("The import stopped unexpectedly: ") + ex.what();
    }
    LOGR("store import: status %d: %s", int(r.status), r.message.c_str());
    return r;
}

// the package named after --import-store (or --game), else the one found on this PC
fs::path Named(const wchar_t* flag) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    fs::path given;
    if (argv) {
        for (int i = 1; i < argc; i++) {
            std::wstring a = argv[i];
            std::wstring f = flag;
            if (a == f && i + 1 < argc && std::wstring(argv[i + 1]).rfind(L"--", 0) != 0) given = argv[i + 1];
            else if (a.rfind(f + L"=", 0) == 0) given = a.substr(f.size() + 1);
        }
        LocalFree(argv);
    }
    return given;
}

}  // namespace

// a whole argument, not a piece of a path
bool HasFlag(const wchar_t* flag) {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool found = false;
    for (int i = 1; argv && i < argc; i++)
        if (std::wstring(argv[i]) == flag || std::wstring(argv[i]).rfind(std::wstring(flag) + L"=", 0) == 0) found = true;
    if (argv) LocalFree(argv);
    return found;
}

bool Wanted() { return HasFlag(L"--import-store"); }

int Run(std::string& image) {
    std::freopen("NUL", "w", stderr);  // the log also writes to stderr: the output is only our own lines
    fs::path given = Named(L"--import-store"), package = store_import::ResolvePackage(given);
    if (given.empty()) {
        auto found = store_import::FindInstalls();
        if (!found.empty()) package = found.front();
    }
    if (package.empty()) {
        std::printf("progress 1.000 Failed: no Xbox Store package of the game was found. Pass the DefaultPackage file.\n");
        return 1;
    }
    bool verify = HasFlag(L"--verify-only");
    store_import::Result r = Do(package, verify, true);
    bool ok = r.status == store_import::Status::Ok;
    if (ok && !verify) image = Utf8(r.iso);
    std::printf("progress 1.000 %s%s\n", ok ? "" : "Failed: ", r.message.c_str());
    return ok ? 0 : 1;
}

bool FromGameArgument(std::string& game_path) {
    if (game_path.empty()) return false;
    fs::path package = store_import::ResolvePackage(fs::u8path(game_path));
    if (package.empty()) return false;
    store_import::Result r = Do(package, false, false);
    if (r.status != store_import::Status::Ok) {
        std::wstring text(r.message.begin(), r.message.end());
        int n = MultiByteToWideChar(CP_UTF8, 0, r.message.c_str(), -1, nullptr, 0);
        text.assign(size_t(n > 0 ? n - 1 : 0), L'\0');
        if (n > 0) MultiByteToWideChar(CP_UTF8, 0, r.message.c_str(), -1, text.data(), n);
        MessageBoxW(nullptr, text.c_str(), L"Crimson Skies: Xbox Store import", MB_OK | MB_ICONERROR);
        std::exit(1);
    }
    game_path = Utf8(r.iso);
    return true;
}

bool Start(const fs::path& package) {
    if (g_running.exchange(true)) return false;
    if (g_thread.joinable()) g_thread.join();
    g_failed = false;
    g_cancel = false;
    g_progress = 0;
    try {
        Say("Checking the package...");
    g_thread = std::thread([package] {
        try {
            store_import::Result r = Do(package, false, false);
            {
                std::lock_guard<std::mutex> lock(g_mu);
                g_message = r.message;
                g_iso = r.status == store_import::Status::Ok ? r.iso : fs::path();
            }
            g_failed = r.status != store_import::Status::Ok && r.status != store_import::Status::Cancelled;
        } catch (...) {
            g_failed = true;
        }
        g_running = false;
    });
    } catch (...) {
        Say("The import could not be started.");
        g_failed = true;
        g_running = false;
        return false;
    }
    return true;
}

void Cancel() { g_cancel = true; }
void Shutdown() {
    g_cancel = true;
    if (g_thread.joinable()) g_thread.join();
}
bool Running() { return g_running; }
double Progress() { return g_progress; }
std::string Message() {
    std::lock_guard<std::mutex> lock(g_mu);
    return g_message;
}
bool Failed() { return g_failed; }
bool TakeDone(fs::path& iso) {
    if (g_running) return false;
    std::lock_guard<std::mutex> lock(g_mu);
    if (g_iso.empty()) return false;
    iso = g_iso;
    g_iso.clear();
    return true;
}

}  // namespace store_job
