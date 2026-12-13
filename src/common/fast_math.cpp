// Native versions of the game's hottest math routines, for the Switch's CPU budget (the PC build runs them too).
//
// 0x21357C is the D3DX 4x4 matrix product (out = m1 * m2, stdcall, ret 0x0C, returns out): written in x87, it runs in
// the recompiled code on an x87 stack kept in memory, every fld, fmul and fxch a load and store. It was the busiest
// function of the game thread on the Switch Lite (4% of it in a mission, the most during explosions, when that thread
// had no time left in a 60 fps frame). Here the same products and sums in the same order, each rounded as the x87 code
// rounds it (x87_prec, the game's precision control), so the results are the same bits. The x87 code's three paths
// (out apart from both, out over m2, out over both) all compute
//   out[r][c] = (m1[r][2] * m2[2][c] + m1[r][0] * m2[0][c]) + (m1[r][1] * m2[1][c] + m1[r][3] * m2[3][c])
// reading each input row or column before writing over it; the product goes to a copy first, which covers them all.
// Its x87 stack top ends where it started (its pushes are never popped, sixteen of them: twice round the eight).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

#include "cpu/x86_context.h"
#include "cpu/x86_ops.h"

// r = m1 * m2, r apart from both
static inline void Multiply4x4(const X86Context& ctx, const float* m1, const float* m2, float* r) {
    if ((ctx.fcw & 0x300) == 0) {
#if defined(__aarch64__)
        const float32x4_t b0 = vld1q_f32(m2 + 0);
        const float32x4_t b1 = vld1q_f32(m2 + 4);
        const float32x4_t b2 = vld1q_f32(m2 + 8);
        const float32x4_t b3 = vld1q_f32(m2 + 12);
        for (int i = 0; i < 4; i++) {
            const float* row = m1 + i * 4;
            const float32x4_t p0 = vmulq_n_f32(b0, row[0]);
            const float32x4_t p1 = vmulq_n_f32(b1, row[1]);
            const float32x4_t p2 = vmulq_n_f32(b2, row[2]);
            const float32x4_t p3 = vmulq_n_f32(b3, row[3]);
            vst1q_f32(r + i * 4, vaddq_f32(vaddq_f32(p2, p0), vaddq_f32(p1, p3)));
        }
#else
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                const float p0 = m1[i * 4 + 0] * m2[0 * 4 + j];
                const float p1 = m1[i * 4 + 1] * m2[1 * 4 + j];
                const float p2 = m1[i * 4 + 2] * m2[2 * 4 + j];
                const float p3 = m1[i * 4 + 3] * m2[3 * 4 + j];
                r[i * 4 + j] = (p2 + p0) + (p1 + p3);
            }
#endif
    } else {
#if defined(__aarch64__)
        const float64x2_t b0l = vcvt_f64_f32(vld1_f32(m2 + 0)), b0h = vcvt_f64_f32(vld1_f32(m2 + 2));
        const float64x2_t b1l = vcvt_f64_f32(vld1_f32(m2 + 4)), b1h = vcvt_f64_f32(vld1_f32(m2 + 6));
        const float64x2_t b2l = vcvt_f64_f32(vld1_f32(m2 + 8)), b2h = vcvt_f64_f32(vld1_f32(m2 + 10));
        const float64x2_t b3l = vcvt_f64_f32(vld1_f32(m2 + 12)), b3h = vcvt_f64_f32(vld1_f32(m2 + 14));
        for (int i = 0; i < 4; i++) {
            const float* row = m1 + i * 4;
            const double a0 = double(row[0]), a1 = double(row[1]), a2 = double(row[2]), a3 = double(row[3]);
            const float64x2_t lo = vaddq_f64(vaddq_f64(vmulq_n_f64(b2l, a2), vmulq_n_f64(b0l, a0)),
                                             vaddq_f64(vmulq_n_f64(b1l, a1), vmulq_n_f64(b3l, a3)));
            const float64x2_t hi = vaddq_f64(vaddq_f64(vmulq_n_f64(b2h, a2), vmulq_n_f64(b0h, a0)),
                                             vaddq_f64(vmulq_n_f64(b1h, a1), vmulq_n_f64(b3h, a3)));
            vst1_f32(r + i * 4 + 0, vcvt_f32_f64(lo));
            vst1_f32(r + i * 4 + 2, vcvt_f32_f64(hi));
        }
#else
        for (int i = 0; i < 4; i++)
            for (int j = 0; j < 4; j++) {
                const double p0 = double(m1[i * 4 + 0]) * double(m2[0 * 4 + j]);
                const double p1 = double(m1[i * 4 + 1]) * double(m2[1 * 4 + j]);
                const double p2 = double(m1[i * 4 + 2]) * double(m2[2 * 4 + j]);
                const double p3 = double(m1[i * 4 + 3]) * double(m2[3 * 4 + j]);
                r[i * 4 + j] = float((p2 + p0) + (p1 + p3));
            }
#endif
    }
}

// at 0x21357C's entry: [esp] = the caller, [esp+4] = out, [esp+8] = m1, [esp+0xC] = m2; true returns (ret 0x0C)
bool Math_MatrixMultiply(X86Context& ctx, uint8_t* base) {
    uint32_t out, a, b;
    std::memcpy(&out, base + ctx.esp + 4, 4);
    std::memcpy(&a, base + ctx.esp + 8, 4);
    std::memcpy(&b, base + ctx.esp + 12, 4);
    float m1[16], m2[16], r[16];
    std::memcpy(m1, base + a, sizeof(m1));
    std::memcpy(m2, base + b, sizeof(m2));
    Multiply4x4(ctx, m1, m2, r);
    std::memcpy(base + out, r, sizeof(r));
    ctx.eax = out;
    return true;
}

// The caller snapshots both inputs before writing back to guest memory.
static inline void Multiply4x3(const float* m, const float* b, float* out) {
#if defined(__aarch64__)
    // One lane per row. Only the translation row adds the other matrix's translation.
    const float32x4x3_t a = vld3q_f32(m);
    float32x4x3_t product;
    for (int c = 0; c < 3; c++) {
        const float32x4_t zy = vaddq_f32(vmulq_n_f32(a.val[2], b[6 + c]), vmulq_n_f32(a.val[1], b[3 + c]));
        const float32x4_t col = vaddq_f32(zy, vmulq_n_f32(a.val[0], b[c]));
        product.val[c] = vsetq_lane_f32(vgetq_lane_f32(col, 3) + b[9 + c], col, 3);
    }
    vst3q_f32(out, product);
#else
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 3; c++) {
            const float dot = (b[6 + c] * m[r * 3 + 2] + b[3 + c] * m[r * 3 + 1]) + b[c] * m[r * 3];
            out[r * 3 + c] = r == 3 ? dot + b[9 + c] : dot;
        }
