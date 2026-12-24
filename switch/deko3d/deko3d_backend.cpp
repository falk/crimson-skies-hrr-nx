// The title's Direct3D 8 calls drawn with deko3d on the Switch's Maxwell GPU. The same console path as the SDK's
// D3D12 backend (runtime/gpu/d3d12.cpp): guest surfaces become render targets at the console size, guest textures are
// decoded on the CPU and uploaded, the shaders are the SDK's translation as GLSL (nv2a_glsl.cpp) compiled by UAM.
//
// Frames: kFrames frames in flight. Each frame slot owns its command memory, its upload ring and the resources freed
// while it recorded; all of it is reused once the slot's fence (signalled after its present) has passed.
// Hazards: images carry the epoch of their last render, copy write and read; a write after a read or a read after a
// write in the same epoch takes a full barrier with image and L2 invalidation, which starts a new epoch.
// Descriptors: one image descriptor per image for its life, samplers cached by state; both tables written by the CPU,
// slots never reused before every frame that used them is done, new ones made visible by a descriptor invalidate.
#include <switch.h>
#include <deko3d.h>
#include <arm_acle.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <string>
#include <unordered_map>
#include <vector>

#include "app/app.h"
#include "quality.h"
#include "smaa/AreaTex.h"
#include "smaa/SearchTex.h"
#include "smaa/smaa_src.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "gpu/shaders.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "nv2a_glsl.h"
#include "shader_cache.h"
#include "draw_cache.h"
#include "constant_runs.h"
#include "gpu/simple_dirty.h"

// every memory block made (dkMemBlockCreate wrapped at link time, -Wl,--wrap; deko3d itself never calls it), for the
// relaunch's ShutdownForExit: the backend keeps its blocks for good, and the device's destruction leaves them, each one
// heap pages nvdrv maps (and the uncached ones with their cache attribute changed), which the next instance takes again
// (after chaostheory-nx's switch/deko3d/deko3d_backend.cpp)
static std::mutex g_blocks_lock;
static std::vector<DkMemBlock> g_blocks;

extern "C" {
DkMemBlock __real_dkMemBlockCreate(const DkMemBlockMaker* maker);
__attribute__((used)) DkMemBlock __wrap_dkMemBlockCreate(const DkMemBlockMaker* maker) {
    DkMemBlock b = __real_dkMemBlockCreate(maker);
    if (b) {
        std::lock_guard<std::mutex> lock(g_blocks_lock);
        g_blocks.push_back(b);
    }
    return b;
}
}

namespace gpu {
std::atomic<uint32_t> g_render_thread_handle{0};  // the renderer's thread, for the profiler's CS_PROF=render

namespace {

constexpr uint32_t kFrames = 2;
constexpr uint32_t kRingChunk = 8u << 20;   // upload ring chunk, per frame slot as needed
constexpr uint32_t kCmdChunk = 1u << 20;    // command memory chunk
constexpr uint32_t kImageDescs = 8192;
constexpr uint32_t kSamplerDescs = 1024;
constexpr uint32_t kReportSlots = 4096;     // counter reports in flight: two 16 byte reports per counted draw
constexpr uint64_t kStaleFrames = 8;        // frames a target may go unused and still be read back
constexpr uint32_t kSpanSlots = 32;        // GPU timestamps per frame around each submitted list (start, end pairs)
constexpr uint32_t kSceneChunk = 320;      // start long scene passes before the post-processing target switch
constexpr uint32_t kSubmitDraws = 200;      // a pass ending after this many unsubmitted draws is submitted early
constexpr uint32_t kMarks = 192;            // GPU timestamps per frame at render target changes (per pass GPU time)

using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

float Bits(uint32_t v) {
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

#if defined(__aarch64__)
void Color(uint32_t argb, float* o) {
    // ARGB (bytes B,G,R,A on little-endian) -> bytes R,G,B,A via rev + ror 8
    uint32_t rev = __builtin_bswap32(argb);
    uint32_t rgba = (rev >> 8) | (rev << 24);
    uint8x8_t u8 = vreinterpret_u8_u32(vdup_n_u32(rgba));
    uint32x4_t u32 = vmovl_u16(vget_low_u16(vmovl_u8(u8)));
    vst1q_f32(o, vmulq_n_f32(vcvtq_f32_u32(u32), 1.0f / 255.0f));
}
#else
// n / 255 for each byte, the same correctly rounded quotients a division gives: SetConstants converts some twenty
// colours per draw, and the A57 divides slowly
constexpr std::array<float, 256> kUnorm8 = [] {
    std::array<float, 256> t{};
    for (int i = 0; i < 256; i++) t[size_t(i)] = float(i) / 255.0f;
    return t;
}();

void Color(uint32_t argb, float* o) {
    o[0] = kUnorm8[(argb >> 16) & 255];
    o[1] = kUnorm8[(argb >> 8) & 255];
    o[2] = kUnorm8[argb & 255];
    o[3] = kUnorm8[argb >> 24];
}
#endif

uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + a - 1) & ~(a - 1); }

// bytes per row of a 32 bit surface in guest memory, rounded to 64
uint32_t GuestPitch(uint32_t width) { return (width * 4 + 63) & ~63u; }

// --- console enums (GL values) to deko3d ---

DkBlendFactor Blend(uint32_t v, bool alpha) {
    switch (v) {
        case 0: return DkBlendFactor_Zero;
        case 1: return DkBlendFactor_One;
        case 0x300: return alpha ? DkBlendFactor_SrcAlpha : DkBlendFactor_SrcColor;
        case 0x301: return alpha ? DkBlendFactor_InvSrcAlpha : DkBlendFactor_InvSrcColor;
        case 0x302: return DkBlendFactor_SrcAlpha;
        case 0x303: return DkBlendFactor_InvSrcAlpha;
        case 0x304: return DkBlendFactor_DstAlpha;
        case 0x305: return DkBlendFactor_InvDstAlpha;
        case 0x306: return alpha ? DkBlendFactor_DstAlpha : DkBlendFactor_DstColor;
        case 0x307: return alpha ? DkBlendFactor_InvDstAlpha : DkBlendFactor_InvDstColor;
        case 0x308: return DkBlendFactor_SrcAlphaSaturate;
        case 0x8001: return DkBlendFactor_ConstColor;
        case 0x8002: return DkBlendFactor_InvConstColor;
        case 0x8003: return DkBlendFactor_ConstAlpha;
        case 0x8004: return DkBlendFactor_InvConstAlpha;
        default: return DkBlendFactor_One;
    }
}

DkBlendOp BlendOp(uint32_t v) {
    switch (v) {
        case 0x800A: return DkBlendOp_Sub;
        case 0x800B: return DkBlendOp_RevSub;
        case 0x8007: return DkBlendOp_Min;
        case 0x8008: return DkBlendOp_Max;
        default: return DkBlendOp_Add;
    }
}

// D3DCMP_NEVER 0x200 to D3DCMP_ALWAYS 0x207, deko3d's order from 1
DkCompareOp Cmp(uint32_t v) { return DkCompareOp(v >= 0x200 && v <= 0x207 ? v - 0x200 + 1 : 8); }

DkStencilOp StencilOp(uint32_t v) {
    switch (v) {
        case 0: return DkStencilOp_Zero;
        case 0x1E01: return DkStencilOp_Replace;
        case 0x1E02: return DkStencilOp_Incr;
        case 0x1E03: return DkStencilOp_Decr;
        case 0x150A: return DkStencilOp_Invert;
        case 0x8507: return DkStencilOp_IncrWrap;
        case 0x8508: return DkStencilOp_DecrWrap;
        default: return DkStencilOp_Keep;
    }
}

// D3DTADDRESS: 1 wrap, 2 mirror, 3 clamp, 4 border, 5 clamp to edge
DkWrapMode Address(uint32_t v) {
    switch (v) {
        case 2: return DkWrapMode_MirroredRepeat;
        case 3: case 5: return DkWrapMode_ClampToEdge;
        case 4: return DkWrapMode_ClampToBorder;
        default: return DkWrapMode_Repeat;
    }
}

DkImageFormat HostImageFormat(Host h) {
    switch (h) {
        case Host::BC1: return DkImageFormat_RGBA_BC1;
        case Host::BC2: return DkImageFormat_RGBA_BC2;
        case Host::BC3: return DkImageFormat_RGBA_BC3;
        case Host::R32F: return DkImageFormat_R32_Float;
        case Host::R16Unorm: return DkImageFormat_R16_Unorm;
        default: return DkImageFormat_BGRA8_Unorm;
    }
}

// a vertex element's DXGI_FORMAT (as gpu::Assemble names them) as a deko3d attribute
bool VertexFormat(uint8_t dxgi, DkVtxAttribState& a) {
    a.isBgra = 0;
    switch (dxgi) {
        case 2: a.size = DkVtxAttribSize_4x32; a.type = DkVtxAttribType_Float; return true;   // R32G32B32A32_FLOAT
        case 6: a.size = DkVtxAttribSize_3x32; a.type = DkVtxAttribType_Float; return true;   // R32G32B32_FLOAT
        case 16: a.size = DkVtxAttribSize_2x32; a.type = DkVtxAttribType_Float; return true;  // R32G32_FLOAT
        case 41: a.size = DkVtxAttribSize_1x32; a.type = DkVtxAttribType_Float; return true;  // R32_FLOAT
        case 42: a.size = DkVtxAttribSize_1x32; a.type = DkVtxAttribType_Uint; return true;   // R32_UINT
        case 87: a.size = DkVtxAttribSize_4x8; a.type = DkVtxAttribType_Unorm; a.isBgra = 1; return true;  // B8G8R8A8
        case 28: a.size = DkVtxAttribSize_4x8; a.type = DkVtxAttribType_Unorm; return true;   // R8G8B8A8_UNORM
        case 49: a.size = DkVtxAttribSize_2x8; a.type = DkVtxAttribType_Unorm; return true;   // R8G8_UNORM
        case 61: a.size = DkVtxAttribSize_1x8; a.type = DkVtxAttribType_Unorm; return true;   // R8_UNORM
        case 13: a.size = DkVtxAttribSize_4x16; a.type = DkVtxAttribType_Snorm; return true;  // R16G16B16A16_SNORM
        case 37: a.size = DkVtxAttribSize_2x16; a.type = DkVtxAttribType_Snorm; return true;  // R16G16_SNORM
        case 58: a.size = DkVtxAttribSize_1x16; a.type = DkVtxAttribType_Snorm; return true;  // R16_SNORM
        case 14: a.size = DkVtxAttribSize_4x16; a.type = DkVtxAttribType_Sint; return true;   // R16G16B16A16_SINT
        case 38: a.size = DkVtxAttribSize_2x16; a.type = DkVtxAttribType_Sint; return true;   // R16G16_SINT
        case 59: a.size = DkVtxAttribSize_1x16; a.type = DkVtxAttribType_Sint; return true;   // R16_SINT
        default: return false;
    }
}

// --- memory ---

struct Mem {
    DkMemBlock block = nullptr;
    uint32_t offset = 0, size = 0, chunk = 0;
    uint8_t* cpu = nullptr;
    DkGpuAddr gpu = 0;
    explicit operator bool() const { return block != nullptr; }
};

// free spans over memblocks grown on demand (after deko9's Heap)
class Heap {
public:
    void Init(DkDevice dev, uint32_t flags, uint32_t chunk, uint32_t tail = 0) {
        dev_ = dev, flags_ = flags, chunk_ = chunk, tail_ = tail;
    }
    bool Alloc(uint32_t size, uint32_t align, Mem& out) {
        if (!size) return false;
        align = std::max<uint32_t>(align, 256);
        size = AlignUp(size, 256);
        for (int attempt = 0; attempt < 2; attempt++) {
            for (uint32_t c = 0; c < chunks_.size(); c++) {
                Chunk& ch = chunks_[c];
                for (auto it = ch.free.begin(); it != ch.free.end(); ++it) {
                    uint32_t span = it->first, span_size = it->second, start = AlignUp(span, align);
                    if (uint64_t(start - span) + size > span_size) continue;
                    uint32_t end = span + span_size;
                    ch.free.erase(it);
                    if (start > span) ch.free[span] = start - span;
                    if (start + size < end) ch.free[start + size] = end - (start + size);
                    out.block = ch.block;
                    out.offset = start;
                    out.size = size;
                    out.chunk = c;
                    out.gpu = dkMemBlockGetGpuAddr(ch.block) + start;
                    void* cpu = (flags_ & DkMemBlockFlags_CpuAccessMask) ? dkMemBlockGetCpuAddr(ch.block) : nullptr;
                    out.cpu = cpu ? static_cast<uint8_t*>(cpu) + start : nullptr;
                    return true;
                }
            }
            if (attempt) break;
            uint32_t bytes = AlignUp(std::max(chunk_, size + align + tail_), DK_MEMBLOCK_ALIGNMENT);
            DkMemBlockMaker m;
            dkMemBlockMakerDefaults(&m, dev_, bytes);
            m.flags = flags_;
            DkMemBlock block = dkMemBlockCreate(&m);
            if (!block) {
                LOGE("deko3d: no memblock of %u KiB (flags %X)", bytes >> 10, flags_);
                return false;
            }
            Chunk ch{block, {}};
            ch.free[0] = bytes - tail_;
            chunks_.push_back(std::move(ch));
        }
        return false;
    }
    void Free(const Mem& m) {
        if (!m.block) return;
        auto& free = chunks_[m.chunk].free;
        uint32_t start = m.offset, size = m.size;
        auto next = free.lower_bound(start);
        if (next != free.end() && start + size == next->first) {
            size += next->second;
            next = free.erase(next);
        }
        if (next != free.begin()) {
            auto prev = std::prev(next);
            if (prev->first + prev->second == start) {
                start = prev->first;
                size += prev->second;
                free.erase(prev);
            }
        }
        free[start] = size;
    }

private:
    struct Chunk {
        DkMemBlock block;
        std::map<uint32_t, uint32_t> free;  // offset -> size
    };
    DkDevice dev_ = nullptr;
    uint32_t flags_ = 0, chunk_ = 0, tail_ = 0;
    std::vector<Chunk> chunks_;
};

// --- images ---

// an image with its memory, its descriptor slot and its hazard epochs
struct Img {
    DkImage image;
    DkImageLayout layout;
    Mem mem;
    uint32_t desc = ~0u;
    uint32_t desc_opaque = ~0u;  // the same view with alpha read as 1, for a target sampled as an alpha-less format
    DkImageFormat fmt = DkImageFormat_None;
    DkImageType type = DkImageType_2D;
    uint32_t w = 0, h = 0, d = 1, levels = 1;
    bool depth = false;
    uint64_t render = 0, copy_write = 0, read = 0;
    uint64_t render3d = 0, sample3d = 0, copy_read = 0;  // light barriers: the 3D engine's accesses by light_clock_
    bool live() const { return mem.block != nullptr; }
};

enum class Access : uint8_t { Sample, Render, CopyRead, CopyWrite };

struct Target {
    Img img;
    bool depth = false;
    uint32_t gw = 0, gh = 0;
    uint32_t data = 0, bytes = 0;
    uint64_t epoch = 0, sig = 0;  // last lock seen, guest memory as last matched
    uint64_t epoch_seen = ~0ull;  // DirtyEpochCounter when epoch was last checked
    bool drawn = false;           // the GPU wrote it since the last read back
    bool fixed = false;           // drawn larger by a fixed factor (a shadow map): its whole image, no dynamic resolution
    int zdir = 0;                 // a depth target: the compare direction last tested over it, 1 less, 2 greater
    uint32_t aw = 0, ah = 0;      // host pixels its picture covers (dynamic resolution), set when drawn
    std::vector<uint8_t> read;    // what Sync left in guest memory
    std::unique_ptr<Img> fb;      // copy read by draws that sample the target they render to
    uint64_t version = 1;         // counts the GPU's writes (binds, clears, copies, uploads)
    std::unique_ptr<Img> small;   // its picture at the console's size, for passes shrinking an upscaled target
    uint64_t small_version = 0;   // the version small holds
    std::unique_ptr<Img> full;    // the scene drawn at a lowered load scale, stretched to the whole image (SceneEnd)
};

// a small texture the title rewrites between draws (its text, a line at a time): the last few contents kept decoded
// on the GPU by their bytes' hash, so a line drawn again every frame binds its image instead of decoding and uploading.
// Sixteen: the pause menu writes more lines than four through each of its two 512x64 text textures, so every line
// was evicted before its next frame and uploaded again (seven a frame, 0.8 ms each: the menu at 50 fps on the Lite)
constexpr int kTexVariants = 16;
struct Tex {
    Img img;
    TextureDesc d;
    uint32_t levels = 1;
    uint64_t sig = 0, frame = 0, palette = 0, epoch = 0;
    uint64_t epoch_seen = ~0ull;  // DirtyEpochCounter when epoch was last looked up
    Img alt[kTexVariants - 1];           // variants 1 and up (variant 0 is img)
    uint64_t hash[kTexVariants] = {};    // each variant's content, 0 none
    uint64_t used[kTexVariants] = {};    // the upload or bind that last chose it
    int cur = 0;                         // the variant the bytes hold now
    uint64_t uploaded = 0;               // the frame of the last upload, and how many frames in a row had one
    uint32_t streak = 0;
    uint8_t stable = 0;                  // consecutive unchanged checks (re-verified every 16 frames once >= 4)
    bool reported = false;               // logged once as uploaded frame after frame
    Img& Variant(int v) { return v ? alt[v - 1] : img; }
};

// MemSig hashes a surface up to kSigWholeMax bytes whole, a bigger one as evenly spaced samples
constexpr uint32_t kSigWholeMax = 65536;
constexpr uint32_t kSigSamples = 64;
constexpr uint32_t kSigSampleBytes = 64;

// A change check of n bytes: four CRC32C streams over interleaved 8 byte words, the A57 retiring one crc32cx a cycle
// while gpu::Hash's chain of 128 bit multiplies takes several per 16 bytes (it ran over every texture every frame)
// Inline so the 348-byte pixel key and 64-byte texture samples specialize to fixed sizes.
inline __attribute__((always_inline)) uint64_t Sig(const uint8_t* p, size_t n, uint64_t seed) {
    uint32_t a = uint32_t(seed), b = uint32_t(seed >> 32), c = ~a, d = ~b;
    size_t i = 0;
    for (; i + 32 <= n; i += 32) {
        // Separate loads keep the four words in general registers on devkitA64.
        uint64_t w0, w1, w2, w3;
        std::memcpy(&w0, p + i, 8);
        std::memcpy(&w1, p + i + 8, 8);
        std::memcpy(&w2, p + i + 16, 8);
        std::memcpy(&w3, p + i + 24, 8);
        a = __crc32cd(a, w0);
        b = __crc32cd(b, w1);
        c = __crc32cd(c, w2);
        d = __crc32cd(d, w3);
    }
    // The entire tail belongs to stream A, in little-endian byte order.
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        a = __crc32cd(a, w);
    }
    if (i + 4 <= n) {
        uint32_t w;
        std::memcpy(&w, p + i, 4);
        a = __crc32cw(a, w);
        i += 4;
    }
    for (; i < n; i++) a = __crc32cb(a, p[i]);
    a = __crc32cw(a, uint32_t(n));
    return (uint64_t(a ^ c) << 32 | (b ^ d)) ^ (uint64_t(c) << 7) ^ (uint64_t(d) << 39);
}

uint64_t MemSig(uint32_t data, uint32_t total) {
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
    uint64_t sig = 0x9E3779B97F4A7C15ull ^ total;
    if (total <= kSigWholeMax) return Sig(p, total, sig);
    for (uint32_t i = 0; i < kSigSamples; i++) {
        const uint8_t* sample = p + uint64_t(total - kSigSampleBytes) * i / (kSigSamples - 1);
        sig = Sig(sample, kSigSampleBytes, sig);
    }
    return sig;
}

// MemSig samples a big surface and misses small writes: after a Sync every byte is compared
bool Changed(const Target& t) {
    if (t.drawn || t.read.empty()) return false;
    uint32_t row = t.gw * 4, pitch = GuestPitch(t.gw);
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++)
        if (std::memcmp(p + size_t(y) * pitch, &t.read[size_t(y) * row], row)) return true;
    return false;
}

// a lock alone proves nothing, reads lock too: only changed bytes mean the CPU wrote it
bool LatchCpuWrite(Target& t) {
    const uint64_t counter = DirtyEpochCounter();
    if (t.epoch_seen == counter) return false;
    t.epoch_seen = counter;
    uint64_t e = DirtyEpoch(t.data);
    if (e <= t.epoch) return false;
    t.epoch = e;
    uint64_t sig = MemSig(t.data, t.bytes);
    if (sig == t.sig && !Changed(t)) return false;
    t.sig = sig;
    return true;
}

uint64_t TargetMapKey(uint32_t data, bool depth) { return uint64_t(data) << 1 | (depth ? 1 : 0); }

constexpr uint32_t kFmtD16 = 0x2C;     // D3DFMT_D16
constexpr uint32_t kFmtLinD16 = 0x30;  // D3DFMT_LIN_D16
uint8_t ShadowDepthKind(uint32_t format) { return format == kFmtD16 || format == kFmtLinD16 ? 2 : 1; }

TexKind TextureKind(const TextureDesc& d) {
    if (d.cube) return kTexCube;
    if (d.depth > 1) return kTex3D;
    return kTex2D;
}

// D3DTRANSFORMSTATETYPE indices into s.transforms
constexpr size_t kTsView = 2;
constexpr size_t kTsProjection = 3;
constexpr size_t kTsTexture0 = 16;
constexpr size_t kTsWorld = 256;

void MatMul(const float* x, const float* y, float* o) {
#if defined(__aarch64__)
    float32x4_t y0 = vld1q_f32(y + 0);
    float32x4_t y1 = vld1q_f32(y + 4);
    float32x4_t y2 = vld1q_f32(y + 8);
    float32x4_t y3 = vld1q_f32(y + 12);
    for (int r = 0; r < 4; r++) {
        float32x4_t xr = vld1q_f32(x + r * 4);
        float32x4_t acc = vmulq_laneq_f32(y0, xr, 0);
        acc = vfmaq_laneq_f32(acc, y1, xr, 1);
        acc = vfmaq_laneq_f32(acc, y2, xr, 2);
        acc = vfmaq_laneq_f32(acc, y3, xr, 3);
        vst1q_f32(o + r * 4, acc);
    }
#else
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++)
            o[r * 4 + c] = x[r * 4] * y[c] + x[r * 4 + 1] * y[4 + c] + x[r * 4 + 2] * y[8 + c] + x[r * 4 + 3] * y[12 + c];
#endif
}

// GLSL `v * M` over a column major block reads the transpose of the row major matrix
void Transpose(const float* m, float* o) {
#if defined(__aarch64__)
    float32x4_t r0 = vld1q_f32(m + 0);
    float32x4_t r1 = vld1q_f32(m + 4);
    float32x4_t r2 = vld1q_f32(m + 8);
    float32x4_t r3 = vld1q_f32(m + 12);
    float32x4_t t0 = vtrn1q_f32(r0, r1);
    float32x4_t t1 = vtrn2q_f32(r0, r1);
    float32x4_t t2 = vtrn1q_f32(r2, r3);
    float32x4_t t3 = vtrn2q_f32(r2, r3);
    vst1q_f32(o + 0, vcombine_f32(vget_low_f32(t0), vget_low_f32(t2)));
    vst1q_f32(o + 4, vcombine_f32(vget_low_f32(t1), vget_low_f32(t3)));
    vst1q_f32(o + 8, vcombine_f32(vget_high_f32(t0), vget_high_f32(t2)));
    vst1q_f32(o + 12, vcombine_f32(vget_high_f32(t1), vget_high_f32(t3)));
#else
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) o[c * 4 + r] = m[r * 4 + c];
#endif
}

void InverseTranspose3x3(const float* wv, float* n) {
    float det = wv[0] * (wv[5] * wv[10] - wv[6] * wv[9]) - wv[1] * (wv[4] * wv[10] - wv[6] * wv[8]) +
                wv[2] * (wv[4] * wv[9] - wv[5] * wv[8]);
    float id = det != 0 ? 1.0f / det : 0.0f;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) {
            int r1 = (r + 1) % 3, r2 = (r + 2) % 3, c1 = (c + 1) % 3, c2 = (c + 2) % 3;
            n[r * 4 + c] = (wv[r1 * 4 + c1] * wv[r2 * 4 + c2] - wv[r1 * 4 + c2] * wv[r2 * 4 + c1]) * id;
        }
}

// D3DLIGHT8 as floats: Type, Diffuse[4], Specular[4], Ambient[4], Position[3], Direction[3], Range, Falloff,
// Attenuation0 to 2, Theta, Phi
void LightToView(const std::array<uint32_t, 26>& l, const float* vm, float (&o)[7][4]) {
    float f[26];
    std::memcpy(f, l.data(), sizeof(f));
    for (int j = 0; j < 4; j++) {
        o[0][j] = f[1 + j];
        o[1][j] = f[5 + j];
        o[2][j] = f[9 + j];
    }
    const float* pos = f + 13;
    const float* dir = f + 16;
    for (int j = 0; j < 3; j++) {
        o[3][j] = pos[0] * vm[j] + pos[1] * vm[4 + j] + pos[2] * vm[8 + j] + vm[12 + j];
        o[4][j] = dir[0] * vm[j] + dir[1] * vm[4 + j] + dir[2] * vm[8 + j];
    }
    o[3][3] = f[19];
    o[4][3] = f[20];
    o[5][0] = f[21];
    o[5][1] = f[22];
    o[5][2] = f[23];
    o[6][0] = std::cos(f[24] * 0.5f);
    o[6][1] = std::cos(f[25] * 0.5f);
}

uint32_t Simple(const State& s, uint32_t method) { return s.simple[method >> 2]; }

// console texture formats (XDK D3DFORMAT) that store an alpha channel; a read of any other gives alpha 1
bool GuestFormatHasAlpha(uint32_t f) {
    switch (f) {
        case 0x00: case 0x03: case 0x05: case 0x07: case 0x11: case 0x13: case 0x16: case 0x17: case 0x1C: case 0x1E:
        case 0x24: case 0x25: case 0x27: case 0x28: case 0x29:
            return false;
        default: return true;
    }
}

// the draw's shaders: what they are made from and their cache keys
struct DrawShaders {
    bool prog = false, quad = false, fixed_transform = false;
    FixedKey fk;
    uint64_t vkey = 0, pkey = 0;
    const DkShader* vs = nullptr;
    const DkShader* ps = nullptr;
};

constexpr uint32_t kQuadVertices = 6;
constexpr uint64_t kDeclarationSalt = 0x10000;
constexpr uint64_t kPretransformedSalt = 0x5A5A;
constexpr uint64_t kQuadSalt = 0xC3C30000;

// A small draw whose every float2 input lies in 0..1 is sampled clamped (see the D3D12 backend's UnitTexcoords)
bool UnitTexcoords(const Assembled& a) {
    constexpr float kLo = -1e-4f, kHi = 1.0001f;
    if (!a.vertices.empty() || !a.vertex_count || a.vertex_count > 4096) return false;
    bool any = false;
    for (int r = 0; r < 16; r++) {
        const VertexElement& e = a.elements[size_t(r)];
        if (!(a.regs >> r & 1) || e.format != 16) continue;  // DXGI_FORMAT_R32G32_FLOAT
        const VertexBuffer& vb = a.buffers[e.buffer];
        if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes) return false;
        for (uint32_t v = 0; v < a.vertex_count; v++) {
            float uv[2];
            std::memcpy(uv, vb.src + size_t(v) * vb.stride + e.offset, sizeof(uv));
            if (!(uv[0] >= kLo && uv[0] <= kHi && uv[1] >= kLo && uv[1] <= kHi)) return false;
        }
        any = true;
    }
    return any;
}

