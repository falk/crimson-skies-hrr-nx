// The Direct3D 12 backend on a thread of its own. The title's render thread records each call with what the console
// takes at call time (state changes, resource headers, indices, rects) and goes on; vertex, texture and surface memory
// are read when the draw runs, as the console's GPU reads them after the call returns. The XDK's fences, busy checks
// and locks wait for that.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#if defined(__SWITCH__)
#include <switch.h>
#endif
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(_M_X64)
#include <smmintrin.h>
#endif

#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "app/app.h"
#include "core/diag.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "gpu/capture.h"
#include "gpu/simple_dirty.h"
#ifndef __SWITCH__
#include "gpu/xr.h"
#endif
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace gpu {

namespace {

// commands handed over at once, so the render thread keeps close behind and a wait is short
constexpr uint32_t kBatchCommands = 256;

// flat open-addressed hash table for uint32_t keys (0 = empty): replaces std::unordered_map + recent cache on hot draw path
template <typename V>
class FlatMap {
public:
    FlatMap() { Grow(2048); }

    V* Find(uint32_t key) {
        if (!key) return nullptr;
        uint32_t mask = mask_;
        uint32_t i = Hash(key) & mask;
        for (;;) {
            uint32_t k = entries_[i].key;
            if (k == key) return &entries_[i].val;
            if (!k) return nullptr;
            i = (i + 1) & mask;
        }
    }

    void Prefetch(uint32_t key) const { __builtin_prefetch(&entries_[Hash(key) & mask_], 1); }

    V& GetOrInsert(uint32_t key) {
        Entry& e = entries_[Hash(key) & mask_];
        if (__builtin_expect(e.key == key, 1)) return e.val;
        return Probe(key);
    }

    uint32_t Gen() const { return gen_; }

private:
    // Keep collision handling and table growth out of the per-draw hit path.
    [[gnu::noinline]] V& Probe(uint32_t key) {
        if (size_ * 5 >= entries_.size() * 3) Grow(entries_.size() * 2);
        uint32_t mask = mask_;
        uint32_t i = Hash(key) & mask;
        for (;;) {
            uint32_t k = entries_[i].key;
            if (k == key) return entries_[i].val;
            if (!k) {
                entries_[i].key = key;
                entries_[i].val = V{};
                size_++;
                return entries_[i].val;
            }
            i = (i + 1) & mask;
        }
    }

    // a big value's entry on one cache line, not across two
    struct alignas(sizeof(V) > 32 ? 64 : alignof(V)) Entry {
        uint32_t key = 0;
        V val{};
    };
    // Keep the high product bits so tables above 65536 buckets can use the whole mask.
    static uint32_t Hash(uint32_t k) { return uint32_t((uint64_t(k) * 0x9E3779B1u) >> 16); }

    void Grow(size_t cap) {
        gen_++;
        std::vector<Entry> old = std::move(entries_);
        entries_.assign(cap, Entry{});
        mask_ = uint32_t(cap - 1);
        size_ = 0;
        for (const Entry& e : old) {
            if (!e.key) continue;
            uint32_t i = Hash(e.key) & mask_;
            while (entries_[i].key) i = (i + 1) & mask_;
            entries_[i] = e;
            size_++;
        }
    }

    std::vector<Entry> entries_;
    uint32_t mask_ = 0;
    uint32_t gen_ = 0;
    size_t size_ = 0;
};

// resource headers the render thread reads: common, data, lock, format, size
constexpr uint32_t kHeaderBytes = 20, kHeaderSlot = 32;
constexpr uint32_t kHeaderRing = 1u << 20;  // guest memory for header copies; a copy is renewed after half a ring

enum class WaitFor : uint8_t { ReadBack, Resource, Fence, Flush, Copy, Frame, Count };

enum class Op : uint8_t { Draw, Clear, Copy, Present, Sync, RecordLate, Flush, Gamma, ClearReport, GetReport, Command };

struct Cmd {
    Op op;
    uint32_t a = 0, b = 0, c = 0, d = 0;
    float f = 0, g = 0;
    uint32_t data = 0, size = 0;  // bytes in Batch::bytes
    int32_t vs = -1, ps = -1;     // index in Batch::vs / ps: the shader changed
    // State deltas immediately precede the draw or clear that consumes them.
    uint32_t state_offset = 0, state_bytes = 0;
};

struct ByteBuf {
    uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t cap = 0;
    ~ByteBuf() { std::free(ptr); }
    void reserve(size_t n) {
        if (n <= cap) return;
        size_t nc = cap ? cap * 2 : 32768;
        while (nc < n) nc *= 2;
        ptr = static_cast<uint8_t*>(std::realloc(ptr, nc));
        cap = nc;
    }
    inline void append(const void* src, size_t n) {
        if (len + n > cap) reserve(len + n);
        std::memcpy(ptr + len, src, n);
        len += n;
    }
    inline void append_delta(uint32_t off, const void* src, uint32_t n) {
        if (len + 8 + n > cap) reserve(len + 8 + n);
        // A preceding list of 16-bit indices can end between words.
        const uint32_t h[] = {off, n};
        std::memcpy(ptr + len, h, sizeof(h));
        std::memcpy(ptr + len + 8, src, n);
        len += 8 + n;
    }
    inline void pad4() {
        size_t p = (4 - (len & 3)) & 3;
        if (!p) return;
        if (len + p > cap) reserve(len + p);
        std::memset(ptr + len, 0, p);
        len += p;
    }
    void clear() { len = 0; }
    size_t size() const { return len; }
    const uint8_t* data() const { return ptr; }
};

struct Batch {
    uint64_t id = 0;
    std::vector<Cmd> cmds;
    // Keep the original submission boundaries after folding state into draw commands.
    uint32_t state_count = 0;
    ByteBuf bytes;
    std::vector<std::shared_ptr<VertexShader>> vs;
    std::vector<std::shared_ptr<PixelShader>> ps;
};

// the plain data in State, around its shader pointers and the resource headers (sent as copies); of the transforms only
// view, projection, texture and world are drawn with
struct Range {
    size_t off, len;
};
size_t At(const State& s, const void* p) { return size_t(static_cast<const uint8_t*>(p) - reinterpret_cast<const uint8_t*>(&s)); }
std::vector<Range> StateRanges() {
    static const State s;
    return {
        {At(s, &s.rs), At(s, &s.textures) - At(s, &s.rs)},  // simple goes by SendSimple
        {At(s, &s.index_buffer), At(s, &s.vs) - At(s, &s.index_buffer)},
        {At(s, &s.psc), At(s, &s.rt) - At(s, &s.psc)},  // vsc goes by SendVsc
        {At(s, &s.scissor_count), At(s, &s.transforms) - At(s, &s.scissor_count)},
    };
}

// the fixed function state, compared only when the Direct3D layer says it changed (g_ff_dirty) or does not track it
std::vector<Range> FixedFunctionRanges() {
    static const State s;
    std::vector<Range> ranges;
    for (int i : {2, 3, 16, 17, 18, 19, 256})
        ranges.push_back({At(s, &s.transforms[i]), sizeof(s.transforms[i])});
    ranges.push_back({At(s, &s.material), sizeof(s.material)});
    for (const auto& light : s.lights) ranges.push_back({At(s, &light), sizeof(light)});
#ifdef __SWITCH__
    // the renderer there has no stereo and gives the registers a draw leaves out their start values
    ranges.push_back({At(s, &s.light_enable), At(s, &s.anchors) - At(s, &s.light_enable)});
#else
    ranges.push_back({At(s, &s.light_enable), sizeof(State) - At(s, &s.light_enable)});
#endif
    return ranges;
}

// equal 64-byte block, inline NEON/SSE
inline bool Same64(const uint8_t* a, const uint8_t* b) {
#if defined(__aarch64__)
    const auto d0 = veorq_u8(vld1q_u8(a), vld1q_u8(b));
    const auto d1 = veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16));
    const auto d2 = veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32));
    const auto d3 = veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48));
    const auto diff = vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3));
    return vmaxvq_u32(vreinterpretq_u32_u8(diff)) == 0;