#endif
}

// 0x0005E5E0: this *= other, __thiscall, ret 4.
extern "C" __attribute__((used)) void sub_0005E5E0(X86Context& ctx, uint8_t* base) {
    uint32_t src;
    std::memcpy(&src, base + ctx.esp + 4, 4);
    float m[12], b[12], out[12];
    std::memcpy(m, base + ctx.ecx, sizeof(m));
    std::memcpy(b, base + src, sizeof(b));
    Multiply4x3(m, b, out);
    std::memcpy(base + ctx.ecx, out, sizeof(out));
    ctx.esp += 8;
}

// 0x00061300: ClassifyAABBToPlane(const float plane[4], const float box[6]), __cdecl, ret.
// Branchless NEON sign-select + horizontal dot eliminates 3 branch mispredictions per frustum plane.
extern "C" __attribute__((used)) void sub_00061300(X86Context& ctx, uint8_t* base) {
    uint32_t plane_va, box_va;
    std::memcpy(&plane_va, base + ctx.esp + 4, 4);
    std::memcpy(&box_va, base + ctx.esp + 8, 4);
    float p[4], box[6];
    std::memcpy(p, base + plane_va, sizeof(p));
    std::memcpy(box, base + box_va, sizeof(box));
#if defined(__aarch64__)
    const float32x4_t pn = vld1q_f32(p);
    const float bmin_a[4] = {box[0], box[1], box[2], 1.0f};
    const float bmax_a[4] = {box[3], box[4], box[5], 1.0f};
    const float32x4_t bmin = vld1q_f32(bmin_a);
    const float32x4_t bmax = vld1q_f32(bmax_a);
    const uint32x4_t ge0 = vcgeq_f32(pn, vdupq_n_f32(0.0f));
    const float32x4_t vmin = vbslq_f32(ge0, bmin, bmax);
    const float32x4_t vmax = vbslq_f32(ge0, bmax, bmin);
    const float d_min = vaddvq_f32(vmulq_f32(pn, vmin));
    if (d_min > 0.0f) {
        ctx.eax = 1u;
    } else {
        const float d_max = vaddvq_f32(vmulq_f32(pn, vmax));
        ctx.eax = (d_max >= 0.0f) ? 0u : 0xFFFFFFFFu;
    }
#else
    float vmin[3], vmax[3];
    for (int i = 0; i < 3; i++) {
        if (p[i] >= 0.0f) {
            vmin[i] = box[i];
            vmax[i] = box[i + 3];
        } else {
            vmin[i] = box[i + 3];
            vmax[i] = box[i];
        }
    }
    const float d_min = ((p[2] * vmin[2] + p[0] * vmin[0]) + p[1] * vmin[1]) + p[3];
    if (d_min > 0.0f) {
        ctx.eax = 1u;
    } else {
        const float d_max = ((p[2] * vmax[2] + p[0] * vmax[0]) + p[1] * vmax[1]) + p[3];
        ctx.eax = (d_max >= 0.0f) ? 0u : 0xFFFFFFFFu;
    }
#endif
    ctx.esp += 4;
}

static inline void Inverse4x3(const float* m, uint8_t* dst, const uint8_t* base, bool force_full) {
    bool ortho = false;
    if (!force_full) {
        // the game looks at the rows' lengths only (within 0.1 of 1), not at the angles between them
        float ortho_eps;
        std::memcpy(&ortho_eps, base + 0x28F0D4u, 4);
        const auto unit = [&](const float* v) {
            const double x = v[0], y = v[1], z = v[2];
            return std::fabs(((x * x + y * y) + z * z) - 1.0) <= double(ortho_eps);
        };
        ortho = unit(m + 0) && unit(m + 3) && unit(m + 6);
    }

    if (ortho) {
        float out[12];
        out[0] = m[0]; out[1] = m[3]; out[2] = m[6];
        out[3] = m[1]; out[4] = m[4]; out[5] = m[7];
        out[6] = m[2]; out[7] = m[5]; out[8] = m[8];
        const float nx = 0.0f - m[9], ny = 0.0f - m[10], nz = 0.0f - m[11];  // 0, not -0, for 0
        out[9] = (out[3] * ny + out[0] * nx) + out[6] * nz;
        out[10] = (out[4] * ny + out[1] * nx) + out[7] * nz;
        out[11] = (out[8] * nz + out[5] * ny) + out[2] * nx;  // the game's order
        std::memcpy(dst, out, sizeof(out));
    } else {
        const double c00 = double(m[4]) * m[8] - double(m[5]) * m[7];
        const double c01 = double(m[5]) * m[6] - double(m[3]) * m[8];
        const double c02 = double(m[3]) * m[7] - double(m[4]) * m[6];
        const double det = double(m[0]) * c00 + double(m[1]) * c01 + double(m[2]) * c02;
        double det_eps;
        std::memcpy(&det_eps, base + 0x294E90u, 8);
        if (std::fabs(det) > det_eps) {
            const double inv = 1.0 / det;
            const double c10 = double(m[2]) * m[7] - double(m[1]) * m[8];
            const double c11 = double(m[0]) * m[8] - double(m[2]) * m[6];
            const double c12 = double(m[1]) * m[6] - double(m[0]) * m[7];
            const double c20 = double(m[1]) * m[5] - double(m[2]) * m[4];
            const double c21 = double(m[2]) * m[3] - double(m[0]) * m[5];
            const double c22 = double(m[0]) * m[4] - double(m[1]) * m[3];
            float out[12];
            out[0] = float(c00 * inv); out[1] = float(c10 * inv); out[2] = float(c20 * inv);
            out[3] = float(c01 * inv); out[4] = float(c11 * inv); out[5] = float(c21 * inv);
            out[6] = float(c02 * inv); out[7] = float(c12 * inv); out[8] = float(c22 * inv);
            const double tx = double(m[9]), ty = double(m[10]), tz = double(m[11]);
            out[9] = float(-(tx * c00 + ty * c01 + tz * c02) * inv);
            out[10] = float(-(tx * c10 + ty * c11 + tz * c12) * inv);
            out[11] = float(-(tx * c20 + ty * c21 + tz * c22) * inv);
            std::memcpy(dst, out, sizeof(out));
        } else {
            // The in-place inverse leaves a singular matrix unchanged.
            std::memcpy(dst, m, 12 * sizeof(float));
        }
    }
}

