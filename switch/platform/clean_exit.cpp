// The return to the homebrew loader (hbloader) for a relaunch: the game reboots itself with launch data (a new
// profile, a game started), and the loader starts this NRO again in this same process (envSetNextLoad).
// Ending the process instead is reported as "closed because an error occurred", and the loader has no way back in.
//
// The loader reuses this process and its heap, so nothing may be left running or holding heap pages:
// - every thread but this one paused (threads cannot be ended from outside on Horizon), and its stack mirror
//   (svcMapMemory of heap pages, made by libnx's threadCreate) unmapped; the threads are found by wrapping libnx's
//   threadCreate and threadClose (-Wl,--wrap), which std::thread and pthreads go through too
// - the audio renderer closed (its memory pool is mapped by the service), after its thread ends on its own
// - the GPU idle and its device closed (nvdrv maps heap pages for every memory block)
// - the guest space's aliases of heap pages unmapped (kernel/memory.cpp)
// - sockets closed by userAppExit, the services by libnx's __appExit, then the return to the loader.
// The paused threads stay in the process (their count is logged against the process's limit); when too few are left
// for another run, the application closes instead (start it again: the launch data waits). A watchdog ends
// the process if the return has not happened within 5 s. After BLACK-XBERecomp's switch/headless/clean_exit.cpp.
#include <switch.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <unistd.h>

#include "core/log.h"
#include "kernel/memory.h"

extern "C" {
Result __real_svcSendSyncRequest(Handle session);
Result __real_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio, int cpuid);
Result __real_threadClose(Thread* t);
void __appExit(void);
void NX_NORETURN __nx_exit(Result rc, LoaderReturnFn retaddr);
extern u32 __nx_applet_exit_mode;
}

namespace gpu {
void StopWorkers();      // deko3d_backend.cpp
void ShutdownForExit();  // deko3d_backend.cpp
bool ParkRenderThread();  // sdk/runtime/gpu/render_thread.cpp
}
namespace audio {
void StopOutput();  // switch_audio.cpp
}

namespace {

// the threads libnx made for this program, not yet closed
constexpr int kMaxThreads = 512;
// threads an instance of the game needs (31 made, about 25 at once): with fewer left, no relaunch
constexpr s64 kThreadsForNext = 40;
Thread* g_threads[kMaxThreads];
int g_count = 0;
Mutex g_threads_lock = 0;

// once the other threads are paused: straight to the nxlink socket and the debug output, no locks
void Out(const char* fmt, ...) {
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    size_t len = n < int(sizeof(line)) ? size_t(n) : sizeof(line) - 1;
    write(STDOUT_FILENO, line, len);
    svcOutputDebugString(line, len);
}

// requests to the services (svcSendSyncRequest, every libnx IPC call) in flight; once g_closing is set, a thread other
// than the exiting one sleeps instead of starting one. A thread paused mid-request leaves it in flight while __appExit
// closes the session: Atmosphere's ams_mitm (in front of the SD card's file system) aborted on that and took the
// console down with it (fatal 0xFFE, "Cancelled" and "session closed" in its registers), at a relaunch while the game
// read files
std::atomic<int> g_ipc_in_flight{0};
std::atomic<bool> g_closing{false};
Handle g_exit_thread = INVALID_HANDLE;

std::atomic<bool> g_done{false};
Thread g_watchdog;

void Watchdog(void*) {
    for (int i = 0; i < 500 && !g_done; i++) svcSleepThread(10'000'000);
    if (!g_done) {
        Out("exit: no clean return within 5 s, ending the process\n");
        svcExitProcess();
    }
}

// heap pages the next program could not alias (memory.cpp's MapRun): any of the heap region not plain heap,
// read-write, without attributes or references, as the services leave it before they close (after chaostheory-nx)
void ReportLockedHeap() {
    u64 at = 0, size = 0;
    if (R_FAILED(svcGetInfo(&at, InfoType_HeapRegionAddress, CUR_PROCESS_HANDLE, 0)) ||
        R_FAILED(svcGetInfo(&size, InfoType_HeapRegionSize, CUR_PROCESS_HANDLE, 0)))
        return;
    int shown = 0;
    for (u64 end = at + size; at < end && shown < 24;) {
        MemoryInfo mi{};
        u32 pi = 0;
        if (R_FAILED(svcQueryMemory(&mi, &pi, at)) || !mi.size) break;
        bool plain = mi.type == MemType_Unmapped ||
                     (mi.type == MemType_Heap && !mi.attr && mi.perm == Perm_Rw && !mi.ipc_refcount && !mi.device_refcount);
        if (!plain) {
            Out("exit: heap %llX+%llX type %X attr %X perm %X ipc %u device %u\n", (unsigned long long)mi.addr,
                (unsigned long long)mi.size, mi.type, mi.attr, mi.perm, mi.ipc_refcount, mi.device_refcount);
            shown++;
        }
        at = mi.addr + mi.size;
    }
    if (!shown) Out("exit: the heap is all plain\n");
}

}  // namespace

extern "C" {

__attribute__((used)) Result __wrap_svcSendSyncRequest(Handle session) {
    g_ipc_in_flight.fetch_add(1);
    if (g_closing.load() && threadGetCurHandle() != g_exit_thread) {
        g_ipc_in_flight.fetch_sub(1);
        for (;;) svcSleepThread(1'000'000'000);  // paused by CleanExit
    }
    Result rc = __real_svcSendSyncRequest(session);
    g_ipc_in_flight.fetch_sub(1);
    return rc;
}

__attribute__((used)) Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack_mem, size_t stack_sz, int prio, int cpuid) {
    Result rc = __real_threadCreate(t, entry, arg, stack_mem, stack_sz, prio, cpuid);
    if (R_SUCCEEDED(rc)) {
        mutexLock(&g_threads_lock);
        if (g_count < kMaxThreads) g_threads[g_count++] = t;
        mutexUnlock(&g_threads_lock);
    }
    return rc;
}

__attribute__((used)) Result __wrap_threadClose(Thread* t) {
    Result rc = __real_threadClose(t);
    if (R_SUCCEEDED(rc)) {
        mutexLock(&g_threads_lock);
        for (int i = 0; i < g_count; i++)
            if (g_threads[i] == t) {
                g_threads[i] = g_threads[--g_count];
                break;
            }
        mutexUnlock(&g_threads_lock);
    }
    return rc;
}

}  // extern "C"