#else
    __m128i d0 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a)),
                               _mm_loadu_si128(reinterpret_cast<const __m128i*>(b)));
    __m128i d1 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + 16)),
                               _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + 16)));
    __m128i d2 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + 32)),
                               _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + 32)));
    __m128i d3 = _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + 48)),
                               _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + 48)));
    __m128i diff = _mm_or_si128(_mm_or_si128(d0, d1), _mm_or_si128(d2, d3));
    return _mm_testz_si128(diff, diff) != 0;
#endif
}

// equal bytes, 16 at a time (for non-64 tail chunks)
inline bool Same(const uint8_t* a, const uint8_t* b, size_t n) {
    size_t i = 0;
#if defined(__aarch64__)
    uint8x16_t diff = vdupq_n_u8(0);
    for (; i + 64 <= n; i += 64) {
        const auto d0 = veorq_u8(vld1q_u8(a + i), vld1q_u8(b + i));
        const auto d1 = veorq_u8(vld1q_u8(a + i + 16), vld1q_u8(b + i + 16));
        const auto d2 = veorq_u8(vld1q_u8(a + i + 32), vld1q_u8(b + i + 32));
        const auto d3 = veorq_u8(vld1q_u8(a + i + 48), vld1q_u8(b + i + 48));
        diff = vorrq_u8(diff, vorrq_u8(vorrq_u8(d0, d1), vorrq_u8(d2, d3)));
    }
    for (; i + 16 <= n; i += 16) diff = vorrq_u8(diff, veorq_u8(vld1q_u8(a + i), vld1q_u8(b + i)));
    if (vmaxvq_u32(vreinterpretq_u32_u8(diff))) return false;
#else
    __m128i diff = _mm_setzero_si128();
    for (; i + 16 <= n; i += 16)
        diff = _mm_or_si128(diff, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(a + i)),
                                                _mm_loadu_si128(reinterpret_cast<const __m128i*>(b + i))));
    if (!_mm_testz_si128(diff, diff)) return false;
#endif
    return i == n || !std::memcmp(a + i, b + i, n - i);
}

#if defined(__SWITCH__)
using Stamp = uint64_t;
inline Stamp Now() { return armGetSystemTick(); }
inline uint64_t TickDiff(Stamp t) { return armGetSystemTick() - t; }
inline uint64_t TicksToNs(uint64_t dt) { return armTicksToNs(dt); }
inline uint64_t Ns(Stamp t) { return armTicksToNs(armGetSystemTick() - t); }
#else
using Clock = std::chrono::steady_clock;
using Stamp = Clock::time_point;
inline Stamp Now() { return Clock::now(); }
inline uint64_t TickDiff(Stamp t) { return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - t).count()); }
inline uint64_t TicksToNs(uint64_t dt) { return dt; }
inline uint64_t Ns(Stamp t) { return TickDiff(t); }
#endif

class Threaded;
Threaded* g_threaded = nullptr;  // the one render thread, for ParkRenderThread

class Threaded final : public Backend {
public:
    // live: inner follows the renderer setting and falls back to the others; renderer: the one inner is
    Threaded(std::unique_ptr<Backend> inner, bool live, app::Renderer renderer)
        : inner_(std::move(inner)),
          live_(live),
          renderer_(renderer),
          ranges_(StateRanges()),
          ff_ranges_(FixedFunctionRanges()),
          deferred_ranges_({
              {At(sent_, &sent_.rs[kRsDeferredFirst]), (kRsComplexFirst - kRsDeferredFirst) * sizeof(uint32_t)},
              {At(sent_, &sent_.tss[0][0]), kTssBumpEnvMat00 * sizeof(uint32_t)},
              {At(sent_, &sent_.tss[1][0]), kTssBumpEnvMat00 * sizeof(uint32_t)},
              {At(sent_, &sent_.tss[2][0]), kTssBumpEnvMat00 * sizeof(uint32_t)},
              {At(sent_, &sent_.tss[3][0]), kTssBumpEnvMat00 * sizeof(uint32_t)},
          }),
          complex_rs_range_{At(sent_, &sent_.rs[kRsComplexFirst]), (kRsMax - kRsComplexFirst) * sizeof(uint32_t)},
          psc_range_{At(sent_, &sent_.psc), sizeof(sent_.psc)},
          misc_ranges_({
              {At(sent_, &sent_.index_buffer), At(sent_, &sent_.vs) - At(sent_, &sent_.index_buffer)},
              {At(sent_, &sent_.viewport), sizeof(sent_.viewport)},
              {At(sent_, &sent_.scissor_count), At(sent_, &sent_.transforms) - At(sent_, &sent_.scissor_count)},
          }) {
        for (int i = 0; i < 4; i++) {
            tss_ext_ranges_[size_t(i)] = {At(sent_, &sent_.tss[size_t(i)][kTssBumpEnvMat00]),
                                          (kTssCount - kTssBumpEnvMat00) * sizeof(uint32_t)};
        }
        ring_ = mem::AllocSystem(kHeaderRing, 64);
        mem::LeaveOut(kHeaderRing);
        cur_ = NewBatch();
        g_threaded = this;
        g_vsc_applied_tracked = true;
        std::thread([this] { Run(); }).detach();
    }
    // the clean exit (a relaunch): the render thread stops between batches and stays there; paused inside the
    // backend it could hold the locks the device's destruction takes, or a GPU submission half made
    bool Park(std::chrono::milliseconds within) {
        std::unique_lock lock(m_);
        park_ = true;
        cv_.notify_all();
        return done_cv_.wait_for(lock, within, [&] { return parked_ || exited_; });
    }
    ~Threaded() override {
        {
            std::lock_guard lock(m_);
            stop_ = true;
        }
        cv_.notify_all();
        std::unique_lock lock(m_);
        // at exit the worker may be gone mid-batch: then the inner backend is left, not freed under it
        if (!done_cv_.wait_for(lock, std::chrono::milliseconds(500), [&] { return exited_; })) (void)inner_.release();
    }