// 0x000629F0: this->Invert(bool force_full), __thiscall, ret 4.
extern "C" __attribute__((used)) void sub_000629F0(X86Context& ctx, uint8_t* base) {
    float m[12];
    std::memcpy(m, base + ctx.ecx, sizeof(m));
    Inverse4x3(m, base + ctx.ecx, base, base[ctx.esp + 4] != 0);
    ctx.esp += 8;
}

// The cell traversal and single-list query use the same test and ordered output list.
namespace {
struct CullBounds {
#if defined(__aarch64__)
    float32x4_t lo, hi;
#else
    float box[6];
#endif
    explicit CullBounds(const uint8_t* src) {
#if defined(__aarch64__)
        float box[6];
        std::memcpy(box, src, sizeof(box));
        lo = float32x4_t{box[0], box[1], box[2], 0.0f};
        hi = float32x4_t{box[3], box[4], box[5], 0.0f};
#else
        std::memcpy(box, src, sizeof(box));
#endif
    }
};

inline void CullList(uint8_t* base, uint32_t this_va, uint32_t node_va, uint32_t frame_id, const CullBounds& bounds) {
    while (node_va) {
        uint32_t obj_va, next_va;
        std::memcpy(&next_va, base + node_va, 4);
        std::memcpy(&obj_va, base + node_va + 8, 4);
        x86_prefetch_list(base, node_va, 8, 0xB0, 0x54);  // the next object, a cache miss of its own otherwise
        uint32_t seen, flags;
        std::memcpy(&seen, base + obj_va + 0xB0, 4);
        if (seen != frame_id) {
            std::memcpy(&flags, base + obj_va + 0xAC, 4);
            if ((flags & 0x102u) == 0x102u) {
                bool overlap;
#if defined(__aarch64__)
                const float* op = reinterpret_cast<const float*>(base + obj_va + 0x54);
                const float32x4_t omin = vld1q_f32(op + 0);
                const float32x4_t omax = vld1q_f32(op + 3);
                const float32x4_t hi = vminq_f32(omax, bounds.hi);
                const float32x4_t lo = vmaxq_f32(omin, bounds.lo);
                // lane 3: min(omax[3], 0) >= max(omin[3], 0) could fail if omax[3]<0, so mask lane 3 to true
                uint32x4_t ok = vcgeq_f32(hi, lo);
                ok = vsetq_lane_u32(0xFFFFFFFFu, ok, 3);
                overlap = vminvq_u32(ok) != 0;
#else
                float ob[6];
                std::memcpy(ob, base + obj_va + 0x54, sizeof(ob));
                overlap = (std::min(ob[3], bounds.box[3]) >= std::max(ob[0], bounds.box[0])) &&
                          (std::min(ob[4], bounds.box[4]) >= std::max(ob[1], bounds.box[1])) &&
                          (std::min(ob[5], bounds.box[5]) >= std::max(ob[2], bounds.box[2]));
#endif
                if (overlap) {
                    uint32_t list_va, cnt;
                    std::memcpy(&list_va, base + this_va + 4, 4);
                    std::memcpy(&cnt, base + list_va + 0x8004, 4);
                    std::memcpy(base + list_va + cnt * 4 + 4, &obj_va, 4);
                    cnt++;
                    std::memcpy(base + list_va + 0x8004, &cnt, 4);
                    std::memcpy(base + obj_va + 0xB0, &frame_id, 4);
                }
            }
        }
        node_va = next_va;
    }
}
}  // namespace

// 0x00049C70: linked-list AABB overlap culler (__thiscall, ret 8).
extern "C" __attribute__((used)) void sub_00049C70(X86Context& ctx, uint8_t* base) {
    const uint32_t node = X86_MEM32(ctx.esp + 8);
    if (node) CullList(base, ctx.ecx, node, X86_MEM32(0x3134AC), CullBounds(base + X86_MEM32(ctx.esp + 4)));
    ctx.esp += 12;
}

// 0x0004A6C0: visit the cells of a spatial query in row order. The Morton index wraps,
// so mark every cell (including empty ones) once and every accepted object once.
extern "C" __attribute__((used)) void sub_0004A6C0(X86Context& ctx, uint8_t* base) {
    const uint32_t rect = X86_MEM32(ctx.esp + 8);
    const uint32_t mark = ++X86_MEM32(0x3134AC);
    const int32_t x0 = int32_t(X86_MEM32(rect)), y0 = int32_t(X86_MEM32(rect + 4));
    const int32_t x1 = int32_t(X86_MEM32(rect + 8)), y1 = int32_t(X86_MEM32(rect + 12));
    if (x0 < x1 && y0 < y1) {
        const uint32_t grid = ctx.ecx;
        const uint32_t heads = X86_MEM32(grid + 8), stamps = X86_MEM32(grid + 12);
        const uint32_t mx = X86_MEM32(grid + 16), my = X86_MEM32(grid + 20), mask = X86_MEM32(grid + 24);
        const CullBounds bounds(base + X86_MEM32(ctx.esp + 4));
        auto spread = [&](uint32_t v) { return uint32_t(X86_MEM16(0x3134B0u + v * 2)); };
        for (int32_t y = y0; y < y1; ++y) {
            const uint32_t row = spread(uint32_t(y) & my) << 1;
            for (int32_t x = x0; x < x1; ++x) {
                const uint32_t offset = ((row | spread(uint32_t(x) & mx)) & mask) * 4;
                ctx.edx = stamps + offset;
                if (X86_MEM32(stamps + offset) == mark) continue;
                X86_MEM32(stamps + offset) = mark;
                ctx.edx = heads;
                const uint32_t node = X86_MEM32(heads + offset);
                if (node) CullList(base, grid, node, mark, bounds);
            }
        }
    }
    ctx.eax = uint32_t(y1);
    ctx.esp += 12;
}