// the present pass: the front buffer over the bound viewport, each channel through the gamma lookup
const char* kPresentVs = R"(#version 460
layout(location = 0) out vec2 uv;
layout(std140, binding = 0) uniform P { vec4 part; };
void main() {
    vec2 t = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    uv = t * part.xy;
    gl_Position = vec4(t * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);
}
)";
const char* kDepthCopyPs = R"(#version 460
layout(location = 0) in vec2 uv;
layout(binding = 0) uniform sampler2D img;
void main() { gl_FragDepth = texture(img, uv).r; }
)";
const char* kPresentPs = R"(#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 o;
layout(std140, binding = 0) uniform PresentP { vec4 part; };
layout(binding = 0) uniform sampler2D img;
layout(binding = 1) uniform sampler2D lut;
void main() {
    vec2 px = part.zw;
    vec2 hi = part.xy - px * 0.5;
    vec3 e = texture(img, uv).rgb;
    vec3 b = texture(img, clamp(uv + vec2(0.0, -px.y), vec2(0.0), hi)).rgb;
    vec3 h = texture(img, clamp(uv + vec2(0.0,  px.y), vec2(0.0), hi)).rgb;
    vec3 d = texture(img, clamp(uv + vec2(-px.x, 0.0), vec2(0.0), hi)).rgb;
    vec3 f = texture(img, clamp(uv + vec2( px.x, 0.0), vec2(0.0), hi)).rgb;
    // AMD FidelityFX CAS (5-tap cross): crisp detail without ringing on HUD text
    vec3 mn = min(min(min(b, h), min(d, f)), e);
    vec3 mx = max(max(max(b, h), max(d, f)), e);
    vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-5)), 0.0, 1.0));
    const float kPeak = -1.0 / 6.65;  // sharpness 0.45: mix(8.0, 5.0, 0.45)
    vec3 w = amp * kPeak;
    vec3 rgb = clamp((e + (b + h + d + f) * w) / (1.0 + 4.0 * w), 0.0, 1.0);
    ivec3 i = ivec3(rgb * 255.0 + 0.5);
    o = vec4(texelFetch(lut, ivec2(i.r, 0), 0).r, texelFetch(lut, ivec2(i.g, 0), 0).g, texelFetch(lut, ivec2(i.b, 0), 0).b, 1.0);

}
)";

// SMAA 1x (iryoku/smaa, switch/deko3d/smaa): luma edges, blending weights, neighbourhood blending, each a full screen
// triangle over the part of the picture drawn. The constants (binding 2, a slot the title's shaders leave free): part,
// the drawn part of the image in uv, and the image's metrics (1/w, 1/h, w, h)
std::string SmaaGlsl(int pass, bool vs) {
    std::string s = "#version 460\n#define SMAA_GLSL_4 1\n#define SMAA_PRESET_HIGH 1\n#define SMAA_RT_METRICS rtm\n";
    s += vs ? "#define SMAA_INCLUDE_PS 0\n" : "#define SMAA_INCLUDE_VS 0\n";
    s += "layout(std140, binding = 2) uniform SmaaP { vec4 part; vec4 rtm; };\n";
    for (const char* c : kSmaaSource) s += c;
    const char* tri = "    vec2 t = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);\n    uv = t * part.xy;\n"
                      "    gl_Position = vec4(t * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);\n";
    if (vs) {
        s += "layout(location = 0) out vec2 uv;\n";
        if (pass == 0)
            s += std::string("layout(location = 1) out vec4 o0;\nlayout(location = 2) out vec4 o1;\nlayout(location = 3) out vec4 o2;\n"
                             "void main() {\n") + tri + "    vec4 o[3];\n    SMAAEdgeDetectionVS(uv, o);\n    o0 = o[0], o1 = o[1], o2 = o[2];\n}\n";
        else if (pass == 1)
            s += std::string("layout(location = 1) out vec4 o0;\nlayout(location = 2) out vec4 o1;\nlayout(location = 3) out vec4 o2;\n"
                             "layout(location = 4) out vec2 pix;\nvoid main() {\n") + tri +
                 "    vec4 o[3];\n    SMAABlendingWeightCalculationVS(uv, pix, o);\n    o0 = o[0], o1 = o[1], o2 = o[2];\n}\n";
        else
            s += std::string("layout(location = 1) out vec4 o0;\nvoid main() {\n") + tri + "    SMAANeighborhoodBlendingVS(uv, o0);\n}\n";
        return s;
    }
    s += "layout(location = 0) in vec2 uv;\nlayout(location = 0) out vec4 col;\n";
    if (pass == 0)
        s += "layout(location = 1) in vec4 o0;\nlayout(location = 2) in vec4 o1;\nlayout(location = 3) in vec4 o2;\n"
             "layout(binding = 0) uniform sampler2D colorTex;\n"
             "void main() {\n    vec4 o[3] = vec4[3](o0, o1, o2);\n    col = vec4(SMAALumaEdgeDetectionPS(uv, o, colorTex), 0.0, 0.0);\n}\n";
    else if (pass == 1)
        s += "layout(location = 1) in vec4 o0;\nlayout(location = 2) in vec4 o1;\nlayout(location = 3) in vec4 o2;\n"
             "layout(location = 4) in vec2 pix;\n"
             "layout(binding = 0) uniform sampler2D edgesTex;\nlayout(binding = 1) uniform sampler2D areaTex;\n"
             "layout(binding = 2) uniform sampler2D searchTex;\n"
             "void main() {\n    vec4 o[3] = vec4[3](o0, o1, o2);\n"
             "    col = SMAABlendingWeightCalculationPS(uv, pix, o, edgesTex, areaTex, searchTex, vec4(0.0));\n}\n";
    else
        s += "layout(location = 1) in vec4 o0;\n"
             "layout(binding = 0) uniform sampler2D colorTex;\nlayout(binding = 1) uniform sampler2D blendTex;\n"
             "void main() {\n    col = SMAANeighborhoodBlendingPS(uv, o0, colorTex, blendTex);\n}\n";
    return s;
}

// the renderer's own full screen passes (SSAO): a triangle over the drawn part of an image, uv in the whole image's
// [0, 1] scaled by part; constants at binding 2 (part, px: 1/w 1/h of the full picture, the view's x and y scale; prm)
const char* kPostVs = R"(#version 460
layout(location = 0) out vec2 uv;
layout(std140, binding = 2) uniform PostP { vec4 part; vec4 px; vec4 prm; };
void main() {
    vec2 t = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    uv = t * part.xy;
    gl_Position = vec4(t * vec2(2.0, -2.0) + vec2(-1.0, 1.0), 0.0, 1.0);
}
)";
// depth to view space up to a scale: linear depth as 1 / (1 - z) (a perspective z buffer with the far plane well beyond
// the near one; the passes use depth ratios only), the x and y of the view from the pixel's place and px.zw
const char* kPostCommon = R"(#version 460
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 col;
layout(std140, binding = 2) uniform PostP { vec4 part; vec4 px; vec4 prm; };
float lin(float z) { return 1.0 / max(1.0 - z, 1e-6); }
)";
// SSAO at half size, in four passes over small images (the full size Z24S8 read once):
// 1. the scene's depth as linear depth (R32F: R16F's 11 bit mantissa, about 0.05% of the depth, rounded neighbouring
//    taps over the occlusion's threshold, 0.08% of it, in bands across the islands' slopes), 0 for the sky (z at or
//    past prm.w)
const char* kSsaoDepthPs = R"(
layout(binding = 0) uniform sampler2D depthTex;
void main() {
    float z = textureLod(depthTex, uv, 0.0).r;
    col = vec4(z >= prm.w ? 0.0 : min(lin(z), 50000.0));
}
)";
// 2. occlusion: four symmetric opposite pairs (8 taps total, no normal reconstruction needed): on any flat plane at any
//    tilt angle in perspective, the two unit vectors from P are exact opposites so dot(u1 + u2, V) == 0 identically;
//    only concave creases bending toward the camera contribute. Weighted by min falloff to avoid silhouette halos,
//    faded out at far depth so distant fogged islands stay clean. Out: occlusion, linear depth
const char* kSsaoPs = R"(
layout(binding = 0) uniform sampler2D linTex;
// At 720p the four radii are 4, 9, 14 and 19 pixels. Stay inside the 24-pixel
// falloff so every pair can contribute. Strength below keeps crease contrast similar.
const vec2 kPairs[4] = vec2[4](vec2(0.1667, 0.0), vec2(0.2652, 0.2652), vec2(0.0, 0.5833), vec2(-0.5598, 0.5598));
vec3 vp(vec2 t, float d, vec2 inv_part) {
    vec2 n = t * inv_part - 1.0;
    return vec3(n.x * px.z * d, -n.y * px.w * d, d);
}
void main() {
    float d = textureLod(linTex, uv, 0.0).r;
    float fade = clamp(1.0 - (d - 60.0) / 180.0, 0.0, 1.0);
    if (d <= 0.0 || fade <= 0.0) { col = vec4(1.0, d, 0.0, 0.0); return; }
    vec2 inv_part = 2.0 / part.xy;
    vec2 uv_max = part.xy - px.xy;
    vec3 P = vp(uv, d, inv_part);
    vec3 V = normalize(-P);
    float a = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    mat2 rot = mat2(cos(a), sin(a), -sin(a), cos(a));
    float rw = prm.x * px.x * 2.0 * px.z * d;  // the radius at P's depth, in view units
    float inv_rw2 = 1.0 / max(rw * rw, 1e-6);
    vec2 step_scale = prm.x * px.xy;
    float occ = 0.0;
    for (int i = 0; i < 4; i++) {
        vec2 delta = (rot * kPairs[i]) * step_scale;
        vec2 t1 = clamp(uv + delta, vec2(0.0), uv_max);
        vec2 t2 = clamp(uv - delta, vec2(0.0), uv_max);
        float d1 = textureLod(linTex, t1, 0.0).r;
        float d2 = textureLod(linTex, t2, 0.0).r;
        if (d1 > 0.0 && d2 > 0.0) {
            vec3 v1 = vp(t1, d1, inv_part) - P;
            vec3 v2 = vp(t2, d2, inv_part) - P;
            float l1 = dot(v1, v1), l2 = dot(v2, v2);
            float w = min(max(1.0 - l1 * inv_rw2, 0.0), max(1.0 - l2 * inv_rw2, 0.0));
            if (w > 0.0 && l1 > 1e-8 && l2 > 1e-8) {
                float h = dot(v1 * inversesqrt(l1) + v2 * inversesqrt(l2), V) * 0.5;
                occ += max(h, 0.0) * w;
            }
        }
    }
    col = vec4(clamp(1.0 - prm.y * fade * occ * 0.34, 0.25, 1.0), d, 0.0, 0.0);
}
)";
// 3. and 4. a five tap blur along prm.z (1: across, 0: down), each tap weighed by how close its depth is
const char* kSsaoBlurPs = R"(
layout(binding = 0) uniform sampler2D aoTex;
void main() {
    vec2 c = textureLod(aoTex, uv, 0.0).rg;
    if (c.g <= 0.0) { col = vec4(1.0, 0.0, 0.0, 0.0); return; }
    vec2 step = prm.z > 0.5 ? vec2(px.x * 2.0, 0.0) : vec2(0.0, px.y * 2.0);
    float sum = c.r, wsum = 1.0;
    float inv_thresh = 20.0 / c.g;
    for (int i = -2; i <= 2; i++) {
        if (i == 0) continue;
        vec2 t = textureLod(aoTex, uv + step * float(i), 0.0).rg;
        float w = t.g > 0.0 ? max(1.0 - abs(t.g - c.g) * inv_thresh, 0.0) : 0.0;
        sum += t.r * w;
        wsum += w;
    }
    col = vec4(sum / wsum, c.g, 0.0, 0.0);
}
)";
// 5. the occlusion over the scene (blended as destination times source)
const char* kSsaoApplyPs = R"(
layout(binding = 0) uniform sampler2D aoTex;
void main() { col = vec4(vec3(textureLod(aoTex, uv, 0.0).r), 1.0); }
)";

class DekoBackend;
DekoBackend* g_self = nullptr;

class DekoBackend final : public Backend {
public:
    bool Init(uint32_t width, uint32_t height) override;
    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override;
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points, float src_kx,
              float src_ky) override;
    void WaitGpuFrame(uint64_t n) override { WaitFrame(n); }
    void Present(const Surface& front) override;
    void Sync(uint32_t data, uint32_t size) override;
    void SyncLate(uint32_t data) override;
    bool DeliverLate(uint32_t data) override;
    void RecordLate(uint32_t data) override;
    void Flush() override {
        Submit(true);
        DeliverReports(true);
    }
    void SetGamma(const uint8_t* ramp) override {
        std::memcpy(ramp_, ramp, sizeof(ramp_));
        ramp_dirty_ = true;
    }
    void ClearReport() override { counted_.clear(); }
    void GetReport(uint32_t report) override {
        LOG_FIRST(4, "deko3d: visibility report %08X over %zu counted draws", report, counted_.size());
        reports_.push_back({report, counted_, frame_});
    }

    // until the GPU has drawn present number n, counted from 0
    void WaitFrame(uint64_t n);
    // present n drawn, not waiting: false while it is queued or not presented yet
    void ShutdownForExit();
    void StopWorkers() {
        poll_stop_.store(true);
        shaders_.Stop();
    }
    bool FrameDone(uint64_t n);

private:
    struct Slot {
        DkFence fence{};
        bool pending = false;
        std::vector<Mem> cmd;  // command memory chunks; the first is added at frame start
        uint32_t cmd_next = 0;
        std::vector<Mem> ring;
        uint32_t ring_chunk = 0, ring_used = 0;
        std::vector<Mem> garbage;          // memory freed while the slot recorded
        std::vector<Mem> read_garbage;     // read back memory freed while the slot recorded
        std::vector<uint32_t> free_descs;  // image descriptors freed while the slot recorded
        std::vector<uint64_t> marks;       // the pass each GPU timestamp of the frame starts
        uint32_t spans = 0;                // span timestamps written this frame
        std::vector<uint32_t> mark_draws;  // draws (and blended draws << 16) recorded in each
    };
    struct Span {
        uint8_t* cpu;
        DkGpuAddr gpu;
    };

    static void AddCmdMemory(void* user, DkCmdBuf, size_t min);
    Slot& Cur() { return slots_[frame_ % kFrames]; }
    Span Upload(uint32_t size, uint32_t align = 256);
    void BeginFrame();
    void Submit(bool wait);
    uint32_t unsubmitted_draws_ = 0;  // draws recorded since the last submit
    void Barrier();
    void Hazard(Img& img, Access a);
    void HazardsDone(Img& img, Access a);
    void LightBarrier();
    uint64_t light_clock_ = 1;
    bool light_barriers_ = false;  // settings.toml light_barriers: 3D-to-3D hazards wait for fragments only

    // images
    bool CreateImage(Img& img, DkImageType type, DkImageFormat fmt, uint32_t w, uint32_t h, uint32_t d,
                     uint32_t levels, uint32_t flags);
    void FreeImage(Img& img);
    uint32_t AllocDesc(const Img& img, bool opaque = false);
    uint32_t SamplerSlot(const DkSampler& sm);
    void ImageView(const Img& img, DkImageView& v);
    void UploadPixels(Img& img, uint32_t level, uint32_t face, const uint8_t* px, uint32_t pitch, uint32_t w,
                      uint32_t h, uint32_t depth, uint32_t row_bytes, uint32_t rows);
    void CopyToImage(Img& img, uint32_t level, uint32_t face, DkGpuAddr src, uint32_t w, uint32_t h, uint32_t depth);
    std::vector<uint8_t> decode_px_;  // a level decoded where it is read again (DilateTransparent), reused

    // targets
    Target* FindTarget(const Surface& s, bool depth);
    Target* EnsureTarget(const Surface& s, bool depth);
    void ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it);
    uint64_t SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const;
    void UploadTarget(Target& t, const Surface& s);
    bool BindTargets(const State& s);
    void BindRenderTargets(Target* rt, Target* ds);
    bool DepthCopy(const State& s);
    bool TargetStale(uint32_t data) const;
    bool ReadTarget(Target& t, std::vector<uint8_t>& px);
    bool ReadTargetInto(Target& t, const Mem& m);

    // draws
    void EnsureShaders(const State& s, const Assembled& a, DrawShaders& sh);
    struct Stage {
        TexInfo info[4];
        const Img* img[4] = {};
        bool rt[4] = {};
        bool has[4] = {};    // desc[i] holds the stage's texture
        TextureDesc desc[4];
        float wide[4] = {};  // host texels per console texel of a target read into a smaller one, else 0
        float kx[4] = {1, 1, 1, 1}, ky[4] = {1, 1, 1, 1};  // host texels per guest texel of a sampled target
        float fx[4] = {1, 1, 1, 1}, fy[4] = {1, 1, 1, 1};  // the part of its image drawn this frame
        float hw[4] = {}, hh[4] = {};                       // its image's size
        bool blur[4] = {};
        bool opaque[4] = {};  // a target read as a format without alpha: alpha samples as 1 like the console's
        bool shrunk[4] = {};  // an upscaled target sampled through its console sized copy
    };
    void BindTexture(const State& s, int i, Stage& st);
    const Img* BindGuestTexture(const State& s, int i, const TextureDesc& d, const FormatInfo& fi, Stage& st);
    void SetSamplersAndTextures(const State& s, const Assembled& a, const Stage& st, const PixelKey& pk);
    void SetPipelineState(const State& s, const Assembled& a, uint32_t prim);
    void SetConstants(const State& s, const DrawShaders& sh, const Stage& st, uint32_t gw, uint32_t gh, bool points);
    void SetViewportScissor(const State& s, uint32_t gw);
    void DrawGeometry(const Assembled& a);
    void DeliverReports(bool all = false);

    // present
    void CreateSwapchain(uint32_t w, uint32_t h);
    void DestroySwapchain();
    void Screenshot(const Surface& front);
    void WriteTargetTga(Target& t, const char* suffix);
    void LogPerf();
    void ReleaseOldTextures();
    void PresentPass(Img& img, uint32_t aw, uint32_t ah, uint32_t x, uint32_t y, uint32_t w, uint32_t h);
    // SMAA 1x on the picture before it is presented (settings.toml smaa)
    struct Smaa {
        Img edges, blend, out, area, search, stencil;  // stencil: the edge pixels, for the weight pass
        const DkShader* vs[3] = {};
        const DkShader* ps[3] = {};
        Mem ubo;
        bool ready = false;  // tables and shaders made
        bool ok = false;     // ready and asked for
    } smaa_;
    void SmaaInit();
    Img* SmaaRun(Target& t);
    // a full screen pass of the renderer's own: vs and ps over dst's top left vw x vh, the inputs bound from texture
    // slot 0 (image, linear filtering), constants c (n floats) at binding 2 from ubo; multiply blends dst by the output
    // stencil: a depth-stencil image bound with dst; mode 1 draws only where SSAO's mark (bit 7) is clear, 2 writes 1
    // where the pass draws (it clears the stencil first), 3 draws only where it holds 1
    void PostPass(const DkShader* vs, const DkShader* ps, Img& dst, uint32_t vw, uint32_t vh,
                  std::initializer_list<std::pair<Img*, bool>> inputs, bool clear, bool multiply, const float* c, uint32_t n,
                  const Mem& ubo, Img* stencil = nullptr, int stencil_mode = 0);
    // SSAO over the opaque 3D scene (settings.toml ssao): run once a frame, at the first draw without a depth buffer
    // after the scene's (the 2D and post passes), or at the present
    struct Ssao {
        Img lin, ao, blur;  // half size: linear depth (R16F), occlusion and depth (RG16F) twice for the blur
        const DkShader* vs = nullptr;
        const DkShader* ps[4] = {};  // depth, occlusion, blur, apply
        Mem ubo;
        bool ready = false;
        bool ok = false;
    } ssao_;
    uint64_t ssao_rt_ = 0, ssao_ds_ = 0;  // this frame's scene: its colour and depth targets' keys, 0 none
    uint64_t ssao_frame_ = ~0ull;         // the frame the occlusion was last applied in (once a frame)
    void SsaoInit();
    void SsaoRun(Target& rt, Target& ds);
    // the end of this frame's 3D scene (the first draw without a depth buffer after it, or the present): SSAO, then
    // SMAA on the scene alone, so the HUD and text drawn after stay as sharp as they are
    void SceneEnd();
    // settings.toml changed while running: the picture options applied (SMAA and SSAO made on first use, the shadow
    // map made again at its new size, the pixel shaders again for the other shadow filter)
    void ApplyQuality();

    DkDevice dev_ = nullptr;
    DkQueue queue_ = nullptr;
    DkCmdBuf cmd_ = nullptr;
    Heap image_heap_, upload_heap_, read_heap_;
    Mem descs_;  // image descriptors then sampler descriptors
    Mem reports_mem_;
    uint32_t report_next_ = 0;
    std::vector<uint32_t> free_descs_;
    std::unordered_map<uint64_t, uint32_t> samplers_;
    uint32_t sampler_next_ = 0;
    uint64_t sampler_epoch_ = 1;
    struct LastSampler {
        DkSampler value{};
        uint64_t epoch = 0;
        uint32_t slot = 0;
    } last_sampler_[4];
    uint64_t draw_epoch_ = 1;
    template<class T> bool Changed(dk::DrawCache<T>& cache, const T& value) {
        return cache.Update(value, draw_epoch_);
    }
    dk::DrawCache<DkColorState> color_cache_;
    dk::DrawCache<DkBlendState> blend_cache_;
    dk::DrawCache<DkColorWriteState> write_cache_;
    dk::DrawCache<DkDepthStencilState> depth_cache_;
    dk::DrawCache<DkRasterizerState> raster_cache_;
    dk::DrawCache<std::array<float, 4>> blend_const_cache_;
    dk::DrawCache<std::array<float, 3>> depth_bias_cache_;
    dk::DrawCache<std::array<uint32_t, 3>> stencil_cache_;
    dk::DrawCache<std::array<const DkShader*, 2>> shader_cache_;
    dk::DrawCache<std::array<DkResHandle, 4>> texture_cache_;
    dk::DrawCache<DkViewport> viewport_cache_;
    dk::DrawCache<DkScissor> scissor_cache_;
    uint64_t attrib_epoch_ = 0, buffer_epoch_ = 0;
    uint16_t attrib_regs_ = 0;
    std::array<VertexElement, 16> attrib_elements_{};
    std::array<DkVtxBufferState, 16> buffer_states_{};
    uint32_t buffer_count_ = 0;
    bool descs_dirty_ = false;
    uint64_t clock_ = 1;
    bool list_work_ = false;

    Slot slots_[kFrames];
    uint64_t frame_ = 0;  // presents so far; the frame being recorded uses slot frame_ % kFrames
    uint32_t movie_target_ = 0;  // full-screen movie and its subtitles, for this frame only
    float movie_aspect_ = 0;
    std::atomic<uint64_t> done_through_{0};  // presents 0 .. done_through_ - 1 are drawn
    // WaitGpuFrame, from the title's thread: present n's fence, at n % 4 with n + 1 beside it
    std::mutex present_m_;
    DkFence present_fence_[4]{};
    uint64_t present_n_[4] = {};
    std::atomic<uint64_t> wait_ns_{0};
    DkFence sync_fence_{};

    DkSwapchain swap_ = nullptr;
    Img swap_img_[3];
    uint32_t disp_w_ = 0, disp_h_ = 0;
    NWindow* win_ = nullptr;

    std::unordered_map<uint64_t, Target> targets_;
    uint64_t target_bloom_ = 0;  // 64-bit filter on (data >> 12) & 63 to skip targets_.find() on plain textures
    std::unordered_map<uint32_t, uint64_t> target_used_;
    std::unordered_map<uint64_t, Tex> textures_;
    struct RecentTex {
        uint64_t key = 0;
        Tex* val = nullptr;
    };
    std::array<RecentTex, 512> recent_tex_{};
    Img dummy_[4];  // 2D, 2D, 3D, cube: a stage without a texture reads (0, 0, 0, 1)
    // the title's gamma ramp (red, green, blue, 256 each) as a 256 x 1 lookup the present pass reads, when not identity
    uint8_t ramp_[768] = {};
    bool ramp_dirty_ = false, gamma_ = false;
    Img lut_;
    const DkShader* present_vs_ = nullptr;
    const DkShader* present_ps_ = nullptr;
    Target* bound_rt_ = nullptr;
    Target* bound_ds_ = nullptr;
    uint32_t guest_w_ = 640, guest_h_ = 480;
    // host pixels per guest pixel of every target: the guest's 640x480 (anamorphic 16:9 in the title's widescreen
    // mode) drawn at the 1280x720 internal resolution
    float sx_ = 1.0f, sy_ = 1.0f;
    uint32_t aniso_ = 8;
    uint32_t HostW(uint32_t gw) const { return std::max(1u, uint32_t(std::lround(gw * sx_))); }
    uint32_t HostH(uint32_t gh) const { return std::max(1u, uint32_t(std::lround(gh * sy_))); }
    // which targets are drawn at the internal resolution: the guest's full screen ones (the scene, its depth, the
    // front buffers); the glow chain's and shadow maps' smaller targets stay at their guest size
    // the part of a target drawing writes now. Full size, except under load: the upscaled full screen targets (the
    // 3D scene, its depth, the front buffers) drawn over a smaller part (load_scale_) while the GPU's frame nears the
    // 16.7 ms of a refresh. The explosions' smoke (stacks of screen-sized blended sprites, pure fill) took the Lite's
    // GPU to 18-22 ms a frame at 720p; the present stretches the part over the display as it does the whole. Shadow
    // maps (fixed) and targets at their guest size stay whole
    using HandheldScale = platform::HandheldScale;
    HandheldScale handheld_scale_ = HandheldScale::Legacy;
    unsigned load_hot_ = 0;
    uint32_t scaled_frames_ = 0, gpu_over_ = 0;
    double gpu_peak_ = 0;
    float load_scale_ = 1.0f;
    // the scene of this frame stretched to full size (SceneEnd): the 2D after it (HUD, text, menus) draws at the whole
    // size, never moved or softened by the scale. Cleared at each frame's start
    bool scene_full_ = false;
    float load_min_ = 1.0f;   // the smallest scale since the last stats line
    uint32_t load_calm_ = 0;  // frames in a row well under the budget, before the scale steps up again
    bool Scaled(const Target& t) const { return !t.fixed && (t.img.w != t.gw || t.img.h != t.gh); }
    uint32_t NowW(const Target& t) const {
        return Scaled(t) && load_scale_ < 1.0f && !scene_full_ ? std::max(1u, uint32_t(t.img.w * load_scale_) & ~1u) : t.img.w;
    }
    uint32_t NowH(const Target& t) const {
        return Scaled(t) && load_scale_ < 1.0f && !scene_full_ ? std::max(1u, uint32_t(t.img.h * load_scale_) & ~1u) : t.img.h;
    }
    void SteerLoad(double gpu_ms);
    void SceneFull(Target& t);
    // a shadow map: a square power of two depth surface of at most 512 (the 3D scene's depth is the console's
    // size), drawn shadow_scale times larger for sharper shadows
    uint32_t ShadowScale(bool depth, uint32_t gw, uint32_t gh) const {
        if (!depth || gw != gh || gw > 512 || (gw & (gw - 1)) || (gw == guest_w_ && gh == guest_h_)) return 1;
        return platform::GetQuality().shadow_scale;
    }
    // the part holding the target's picture: as large as when it was last drawn (reads, copies out, samples, present)
    uint32_t AW(const Target& t) const { return t.aw ? t.aw : NowW(t); }
    uint32_t AH(const Target& t) const { return t.ah ? t.ah : NowH(t); }
    // the target is drawn into now: its picture's part becomes this frame's
    void Drawn(Target& t) { t.aw = NowW(t), t.ah = NowH(t), ++t.version; }
    bool EnsureFb(Target& t);
    Img* Shrunk(Target& t);
    void Rescale(Target& t);
    Mem present_ubo_;
    bool ScaleTarget(uint32_t gw, uint32_t gh) const { return gw == guest_w_ && gh == guest_h_; }
    // guest sized BGRA images that CPU pixels pass through on the way into a scaled target and out of it
    std::unordered_map<uint64_t, Img> staging_;
    Img* Staging(uint32_t w, uint32_t h);

    std::unordered_map<uint64_t, const DkShader*> vshaders_, pshaders_;
    std::unordered_map<uint64_t, uint64_t> vwait_, pwait_;  // shader keys compiling on the cache's worker: the GLSL's hash
    uint64_t last_vs_key_ = 0, last_ps_key_ = 0;
    const DkShader* last_vs_ = nullptr;
    const DkShader* last_ps_ = nullptr;
    // CPU copies of the last constants pushed to the GPU
    std::array<std::array<float, 4>, 192> last_vc_{};
    DrawConstants last_dc_{};
    std::array<uint32_t, 18> last_pc_{};  // packed colors corresponding to last_dc_.pc
    // the vertex constants and the draw constants live in one buffer each for the renderer's life; a draw pushes the
    // 16 byte registers that changed inline (pipelined: earlier draws keep the old values, after deko9's PushConstants)
    Mem vc_ubo_, dc_ubo_;
    bool binding_2d_ = false;
    float hud_[4] = {1, 0, 0, 0};  // this draw's DrawConstants::hud (HudFit; zw the snap to host pixels, 0 none)
    bool consts_valid_ = false;
    void PushChanged(const Mem& ubo, void* shadow, const void* now, uint32_t bytes);
    void PushRange(const Mem& ubo, void* shadow, const void* now, uint32_t offset, uint32_t bytes);
    uint32_t dummy_sampler_slot_ = 0;
    uint32_t dummy_sampler_epoch_ = 0;
    // per-frame upload-ring dedup for repeated draws of the same VB slice (shadow + main + multipass), cleared on BeginFrame or lock
    struct VbCacheSlot {
        const uint8_t* src = nullptr;
        uint32_t bytes = 0;
        uint32_t gen = 0;
        DkGpuAddr gpu = 0;
    };
    static constexpr uint32_t kVbCacheSize = 4096;  // power of 2, zero heap allocations
    std::array<VbCacheSlot, kVbCacheSize> vb_cache_{};
    uint32_t vb_cache_gen_ = 1;
    uint64_t vb_frame_epoch_ = 0;
    static constexpr uint32_t kUnitTcCacheSize = 1024;
    struct UnitTcSlot {
        const uint8_t* src = nullptr;
        uint64_t epoch = 0, offsets = 0;
        uint32_t stride = 0;
        uint16_t vcount = 0;
        uint8_t fields = 0;
        bool val = false;
    };
    std::array<UnitTcSlot, kUnitTcCacheSize> unit_tc_cache_{};
    bool UnitTexcoordsCached(const Assembled& a) {
        if (!a.vertices.empty() || !a.vertex_count || a.vertex_count > 4096 || a.buffer_count != 1 || !a.buffers[0].va ||
            InUpRing(a.buffers[0].va))
            return UnitTexcoords(a);
        // Only float2 fields affect the test. The same buffer can be bound under
        // different declarations, even with the same set of registers enabled.
        const auto& vb = a.buffers[0];
        if (!vb.src || !vb.stride || uint64_t(a.vertex_count) * vb.stride > vb.bytes) return false;
        uint64_t offsets = 0;
        uint8_t fields = 0;
        for (uint32_t bits = a.regs; bits; bits &= bits - 1) {
            const auto& e = a.elements[std::countr_zero(bits)];
            if (e.format != 16) continue;
            if (fields == 4) return UnitTexcoords(a);
            offsets = (offsets << 16) | e.offset;
            ++fields;
        }
        if (!fields) return false;
        // Compare the epoch in the slot instead of clearing the table on every resource lock.
        const uint64_t ep = DirtyEpochCounter();
        const uint64_t key = uintptr_t(vb.src) ^ (uint64_t(a.vertex_count) << 16) ^ offsets ^ vb.stride;
        const uint32_t idx = uint32_t((key * 11400714819323198485ull) >> (64 - std::countr_zero(kUnitTcCacheSize)));
        UnitTcSlot& sl = unit_tc_cache_[idx];
        if (sl.src == vb.src && sl.epoch == ep && sl.vcount == a.vertex_count && sl.stride == vb.stride &&
            sl.fields == fields && sl.offsets == offsets) return sl.val;
        const bool res = UnitTexcoords(a);
        sl = {vb.src, ep, offsets, vb.stride, uint16_t(a.vertex_count), fields, res};
        return res;
    }
    void ClearVbCache() {
        if (++vb_cache_gen_ == 0) {
            vb_cache_.fill({});
            vb_cache_gen_ = 1;
        }
    }
    static inline uint32_t VbCacheSlotIndex(const uint8_t* src, uint32_t bytes) {
        return uint32_t(((uintptr_t(src) * 11400714819323198485ull) ^ (uint64_t(bytes) * 0x9E3779B97F4A7C15ull)) >> 52) &
               (kVbCacheSize - 1);
    }
    DkGpuAddr FindVbCache(const uint8_t* src, uint32_t bytes) const {
        uint32_t i = VbCacheSlotIndex(src, bytes);
        for (uint32_t step = 0; step < 8; step++) {
            const VbCacheSlot& s = vb_cache_[(i + step) & (kVbCacheSize - 1)];
            if (s.gen != vb_cache_gen_) return 0;
            if (s.src == src && s.bytes == bytes) return s.gpu;
        }
        return 0;
    }
    void PutVbCache(const uint8_t* src, uint32_t bytes, DkGpuAddr gpu) {
        uint32_t i = VbCacheSlotIndex(src, bytes);
        for (uint32_t step = 0; step < 8; step++) {
            VbCacheSlot& s = vb_cache_[(i + step) & (kVbCacheSize - 1)];
            if (s.gen != vb_cache_gen_ || (s.src == src && s.bytes == bytes)) {
                s = {src, bytes, vb_cache_gen_, gpu};
                return;
            }
        }
        vb_cache_[i] = {src, bytes, vb_cache_gen_, gpu};
    }
    ShaderCache shaders_;
    Assembled asm_;

    struct Counted {
        uint32_t before, after;  // report slots
        float area;              // host samples per guest pixel of the target drawn
    };
    struct Report {
        uint32_t va;
        std::vector<Counted> counted;
        uint64_t frame;
    };
    std::vector<Counted> counted_;
    std::vector<Report> reports_;

    struct Late {
        Mem buf[kFrames + 1];
        uint64_t frame[kFrames + 1] = {};
        uint32_t gw = 0, gh = 0, next = 0;
        uint64_t delivered = ~0ull;
        uint64_t delivered_sig = 0;  // MemSig of guest memory right after DeliverLate wrote it
        bool sig_ready = false;
    };
    std::unordered_map<uint32_t, Late> late_;
    std::mutex late_m_;  // DeliverLate runs on the title's thread

    struct Perf {
        double present = 0, sync = 0, wait = 0, texup = 0, compile = 0;
        double assemble = 0, bind = 0, consts = 0, geometry = 0;  // parts of draw
        uint64_t draw_ticks = 0;
        uint64_t draws = 0, upload = 0, texups = 0, syncs = 0, compiles = 0;
    } perf_;
    // what the draws asked for, to find anything dropped or unsupported (logged with the perf lines)
    struct Census {
        uint64_t drop_asm = 0, drop_target = 0, drop_shader = 0, drop_vfmt = 0;
        uint64_t stage_tex[4] = {}, stage_unused[4] = {}, no_desc = 0, bad_fmt = 0, decode_fail = 0, dummy_kind_mismatch = 0;
        uint64_t cube = 0, vol = 0, p8 = 0, p8_nopal = 0, dxt = 0, linear = 0, mipped = 0, mips_dropped = 0, rt = 0, shadow = 0, wide = 0;
        uint64_t prog = 0, ff = 0, final_comb = 0, modes[32] = {}, ffops[32] = {};
        uint64_t alphatest = 0, blend = 0, points = 0, lines = 0, fog = 0, aniso = 0, lodbias = 0, specular = 0, wire = 0;
        uint32_t bad_formats[8] = {};
        uint64_t fb_copies = 0;
        double fb_mb = 0;
    } census_;
    void CountDraw(const State& s, const Assembled& a, const PixelKey& pk, const Stage& st);
    void LogCensus(double n);
    Clock::time_point perf_t_ = Clock::now();
    Clock::time_point last_present_t_ = Clock::now();
    std::vector<float> intervals_;  // ms between presents since the last perf line
    // GPU timestamps of each slot's frame start and end, in reports_mem_ past the counter slots
    double gpu_ms_ = 0;
    std::unordered_map<uint64_t, double> pass_ms_;  // GPU ms by pass label since the last perf line
    std::string pass_seq_;                          // one frame's passes in order, for the log
    // CS_RENDER_DIAG=1: the per pass GPU timestamps, the census of what draws use, the pass and draw descriptions;
    // without it only the fps, frame time and resolution lines
    bool diag_ = false;
    bool draw_dump_ = false;  // CS_DRAW_DUMP=1: diag_ plus the per-draw dump (~150 KB per dump, stalls a slow nxlink)

    // targets in a compressible memory kind (deko9's r_deko9RtCompression, on by default there): the memory controller
    // compresses colour and depth for every GPU engine, only the CPU would see other bytes and it never maps a target
    static constexpr uint32_t kRenderFlags = DkImageFlags_UsageRender | DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression;
    void Mark(uint64_t label);
    uint32_t MarkSlot(uint32_t i) const { return kReportSlots + kSpanSlots * kFrames + uint32_t(frame_ % kFrames) * kMarks + i; }
    uint32_t SpanSlot(uint32_t i) const { return kReportSlots + uint32_t(frame_ % kFrames) * kSpanSlots + i; }
    // the GPU's time for the frame: timestamps around each list it runs, so neither a read back's wait nor the
    // recording after it counts
    void SpanTimestamp();
    uint32_t gpu_frames_ = 0;
    uint32_t shot_every_ = 0;
    // the SD card polled off the render thread: an fopen there takes milliseconds, and the once a second check in
    // Present (snap, settings.toml) made one late frame a second on the Lite. The poll thread raises the flags, the
    // render thread applies them in Present
    std::thread poll_thread_;
    std::atomic<bool> poll_stop_{false}, snap_req_{false}, quality_req_{false};
    std::mutex poll_lock_;
    platform::Quality polled_quality_;
    void PollLoop();