    bool Init(uint32_t width, uint32_t height) override {
        width_ = width;
        height_ = height;
        if (inner_->Init(width, height)) return true;
        if (!live_) return false;
        LOGE("Renderer: %s could not be started", app::RendererName(renderer_));
        return StartOther(renderer_);
    }

    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override {
        Recording recording(*this);
        if (g_calls) NoteDraw(s, prim, count);
        auto t = Now();
        Cmd c{Op::Draw};
        SendState(s, c);
        c.a = prim;
        c.b = start;
        c.c = count;
        if (indices) {
            c.d = 1;
            c.data = Put(indices, size_t(count) * 2);
        }
        cur_->cmds.push_back(c);
        // SendState already marked last_use (and texture last_data_use) via Header() in the same cache line
        Written(s.rt);
        if (cur_->cmds.size() + cur_->state_count >= kBatchCommands) Submit();
        capture_ticks_ += TickDiff(t);
    }

    void DrawIndexedGuest(const State& s, uint32_t prim, uint32_t count, const uint8_t* /*indices*/, uint32_t indices_va) override {
        Recording recording(*this);
        if (g_calls) NoteDraw(s, prim, count);
        auto t = Now();
        Cmd c{Op::Draw};
        SendState(s, c);
        c.a = prim;
        c.b = 0;
        c.c = count;
        c.d = 2;
        c.data = indices_va;
        cur_->cmds.push_back(c);
        if (s.index_buffer) LookupHeader(s.index_buffer, slot_ib_)->last_use = cur_->id;
        if (indices_va && (indices_va != last_ib_va_ || last_ib_va_batch_ != cur_->id)) {
            last_ib_va_ = indices_va;
            last_ib_va_batch_ = cur_->id;
            DataSlot& ds = l1_data_[((indices_va >> 6) ^ (indices_va >> 14)) & 255];
            const uint32_t dgen = last_data_use_.Gen();
            if (ds.key == indices_va && ds.gen == dgen && ds.ptr) {
                *ds.ptr = cur_->id;
            } else {
                uint64_t* p = &last_data_use_.GetOrInsert(indices_va);
                *p = cur_->id;
                ds = {indices_va, last_data_use_.Gen(), p};
            }
        }
        Written(s.rt);
        if (cur_->cmds.size() + cur_->state_count >= kBatchCommands) Submit();
        capture_ticks_ += TickDiff(t);
    }

    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z, uint32_t stencil) override {
        Recording recording(*this);
        if (g_calls) {
            g_calls.Add("clear rt %08X ds %08X flags %X colour %08X z %g stencil %u", s.rt.data, s.zs.data, flags, color, z,
                        stencil);
        }
        auto t = Now();
        Cmd c{Op::Clear};
        SendState(s, c);
        c.a = count;
        c.b = flags;
        c.c = color;
        c.d = stencil;
        c.f = z;
        if (count && rects) {
            c.data = Put(rects, size_t(count) * 16);
            c.size = count * 16;
        }
        cur_->cmds.push_back(c);
        if (flags & kClearTarget) Written(s.rt);
        g_perf_capture_ns += Ns(t);
    }

    // passes it runs may draw into the bound targets
    void Command(const State& s, uint32_t id, const float* p, uint32_t n) override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("command %u rt %08X ds %08X", id, s.rt.data, s.zs.data);
        auto t = Now();
        Cmd c{Op::Command};
        SendState(s, c);
        c.a = id;
        c.b = n;
        if (n) c.data = Put(p, n * sizeof(float));
        cur_->cmds.push_back(c);
        Use(s.rt.header);
        Use(s.zs.header);
        Written(s.rt);
        g_perf_capture_ns += Ns(t);
    }

    // rects and points are taken now; the copy itself, CPU or GPU, runs in order like the console's
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points,
              float src_kx, float src_ky) override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("copy %08X to %08X rects %u", src.data, dst.data, count);
        auto t = Now();
        Cmd c{Op::Copy};
        c.a = count;
        c.f = src_kx;
        c.g = src_ky;
        c.b = count && src_rects ? Scratch(kernel::HostPtr(src_rects), count * 16) : 0;
        c.c = count && dst_points ? Scratch(kernel::HostPtr(dst_points), count * 8) : 0;
        // Keep the two surfaces for an occasional copy out of every draw command.
        Surface surfaces[] = {src, dst};
        surfaces[0].header = Header(src.header);
        surfaces[1].header = Header(dst.header);
        c.data = Put(surfaces, sizeof(surfaces));
        cur_->cmds.push_back(c);
        Use(src.header);
        Use(dst.header);
        Written(dst);
        g_perf_capture_ns += Ns(t);
    }

    void Present(const Surface& front) override {
        Recording recording(*this);
        bool capture = !g_calls && g_capture.exchange(false);
        if (g_calls) FinishCalls(front);
        if (capture) {
            g_capture_dir = CaptureFolder();
            g_calls.Open(g_capture_dir);
        }
        auto t = Now();
#ifndef __SWITCH__
        xr::NoteFramePresented(presents_);  // what the headset's picture of this frame was drawn for (head look)
#endif
        Cmd c{Op::Present};
        c.a = capture;
        Surface surface = front;
        surface.header = Header(front.header);
        c.data = Put(&surface, sizeof(surface));
        cur_->cmds.push_back(c);
        Use(front.header);
        uint64_t id = Submit();
        capture_ticks_ += TickDiff(t);
        g_perf_capture_ns += TicksToNs(capture_ticks_);
        capture_ticks_ = 0;
        // the title records one frame while the one before it draws, on the GPU too: a GPU bound frame rate then paces
        // the game like a frame rate cap, and the frame times the game measures match the frames shown
        Wait(last_present_, WaitFor::Frame, nullptr);
#ifdef __SWITCH__
        // on the Switch one frame more: the GPU may finish the frame before last while the title records the next. A
        // single frame of twice the work (a scripted scene drawn twice, a menu's first text uploads) then rides on the
        // slack instead of missing a refresh of the Lite's display; at 60 fps the wait is still no longer than the
        // console's one frame at 30
        if (presents_ > 1) {
            Blocked blocked(*this);
            inner_->WaitGpuFrame(presents_ - 2);
        }
#else
        if (presents_) inner_->WaitGpuFrame(presents_ - 1);
#endif
        presents_++;
        last_present_ = id;
        if (!live_) return;
        if (inner_->Lost()) {
            Recover();
        } else if (Renderer(app::Get().renderer) != renderer_) {
            SwapRenderer();
        }
    }

    void Sync(uint32_t data, uint32_t) override {
        Recording recording(*this);
        ReadBack(data, false);
    }

    bool ReadPicture(uint32_t data, kernel::HostPicture& out) override {
        Recording recording(*this);
        Wait(Submit(), WaitFor::Flush, nullptr);  // inner_ is this thread's while the render thread is idle
        return inner_->ReadPicture(data, out);
    }

    void SyncLate(uint32_t data) override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("lock of %08X without a wait", data);
        if (!inner_->DeliverLate(data)) {
            if (diag::Perf()) LOG_FIRST(16, "render thread: no finished copy of %08X for a NOOVERWRITE lock, reading it back now", data);
            // guest memory is current for a surface the GPU never drew
            if (read_.count(data)) written_.insert(data);
            ReadBack(data, true);
        }
        Cmd c{Op::RecordLate};
        c.a = data;
        cur_->cmds.push_back(c);
    }

    void Flush() override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("wait until the gpu is idle");
        cur_->cmds.push_back(Cmd{Op::Flush});
        Wait(Submit(), WaitFor::Flush, "flush");
    }

    void SetGamma(const uint8_t* ramp) override {
        Recording recording(*this);
        ramp_.assign(ramp, ramp + 768);
        Cmd c{Op::Gamma};
        c.data = Put(ramp, 768);
        cur_->cmds.push_back(c);
    }

    void ClearReport() override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("visibility count cleared");
        cur_->cmds.push_back(Cmd{Op::ClearReport});
    }
    void GetReport(uint32_t report) override {
        Recording recording(*this);
        if (g_calls) g_calls.Add("visibility count to %08X", report);
        Cmd c{Op::GetReport};
        c.a = report;
        cur_->cmds.push_back(c);
    }

    uint32_t Fence() override { return uint32_t(cur_->id); }
    bool FencePending(uint32_t fence) override { return fence > done_.load(); }
    void WaitFence(uint32_t fence) override {
        Recording recording(*this);
        Wait(fence, WaitFor::Fence, "fence");
    }
    bool Busy(uint32_t resource) override {
        Recording recording(*this);
        uint64_t id = LastUse(resource);
        if (!id) return false;
        // used by the batch still being recorded: send it, as the console's IsBusy kicks the push buffer off, or a
        // title polling a resource between frames (a loading screen) waits for a batch nothing else will send
        if (id >= cur_->id) Submit();
        return id > done_.load();
    }
    void WaitResource(uint32_t resource) override {
        Recording recording(*this);
        Wait(LastUse(resource), WaitFor::Resource, "resource");
    }