// 0x00183910: Particle::Update(float dt) (__thiscall, ret 4).
// Replaces scalar SSE + x87 sqrt + 4x _ftol2 color-lerp calls per particle with direct NEON vector math.
extern "C" __attribute__((used)) void sub_00183910(X86Context& ctx, uint8_t* base) {
    float dt;
    std::memcpy(&dt, base + ctx.esp + 4, 4);
    uint8_t* p = base + ctx.ecx;
    float* f = reinterpret_cast<float*>(p);

    float life = f[15] - dt;  // +0x3C
    f[15] = life;
    if (!(life > 0.0f)) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 8;
        return;
    }

    // pos (+0x00) += vel (+0x0C) * dt; vel (+0x0C) += acc (+0x18) * dt
#if defined(__aarch64__)
    float32x4_t vdt = vdupq_n_f32(dt);
    // Load pos[0..2] + vel[0] (we only write back pos[0..2] safely via lane stores or careful overlap)
    float px = f[0] + f[3] * dt;
    float py = f[1] + f[4] * dt;
    float pz = f[2] + f[5] * dt;
    f[0] = px; f[1] = py; f[2] = pz;
    float vx = f[3] + f[6] * dt;
    float vy = f[4] + f[7] * dt;
    float vz = f[5] + f[8] * dt;
    (void)vdt;
#else
    f[0] += f[3] * dt; f[1] += f[4] * dt; f[2] += f[5] * dt;
    float vx = f[3] + f[6] * dt;
    float vy = f[4] + f[7] * dt;
    float vz = f[5] + f[8] * dt;
#endif
    const float max_sp = f[9];  // +0x24
    const float sp2 = vx * vx + vy * vy + vz * vz;
    if (sp2 > max_sp * max_sp) {
        const float sp = std::sqrt(sp2);
        const float scale = (sp > 1e-7f) ? (max_sp / sp) : max_sp;
        vx *= scale;
        vy *= scale;
        vz *= scale;
    }
    f[3] = vx; f[4] = vy; f[5] = vz;

    // size (+0x28), target_size (+0x2C), size_rate (+0x30)
    const float rate = f[12];
    if (rate != 1.0f) {
        const float sz = f[10];
        const float tgt = f[11];
        float ns;
        if (rate > 1.0f) {
            ns = sz + (rate - 1.0f) * sz * dt;
            if (ns > tgt) ns = tgt;
        } else {
            ns = sz - (1.0f - rate) * sz * dt;
            if (tgt > ns) ns = tgt;
        }
        f[10] = std::fabs(ns);
    }

    // color interpolation: start (+0x50), mid (+0x54), end (+0x58) -> cur (+0x4C)
    const float elapsed = f[16] - life;  // +0x40 - life
    const float fade_in = f[17];         // +0x44
    const float fade_out = f[18];        // +0x48
    auto lerp_rgba = [](const uint8_t* a, const uint8_t* b, float t) -> uint32_t {
#if defined(__aarch64__)
        int32_t ia[4] = {a[0], a[1], a[2], a[3]};
        int32_t ib[4] = {b[0], b[1], b[2], b[3]};
        float32x4_t fa = vcvtq_f32_s32(vld1q_s32(ia));
        float32x4_t fb = vcvtq_f32_s32(vld1q_s32(ib));
        float32x4_t res = vmlaq_n_f32(fa, vsubq_f32(fb, fa), t);
        int32x4_t ir = vcvtq_s32_f32(res);
        uint32_t r0 = uint32_t(uint8_t(vgetq_lane_s32(ir, 0)));
        uint32_t r1 = uint32_t(uint8_t(vgetq_lane_s32(ir, 1)));
        uint32_t r2 = uint32_t(uint8_t(vgetq_lane_s32(ir, 2)));
        uint32_t r3 = uint32_t(uint8_t(vgetq_lane_s32(ir, 3)));
        return r0 | (r1 << 8) | (r2 << 16) | (r3 << 24);
#else
        uint32_t out = 0;
        for (int i = 0; i < 4; i++) {
            int v = int(float(int(b[i]) - int(a[i])) * t + float(a[i]));
            out |= uint32_t(uint8_t(v)) << (i * 8);
        }
        return out;
#endif
    };
    if (fade_in > 0.0f && fade_in > elapsed) {
        uint32_t c = lerp_rgba(p + 0x50, p + 0x54, elapsed / fade_in);
        std::memcpy(p + 0x4C, &c, 4);
    } else if (life >= fade_out && elapsed >= fade_in) {
        std::memcpy(p + 0x4C, p + 0x54, 4);
    } else if (fade_out > 0.0f) {
        uint32_t c = lerp_rgba(p + 0x58, p + 0x54, life / fade_out);
        std::memcpy(p + 0x4C, &c, 4);
    }

    // angle (+0x34) += angular_vel (+0x38) * dt
    const float ang_v = f[14];
    if (ang_v != 0.0f) f[13] += ang_v * dt;

    ctx.eax = (ctx.eax & 0xFFFFFF00u) | 1u;
    ctx.esp += 8;
}

// 0x001F0AA0: Vectorized min over float array: void __cdecl(const float* src, int32_t count, float* out).
extern "C" __attribute__((used)) void sub_001F0AA0(X86Context& ctx, uint8_t* base) {
    uint32_t src_va, out_va;
    int32_t count;
    std::memcpy(&src_va, base + ctx.esp + 4, 4);
    std::memcpy(&count, base + ctx.esp + 8, 4);
    std::memcpy(&out_va, base + ctx.esp + 12, 4);
    const float* p = reinterpret_cast<const float*>(base + src_va);
    float m = p[0];
    int32_t i = 0;
#if defined(__aarch64__)
    if (count >= 16) {
        float32x4_t v0 = vdupq_n_f32(m), v1 = v0, v2 = v0, v3 = v0;
        for (; i + 16 <= count; i += 16) {
            v0 = vminq_f32(v0, vld1q_f32(p + i));
            v1 = vminq_f32(v1, vld1q_f32(p + i + 4));
            v2 = vminq_f32(v2, vld1q_f32(p + i + 8));
            v3 = vminq_f32(v3, vld1q_f32(p + i + 12));
        }
        float32x4_t vm = vminq_f32(vminq_f32(v0, v1), vminq_f32(v2, v3));
        for (; i + 4 <= count; i += 4) vm = vminq_f32(vm, vld1q_f32(p + i));
        m = vminvq_f32(vm);
    } else if (count >= 4) {
        float32x4_t vm = vdupq_n_f32(m);
        for (; i + 4 <= count; i += 4) vm = vminq_f32(vm, vld1q_f32(p + i));
        m = vminvq_f32(vm);
    }
#endif
    for (; i < count; i++) m = p[i] < m ? p[i] : m;
    std::memcpy(base + out_va, &m, 4);
    ctx.esp += 4;
}