public:
    ~DekoBackend() override {
        poll_stop_.store(true);
        if (poll_thread_.joinable()) poll_thread_.join();
    }

private:
};

// --- device, frames, memory ---

bool DekoBackend::Init(uint32_t width, uint32_t height) {
    guest_w_ = width;
    guest_h_ = height;
    {
        unsigned rw = 1280, rh = 720;
#ifdef CS_RENDER_DIAGNOSTICS
        diag_ = true;
#endif
        // or CS_RENDER_DIAG=1 (env.txt): the same without a rebuild
        aniso_ = platform::GetQuality().aniso;
        // the ramp the identity until the title sets one, applied from the first frame (display_gamma)
        for (int c = 0; c < 3; c++)
            for (int i = 0; i < 256; i++) ramp_[c * 256 + i] = uint8_t(i);
        ramp_dirty_ = true;
        light_barriers_ = platform::GetQuality().light_barriers;
        dk::g_soft_shadows = platform::GetQuality().shadow_soft && platform::GetQuality().shadow_scale > 1;
        if (const char* e = std::getenv("CS_RENDER_DIAG"); e && *e == '1') diag_ = true;
        if (const char* e = std::getenv("CS_DRAW_DUMP"); e && *e == '1') diag_ = draw_dump_ = true;
        auto& quality = platform::GetQuality();
        quality.handheld = platform::LaunchScale(quality.handheld);
        handheld_scale_ = quality.handheld;
        LOGI("deko3d: handheld resolution %s", handheld_scale_ == HandheldScale::Fixed ? "fixed" :
             handheld_scale_ == HandheldScale::Legacy ? "legacy" : "adaptive");
        sx_ = float(rw) / float(width);
        sy_ = float(rh) / float(height);
    }
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;
    dm.cbDebug = [](void*, const char* ctx, DkResult r, const char* msg) { LOGE("deko3d: %s: %d %s", ctx, int(r), msg ? msg : ""); };
    dev_ = dkDeviceCreate(&dm);
    if (!dev_) return false;
    image_heap_.Init(dev_, DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image, 64u << 20);
    upload_heap_.Init(dev_, DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached, kRingChunk);
    read_heap_.Init(dev_, DkMemBlockFlags_CpuCached | DkMemBlockFlags_GpuCached, 4u << 20);

    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, dev_);
    qm.flags = DkQueueFlags_Graphics | DkQueueFlags_HighPrio;
    qm.commandMemorySize = 1u << 20;
    qm.flushThreshold = 128u << 10;
    queue_ = dkQueueCreate(&qm);
    if (!queue_) return false;

    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, dev_);
    cm.userData = this;
    cm.cbAddMem = AddCmdMemory;
    cmd_ = dkCmdBufCreate(&cm);

    uint32_t desc_bytes = kImageDescs * sizeof(DkImageDescriptor) + kSamplerDescs * sizeof(DkSamplerDescriptor);
    if (!upload_heap_.Alloc(desc_bytes, 256, descs_) || !upload_heap_.Alloc((kReportSlots + kSpanSlots * kFrames + kFrames * kMarks) * 16, 256, reports_mem_)) return false;
    if (!upload_heap_.Alloc(AlignUp(sizeof(last_vc_), 256), DK_UNIFORM_BUF_ALIGNMENT, vc_ubo_) ||
        !upload_heap_.Alloc(AlignUp(sizeof(DrawConstants), 256), DK_UNIFORM_BUF_ALIGNMENT, dc_ubo_) ||
        !upload_heap_.Alloc(256, DK_UNIFORM_BUF_ALIGNMENT, present_ubo_))
        return false;
    std::memset(descs_.cpu, 0, desc_bytes);
    std::memset(reports_mem_.cpu, 0, (kReportSlots + kSpanSlots * kFrames + kFrames * kMarks) * 16);
    for (uint32_t i = kImageDescs; i-- > 0;) free_descs_.push_back(i);

    shaders_.Init(dev_, "sdmc:/switch/crimsonskies/shaders", dk::kGeneratorVersion);
    win_ = nwindowGetDefault();
    bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    CreateSwapchain(docked ? 1920 : 1280, docked ? 1080 : 720);

    BeginFrame();
    // unbound stages: 1x1 (0, 0, 0, 1) of each kind
    static const uint8_t black[4 * 6] = {0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255, 0, 0, 0, 255};
    for (int k = 0; k < 4; k++) {
        DkImageType type = k == kTex3D ? DkImageType_3D : k == kTexCube ? DkImageType_Cubemap : DkImageType_2D;
        CreateImage(dummy_[k], type, DkImageFormat_BGRA8_Unorm, 1, 1, type == DkImageType_Cubemap ? 6 : 1, 1,
                    type == DkImageType_3D ? 0 : DkImageFlags_Usage2DEngine);
        for (uint32_t f = 0; f < (type == DkImageType_Cubemap ? 6u : 1u); f++) UploadPixels(dummy_[k], 0, f, black, 4, 1, 1, 1, 4, 1);
    }
    CreateImage(lut_, DkImageType_2D, DkImageFormat_BGRA8_Unorm, 256, 1, 1, 1, DkImageFlags_Usage2DEngine);
    platform::SetPictureControls(platform::GetQuality());
    present_vs_ = shaders_.Get(ShaderCache::kVertex, kPresentVs);
    present_ps_ = shaders_.Get(ShaderCache::kFragment, kPresentPs);
    if (platform::GetQuality().smaa) SmaaInit();
    if (platform::GetQuality().ssao) SsaoInit();
    Submit(true);
    if (FILE* f = std::fopen("sdmc:/switch/crimsonskies/shots", "r")) {
        unsigned every = 0;
        if (std::fscanf(f, "%u", &every) == 1) shot_every_ = every;
        std::fclose(f);
    }
    g_self = this;
    LOGI("deko3d: renderer up, guest %ux%u drawn at %ux%u, display %ux%u, anisotropy %u", width, height, HostW(width), HostH(height),
         disp_w_, disp_h_, aniso_);
    return true;
}

void DekoBackend::CreateSwapchain(uint32_t w, uint32_t h) {
    for (Img& img : swap_img_) {
        DkImageLayoutMaker lm;
        dkImageLayoutMakerDefaults(&lm, dev_);
        lm.flags = DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine | DkImageFlags_HwCompression;
        lm.format = DkImageFormat_RGBA8_Unorm;
        lm.dimensions[0] = w;
        lm.dimensions[1] = h;
        dkImageLayoutInitialize(&img.layout, &lm);
        image_heap_.Alloc(uint32_t(dkImageLayoutGetSize(&img.layout)), dkImageLayoutGetAlignment(&img.layout), img.mem);
        dkImageInitialize(&img.image, &img.layout, img.mem.block, img.mem.offset);
        img.w = w;
        img.h = h;
        img.fmt = DkImageFormat_RGBA8_Unorm;
    }
    const DkImage* imgs[3] = {&swap_img_[0].image, &swap_img_[1].image, &swap_img_[2].image};
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, dev_, win_, imgs, 3);
    swap_ = dkSwapchainCreate(&sm);
    dkSwapchainSetSwapInterval(swap_, 1);
    disp_w_ = w;
    disp_h_ = h;
}

// the queue is idle
void DekoBackend::DestroySwapchain() {
    dkSwapchainDestroy(swap_);
    swap_ = nullptr;
    for (Img& img : swap_img_) {
        image_heap_.Free(img.mem);
        img = Img{};
    }
}

void DekoBackend::AddCmdMemory(void* user, DkCmdBuf cmd, size_t min) {
    auto* self = static_cast<DekoBackend*>(user);
    Slot& slot = self->Cur();
    if (slot.cmd_next >= slot.cmd.size() || slot.cmd[slot.cmd_next].size < min) {
        Mem m;
        if (!self->upload_heap_.Alloc(std::max<uint32_t>(kCmdChunk, AlignUp(uint32_t(min), 4096)), 256, m)) return;
        slot.cmd.insert(slot.cmd.begin() + slot.cmd_next, m);
    }
    const Mem& m = slot.cmd[slot.cmd_next++];
    dkCmdBufAddMemory(cmd, m.block, m.offset, m.size);
}

// the slot of the frame about to be recorded: its previous use done, its memory free again
void DekoBackend::BeginFrame() {
    scene_full_ = false;
    movie_target_ = 0;
    ++draw_epoch_;
    ClearVbCache();
    vb_frame_epoch_ = DirtyEpochCounter();
    Slot& slot = Cur();
    if (slot.pending) {
        auto t = Clock::now();
        dkFenceWait(&slot.fence, -1);
        perf_.wait += Ms(t);
        slot.pending = false;
        // GPU timer ticks (614.4 MHz) to ms
        uint64_t b = 0, busy = 0;
        for (uint32_t i = 0; i + 1 < slot.spans; i += 2) {
            uint64_t t0, t1;
            std::memcpy(&t0, reports_mem_.cpu + SpanSlot(i) * 16 + 8, 8);
            std::memcpy(&t1, reports_mem_.cpu + SpanSlot(i + 1) * 16 + 8, 8);
            if (t1 > t0) busy += t1 - t0;
            b = t1;
        }
        if (busy) {
            double ms = double(busy) * 625.0 / 384.0 / 1e6;
            gpu_ms_ += ms, gpu_frames_++;
            gpu_peak_ = std::max(gpu_peak_, ms);
            gpu_over_ += ms > 1000.0 / 60.0;
            if (!diag_) SteerLoad(ms);
        }
        // each pass from its mark to the next, the last to the frame's end
        for (size_t m = 0; m < slot.marks.size(); m++) {
            uint64_t t0, t1;
            std::memcpy(&t0, reports_mem_.cpu + MarkSlot(uint32_t(m)) * 16 + 8, 8);
            if (m + 1 < slot.marks.size()) std::memcpy(&t1, reports_mem_.cpu + MarkSlot(uint32_t(m + 1)) * 16 + 8, 8);
            else t1 = b;
            if (t1 > t0) pass_ms_[slot.marks[m]] += double(t1 - t0) * 625.0 / 384.0 / 1e6;
            if (diag_ && frame_ % 300 == 0 && m < 48) {
                // a frame's passes in order, every few seconds
                char one[96];
                uint64_t l = slot.marks[m];
                std::snprintf(one, sizeof(one), " [%zu %ux%u%s%s %u/%u %.2f]", m, uint32_t(l >> 32), uint32_t(l >> 16) & 0xFFFF,
                              l & 4 ? "*" : "", l & 2 ? "+z" : "", slot.mark_draws[m] & 0xFFFF, slot.mark_draws[m] >> 16,
                              t1 > t0 ? double(t1 - t0) * 625.0 / 384.0 / 1e6 : 0.0);
                pass_seq_ += one;
            }
        }
        if (!pass_seq_.empty()) {
            LOGI("deko3d: passes (target draws/blended ms):%s", pass_seq_.c_str());
            pass_seq_.clear();
        }
    }
    if (frame_ >= kFrames) done_through_.store(std::max<uint64_t>(done_through_.load(), frame_ - kFrames + 1));
    for (const Mem& m : slot.garbage) {
        // command and ring chunks never come here; everything else is image memory or read back memory
        if (m.size) image_heap_.Free(m);
    }
    slot.garbage.clear();
    for (const Mem& m : slot.read_garbage) read_heap_.Free(m);
    slot.read_garbage.clear();
    for (uint32_t d : slot.free_descs) free_descs_.push_back(d);
    slot.free_descs.clear();
    slot.marks.clear();
    slot.mark_draws.clear();
    slot.ring_chunk = 0;
    slot.ring_used = 0;
    slot.cmd_next = 0;
    dkCmdBufClear(cmd_);
    AddCmdMemory(this, cmd_, kCmdChunk);
    dkCmdBufBindImageDescriptorSet(cmd_, descs_.gpu, kImageDescs);
    dkCmdBufBindSamplerDescriptorSet(cmd_, descs_.gpu + kImageDescs * sizeof(DkImageDescriptor), kSamplerDescs);
    bound_rt_ = bound_ds_ = nullptr;
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 0, vc_ubo_.gpu, vc_ubo_.size);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 1, dc_ubo_.gpu, dc_ubo_.size);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Fragment, 1, dc_ubo_.gpu, dc_ubo_.size);
    Cur().spans = 0;
    SpanTimestamp();
    DeliverReports();
}

DekoBackend::Span DekoBackend::Upload(uint32_t size, uint32_t align) {
    Slot& slot = Cur();
    perf_.upload += size;
    for (;;) {
        if (slot.ring_chunk < slot.ring.size()) {
            Mem& m = slot.ring[slot.ring_chunk];
            uint32_t at = AlignUp(slot.ring_used, align);
            if (uint64_t(at) + size <= m.size) {
                slot.ring_used = at + size;
                return {m.cpu + at, m.gpu + at};
            }
            if (slot.ring_used == 0 && size > m.size) {
                // a chunk too small for this alone: a bigger one in its place, the small one goes with the frame
                Mem big;
                if (!upload_heap_.Alloc(AlignUp(size, 4096), 256, big)) return {nullptr, 0};
                slot.ring.insert(slot.ring.begin() + slot.ring_chunk, big);
                continue;
            }
            slot.ring_chunk++;
            slot.ring_used = 0;
            continue;
        }
        Mem m;
        if (!upload_heap_.Alloc(std::max(kRingChunk, AlignUp(size, 4096)), 256, m)) {
            LOGE("deko3d: upload ring out of memory");
            return {nullptr, 0};
        }
        slot.ring.push_back(m);
    }
}

// the recorded commands to the GPU; wait: until it ran them
void DekoBackend::SpanTimestamp() {
    Slot& slot = Cur();
    if (slot.spans >= kSpanSlots) return;
    dkCmdBufReportCounter(cmd_, DkCounter_Timestamp, reports_mem_.gpu + SpanSlot(slot.spans++) * 16);
}

void DekoBackend::Submit(bool wait) {
    // the list's end; the commands after it open a new span (the last pair is cut when they would not fit)
    if (Cur().spans % 2 == 1 && Cur().spans + 2 < kSpanSlots) SpanTimestamp();
    DkCmdList list = dkCmdBufFinishList(cmd_);
    dkQueueSubmitCommands(queue_, list);
    unsubmitted_draws_ = 0;
    if (wait) {
        dkQueueSignalFence(queue_, &sync_fence_, true);
        dkQueueFlush(queue_);
        auto t = Clock::now();
        dkFenceWait(&sync_fence_, -1);
        perf_.wait += Ms(t);
    } else {
        dkQueueFlush(queue_);
    }
    if (Cur().spans % 2 == 0 && Cur().spans + 2 < kSpanSlots) SpanTimestamp();
}

// the GPU idle and the texture cache dropped; L2 is shared by every GPU engine, and deko3d invalidates it at each
// queue flush for what the CPU wrote (after chaostheory-nx: flushing L2 at every hazard cost GPU time)
void DekoBackend::Barrier() {
    dkCmdBufBarrier(cmd_, DkBarrier_Full, DkInvalidateFlags_Image);
    clock_++;
    light_clock_++;
}

// the 3D engine's own writes and reads ordered: its fragments done, the texture cache dropped (after chaostheory-nx)
void DekoBackend::LightBarrier() {
    dkCmdBufBarrier(cmd_, DkBarrier_Fragments, DkInvalidateFlags_Image);
    light_clock_++;
}

// before an access to img: a barrier when an access of this epoch conflicts with it (deko9's HazardCheck)
void DekoBackend::Hazard(Img& img, Access a) {
    uint64_t c = clock_;
    if (light_barriers_) {
        // the copy and 2D engines are ordered by full barriers only: any of their accesses on either side takes one
        uint64_t l = light_clock_;
        bool full = false, light = false;
        switch (a) {
            case Access::Sample: full = img.copy_write == c, light = img.render3d == l; break;
            case Access::Render: full = img.copy_write == c || img.copy_read == c, light = img.sample3d == l; break;
            case Access::CopyRead: full = img.render == c || img.copy_write == c; break;
            case Access::CopyWrite: full = img.read == c || img.render == c; break;
        }
        if (full) Barrier();
        else if (light) LightBarrier();
        HazardsDone(img, a);
        return;
    }
    bool hit = false;
    switch (a) {
        case Access::Sample: hit = img.copy_write == c || img.render == c; break;
        case Access::Render: hit = img.copy_write == c || img.read == c; break;
        case Access::CopyRead: hit = img.render == c || img.copy_write == c; break;
        case Access::CopyWrite: hit = img.read == c || img.render == c; break;
    }
    if (hit) Barrier();
    HazardsDone(img, a);
}

void DekoBackend::HazardsDone(Img& img, Access a) {
    switch (a) {
        case Access::Sample: img.read = clock_, img.sample3d = light_clock_; break;
        case Access::CopyRead: img.read = clock_, img.copy_read = clock_; break;
        case Access::Render: img.render = clock_, img.render3d = light_clock_; break;
        case Access::CopyWrite: img.copy_write = clock_; break;
    }
}

// --- images ---

bool DekoBackend::CreateImage(Img& img, DkImageType type, DkImageFormat fmt, uint32_t w, uint32_t h, uint32_t d,
                              uint32_t levels, uint32_t flags) {
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, dev_);
    lm.type = type;
    lm.flags = flags;
    lm.format = fmt;
    lm.dimensions[0] = w;
    lm.dimensions[1] = h;
    lm.dimensions[2] = type == DkImageType_Cubemap ? 6 : type == DkImageType_3D ? d : 1;
    lm.mipLevels = levels;
    bool bc = fmt == DkImageFormat_RGBA_BC1 || fmt == DkImageFormat_RGBA_BC2 || fmt == DkImageFormat_RGBA_BC3;
    if (bc && (type == DkImageType_2D || type == DkImageType_Cubemap)) {
        // deko3d's own tile height for block compressed images disagrees with the copy engine's for some heights
        // (6 to 8 block rows): the standard block linear height (from deko9). Each cube face is laid out as a 2D image
        uint32_t gobs = ((h + 3) / 4 + 7) / 8;
        uint32_t tile = DkTileSize_SixteenGobs;
        while (tile && (1u << (tile - 1)) >= gobs) --tile;
        lm.flags |= DkImageFlags_CustomTileSize;
        lm.tileSize = DkTileSize(tile);
    }
    dkImageLayoutInitialize(&img.layout, &lm);
    uint64_t size = dkImageLayoutGetSize(&img.layout);
    if (size > 0xFFFFFFFFull || !image_heap_.Alloc(uint32_t(size), dkImageLayoutGetAlignment(&img.layout), img.mem)) {
        LOGE("deko3d: no memory for a %ux%u image", w, h);
        return false;
    }
    dkImageInitialize(&img.image, &img.layout, img.mem.block, img.mem.offset);
    img.fmt = fmt;
    img.type = type;
    img.w = w;
    img.h = h;
    img.d = d;
    img.levels = levels;
    img.depth = fmt == DkImageFormat_Z24S8;
    img.desc = AllocDesc(img);
    return img.desc != ~0u;
}

