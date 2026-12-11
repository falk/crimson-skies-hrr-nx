// CS_PROF=1 (an nxlink NAME=value argument or an env.txt line): a sampling profiler of the busiest guest thread on the console.
// A thread of its own (core 0) pauses that thread about every millisecond (svcSetThreadActivity), reads its registers
// (svcGetThreadContext3) and the return addresses of a few frames (the x29 chain, while the thread is still paused),
// lets it run again and counts the sample against the address. The busiest guest thread (the most CPU time in the last
// second) is the one sampled. CS_PROF_HZ sets the rate (default 1000).
//
// Every 10 s each guest thread's share of a core goes to the log, then the sampled thread's counts as "profdata:"
// lines: switch/tools/prof_report.py names them with the same build's crimsonskies.elf. After BLACK-XBERecomp's
// switch/headless/black_prof.cpp.
#include <switch.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <atomic>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

#include "core/log.h"
#include "kernel/kernel.h"

extern "C" void cs_prof_anchor() {}

// CS_PROF=render: the renderer's thread instead (deko3d_backend.cpp records its handle on its first frame)
namespace gpu {
extern std::atomic<uint32_t> g_render_thread_handle;
}

namespace {

constexpr int kFrames = 12;  // return addresses walked per sample
constexpr uint32_t kNone = 0xFFFFFFFFu;
constexpr int kChain = 6;    // addresses kept per call chain
constexpr int kChains = 40;  // call chains written per table, the most sampled

uint64_t g_text = 0, g_text_size = 0;

uint32_t Off(uint64_t pc) { return pc >= g_text && pc < g_text + g_text_size ? uint32_t(pc - g_text) : kNone; }

using Map = std::unordered_map<uint32_t, uint32_t>;

struct Target {
    uint32_t id = 0;
    Handle handle = INVALID_HANDLE;
    uint64_t stack_lo = 0, stack_hi = 0;
    uint64_t samples = 0;
    Map self, incl;  // by instruction (self) and by return address (inclusive), text offsets
    // the sampled instruction and the first kChain return addresses, by sample: who leads to the hot spots
    struct Chain {
        uint32_t at[kChain];
        uint32_t count;
    };
    std::unordered_map<uint64_t, Chain> chains;
};

void StackOf(Target& t, uint64_t sp) {
    if (sp >= t.stack_lo && sp < t.stack_hi) return;
    MemoryInfo mi{};
    u32 pi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, sp))) {
        t.stack_lo = mi.addr;
        t.stack_hi = mi.addr + mi.size;
    }
}

// one sample: registers and return addresses while the thread is paused, counted after it runs again
void Sample(Target& t) {
    if (R_FAILED(svcSetThreadActivity(t.handle, ThreadActivity_Paused))) return;
    ThreadContext ctx;
    Result rc = svcGetThreadContext3(&ctx, t.handle);
    uint64_t addrs[kFrames + 2];
    int n = 0;
    if (R_SUCCEEDED(rc)) {
        addrs[n++] = ctx.pc.x;
        addrs[n++] = ctx.lr;  // a leaf function keeps its return address in x30
        uint64_t fp = ctx.fp, lo = t.stack_lo, hi = t.stack_hi;
        if (!(ctx.sp >= lo && ctx.sp < hi)) lo = hi = 0;  // the bounds are looked up again below, after the resume
        for (int i = 0; i < kFrames && fp >= lo && fp + 16 <= hi && (fp & 7) == 0; i++) {
            const uint64_t* rec = reinterpret_cast<const uint64_t*>(fp);
            addrs[n++] = rec[1];
            if (rec[0] <= fp) break;
            fp = rec[0];
        }
        // code built without frame pointers (newlib, libnx) may use x29 for other things: then the chain ends early, and
        // the stack's words that are return addresses (in the text, after a BL or BLR) stand in for the frames
        if (n < 4 && lo) {
            const uint64_t* w = reinterpret_cast<const uint64_t*>(ctx.sp & ~7ull);
            for (int i = 0; i < 256 && n < kFrames + 2 && uint64_t(w + i + 1) <= hi; i++) {
                uint64_t ra = w[i];
                if (Off(ra) == kNone || (ra & 3) || ra < g_text + 4) continue;
                uint32_t call = *reinterpret_cast<const uint32_t*>(ra - 4);
                if ((call & 0xFC000000u) == 0x94000000u || (call & 0xFFFFFC1Fu) == 0xD63F0000u) addrs[n++] = ra;
            }
        }
    }
    svcSetThreadActivity(t.handle, ThreadActivity_Runnable);
    if (R_FAILED(rc)) return;
    StackOf(t, ctx.sp);
    t.samples++;
    t.self[Off(addrs[0]) & ~3u]++;
    // inclusive: the call instruction of each frame (a return address less 4), each once per sample
    uint32_t chain[kChain];
    uint64_t key = 1469598103934665603ull;
    for (int i = 0; i < kChain; i++) {
        chain[i] = i < n ? Off(i ? addrs[i] - 4 : addrs[0]) : kNone;
        key = (key ^ chain[i]) * 1099511628211ull;
    }
    auto [it, made] = t.chains.try_emplace(key);
    if (made) std::memcpy(it->second.at, chain, sizeof(chain));
    it->second.count++;
    uint32_t seen[kFrames + 2];
    int ns = 0;
    for (int i = 1; i < n; i++) {
        uint32_t o = Off(addrs[i] - 4);
        if (o == kNone || std::find(seen, seen + ns, o) != seen + ns) continue;
        seen[ns++] = o;
        t.incl[o]++;
    }
}