// 0x0005FD70: float __cdecl Vec2_AngleX(const float* v) -> st(0).
extern "C" __attribute__((used)) void sub_0005FD70(X86Context& ctx, uint8_t* base) {
    uint32_t v_va;
    std::memcpy(&v_va, base + ctx.esp + 4, 4);
    const float* v = reinterpret_cast<const float*>(base + v_va);
    const float x = v[0], y = v[1];
    const float len = std::sqrt(x * x + y * y);
    double out = 0.0;
    if (!(1e-4f > len)) {
        float c = (len > 1e-7f) ? (x / len) : x;
        if (c < -1.0f) c = -1.0f;
        else if (c > 1.0f) c = 1.0f;
        float a = float(std::acos(double(c)));
        if (0.0f > y) a = -a;
        out = double(a);
    }
    x87_push(ctx, out);
    ctx.esp += 4;
}

// 0x0005FE60: float __cdecl Vec3_AngleY(const float* v) -> st(0).
extern "C" __attribute__((used)) void sub_0005FE60(X86Context& ctx, uint8_t* base) {
    uint32_t v_va;
    std::memcpy(&v_va, base + ctx.esp + 4, 4);
    const float* v = reinterpret_cast<const float*>(base + v_va);
    const float x = v[0], y = v[1], z = v[2];
    const float len = std::sqrt(x * x + y * y + z * z);
    double out = 0.0;
    if (!(1e-4f > len)) {
        float c = (len > 1e-7f) ? (y / len) : y;
        if (c < -1.0f) c = -1.0f;
        else if (c > 1.0f) c = 1.0f;
        out = std::acos(double(c));
    }
    x87_push(ctx, out);
    ctx.esp += 4;
}

// 0x0005FF50: float __cdecl Vec2_AngleY(const float* v) -> st(0).
extern "C" __attribute__((used)) void sub_0005FF50(X86Context& ctx, uint8_t* base) {
    uint32_t v_va;
    std::memcpy(&v_va, base + ctx.esp + 4, 4);
    const float* v = reinterpret_cast<const float*>(base + v_va);
    const float x = v[0], y = v[1];
    const float len = std::sqrt(x * x + y * y);
    double out = 0.0;
    if (!(1e-4f > len)) {
        float c = (len > 1e-7f) ? (y / len) : y;
        if (c < -1.0f) c = -1.0f;
        else if (c > 1.0f) c = 1.0f;
        float a = float(std::acos(double(c)));
        if (0.0f > x) a = -a;
        out = double(a);
    }
    x87_push(ctx, out);
    ctx.esp += 4;
}

// 0x0005F7E0: Quat* __thiscall Quat_Slerp(const Quat* q1, const Quat* q2, float t, Quat* out) (ret 0x0C).
extern "C" __attribute__((used)) void sub_0005F7E0(X86Context& ctx, uint8_t* base) {
    uint32_t q2_va, out_va;
    float t;
    std::memcpy(&q2_va, base + ctx.esp + 4, 4);
    std::memcpy(&t, base + ctx.esp + 8, 4);
    std::memcpy(&out_va, base + ctx.esp + 12, 4);
    const float* q1 = reinterpret_cast<const float*>(base + ctx.ecx);
    const float* q2 = reinterpret_cast<const float*>(base + q2_va);
    float* out = reinterpret_cast<float*>(base + out_va);
#if defined(__aarch64__)
    float32x4_t v1 = vld1q_f32(q1);
    float32x4_t v2 = vld1q_f32(q2);
    float dot = vaddvq_f32(vmulq_f32(v1, v2));
    if (dot < 0.0f) {
        dot = -dot;
        v2 = vnegq_f32(v2);
    }
    float s0, s1;
    if (1.0f - dot > 1e-4f) {
        const double omega = std::acos(double(dot));
        const double inv_sin = 1.0 / std::sin(omega);
        s0 = float(std::sin((1.0 - double(t)) * omega) * inv_sin);
        s1 = float(std::sin(double(t) * omega) * inv_sin);
    } else {
        s0 = 1.0f - t;
        s1 = t;
    }
    vst1q_f32(out, vmlaq_n_f32(vmulq_n_f32(v1, s0), v2, s1));
#else
    float a[4], b[4];
    std::memcpy(a, q1, 16);
    std::memcpy(b, q2, 16);
    float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (dot < 0.0f) {
        dot = -dot;
        for (int i = 0; i < 4; i++) b[i] = -b[i];
    }
    float s0, s1;
    if (1.0f - dot > 1e-4f) {
        const double omega = std::acos(double(dot));
        const double inv_sin = 1.0 / std::sin(omega);
        s0 = float(std::sin((1.0 - double(t)) * omega) * inv_sin);
        s1 = float(std::sin(double(t) * omega) * inv_sin);
    } else {
        s0 = 1.0f - t;
        s1 = t;
    }
    for (int i = 0; i < 4; i++) out[i] = a[i] * s0 + b[i] * s1;
#endif
    ctx.eax = out_va;
    ctx.esp += 16;
}

// 0x00060130: void __cdecl AABB_Get8Corners(const float box[6], float out[24]).
extern "C" __attribute__((used)) void sub_00060130(X86Context& ctx, uint8_t* base) {
    uint32_t box_va, out_va;
    std::memcpy(&box_va, base + ctx.esp + 4, 4);
    std::memcpy(&out_va, base + ctx.esp + 8, 4);
    const float* b = reinterpret_cast<const float*>(base + box_va);
    const float x0 = b[0], y0 = b[1], z0 = b[2], x1 = b[3], y1 = b[4], z1 = b[5];
    const float corners[24] = {
        x0, y1, z1,  x1, y1, z1,  x1, y1, z0,  x0, y1, z0,
        x0, y0, z1,  x1, y0, z1,  x1, y0, z0,  x0, y0, z0,
    };
    std::memcpy(base + out_va, corners, sizeof(corners));
    ctx.esp += 4;
}

