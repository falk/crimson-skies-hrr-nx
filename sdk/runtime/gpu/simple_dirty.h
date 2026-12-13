#pragma once
#include <array>
#include <atomic>
#include <cstdint>

// State::simple pieces the title wrote since the render thread was last sent them, a bit per 16 states (64 bytes), so
// the 8 KB of them is not compared every draw. Only a Direct3D layer that marks every write sets g_simple_tracked; a
// title's own copy that does not mark keeps the whole compare.
namespace gpu {

constexpr uint32_t kSimplePiece = 16;
inline std::array<uint64_t, 2> g_simple_dirty = {~0ull, ~0ull};
inline bool g_simple_tracked = false;

inline void MarkSimple(uint32_t index) {
    uint32_t piece = index / kSimplePiece;
    g_simple_dirty[piece / 64] |= 1ull << (piece % 64);
}

// State::vsc the same way, a bit per 4 registers (64 bytes), set by the same Direct3D layer (g_simple_tracked)
constexpr uint64_t kVscAll = (1ull << 48) - 1;
inline uint64_t g_vsc_dirty = kVscAll;

inline void MarkVsc(uint32_t reg, uint32_t count = 1) {
    for (uint32_t piece = reg / 4; piece <= (reg + count - 1) / 4 && piece < 48; piece++) g_vsc_dirty |= 1ull << piece;
}

// the render thread's side: the vsc pieces the state deltas it applied touched since the backend last uploaded the
// constants (render_thread.cpp sets them, a backend on that thread takes and clears them). g_vsc_applied_tracked once
// the render thread runs; without it a backend compares all 192 registers
inline uint64_t g_vsc_applied = kVscAll;
inline bool g_vsc_applied_tracked = false;

// FixedFunctionRanges in capture order. Bits 0..6 are the XDK's view, projection, texture 0..3, world 0.
constexpr uint32_t kFfMaterial = 1u << 7, kFfLight0 = 1u << 8, kFfControl = 1u << 16;
constexpr uint32_t kFfAll = (kFfControl << 1) - 1;
inline uint32_t g_ff_dirty = kFfAll;

// HLE-managed state outside SyncDeferred (complex rs[kRsComplexFirst..], tss[s][kTssBumpEnvMat00..], psc, viewport,
// scissors, index_buffer/index_data/base_vertex/vs_handle): set by the same Direct3D layer (g_simple_tracked)
inline uint16_t g_complex_rs_dirty = 0xFFFFu;  // 1 bit per 16 uint32_t (64 B) chunk of rs[kRsComplexFirst..kRsMax)
inline uint8_t g_tss_ext_dirty = 0xFu;  // bit per stage 0..3 for tss[s][kTssBumpEnvMat00..31]
inline uint8_t g_psc_dirty = 0x1Fu;     // 1 bit per 4 regs (64 B) chunk of psc[0..17]
constexpr uint8_t kMiscInput = 1;  // index_buffer, index_data, base_vertex, vs_handle: most draws change them
constexpr uint8_t kMiscView = 2;   // viewport, scissors
inline uint8_t g_misc_state_dirty = kMiscInput | kMiscView;
inline uint8_t g_deferred_dirty = 0x1Fu;  // bit 0: rs[92..135], bits 1..4: tss[0..3][0..21]
inline uint16_t g_streams_mask = 0;       // bitmask of non-null streams[0..15].vb

// the ring the Direct3D layer copies DrawVerticesUP's vertices into (0: not made yet): its memory is written again with
// no lock, so nothing about its contents may be remembered by address past the frame
constexpr uint32_t kUpRingBytes = 4u << 20;
inline std::atomic<uint32_t> g_up_ring_at{0};
inline bool InUpRing(uint32_t va) {
    const uint32_t at = g_up_ring_at.load(std::memory_order_relaxed);
    return at && va - at < kUpRingBytes;
}

inline void MarkAllSimple() {
    g_simple_dirty = {~0ull, ~0ull};
    g_vsc_dirty = kVscAll;
    g_ff_dirty = kFfAll;
    g_complex_rs_dirty = 0xFFFFu;
    g_tss_ext_dirty = 0xFu;
    g_psc_dirty = 0x1Fu;
    g_misc_state_dirty = kMiscInput | kMiscView;
    g_deferred_dirty = 0x1Fu;
}

}  // namespace gpu