private:
    // named as the renderer's draw lines in frame.txt
    void NoteDraw(const State& s, uint32_t prim, uint32_t count) {
        g_calls.Add("draw rt %08X ds %08X prim %u count %u vs %08X ps %08X", s.rt.data, s.zs.data, prim, count, s.vs_handle,
                    s.ps ? s.ps->handle : 0);
    }

    // the title stands still here with the frame's calls made, so its memory is what they were made from
    void FinishCalls(const Surface& front) {
        g_calls.Add("present %08X", front.data);
        g_calls.Close();
        kernel::WriteState(g_capture_dir);
    }

    // on the title's thread with the render thread idle: the title's own calls to inner_ (DeliverLate, WaitGpuFrame)
    // are on this thread too
    void SwapRenderer() {
        app::Renderer want = Renderer(app::Get().renderer);
        app::Renderer was = renderer_;
        Wait(Submit(), WaitFor::Flush, nullptr);
        LOGR("Renderer: %s to %s", app::RendererName(was), app::RendererName(want));
        inner_.reset();
        inner_ = CreateRenderer(want);
        if (!inner_->Init(width_, height_)) {
            LOGE("Renderer: %s could not be started, back to %s", app::RendererName(want), app::RendererName(was));
            inner_.reset();
            inner_ = CreateRenderer(was);
            if (!inner_->Init(width_, height_)) LOGE("Renderer: %s could not be started again", app::RendererName(was));
            want = was;
            app::Get().renderer = was;
            app::Save();
        }
        renderer_ = want;
        Restarted();
    }

    // the first renderer in order that starts, skip aside, and none an extension rules out; the settings keep it
    bool StartOther(app::Renderer skip) {
        for (app::Renderer r : {app::Renderer::D3D12, app::Renderer::D3D11, app::Renderer::Vulkan}) {
            if (r == skip || Renderer(r) != r) continue;
            inner_.reset();
            inner_ = CreateRenderer(r);
            if (!inner_->Init(width_, height_)) {
                LOGE("Renderer: %s could not be started", app::RendererName(r));
                continue;
            }
            LOGR("Renderer: %s in place of %s", app::RendererName(r), app::RendererName(skip));
            renderer_ = r;
            app::Get().renderer = r;
            app::Save();
            return true;
        }
        return false;
    }

    // the same renderer again only when none of the others starts
    void Recover() {
        app::Renderer lost = renderer_;
        LOGE("Renderer: %s lost the GPU", app::RendererName(lost));
        Wait(Submit(), WaitFor::Flush, nullptr);
        if (!StartOther(lost)) {
            inner_.reset();
            inner_ = CreateRenderer(lost);
            if (!inner_->Init(width_, height_)) LOGE("Renderer: %s could not be started again", app::RendererName(lost));
        }
        Restarted();
    }

    // the new renderer starts without the old one's targets: nothing it holds is newer than guest memory
    void Restarted() {
        if (!ramp_.empty()) inner_->SetGamma(ramp_.data());
        written_.clear();
        last_written_ = 0;
        read_.clear();
    }

    // The batch being recorded has no lock of its own: the Direct3D layer's draws and state setters take none either, as
    // the title is taken to use Direct3D from one thread at a time. A check of that, for the log: the thread inside a
    // call that records, and a warning when another one comes in meanwhile (it would break the batch).
    static uintptr_t ThisThread() {
#if defined(__SWITCH__)
        return reinterpret_cast<uintptr_t>(armGetTls());
#else
        static thread_local char tag;
        return reinterpret_cast<uintptr_t>(&tag);
#endif
    }
    uintptr_t Enter() {
        const uintptr_t me = ThisThread(), in = recorder_.load(std::memory_order_relaxed);
        if (__builtin_expect(in == me, 0)) return in;
        recorder_.store(me, std::memory_order_relaxed);
        if (__builtin_expect(in != 0, 0)) {
            static std::atomic<int> seen{0};
            if (seen.fetch_add(1, std::memory_order_relaxed) < 16)
                LOGE("render thread: this thread records while another one (%p) is inside a recording call", reinterpret_cast<void*>(in));
        }
        if (__builtin_expect(last_recorder_.load(std::memory_order_relaxed) != me, 0)) {
            last_recorder_.store(me, std::memory_order_relaxed);
            LOG_FIRST(16, "render thread: Direct3D calls now come from this thread");
        }
        return in;
    }
    struct Recording {
        Threaded& t;
        const uintptr_t before;
        explicit Recording(Threaded& o) : t(o), before(o.Enter()) {}
        ~Recording() { t.recorder_.store(before, std::memory_order_relaxed); }
    };
    // the recording thread blocks, with its batch whole: another one may record meanwhile
    struct Blocked {
        Threaded& t;
        explicit Blocked(Threaded& o) : t(o) { t.recorder_.store(0, std::memory_order_relaxed); }
        ~Blocked() { t.Enter(); }
    };

    // a free batch, or null; caller holds m_
    Batch* TakeFree() {
        if (free_.empty()) return nullptr;
        Batch* b = free_.back();
        free_.pop_back();
        return b;
    }

    // the next batch to record: b, a free one, or a new one when null
    Batch* NewBatch(Batch* b = nullptr) {
        if (!b) {
            b = new Batch;
            b->cmds.reserve(512);
            b->bytes.reserve(32768);
        }
        b->id = ++next_id_;
        return b;
    }

    uint32_t Put(const void* p, size_t n) {
        cur_->bytes.pad4();
        size_t at = cur_->bytes.size();
        cur_->bytes.append(p, n);
        return uint32_t(at);
    }

    void ReadBack(uint32_t data, bool late) {
        // only surfaces the GPU wrote since the last read-back hold anything newer than guest memory
        if (data == last_written_) last_written_ = 0;
        if (!written_.erase(data)) return;
        read_.insert(data);
        if (g_calls) g_calls.Add("wait for what was drawn to %08X", data);
        (late ? g_perf_sync_late : g_perf_sync_block)++;
        if (diag::Perf() && logged_.insert(uint64_t(data) << 1 | (late ? 1 : 0)).second)
            LOGI("render thread: read-back of %08X for %s", data, late ? "a NOOVERWRITE lock without a finished copy" : "a lock / BlockOnResource");
        Cmd c{Op::Sync};
        c.a = data;
        cur_->cmds.push_back(c);
        Wait(Submit(), WaitFor::ReadBack, "read-back");
    }

    // bytes the render thread reads through a guest address, in the header ring
    uint32_t Scratch(const void* p, uint32_t n) {
        uint32_t size = (n + kHeaderSlot - 1) & ~(kHeaderSlot - 1);
        if (ring_pos_ % kHeaderRing + size > kHeaderRing) ring_pos_ += kHeaderRing - ring_pos_ % kHeaderRing;
        uint32_t at = ring_ + uint32_t(ring_pos_ % kHeaderRing);
        ring_pos_ += size;
        std::memcpy(kernel::HostPtr(at), p, n);
        return at;
    }

    struct HeaderCopy;
    struct HeaderSlot {
        uint32_t key = 0;
        uint32_t gen = 0;
        HeaderCopy* ptr = nullptr;
    };
    struct DataSlot {
        uint32_t key = 0;
        uint32_t gen = 0;
        uint64_t* ptr = nullptr;
    };

    // Fetch the guest header and its hash bucket together while sending state.
    // The index buffer only needs the bucket for its last-use stamp.
    inline void PrefetchHeaders(const State& s) {
        auto prefetch = [&](uint32_t h, const HeaderSlot& slot) {
            if (h && h != slot.key) {
                __builtin_prefetch(kernel::HostPtr(h));
                headers_.Prefetch(h);
            }
        };
        for (size_t i = 0; i < 4; ++i) prefetch(s.textures[i], slot_tex_[i]);
        prefetch(s.streams[0].vb, slot_vb_[0]);
        if (s.index_buffer && s.index_buffer != slot_ib_.key) headers_.Prefetch(s.index_buffer);
    }

    inline HeaderCopy* LookupHeader(uint32_t header, HeaderSlot& slot) {
        const uint32_t gen = headers_.Gen();
        if (__builtin_expect(slot.key == header && slot.gen == gen && slot.ptr != nullptr, 1)) return slot.ptr;
        HeaderCopy* cp = &headers_.GetOrInsert(header);
        slot = {header, headers_.Gen(), cp};
        return cp;
    }

    // Re-read the guest words even on a slot hit. Games can reuse a bound header.
    inline uint32_t HeaderCached(uint32_t header, HeaderSlot& slot, bool track_data = false) {
        if (!header || !ring_) return header;
        const uint32_t* src = static_cast<const uint32_t*>(kernel::HostPtr(header));
        const uint32_t w0 = src[0];
        const uint32_t type = w0 & 0x70000;
        const uint32_t w1 = src[1], w2 = src[2];
        const bool short_hdr = type < 0x20000 || type == 0x30000;
        const uint32_t w3 = short_hdr ? 0u : src[3];
        const uint32_t w4 = short_hdr ? 0u : src[4];
        HeaderCopy& c = *LookupHeader(header, slot);
        const uint32_t diff_w1 = c.w[1] ^ w1;
        const uint64_t batch = cur_->id;
        c.last_use = batch;
        if (track_data && (c.last_data_use != uint32_t(batch) || !c.made || diff_w1)) {
            c.last_data_use = uint32_t(batch);
            const uint32_t dgen = last_data_use_.Gen();
            if (__builtin_expect(!diff_w1 && c.data_use_ptr && c.data_use_gen == dgen, 1)) {
                *c.data_use_ptr = batch;
            } else {
                const uint32_t data = mem::VirtualFromPhysical(w1);
                if (data) {
                    uint64_t* p = &last_data_use_.GetOrInsert(data);
                    *p = batch;
                    c.data_use_ptr = p;
                    c.data_use_gen = last_data_use_.Gen();
                } else {
                    c.data_use_ptr = nullptr;
                }
            }
        }
        const uint32_t diff = (c.w[0] ^ w0) | diff_w1 | (c.w[2] ^ w2) | (c.w[3] ^ w3) | (c.w[4] ^ w4);
        if (__builtin_expect(c.made && diff == 0 && ring_pos_ - c.made < kHeaderRing / 2, 1))
            return c.at;
        c.w[0] = w0;
        c.w[1] = w1;
        c.w[2] = w2;
        c.w[3] = w3;
        c.w[4] = w4;
        c.at = Scratch(c.w, kHeaderBytes);
        c.made = ring_pos_;
        return c.at;
    }

    // A header as it is now. The console's push buffer takes a texture's format and address, and a surface's or vertex
    // buffer's address, when they are set; the title points the same header elsewhere before the GPU gets there.
    // Also records cur_->id in c.last_use (and last_data_use_ once per batch for textures) in the same cache line.
    uint32_t Header(uint32_t header, bool track_data = false) {
        HeaderSlot dummy;
        return HeaderCached(header, dummy, track_data);
    }

    inline void DeltaRange(const Range& r, const uint8_t* now) {
        uint8_t* sent = reinterpret_cast<uint8_t*>(&sent_);
        size_t off = r.off, end = r.off + r.len;
        for (; off + 64 <= end; off += 64) {
            if (!Same64(sent + off, now + off)) {
                std::memcpy(sent + off, now + off, 64);
                cur_->bytes.append_delta(uint32_t(off), now + off, 64);
            }
        }
        if (off < end) {
            const size_t n = end - off;
            if (!Same(sent + off, now + off, n)) {
                std::memcpy(sent + off, now + off, n);
                cur_->bytes.append_delta(uint32_t(off), now + off, uint32_t(n));
            }
        }
    }

    // simple whole, or only the pieces the title marked when its Direct3D layer marks every write
    // (direct stream to Core 2 without Same64 / sent_ shadow traffic)
    inline void SendSimple(const State& s) {
        static_assert(sizeof(State::simple) == sizeof(g_simple_dirty) * 8 * kSimplePiece * sizeof(uint32_t));
        static_assert(kSimplePiece * sizeof(uint32_t) == 64);
        if (!g_simple_tracked) {
            DeltaRange({At(s, &s.simple), sizeof(s.simple)}, reinterpret_cast<const uint8_t*>(&s));
            return;
        }
        const uint32_t base_off = uint32_t(At(s, &s.simple));
        for (size_t w = 0; w < g_simple_dirty.size(); w++) {
            for (uint64_t bits = g_simple_dirty[w]; bits; bits &= bits - 1) {
                size_t chunk = w * 64 + size_t(std::countr_zero(bits));
                cur_->bytes.append_delta(base_off + uint32_t(chunk * 64), &s.simple[chunk * kSimplePiece], 64);
            }
            g_simple_dirty[w] = 0;
        }
    }

    // vsc whole, or only the pieces of 4 registers the Direct3D layer marked (direct stream to Core 2)
    inline void SendVsc(const State& s) {
        static_assert(sizeof(State::vsc) == 48 * 64);
        if (!g_simple_tracked) {
            DeltaRange({At(s, &s.vsc), sizeof(s.vsc)}, reinterpret_cast<const uint8_t*>(&s));
            return;
        }
        const uint32_t base_off = uint32_t(At(s, &s.vsc));
        for (uint64_t bits = g_vsc_dirty & kVscAll; bits;) {
            const uint32_t first = std::countr_zero(bits);
            const uint32_t count = std::countr_one(bits >> first);
            cur_->bytes.append_delta(base_off + first * 64, &s.vsc[first * 4], count * 64);
            bits &= ~0ull << (first + count);
        }
        g_vsc_dirty = 0;
    }

    // what changed since the last command, in 64 byte pieces
    void SendState(const State& s, Cmd& c) {
        const uint8_t* now = reinterpret_cast<const uint8_t*>(&s);
        size_t first = cur_->bytes.size();
        PrefetchHeaders(s);
        SendSimple(s);
        SendVsc(s);
        if (g_simple_tracked) {
            const auto send_ranges = [&](auto& dirty, const auto& ranges) {
                if (!dirty) return;
                uint32_t mask = dirty;
                dirty = 0;
                for (; mask; mask &= mask - 1) {
                    const Range& r = ranges[size_t(std::countr_zero(mask))];
                    cur_->bytes.append_delta(uint32_t(r.off), now + r.off, uint32_t(r.len));
                }
            };
            const auto send_chunks = [&](auto& dirty, const Range& range) {
                if (!dirty) return;
                uint32_t mask = dirty;
                dirty = 0;
                for (; mask; mask &= mask - 1) {
                    const size_t offset = size_t(std::countr_zero(mask)) * 64;
                    if (offset >= range.len) break;
                    const size_t off = range.off + offset;
                    cur_->bytes.append_delta(uint32_t(off), now + off, uint32_t(std::min<size_t>(64, range.len - offset)));
                }
            };
            send_ranges(g_deferred_dirty, deferred_ranges_);
            send_chunks(g_complex_rs_dirty, complex_rs_range_);
            send_ranges(g_tss_ext_dirty, tss_ext_ranges_);
#ifdef __SWITCH__
            // ApplyPixelConstants already wrote the packed colors sent by SendSimple.
            g_psc_dirty = 0;
#else
            send_chunks(g_psc_dirty, psc_range_);
#endif
            if (g_misc_state_dirty) {
                for (size_t i = 0; i < misc_ranges_.size(); i++)  // the input range first, then viewport and scissors
                    if (g_misc_state_dirty & (i ? kMiscView : kMiscInput)) DeltaRange(misc_ranges_[i], now);
                g_misc_state_dirty = 0;
            }
        } else {
            for (const Range& r : ranges_) DeltaRange(r, now);
        }
        for (uint32_t bits = g_simple_tracked ? g_ff_dirty : kFfAll; bits; bits &= bits - 1)
            DeltaRange(ff_ranges_[std::countr_zero(bits)], now);
        g_ff_dirty = 0;
        std::array<uint32_t, 4> textures;
        for (size_t i = 0; i < 4; i++) textures[i] = s.textures[i] ? HeaderCached(s.textures[i], slot_tex_[i], true) : 0u;
        if (textures != sent_.textures) EmitField(&sent_.textures, &textures, sizeof(textures));
        if ((s.palettes[0] | s.palettes[1] | s.palettes[2] | s.palettes[3] |
             sent_.palettes[0] | sent_.palettes[1] | sent_.palettes[2] | sent_.palettes[3]) != 0) {
            std::array<uint32_t, 4> palettes;
            for (size_t i = 0; i < 4; i++) palettes[i] = s.palettes[i] ? HeaderCached(s.palettes[i], slot_pal_[i]) : 0u;
            if (palettes != sent_.palettes) EmitField(&sent_.palettes, &palettes, sizeof(palettes));
        }
        uint16_t smask = (g_simple_tracked ? g_streams_mask : 0xFFFFu) | sent_streams_mask_;
        for (uint32_t m = smask; m; m &= m - 1) {
            size_t i = size_t(std::countr_zero(m));
            auto st = s.streams[i];
            if (st.vb) st.vb = HeaderCached(st.vb, slot_vb_[i]);
            if (st.vb != sent_.streams[i].vb || st.stride != sent_.streams[i].stride ||
                st.offset != sent_.streams[i].offset) {
                EmitField(&sent_.streams[i], &st, sizeof(st));
                if (st.vb) sent_streams_mask_ |= uint16_t(1u << i);
                else sent_streams_mask_ &= uint16_t(~(1u << i));
            }
        }
        if (last_rt_batch_ != cur_->id || std::memcmp(&s.rt, &last_rt_in_, sizeof(Surface)) != 0) {
            last_rt_in_ = s.rt;
            last_rt_batch_ = cur_->id;
            Surface rt = s.rt;
            if (rt.header) rt.header = HeaderCached(rt.header, slot_rt_);
            if (std::memcmp(&rt, &sent_.rt, sizeof(rt)) != 0) EmitField(&sent_.rt, &rt, sizeof(rt));
        }
        if (last_zs_batch_ != cur_->id || std::memcmp(&s.zs, &last_zs_in_, sizeof(Surface)) != 0) {
            last_zs_in_ = s.zs;
            last_zs_batch_ = cur_->id;
            Surface zs = s.zs;
            if (zs.header) zs.header = HeaderCached(zs.header, slot_zs_);
            if (std::memcmp(&zs, &sent_.zs, sizeof(zs)) != 0) EmitField(&sent_.zs, &zs, sizeof(zs));
        }
        if (s.vs.get() != sent_.vs.get()) {
            sent_.vs = s.vs;
            c.vs = int32_t(cur_->vs.size());
            cur_->vs.push_back(s.vs);
        }
        if (s.ps.get() != sent_.ps.get()) {
            sent_.ps = s.ps;
            c.ps = int32_t(cur_->ps.size());
            cur_->ps.push_back(s.ps);
        }
        if (cur_->bytes.size() == first && c.vs < 0 && c.ps < 0) return;
        c.state_offset = uint32_t(first);
        c.state_bytes = uint32_t(cur_->bytes.size() - first);
        ++cur_->state_count;
    }

    inline void EmitField(void* field, const void* value, size_t n) {
        std::memcpy(field, value, n);
        cur_->bytes.append_delta(uint32_t(At(sent_, field)), value, uint32_t(n));
    }

    // the batch that last read a resource: by its header, or by its memory for a texture, whose surfaces (the
    // headers a title locks to write a level) are other objects over the same memory
    uint64_t LastUse(uint32_t resource) {
        if (!resource) return 0;
        uint64_t id = 0;
        if (HeaderCopy* p = headers_.Find(resource)) id = p->last_use;
        if (uint64_t* p = last_data_use_.Find(mem::VirtualFromPhysical(kernel::R32(resource + 4))))
            id = std::max(id, *p);
        return id;
    }

    // resources by guest header: the batch that last read them
    void Use(uint32_t header) {
        if (!header) return;
        headers_.GetOrInsert(header).last_use = cur_->id;
    }
    // the same target draw after draw: the set is only touched when it changes (ReadBack forgets the last one)
    void Written(const Surface& s) {
        if (!s.header) return;
        const uint32_t data = mem::VirtualFromPhysical(s.data);
        if (data == last_written_) return;
        written_.insert(data);
        last_written_ = data;
    }

    uint64_t Submit() {
        uint64_t id = cur_->id;
        Batch* next;
        {
            // the next batch under the same lock: taken after the wake, it met the render thread taking the lock too
            std::lock_guard lock(m_);
            queue_.push_back(cur_);
            next = TakeFree();
        }
        cv_.notify_one();
        cur_ = NewBatch(next);
        return id;
    }

    void Wait(uint64_t id, WaitFor kind, const char* why) {
        if (!id || done_.load() >= id) return;
        if (id >= cur_->id) id = Submit();
        auto t = Now();
        {
            Blocked blocked(*this);
            std::unique_lock lock(m_);
            done_cv_.wait(lock, [&] { return done_.load() >= id; });
        }
        uint64_t ns = Ns(t);
        g_perf_wait_ns += ns;
        g_perf_wait_kind_ns[size_t(kind)] += ns;
        if (why) {
            g_perf_waits++;
            if (diag::Perf()) LOG_FIRST(32, "render thread: the title waited %.2f ms for a %s", ns / 1e6, why);
        }
    }

    void Run() {
#if defined(__SWITCH__)
        svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 1u << 2);
        svcSetThreadPriority(CUR_THREAD_HANDLE, 0x2C);
        LOGI("placement: render thread on core 2, priority 0x2C");