// memory and descriptor go once the frames using them are done
void DekoBackend::FreeImage(Img& img) {
    if (!img.live()) return;
    Cur().garbage.push_back(img.mem);
    if (img.desc != ~0u) Cur().free_descs.push_back(img.desc);
    if (img.desc_opaque != ~0u) Cur().free_descs.push_back(img.desc_opaque);
    img = Img{};
}

void DekoBackend::ImageView(const Img& img, DkImageView& v) {
    dkImageViewDefaults(&v, &img.image);
    if (img.depth) v.dsSource = DkDsSource_Depth;
}

uint32_t DekoBackend::AllocDesc(const Img& img, bool opaque) {
    if (free_descs_.empty()) {
        LOGE("deko3d: out of image descriptors");
        return ~0u;
    }
    uint32_t d = free_descs_.back();
    free_descs_.pop_back();
    DkImageView v;
    ImageView(img, v);
    if (opaque) v.swizzle[3] = DkImageSwizzle_One;
    auto* table = reinterpret_cast<DkImageDescriptor*>(descs_.cpu);
    dkImageDescriptorInitialize(&table[d], &v, false, false);
    descs_dirty_ = true;
    return d;
}

uint32_t DekoBackend::SamplerSlot(const DkSampler& sm) {
    uint64_t key = Hash(&sm, sizeof(sm));
    auto it = samplers_.find(key);
    if (it != samplers_.end()) return it->second;
    if (sampler_next_ >= kSamplerDescs) {
        // every slot taken: frames in flight may still use them, so wait for the GPU before writing over them
        Submit(true);
        samplers_.clear();
        ++sampler_epoch_;
        sampler_next_ = 0;
    }
    uint32_t slot = sampler_next_++;
    auto* table = reinterpret_cast<DkSamplerDescriptor*>(descs_.cpu + kImageDescs * sizeof(DkImageDescriptor));
    dkSamplerDescriptorInitialize(&table[slot], &sm);
    samplers_[key] = slot;
    descs_dirty_ = true;
    return slot;
}

// rows of px (pitch bytes apart, row_bytes each, rows per slice) into level and face of img through the ring
void DekoBackend::UploadPixels(Img& img, uint32_t level, uint32_t face, const uint8_t* px, uint32_t pitch, uint32_t w,
                               uint32_t h, uint32_t depth, uint32_t row_bytes, uint32_t rows) {
    uint32_t bytes = row_bytes * rows * depth;
    Span sp = Upload(bytes, 256);
    if (!sp.cpu) return;
    for (uint32_t z = 0; z < depth; z++)
        for (uint32_t y = 0; y < rows; y++)
            std::memcpy(sp.cpu + (size_t(z) * rows + y) * row_bytes, px + (size_t(z) * rows + y) * pitch, row_bytes);
    CopyToImage(img, level, face, sp.gpu, w, h, depth);
}

// the upload ring's bytes at src, rows packed, into one level (one face) of img
void DekoBackend::CopyToImage(Img& img, uint32_t level, uint32_t face, DkGpuAddr src, uint32_t w, uint32_t h, uint32_t depth) {
    Hazard(img, Access::CopyWrite);
    DkImageView v;
    dkImageViewDefaults(&v, &img.image);
    v.mipLevelOffset = uint8_t(level);
    v.mipLevelCount = 1;
    DkImageRect r{0, 0, 0, w, h, depth};
    if (img.type == DkImageType_Cubemap) r.z = face, r.depth = 1;
    DkCopyBuf cb{src, 0, 0};
    dkCmdBufCopyBufferToImage(cmd_, &cb, &v, &r, 0);
    list_work_ = true;
}

// --- targets ---

constexpr int kKeyWidthShift = 34;
constexpr int kKeyHeightShift = 48;

// a smaller depth surface laid on the depth buffer's memory is a target of its own
uint64_t DekoBackend::SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const {
    uint64_t key = TargetMapKey(data, depth);
    if (!(depth && (gw != guest_w_ || gh != guest_h_))) return key;
    return key | uint64_t(gw) << kKeyWidthShift | uint64_t(gh) << kKeyHeightShift;
}

Target* DekoBackend::FindTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    uint32_t data = mem::VirtualFromPhysical(s.data), gw, gh;
    SurfaceSize(s, gw, gh);
    auto it = targets_.find(SizedTargetKey(data, depth, gw, gh));
    if (it == targets_.end() || it->second.gw != gw || it->second.gh != gh) return nullptr;
    target_used_[data] = frame_;
    return &it->second;
}

void DekoBackend::ReleaseTarget(std::unordered_map<uint64_t, Target>::iterator it) {
    if (bound_rt_ == &it->second || bound_ds_ == &it->second) bound_rt_ = bound_ds_ = nullptr;
    FreeImage(it->second.img);
    if (it->second.fb) FreeImage(*it->second.fb);
    if (it->second.small) FreeImage(*it->second.small);
    if (it->second.full) FreeImage(*it->second.full);
    targets_.erase(it);
}

Target* DekoBackend::EnsureTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    uint32_t data = mem::VirtualFromPhysical(s.data), gw, gh;
    SurfaceSize(s, gw, gh);
    uint64_t key = SizedTargetKey(data, depth, gw, gh);
    target_used_[data] = frame_;
    auto it = targets_.find(key);
    if (it != targets_.end() && it->second.gw == gw && it->second.gh == gh) return &it->second;
    if (it != targets_.end()) ReleaseTarget(it);
    if (!gw || !gh || gw > 4096 || gh > 4096) return nullptr;
    Target t;
    t.depth = depth;
    t.gw = gw;
    t.gh = gh;
    bool up = ScaleTarget(gw, gh);
    const uint32_t k = ShadowScale(depth, gw, gh);
    t.fixed = k > 1;
    const uint32_t iw = up ? HostW(gw) : gw * k, ih = up ? HostH(gh) : gh * k;
    if (!CreateImage(t.img, DkImageType_2D, depth ? DkImageFormat_Z24S8 : DkImageFormat_BGRA8_Unorm, iw, ih, 1, 1,
                     kRenderFlags))
        return nullptr;
    if (t.fixed) LOG_FIRST(4, "deko3d: shadow map %08X %ux%u drawn at %ux%u", data, gw, gh, iw, ih);
    t.data = data;
    t.bytes = depth ? gw * gh * 4 : GuestPitch(gw) * gh;
    t.epoch = DirtyEpoch(data);
    t.sig = MemSig(data, t.bytes);
    Target& ref = targets_[key] = std::move(t);
    target_bloom_ |= 1ull << ((data >> 12) & 63);
    // a new target starts cleared, as the D3D12 backend's do
    BindRenderTargets(depth ? nullptr : &ref, depth ? &ref : nullptr);
    DkScissor sc{0, 0, ref.img.w, ref.img.h};
    ++draw_epoch_;  // target initialization changes dynamic scissor state
    dkCmdBufSetScissors(cmd_, 0, &sc, 1);
    if (depth) dkCmdBufClearDepthStencil(cmd_, true, 1.0f, 0xFF, 0);
    else dkCmdBufClearColorFloat(cmd_, 0, DkColorMask_RGBA, 0, 0, 0, 0);
    list_work_ = true;
    return &ref;
}

// the target's copy for draws that sample the target they render to, made on first use
bool DekoBackend::EnsureFb(Target& t) {
    if (t.fb) return true;
    t.fb = std::make_unique<Img>();
    if (CreateImage(*t.fb, DkImageType_2D, t.img.fmt, t.img.w, t.img.h, 1, 1, DkImageFlags_Usage2DEngine)) return true;
    t.fb.reset();
    return false;
}

// dynamic resolution changed since the target was last drawn: its picture, in the part of the old scale, stretched
// over the part of this frame's. Feedback buffers (the motion blur, which blends each frame over the last) otherwise
// keep a stale band at the bottom and right edges after the scale grows, and read a shifted picture after it shrinks.
void DekoBackend::Rescale(Target& t) {
    const uint32_t w = NowW(t), h = NowH(t);
    if (t.depth || !t.aw || (t.aw == w && t.ah == h) || !EnsureFb(t)) return;
    DkImageView iv, fv;
    ImageView(t.img, iv);
    ImageView(*t.fb, fv);
    DkImageRect old{0, 0, 0, t.aw, t.ah, 1}, now{0, 0, 0, w, h, 1};
    Hazard(t.img, Access::CopyRead);
    Hazard(*t.fb, Access::CopyWrite);
    dkCmdBufBlitImage(cmd_, &iv, &old, &fv, &old, DkBlitFlag_FilterNearest, 0);
    Hazard(*t.fb, Access::CopyRead);
    Hazard(t.img, Access::CopyWrite);
    dkCmdBufBlitImage(cmd_, &fv, &old, &iv, &now, DkBlitFlag_FilterLinear, 0);
    list_work_ = true;
}

// the target's picture at the console's size, remade when the target was written since: the drawn part through the
// 2D engine's linear filter, at 720p's 2x a 2x2 box of host texels per console texel, at dynamic resolution's smaller
// scales the nearest four weighted. A pass shrinking the target then samples console texels with the title's own
// taps, as the console did
Img* DekoBackend::Shrunk(Target& t) {
    if (t.depth) return nullptr;
    if (!t.small) {
        t.small = std::make_unique<Img>();
        if (!CreateImage(*t.small, DkImageType_2D, t.img.fmt, t.gw, t.gh, 1, 1, DkImageFlags_Usage2DEngine)) {
            t.small.reset();
            return nullptr;
        }
    }
    if (t.small_version != t.version) {
        Hazard(t.img, Access::CopyRead);
        Hazard(*t.small, Access::CopyWrite);
        DkImageView sv, dv;
        ImageView(t.img, sv);
        ImageView(*t.small, dv);
        DkImageRect sr{0, 0, 0, AW(t), AH(t), 1}, dr{0, 0, 0, t.gw, t.gh, 1};
        dkCmdBufBlitImage(cmd_, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
        t.small_version = t.version;
        list_work_ = true;
    }
    return t.small.get();
}

void DekoBackend::BindRenderTargets(Target* rt, Target* ds) {
    if (rt) Rescale(*rt);
    if (rt) Drawn(*rt);
    if (ds) Drawn(*ds);
    if (rt) Hazard(rt->img, Access::Render);
    if (ds) Hazard(ds->img, Access::Render);
    if (rt == bound_rt_ && ds == bound_ds_) return;
    // a pass of many draws is done (the scene, before its post passes): the GPU starts on it now instead of at Present
    if (unsubmitted_draws_ >= kSubmitDraws) Submit(false);
    DkImageView cv, dv;
    if (rt) ImageView(rt->img, cv);
    if (ds) dkImageViewDefaults(&dv, &ds->img.image);
    const DkImageView* colors[1] = {&cv};
    dkCmdBufBindRenderTargets(cmd_, colors, rt ? 1 : 0, ds ? &dv : nullptr);
    // the pass label: the colour target's guest size (else the depth target's), host scaled, depth bound
    const Target* lt = rt ? rt : ds;
    Mark(uint64_t(lt->gw) << 32 | uint64_t(lt->gh) << 16 | (lt->img.w != lt->gw ? 4 : 0) | (ds ? 2 : 0) | (rt ? 0 : 8));
    bound_rt_ = rt;
    bound_ds_ = ds;
}

// CPU pixels of a colour surface into its target
void DekoBackend::UploadTarget(Target& t, const Surface& s) {
    TextureDesc d;
    if (!Describe(s.header, d) || Format(d.format).depth || d.width != t.gw || d.height != t.gh) return;
    if (diag_) LOG_FIRST(200, "deko3d: CPU pixels over target %08X (%ux%u) at frame %llu", t.data, t.gw, t.gh, (unsigned long long)frame_);
    std::vector<uint8_t> px;
    uint32_t pitch;
    DecodeLevel(d, 0, 0, static_cast<const uint8_t*>(kernel::HostPtr(d.data)), nullptr, px, pitch);
    if (bound_rt_ == &t) bound_rt_ = nullptr, bound_ds_ = nullptr;
    Drawn(t);
    if (t.img.w == t.gw && t.img.h == t.gh) {
        UploadPixels(t.img, 0, 0, px.data(), pitch, t.gw, t.gh, 1, t.gw * 4, t.gh);
    } else if (Img* st = Staging(t.gw, t.gh)) {
        // guest pixels into the staging image, then stretched over the target by the 2D engine
        UploadPixels(*st, 0, 0, px.data(), pitch, t.gw, t.gh, 1, t.gw * 4, t.gh);
        Hazard(*st, Access::CopyRead);
        Hazard(t.img, Access::CopyWrite);
        DkImageView sv, dv;
        ImageView(*st, sv);
        ImageView(t.img, dv);
        DkImageRect sr{0, 0, 0, t.gw, t.gh, 1}, dr{0, 0, 0, AW(t), AH(t), 1};
        dkCmdBufBlitImage(cmd_, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
    }
    t.epoch = DirtyEpoch(t.data);
    t.sig = MemSig(t.data, t.bytes);
}

bool DekoBackend::BindTargets(const State& s) {
    const bool want_ds = (s.rs[kRsZEnable] || s.rs[kRsStencilEnable]) && s.zs.header != 0;
    if (bound_rt_ && s.rt.header && bound_rt_->data == mem::VirtualFromPhysical(s.rt.data) &&
        ((!want_ds && !bound_ds_) || (want_ds && bound_ds_ && bound_ds_->data == mem::VirtualFromPhysical(s.zs.data)))) {
        uint32_t rw, rh;
        SurfaceSize(s.rt, rw, rh);
        if (bound_rt_->gw == rw && bound_rt_->gh == rh) {
            if (LatchCpuWrite(*bound_rt_)) UploadTarget(*bound_rt_, s.rt);
            bound_rt_->drawn = true;
            if (bound_ds_) bound_ds_->drawn = true;
            return true;
        }
    }
    Target* rt = EnsureTarget(s.rt, false);
    Target* ds = want_ds ? EnsureTarget(s.zs, true) : nullptr;
    if (rt && ds && (rt->gw != ds->gw || rt->gh != ds->gh)) ds = nullptr;
    if (!rt && !ds) return false;
    if (rt && LatchCpuWrite(*rt)) UploadTarget(*rt, s.rt);
    if (rt) rt->drawn = true;
    if (ds) ds->drawn = true;
    BindRenderTargets(rt, ds);
    return true;
}

// long unused: the title freed it and other data is at this address now
bool DekoBackend::TargetStale(uint32_t data) const {
    auto it = target_used_.find(data);
    uint64_t used = it == target_used_.end() ? 0 : it->second;
    return frame_ - used > kStaleFrames;
}

// a copy of the target's pixels, rows packed BGRA at its guest size, into m, recorded
bool DekoBackend::ReadTargetInto(Target& t, const Mem& m) {
    Img* src = &t.img;
    if (t.img.w != t.gw || t.img.h != t.gh) {
        // shrunk to guest size by the 2D engine first
        Img* st = Staging(t.gw, t.gh);
        if (!st) return false;
        Hazard(t.img, Access::CopyRead);
        Hazard(*st, Access::CopyWrite);
        DkImageView sv, dv;
        ImageView(t.img, sv);
        ImageView(*st, dv);
        DkImageRect sr{0, 0, 0, AW(t), AH(t), 1}, dr{0, 0, 0, t.gw, t.gh, 1};
        dkCmdBufBlitImage(cmd_, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
        src = st;
    }
    Hazard(*src, Access::CopyRead);
    // the read heap is CPU cached: lines the CPU dirtied there (the heap's earlier use, or the C heap's before the
    // block was made) go out before the GPU writes, or the clean after the copy (armDCacheFlush) writes them back over
    // its pixels. Seen as 64 byte blocks of old data in the first 128 KB of the display a relaunch keeps
    // (PersistDisplay), the mission's loading picture
    armDCacheFlush(m.cpu, size_t(t.gw) * t.gh * 4);
    DkImageView v;
    ImageView(*src, v);
    DkImageRect r{0, 0, 0, t.gw, t.gh, 1};
    DkCopyBuf cb{m.gpu, 0, 0};
    dkCmdBufCopyImageToBuffer(cmd_, &v, &r, &cb, 0);
    list_work_ = true;
    return true;
}

// the target's pixels, rows packed BGRA; waits for the GPU
bool DekoBackend::ReadTarget(Target& t, std::vector<uint8_t>& px) {
    uint32_t bytes = t.gw * t.gh * 4;
    Mem m;
    if (!read_heap_.Alloc(bytes, 256, m)) return false;
    if (!ReadTargetInto(t, m)) {
        read_heap_.Free(m);
        return false;
    }
    Submit(true);
    armDCacheFlush(m.cpu, bytes);
    px.assign(m.cpu, m.cpu + bytes);
    read_heap_.Free(m);
    return true;
}

Img* DekoBackend::Staging(uint32_t w, uint32_t h) {
    Img& img = staging_[uint64_t(w) << 32 | h];
    if (!img.live() && !CreateImage(img, DkImageType_2D, DkImageFormat_BGRA8_Unorm, w, h, 1, 1, DkImageFlags_Usage2DEngine)) {
        staging_.erase(uint64_t(w) << 32 | h);
        return nullptr;
    }
    return &img;
}

// --- shaders ---

void DekoBackend::EnsureShaders(const State& s, const Assembled& a, DrawShaders& sh) {
    if (last_vs_ && last_vs_key_ == sh.vkey) {
        sh.vs = last_vs_;
        return;
    }
    auto vit = vshaders_.find(sh.vkey);
    if (vit != vshaders_.end()) {
        sh.vs = vit->second;
    } else if (auto w = vwait_.find(sh.vkey); w != vwait_.end()) {
        // compiling on the cache's worker: asked by its hash, no GLSL built again
        bool pending = false;
        sh.vs = shaders_.Poll(w->second, pending);
        if (pending) return;
        vwait_.erase(w);
        vshaders_[sh.vkey] = sh.vs;
    } else {
        auto t = Clock::now();
        std::string src = sh.prog ? dk::VertexProgramGlsl(s.vs->program, a.regs, a.decode, sh.quad)
                                  : dk::FixedVertexGlsl(a.regs, a.pretransformed, a.decode, sh.fk, sh.quad);
        bool pending = false;
        uint64_t h = 0;
        sh.vs = shaders_.GetAsync(ShaderCache::kVertex, src, pending, &h);
        perf_.compile += Ms(t);
        // compiling on the cache's worker: the draw is skipped, and the ones after it wait by the hash (vwait_)
        if (pending) {
            vwait_[sh.vkey] = h;
            return;
        }
        vshaders_[sh.vkey] = sh.vs;
        perf_.compiles++;
    }
    last_vs_key_ = sh.vkey;
    last_vs_ = sh.vs;
}

// --- textures ---

void DilateTransparent(uint8_t* px, uint32_t pitch, uint32_t w, uint32_t h);

const Img* DekoBackend::BindGuestTexture(const State& s, int i, const TextureDesc& d, const FormatInfo& fi, Stage& st) {
    // a P8 texture's palette address is part of its key; its contents are hashed only when the texture is due for a check
    uint32_t pal_va = 0;
    uint32_t pal_bytes = 0;
    if (d.format == 0x0B && s.palettes[size_t(i)]) {  // D3DFMT_P8
        uint32_t header = s.palettes[size_t(i)];
        pal_va = mem::VirtualFromPhysical(kernel::R32(header + 4));
        pal_bytes = (256u >> (kernel::R32(header) >> 30)) * 4;
    }
    uint64_t key = uint64_t(pal_va) << 32 | d.data;
    RecentTex& rt_slot = recent_tex_[((key * 0x9E3779B97F4A7C15ull) >> 55) & 511];
    Tex& tx = (rt_slot.val && rt_slot.key == key) ? *rt_slot.val : (rt_slot = {key, &textures_[key]}, *rt_slot.val);
    bool same = tx.img.live() && tx.d.format == d.format && tx.d.width == d.width && tx.d.height == d.height &&
                tx.d.depth == d.depth && tx.d.levels == d.levels && tx.d.cube == d.cube && tx.d.pitch == d.pitch;
    if (!same) {
        FreeImage(tx.img);
        for (Img& a : tx.alt) FreeImage(a);
        tx = Tex{};
        tx.d = d;
        DkImageFormat fmt = HostImageFormat(fi.host);
        uint32_t w = d.width, h = d.height;
        tx.levels = d.levels;
        if (fi.compressed && ((w & 3) || (h & 3))) {
            w = (w + 3) & ~3u;
            h = (h + 3) & ~3u;
            tx.levels = 1;
        }
        DkImageType type = d.cube ? DkImageType_Cubemap : d.depth > 1 ? DkImageType_3D : DkImageType_2D;
        if (!CreateImage(tx.img, type, fmt, w, h, d.depth, tx.levels, type == DkImageType_3D ? 0 : DkImageFlags_Usage2DEngine)) {
            recent_tex_.fill({});
            textures_.erase(key);
            return nullptr;
        }
    }
    // cheap change check once per frame, and again after a lock: a title that refills one texture between draws
    // (Crimson Skies draws each line of menu text through the same one) locks it each time, and BlockOnResource
    // waits for the draws that read the earlier contents (d3d12.cpp does the same)
    // the lookup takes the lock MarkDirty takes on the title's thread, for each texture of each draw: only when some
    // texture was locked since this one was last looked up
    const uint64_t counter = DirtyEpochCounter();
    uint64_t epoch = tx.epoch;
    if (tx.epoch_seen != counter || !same) {
        epoch = DirtyEpoch(d.data);
        tx.epoch_seen = counter;
    }
    bool need_check = !same || tx.epoch != epoch;
    if (!need_check && tx.frame != frame_ + 1) {
        tx.frame = frame_ + 1;
        // once a texture has stayed unchanged for 4 checks with no LockRect (epoch unchanged), stagger MemSig to 1 in 16 frames
        need_check = tx.stable < 4 || (((frame_ + (d.data >> 8)) & 15u) == 0);
    }
    if (need_check) {
        uint32_t colours[256];
        uint64_t pal_hash = 0;
        if (pal_va) {
            if (pal_bytes < sizeof(colours)) std::memset(colours, 0, sizeof(colours));
            std::memcpy(colours, kernel::HostPtr(pal_va), pal_bytes);
            pal_hash = Sig(reinterpret_cast<const uint8_t*>(colours), sizeof(colours), 0x9E3779B97F4A7C15ull);
        }
        tx.frame = frame_ + 1;
        tx.palette = pal_hash;
        tx.epoch = epoch;
        const uint64_t mem_sig = MemSig(d.data, TotalSize(d));
        uint64_t sig = mem_sig ^ epoch ^ pal_hash;
        // small (hashed whole), plain 2D, one level: its contents by hash among the variants
        const bool variants = same && !pal_va && !d.cube && d.depth == 1 && tx.levels == 1 && TotalSize(d) <= kSigWholeMax;
        uint64_t content = 0;
        int slot = 0;
        if (variants && sig != tx.sig) {
            content = mem_sig | 1;  // the bytes' hash, taken once above
            static uint64_t tick = 0;
            ++tick;
            int found = -1, lru = 0;
            for (int v = 0; v < kTexVariants; v++) {
                if (tx.hash[v] == content) found = v;
                if (tx.used[v] < tx.used[lru]) lru = v;
            }
            if (found >= 0) {  // drawn before: bind it
                tx.cur = found;
                tx.used[found] = tick;
                tx.sig = sig;
                sig = tx.sig;  // no upload below
            } else {
                slot = lru;
                if (slot && !tx.alt[slot - 1].live() &&
                    !CreateImage(tx.alt[slot - 1], DkImageType_2D, tx.img.fmt, tx.img.w, tx.img.h, 1, 1, DkImageFlags_Usage2DEngine))
                    slot = 0;
                tx.used[slot] = tick;
            }
        }
        if (sig != tx.sig || !same) {
            tx.stable = 0;
            auto t = Clock::now();
            tx.sig = sig;
            if (variants) {
                tx.cur = slot;
                tx.hash[slot] = content;
            }
            Img& dst = tx.Variant(tx.cur);
            const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
            for (uint32_t f = 0; f < (d.cube ? 6u : 1u); f++)
                for (uint32_t l = 0; l < tx.levels; l++) {
                    uint32_t lw = std::max(1u, tx.img.w >> l), lh = std::max(1u, tx.img.h >> l);
                    uint32_t ld = d.depth > 1 ? std::max(1u, d.depth >> l) : 1;
                    uint32_t rows = fi.compressed ? (lh + 3) / 4 : lh;
                    uint32_t row_bytes = fi.compressed ? (lw + 3) / 4 * (fi.host == Host::BC1 ? 8 : 16)
                                                       : lw * (fi.host == Host::R16Unorm ? 2 : 4);
                    const size_t want = size_t(row_bytes) * rows * ld;
                    // small ones only (the text, icons): a large picture refreshed every frame cost the render thread 2 ms
                    const bool dilate = binding_2d_ && fi.host == Host::BGRA8 && !fi.compressed && ld == 1 && lw * lh <= 65536;
                    uint32_t pitch;
                    if (!dilate && DecodedSize(d, l, pitch) == want && pitch == row_bytes) {
                        // decoded straight into the upload ring: no copy between (the ring is write-combined, written
                        // once in order)
                        Span sp = Upload(uint32_t(want), 256);
                        if (!sp.cpu) continue;
                        DecodeLevelInto(d, l, f, p, pal_va ? colours : nullptr, sp.cpu);
                        CopyToImage(dst, l, f, sp.gpu, lw, lh, ld);
                        continue;
                    }
                    std::vector<uint8_t>& px = decode_px_;
                    DecodeLevel(d, l, f, p, pal_va ? colours : nullptr, px, pitch);
                    if (!pitch || px.size() < size_t(pitch) * rows * ld) {
                        census_.decode_fail++;
                        LOG_FIRST(8, "deko3d: texture %08X format %02X %ux%u level %u not decoded", d.data, d.format, d.width, d.height, l);
                        // zeros rather than what the image memory held before (the emulators give zeros, the console
                        // not; after chaostheory-nx)
                        if (!pitch) pitch = row_bytes;
                        px.assign(size_t(pitch) * rows * ld, 0);
                    }
                    if (dilate) DilateTransparent(px.data(), pitch, lw, lh);
                    UploadPixels(dst, l, f, px.data(), pitch, lw, lh, ld, std::min(row_bytes, pitch), rows);
                }
            // a texture uploaded frame after frame: named once, to find what keeps the render thread decoding
            tx.streak = tx.uploaded + 1 == frame_ + 1 ? tx.streak + 1 : 1;
            tx.uploaded = frame_ + 1;
            if (tx.streak == 30 && !tx.reported) {
                tx.reported = true;
                LOGI("deko3d: texture %08X format %02X %ux%ux%u levels %u%s%s uploaded 30 frames in a row (%u bytes, %.2f ms "
                     "this time, %s)",
                     d.data, d.format, d.width, d.height, d.depth, tx.levels, d.cube ? " cube" : "", pal_va ? " P8" : "",
                     TotalSize(d), Ms(t), variants ? "variants kept" : "no variants");
            }
            perf_.texup += Ms(t);
            perf_.texups++;
        } else if (tx.stable < 4) {
            tx.stable++;
        }
    }
    if (fi.depth) st.info[i].shadow = ShadowDepthKind(d.format);
    return &tx.Variant(tx.cur);
}

// a 2D texture's fully transparent texels take the colour of their visible neighbours (alpha stays 0): filtered,
// a glyph's or icon's edge then fades in its own colour instead of toward the black kept under alpha 0 (dark fringes
// around the HUD's text and icons). Only for 2D draws: elsewhere alpha may be a gloss mask over meaningful colour
void DilateTransparent(uint8_t* px, uint32_t pitch, uint32_t w, uint32_t h) {
    // the four direct neighbours; rows without a visible texel, and whose neighbour rows have none, are skipped (the
    // game's text texture is mostly empty rows); the source kept in a buffer reused between calls
    static thread_local std::vector<uint8_t> src;
    static thread_local std::vector<uint8_t> any;
    src.assign(px, px + size_t(pitch) * h);
    any.assign(h, 0);
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t* r = src.data() + size_t(y) * pitch;
        for (uint32_t x = 0; x < w && !any[y]; x++) any[y] = r[x * 4 + 3] != 0;
    }
    for (uint32_t y = 0; y < h; y++) {
        if (!any[y] && (y == 0 || !any[y - 1]) && (y + 1 == h || !any[y + 1])) continue;
        const uint8_t* r = src.data() + size_t(y) * pitch;
        const uint8_t* up = y ? r - pitch : nullptr;
        const uint8_t* dn = y + 1 < h ? r + pitch : nullptr;
        uint8_t* o = px + size_t(y) * pitch;
        for (uint32_t x = 0; x < w; x++) {
            if (r[x * 4 + 3]) continue;
            // most transparent texels have no visible neighbour: their four alphas checked first, without the loop
            const uint32_t al = x ? r[x * 4 - 1] : 0, ar = x + 1 < w ? r[x * 4 + 7] : 0, au = up ? up[x * 4 + 3] : 0,
                           ad = dn ? dn[x * 4 + 3] : 0;
            if (!(al | ar | au | ad)) continue;
            const uint8_t* n[4] = {x ? r + (x - 1) * 4 : nullptr, x + 1 < w ? r + (x + 1) * 4 : nullptr, up ? up + x * 4 : nullptr,
                                   dn ? dn + x * 4 : nullptr};
            uint32_t b = 0, g = 0, rr = 0, k = 0;
            for (const uint8_t* q : n)
                if (q && q[3]) b += q[0], g += q[1], rr += q[2], k++;
            if (k) o[x * 4] = uint8_t(b / k), o[x * 4 + 1] = uint8_t(g / k), o[x * 4 + 2] = uint8_t(rr / k);
        }
    }
}

void DekoBackend::BindTexture(const State& s, int i, Stage& st) {
    TexInfo& info = st.info[i];
    info = {};
    st.img[i] = nullptr;
    st.rt[i] = false;
    st.has[i] = false;
    st.kx[i] = st.ky[i] = st.fx[i] = st.fy[i] = 1;
    TextureDesc& d = st.desc[i];
    if (!s.textures[size_t(i)]) return;
    if (!Describe(s.textures[size_t(i)], d)) {
        census_.no_desc++;
        return;
    }
    st.has[i] = true;
    const FormatInfo& fi = Format(d.format);
    if (fi.host == Host::None || !fi.bits) {
        census_.bad_fmt++;
        for (uint32_t& f : census_.bad_formats)
            if (!f || f == d.format + 1) {
                f = d.format + 1;
                break;
            }
    }
    info.kind = TextureKind(d);
    info.rect = d.linear;
    // rendered by the GPU: sample the target itself; DXT data loaded over a target's memory is not it
    if ((target_bloom_ & (1ull << ((d.data >> 12) & 63))) && !d.cube && d.depth == 1 && !fi.compressed) {
        auto tit = targets_.find(SizedTargetKey(d.data, fi.depth, d.width, d.height));
        if (tit != targets_.end()) {
        Target& t = tit->second;
        if (&t == bound_ds_) return;
        st.rt[i] = true;
        if (!t.depth && LatchCpuWrite(t)) {
            Surface su;
            su.header = s.textures[size_t(i)];
            UploadTarget(t, su);
        }
        info.kind = kTex2D;
        if (t.depth) info.shadow = ShadowDepthKind(d.format);
        // every colour target is BGRA8 here; the console stores no alpha for R5G6B5 or X8R8G8B8 surfaces and a
        // texture read of one gives 1 (the boost blur's blend alpha is its 320x240 R5G6B5 copy's alpha times the
        // vertex alpha, with the frame's alpha it faded out)
        st.opaque[i] = !t.depth && !GuestFormatHasAlpha(d.format);
        // a pass shrinking an upscaled target averages each tap over a box of console texels, else its taps skip
        // host texels and the glow ghosts (the D3D12 backend's kTexWide, src/d3d/d3d12.cpp)
        constexpr float kUpscaledMin = 1.01f;
        st.kx[i] = float(AW(t)) / float(t.gw);
        st.ky[i] = float(AH(t)) / float(t.gh);
        st.fx[i] = float(AW(t)) / float(t.img.w);
        st.fy[i] = float(AH(t)) / float(t.img.h);
        if (st.fx[i] < 1.0f || st.fy[i] < 1.0f) info.flags |= dk::kTexPart;
        st.hw[i] = float(t.img.w);
        st.hh[i] = float(t.img.h);
        float k = std::max(st.kx[i], st.ky[i]);
        Target* rt = bound_rt_;
        bool blur = rt && t.gw < guest_w_ && rt->gw < guest_w_;
        st.wide[i] = 0;
        if (!t.depth && k > kUpscaledMin && rt && rt != &t && (blur || t.gw > rt->gw || t.gh > rt->gh)) {
            // sampled at the console's size: the title's taps land on console texels (a tap per upscaled texel
            // skipped host texels and thinned the glow; a box of host texels per tap, the spread below, cost the
            // post passes 36 reads a pixel). The spread stays for a target whose copy cannot be made
            if (Img* small = Shrunk(t)) {
                st.img[i] = small;
                st.kx[i] = st.ky[i] = st.fx[i] = st.fy[i] = 1.0f;
                st.hw[i] = float(t.gw);
                st.hh[i] = float(t.gh);
                st.shrunk[i] = true;
                info.flags &= ~dk::kTexPart;
                return;
            }
            st.wide[i] = k;
            st.blur[i] = blur;
            info.flags |= kTexWide;
        }
        if (&t == bound_rt_) {
            // the console reads the pixels it is about to overwrite: the draw samples a copy
            if (!EnsureFb(t)) return;
            Hazard(t.img, Access::CopyRead);
            Hazard(*t.fb, Access::CopyWrite);
            DkImageView sv, dv;
            ImageView(t.img, sv);
            ImageView(*t.fb, dv);
            DkImageRect r{0, 0, 0, AW(t), AH(t), 1};
            // the 2D engine: dkCmdBufCopyImage goes through the copy engine, slow on block linear images (the pass
            // holding this copy and two full screen draws measured 5 ms at 720p on the OLED)
            dkCmdBufBlitImage(cmd_, &sv, &r, &dv, &r, DkBlitFlag_FilterNearest, 0);
            // the draw renders into the target the copy just read: the barrier BindRenderTargets would take
            Hazard(t.img, Access::Render);
            census_.fb_copies++;
            census_.fb_mb += AW(t) * AH(t) * 4 / 1048576.0;
            st.img[i] = t.fb.get();
            return;
        }
        st.img[i] = &t.img;
        return;
        }
    }
    st.img[i] = BindGuestTexture(s, i, d, fi, st);
    // Match the SDK's boost lens sampler. MakePixelKey keeps this flag only for a bump input.
    if (s.ps && info.kind == kTex2D && !info.shadow) {
        const auto& t = s.tss[size_t(i)];
        const bool bytes8 = d.format == 0x06 || d.format == 0x12 || d.format == 0x3A || d.format == 0x3B ||
                            d.format == 0x3C || d.format == 0x3F || d.format == 0x40 || d.format == 0x41;
        if (bytes8 && t[kTssMinFilter] == 2 && t[kTssMagFilter] == 2 && (t[kTssMipFilter] == 0 || t[kTssMipFilter] == 2) &&
            t[kTssMaxMipLevel] == 0 && Bits(t[kTssMipLodBias]) == 0.0f)
            info.flags2 |= kTexBumpBase;
    }
}

// D3DTEXF: 1 point, 2 linear, 3 anisotropic
void DekoBackend::SetSamplersAndTextures(const State& s, const Assembled& a, const Stage& st, const PixelKey& pk) {
    bool need_clamp = false;
    for (int i = 0; i < 4; i++) {
        if (st.img[i] && (s.tss[size_t(i)][kTssAddressU] == 1 || s.tss[size_t(i)][kTssAddressV] == 1)) {
            need_clamp = true;
            break;
        }
    }
    bool clamp = need_clamp && UnitTexcoordsCached(a);
    std::array<DkResHandle, 4> handles;
    for (int i = 0; i < 4; i++) {
        const Img* img = st.img[i];
        if (!img) {
            if (dummy_sampler_epoch_ != sampler_epoch_) {
                DkSampler sm;
                dkSamplerDefaults(&sm);
                dummy_sampler_slot_ = SamplerSlot(sm);
                dummy_sampler_epoch_ = sampler_epoch_;
            }
            handles[i] = dkMakeTextureHandle(dummy_[st.info[i].kind].desc, dummy_sampler_slot_);
            continue;
        }
        const auto& t = s.tss[size_t(i)];
        DkSampler sm;
        dkSamplerDefaults(&sm);
        uint32_t mag = t[kTssMagFilter], min = t[kTssMinFilter], mip = t[kTssMipFilter];
        sm.minFilter = min >= 2 ? DkFilter_Linear : DkFilter_Nearest;
        sm.magFilter = mag >= 2 ? DkFilter_Linear : DkFilter_Nearest;
        sm.mipFilter = mip == 2 ? (st.info[i].kind == kTex3D ? DkMipFilter_Nearest : DkMipFilter_Linear)
                                : mip == 1 ? DkMipFilter_Nearest
                                           : DkMipFilter_None;
        if (min == 3 || mag == 3) sm.maxAnisotropy = float(std::clamp<uint32_t>(t[kTssMaxAnisotropy], 1, 16));
        // mipmapped linear textures filtered anisotropically, so the ground and the sea seen at a slant stay sharp:
        // full aniso_ (8x) on opaque tiled terrain/buildings, 4x on opaque props and blended tiled water (4-stage ocean),
        // none on non-tiled blended particles (water splashes, spray, wakes, smoke billboards have no slant and heavy overdraw)
        // Manual trilinear filtering needs individual texels and the unsnapped mip fraction.
        const bool bump = pk.tex[i].flags2 & kTexBumpBase;
        if (!bump && aniso_ > 1 && mip && min >= 2 && !st.rt[i] && !a.pretransformed && st.info[i].kind == kTex2D) {
            const bool blend = Simple(s, kMBlendEnable) != 0;
            const bool tiled = st.desc[i].width >= 128 && st.desc[i].height >= 128 && t[kTssAddressU] == 1 && t[kTssAddressV] == 1;
            if (tiled) {
                sm.maxAnisotropy = std::max(sm.maxAnisotropy, float(blend ? std::min(aniso_, 4u) : aniso_));
            } else if (!blend) {
                sm.maxAnisotropy = std::max(sm.maxAnisotropy, float(std::min(aniso_, 4u)));
            }
        }
        // Maxwell's trilinear optimisation: the blend between two mip levels only near the switch between them
        if (!bump && mip == 2 && min >= 2) sm.lodSnap = 0.25f;
        sm.wrapMode[0] = Address(clamp && t[kTssAddressU] == 1 ? 3 : t[kTssAddressU]);
        sm.wrapMode[1] = Address(clamp && t[kTssAddressV] == 1 ? 3 : t[kTssAddressV]);
        sm.wrapMode[2] = Address(t[kTssAddressW]);
        sm.lodBias = Bits(t[kTssMipLodBias]);
        sm.lodClampMin = float(t[kTssMaxMipLevel]);
        sm.lodClampMax = mip ? 1000.0f : sm.lodClampMin;
        float bc[4];
        Color(t[kTssBorderColor], bc);
        for (int c = 0; c < 4; c++) sm.borderColor[c].value_f = bc[c];
        if (st.info[i].shadow) {
            // the console tests texel OP r, deko3d tests r OP texel
            static const uint8_t swap[8] = {0, 4, 2, 6, 1, 5, 3, 7};
            sm.compareEnable = true;
            sm.compareOp = DkCompareOp(swap[Cmp(s.rs[kRsShadowFunc]) - 1] + 1);
            sm.mipFilter = DkMipFilter_None;
            sm.maxAnisotropy = 1.0f;
        }
        Hazard(const_cast<Img&>(*img), Access::Sample);
        uint32_t desc = img->desc;
        if (st.opaque[i]) {
            Img& im = const_cast<Img&>(*img);
            if (im.desc_opaque == ~0u) im.desc_opaque = AllocDesc(im, true);
            if (im.desc_opaque != ~0u) desc = im.desc_opaque;
        }
        LastSampler& last = last_sampler_[i];
        uint32_t slot;
        if (last.epoch == sampler_epoch_ && !std::memcmp(&last.value, &sm, sizeof(sm))) {
            slot = last.slot;
        } else {
            slot = SamplerSlot(sm);
            last.value = sm;
            last.slot = slot;
            last.epoch = sampler_epoch_;
        }
        handles[i] = dkMakeTextureHandle(desc, slot);
    }
    if (descs_dirty_) {
        dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Descriptors);
        descs_dirty_ = false;
    }
    if (Changed(texture_cache_, handles)) dkCmdBufBindTextures(cmd_, DkStage_Fragment, 0, handles.data(), 4);
}

// --- draws ---

constexpr uint32_t kFillWireframe = 0x1B01;  // D3DFILL_WIREFRAME
constexpr uint32_t kCullCw = 0x900;          // D3DCULL_CW
constexpr float kDepth24Max = 16777215.0f;

void DekoBackend::SetPipelineState(const State& s, const Assembled& a, uint32_t prim) {
    // blend and colour writes
    DkColorState cs;
    dkColorStateDefaults(&cs);
    bool blend = Simple(s, kMBlendEnable) != 0;
    dkColorStateSetBlendEnable(&cs, 0, blend);
    if (Changed(color_cache_, cs)) dkCmdBufBindColorState(cmd_, &cs);
    if (blend) {
        DkBlendState bs;
        dkBlendStateDefaults(&bs);
        uint32_t src = Simple(s, kMSrcBlend), dst = Simple(s, kMDestBlend), op = Simple(s, kMBlendOp);
        dkBlendStateSetOps(&bs, BlendOp(op), BlendOp(op));
        dkBlendStateSetFactors(&bs, Blend(src, false), Blend(dst, false), Blend(src, true), Blend(dst, true));
        if (Changed(blend_cache_, bs)) dkCmdBufBindBlendState(cmd_, 0, &bs);
        float bf[4];
        Color(Simple(s, kMBlendColor), bf);
        if (Changed(blend_const_cache_, std::array<float, 4>{bf[0], bf[1], bf[2], bf[3]}))
            dkCmdBufSetBlendConst(cmd_, bf[0], bf[1], bf[2], bf[3]);
    }
    uint32_t cw = Simple(s, kMColorWriteEnable);
    // console ARGB bytes to RGBA bits
    uint32_t mask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
    DkColorWriteState ws;
    dkColorWriteStateDefaults(&ws);
    dkColorWriteStateSetMask(&ws, 0, mask);
    if (Changed(write_cache_, ws)) dkCmdBufBindColorWriteState(cmd_, &ws);

    // depth and stencil
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    bool has_ds = bound_ds_ != nullptr;
    ds.depthTestEnable = has_ds && s.rs[kRsZEnable];
    ds.depthWriteEnable = ds.depthTestEnable && Simple(s, kMZWriteEnable);
    ds.depthCompareOp = Cmp(Simple(s, kMZFunc));
    ds.stencilTestEnable = has_ds && s.rs[kRsStencilEnable];
    if (ds.stencilTestEnable) {
        DkStencilOp fail = StencilOp(s.rs[kRsStencilFail]), zfail = StencilOp(Simple(s, kMStencilZFail)),
                    pass = StencilOp(Simple(s, kMStencilPass));
        DkCompareOp func = Cmp(Simple(s, kMStencilFunc));
        ds.stencilFrontFailOp = ds.stencilBackFailOp = fail;
        ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = zfail;
        ds.stencilFrontPassOp = ds.stencilBackPassOp = pass;
        ds.stencilFrontCompareOp = ds.stencilBackCompareOp = func;
        std::array<uint32_t, 3> stencil{uint8_t(Simple(s, kMStencilWriteMask)), uint8_t(Simple(s, kMStencilRef)),
                                        uint8_t(Simple(s, kMStencilMask))};
        if (Changed(stencil_cache_, stencil))
            dkCmdBufSetStencil(cmd_, DkFace_FrontAndBack, stencil[0], stencil[1], stencil[2]);
    } else if (ssao_.ok && has_ds && ds.depthTestEnable && !ds.depthWriteEnable && ds.depthCompareOp != DkCompareOp_Equal &&
               Simple(s, kMBlendEnable) && prim != 8 && prim != 7 && !(prim == 6 && a.vertex_count <= 4) &&
               bound_ds_->gw == guest_w_ && bound_ds_->gh == guest_h_) {
        // SSAO's mask: a transparent surface over the scene (ocean water, windows: tested, no depth written, blended)
        // marks its pixels in stencil bit 7, which the occlusion leaves alone (under the water the depth is the sea bed's).
        // Skip billboard particles (quadlist prim 8, trianglefan prim 7, single-quad strip prim 6) so heavy water-splash
        // overdraw does not force D24S8 stencil RMW on every stacked quad pixel or punch SSAO holes behind spray.
        ds.stencilTestEnable = true;
        ds.stencilFrontFailOp = ds.stencilBackFailOp = DkStencilOp_Keep;
        ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = DkStencilOp_Keep;
        ds.stencilFrontPassOp = ds.stencilBackPassOp = DkStencilOp_Replace;
        ds.stencilFrontCompareOp = ds.stencilBackCompareOp = DkCompareOp_Always;
        std::array<uint32_t, 3> stencil{0x80, 0x80, 0x80};
        if (Changed(stencil_cache_, stencil))
            dkCmdBufSetStencil(cmd_, DkFace_FrontAndBack, stencil[0], stencil[1], stencil[2]);
    }
    // zcull keeps one compare direction per depth buffer: a pass testing the other way over it (greater after less)
    // would cull by bounds kept for the first, so the cull starts over. Checked every draw, not only when the state
    // changes: the same state may test another depth buffer than the last (after chaostheory-nx)
    int dir = !ds.depthTestEnable ? 0
              : ds.depthCompareOp == DkCompareOp_Less || ds.depthCompareOp == DkCompareOp_Lequal ? 1
              : ds.depthCompareOp == DkCompareOp_Greater || ds.depthCompareOp == DkCompareOp_Gequal ? 2 : 0;
    if (dir && bound_ds_) {
        if (bound_ds_->zdir && bound_ds_->zdir != dir) dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Zcull);
        bound_ds_->zdir = dir;
    }
    if (Changed(depth_cache_, ds)) dkCmdBufBindDepthStencilState(cmd_, &ds);

    // rasterizer: polygon offset in depth buffer units (24 bit), slope per pixel
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    uint32_t cull = s.rs[kRsCullMode];
    rs.cullMode = cull != 0 && a.topology == Topology::Triangles ? DkFace_Back : DkFace_None;
    rs.frontFace = cull == kCullCw ? DkFrontFace_CCW : DkFrontFace_CW;
    rs.polygonModeFront = rs.polygonModeBack = s.rs[kRsFillMode] == kFillWireframe ? DkPolygonMode_Line : DkPolygonMode_Fill;
    rs.provokingVertex = DkProvokingVertex_First;
    // without a depth test the console draws whatever depth a vertex has; the host would clip it at the near and far
    // planes (Burnout 3's full screen passes put the scene on the back buffer from outside them)
    rs.depthClampEnable = !s.rs[kRsZEnable];
    if (has_ds && a.topology == Topology::Triangles && Simple(s, kMSolidOffsetEnable)) {
        rs.depthBiasEnableMask = DkPolygonFlag_All;
        // the slope is per pixel, and an upscaled target's pixels are smaller
        std::array<float, 3> bias{std::round(Bits(Simple(s, kMDepthOffset)) * kDepth24Max / s.zscale), 0.0f,
            Bits(Simple(s, kMSlopeScale)) * std::max(float(AW(*bound_ds_)) / float(bound_ds_->gw), float(AH(*bound_ds_)) / float(bound_ds_->gh))};
        if (Changed(depth_bias_cache_, bias)) dkCmdBufSetDepthBias(cmd_, bias[0], bias[1], bias[2]);
    }
    if (Changed(raster_cache_, rs)) dkCmdBufBindRasterizerState(cmd_, &rs);
}