// 0x0005F690: bool __thiscall Mat3x3_IsUniformScale(const float m[9]).
extern "C" __attribute__((used)) void sub_0005F690(X86Context& ctx, uint8_t* base) {
    const float* m = reinterpret_cast<const float*>(base + ctx.ecx);
    const float r0 = m[0] * m[0] + m[1] * m[1] + m[2] * m[2];
    const float r1 = m[3] * m[3] + m[4] * m[4] + m[5] * m[5];
    bool ok = std::fabs(r0 - r1) <= 0.01f;
    if (ok) {
        const float r2 = m[6] * m[6] + m[7] * m[7] + m[8] * m[8];
        ok = std::fabs(r1 - r2) <= 0.01f;
    }
    ctx.eax = (ctx.eax & 0xFFFFFF00u) | (ok ? 1u : 0u);
    ctx.esp += 4;
}

// 0x0005E820: void __thiscall Mat4x3::RotateX(float angle) (ret 4).
extern "C" __attribute__((used)) void sub_0005E820(X86Context& ctx, uint8_t* base) {
    float angle;
    std::memcpy(&angle, base + ctx.esp + 4, 4);
    if (angle != 0.0f) {
        const float s = std::sin(angle);
        const float c = std::cos(angle);
        float* m = reinterpret_cast<float*>(base + ctx.ecx);
#if defined(__aarch64__)
        const float y[4] = {m[1], m[4], m[7], m[10]};
        const float z[4] = {m[2], m[5], m[8], m[11]};
        float32x4_t vy = vld1q_f32(y), vz = vld1q_f32(z);
        float32x4_t ny = vmlsq_n_f32(vmulq_n_f32(vy, c), vz, s);
        float32x4_t nz = vmlaq_n_f32(vmulq_n_f32(vz, c), vy, s);
        float oy[4], oz[4];
        vst1q_f32(oy, ny);
        vst1q_f32(oz, nz);
        m[1] = oy[0]; m[2] = oz[0];
        m[4] = oy[1]; m[5] = oz[1];
        m[7] = oy[2]; m[8] = oz[2];
        m[10] = oy[3]; m[11] = oz[3];
#else
        for (int r = 0; r < 4; r++) {
            float y = m[r * 3 + 1], z = m[r * 3 + 2];
            m[r * 3 + 1] = y * c - z * s;
            m[r * 3 + 2] = y * s + z * c;
        }
#endif
    }
    ctx.esp += 8;
}

// 0x0005F380: void __thiscall Mat3x3::TransformVec3Array(Vec3* verts, int32_t count) (ret 8).
extern "C" __attribute__((used)) void sub_0005F380(X86Context& ctx, uint8_t* base) {
    uint32_t v_va;
    int32_t count;
    std::memcpy(&v_va, base + ctx.esp + 4, 4);
    std::memcpy(&count, base + ctx.esp + 8, 4);
    if (count > 0) {
        const float* m = reinterpret_cast<const float*>(base + ctx.ecx);
        float* v = reinterpret_cast<float*>(base + v_va);
#if defined(__aarch64__)
        const float r0a[4] = {m[0], m[1], m[2], 0.0f};
        const float r1a[4] = {m[3], m[4], m[5], 0.0f};
        const float r2a[4] = {m[6], m[7], m[8], 0.0f};
        const float32x4_t r0 = vld1q_f32(r0a);
        const float32x4_t r1 = vld1q_f32(r1a);
        const float32x4_t r2 = vld1q_f32(r2a);
        for (int32_t i = 0; i < count; i++, v += 3) {
            float32x4_t res = vmlaq_n_f32(vmlaq_n_f32(vmulq_n_f32(r0, v[0]), r1, v[1]), r2, v[2]);
            v[0] = vgetq_lane_f32(res, 0);
            v[1] = vgetq_lane_f32(res, 1);
            v[2] = vgetq_lane_f32(res, 2);
        }
#else
        for (int32_t i = 0; i < count; i++, v += 3) {
            float x = v[0], y = v[1], z = v[2];
            v[0] = m[0] * x + m[3] * y + m[6] * z;
            v[1] = m[1] * x + m[4] * y + m[7] * z;
            v[2] = m[2] * x + m[5] * y + m[8] * z;
        }
#endif
    }
    ctx.esp += 12;
}

// 0x00060230: bool __cdecl Ray_IntersectAABB(const Ray* r, const AABB* box, Vec3* out_hit, float* out_dist2).
extern "C" __attribute__((used)) void sub_00060230(X86Context& ctx, uint8_t* base) {
    uint32_t r_va, box_va, hit_va, dist2_va;
    std::memcpy(&r_va, base + ctx.esp + 4, 4);
    std::memcpy(&box_va, base + ctx.esp + 8, 4);
    std::memcpy(&hit_va, base + ctx.esp + 12, 4);
    std::memcpy(&dist2_va, base + ctx.esp + 16, 4);
    const float* orig = reinterpret_cast<const float*>(base + r_va);
    const float* dir = reinterpret_cast<const float*>(base + r_va + 0x18);
    float max_ray_t;
    std::memcpy(&max_ray_t, base + r_va + 0x24, 4);
    const float* bmin = reinterpret_cast<const float*>(base + box_va);
    const float* bmax = bmin + 3;

    float cand[3];
    uint8_t quad[3];
    bool inside = true;
    for (int i = 0; i < 3; i++) {
        if (bmin[i] > orig[i]) {
            cand[i] = bmin[i];
            quad[i] = 1;
            inside = false;
        } else if (orig[i] > bmax[i]) {
            cand[i] = bmax[i];
            quad[i] = 0;
            inside = false;
        } else {
            quad[i] = 2;
        }
    }
    if (inside) {
        if (hit_va) std::memcpy(base + hit_va, orig, 12);
        if (dist2_va) {
            float z = 0.0f;
            std::memcpy(base + dist2_va, &z, 4);
        }
        ctx.eax = (ctx.eax & 0xFFFFFF00u) | 1u;
        ctx.esp += 4;
        return;
    }

    float max_t[3];
    for (int i = 0; i < 3; i++) {
        max_t[i] = (quad[i] != 2 && std::fabs(dir[i]) > 1e-7f) ? (cand[i] - orig[i]) / dir[i] : -1.0f;
    }
    int which = 0;
    if (max_t[1] > max_t[0]) which = 1;
    if (max_t[2] > max_t[which]) which = 2;
    const float t = max_t[which];
    if (0.0f > t || t >= max_ray_t) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 4;
        return;
    }

    float coord[3];
    for (int i = 0; i < 3; i++) {
        if (i != which) {
            float c = orig[i] + t * dir[i];
            coord[i] = c;
            if (bmin[i] > c + 1e-4f || c - 1e-4f > bmax[i]) {
                ctx.eax &= 0xFFFFFF00u;
                ctx.esp += 4;
                return;
            }
        } else {
            coord[i] = cand[i];
        }
    }
    if (hit_va) std::memcpy(base + hit_va, coord, 12);
    if (dist2_va) {
        float dx = coord[0] - orig[0], dy = coord[1] - orig[1], dz = coord[2] - orig[2];
        float d2 = dx * dx + dy * dy + dz * dz;
        std::memcpy(base + dist2_va, &d2, 4);
    }
    ctx.eax = (ctx.eax & 0xFFFFFF00u) | 1u;
    ctx.esp += 4;
}