#elif defined(_WIN32)
        using SetDescription = HRESULT(WINAPI*)(HANDLE, PCWSTR);
        if (auto set = reinterpret_cast<SetDescription>(
                reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetThreadDescription"))))
            set(GetCurrentThread(), L"render");
#else
#ifdef __APPLE__
        pthread_setname_np("render");
#else
        pthread_setname_np(pthread_self(), "render");
#endif
#endif
        for (;;) {
            Batch* b;
            {
                std::unique_lock lock(m_);
                cv_.wait(lock, [&] { return stop_ || park_ || !queue_.empty(); });
                if (park_) {
                    parked_ = true;
                    done_cv_.notify_all();
                    lock.unlock();
                    for (;;) std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                if (queue_.empty()) break;
                b = queue_.front();
                queue_.pop_front();
            }
            for (const Cmd& c : b->cmds) Execute(*b, c);
            uint64_t id = b->id;
            b->cmds.clear();
            b->state_count = 0;
            b->bytes.clear();
            b->vs.clear();
            b->ps.clear();
            {
                std::lock_guard lock(m_);
                free_.push_back(b);
                done_.store(id);
            }
            done_cv_.notify_all();
        }
        std::lock_guard lock(m_);
        exited_ = true;
        done_cv_.notify_all();
    }

    void Execute(const Batch& b, const Cmd& c) {
        // A guest index address is not an offset into the batch.
        const auto* bytes = b.bytes.data();
        if (c.state_bytes) {
            uint8_t* s = reinterpret_cast<uint8_t*>(&state_);
            const size_t vsc_at = At(state_, &state_.vsc);
            const auto* p = bytes + c.state_offset;
            const auto* end = p + c.state_bytes;
            while (p < end) {
                uint32_t head[2];
                std::memcpy(head, p, sizeof(head));
                const auto [offset, size] = head;
                p += sizeof(head);
                // Most deltas are one 64-byte state piece.
                if (size == 64) std::memcpy(s + offset, p, 64);
                else std::memcpy(s + offset, p, size);
                if (offset < vsc_at + sizeof(state_.vsc) && offset + size > vsc_at && size) {
                    const size_t first = offset > vsc_at ? (offset - vsc_at) / 64 : 0;
                    const size_t last = (std::min(offset + size - vsc_at, sizeof(state_.vsc)) - 1) / 64;
                    g_vsc_applied |= (~0ull << first) & ((1ull << (last + 1)) - 1);
                }
                p += size;
            }
        }
        if (c.vs >= 0) state_.vs = b.vs[size_t(c.vs)];
        if (c.ps >= 0) state_.ps = b.ps[size_t(c.ps)];
        switch (c.op) {
            case Op::Draw:
                inner_->Draw(state_, c.a, c.b, c.c,
                             c.d == 2 ? static_cast<const uint8_t*>(kernel::HostPtr(c.data)) : c.d == 1 ? bytes + c.data : nullptr);
                break;
            case Op::Clear: inner_->Clear(state_, c.a, c.size ? bytes + c.data : nullptr, c.b, c.c, c.f, c.d); break;
            case Op::Copy: {
                Surface surfaces[2];
                std::memcpy(surfaces, bytes + c.data, sizeof(surfaces));
                inner_->Copy(surfaces[0], surfaces[1], c.a, c.b, c.c, c.f, c.g);
                break;
            }
            case Op::Present: {
                Surface surface;
                std::memcpy(&surface, bytes + c.data, sizeof(surface));
                if (c.a) g_capture = true;
                inner_->Present(surface);
                if (c.a) g_capture = false;  // a renderer already capturing leaves it
                break;
            }
            case Op::Sync: inner_->Sync(c.a, 0); break;
            case Op::RecordLate: inner_->RecordLate(c.a); break;
            case Op::Flush: inner_->Flush(); break;
            case Op::Gamma: inner_->SetGamma(bytes + c.data); break;
            case Op::ClearReport: inner_->ClearReport(); break;
            case Op::GetReport: inner_->GetReport(c.a); break;
            case Op::Command: inner_->Command(state_, c.a, reinterpret_cast<const float*>(bytes + c.data), c.b); break;
        }
    }

    std::unique_ptr<Backend> inner_;
    bool live_;
    app::Renderer renderer_;
    uint32_t width_ = 0, height_ = 0;  // the guest size Init had, for a renderer swapped in
    std::vector<Range> ranges_, ff_ranges_, deferred_ranges_, misc_ranges_;
    Range complex_rs_range_{}, psc_range_{};
    std::array<Range, 4> tss_ext_ranges_{};

    // the title's thread
    struct HeaderCopy {
        uint32_t at = 0;
        uint32_t data_use_gen = 0;
        uint64_t made = 0;           // ring_pos_ after it was written
        uint64_t last_use = 0;       // batch id that last read this header
        uint64_t* data_use_ptr = nullptr;
        uint32_t last_data_use = 0;  // low half of the batch id that last updated last_data_use_
        uint32_t w[5] = {};
    };
    static_assert(sizeof(HeaderCopy) == 56);  // with its key one cache line (FlatMap::Entry)
    FlatMap<HeaderCopy> headers_;
    std::array<DataSlot, 256> l1_data_{};
    std::array<HeaderSlot, 4> slot_tex_{}, slot_pal_{};
    std::array<HeaderSlot, 16> slot_vb_{};
    HeaderSlot slot_rt_{}, slot_zs_{}, slot_ib_{};
    Surface last_rt_in_{}, last_zs_in_{};
    uint64_t last_rt_batch_ = 0, last_zs_batch_ = 0;
    uint32_t last_ib_va_ = 0;
    uint64_t last_ib_va_batch_ = 0;
    uint16_t sent_streams_mask_ = 0;
    uint32_t last_written_ = 0;  // the surface Written last put in written_
    std::vector<uint8_t> ramp_;  // the game's last gamma ramp, given again to a swapped in renderer
    uint32_t ring_ = 0;
    uint64_t ring_pos_ = 0;
    uint64_t capture_ticks_ = 0;
    Batch* cur_ = nullptr;
    std::atomic<uintptr_t> recorder_{0}, last_recorder_{0};  // Recording's
    State sent_;  // the state as the render thread will have it
    FlatMap<uint64_t> last_data_use_;  // textures by the guest memory they read
    std::unordered_set<uint32_t> written_;  // surfaces drawn since their last read-back, by data address
    std::unordered_set<uint32_t> read_;     // surfaces read back at least once
    std::unordered_set<uint64_t> logged_;   // perf diagnostic: read-backs named once, by address and kind
    uint64_t next_id_ = 0, last_present_ = 0;
    uint64_t presents_ = 0;

    // the render thread
    State state_;

    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    std::deque<Batch*> queue_;
    std::vector<Batch*> free_;
    std::atomic<uint64_t> done_{0};
    bool stop_ = false, exited_ = false;
    bool park_ = false, parked_ = false;
};

}  // namespace

// the clean exit's: true once the render thread waits between batches (after chaostheory-nx's src/d3d/render_thread.cpp)
bool ParkRenderThread() { return !g_threaded || g_threaded->Park(std::chrono::milliseconds(500)); }

std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner) {
    return std::make_unique<Threaded>(std::move(inner), false, app::Renderer::D3D12);
}

std::unique_ptr<Backend> CreateThreadedBackend(std::unique_ptr<Backend> inner, app::Renderer renderer) {
    return std::make_unique<Threaded>(std::move(inner), true, renderer);
}

}  // namespace gpu