// fit_hud, as runtime/gpu/d3d12.cpp's HudFit: the present stretches the 4:3 frame to the 16:9 screen, and with it the
// 2D the title draws over the frame (HUD, text, menus). Each 2D draw is narrowed back to its own shape about the
// screen's center, so the 2D keeps its 4:3 layout in the middle (pinned to the edges, boxes made of several draws came
// apart). Draws across most of the width (backgrounds, fades, copies of the frame) and targets of other shapes are left
// as they were. So is a draw that reads a rendered image: an effect laid over the scene (the boost shimmer's lens over
// the plane, narrowed, slid toward the centre: a double image; upstream's d3d12.cpp HudFit, issue #8)
static void HudFit(const Assembled& a, uint32_t gw, uint32_t gh, const bool rt[4], const TexInfo info[4], float aspect, float hud[2]) {
    hud[0] = 1;
    hud[1] = 0;
    if (!a.pretransformed || !app::Get().fit_hud || gw * 3 != gh * 4) return;
    for (int i = 0; i < 4; i++)
        if (rt[i] && !info[i].shadow) return;
    float k = (4.0f / 3.0f) / aspect;
    float w = float(gw);
    if (k > 0.999f || a.x_max - a.x_min >= 0.9f * w) return;
    float anchor = w / 2;
    hud[0] = k;  // x' = anchor + (x - anchor) * k
    hud[1] = anchor * (1 - k);
}

void DekoBackend::SetConstants(const State& s, const DrawShaders& sh, const Stage& st, uint32_t gw, uint32_t gh, bool points) {
    // the vertex constants and the draw constants go up only when they differ from the last draw's this frame
    static_assert(sizeof(last_vc_) == sizeof(s.vsc));
    if (g_vsc_applied_tracked && consts_valid_) {
        // only the pieces the render thread's state deltas wrote since the last upload can differ from the shadow
        // (all 192 registers compared every draw were the render thread's biggest cost on the Lite)
        auto* sh = reinterpret_cast<uint8_t*>(last_vc_.data());
        const auto* nw = reinterpret_cast<const uint8_t*>(s.vsc.data());
        for (uint64_t bits = g_vsc_applied & kVscAll; bits;) {
            const uint32_t a = uint32_t(std::countr_zero(bits));
            const uint32_t b = a + std::countr_one(bits >> a);
            bits &= ~0ull << b;
            dk::ChangedConstantRuns(sh + a * 64, nw + a * 64, (b - a) * 64, true, [&](uint32_t off, uint32_t n) {
                dkCmdBufPushConstants(cmd_, vc_ubo_.gpu, vc_ubo_.size, a * 64 + off, n, nw + a * 64 + off);
                std::memcpy(sh + a * 64 + off, nw + a * 64 + off, n);
                perf_.upload += n;
            });
        }
    } else {
        PushChanged(vc_ubo_, last_vc_.data(), s.vsc.data(), sizeof(s.vsc));
    }
    g_vsc_applied = 0;
    // not constructed: every value the shaders read is set below
    alignas(DrawConstants) uint8_t block[sizeof(DrawConstants)];
    auto& c = *reinterpret_cast<DrawConstants*>(block);
    const bool full_dc = sh.fixed_transform || !consts_valid_;
    constexpr uint32_t pc_at = offsetof(DrawConstants, pc), after_pc = offsetof(DrawConstants, tfactor);
    // up to the last value the GLSL reads, hud apart
    const uint32_t end = full_dc ? offsetof(DrawConstants, rtshift) : offsetof(DrawConstants, wvp);
    std::memset(&c, 0, pc_at);
    std::memset(reinterpret_cast<uint8_t*>(&c) + after_pc, 0, end - after_pc);
    if (!full_dc) std::memset(&c.spread, 0, sizeof(c.spread));
    c.surf[0] = float(gw);
    c.surf[1] = float(gh);
    c.surf[2] = 1.0f / s.zscale;
    c.surf[3] = points ? 1.0f : 0.0f;
    c.hud[0] = hud_[0];
    c.hud[2] = hud_[2];
    c.hud[3] = hud_[3];
    c.hud[1] = hud_[1];
    Color(s.rs[kRsFogColor], c.fog_color);
    c.misc[0] = float(Simple(s, kMAlphaRef) & 0xFF);
    c.misc[1] = Simple(s, kMAlphaTestEnable) ? float(Cmp(Simple(s, kMAlphaFunc)) - 1) : 7.0f;
    c.misc[2] = float(Cmp(s.rs[kRsShadowFunc]) - 1);
    c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
    // fog: table mode none under a vertex program makes oFog the blend factor, linear from 1 to 0
    if (s.rs[kRsFogEnable]) {
        if (sh.prog && s.rs[kRsFogTableMode] == 0) {
            c.fog[0] = 1.0f, c.fog[1] = 0.0f, c.fog[2] = 0.0f, c.fog[3] = 3.0f;
        } else {
            c.fog[0] = Bits(s.rs[kRsFogStart]);
            c.fog[1] = Bits(s.rs[kRsFogEnd]);
            c.fog[2] = Bits(s.rs[kRsFogDensity]);
            c.fog[3] = float(s.rs[kRsFogTableMode]);
        }
    }
    // Only the programmable pixel path reads pc. Keep the last uploaded colors across
    // fixed-function draws, including any changes made while there was no pixel shader.
    static_assert(kMPsConstant1 == kMPsConstant0 + 32 && kMPsFinalConstant1 == kMPsFinalConstant0 + 4);
    const auto* colors = &s.simple[kMPsConstant0 / 4];
    const auto* final_colors = &s.simple[kMPsFinalConstant0 / 4];
    const bool combiners = s.ps || s.simple[kMPsCombinerCount / 4];
    const bool update_pc = !consts_valid_ || (combiners && (std::memcmp(last_pc_.data(), colors, 64) ||
                                                      std::memcmp(last_pc_.data() + 16, final_colors, 8)));
    if (update_pc) {
        std::memcpy(last_pc_.data(), colors, 64);
        std::memcpy(last_pc_.data() + 16, final_colors, 8);
        for (int i = 0; i < 8; i++) {
            Color(colors[i], c.pc[i * 2]);
            Color(colors[8 + i], c.pc[i * 2 + 1]);
        }
        Color(final_colors[0], c.pc[16]);
        Color(final_colors[1], c.pc[17]);
    }
    Color(s.rs[kRsTextureFactor], c.tfactor);
    for (int i = 0; i < 4; i++) {
        if (st.has[i]) {
            const TextureDesc& d = st.desc[i];
            c.texsize[i][0] = float(d.width);
            c.texsize[i][1] = float(d.height);
            // the console samples pixels at integer positions, Maxwell half a pixel on: targets are read half a texel back
            // coordinates over the drawn part of a target (bumplum.zw multiplies them, nv2a_glsl)
            c.bumpl[i][2] = st.fx[i];
            c.bumpl[i][3] = st.fy[i];
            if (st.rt[i]) {
                c.texsize[i][2] = -0.5f / (st.hw[i] ? st.hw[i] : float(d.width) * st.kx[i]);
                c.texsize[i][3] = -0.5f / (st.hh[i] ? st.hh[i] : float(d.height) * st.ky[i]);
            }
            // a 3 console texel box per tap keeps the console chain's glow width and brightness; a blur's taps are
            // 7/6 texel apart, so each covers that much, a sample per host texel
            if (st.wide[i] > 0) {
                constexpr float kGlowBoxTexels = 3.0f, kBlurTapTexels = 7.0f / 6;
                float fw = st.blur[i] ? kBlurTapTexels : kGlowBoxTexels;
                float n = std::ceil(fw * st.wide[i] * (st.blur[i] ? 1.0f : 0.5f));
                c.spread[i][0] = fw / (n * float(d.width)) * st.fx[i];
                c.spread[i][1] = fw / (n * float(d.height)) * st.fy[i];
                c.spread[i][2] = n;
            }
        }
        const auto& t = s.tss[size_t(i)];
        c.bump[i][0] = Bits(t[kTssBumpEnvMat00]);
        c.bump[i][1] = Bits(t[kTssBumpEnvMat01]);
        c.bump[i][2] = Bits(t[kTssBumpEnvMat10]);
        c.bump[i][3] = Bits(t[kTssBumpEnvMat11]);
        if (!st.has[i]) c.bumpl[i][2] = c.bumpl[i][3] = 1.0f;
        c.bumpl[i][0] = Bits(t[kTssBumpEnvLScale]);
        c.bumpl[i][1] = Bits(t[kTssBumpEnvLOffset]);
    }
    if (sh.fixed_transform) {
        float wv[16], wvp[16], full[16];
        MatMul(s.transforms[kTsWorld].data(), s.transforms[kTsView].data(), wv);
        MatMul(wv, s.transforms[kTsProjection].data(), wvp);
        const auto& v = s.viewport;
        float sx = float(v.w) / gw, sy = float(v.h) / gh;
        float ox = (2.0f * v.x + v.w) / gw - 1, oy = 1 - (2.0f * v.y + v.h) / gh;
        float vpm[16] = {sx, 0, 0, 0, 0, sy, 0, 0, 0, 0, v.max_z - v.min_z, 0, ox, oy, v.min_z, 1};
        MatMul(wvp, vpm, full);
        Transpose(full, c.wvp);
        Transpose(wv, c.wv);
        float n[16] = {};
        InverseTranspose3x3(wv, n);
        Transpose(n, c.wvn);
        for (int t = 0; t < 4; t++) Transpose(s.transforms[kTsTexture0 + size_t(t)].data(), c.tm[t]);
        std::memcpy(c.mat, s.material.data(), sizeof(float) * 16);
        c.mat[4][0] = s.material[16];
        Color(s.rs[kRsAmbient], c.amb);
        const float* vm = s.transforms[kTsView].data();
        for (int i = 0; i < 8; i++)
            if ((sh.fk.types >> (i * 2)) & 3) LightToView(s.lights[size_t(i)], vm, c.lt[i]);
    }
    if (update_pc) {
        PushRange(dc_ubo_, &last_dc_, &c, 0, end);
    } else {
        PushRange(dc_ubo_, &last_dc_, &c, 0, pc_at);
        PushRange(dc_ubo_, &last_dc_, &c, after_pc, end - after_pc);
    }
    if (!full_dc) {
        // skip the 1.5 KiB fixed-function block (wvp, wv, wvn, tm, mat, amb, lt) on programmable/2D draws
        PushRange(dc_ubo_, &last_dc_, &c, uint32_t(offsetof(DrawConstants, spread)), sizeof(c.spread));
    }
    PushRange(dc_ubo_, &last_dc_, &c, uint32_t(offsetof(DrawConstants, hud)), sizeof(c.hud));
    consts_valid_ = true;
}

