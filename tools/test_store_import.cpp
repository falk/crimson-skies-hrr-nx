// Test harness for src/common/store_import.cpp: tools/test_store_import.ps1 builds and runs it (via work/store_import_test.py).
// usage: test_store_import <package> <dest dir> <accepted xbe sha1> [cancel_after_ms]
// prints "status=<n> <message>" and exits with the status number.
#include "store_import.h"

#include <chrono>
#include <cwchar>
#include <cstdio>
#include <thread>

int wmain(int argc, wchar_t** argv) {
    if (argc < 4) return 99;
    store_import::Options opt;
    char sha[64];
    std::snprintf(sha, sizeof sha, "%ls", argv[3]);
    opt.xbe_sha1.push_back(sha);
    std::atomic<bool> cancel{false};
    opt.cancel = &cancel;
    std::thread canceller;
    if (argc > 4 && wcscmp(argv[4], L"verify") == 0) opt.verify_only = true;
    else if (argc > 4) {
        int ms = _wtoi(argv[4]);
        canceller = std::thread([&, ms] {
            std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            cancel = true;
        });
    }
    store_import::Result r = store_import::Import(argv[1], argv[2], opt);
    if (canceller.joinable()) canceller.join();
    std::printf("status=%d already=%d %s | %ls\n", int(r.status), r.already ? 1 : 0, r.message.c_str(), r.iso.c_str());
    return int(r.status);
}
