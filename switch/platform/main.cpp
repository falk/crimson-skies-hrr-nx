// The Switch build: the recompiled game, the SDK kernel, D3D8 and DirectSound, drawn with deko3d.
//
// sdmc:/switch/crimsonskies/crimsonskies.nro, the game's files (default.xbe and its folders) in
// sdmc:/switch/crimsonskies/game, saves in sdmc:/switch/crimsonskies/hdd.
// Run from the homebrew menu (as an application: hold R over a game), or with nxlink -s crimsonskies.nro [NAME=value]:
// the log then streams back over nxlink. NAME=value arguments, and lines of env.txt beside the nro, go into the
// environment before boot.
#include <netinet/in.h>
#include <switch.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <string>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/kernel.h"
#include "switch_clocks.h"

namespace platform {
[[noreturn]] void Relaunch(const char* exe);
[[noreturn]] void CleanExit(const char* next, const char* argv);  // clean_exit.cpp
void StartProfiler();  // profiler.cpp
}

namespace gpu {
void ShutdownForExit();  // deko3d_backend.cpp
}

namespace {

bool g_sockets = false;
std::string g_self;  // this NRO's path, as the loader gave it
std::atomic<bool> g_relaunch{false};  // a guest thread asked to start this NRO again: the main thread returns to the loader

void ReadEnvFile(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "r");
    if (!f) return;
    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        line[std::strcspn(line, "\r\n")] = 0;
        if (char* eq = std::strchr(line, '='); eq && eq != line && line[0] != '#') {
            *eq = 0;
            setenv(line, eq + 1, 0);
        }
    }
    std::fclose(f);
}

std::vector<uint8_t> ReadFile(const std::string& path) {
    std::vector<uint8_t> data;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return data;
    std::setvbuf(f, nullptr, _IONBF, 0);  // in one read
    struct stat st {};
    if (fstat(fileno(f), &st) == 0 && st.st_size > 0) {
        data.resize(size_t(st.st_size));
        data.resize(std::fread(data.data(), 1, data.size(), f));
    }
    std::fclose(f);
    return data;
}

// a message on the console screen until a button is pressed, for a missing game when no log is watched
void Fail(const char* text) {
    LOGE("%s", text);
    logx::Flush();
    consoleInit(nullptr);
    std::printf("Crimson Skies\n\n%s\n\nPress + to exit.\n", text);
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    while (appletMainLoop()) {
        padUpdate(&pad);
        if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break;
        consoleUpdate(nullptr);
    }
    consoleExit(nullptr);
}

}  // namespace

// the title relaunching itself (a new profile, a game started: a reboot with launch data). The main thread returns to
// the homebrew loader, which starts this NRO again with the same arguments (clean_exit.cpp), and boot picks up the
// launch data kernel persisted. Without a loader (an emulator) the process ends and the next start reads it the same way.
// Called on a guest thread, which waits here until the main thread pauses it.
[[noreturn]] void platform::Relaunch(const char* exe) {
    if (std::strcmp(exe, app::kGame.images.begin()->second) != 0) LOGE("relaunch: %s is not part of this build", exe);
    LOGI("relaunch: %s again", g_self.empty() ? "the program" : g_self.c_str());
    g_relaunch = true;
    for (;;) svcSleepThread(1'000'000'000);
}

extern "C" {

// sockets only for nxlink: a launch from the menu logs to svcOutputDebugString
void userAppInit(void) {
    if (__nxlink_host.s_addr && R_SUCCEEDED(socketInitializeDefault())) {
        g_sockets = true;
        if (nxlinkStdio() >= 0) return;
    }
    consoleDebugInit(debugDevice_SVC);
}

void userAppExit(void) {
    platform::CloseClocks();
    if (g_sockets) socketExit();
}

}  // extern "C"

int main(int argc, char** argv) {
    std::set_terminate([] {
        try {
            if (auto e = std::current_exception()) std::rethrow_exception(e);
            LOGE("terminate: no exception");
        } catch (const std::exception& e) {
            LOGE("terminate: %s", e.what());
        } catch (...) {
            LOGE("terminate: an exception of another type");
        }
        logx::Flush();
        std::_Exit(3);
    });
    if (argc > 0 && argv[0] && std::strncmp(argv[0], "sdmc:/", 6) == 0) g_self = argv[0];
    const std::string root = app::ExeDir().string();
    mkdir(root.c_str(), 0777);
    for (int i = 1; i < argc; i++)
        if (std::strchr(argv[i], '=')) putenv(argv[i]);
    ReadEnvFile(root + "/env.txt");
    // guest memory in 2 MB blocks: the default lands most of it on 4 KB pages, one TLB entry each. XBE_MEM_BLOCKS=0
    // restores those
    setenv("XBE_MEM_BLOCKS", "1", 0);
    chdir(root.c_str());
    const std::string game = root + "/game";
    setenv("GAME_DIR", game.c_str(), 1);

    logx::Init(root + "/logs", app::kGame.log);
    LOGI("crimsonskies: %s, log %s", game.c_str(), g_sockets ? "over nxlink" : "to the debug output");
    platform::ReportClocks();
    platform::StartProfiler();
    if (appletGetAppletType() != AppletType_Application && appletGetAppletType() != AppletType_SystemApplication)
        LOGW("crimsonskies: started as an applet, memory is short: hold R over a game in the HOME menu instead");
    input::Init();
    app::Load();
    if (app::kGame.init) app::kGame.init();

    // The title truncates this Z: file on boot, then seeks on the same handle to save and
    // reload a 14 MiB mission arena plus its header. Persistent saves live on U:.
    kernel::g_scratch_capacity = [](const char* name) -> size_t {
        return std::strcmp(name, "Z:\\checkpoint.dat") == 0 ? 15u << 20 : 0;
    };

    std::vector<uint8_t> xbe = ReadFile(game + "/" + IMAGE_XBE);
    if (xbe.empty()) {
        Fail("No game found: put default.xbe and the game's folders in sdmc:/switch/crimsonskies/game.");
        return 1;
    }
    if (!kernel::Boot(std::move(xbe), IMAGE_XBE, game, root + "/hdd")) {
        Fail("The game failed to start. Check the game files and launch in application mode.");
        return 1;
    }

    // the main thread keeps the applet messages (focus, exit requests) flowing
    auto next_clocks = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (appletMainLoop()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        logx::Flush();
        if (g_relaunch) platform::CleanExit(g_self.empty() ? nullptr : g_self.c_str(), static_cast<const char*>(envGetArgv()));
        if (std::chrono::steady_clock::now() >= next_clocks) {
            platform::ReportClocks();
            next_clocks = std::chrono::steady_clock::now() + std::chrono::seconds(2);
        }
    }
    LOGI("crimsonskies: exit requested");
    logx::Flush();
    gpu::ShutdownForExit();
    std::_Exit(0);  // the guest threads never return
}