// the 16 byte registers of now that differ from shadow, in runs of at most 1 KiB, into ubo; shadow then holds now
void DekoBackend::PushChanged(const Mem& ubo, void* shadow, const void* now, uint32_t bytes) {
    PushRange(ubo, shadow, now, 0, bytes);
}

void DekoBackend::PushRange(const Mem& ubo, void* shadow, const void* now, uint32_t offset, uint32_t bytes) {
    auto* sh = static_cast<uint8_t*>(shadow) + offset;
    auto* nw = static_cast<const uint8_t*>(now) + offset;
    dk::ChangedConstantRuns(sh, nw, bytes, consts_valid_, [&](uint32_t off, uint32_t n) {
        dkCmdBufPushConstants(cmd_, ubo.gpu, ubo.size, offset + off, n, nw + off);
        std::memcpy(sh + off, nw + off, n);
        perf_.upload += n;
    });
}

// the viewport covers the target, the guest viewport is in the shader; the scissor clips to it
void DekoBackend::SetViewportScissor(const State& s, uint32_t gw) {
    Target* t = bound_rt_ ? bound_rt_ : bound_ds_;
    float W = float(AW(*t)), H = float(AH(*t));
    DkViewport vp{0, 0, W, H, 0, 1};
    if (Changed(viewport_cache_, vp)) dkCmdBufSetViewports(cmd_, 0, &vp, 1);
    // guest pixels of the bound target to its host pixels
    float scx = W / float(t->gw), scy = H / float(t->gh);
    (void)gw;
    int x0 = int(s.viewport.x * scx), y0 = int(s.viewport.y * scy);
    int x1 = int((s.viewport.x + s.viewport.w) * scx), y1 = int((s.viewport.y + s.viewport.h) * scy);
    if (s.scissor_count) {
        x0 = std::max(x0, int(s.scissors[0] * scx));
        y0 = std::max(y0, int(s.scissors[1] * scy));
        x1 = std::min(x1, int(s.scissors[2] * scx));
        y1 = std::min(y1, int(s.scissors[3] * scy));
    }
    x0 = std::clamp(x0, 0, int(W)), x1 = std::clamp(x1, 0, int(W));
    y0 = std::clamp(y0, 0, int(H)), y1 = std::clamp(y1, 0, int(H));
    DkScissor sc_rect{uint32_t(x0), uint32_t(y0), uint32_t(std::max(x1 - x0, 0)), uint32_t(std::max(y1 - y0, 0))};
    if (Changed(scissor_cache_, sc_rect)) dkCmdBufSetScissors(cmd_, 0, &sc_rect, 1);
}

void DekoBackend::DrawGeometry(const Assembled& a) {
    // Compare the input layout before translating formats and filling register gaps.
    // Only cache successful translations so unsupported draws keep being rejected.
    static_assert(sizeof(VertexElement) == 4);
    if (attrib_epoch_ != draw_epoch_ || attrib_regs_ != a.regs ||
        std::memcmp(attrib_elements_.data(), a.elements.data(), sizeof(a.elements))) {
        DkVtxAttribState attribs[16];
        uint32_t n = 0;
        for (uint32_t r = 0; r < 16; r++) {
            if (!((a.regs >> r) & 1)) continue;
            while (n < r) {
                attribs[n] = DkVtxAttribState{};
                attribs[n].isFixed = 1;
                attribs[n].size = DkVtxAttribSize_1x32;
                attribs[n].type = DkVtxAttribType_Float;
                n++;
            }
            const VertexElement& e = a.elements[r];
            DkVtxAttribState at{};
            at.bufferId = e.buffer;
            at.offset = e.offset;
            if (!VertexFormat(e.format, at)) {
                LOG_FIRST(8, "deko3d: vertex format %u not mapped", e.format);
                census_.drop_vfmt++;
                return;
            }
            attribs[n++] = at;
        }
        dkCmdBufBindVtxAttribState(cmd_, attribs, n);
        attrib_elements_ = a.elements;
        attrib_regs_ = a.regs;
        attrib_epoch_ = draw_epoch_;
    }
    bool rebind = buffer_epoch_ != draw_epoch_ || buffer_count_ != a.buffer_count;
    for (uint32_t i = 0; i < a.buffer_count; i++) {
        if (buffer_states_[i].stride == a.buffers[i].stride) continue;
        buffer_states_[i] = {a.buffers[i].stride, 0};
        rebind = true;
    }
    if (rebind) {
        dkCmdBufBindVtxBufferState(cmd_, buffer_states_.data(), a.buffer_count);
        buffer_count_ = a.buffer_count;
        buffer_epoch_ = draw_epoch_;
    }
    // each buffer bound alone: a multi-buffer bind can write past its command chunk (deko9_vtxbind.h)
    const uint64_t vb_epoch = DirtyEpochCounter();
    if (vb_epoch != vb_frame_epoch_) {
        ClearVbCache();
        vb_frame_epoch_ = vb_epoch;
    }
    for (uint32_t i = 0; i < a.buffer_count; i++) {
        const VertexBuffer& b = a.buffers[i];
        if (b.va && b.bytes >= 64) {
            if (DkGpuAddr cached = FindVbCache(b.src, b.bytes)) {
                dkCmdBufBindVtxBuffer(cmd_, i, cached, b.bytes);
                continue;
            }
            Span sp = Upload(b.bytes, 16);
            if (!sp.cpu) return;
            std::memcpy(sp.cpu, b.src, b.bytes);
            PutVbCache(b.src, b.bytes, sp.gpu);
            dkCmdBufBindVtxBuffer(cmd_, i, sp.gpu, b.bytes);
            continue;
        }
        Span sp = Upload(b.bytes, 16);
        if (!sp.cpu) return;
        std::memcpy(sp.cpu, b.src, b.bytes);
        dkCmdBufBindVtxBuffer(cmd_, i, sp.gpu, b.bytes);
    }
    DkPrimitive prim = a.topology == Topology::Points  ? DkPrimitive_Points
                       : a.topology == Topology::Lines ? (a.strip ? DkPrimitive_LineStrip : DkPrimitive_Lines)
                                                       : (a.strip ? DkPrimitive_TriangleStrip : DkPrimitive_Triangles);
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        DkGpuAddr ib_gpu = 0;
        const uint8_t* ib_src = static_cast<const uint8_t*>(a.index_src);
        const uint8_t* gbase = static_cast<const uint8_t*>(kernel::HostPtr(0));
        const bool ib_in_guest = a.index16 && ibytes >= 64 && ib_src >= gbase && ib_src < gbase + (64u << 20);
        if (ib_in_guest) {
            ib_gpu = FindVbCache(ib_src, ibytes);
            if (!ib_gpu) {
                Span ib = Upload(ibytes, 4);
                if (!ib.cpu) return;
                std::memcpy(ib.cpu, ib_src, ibytes);
                ib_gpu = ib.gpu;
                PutVbCache(ib_src, ibytes, ib_gpu);
            }
        } else {
            Span ib = Upload(ibytes, 4);
            if (!ib.cpu) return;
            std::memcpy(ib.cpu, a.index_src, ibytes);
            ib_gpu = ib.gpu;
        }
        dkCmdBufBindIdxBuffer(cmd_, a.index16 ? DkIdxFormat_Uint16 : DkIdxFormat_Uint32, ib_gpu);
        dkCmdBufDrawIndexed(cmd_, prim, a.index_count, 1, 0, a.base_vertex, 0);
    } else {
        dkCmdBufDraw(cmd_, prim, a.draw_count, 1, 0, 0);
    }
    list_work_ = true;
}

// The Xbox also copies depth through colour aliases. Keep the depth image current,
// as D3D12Backend::DepthCopy does, rather than drawing into a separate colour image.
bool DekoBackend::DepthCopy(const State& s) {
    if (!s.rt.header || !s.textures[0]) return false;
    const uint32_t rt_va = mem::VirtualFromPhysical(s.rt.data);
    if (bound_rt_ && !bound_rt_->depth && bound_rt_->data == rt_va) return false;
    if (!(target_bloom_ & (1ull << ((rt_va >> 12) & 63)))) return false;
    uint32_t w, h;
    SurfaceSize(s.rt, w, h);
    auto di = targets_.find(SizedTargetKey(rt_va, true, w, h));
    if (di == targets_.end()) return false;
    TextureDesc d;
    if (!Describe(s.textures[0], d) || Format(d.format).depth || d.cube || d.depth != 1) return false;
    auto si = targets_.find(SizedTargetKey(d.data, true, d.width, d.height));
    if (si == targets_.end() || di == si) return false;
    Target& dst = di->second;
    Target& src = si->second;
    const DkShader* ps = shaders_.Get(ShaderCache::kFragment, kDepthCopyPs);
    if (!present_vs_ || !ps) return false;
    ++draw_epoch_;  // depth-copy pass overwrites shaders, textures, layouts and pipeline state
    Hazard(src.img, Access::Sample);
    BindRenderTargets(nullptr, &dst);
    const DkShader* stages[] = {present_vs_, ps};
    dkCmdBufBindShaders(cmd_, DkStageFlag_Vertex | DkStageFlag_Fragment, stages, 2);
    DkSampler sampler;
    dkSamplerDefaults(&sampler);
    sampler.wrapMode[0] = sampler.wrapMode[1] = sampler.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkResHandle handle = dkMakeTextureHandle(src.img.desc, SamplerSlot(sampler));
    if (descs_dirty_) {
        dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Descriptors);
        descs_dirty_ = false;
    }
    dkCmdBufBindTextures(cmd_, DkStage_Fragment, 0, &handle, 1);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = true;
    ds.depthCompareOp = DkCompareOp_Always;
    ds.stencilTestEnable = false;
    dkCmdBufBindDepthStencilState(cmd_, &ds);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd_, &rs);
    float part[4] = {float(AW(src)) / src.img.w, float(AH(src)) / src.img.h, 0, 0};
    dkCmdBufPushConstants(cmd_, present_ubo_.gpu, present_ubo_.size, 0, sizeof(part), part);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 0, present_ubo_.gpu, present_ubo_.size);
    dkCmdBufBindVtxAttribState(cmd_, nullptr, 0);
    dkCmdBufBindVtxBufferState(cmd_, nullptr, 0);
    DkViewport vp{0, 0, float(AW(dst)), float(AH(dst)), 0, 1};
    DkScissor sc{0, 0, AW(dst), AH(dst)};
    dkCmdBufSetViewports(cmd_, 0, &vp, 1);
    dkCmdBufSetScissors(cmd_, 0, &sc, 1);
    dkCmdBufDraw(cmd_, DkPrimitive_Triangles, 3, 1, 0, 0);
    // zcull cannot follow depth a fragment shader writes: later draws testing against it must not cull on stale data
    dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Zcull);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 0, vc_ubo_.gpu, vc_ubo_.size);
    dst.drawn = true;
    list_work_ = true;
    LOG_FIRST(4, "deko3d: depth copied %08X to %08X", src.data, dst.data);
    return true;
}

void DekoBackend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    const uint64_t t0_tick = armGetSystemTick();
    const auto t0 = diag_ ? Clock::now() : Clock::time_point{};
    perf_.draws++;
    // The full-size opaque pass can run to 1,300 draws. Let the GPU consume
    // earlier draws while the render thread records the rest of the same pass.
    if (unsubmitted_draws_ >= kSceneChunk && bound_rt_ && bound_rt_->gw == guest_w_ && bound_rt_->gh == guest_h_)
        Submit(false);
    unsubmitted_draws_++;
    // diagnostics: every draw of one frame in 600 with what became of it, the passes' order on the console
    if (!g_render_thread_handle.load()) g_render_thread_handle.store(threadGetCurHandle());  // Draw runs on the render thread
    const char* fate = "drawn";
    struct Trace {
        DekoBackend& b;
        const State& s;
        uint32_t prim, count;
        const char*& fate;
        ~Trace() {
            if (!b.diag_ || b.frame_ % 600 != 2) return;
            uint32_t tex[4] = {};
            for (int i = 0; i < 4; i++) {
                TextureDesc d;
                if (s.textures[size_t(i)] && Describe(s.textures[size_t(i)], d)) tex[i] = d.data;
            }
            LOGI("deko3d: trace rt %08X ds %08X prim %u count %u vs %08X z %u tex %08X %08X %08X %08X: %s",
                 s.rt.header ? mem::VirtualFromPhysical(s.rt.data) : 0, s.zs.header ? mem::VirtualFromPhysical(s.zs.data) : 0,
                 prim, count, s.vs_handle, s.rs[kRsZEnable], tex[0], tex[1], tex[2], tex[3], fate);
        }
    } trace{*this, s, prim, count, fate};
    // SSAO: the first draw without a depth buffer after the scene's (2D, post passes) has the opaque scene before it
    if (ssao_rt_ && !s.zs.header) SceneEnd();
    if (DepthCopy(s)) {
        fate = "depth copy";
        return;
    }
    Assembled& a = asm_;
    bool assembled = Assemble(s, prim, start, count, indices, a);
    if (diag_) perf_.assemble += Ms(t0);  // the parts of a draw timed with CS_RENDER_DIAG only (clock reads per draw)
    if (!assembled) {
        census_.drop_asm++;
        fate = "not assembled";
        return;
    }
    // 2D HUD draws with depth test off (even if the depth buffer is still bound) come after the 3D scene:
    // finish SSAO/SMAA/SceneFull before drawing the HUD so SMAA never runs over 2D text/reticles
    if (ssao_rt_ && a.pretransformed && !s.rs[kRsZEnable] && !s.rs[kRsStencilEnable]) SceneEnd();
    if (!BindTargets(s)) {
        census_.drop_target++;
        fate = "no target";
        return;
    }
    // the scene: the title's full size colour target drawn with its full size depth buffer
    if ((ssao_.ok || smaa_.ok || load_scale_ < 1.0f) && ssao_frame_ != frame_ && bound_rt_ && bound_ds_ && bound_rt_->gw == guest_w_ && bound_rt_->gh == guest_h_ &&
        bound_ds_->gw == guest_w_ && bound_ds_->gh == guest_h_) {
        ssao_rt_ = SizedTargetKey(bound_rt_->data, false, bound_rt_->gw, bound_rt_->gh);
        ssao_ds_ = SizedTargetKey(bound_ds_->data, true, bound_ds_->gw, bound_ds_->gh);
    }

    DrawShaders sh;
    sh.prog = (s.vs_handle & 1) && s.vs && !s.vs->program.empty();
    bool points = a.topology == Topology::Points;
    // the edge pull is for a target drawn larger than the console's: at the console's size nothing is left undrawn,
    // and the coordinates taken back out of the stretch (unstretch) came out as one texel over the whole quad in the
    // boost's heat shimmer grab (a mirrored 256x256 copy of the frame behind the engine): a flat grey cloud
    sh.quad = count <= kQuadVertices && !s.rs[kRsZEnable] && !points && bound_rt_ &&
              (bound_rt_->img.w != bound_rt_->gw || bound_rt_->img.h != bound_rt_->gh);
    sh.fixed_transform = !sh.prog && !a.pretransformed;
    if (!sh.prog) sh.fk = MakeFixedKey(s);
    if (sh.prog && !s.vs->hash) s.vs->hash = Hash(s.vs->program.data(), s.vs->program.size() * 4) | 1;
    uint64_t seed = sh.prog ? s.vs->hash ^ a.regs : Hash(&s.vs_handle, 4, a.regs | kDeclarationSalt);
    sh.vkey = Hash(&a.decode, 8, seed);
    if (!sh.prog && a.pretransformed) sh.vkey ^= kPretransformedSalt;
    if (sh.quad) sh.vkey ^= kQuadSalt;
    if (!sh.prog) sh.vkey = Hash(&sh.fk, sizeof(sh.fk), sh.vkey);
    EnsureShaders(s, a, sh);

    Stage st;
    const auto tb = diag_ ? Clock::now() : Clock::time_point{};
    binding_2d_ = a.pretransformed;
    for (int i = 0; i < 4; i++) BindTexture(s, i, st);
    binding_2d_ = false;
    if (diag_) perf_.bind += Ms(tb);
    // an upload over the bound target (UploadTarget) unbinds it; a feedback copy re-arms the render hazard itself.
    // Otherwise the binding stands and the second BindTargets (four map lookups and a change check per draw) is skipped
    if (!bound_rt_ && !bound_ds_ && !BindTargets(s)) {
        fate = "target lost";
        return;
    }
    // 2D (HUD, text, menus): plain linear filtered textures read sharp bilinear (dk::kTexHud), not rendered images,
    // depth, point sampled ones or tiny ones (a 4x4 fill)
    if (a.pretransformed)
        for (int i = 0; i < 4; i++)
            if (st.info[i].kind == kTex2D && !st.rt[i] && !st.info[i].shadow && !(st.info[i].flags & kTexWide) &&
                s.tss[i][kTssMagFilter] >= 2 && st.desc[i].width > 4 && st.desc[i].height > 4)
                st.info[i].flags |= dk::kTexHud;
    for (size_t i = 0; i < 4; i++) {
        const uint8_t sign = uint8_t(s.tss[i][kTssColorSign] >> 28) * kTexSign;
        if (st.has[i] && (sign & dk::kTexSignedBump) == dk::kTexSignedBump) st.info[i].flags |= dk::kTexSignedBump;
    }
    PixelKey pk = MakePixelKey(s, st.info);
    if (pk.alphatest) {
        uint32_t fn = Cmp(Simple(s, kMAlphaFunc)) - 1;  // 0=NEVER..6=GEQUAL, 7=ALWAYS
        pk.alphatest = fn == 7 ? 0 : fn + 1;            // 0 keeps early-Z, 1..7 bakes compare op into PS
    }
    pk.quad = sh.quad;
    sh.pkey = Sig(reinterpret_cast<const uint8_t*>(&pk), sizeof(pk), 0x9E3779B97F4A7C15ull);
    if (last_ps_ && last_ps_key_ == sh.pkey) {
        sh.ps = last_ps_;
    } else {
        auto pit = pshaders_.find(sh.pkey);
        if (pit != pshaders_.end()) {
            sh.ps = pit->second;
        } else if (auto w = pwait_.find(sh.pkey); w != pwait_.end()) {
            bool pending = false;
            sh.ps = shaders_.Poll(w->second, pending);
            if (!pending) {
                pwait_.erase(w);
                pshaders_[sh.pkey] = sh.ps;
            }
        } else {
            auto t = Clock::now();
            bool pending = false;
            uint64_t h = 0;
            sh.ps = shaders_.GetAsync(ShaderCache::kFragment, dk::PixelGlsl(pk), pending, &h);
            perf_.compile += Ms(t);
            if (pending) {
                pwait_[sh.pkey] = h;
            } else {
                pshaders_[sh.pkey] = sh.ps;
                perf_.compiles++;
            }
        }
        if (sh.ps || pshaders_.count(sh.pkey)) {  // not while it compiles
            last_ps_key_ = sh.pkey;
            last_ps_ = sh.ps;
        }
    }
    if (!sh.vs || !sh.ps) {
        census_.drop_shader++;
        fate = !sh.vs ? "no vertex shader" : "no pixel shader";
        return;
    }
    if (diag_) CountDraw(s, a, pk, st);
    // every ten seconds, the draws of one frame outside the scene pass, described
    if (draw_dump_ && frame_ % 600 == 1 && bound_rt_ && (!bound_ds_ || bound_rt_->gw != guest_w_)) {
        char tx[384];
        size_t o = 0;
        for (int i = 0; i < 4 && o < sizeof(tx) - 96; i++) {
            if (!st.has[i]) continue;
            const TextureDesc& d = st.desc[i];
            const auto& t = s.tss[size_t(i)];
            o += std::snprintf(tx + o, sizeof(tx) - o, " t%d %08X %ux%u f%02X%s%s k%.2f mode %u filt %u/%u/%u addr %u/%u", i, d.data, d.width,
                               d.height, d.format, st.rt[i] ? " rt" : "", st.img[i] && bound_rt_->fb && st.img[i] == bound_rt_->fb.get() ? " fb" : "",
                               st.kx[i], pk.programmable ? (pk.tex_modes >> (i * 5)) & 0x1F : pk.ff[i][0], t[kTssMinFilter], t[kTssMagFilter],
                               t[kTssMipFilter], t[kTssAddressU], t[kTssAddressV]);
        }
        LOGI("deko3d: draw into %ux%u%s%s prim %u count %u verts %u idx %u quad %d blend %u %X/%X ztest %u prog %u combiners %X final %X/%X%s",
             bound_rt_->gw, bound_rt_->gh, bound_rt_->img.w != bound_rt_->gw ? "*" : "", bound_ds_ ? "+z" : "", prim, count, a.vertex_count,
             a.index_count, int(sh.quad), Simple(s, kMBlendEnable), Simple(s, kMSrcBlend), Simple(s, kMDestBlend), s.rs[kRsZEnable],
             pk.programmable, pk.count, pk.final_abcd, pk.final_efg, tx);
    }
    if (diag_ && !Cur().mark_draws.empty()) Cur().mark_draws.back() += Simple(s, kMBlendEnable) ? 0x10001 : 1;
    std::array<const DkShader*, 2> shaders{sh.vs, sh.ps};
    if (Changed(shader_cache_, shaders))
        dkCmdBufBindShaders(cmd_, DkStageFlag_Vertex | DkStageFlag_Fragment, shaders.data(), 2);

    uint32_t gw, gh;
    SurfaceSize(bound_rt_ ? s.rt : s.zs, gw, gh);
    SetPipelineState(s, a, prim);
    const auto tc = diag_ ? Clock::now() : Clock::time_point{};
    if (s.movie_aspect && bound_rt_ && a.x_min <= 1 && a.x_max >= float(gw) - 1) {
        movie_target_ = bound_rt_->data;
        movie_aspect_ = s.movie_aspect;
    }
    // Fit subtitles to the same viewport the movie will actually be shown in.
    const bool movie = movie_target_ && bound_rt_ && bound_rt_->data == movie_target_;
    HudFit(a, gw, gh, st.rt, st.info, movie ? movie_aspect_ : app::PresentAspect(), hud_);
    // 2D drawn into a full size target (HUD, text, menus, not effects reading a rendered image): its corners snapped to
    // host pixels, so the 1.5x scale leaves no edge on a half pixel (soft 1 pixel strokes); quads sharing an edge snap
    // it alike
    hud_[2] = hud_[3] = 0;
    if (a.pretransformed && bound_rt_ && bound_rt_->img.w != bound_rt_->gw) {
        bool reads_rt = false;
        for (int i = 0; i < 4; i++) reads_rt |= st.rt[i] && !st.info[i].shadow;
        if (!reads_rt) hud_[2] = float(AW(*bound_rt_)) / float(bound_rt_->gw), hud_[3] = float(AH(*bound_rt_)) / float(bound_rt_->gh);
    }
    SetConstants(s, sh, st, gw, gh, points);
    if (diag_) perf_.consts += Ms(tc);
    SetSamplersAndTextures(s, a, st, pk);
    SetViewportScissor(s, gw);
    bool counting = s.simple[kMCountEnable >> 2] != 0;
    uint32_t before = 0;
    if (counting) {
        before = report_next_++ % kReportSlots;
        dkCmdBufReportCounter(cmd_, DkCounter_SamplesPassed, reports_mem_.gpu + before * 16);
    }
    // the targets' render stamped again: a barrier the samplers took since BindTargets started a new epoch, and a draw
    // sampling these targets next (the boost shimmer reading the grab drawn just before) has to see this draw's writes
    // in it, or it reads them unsynchronised on the console (after chaostheory-nx's stamp fix)
    if (bound_rt_) HazardsDone(bound_rt_->img, Access::Render);
    if (bound_ds_) HazardsDone(bound_ds_->img, Access::Render);
    const auto tg = diag_ ? Clock::now() : Clock::time_point{};
    DrawGeometry(a);
    if (diag_) perf_.geometry += Ms(tg);
    if (counting) {
        uint32_t after = report_next_++ % kReportSlots;
        dkCmdBufReportCounter(cmd_, DkCounter_SamplesPassed, reports_mem_.gpu + after * 16);
        Target* ct = bound_rt_ ? bound_rt_ : bound_ds_;
        counted_.push_back({before, after, float(AW(*ct)) * AH(*ct) / (float(ct->gw) * ct->gh)});
    }
    perf_.draw_ticks += armGetSystemTick() - t0_tick;
}

// reports whose frame the GPU has finished, written as the console's GPU writes them: time, count, then 0 for done
void DekoBackend::DeliverReports(bool all) {
    uint64_t done = done_through_.load();
    size_t kept = 0;
    for (size_t i = 0; i < reports_.size(); i++) {
        Report& r = reports_[i];
        if (!all && r.frame >= done) {
            reports_[kept++] = std::move(r);
            continue;
        }
        uint64_t pixels = 0;
        for (const Counted& c : r.counted) {
            uint64_t a, b;
            std::memcpy(&a, reports_mem_.cpu + c.before * 16, 8);
            std::memcpy(&b, reports_mem_.cpu + c.after * 16, 8);
            pixels += uint64_t(double(b - a) / c.area + 0.5);
        }
        kernel::W32(r.va + 0, uint32_t(frame_));
        kernel::W32(r.va + 4, 0);
        // host samples to guest pixels
        kernel::W32(r.va + 8, uint32_t(pixels));
        std::atomic_thread_fence(std::memory_order_release);
        kernel::W32(r.va + 12, 0);
    }
    reports_.resize(kept);
}

// --- clear, copy ---