// the counts in bounded lines, for prof_report.py
void WriteTable(Target& t) {
    LOGI("profdata: T %X %llu", t.id, (unsigned long long)t.samples);
    auto stream = [](char kind, const Map& values) {
        char line[512];
        size_t used = 0;
        for (auto& [address, count] : values) {
            used += size_t(std::snprintf(line + used, sizeof(line) - used, "%c %X %u ", kind, address, count));
            if (used > sizeof(line) - 40) {
                LOGI("profdata: %s", line);
                used = 0;
            }
        }
        if (used) LOGI("profdata: %s", line);
    };
    stream('S', t.self);
    stream('I', t.incl);
    std::vector<const Target::Chain*> top;
    for (auto& [key, c] : t.chains) top.push_back(&c);
    std::sort(top.begin(), top.end(), [](auto* a, auto* b) { return a->count > b->count; });
    for (size_t i = 0; i < top.size() && i < size_t(kChains); i++) {
        const auto& c = *top[i];
        LOGI("profdata: C %u %X %X %X %X %X %X", c.count, c.at[0], c.at[1], c.at[2], c.at[3], c.at[4], c.at[5]);
    }
    t.chains.clear();
    t.samples = 0;
    t.self.clear();
    t.incl.clear();
}

uint64_t ThreadTicks(Handle h) {
    u64 v = 0;
    return R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCount, h, UINT64_MAX)) ? v : 0;
}

void Run(void*) {
    svcSleepThread(3'000'000'000ll);  // the log and the guest threads come up in main
    const char* hz_env = std::getenv("CS_PROF_HZ");
    const int hz = hz_env ? std::max(50, std::min(4000, std::atoi(hz_env))) : 1000;
    MemoryInfo mi{};
    u32 pi = 0;
    svcQueryMemory(&mi, &pi, reinterpret_cast<uint64_t>(&cs_prof_anchor));
    g_text = mi.addr;
    g_text_size = mi.size;
    LOGI("prof: sampling the busiest guest thread at %d Hz, text %lX size %lX", hz, g_text, g_text_size);
    Target target;
    const char* mode = std::getenv("CS_PROF");
    const bool render = mode && std::strcmp(mode, "render") == 0;
    std::unordered_map<uint32_t, std::pair<Handle, uint64_t>> scan, report;  // guest thread: handle, ticks then
    const uint64_t freq = armGetSystemTickFreq();
    uint64_t last_scan = 0, last_dump = armGetSystemTick();
    for (;;) {
        uint64_t now = armGetSystemTick();
        if (render && !target.id && gpu::g_render_thread_handle.load()) {
            target.id = 0xFFFF;
            target.handle = Handle(gpu::g_render_thread_handle.load());
            LOGI("prof: sampling the render thread");
        }
        if (!render && now - last_scan > freq) {  // threads come and go, and the busiest one changes: look again each second
            last_scan = now;
            uint32_t busiest = 0;
            uint64_t most = 0;
            for (auto& t : kernel::Threads()) {
                if (!t->host_thread || !t->ctx) continue;
                const Handle h = Handle(t->host_thread);
                const uint64_t ticks = ThreadTicks(h);
                auto [it, made] = scan.try_emplace(t->id, h, ticks);
                report.try_emplace(t->id, h, ticks);
                if (!made && ticks - it->second.second > most) {
                    most = ticks - it->second.second;
                    busiest = t->id;
                }
                it->second.second = ticks;
            }
            if (busiest && busiest != target.id) {
                if (target.samples) WriteTable(target);
                target = Target{};
                target.id = busiest;
                target.handle = scan[busiest].first;
                LOGI("prof: sampling guest thread %X", busiest);
            }
        }
        if (target.id) Sample(target);
        if (now - last_dump > 10 * freq) {
            const double secs = double(now - last_dump) / double(freq);
            std::string shares;
            for (auto& [id, hc] : report) {
                uint64_t ticks = ThreadTicks(hc.first);
                if (ticks < hc.second) continue;
                if (ticks - hc.second > freq / 100) {  // over 1% of a core
                    char buf[32];
                    std::snprintf(buf, sizeof buf, " %X %.1f%%", id, 100.0 * double(ticks - hc.second) / double(freq) / secs);
                    shares += buf;
                }
                hc.second = ticks;
            }
            LOGI("prof: %.0f s, CPU per guest thread:%s", secs, shares.c_str());
            if (target.samples) WriteTable(target);
            last_dump = armGetSystemTick();
        }
        svcSleepThread(1'000'000'000ll / hz);
    }
}

}  // namespace

namespace platform {
// from main once the NAME=value arguments and env.txt are in the environment: CS_PROF=1 starts the sampler
void StartProfiler() {
    const char* on = std::getenv("CS_PROF");
    if (!on || (std::strcmp(on, "1") != 0 && std::strcmp(on, "render") != 0)) return;
    if (!envIsSyscallHinted(0x32) || !envIsSyscallHinted(0x33)) {
        LOGW("prof: the loader does not allow SetThreadActivity and GetThreadContext3, no profile");
        return;
    }
    // core 0, above the guest threads so the samples come on time; it sleeps between them
    static Thread thread;
    if (R_SUCCEEDED(threadCreate(&thread, Run, nullptr, nullptr, 0x10000, 0x21, 0))) threadStart(&thread);
}
}  // namespace platform