// 0x00060580: bool __cdecl Ray_IntersectTriangle(const Ray*, const Vec3* v0, const Vec3* v1, const Vec3* v2, Vec3* hit, float* dist2, float* uv).
extern "C" __attribute__((used)) void sub_00060580(X86Context& ctx, uint8_t* base) {
    uint32_t r_va, v0_va, v1_va, v2_va, hit_va, dist2_va, uv_va;
    std::memcpy(&r_va, base + ctx.esp + 4, 4);
    std::memcpy(&v0_va, base + ctx.esp + 8, 4);
    std::memcpy(&v1_va, base + ctx.esp + 12, 4);
    std::memcpy(&v2_va, base + ctx.esp + 16, 4);
    std::memcpy(&hit_va, base + ctx.esp + 20, 4);
    std::memcpy(&dist2_va, base + ctx.esp + 24, 4);
    std::memcpy(&uv_va, base + ctx.esp + 28, 4);

    const float* orig = reinterpret_cast<const float*>(base + r_va);
    const float* dir = reinterpret_cast<const float*>(base + r_va + 0x18);
    const float* v0 = reinterpret_cast<const float*>(base + v0_va);
    const float* v1 = reinterpret_cast<const float*>(base + v1_va);
    const float* v2 = reinterpret_cast<const float*>(base + v2_va);

    const float e1x = v1[0] - v0[0], e1y = v1[1] - v0[1], e1z = v1[2] - v0[2];
    const float e2x = v2[0] - v0[0], e2y = v2[1] - v0[1], e2z = v2[2] - v0[2];
    const float px = dir[1] * e2z - dir[2] * e2y;
    const float py = dir[2] * e2x - dir[0] * e2z;
    const float pz = dir[0] * e2y - dir[1] * e2x;
    const float det = e1x * px + e1y * py + e1z * pz;
    if (1e-4f > det) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 4;
        return;
    }

    const float tx = orig[0] - v0[0], ty = orig[1] - v0[1], tz = orig[2] - v0[2];
    const float u = tx * px + ty * py + tz * pz;
    if (0.0f > u || u > det) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 4;
        return;
    }

    const float qx = ty * e1z - tz * e1y;
    const float qy = tz * e1x - tx * e1z;
    const float qz = tx * e1y - ty * e1x;
    const float v = dir[0] * qx + dir[1] * qy + dir[2] * qz;
    if (0.0f > v || u + v > det) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 4;
        return;
    }

    const float inv_det = 1.0f / det;
    const float t = (e2x * qx + e2y * qy + e2z * qz) * inv_det;
    float max_ray_t;
    std::memcpy(&max_ray_t, base + r_va + 0x24, 4);
    if (0.0f > t || t > max_ray_t) {
        ctx.eax &= 0xFFFFFF00u;
        ctx.esp += 4;
        return;
    }

    if (dist2_va) {
        float d2 = t * t;
        std::memcpy(base + dist2_va, &d2, 4);
    }
    if (hit_va) {
        float h[3] = {orig[0] + dir[0] * t, orig[1] + dir[1] * t, orig[2] + dir[2] * t};
        std::memcpy(base + hit_va, h, 12);
    }
    if (uv_va) {
        float uv[2] = {u * inv_det, v * inv_det};
        std::memcpy(base + uv_va, uv, 8);
    }
    ctx.eax = (ctx.eax & 0xFFFFFF00u) | 1u;
    ctx.esp += 4;
}

// 0x0002BB90: void __thiscall MatrixStack::SetWorld(const Mat4x3* world) (ret 4), run on every push and pop of a model
// part's matrix: the world matrix and its inverse, world * view and its inverse, the 4x4 world * view * projection, and
// the three transposed matrices the vertex shaders read. The same steps in the same order through the same matrix code;
// the x86 code passed each result through four copies on the guest's stack.
X86_EXTERN_FUNC(sub_002020B0);  // D3DDevice_SetVertexShaderConstantNotInlineFast(ecx = register, edx = data, dwords)

// a 4x3 matrix as the 4x4 one the game makes of it
static inline void Expand4x3(const float* m, float one, float* r) {
    for (int i = 0; i < 4; i++) {
        std::memcpy(r + i * 4, m + i * 3, 12);
        r[i * 4 + 3] = i == 3 ? one : 0.0f;
    }
}

static inline void Transpose4x4(const float* m, float* r) {
#if defined(__aarch64__)
    const float32x4x4_t t = vld4q_f32(m);
    vst1q_f32(r + 0, t.val[0]);
    vst1q_f32(r + 4, t.val[1]);
    vst1q_f32(r + 8, t.val[2]);
    vst1q_f32(r + 12, t.val[3]);
#else
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) r[i * 4 + j] = m[j * 4 + i];
#endif
}