void DekoBackend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                        uint32_t stencil) {
    Target* rt = (flags & kClearTarget) ? EnsureTarget(s.rt, false) : nullptr;
    Target* ds = (flags & (kClearZ | kClearStencil)) ? EnsureTarget(s.zs, true) : nullptr;
    if (rt && ds && (rt->gw != ds->gw || rt->gh != ds->gh)) ds = nullptr;
    if (!rt && !ds) return;
    ++draw_epoch_;  // clears overwrite the scissor
    // pixels the CPU wrote before this clear go in first, a later upload would paint over the clear
    if (rt && LatchCpuWrite(*rt)) UploadTarget(*rt, s.rt);
    BindRenderTargets(rt, ds);
    Target* t = rt ? rt : ds;
    std::vector<DkScissor> rs;
    int W = int(AW(*t)), H = int(AH(*t));
    float scx = float(W) / float(t->gw), scy = float(H) / float(t->gh);
    auto add = [&](int x0, int y0, int x1, int y1) {
        x0 = std::clamp(int(x0 * scx), 0, W), x1 = std::clamp(int(x1 * scx), 0, W);
        y0 = std::clamp(int(y0 * scy), 0, H), y1 = std::clamp(int(y1 * scy), 0, H);
        if (x1 > x0 && y1 > y0) rs.push_back({uint32_t(x0), uint32_t(y0), uint32_t(x1 - x0), uint32_t(y1 - y0)});
    };
    if (count && rects) {
        for (uint32_t i = 0; i < count; i++) {
            int32_t r[4];
            std::memcpy(r, rects + size_t(i) * sizeof(r), sizeof(r));
            add(r[0], r[1], r[2], r[3]);
        }
    } else {
        const auto& v = s.viewport;
        add(int(v.x), int(v.y), int(v.x + v.w), int(v.y + v.h));
    }
    float col[4];
    Color(color, col);
    // D3DCLEAR_TARGET_R/G/B/A (0x10 to 0x80): only the channels asked for, as the console clears
    const uint32_t mask = (flags & 0x10 ? DkColorMask_R : 0) | (flags & 0x20 ? DkColorMask_G : 0) |
                          (flags & 0x40 ? DkColorMask_B : 0) | (flags & 0x80 ? DkColorMask_A : 0);
    for (const DkScissor& sc : rs) {
        dkCmdBufSetScissors(cmd_, 0, &sc, 1);
        if (rt) dkCmdBufClearColor(cmd_, 0, mask, col);
        // the depth's clear also clears SSAO's mark (stencil bit 7) when the title leaves the stencil
        if (ds) dkCmdBufClearDepthStencil(cmd_, (flags & kClearZ) != 0, std::clamp(z, 0.0f, 1.0f),
                                          (flags & kClearStencil) ? 0xFF : (flags & kClearZ) ? 0x80 : 0,
                                          (flags & kClearStencil) ? uint8_t(stencil) : 0);
    }
    if (rt) rt->drawn = true;
    if (ds) ds->drawn = true;
    list_work_ = true;
}

void DekoBackend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points,
                       float src_kx, float src_ky) {
    Target* src_t = FindTarget(src, false);
    // pixels the CPU made: the copy happens in memory, textures and targets pick it up from there
    if (!src_t || !src_t->drawn) {
        if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points)) {
            LOG_FIRST(8, "deko3d: CopyRects %08X to %08X skipped", src.data, dst.data);
        } else if (Target* dst_t = FindTarget(dst, false)) {
            UploadTarget(*dst_t, dst);
        }
        return;
    }
    Target* dst_t = EnsureTarget(dst, false);
    if (!dst_t || src_t == dst_t) return;
    Hazard(src_t->img, Access::CopyRead);
    Hazard(dst_t->img, Access::CopyWrite);
    if (bound_rt_ == dst_t) bound_rt_ = bound_ds_ = nullptr;
    Drawn(*dst_t);
    DkImageView sv, dv;
    ImageView(src_t->img, sv);
    ImageView(dst_t->img, dv);
    bool listed = count && src_rects;
    uint32_t n = listed ? count : 1;
    // the rects are in the source's guest pixels, src_kx by src_ky of them to a pixel of its image (a multisampled or
    // scaled frame buffer)
    const int32_t sw = int32_t(std::lround(src_t->gw * src_kx)), sh = int32_t(std::lround(src_t->gh * src_ky));
    for (uint32_t i = 0; i < n; i++) {
        int32_t l = 0, t = 0, r = std::min(sw, int32_t(dst_t->gw)), b = std::min(sh, int32_t(dst_t->gh));
        int32_t dx = 0, dy = 0;
        if (listed) {
            uint32_t p = src_rects + i * 16;
            l = int32_t(kernel::R32(p)), t = int32_t(kernel::R32(p + 4)), r = int32_t(kernel::R32(p + 8)), b = int32_t(kernel::R32(p + 12));
            dx = l, dy = t;
            if (dst_points) dx = int32_t(kernel::R32(dst_points + i * 8)), dy = int32_t(kernel::R32(dst_points + i * 8 + 4));
        }
        l = std::max(l, 0), t = std::max(t, 0);
        r = std::min(r, sw), b = std::min(b, sh);
        if (r <= l || b <= t || dx < 0 || dy < 0 || dx >= int32_t(dst_t->gw) || dy >= int32_t(dst_t->gh)) continue;
        uint32_t w = std::min<uint32_t>(r - l, dst_t->gw - dx), h = std::min<uint32_t>(b - t, dst_t->gh - dy);
        // guest pixels to each target's host pixels
        auto sx = [&](uint32_t v) { return uint32_t(uint64_t(v) * AW(*src_t) / uint32_t(sw)); };
        auto sy = [&](uint32_t v) { return uint32_t(uint64_t(v) * AH(*src_t) / uint32_t(sh)); };
        auto dxh = [&](uint32_t v) { return uint32_t(uint64_t(v) * AW(*dst_t) / dst_t->gw); };
        auto dyh = [&](uint32_t v) { return uint32_t(uint64_t(v) * AH(*dst_t) / dst_t->gh); };
        uint32_t sl = sx(l), st = sy(t), dl = dxh(dx), dt = dyh(dy);
        DkImageRect sr{sl, st, 0, sx(l + w) - sl, sy(t + h) - st, 1};
        DkImageRect dr{dl, dt, 0, dxh(dx + w) - dl, dyh(dy + h) - dt, 1};
        if (!sr.width || !sr.height || !dr.width || !dr.height) continue;
        // the 2D engine either way, the copy engine is slow on block linear images
        bool same = sr.width == dr.width && sr.height == dr.height;
        dkCmdBufBlitImage(cmd_, &sv, &sr, &dv, &dr, same ? DkBlitFlag_FilterNearest : DkBlitFlag_FilterLinear, 0);
    }
    dst_t->drawn = true;
    list_work_ = true;
}

// --- read backs ---

// the CPU reads a surface the GPU drew: bring the pixels back
void DekoBackend::Sync(uint32_t data, uint32_t) {
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end() || !it->second.drawn || TargetStale(data)) return;
    auto t0 = Clock::now();
    perf_.syncs++;
    LOG_FIRST(8, "deko3d: read back of %08X (%ux%u)", data, it->second.gw, it->second.gh);
    Target& t = it->second;
    std::vector<uint8_t> px;
    if (!ReadTarget(t, px)) return;
    // colour targets are 32 bit linear in guest memory, the pitch rounds to 64 bytes
    uint32_t pitch = GuestPitch(t.gw);
    uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
    for (uint32_t y = 0; y < t.gh; y++) std::memcpy(guest + size_t(y) * pitch, &px[size_t(y) * t.gw * 4], t.gw * 4);
    t.read = std::move(px);
    t.drawn = false;
    t.sig = MemSig(t.data, t.bytes);
    perf_.sync += Ms(t0);
}

// A NOOVERWRITE lock: the newest copy the GPU has finished (a frame or two old) goes to guest memory and a new copy is
// recorded for a later lock, so the CPU never waits; the first lock of a surface waits in Sync
void DekoBackend::SyncLate(uint32_t data) {
    if (!DeliverLate(data)) Sync(data, 0);
    RecordLate(data);
}

// the newest finished copy into guest memory; any thread (the title's, with the render thread)
bool DekoBackend::DeliverLate(uint32_t data) {
    std::lock_guard lock(late_m_);
    auto it = late_.find(data);
    if (it == late_.end()) return false;
    Late& l = it->second;
    uint64_t done = done_through_.load();
    int best = -1;
    for (int i = 0; i < int(kFrames + 1); i++)
        if (l.buf[i] && l.frame[i] && l.frame[i] - 1 < done && (best < 0 || l.frame[i] > l.frame[best])) best = i;
    if (best < 0) return false;
    if (l.frame[best] != l.delivered) {
        armDCacheFlush(l.buf[best].cpu, l.gw * l.gh * 4);
        uint32_t pitch = GuestPitch(l.gw);
        uint8_t* guest = static_cast<uint8_t*>(kernel::HostPtr(data));
        for (uint32_t y = 0; y < l.gh; y++) std::memcpy(guest + size_t(y) * pitch, l.buf[best].cpu + size_t(y) * l.gw * 4, l.gw * 4);
        l.delivered = l.frame[best];
    }
    // the signature of what guest memory holds now, taken here on the title's thread before it writes more; RecordLate
    // gives it to the target (computed there, on the render thread, it raced the title's writes)
    l.delivered_sig = MemSig(data, GuestPitch(l.gw) * l.gh);
    l.sig_ready = true;
    return true;
}

// a copy for a later lock, in order with the draws, into a slot no frame in flight writes
void DekoBackend::RecordLate(uint32_t data) {
    auto it = targets_.find(TargetMapKey(data, false));
    if (it == targets_.end() || TargetStale(data)) return;
    Target& t = it->second;
    LOG_FIRST(8, "deko3d: late read back of %08X (%ux%u)", data, t.gw, t.gh);
    t.read.clear();
    std::lock_guard lock(late_m_);
    Late& l = late_[data];
    // what DeliverLate wrote is no CPU write to upload back (a Sync instead set t.sig itself)
    if (l.sig_ready && l.gw == t.gw && l.gh == t.gh) t.sig = l.delivered_sig;
    l.sig_ready = false;
    if (l.gw != t.gw || l.gh != t.gh) {
        for (Mem& m : l.buf)
            if (m) Cur().read_garbage.push_back(m), m = Mem{};
        l = Late{};
        l.gw = t.gw;
        l.gh = t.gh;
    }
    uint64_t done = done_through_.load();
    uint32_t slot = l.next;
    if (l.frame[slot] && l.frame[slot] - 1 >= done) return;
    if (!l.buf[slot] && !read_heap_.Alloc(t.gw * t.gh * 4, 256, l.buf[slot])) return;
    if (!ReadTargetInto(t, l.buf[slot])) return;
    l.frame[slot] = frame_ + 1;  // done once present frame_ is
    l.next = (slot + 1) % (kFrames + 1);
}

// --- present ---

void DekoBackend::WaitFrame(uint64_t n) {
    DkFence fence;
    {
        std::lock_guard lock(present_m_);
        uint32_t i = uint32_t(n % std::size(present_n_));
        // not presented yet, or so long ago that its slot holds a later present: nothing to wait for
        if (present_n_[i] != n + 1) return;
        fence = present_fence_[i];
    }
    auto t = Clock::now();
    dkFenceWait(&fence, -1);
    wait_ns_ += uint64_t(Ms(t) * 1e6);
}

bool DekoBackend::FrameDone(uint64_t n) {
    if (n < done_through_.load()) return true;
    DkFence fence;
    {
        std::lock_guard lock(present_m_);
        uint32_t i = uint32_t(n % std::size(present_n_));
        if (present_n_[i] > n + 1) return true;   // four presents later: the title waited for it long ago
        if (present_n_[i] != n + 1) return false;  // not presented yet
        fence = present_fence_[i];
    }
    return dkFenceWait(&fence, 0) == DkResult_Success;
}

// the front buffer as a TGA, top down
void DekoBackend::Screenshot(const Surface& front) {
    Target* t = FindTarget(front, false);
    if (!t) return;
    WriteTargetTga(*t, "");
    // diagnostics: every colour target too, shot_N_<data>.tga, the front buffer's own data named
    if (diag_) {
        std::vector<Target*> all;
        for (auto& [key, other] : targets_)
            if (!other.depth && other.gw >= 64) all.push_back(&other);
        LOGI("deko3d: shot front %08X", t->data);
        for (Target* o : all) {
            char suffix[16];
            std::snprintf(suffix, sizeof(suffix), "_%08X", o->data);
            WriteTargetTga(*o, suffix);
        }
    }
}

void DekoBackend::WriteTargetTga(Target& tg, const char* suffix) {
    Target* t = &tg;
    std::vector<uint8_t> px;
    if (!ReadTarget(*t, px)) return;
    char name[96];
    std::snprintf(name, sizeof(name), "sdmc:/switch/crimsonskies/shot_%05llu%s.tga", (unsigned long long)frame_, suffix);
    FILE* f = std::fopen(name, "wb");
    if (!f) return;
    uint8_t hd[18] = {0, 0, 2};
    hd[12] = uint8_t(t->gw), hd[13] = uint8_t(t->gw >> 8), hd[14] = uint8_t(t->gh), hd[15] = uint8_t(t->gh >> 8);
    hd[16] = 32;
    hd[17] = 0x28;  // 8 alpha bits, top left origin
    for (size_t i = 3; i < px.size(); i += 4) px[i] = 255;
    std::fwrite(hd, 1, sizeof(hd), f);
    std::fwrite(px.data(), 1, px.size(), f);
    std::fclose(f);
    LOGI("deko3d: screenshot %s", name);
}

void DekoBackend::Present(const Surface& front) {
    auto t0 = Clock::now();
    Target* t = EnsureTarget(front, false);
    if (t && LatchCpuWrite(*t)) UploadTarget(*t, front);

    // shots of the title's front buffer (shot_N.tga) and of the display picture (shot_N_display.tga):
    // sdmc:/switch/crimsonskies/snap asks for one of each (removed after), sdmc:/switch/crimsonskies/shots holding N for a front
    // buffer shot every N frames and a display shot every 4N
    bool shot = shot_every_ && frame_ % shot_every_ == 0 && frame_;
    bool shot_out = shot && frame_ % (shot_every_ * 4) == 0;
    if (!poll_thread_.joinable()) poll_thread_ = std::thread([this] { PollLoop(); });
    if (snap_req_.exchange(false)) shot = shot_out = true;
    // settings.toml's picture options changed: applied now
    if (quality_req_.exchange(false)) {
        {
            std::lock_guard<std::mutex> lock(poll_lock_);
            platform::GetQuality() = polled_quality_;
        }
        ApplyQuality();
    }
    if (shot && t) Screenshot(front);

    // the docked display is 1080p, handheld 720p
    bool docked = appletGetOperationMode() == AppletOperationMode_Console;
    uint32_t want_w = docked ? 1920 : 1280, want_h = docked ? 1080 : 720;
    if (want_w != disp_w_) {
        Submit(true);
        dkQueueWaitIdle(queue_);
        DestroySwapchain();
        CreateSwapchain(want_w, want_h);
        load_calm_ = load_hot_ = 0;
        load_scale_ = 1.0f;
        LOGI("deko3d: display %ux%u", want_w, want_h);
    }

    if (ramp_dirty_) {
        ramp_dirty_ = false;
        uint8_t px[256 * 4];
        bool identity = true;
        const double exponent = platform::GetQuality().display_gamma;
        const auto gamma = [exponent](uint8_t value) {
            return uint8_t(std::lround(255.0 * std::pow(value / 255.0, exponent)));
        };
        for (int i = 0; i < 256; i++) {
            px[i * 4] = gamma(ramp_[512 + i]);  // BGRA
            px[i * 4 + 1] = gamma(ramp_[256 + i]);
            px[i * 4 + 2] = gamma(ramp_[i]);
            px[i * 4 + 3] = 255;
            identity &= px[i * 4] == i && px[i * 4 + 1] == i && px[i * 4 + 2] == i;
        }
        gamma_ = !identity;
        LOG_FIRST(8, "deko3d: gamma ramp %s (red at 64, 128, 192: %u %u %u)", identity ? "identity" : "set", ramp_[64], ramp_[128], ramp_[192]);
        UploadPixels(lut_, 0, 0, px, sizeof(px), 256, 1, 1, sizeof(px), 1);
    }

    if (ssao_rt_) SceneEnd();  // a frame without 2D after its scene
    Img* src = t ? &t->img : nullptr;
    uint32_t src_w = t ? AW(*t) : 0, src_h = t ? AH(*t) : 0;

    // flush recorded scene/HUD work to the GPU before waiting on the swapchain image
    if (list_work_) {
        Submit(false);
        list_work_ = false;
    }
    int slot_img = -1;
    DkFence acquire{};
    dkSwapchainAcquireImage(swap_, &slot_img, &acquire);
    dkQueueWaitFence(queue_, &acquire);
    Img& out = swap_img_[slot_img];
    // black bars, then the picture at 4:3 (16:9 when the console reports a widescreen display), as large as fits
    DkImageView ov;
    dkImageViewDefaults(&ov, &out.image);
    const DkImageView* colors[1] = {&ov};
    dkCmdBufBindRenderTargets(cmd_, colors, 1, nullptr);
    Mark(1);  // the present pass
    bound_rt_ = bound_ds_ = nullptr;
    DkScissor full{0, 0, disp_w_, disp_h_};
    dkCmdBufSetScissors(cmd_, 0, &full, 1);
    const bool movie = movie_target_ && t && t->data == movie_target_;
    const float aspect = movie ? movie_aspect_ : app::PresentAspect();
    float vw = std::min(float(disp_w_), disp_h_ * aspect), vh = vw / aspect;
    // bars only when the picture leaves some: a full display is all written by the blit
    if (!t || uint32_t(vw) < disp_w_ || uint32_t(vh) < disp_h_) dkCmdBufClearColorFloat(cmd_, 0, DkColorMask_RGBA, 0, 0, 0, 1);
    if (t) {
        uint32_t x = uint32_t((disp_w_ - vw) / 2), y = uint32_t((disp_h_ - vh) / 2);
        // always use the present pass (CAS sharpening + gamma LUT) when compiled
        if (present_vs_ && present_ps_) {
            PresentPass(*src, src_w, src_h, x, y, uint32_t(vw), uint32_t(vh));
        } else {
            // the 2D engine reads the picture after the 3D engine finished it and cleared the bars
            Barrier();
            HazardsDone(*src, Access::CopyRead);
            DkImageView sv;
            ImageView(*src, sv);
            DkImageRect sr{0, 0, 0, src_w, src_h, 1}, dr{x, y, 0, uint32_t(vw), uint32_t(vh), 1};
            dkCmdBufBlitImage(cmd_, &sv, &sr, &ov, &dr, DkBlitFlag_FilterLinear, 0);
        }
    }
    Slot& slot = Cur();
    Mem out_mem;
    if (shot_out && read_heap_.Alloc(disp_w_ * disp_h_ * 4, 256, out_mem)) {
        // the finished picture, bars included, as the display gets it (the heap's dirty lines out first, as in
        // ReadTargetInto)
        armDCacheFlush(out_mem.cpu, size_t(disp_w_) * disp_h_ * 4);
        Barrier();
        DkImageRect r{0, 0, 0, disp_w_, disp_h_, 1};
        DkCopyBuf cb{out_mem.gpu, 0, 0};
        dkCmdBufCopyImageToBuffer(cmd_, &ov, &r, &cb, 0);
    }
    if (slot.spans % 2 == 1) SpanTimestamp();
    DkCmdList list = dkCmdBufFinishList(cmd_);
    dkQueueSubmitCommands(queue_, list);
    unsubmitted_draws_ = 0;
    dkQueueSignalFence(queue_, &slot.fence, true);
    slot.pending = true;
    {
        std::lock_guard lock(present_m_);
        present_fence_[frame_ % 4] = slot.fence;
        present_n_[frame_ % 4] = frame_ + 1;
    }
    dkQueuePresentImage(queue_, swap_, slot_img);
    if (out_mem) {
        dkFenceWait(&slot.fence, -1);
        armDCacheFlush(out_mem.cpu, disp_w_ * disp_h_ * 4);
        char name[96];
        std::snprintf(name, sizeof(name), "sdmc:/switch/crimsonskies/shot_%05llu_display.tga", (unsigned long long)frame_);
        if (FILE* f = std::fopen(name, "wb")) {
            uint8_t hd[18] = {0, 0, 2};
            hd[12] = uint8_t(disp_w_), hd[13] = uint8_t(disp_w_ >> 8), hd[14] = uint8_t(disp_h_), hd[15] = uint8_t(disp_h_ >> 8);
            hd[16] = 32;
            hd[17] = 0x28;
            std::fwrite(hd, 1, sizeof(hd), f);
            // RGBA rows to TGA's BGRA
            std::vector<uint8_t> row(disp_w_ * 4);
            for (uint32_t y = 0; y < disp_h_; y++) {
                const uint8_t* p = out_mem.cpu + size_t(y) * disp_w_ * 4;
                for (uint32_t x = 0; x < disp_w_; x++)
                    row[x * 4] = p[x * 4 + 2], row[x * 4 + 1] = p[x * 4 + 1], row[x * 4 + 2] = p[x * 4], row[x * 4 + 3] = 255;
                std::fwrite(row.data(), 1, row.size(), f);
            }
            std::fclose(f);
        }
        read_heap_.Free(out_mem);
    }
    frame_++;
    auto now = Clock::now();
    scaled_frames_ += load_scale_ < 1.0f;
    intervals_.push_back(float(std::chrono::duration<double, std::milli>(now - last_present_t_).count()));
    last_present_t_ = now;
    perf_.present += Ms(t0);
    LogPerf();
    BeginFrame();
    ReleaseOldTextures();
}

// the front buffer drawn over the display rect through the gamma lookup; the display image is bound
// the GPU's time for a finished frame (two frames back) steers the next frame's scale: down in steps when it nears the
// refresh, back up slowly once it stays well under. Pixels go with the square: 0.85 draws 72%, 0.7 49%
void DekoBackend::SteerLoad(double gpu_ms) {
    const bool handheld = disp_h_ == 720;
    if (handheld && handheld_scale_ == HandheldScale::Fixed) return;
    const bool adaptive = handheld && handheld_scale_ == HandheldScale::Adaptive;
    const double kHigh = adaptive ? 15.0 : 13.8, kUp = 12.2;
    const float kMin = adaptive ? 0.85f : 0.7f;
    if (gpu_ms > kHigh) {
        // Ignore an isolated spike. Wait for a fresh pair of high samples after each step.
        load_calm_ = 0;
        if (adaptive && ++load_hot_ < 2) return;
        load_hot_ = 0;
        // The default responds to a 20 ms frame at full scale by dropping to about 80%.
        float want = load_scale_ * float(std::sqrt(kHigh / gpu_ms) * 0.97);
        load_scale_ = std::max(kMin, std::min(load_scale_ - 0.03f, want));
    } else {
        load_hot_ = 0;
        if (load_scale_ >= 1.0f) return;
        // up a step only when the frame at it would still be under kUp (all the time taken as pixels: on the safe side)
        const float up = std::min(1.0f, load_scale_ + 0.05f);
        if (gpu_ms * (up * up) / (load_scale_ * load_scale_) < kUp) {
            if (++load_calm_ >= 20) load_scale_ = up, load_calm_ = 0;
        } else {
            load_calm_ = 0;
        }
    }
    load_min_ = std::min(load_min_, load_scale_);
}

void DekoBackend::PollLoop() {
    while (!poll_stop_.load()) {
        for (int i = 0; i < 10 && !poll_stop_.load(); i++) svcSleepThread(100'000'000);
        if (poll_stop_.load()) break;
        if (FILE* f = std::fopen("sdmc:/switch/crimsonskies/snap", "r")) {
            std::fclose(f);
            std::remove("sdmc:/switch/crimsonskies/snap");
            snap_req_.store(true);
        }
        platform::Quality q;
        if (platform::ReloadQuality(q)) {
            std::lock_guard<std::mutex> lock(poll_lock_);
            polled_quality_ = q;
            quality_req_.store(true);
        }
    }
}

void DekoBackend::ShutdownForExit() {
    // clean_exit.cpp paused the poll thread with the others before this (g_closing keeps it out of the services):
    // no join, it would wait for a paused thread
    poll_stop_.store(true);
    if (queue_) {
        dkQueueWaitIdle(queue_);
        if (swap_) dkSwapchainDestroy(swap_);
        swap_ = nullptr;
        dkQueueDestroy(queue_);
        queue_ = nullptr;
    }
    // every memory block, newest first, before the device
    std::vector<DkMemBlock> blocks;
    {
        std::lock_guard<std::mutex> lock(g_blocks_lock);
        blocks.swap(g_blocks);
    }
    for (auto b = blocks.rbegin(); b != blocks.rend(); ++b) dkMemBlockDestroy(*b);
    if (dev_) dkDeviceDestroy(dev_);
    dev_ = nullptr;
}

void DekoBackend::SmaaInit() {
    Smaa& m = smaa_;
    if (m.ready) {
        // on again: the present pass's lookup the identity if the title's ramp is (the lookup kept an older one)
        if (!m.ok && !gamma_) {
            uint8_t px[256 * 4];
            for (int i = 0; i < 256; i++) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = uint8_t(i), px[i * 4 + 3] = 255;
            UploadPixels(lut_, 0, 0, px, sizeof(px), 256, 1, 1, sizeof(px), 1);
        }
        m.ok = true;
        return;
    }
    if (!CreateImage(m.area, DkImageType_2D, DkImageFormat_RG8_Unorm, AREATEX_WIDTH, AREATEX_HEIGHT, 1, 1, 0) ||
        !CreateImage(m.search, DkImageType_2D, DkImageFormat_R8_Unorm, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1, 1, 0) ||
        !upload_heap_.Alloc(256, DK_UNIFORM_BUF_ALIGNMENT, m.ubo)) {
        LOGW("deko3d: SMAA off, no memory for its tables");
        return;
    }
    UploadPixels(m.area, 0, 0, areaTexBytes, AREATEX_PITCH, AREATEX_WIDTH, AREATEX_HEIGHT, 1, AREATEX_PITCH, AREATEX_HEIGHT);
    UploadPixels(m.search, 0, 0, searchTexBytes, SEARCHTEX_PITCH, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, 1, SEARCHTEX_PITCH, SEARCHTEX_HEIGHT);
    for (int p = 0; p < 3; p++) {
        m.vs[p] = shaders_.Get(ShaderCache::kVertex, SmaaGlsl(p, true));
        m.ps[p] = shaders_.Get(ShaderCache::kFragment, SmaaGlsl(p, false));
        if (!m.vs[p] || !m.ps[p]) {
            LOGW("deko3d: SMAA off, its pass %d did not compile", p);
            return;
        }
    }
    // the present pass's lookup as an identity ramp until a title sets one: SMAA's output always goes through it
    uint8_t px[256 * 4];
    for (int i = 0; i < 256; i++) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = uint8_t(i), px[i * 4 + 3] = 255;
    if (!gamma_) UploadPixels(lut_, 0, 0, px, sizeof(px), 256, 1, 1, sizeof(px), 1);
    m.ready = m.ok = true;
    LOGI("deko3d: SMAA 1x on");
}