namespace platform {

// on the main thread (the one the loader entered, which the next program takes as its own): never returns.
// next: the NRO the loader starts next with its argument string, or null for the loader's default (hbmenu)
void NX_NORETURN CleanExit(const char* next, const char* argv) {
    LoaderReturnFn back = envGetExitFuncPtr();
    // SetThreadActivity, UnmapMemory, CloseHandle: the loader must allow them (any other SVC ends the process)
    if (!back || envIsNso() || !envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x05)) {
        LOGE("exit: no loader to return to, start it again");
        logx::Flush();
        svcExitProcess();
    }
    logx::Flush();

    // the watchdog first: every step after may hang (a renderer that stops signalling, a service close)
    if (R_SUCCEEDED(__real_threadCreate(&g_watchdog, Watchdog, nullptr, nullptr, 0x4000, 0x2B, -2)))
        threadStart(&g_watchdog);

    // the audio thread ends on its own, while the guest threads (its mixer's callers) still run
    audio::StopOutput();

    // the render thread stops between batches first: paused inside deko3d it would hold the locks the device's
    // destruction takes (and it makes GPU submissions, requests to a service, which the drain below would block)
    if (!gpu::ParkRenderThread()) Out("exit: the render thread did not stop between batches\n");
    gpu::StopWorkers();

    // no request to a service left in flight: new ones wait, the ones under way finish (at most 1 s, inside the watchdog's 5)
    g_exit_thread = threadGetCurHandle();
    g_closing.store(true);
    int in_flight = 0;
    for (int i = 0; i < 1000 && (in_flight = g_ipc_in_flight.load()) > 0; i++) svcSleepThread(1'000'000);
    if (in_flight > 0) Out("exit: %d requests to services still in flight\n", in_flight);

    // every other thread paused, then given a moment to leave the cores it runs on
    Thread* self = threadGetSelf();
    mutexLock(&g_threads_lock);
    int paused = 0;
    for (int i = 0; i < g_count; i++) {
        Thread* t = g_threads[i];
        if (t == self || t == &g_watchdog) continue;
        if (R_SUCCEEDED(svcSetThreadActivity(t->handle, ThreadActivity_Paused))) paused++;
    }
    const int threads = g_count;
    mutexUnlock(&g_threads_lock);
    svcSleepThread(20'000'000);
    Out("exit: %d of %d threads paused\n", paused, threads);

    // the GPU: idle, then the device closed (and with it every GPU mapping of heap pages)
    gpu::ShutdownForExit();

    // the guest space's aliases of heap pages
    const bool mem_ok = mem::Shutdown();

    // the threads' stack mirrors (svcMapMemory of heap pages) and handles; the threads stay paused
    int unmapped = 0;
    for (int i = 0; i < g_count; i++) {
        Thread* t = g_threads[i];
        if (t == self || t == &g_watchdog || !t->stack_mirror) continue;
        MemoryInfo mi{};
        u32 pi = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, u64(t->stack_mirror))) && mi.addr == u64(t->stack_mirror) &&
            mi.type == MemType_MappedMemory && R_SUCCEEDED(svcUnmapMemory(t->stack_mirror, t->stack_mem, mi.size)))
            unmapped++;
        svcCloseHandle(t->handle);
    }
    g_count = 0;

    // how many threads the paused ones leave the next programs
    s64 used = 0, limit = 0;
    Handle rl = INVALID_HANDLE;
    u64 rlh = 0;
    if (envIsSyscallHinted(0x30) && envIsSyscallHinted(0x31) &&
        R_SUCCEEDED(svcGetInfo(&rlh, InfoType_ResourceLimit, INVALID_HANDLE, 0)) && (rl = Handle(rlh))) {
        svcGetResourceLimitCurrentValue(&used, rl, LimitableResource_Threads);
        svcGetResourceLimitLimitValue(&limit, rl, LimitableResource_Threads);
        svcCloseHandle(rl);
    }
    Out("exit: guest space %s, %d stacks unmapped, threads %lld of %lld in use\n", mem_ok ? "unmapped" : "NOT unmapped",
        unmapped, (long long)used, (long long)limit);
    if (!mem_ok) {
        Out("exit: guest space still mapped, ending the process\n");
        svcExitProcess();
    }
    const bool chain = next && envHasNextLoad() && (limit <= 0 || limit - used >= kThreadsForNext);
    if (chain) {
        envSetNextLoad(next, argv && *argv ? argv : next);
        Out("exit: back to the loader, next %s\n", next);
    } else {
        // the paused threads of earlier runs leave too few: the system closes the application (an application asks it
        // to, or it reports an error), and the next start reads the launch data
        Out("exit: too few threads left for another run, closing: start it again\n");
        __nx_applet_exit_mode = 1;
    }

    ReportLockedHeap();
    __appExit();  // userAppExit (sockets), then the services, still watched; exit mode 1 makes the exit ask the system to close
    g_done = true;
    threadWaitForExit(&g_watchdog);
    __real_threadClose(&g_watchdog);
    __nx_exit(0, chain ? back : envGetExitFuncPtr());
}

}  // namespace platform