extern "C" __attribute__((used)) void sub_0002BB90(X86Context& __restrict ctx, uint8_t* base) {
    constexpr uint32_t kWorld = 0x04, kWorldInverse = 0x34, kView = 0x64, kWorldView = 0x94, kWorldViewInverse = 0xC4;
    constexpr uint32_t kProjection = 0xF4, kWorldViewProjection = 0x174, kWorldTransposed = 0x1B4;
    constexpr uint32_t kMat4x3 = 48, kMat4x4 = 64;
    const uint32_t self = ctx.ecx, esp = ctx.esp;
    uint32_t world_va;
    std::memcpy(&world_va, base + esp + 4, 4);
    float one;
    std::memcpy(&one, base + 0x28E890u, 4);
    // the callees' arguments and the matrices for the GPU go below the stack pointer, where the x86 frame was
    const uint32_t data = (esp - 0x80) & ~15u, frame = data - 16;
    const auto upload = [&](uint32_t ecx, uint32_t edx) {
        const uint32_t arg = 16;
        ctx.ecx = ecx;
        ctx.edx = edx;
        ctx.esp = frame;
        std::memcpy(base + frame + 4, &arg, 4);
        sub_002020B0(ctx, base);
    };
    float m[12], m4[16], projection[16], product[16];

    std::memcpy(m, base + world_va, kMat4x3);
    std::memcpy(base + self + kWorld, m, kMat4x3);
    Inverse4x3(m, base + self + kWorldInverse, base, false);
    Expand4x3(m, one, m4);
    Transpose4x4(m4, product);
    std::memcpy(base + self + kWorldTransposed, product, kMat4x4);

    float view[12], world_view[12];
    std::memcpy(view, base + self + kView, kMat4x3);
    Multiply4x3(m, view, world_view);
    std::memcpy(base + self + kWorldView, world_view, kMat4x3);
    Inverse4x3(world_view, base + self + kWorldViewInverse, base, false);

    Expand4x3(world_view, one, m4);
    std::memcpy(projection, base + self + kProjection, kMat4x4);
    Multiply4x4(ctx, m4, projection, product);
    std::memcpy(base + self + kWorldViewProjection, product, kMat4x4);

    upload(0x6E, self + kWorldTransposed);
    float t[16];
    Transpose4x4(m4, t);
    std::memcpy(base + data, t, kMat4x4);
    upload(0x6A, data);
    Transpose4x4(product, t);
    std::memcpy(base + data, t, kMat4x4);
    upload(0x60, data);
    ctx.esp = esp + 8;
}

// 0x607F0 as used by the model tree. Preserve the two different accumulation
// orders in the game's centre/extent and eight-corner transforms.
static void TransformBounds(X86Context& ctx, const float* m, float* box, bool centred) {
    if (centred) {
        float mid[3], half[3];
        for (int i = 0; i < 3; ++i) {
            mid[i] = (box[i] + box[i + 3]) * 0.5f;
            half[i] = box[i + 3] - mid[i];
        }
        for (int i = 0; i < 3; ++i) {
            const float c = (m[i] * mid[0] + m[i + 6] * mid[2]) + m[i + 3] * mid[1] + m[i + 9];
            const double x = std::abs(m[i] * half[0]), y = std::abs(m[i + 3] * half[1]), z = std::abs(m[i + 6] * half[2]);
            const float r = float(x87_prec(ctx, x87_prec(ctx, z + y) + x));
            box[i] = c - r;
            box[i + 3] = c + r;
        }
        return;
    }
    // For each output axis the two extreme corners follow from the signs
    // of the three coefficients. 0x5F030 adds X before Y for the Z axis.
    float b[6];
    std::memcpy(b, box, sizeof(b));
    for (int i = 0; i < 3; ++i) {
        const float x = b[0] * m[i], X = b[3] * m[i];
        const float y = b[1] * m[i + 3], Y = b[4] * m[i + 3];
        const float z = b[2] * m[i + 6], Z = b[5] * m[i + 6];
        auto project = [&](float a, float b, float c) {
            return (i == 2 ? (a + c) + b : (c + b) + a) + m[i + 9];
        };
        box[i] = project(std::min(x, X), std::min(y, Y), std::min(z, Z));
        box[i + 3] = project(std::max(x, X), std::max(y, Y), std::max(z, Z));
    }
}

// 0x74670: accumulate a model's world bounds. Keep the parent matrix in
// native memory across child calls instead of copying it on the guest stack.
static void ModelBounds(X86Context& ctx, uint8_t* base, uint32_t node, const float* parent, bool centred, float* bounds) {
    const uint8_t flags = base[node + 0xBC];
    if (!(flags & 1)) return;
    centred = centred && (flags & 2);
    const uint32_t parts = X86_MEM32(node + 0x94);
    const bool has_box = parts && X86_MEM32(node + 0x98) != parts &&
                         !(X86_MEMF32(node + 0xA4) > X86_MEMF32(node + 0xB0));
    const uint32_t children = X86_MEM32(node + 0x7C), end = X86_MEM32(node + 0x80);
    const bool has_children = children && end > children;
    if (!has_box && !has_children) return;
    if (has_children) x86_prefetch(base, X86_MEM32(children), 0x44, 0xBC);
    float local[12], world[12];
    std::memcpy(local, base + node + 0x44, sizeof(local));
    Multiply4x3(local, parent, world);
    if (has_box) {
        float box[6];
        std::memcpy(box, base + node + 0xA4, sizeof(box));
        if (std::memcmp(world, base + 0x2E5408, sizeof(world))) TransformBounds(ctx, world, box, centred);
        for (int i = 0; i < 3; ++i) {
            bounds[i] = std::min(bounds[i], box[i]);
            bounds[i + 3] = std::max(bounds[i + 3], box[i + 3]);
        }
    }
    if (has_children) {
        for (uint32_t slot = children; slot < end; slot += 4) {
            x86_prefetch_slot(base, slot + 4, end, 0x44, 0xBC);
            const uint32_t child = X86_MEM32(slot);
            ModelBounds(ctx, base, child, world, centred, bounds);
        }
    }
}

extern "C" __attribute__((used)) void sub_00074670(X86Context& ctx, uint8_t* base) {
    const uint32_t out = X86_MEM32(ctx.esp + 12);
    float parent[12], bounds[6];
    std::memcpy(parent, base + X86_MEM32(ctx.esp + 4), sizeof(parent));
    std::memcpy(bounds, base + out, sizeof(bounds));
    ModelBounds(ctx, base, ctx.ecx, parent, base[ctx.esp + 8] != 0, bounds);
    std::memcpy(base + out, bounds, sizeof(bounds));
    ctx.esp += 16;
}