void DekoBackend::PostPass(const DkShader* vs, const DkShader* ps, Img& dst, uint32_t vw, uint32_t vh,
                           std::initializer_list<std::pair<Img*, bool>> inputs, bool clear, bool multiply, const float* c,
                           uint32_t n, const Mem& ubo, Img* stencil, int stencil_mode) {
    ++draw_epoch_;  // the pass overwrites shaders, textures, targets and pipeline state: the title's next draw binds all again
    for (auto& [img, linear] : inputs) Hazard(*img, Access::Sample);
    Hazard(dst, Access::Render);
    if (stencil) Hazard(*stencil, Access::Render);
    DkImageView dv, mv;
    ImageView(dst, dv);
    if (stencil) ImageView(*stencil, mv);
    const DkImageView* colors[1] = {&dv};
    dkCmdBufBindRenderTargets(cmd_, colors, 1, stencil ? &mv : nullptr);
    bound_rt_ = bound_ds_ = nullptr;
    DkScissor sc{0, 0, vw, vh};
    dkCmdBufSetScissors(cmd_, 0, &sc, 1);
    if (clear) dkCmdBufClearColorFloat(cmd_, 0, DkColorMask_RGBA, 0, 0, 0, 0);
    if (stencil && stencil_mode == 2) dkCmdBufClearDepthStencil(cmd_, false, 1.0f, 0xFF, 0);
    const DkShader* shaders[2] = {vs, ps};
    dkCmdBufBindShaders(cmd_, DkStageFlag_Vertex | DkStageFlag_Fragment, shaders, 2);
    DkResHandle handles[4];
    uint32_t k = 0;
    for (auto& [img, linear] : inputs) {
        DkSampler sm;
        dkSamplerDefaults(&sm);
        if (linear) sm.minFilter = sm.magFilter = DkFilter_Linear;
        sm.wrapMode[0] = sm.wrapMode[1] = sm.wrapMode[2] = DkWrapMode_ClampToEdge;
        handles[k++] = dkMakeTextureHandle(img->desc, SamplerSlot(sm));
    }
    if (descs_dirty_) {
        dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Descriptors);
        descs_dirty_ = false;
    }
    dkCmdBufBindTextures(cmd_, DkStage_Fragment, 0, handles, k);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    if (multiply) {
        dkColorStateSetBlendEnable(&cs, 0, true);
        DkBlendState bs;
        dkBlendStateDefaults(&bs);
        bs.srcColorBlendFactor = DkBlendFactor_DstColor;
        bs.dstColorBlendFactor = DkBlendFactor_Zero;
        bs.srcAlphaBlendFactor = DkBlendFactor_Zero;
        bs.dstAlphaBlendFactor = DkBlendFactor_One;
        dkCmdBufBindBlendStates(cmd_, 0, &bs, 1);
    }
    dkCmdBufBindColorState(cmd_, &cs);
    DkColorWriteState ws;
    dkColorWriteStateDefaults(&ws);
    dkCmdBufBindColorWriteState(cmd_, &ws);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = false;
    if (stencil && stencil_mode) {
        ds.stencilTestEnable = true;
        ds.stencilFrontFailOp = ds.stencilBackFailOp = DkStencilOp_Keep;
        ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = DkStencilOp_Keep;
        ds.stencilFrontPassOp = ds.stencilBackPassOp = stencil_mode == 2 ? DkStencilOp_Replace : DkStencilOp_Keep;
        ds.stencilFrontCompareOp = ds.stencilBackCompareOp = stencil_mode == 2 ? DkCompareOp_Always : DkCompareOp_Equal;
        // write mask, reference, compare mask
        if (stencil_mode == 1) dkCmdBufSetStencil(cmd_, DkFace_FrontAndBack, 0, 0, 0x80);
        else dkCmdBufSetStencil(cmd_, DkFace_FrontAndBack, 0xFF, 1, 0xFF);
    }
    dkCmdBufBindDepthStencilState(cmd_, &ds);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd_, &rs);
    dkCmdBufPushConstants(cmd_, ubo.gpu, ubo.size, 0, n * 4, c);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 2, ubo.gpu, ubo.size);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Fragment, 2, ubo.gpu, ubo.size);
    dkCmdBufBindVtxAttribState(cmd_, nullptr, 0);
    dkCmdBufBindVtxBufferState(cmd_, nullptr, 0);
    // over the drawn part: the triangle's uv runs to part there, a pixel's uv its own position in the image
    DkViewport vp{0, 0, float(vw), float(vh), 0, 1};
    dkCmdBufSetViewports(cmd_, 0, &vp, 1);
    dkCmdBufDraw(cmd_, DkPrimitive_Triangles, 3, 1, 0, 0);
    HazardsDone(dst, Access::Render);
    list_work_ = true;
}

void DekoBackend::SsaoInit() {
    Ssao& m = ssao_;
    if (m.ready) {
        m.ok = true;
        return;
    }
    if (!upload_heap_.Alloc(256, DK_UNIFORM_BUF_ALIGNMENT, m.ubo)) return;
    m.vs = shaders_.Get(ShaderCache::kVertex, kPostVs);
    const char* bodies[4] = {kSsaoDepthPs, kSsaoPs, kSsaoBlurPs, kSsaoApplyPs};
    for (int i = 0; i < 4; i++) m.ps[i] = shaders_.Get(ShaderCache::kFragment, std::string(kPostCommon) + bodies[i]);
    if (!m.vs || !m.ps[0] || !m.ps[1] || !m.ps[2] || !m.ps[3]) {
        LOGW("deko3d: SSAO off, its passes did not compile");
        return;
    }
    m.ready = m.ok = true;
    LOGI("deko3d: SSAO on");
}

void DekoBackend::ApplyQuality() {
    const platform::Quality& q = platform::GetQuality();
    ramp_dirty_ = true;  // display_gamma
    if (handheld_scale_ != q.handheld) {
        handheld_scale_ = q.handheld;
        LOGI("quality: handheld_drs %d", int(handheld_scale_));
        if (disp_h_ == 720) {
            load_scale_ = 1.0f;
            load_calm_ = load_hot_ = 0;
        }
    }
    platform::SetPictureControls(q);
    light_barriers_ = q.light_barriers;
    aniso_ = q.aniso;
    if (q.smaa) SmaaInit();
    else smaa_.ok = false;
    if (q.ssao) SsaoInit();
    else ssao_.ok = false;
    ssao_rt_ = ssao_ds_ = 0;
    const bool soft = q.shadow_soft && q.shadow_scale > 1;
    if (soft != dk::g_soft_shadows) {
        dk::g_soft_shadows = soft;
        pshaders_.clear();
        pwait_.clear();
        last_ps_ = nullptr;
        last_ps_key_ = 0;
    }
    // shadow maps at another scale: made again on their next draw
    bound_rt_ = bound_ds_ = nullptr;
    for (auto it = targets_.begin(); it != targets_.end();) {
        const Target& t = it->second;
        const bool shadow = t.depth && t.gw == t.gh && t.gw <= 512 && !(t.gw & (t.gw - 1)) && t.gw != guest_w_;
        if (shadow && t.img.w != t.gw * q.shadow_scale) {
            auto next = std::next(it);
            ReleaseTarget(it);
            it = next;
        } else {
            ++it;
        }
    }
    LOGI("quality: smaa %d ssao %d shadow_scale %u soft %d anisotropic %u light_barriers %d", int(smaa_.ok), int(ssao_.ok), q.shadow_scale,
         int(soft), q.aniso, int(q.light_barriers));
}

void DekoBackend::SceneEnd() {
    auto ri = targets_.find(ssao_rt_), di = targets_.find(ssao_ds_);
    ssao_rt_ = ssao_ds_ = 0;
    ssao_frame_ = frame_;
    if (ri == targets_.end() || di == targets_.end()) return;
    Target& rt = ri->second;
    if (ssao_.ok) SsaoRun(rt, di->second);
    if (smaa_.ok) {
        if (Img* out = SmaaRun(rt)) {
            // the smoothed scene becomes the target's image (the same size, format and flags), the old one SMAA's
            // next output: no copy back
            std::swap(rt.img, *out);
            bound_rt_ = bound_ds_ = nullptr;
            ++rt.version;
            list_work_ = true;
        }
    }
    if (load_scale_ < 1.0f) SceneFull(rt);
}

// the scene drawn over the lowered part, stretched over the whole image by the 2D engine and swapped in (as SMAA's
// output is): the HUD drawn next is at full size whatever the scale, and the present takes the whole image
void DekoBackend::SceneFull(Target& t) {
    const uint32_t aw = AW(t), ah = AH(t);
    if (aw == t.img.w && ah == t.img.h) return;
    if (!t.full || !t.full->live() || t.full->w != t.img.w || t.full->h != t.img.h || t.full->fmt != t.img.fmt) {
        if (!t.full) t.full = std::make_unique<Img>();
        else FreeImage(*t.full);
        if (!CreateImage(*t.full, DkImageType_2D, t.img.fmt, t.img.w, t.img.h, 1, 1,
                         kRenderFlags)) {
            t.full.reset();
            return;
        }
    }
    Hazard(t.img, Access::CopyRead);
    Hazard(*t.full, Access::CopyWrite);
    DkImageView sv, dv;
    ImageView(t.img, sv);
    ImageView(*t.full, dv);
    DkImageRect sr{0, 0, 0, aw, ah, 1}, dr{0, 0, 0, t.img.w, t.img.h, 1};
    dkCmdBufBlitImage(cmd_, &sv, &sr, &dv, &dr, DkBlitFlag_FilterLinear, 0);
    std::swap(t.img, *t.full);
    t.aw = t.img.w;
    t.ah = t.img.h;
    scene_full_ = true;
    bound_rt_ = bound_ds_ = nullptr;
    ++t.version;
    list_work_ = true;
}

// this frame's scene darkened by its ambient occlusion: half size occlusion and blur, then multiplied in
void DekoBackend::SsaoRun(Target& rt, Target& ds) {
    Ssao& m = ssao_;
    if (ds.img.w != rt.img.w || ds.img.h != rt.img.h) return;
    const uint32_t w = std::max(1u, rt.img.w / 2), h = std::max(1u, rt.img.h / 2);
    if (!m.ao.live() || m.ao.w != w || m.ao.h != h) {
        FreeImage(m.lin);
        FreeImage(m.ao);
        FreeImage(m.blur);
        if (!CreateImage(m.lin, DkImageType_2D, DkImageFormat_R32_Float, w, h, 1, 1, kRenderFlags) ||
            !CreateImage(m.ao, DkImageType_2D, DkImageFormat_RG16_Float, w, h, 1, 1, kRenderFlags) ||
            !CreateImage(m.blur, DkImageType_2D, DkImageFormat_RG16_Float, w, h, 1, 1, kRenderFlags)) {
            LOGW("deko3d: SSAO off, no memory for %ux%u", w, h);
            m.ok = false;
            return;
        }
    }
    const uint32_t aw = AW(rt), ah = AH(rt);
    // the view: 16:9 on screen, a vertical field of view of about 60 degrees (tan 30 = 0.58); the radius in full size
    // pixels at 1280x720, the strength, the sky's z
    const float tan_y = 0.58f, aspect = app::PresentAspect();
    const float r = 24.0f * float(rt.img.h) / 720.0f;
    float c[12] = {float(aw) / float(rt.img.w), float(ah) / float(rt.img.h), 0, 0,
                   1.0f / float(rt.img.w), 1.0f / float(rt.img.h), aspect * tan_y, tan_y,
                   r, 1.0f, 0, 0.99999f};
    const uint32_t hw = (aw + 1) / 2, hh = (ah + 1) / 2;
    PostPass(m.vs, m.ps[0], m.lin, hw, hh, {{&ds.img, false}}, false, false, c, 12, m.ubo);
    PostPass(m.vs, m.ps[1], m.ao, hw, hh, {{&m.lin, false}}, false, false, c, 12, m.ubo);
    c[10] = 1;  // across
    PostPass(m.vs, m.ps[2], m.blur, hw, hh, {{&m.ao, false}}, false, false, c, 12, m.ubo);
    c[10] = 0;  // down
    PostPass(m.vs, m.ps[2], m.ao, hw, hh, {{&m.blur, false}}, false, false, c, 12, m.ubo);
    // over the scene where its depth is not the sky (the depth bounds test, before any shading) and the mask is clear
    dkCmdBufSetDepthBounds(cmd_, true, 0.0f, c[11]);
    PostPass(m.vs, m.ps[3], rt.img, aw, ah, {{&m.ao, true}}, false, true, c, 12, m.ubo, &ds.img, 1);
    dkCmdBufSetDepthBounds(cmd_, false, 0.0f, 1.0f);
    ++rt.version;
}

// the picture through SMAA's three passes; its images follow the picture's size
Img* DekoBackend::SmaaRun(Target& t) {
    Smaa& m = smaa_;
    const uint32_t w = t.img.w, h = t.img.h;
    if (!m.out.live() || m.out.w != w || m.out.h != h) {
        FreeImage(m.edges);
        FreeImage(m.blend);
        FreeImage(m.out);
        FreeImage(m.stencil);
        // compressed like the targets (deko3d leaves it off for the 16 bit edges)
        if (!CreateImage(m.edges, DkImageType_2D, DkImageFormat_RG8_Unorm, w, h, 1, 1, kRenderFlags) ||
            !CreateImage(m.blend, DkImageType_2D, DkImageFormat_RGBA8_Unorm, w, h, 1, 1, kRenderFlags) ||
            !CreateImage(m.out, DkImageType_2D, DkImageFormat_BGRA8_Unorm, w, h, 1, 1, kRenderFlags) ||
            !CreateImage(m.stencil, DkImageType_2D, DkImageFormat_S8, w, h, 1, 1, DkImageFlags_UsageRender)) {
            LOGW("deko3d: SMAA off, no memory for %ux%u", w, h);
            m.ok = false;
            return nullptr;
        }
    }
    const uint32_t aw = AW(t), ah = AH(t);
    // the passes cover the part drawn, with the whole image's metrics
    float c[8] = {float(aw) / float(w), float(ah) / float(h), 0, 0, 1.0f / float(w), 1.0f / float(h), float(w), float(h)};
    // the edge pass marks its pixels in the stencil (it discards the others), the weight pass runs on those alone
    PostPass(m.vs[0], m.ps[0], m.edges, aw, ah, {{&t.img, false}}, true, false, c, 8, m.ubo, &m.stencil, 2);
    PostPass(m.vs[1], m.ps[1], m.blend, aw, ah, {{&m.edges, true}, {&m.area, true}, {&m.search, false}}, true, false, c, 8, m.ubo,
             &m.stencil, 3);
    PostPass(m.vs[2], m.ps[2], m.out, aw, ah, {{&t.img, true}, {&m.blend, true}}, false, false, c, 8, m.ubo);
    return &m.out;
}

void DekoBackend::PresentPass(Img& img, uint32_t aw, uint32_t ah, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    ++draw_epoch_;
    Hazard(img, Access::Sample);
    Hazard(lut_, Access::Sample);
    const DkShader* shaders[2] = {present_vs_, present_ps_};
    dkCmdBufBindShaders(cmd_, DkStageFlag_Vertex | DkStageFlag_Fragment, shaders, 2);
    DkSampler lin;
    dkSamplerDefaults(&lin);
    lin.minFilter = lin.magFilter = DkFilter_Linear;
    lin.wrapMode[0] = lin.wrapMode[1] = lin.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkSampler point;
    dkSamplerDefaults(&point);
    point.wrapMode[0] = point.wrapMode[1] = point.wrapMode[2] = DkWrapMode_ClampToEdge;
    DkResHandle handles[2] = {dkMakeTextureHandle(img.desc, SamplerSlot(lin)), dkMakeTextureHandle(lut_.desc, SamplerSlot(point))};
    if (descs_dirty_) {
        dkCmdBufBarrier(cmd_, DkBarrier_None, DkInvalidateFlags_Descriptors);
        descs_dirty_ = false;
    }
    dkCmdBufBindTextures(cmd_, DkStage_Fragment, 0, handles, 2);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cmd_, &cs);
    DkColorWriteState ws;
    dkColorWriteStateDefaults(&ws);
    dkCmdBufBindColorWriteState(cmd_, &ws);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmd_, &ds);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd_, &rs);
    const float part[4] = {float(aw) / float(img.w), float(ah) / float(img.h), 1.0f / float(img.w), 1.0f / float(img.h)};
    dkCmdBufPushConstants(cmd_, present_ubo_.gpu, present_ubo_.size, 0, sizeof(part), part);
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Vertex, 0, present_ubo_.gpu, present_ubo_.size);  // vertex slot 0 is the constants' again from BeginFrame
    dkCmdBufBindUniformBuffer(cmd_, DkStage_Fragment, 0, present_ubo_.gpu, present_ubo_.size);
    dkCmdBufBindVtxAttribState(cmd_, nullptr, 0);
    dkCmdBufBindVtxBufferState(cmd_, nullptr, 0);
    DkViewport vp{float(x), float(y), float(w), float(h), 0, 1};
    dkCmdBufSetViewports(cmd_, 0, &vp, 1);
    DkScissor sc{x, y, w, h};
    dkCmdBufSetScissors(cmd_, 0, &sc, 1);
    dkCmdBufDraw(cmd_, DkPrimitive_Triangles, 3, 1, 0, 0);
}

// textures unused for ten seconds go once there are many: levels stream theirs in and out
void DekoBackend::ReleaseOldTextures() {
    constexpr uint64_t kSweepEvery = 60, kIdleFrames = 600;
    constexpr size_t kTexturesKept = 2048;
    if (frame_ % kSweepEvery != 0 || textures_.size() <= kTexturesKept) return;
    bool erased = false;
    for (auto it = textures_.begin(); it != textures_.end();) {
        if (it->second.frame + kIdleFrames < frame_) {
            FreeImage(it->second.img);
            for (Img& a : it->second.alt) FreeImage(a);
            it = textures_.erase(it);
            erased = true;
        } else {
            ++it;
        }
    }
    if (erased) recent_tex_.fill({});
}

void DekoBackend::Mark(uint64_t label) {
    if (!diag_) return;
    Slot& slot = Cur();
    if (slot.marks.size() >= kMarks) return;
    // diagnostics: the earlier passes finished first, so each pass's time is its own work, not the previous pass's
    // tail still in the pipeline (unfenced, a small pass after the scene took the scene's last 3 ms)
    if (diag_) dkCmdBufBarrier(cmd_, DkBarrier_Full, 0);
    dkCmdBufReportCounter(cmd_, DkCounter_Timestamp, reports_mem_.gpu + MarkSlot(uint32_t(slot.marks.size())) * 16);
    slot.marks.push_back(label);
    slot.mark_draws.push_back(0);
}


void DekoBackend::CountDraw(const State& s, const Assembled& a, const PixelKey& pk, const Stage& st) {
    Census& c = census_;
    bool prog = pk.programmable != 0;
    (prog ? c.prog : c.ff)++;
    if (prog && (pk.final_abcd || pk.final_efg)) c.final_comb++;
    for (int i = 0; i < 4; i++) {
        uint32_t mode = prog ? (pk.tex_modes >> (i * 5)) & 0x1F : 0;
        if (prog) c.modes[mode]++;
        else if (pk.ff[i][0] > 1) c.ffops[pk.ff[i][0] & 31]++;
        bool used = prog ? mode != 0 : pk.ff[i][0] > 1;
        if (!st.has[i]) continue;
        c.stage_tex[i]++;
        if (!used) c.stage_unused[i]++;
        const TextureDesc& d = st.desc[i];
        const FormatInfo& fi = Format(d.format);
        if (d.cube) c.cube++;
        if (d.depth > 1) c.vol++;
        if (d.format == 0x0B) c.p8++;
        if (fi.compressed) c.dxt++;
        if (d.linear) c.linear++;
        if (d.levels > 1) c.mipped++;
        if (d.levels > 1 && fi.compressed && ((d.width & 3) || (d.height & 3))) c.mips_dropped++;
        if (st.rt[i]) c.rt++;
        if (st.info[i].shadow) c.shadow++;
        if (st.wide[i] > 0 || st.shrunk[i]) c.wide++;
        // a sampler of a kind the stage's texture is not (a cube read as 2D, ...)
        if (prog && used && st.img[i] && pk.tex[i].kind != TextureKind(d) && !st.rt[i]) c.dummy_kind_mismatch++;
        const auto& t = s.tss[size_t(i)];
        if (t[kTssMinFilter] == 3 || t[kTssMagFilter] == 3) c.aniso++;
        if (t[kTssMipLodBias]) {
            c.lodbias++;
            static uint32_t seen[8];
            for (uint32_t& v : seen) {
                if (v == t[kTssMipLodBias]) break;
                if (!v) {
                    v = t[kTssMipLodBias];
                    LOGI("census: stage %d lod bias %08X (%g), filters min %u mag %u mip %u, max mip level %u, format %02X %ux%u levels %u",
                         i, v, Bits(v), t[kTssMinFilter], t[kTssMagFilter], t[kTssMipFilter], t[kTssMaxMipLevel], d.format, d.width,
                         d.height, d.levels);
                    break;
                }
            }
        }
        if (d.format == 0x0B && !s.palettes[size_t(i)]) c.p8_nopal++;
        // the first few P8 stages: the palette and the combiners reading it
        static int p8_logged = 0;
        if (d.format == 0x0B && s.palettes[size_t(i)] && p8_logged < 3) {
            p8_logged++;
            uint32_t header = s.palettes[size_t(i)];
            const uint32_t* pal = static_cast<const uint32_t*>(kernel::HostPtr(mem::VirtualFromPhysical(kernel::R32(header + 4))));
            uint32_t colours = 256u >> (kernel::R32(header) >> 30), last = colours - 1;  // 256, 128, 64 or 32 entries
            LOGI("census: P8 stage %d %ux%u palette common %08X, %u colours: %08X %08X %08X %08X .. [%u] %08X [%u] %08X", i, d.width, d.height,
                 kernel::R32(header), colours, pal[0], pal[1], pal[2], pal[3], last / 2, pal[last / 2], last, pal[last]);
            LOGI("census: P8 draw combiners prog %u count %X modes %X final %08X %08X | in/out %08X/%08X %08X/%08X a %08X/%08X %08X/%08X",
                 pk.programmable, pk.count, pk.tex_modes, pk.final_abcd, pk.final_efg, pk.rgb_in[0], pk.rgb_out[0], pk.rgb_in[1], pk.rgb_out[1],
                 pk.a_in[0], pk.a_out[0], pk.a_in[1], pk.a_out[1]);
        }
    }
    if (Simple(s, kMAlphaTestEnable)) c.alphatest++;
    if (Simple(s, kMBlendEnable)) c.blend++;
    if (a.topology == Topology::Points) c.points++;
    if (a.topology == Topology::Lines) c.lines++;
    if (s.rs[kRsFogEnable]) c.fog++;
    if (s.rs[kRsSpecularEnable]) c.specular++;
    if (s.rs[kRsFillMode] == kFillWireframe) c.wire++;
}

void DekoBackend::LogCensus(double n) {
    Census& c = census_;
    auto f = [n](uint64_t v) { return double(v) / n; };
    LOGI("census: per frame dropped asm %.1f target %.1f shader %.1f vfmt %.1f | prog %.0f ff %.0f final %.0f | stage tex %.0f %.0f %.0f %.0f, "
         "unused %.0f %.0f %.0f %.0f | no desc %.1f, bad fmt %.1f (%X %X %X %X), decode fail %llu, kind mismatch %.1f",
         f(c.drop_asm), f(c.drop_target), f(c.drop_shader), f(c.drop_vfmt), f(c.prog), f(c.ff), f(c.final_comb), f(c.stage_tex[0]),
         f(c.stage_tex[1]), f(c.stage_tex[2]), f(c.stage_tex[3]), f(c.stage_unused[0]), f(c.stage_unused[1]), f(c.stage_unused[2]),
         f(c.stage_unused[3]), f(c.no_desc), f(c.bad_fmt), c.bad_formats[0] ? c.bad_formats[0] - 1 : 0,
         c.bad_formats[1] ? c.bad_formats[1] - 1 : 0, c.bad_formats[2] ? c.bad_formats[2] - 1 : 0, c.bad_formats[3] ? c.bad_formats[3] - 1 : 0,
         (unsigned long long)c.decode_fail, f(c.dummy_kind_mismatch));
    char modes[256] = "", ffops[256] = "";
    size_t m = 0, o = 0;
    for (int i = 0; i < 32; i++) {
        if (c.modes[i] && m < sizeof(modes) - 16) m += std::snprintf(modes + m, sizeof(modes) - m, " %X:%.0f", i, f(c.modes[i]));
        if (c.ffops[i] && o < sizeof(ffops) - 16) o += std::snprintf(ffops + o, sizeof(ffops) - o, " %d:%.0f", i, f(c.ffops[i]));
    }
    LOGI("census: feedback copies %.1f per frame, %.1f MB", f(c.fb_copies), c.fb_mb / n);
    LOGI("census: tex modes%s | ff ops%s | cube %.1f vol %.1f p8 %.1f dxt %.0f linear %.0f mipped %.0f (mips dropped %.1f) rt %.1f "
         "shadow %.1f wide %.1f p8 without palette %.1f | aniso %.0f lodbias %.0f | alphatest %.0f blend %.0f fog %.0f specular %.0f points %.1f lines %.1f wire %.1f",
         modes, ffops, f(c.cube), f(c.vol), f(c.p8), f(c.dxt), f(c.linear), f(c.mipped), f(c.mips_dropped), f(c.rt), f(c.shadow),
         f(c.wide), f(c.p8_nopal), f(c.aniso), f(c.lodbias), f(c.alphatest), f(c.blend), f(c.fog), f(c.specular), f(c.points), f(c.lines), f(c.wire));
    census_ = Census{};
}

void DekoBackend::LogPerf() {
    double el = Ms(perf_t_);
    if (el < 2000.0) return;
    static uint64_t last_frame = 0;
    double n = double(frame_ - last_frame);
    last_frame = frame_;
    if (n <= 0) return;
    double title_wait = wait_ns_.exchange(0) / 1e6 / n;
    char parts[96] = "";
    if (diag_)
        std::snprintf(parts, sizeof(parts), " (assemble %.2f textures %.2f constants %.2f geometry %.2f)", perf_.assemble / n,
                      perf_.bind / n, perf_.consts / n, perf_.geometry / n);
    LOGI("deko3d: %.1f fps | per frame: %.0f draws %.2f ms%s, "
         "present %.2f ms, gpu wait %.2f ms (title %.2f), %.1f syncs %.2f ms, %.1f tex uploads %.2f ms, %.2f MB upload | "
         "%llu shaders %.0f ms, %zu targets %zu textures",
         n * 1000.0 / el, perf_.draws / n, double(armTicksToNs(perf_.draw_ticks)) / 1e6 / n, parts, perf_.present / n, perf_.wait / n, title_wait, perf_.syncs / n, perf_.sync / n,
         perf_.texups / n, perf_.texup / n, perf_.upload / n / 1048576.0, (unsigned long long)perf_.compiles,
         perf_.compile, targets_.size(), textures_.size());
    // frame times (present to present) as percentiles, the GPU's time per frame, and the title's capture and wait
    if (!intervals_.empty()) {
        std::sort(intervals_.begin(), intervals_.end());
        auto pct = [&](double p) { return intervals_[std::min(intervals_.size() - 1, size_t(p * intervals_.size()))]; };
        size_t slow = size_t(intervals_.end() - std::upper_bound(intervals_.begin(), intervals_.end(), 17.5f));
        double capture = g_perf_capture_ns.exchange(0) / n / 1e6, rt_wait = g_perf_wait_ns.exchange(0) / n / 1e6;
        LOGI("deko3d: %ux%u frame ms p50 %.2f p90 %.2f p99 %.2f max %.2f, %zu of %zu over 17.5 | gpu %.2f ms | "
             "title busy %.2f ms (capture %.2f), waits render thread %.2f gpu %.2f | scale %.2f min %.2f | scaled %u gpu over budget %u peak %.2f",
             HostW(guest_w_), HostH(guest_h_), pct(0.5),
             pct(0.9), pct(0.99), intervals_.back(), slow, intervals_.size(), gpu_frames_ ? gpu_ms_ / gpu_frames_ : 0.0,
             el / n - rt_wait - title_wait, capture, rt_wait, title_wait, load_scale_, load_min_, scaled_frames_, gpu_over_, gpu_peak_);
        scaled_frames_ = gpu_over_ = 0;
        gpu_peak_ = 0;
        load_min_ = load_scale_;
        intervals_.clear();
    }
    if (diag_ && gpu_frames_) {
        std::vector<std::pair<double, uint64_t>> passes;
        for (auto& [label, ms] : pass_ms_) passes.push_back({ms / gpu_frames_, label});
        std::sort(passes.rbegin(), passes.rend());
        char line[512] = {};
        size_t o = 0;
        for (size_t i = 0; i < passes.size() && i < 10 && o < sizeof(line) - 48; i++) {
            uint64_t l = passes[i].second;
            if (l == 1) o += std::snprintf(line + o, sizeof(line) - o, " present %.2f", passes[i].first);
            else if (l == 2) o += std::snprintf(line + o, sizeof(line) - o, " feedback-copy %.2f", passes[i].first);
            else if (l == 3) o += std::snprintf(line + o, sizeof(line) - o, " fullscreen-draw %.2f", passes[i].first);
            else
                o += std::snprintf(line + o, sizeof(line) - o, " %ux%u%s%s%s %.2f", uint32_t(l >> 32), uint32_t(l >> 16) & 0xFFFF,
                                   l & 4 ? "*" : "", l & 2 ? "+z" : "", l & 8 ? "(z only)" : "", passes[i].first);
        }
        LOGI("deko3d: gpu ms per frame by target (* scaled):%s", line);
        LogCensus(n);
    } else {
        census_ = Census{};
    }
    pass_ms_.clear();
    gpu_ms_ = 0;
    gpu_frames_ = 0;
    perf_ = Perf{};
    perf_t_ = Clock::now();
}

}  // namespace

std::unique_ptr<Backend> CreateBackend() { return std::make_unique<DekoBackend>(); }
// the only renderer here, whatever the setting names
app::Renderer Renderer(app::Renderer setting) { return setting; }
std::unique_ptr<Backend> CreateRenderer(app::Renderer) { return CreateBackend(); }

// the process is leaving: the GPU idle and its objects gone before the applet tears the display down
void StopWorkers() {
    if (g_self) g_self->StopWorkers();
}

void ShutdownForExit() {
    if (g_self) g_self->ShutdownForExit();
}

}  // namespace gpu
