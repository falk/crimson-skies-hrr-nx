#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <cstring>

#include "codegen.h"

namespace fs = std::filesystem;

static std::string F(const char* f, ...) __attribute__((format(printf, 1, 2)));
static std::string F(const char* f, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, f);
    std::vsnprintf(buf, sizeof(buf), f, ap);
    va_end(ap);
    return buf;
}

// rewriting identical files would force a full rebuild of the generated code
static void WriteIfChanged(const fs::path& p, const std::string& text) {
    std::ifstream in(p, std::ios::binary);
    if (in) {
        std::string old((std::istreambuf_iterator<char>(in)), {});
        if (old == text) return;
    }
    std::ofstream out(p, std::ios::binary);
    out << text;
}


// Guest registers live in locals of the function: the eight integer registers (x86_eax ...), the SSE registers
// (x86_xmmN, named so by the SSE emitter) and the MMX registers. The compiler keeps them in host registers instead of
// reloading and storing ctx fields, also across the compiler barrier of a backward jump (which only has to make guest
// memory reread). The locals go back to ctx before anything that may read the context (a call, an indirect or kernel
// call, a hook, a trap, cpuid, a string helper, a return) and are reloaded after it.
static bool IdentChar(char c) { return std::isalnum((unsigned char)c) || c == '_'; }

// end of the statement starting at p (the index after its ';'), skipping parentheses and string literals
static size_t StatementEnd(const std::string& s, size_t p) {
    int depth = 0;
    for (size_t i = p; i < s.size(); i++) {
        char c = s[i];
        if (c == '"') {
            for (i++; i < s.size() && s[i] != '"'; i++)
                if (s[i] == '\\') i++;
            continue;
        }
        if (c == '(') depth++;
        else if (c == ')') depth--;
        else if (c == ';' && depth == 0) return i + 1;
    }
    return std::string::npos;
}

static const char* const kGprs[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};

static int ZydisRegToGpr(ZydisRegister r) {
    switch (r) {
        case ZYDIS_REGISTER_AL: case ZYDIS_REGISTER_AH: case ZYDIS_REGISTER_AX: case ZYDIS_REGISTER_EAX: return 0;
        case ZYDIS_REGISTER_CL: case ZYDIS_REGISTER_CH: case ZYDIS_REGISTER_CX: case ZYDIS_REGISTER_ECX: return 1;
        case ZYDIS_REGISTER_DL: case ZYDIS_REGISTER_DH: case ZYDIS_REGISTER_DX: case ZYDIS_REGISTER_EDX: return 2;
        case ZYDIS_REGISTER_BL: case ZYDIS_REGISTER_BH: case ZYDIS_REGISTER_BX: case ZYDIS_REGISTER_EBX: return 3;
        case ZYDIS_REGISTER_SP: case ZYDIS_REGISTER_ESP: return 4;
        case ZYDIS_REGISTER_BP: case ZYDIS_REGISTER_EBP: return 5;
        case ZYDIS_REGISTER_SI: case ZYDIS_REGISTER_ESI: return 6;
        case ZYDIS_REGISTER_DI: case ZYDIS_REGISTER_EDI: return 7;
        default: return -1;
    }
}

bool CodeGen::NeedsBarrier(uint32_t t, uint32_t va) const {
    uint8_t written_gprs = 0;
    uint8_t mem_read_regs = 0;
    bool has_mem_read = false;
    bool has_global_read = false;
    for (uint32_t p = t; p < va;) {
        const Insn* info = an_.InsnAt(p);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!info || !an_.Decode(p, in, ops) || info->len == 0) return true;
        for (unsigned k = 0; k < in.operand_count; k++) {
            const auto& op = ops[k];
            if (op.type == ZYDIS_OPERAND_TYPE_MEMORY && (op.actions & ZYDIS_OPERAND_ACTION_MASK_READ)) {
                has_mem_read = true;
                int b = ZydisRegToGpr(op.mem.base);
                int idx = ZydisRegToGpr(op.mem.index);
                if (b < 0 && idx < 0) has_global_read = true;
                if (b >= 0) mem_read_regs |= uint8_t(1u << b);
                if (idx >= 0) mem_read_regs |= uint8_t(1u << idx);
            } else if (op.type == ZYDIS_OPERAND_TYPE_REGISTER && (op.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)) {
                int g = ZydisRegToGpr(op.reg.value);
                if (g >= 0) written_gprs |= uint8_t(1u << g);
            }
        }
        p += info->len;
    }
    if (!has_mem_read) return false;
    if (has_global_read) return true;
    // If every memory read's base/index register is modified in the loop (array/list walk), no spin-wait barrier needed
    return (mem_read_regs & ~written_gprs) != 0;
}

void CodeGen::ComputeRegSummaries(const std::vector<uint32_t>& funcs) {
    reg_summaries_.clear();
    std::unordered_map<uint32_t, std::vector<uint32_t>> callees;
    std::unordered_map<uint32_t, uint8_t> preserved;
    constexpr uint8_t kCalleeSaved = (1u << 3) | (1u << 5) | (1u << 6) | (1u << 7);  // ebx, ebp, esi, edi
    for (uint32_t f : funcs) {
        RegSummary s;
        s.gpr_read = uint8_t(1u << 4);
        s.gpr_clob = uint8_t(1u << 4);  // esp always touched by call/ret
        if (named_.count(f)) {
            reg_summaries_[f] = {0xFF, 0xFF, 0xFF, true};
            continue;
        }
        const std::vector<uint32_t> body = an_.Body(f);
        if (body.empty()) {
            reg_summaries_[f] = {0xFF, 0xFF, 0xFF, true};
            continue;
        }
        std::set<uint32_t> bset(body.begin(), body.end());
        std::set<uint32_t> targets;
        for (uint32_t va : body) {
            const Insn* in = an_.InsnAt(va);
            if (!in) continue;
            if (in->flow == Flow::Jcc || in->flow == Flow::Jmp) targets.insert(in->target);
            if (in->flow == Flow::JmpIndirect) {
                auto jt = an_.jump_tables.find(va);
                if (jt != an_.jump_tables.end()) targets.insert(jt->second.targets.begin(), jt->second.targets.end());
            }
        }
        bool conservative = false;
        bool has_tail_jmp = false;
        bool has_seh = false;
        auto& edges = callees[f];
        for (size_t bi = 0; bi < body.size(); bi++) {
            uint32_t va = body[bi];
            if (an_.cfg.hooks.count(va) || an_.setjmp_calls.count(va)) { conservative = true; break; }
            const Insn* info = an_.InsnAt(va);
            if (!info || info->flow == Flow::Invalid || info->flow == Flow::CallIndirect) {
                conservative = true;
                break;
            }
            if (info->flow == Flow::JmpIndirect && !an_.jump_tables.count(va)) {
                conservative = true;
                break;
            }
            if (info->flow == Flow::Call ||
                ((info->flow == Flow::Jmp || info->flow == Flow::Jcc) && !bset.count(info->target))) {
                if (info->flow != Flow::Call) has_tail_jmp = true;
                if (!an_.functions.count(info->target)) { conservative = true; break; }
                edges.push_back(info->target);
            }
            bool falls = info->flow == Flow::Normal || info->flow == Flow::Call || info->flow == Flow::Jcc;
            uint32_t next = va + info->len;
            uint32_t next_body = (bi + 1 < body.size()) ? body[bi + 1] : 0;
            if (falls && next_body != next && !bset.count(next)) {
                has_tail_jmp = true;
                if (an_.functions.count(next)) edges.push_back(next);
                else { conservative = true; break; }
            }
            ZydisDecodedInstruction in;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if (!an_.Decode(va, in, ops)) { conservative = true; break; }
            if (in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                ops[0].mem.segment == ZYDIS_REGISTER_FS)
                has_seh = true;
            if (in.mnemonic == ZYDIS_MNEMONIC_LDMXCSR) s.mxcsr = true;
            for (unsigned k = 0; k < in.operand_count; k++) {
                if (ops[k].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    ZydisRegister r = ops[k].reg.value;
                    int g = ZydisRegToGpr(r);
                    if (g >= 0) {
                        if (ops[k].actions & ZYDIS_OPERAND_ACTION_MASK_READ) s.gpr_read |= uint8_t(1u << g);
                        if (ops[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) s.gpr_clob |= uint8_t(1u << g);
                    } else if (r >= ZYDIS_REGISTER_XMM0 && r <= ZYDIS_REGISTER_XMM7) {
                        s.xmm |= uint8_t(1u << (r - ZYDIS_REGISTER_XMM0));
                    }
                } else if (ops[k].type == ZYDIS_OPERAND_TYPE_MEMORY) {
                    int g0 = ZydisRegToGpr(ops[k].mem.base);
                    if (g0 >= 0) s.gpr_read |= uint8_t(1u << g0);
                    int g1 = ZydisRegToGpr(ops[k].mem.index);
                    if (g1 >= 0) s.gpr_read |= uint8_t(1u << g1);
                }
            }
        }
        if (conservative || has_seh) {
            reg_summaries_[f] = {0xFF, 0xFF, 0xFF, true};
            continue;
        }
        // Detect push/pop-preserved callee-saved GPRs (ebx, ebp, esi, edi) when there are no external tail-jumps
        uint8_t pres = 0;
        if (!has_tail_jmp && body.front() == f) {
            uint8_t pushed = 0, written_before_push = 0;
            for (size_t i = 0; i < body.size(); i++) {
                uint32_t va = body[i];
                if (i > 0 && targets.count(va)) break;
                const Insn* info = an_.InsnAt(va);
                ZydisDecodedInstruction in;
                ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                if (!info || info->flow != Flow::Normal || !an_.Decode(va, in, ops)) break;
                if (in.mnemonic == ZYDIS_MNEMONIC_PUSH && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                    int g = ZydisRegToGpr(ops[0].reg.value);
                    if (g >= 0 && (kCalleeSaved & (1u << g)) && !(written_before_push & (1u << g)))
                        pushed |= uint8_t(1u << g);
                } else {
                    for (unsigned k = 0; k < in.operand_count; k++) {
                        if (ops[k].type == ZYDIS_OPERAND_TYPE_REGISTER && (ops[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)) {
                            int g = ZydisRegToGpr(ops[k].reg.value);
                            if (g >= 0) written_before_push |= uint8_t(1u << g);
                        }
                    }
                }
            }
            if (pushed) {
                uint8_t all_rets = pushed;
                int ret_count = 0;
                for (size_t i = 0; i < body.size(); i++) {
                    const Insn* info = an_.InsnAt(body[i]);
                    if (!info || info->flow != Flow::Ret) continue;
                    ret_count++;
                    uint8_t popped = 0, clob_after_pop = 0;
                    // Walk backward from ret through straight-line epilogue instructions
                    for (size_t j = i; j > 0;) {
                        --j;
                        const Insn* pi = an_.InsnAt(body[j]);
                        ZydisDecodedInstruction in;
                        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
                        if (!pi || pi->flow != Flow::Normal || body[j] + pi->len != body[j + 1] || !an_.Decode(body[j], in, ops))
                            break;
                        if (in.mnemonic == ZYDIS_MNEMONIC_POP && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER) {
                            int g = ZydisRegToGpr(ops[0].reg.value);
                            if (g >= 0 && (kCalleeSaved & (1u << g)) && !(clob_after_pop & (1u << g)))
                                popped |= uint8_t(1u << g);
                        } else if (in.mnemonic == ZYDIS_MNEMONIC_LEAVE && !(clob_after_pop & (1u << 5))) {
                            popped |= uint8_t(1u << 5);
                        } else {
                            for (unsigned k = 0; k < in.operand_count; k++) {
                                if (ops[k].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                                    (ops[k].actions & ZYDIS_OPERAND_ACTION_MASK_WRITE)) {
                                    int g = ZydisRegToGpr(ops[k].reg.value);
                                    if (g >= 0) clob_after_pop |= uint8_t(1u << g);
                                }
                            }
                        }
                        if (targets.count(body[j])) break;
                    }
                    all_rets &= popped;
                }
                if (ret_count > 0) pres = all_rets;
            }
        }
        preserved[f] = pres;
        s.gpr_clob &= uint8_t(~pres);
        reg_summaries_[f] = s;
    }
    // Fixed-point propagation over direct call/tail-jump edges
    bool changed = true;
    while (changed) {
        changed = false;
        for (uint32_t f : funcs) {
            RegSummary& dst = reg_summaries_[f];
            if (dst.gpr_read == 0xFF && dst.gpr_clob == 0xFF && dst.xmm == 0xFF && dst.mxcsr) continue;
            auto it = callees.find(f);
            if (it == callees.end()) continue;
            const uint8_t pres = preserved.count(f) ? preserved[f] : 0;
            for (uint32_t c : it->second) {
                const RegSummary& src = reg_summaries_[c];
                uint8_t ngr = uint8_t(dst.gpr_read | src.gpr_read);
                uint8_t ngc = uint8_t((dst.gpr_clob | src.gpr_clob) & ~pres);
                uint8_t nx = uint8_t(dst.xmm | src.xmm);
                bool nm = dst.mxcsr || src.mxcsr;
                if (ngr != dst.gpr_read || ngc != dst.gpr_clob || nx != dst.xmm || nm != dst.mxcsr) {
                    dst.gpr_read = ngr;
                    dst.gpr_clob = ngc;
                    dst.xmm = nx;
                    dst.mxcsr = nm;
                    changed = true;
                }
            }
        }
    }
}

static std::string PromoteRegs(const std::string& body, const std::set<std::string>& hooks,
                               const std::unordered_map<uint32_t, CodeGen::RegSummary>& summaries,
                               const CodeGen::LiveView& live, std::string& prologue) {
    bool xmm[8] = {}, mm[8] = {}, gpr[8] = {};
    bool any = false;
    for (size_t p = body.find("x86_xmm"); p != std::string::npos; p = body.find("x86_xmm", p + 1))
        if (std::isdigit((unsigned char)body[p + 7])) xmm[body[p + 7] - '0'] = any = true;
    for (size_t p = body.find("ctx.mm["); p != std::string::npos; p = body.find("ctx.mm[", p + 1))
        if (std::isdigit((unsigned char)body[p + 7])) mm[body[p + 7] - '0'] = any = true;
    for (int r = 0; r < 8; r++)
        for (size_t p = body.find(std::string("ctx.") + kGprs[r]); p != std::string::npos && !gpr[r];
             p = body.find(std::string("ctx.") + kGprs[r], p + 1))
            if (!IdentChar(body[p + 7])) gpr[r] = any = true;
    if (body.find("X86_PUSH32(") != std::string::npos) gpr[4] = any = true;  // the push macro moves esp
    // the MXCSR.FZ mask of SSE arithmetic: read at entry, after anything that may run ldmxcsr, and at ldmxcsr itself
    bool fz = body.find("x86_fz)") != std::string::npos;
    std::string body_fz = body;
    for (size_t p = body_fz.find("X86_FZ_RELOAD;"); p != std::string::npos; p = body_fz.find("X86_FZ_RELOAD;", p))
        body_fz.replace(p, 14, fz ? "x86_fz = x86_fzmask(ctx.mxcsr);" : "");
    if (!any) return body_fz;
    std::string save_mm, load_mm;
    if (fz) prologue += "\tuint32_t x86_fz = x86_fzmask(ctx.mxcsr);\n";
    uint8_t gpr_all = 0;
    for (int r = 0; r < 8; r++)
        if (gpr[r]) {
            if (r < 3 && !(live.in >> r & 1)) prologue += F("\tuint32_t x86_%s = %s;\n", kGprs[r], live.poison ? "0xDEAD2BADu" : "0");
            else prologue += F("\tuint32_t x86_%s = ctx.%s;\n", kGprs[r], kGprs[r]);
            gpr_all |= uint8_t(1u << r);
        }
    uint8_t xmm_all = 0;
    for (int i = 0; i < 8; i++) {
        if (xmm[i]) {
            if (!((live.in >> 8 | live.in >> 16 | live.in >> 24) >> i & 1))
                prologue += F("\tx86_v4u x86_xmm%d = {%s};\n", i, live.poison ? "0x7FC2DEADu, 0x7FC2DEADu, 0x7FC2DEADu, 0x7FC2DEADu" : "");
            else prologue += F("\tx86_v4u x86_xmm%d = x86_vu(ctx.xmm[%d]);\n", i, i);
            xmm_all |= uint8_t(1u << i);
        }
        if (mm[i]) {
            prologue += F("\tuint64_t x86_mm%d = ctx.mm[%d];\n", i, i);
            save_mm += F("ctx.mm[%d] = x86_mm%d; ", i, i);
            load_mm += F("x86_mm%d = ctx.mm[%d]; ", i, i);
        }
    }
    auto make_save = [&](uint8_t gmask, uint8_t xmask) {
        std::string r;
        for (int k = 0; k < 8; k++)
            if (gmask & (1u << k)) r += F("ctx.%s = x86_%s; ", kGprs[k], kGprs[k]);
        r += save_mm;
        for (int i = 0; i < 8; i++)
            if (xmask & (1u << i)) r += F("ctx.xmm[%d] = x86_xm(x86_xmm%d); ", i, i);
        return r;
    };
    auto make_load = [&](uint8_t gmask, uint8_t xmask, bool reload_fz) {
        std::string r;
        if (fz && reload_fz) r += "x86_fz = x86_fzmask(ctx.mxcsr); ";
        for (int k = 0; k < 8; k++)
            if (gmask & (1u << k)) r += F("x86_%s = ctx.%s; ", kGprs[k], kGprs[k]);
        r += load_mm;
        for (int i = 0; i < 8; i++)
            if (xmask & (1u << i)) r += F("x86_xmm%d = x86_vu(ctx.xmm[%d]); ", i, i);
        return r;
    };
    // registers to locals
    std::string s;
    s.reserve(body_fz.size() + body_fz.size() / 4);
    for (size_t i = 0; i < body_fz.size();) {
        if (body_fz.compare(i, 7, "ctx.mm[") == 0 && i + 8 < body_fz.size() && body_fz[i + 8] == ']') {
            s += "x86_mm";
            s += body_fz[i + 7];
            i += 9;
            continue;
        }
        if (body_fz.compare(i, 4, "ctx.") == 0 && (i == 0 || !IdentChar(body_fz[i - 1]))) {
            bool done = false;
            for (int r = 0; r < 8 && !done; r++)
                if (body_fz.compare(i + 4, 3, kGprs[r]) == 0 && i + 7 < body_fz.size() && !IdentChar(body_fz[i + 7])) {
                    s += "x86_";
                    s += kGprs[r];
                    i += 7;
                    done = true;
                }
            if (done) continue;
        }
        if (body_fz.compare(i, 11, "X86_PUSH32(") == 0 && (i == 0 || !IdentChar(body_fz[i - 1]))) {
            s += "X86_PUSHL(";
            i += 11;
            continue;
        }
        s += body_fz[i++];
    }
    // synchronise around every statement that hands ctx to other code
    auto starts_call = [&](size_t i, bool& is_hook) -> bool {
        is_hook = false;
        if (i > 0 && IdentChar(s[i - 1])) return false;
        static const char* names[] = {"x86_icall(ctx, base", "x86_icall_fast(ctx, base", "x86_kernel(ctx, base", "x86_trap(ctx,",
                                      "x86_priv(ctx,", "x86_cpuid(ctx)", "x86_rep_movs(ctx,", "x86_rep_stos(ctx,"};
        for (const char* n : names)
            if (s.compare(i, std::strlen(n), n) == 0) return true;
        if (s.compare(i, 4, "sub_") == 0 && i + 12 < s.size() && s.compare(i + 12, 11, "(ctx, base)") == 0) return true;
        for (const std::string& h : hooks)
            if (s.compare(i, h.size(), h) == 0 && s.compare(i + h.size(), 11, "(ctx, base)") == 0) {
                is_hook = true;
                return true;
            }
        return false;
    };
    // Look ahead from pos in straight-line code (no labels/branches) to see if an XMM is untouched before the next call/return.
    auto straight_line_xmm_used = [&](size_t pos) -> uint8_t {
        if (!xmm_all) return 0;
        uint8_t used = 0;
        for (size_t j = pos; j < s.size(); j++) {
            if (j == 0 || !IdentChar(s[j - 1])) {
                if (s.compare(j, 4, "loc_") == 0 || s.compare(j, 5, "goto ") == 0 || s.compare(j, 3, "if ") == 0 ||
                    s.compare(j, 7, "switch ") == 0)
                    return xmm_all;  // control-flow join/branch: reload all conservatively
                if (s.compare(j, 7, "return;") == 0) return used;
                bool ih = false;
                if (starts_call(j, ih)) return used;
                if (s.compare(j, 7, "x86_xmm") == 0 && j + 7 < s.size() && std::isdigit((unsigned char)s[j + 7]))
                    used |= uint8_t(1u << (s[j + 7] - '0'));
            }
        }
        return used;
    };
    // a live set (codegen_live.cpp) as the masks here; only eax, ecx and edx can be dead
    auto live_gprs = [](uint32_t set) { return uint8_t(set | 0xF8u); };
    auto live_xmms = [](uint32_t set) { return uint8_t(set >> 8 | set >> 16 | set >> 24); };
    // XBE_RECOMP_POISON: garbage in the registers found dead, in ctx and in the locals
    auto poison_ctx = [&](uint8_t gmask, uint8_t xmask) {
        std::string r;
        if (!live.poison) return r;
        for (int k = 0; k < 8; k++)
            if (gmask & (1u << k)) r += F("ctx.%s = 0xDEAD0BA%du; ", kGprs[k], k);
        for (int i = 0; i < 8; i++)
            if (xmask & (1u << i)) r += F("ctx.xmm[%d] = x86_xm(x86_v4u{0x7FC0DEADu, 0x7FC0DEADu, 0x7FC0DEADu, 0x7FC0DEADu}); ", i);
        return r;
    };
    auto poison_locals = [&](uint8_t gmask, uint8_t xmask) {
        std::string r;
        if (!live.poison) return r;
        for (int k = 0; k < 8; k++)
            if (gmask & (1u << k)) r += F("x86_%s = 0xDEAD1BA%du; ", kGprs[k], k);
        for (int i = 0; i < 8; i++)
            if (xmask & (1u << i)) r += F("x86_xmm%d = x86_v4u{0x7FC1DEADu, 0x7FC1DEADu, 0x7FC1DEADu, 0x7FC1DEADu}; ", i);
        return r;
    };
    uint32_t va = 0;  // the instruction the text at i belongs to, from the "// VA text" line before it
    std::string o;
    o.reserve(s.size() + s.size() / 2);
    uint8_t xmm_dirty = 0;  // conservative per-basic-block dirty mask (reset at entry, set to xmm_all at labels)
    for (size_t i = 0; i < s.size();) {
        if (s.compare(i, 4, "\t// ") == 0 && (i == 0 || s[i - 1] == '\n')) {  // not code: its text goes out as it is
            size_t e = s.find('\n', i);
            if (e == std::string::npos) e = s.size();
            va = uint32_t(std::strtoul(s.substr(i + 4, 8).c_str(), nullptr, 16));
            o.append(s, i, e - i);
            i = e;
            continue;
        }
        if (i == 0 || !IdentChar(s[i - 1])) {
            if (s.compare(i, 4, "loc_") == 0) {
                xmm_dirty = xmm_all;
            } else if (s.compare(i, 7, "x86_xmm") == 0 && i + 7 < s.size() && std::isdigit((unsigned char)s[i + 7])) {
                xmm_dirty |= uint8_t(1u << (s[i + 7] - '0'));
            }
        }
        bool is_hook = false;
        // a return: the esp adjustment first, then the registers go back
        for (const char* esp : {"x86_esp += ", "ctx.esp += "}) {
            if (s.compare(i, 11, esp) != 0 || (i > 0 && IdentChar(s[i - 1]))) continue;
            size_t e = StatementEnd(s, i);
            if (e != std::string::npos && s.compare(e, 8, " return;") == 0) {
                const uint8_t g = live_gprs(live.out), x = live_xmms(live.out);
                o += "{ " + s.substr(i, e - i) + " " + make_save(uint8_t(gpr_all & g), uint8_t(xmm_dirty & x)) +
                     poison_ctx(uint8_t(gpr_all & ~g), uint8_t(xmm_dirty & ~x)) + "return; }";
                i = e + 8;
                is_hook = true;  // consumed
                break;
            }
        }
        if (is_hook) continue;
        if (starts_call(i, is_hook)) {
            size_t e = StatementEnd(s, i);
            if (e != std::string::npos) {
                size_t line_start = s.rfind('\n', i);
                line_start = (line_start == std::string::npos) ? 0 : line_start + 1;
                size_t line_end = s.find('\n', e);
                if (line_end == std::string::npos) line_end = s.size();
                const bool in_cond = s.find("if (", line_start) < i;
                const bool is_tail = s.find("return;", e) < line_end;
                CodeGen::RegSummary cal{0xFF, 0xFF, 0xFF, true};
                if (!is_hook && !is_tail && s.compare(i, 4, "sub_") == 0 && i + 12 < s.size() &&
                    s.compare(i + 12, 11, "(ctx, base)") == 0) {
                    uint32_t target_va = uint32_t(std::strtoul(s.substr(i + 4, 8).c_str(), nullptr, 16));
                    auto it = summaries.find(target_va);
                    if (it != summaries.end()) cal = it->second;
                }
                // what the callee may read or pass through, and what is read here after the call
                uint32_t live_in = 0xFFFFFFFFu, live_after = 0xFFFFFFFFu;
                const bool direct = !is_hook && s.compare(i, 4, "sub_") == 0;
                const bool indirect = s.compare(i, 9, "x86_icall") == 0;
                bool known = false;
                if (live.facts && (direct || indirect)) {
                    if (is_tail) live_after = live.out;
                    else if (auto it = live.after.find(va); it != live.after.end()) {
                        live_after = it->second;
                        known = true;
                    }
                    if (indirect) {
                        live_in = live.icall.reads | (live.icall.passes & live_after);
                    } else if (auto it = live.facts->find(uint32_t(std::strtoul(s.substr(i + 4, 8).c_str(), nullptr, 16)));
                               it != live.facts->end()) {
                        live_in = it->second.reads | (it->second.passes & live_after);
                    }
                }
                const uint8_t touched = uint8_t(gpr_all & (cal.gpr_read | cal.gpr_clob));
                const uint8_t save_gpr = uint8_t(touched & live_gprs(live_in));
                const uint8_t clobbered = is_tail ? 0u : uint8_t(gpr_all & cal.gpr_clob);
                const uint8_t reload_gpr = uint8_t(clobbered & live_gprs(live_after));
                const uint8_t save_xmm = uint8_t(xmm_dirty & cal.xmm & live_xmms(live_in));
                std::string sv = make_save(save_gpr, save_xmm) +
                                 poison_ctx(uint8_t(touched & ~save_gpr), uint8_t(xmm_dirty & cal.xmm & ~save_xmm));
                // known to the pass: exactly what is read later; otherwise what the straight line shows
                uint8_t reload_mask = is_tail ? 0u
                                              : uint8_t(xmm_all & cal.xmm &
                                                        (known ? live_xmms(live_after) : straight_line_xmm_used(e)));
                std::string ld = make_load(reload_gpr, reload_mask, !is_tail && cal.mxcsr);
                if (known) ld += poison_locals(uint8_t(clobbered & ~reload_gpr), uint8_t(xmm_all & cal.xmm & ~reload_mask));
                if (is_hook) {
                    // "bool hook = name(ctx, base);" keeps its scope: no braces, the save goes before the declaration
                    size_t decl = o.rfind("bool hook = ");
                    if (decl != std::string::npos && decl + 12 == o.size()) o.insert(decl, sv);
                    else o += sv;
                    o += s.substr(i, e - i) + " " + ld;
                } else {
                    o += "{ " + sv + s.substr(i, e - i) + " " + ld + "}";
                }
                if (!in_cond) xmm_dirty &= uint8_t(~cal.xmm);
                i = e;
                continue;
            }
        }
        o += s[i++];
    }
    return o;
}

std::string CodeGen::EmitFunction(uint32_t entry) {
    entry_ = entry;
    pending_.valid = false;
    std::vector<uint32_t> body = an_.Body(entry);
    body_set_.clear();
    body_set_.insert(body.begin(), body.end());
    labels_.clear();
    // branch targets need labels, collect them before emitting so the peephole never spans one
    std::set<uint32_t> targets;
    for (uint32_t va : body) {
        const Insn* in = an_.InsnAt(va);
        if (!in) continue;
        if (in->flow == Flow::Jcc || in->flow == Flow::Jmp) targets.insert(in->target);
        if (in->flow == Flow::JmpIndirect) {
            auto jt = an_.jump_tables.find(va);
            if (jt != an_.jump_tables.end()) targets.insert(jt->second.targets.begin(), jt->second.targets.end());
        }
    }
    for (size_t i = 0; i < body.size(); i++) {
        const Insn* in = an_.InsnAt(body[i]);
        if (!in) continue;
        uint32_t next = body[i] + in->len;
        bool falls = in->flow == Flow::Normal || in->flow == Flow::Call || in->flow == Flow::CallIndirect || in->flow == Flow::Jcc;
        if (falls && (i + 1 >= body.size() || body[i + 1] != next)) targets.insert(next);
    }
    if (!an_.cfg.hooks.empty()) {
        ret_bytes_ = RetBytes(body);
        for (uint32_t va : body)
            for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it)
                for (auto* x : {&it->second.on_true, &it->second.on_false})
                    if (x->set && !x->ret) targets.insert(x->to);
    }
    x87_static_ = false;
    if (an_.cfg.x87_static_stack) {
        std::string why;
        x87_static_ = X87Plan(body, why);
        if (x87_static_ || !why.empty()) x87_funcs_++;
        if (x87_static_) x87_static_funcs_++;
        else if (!why.empty()) {
            x87_fallback_[why]++;
            if (why != "few x87 instructions per call") x87_fallback_funcs_.push_back(entry);  // the ones it could not do
        }
    }
    body_.clear();
    if (body.empty()) Line(F("\tx86_trap(ctx, 0x%X, \"function was not decoded\");", entry));
    for (size_t i = 0; i < body.size(); i++) {
        uint32_t va = body[i];
        if ((targets.count(va) && va != entry) || (va == entry && body.front() != entry)) {
            Line(F("loc_%08X:", va));
            pending_.valid = false;
        }
        if (!an_.cfg.hooks.empty()) EmitHooks(va, false);
        for (auto [it, e] = an_.cfg.inlines.equal_range(va); it != e; ++it) Line("\t" + it->second);
        const Insn* info = an_.InsnAt(va);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!info || info->flow == Flow::Invalid || !an_.Decode(va, in, ops)) {
            if (x87_static_) {
                x87_depth_ = x87_.at(va).in;
                x87_dirty_ = x87_.at(va).dirty_in;
            }
            Line(F("\t%sx86_trap(ctx, 0x%X, \"undecodable instruction\");", X87Out().c_str(), va));
            pending_.valid = false;
            continue;
        }
        Line("\t// " + F("%08X ", va) + Text(va, in, ops));
        uint32_t next_body = i + 1 < body.size() ? body[i + 1] : 0;
        if (x87_static_) {
            x87_depth_ = x87_.at(va).in;
            x87_dirty_ = x87_.at(va).dirty_in;
        }
        EmitInsn(va, in, ops, next_body);
        if (!an_.cfg.hooks.empty()) EmitHooks(va, true);
        bool falls = info->flow == Flow::Normal || info->flow == Flow::Call || info->flow == Flow::CallIndirect ||
                     info->flow == Flow::Jcc;
        uint32_t next = va + info->len;
        if (falls && next_body != next) {
            if (x87_static_) {
                x87_depth_ = x87_.at(va).out;
                x87_dirty_ = x87_.at(va).dirty_out;
            }
            if (an_.InsnAt(next) || an_.functions.count(next))
                Line("\t" + Target(next));
            else
                Line(F("\t%sx86_trap(ctx, 0x%X, \"fell off decoded code\");", X87Out().c_str(), next));
        }
    }
    // a function that registers an SEH frame (mov fs:[0], ...) may be where a C++ catch resumes: the CRT's jump to
    // the continuation throws X86Resume, caught by the innermost such frame whose stack holds the resume esp
    bool seh = false;
    for (uint32_t va : body) {
        if (an_.setjmp_calls.count(va)) seh = true;  // a longjmp resumes after the call, in this frame
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (an_.Decode(va, in, ops) && in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
            ops[0].mem.segment == ZYDIS_REGISTER_FS && ops[0].mem.base == ZYDIS_REGISTER_NONE &&
            ops[0].mem.index == ZYDIS_REGISTER_NONE && ops[0].mem.disp.value == 0)
            seh = true;
    }
    // Skip X86_LOAD_FLAGS() when the straight-line entry block overwrites all 5 flags (or returns) before any read.
    bool needs_load_flags = true;
    if (!seh && !body.empty() && body.front() == entry) {
        constexpr uint32_t kAllFlags =
            ZYDIS_CPUFLAG_CF | ZYDIS_CPUFLAG_PF | ZYDIS_CPUFLAG_ZF | ZYDIS_CPUFLAG_SF | ZYDIS_CPUFLAG_OF;
        uint32_t written = 0;
        for (size_t i = 0; i < body.size(); i++) {
            uint32_t va = body[i];
            if (i > 0 && targets.count(va)) break;
            if (an_.cfg.hooks.count(va)) break;
            const Insn* info = an_.InsnAt(va);
            ZydisDecodedInstruction in;
            ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
            if (!info || !an_.Decode(va, in, ops) || !in.cpu_flags) break;
            if ((in.cpu_flags->tested & kAllFlags & ~written) != 0) break;
            if (info->flow == Flow::Ret) {
                needs_load_flags = false;
                break;
            }
            if (info->flow != Flow::Normal) break;
            written |= (in.cpu_flags->modified | in.cpu_flags->set_0 | in.cpu_flags->set_1) & kAllFlags;
            if ((written & kAllFlags) == kAllFlags) {
                needs_load_flags = false;
                break;
            }
        }
    }
    bool uses_fcmp = body_.find(" fa = a; fb = b;") != std::string::npos;
    std::string out;
    out += F("X86_FUNC(__imp__%s) {\n", FuncName(entry).c_str());
    if (seh) out += "\tconst uint32_t x86_frame = ctx.esp;\n\ttry {\n";
    if (needs_load_flags)
        out += "\tX86_LOAD_FLAGS();\n\tuint32_t ca = 0, cb = 0;\n\t(void)ca; (void)cb;\n";
    else
        out += "\tuint32_t cf = 0, zf = 0, sf = 0, of = 0, pf = 0; (void)cf; (void)zf; (void)sf; (void)of; (void)pf;\n"
               "\tuint32_t ca = 0, cb = 0;\n\t(void)ca; (void)cb;\n";
    if (uses_fcmp) out += "\tfloat fa = 0, fb = 0;\n\t(void)fa; (void)fb;\n";
    std::set<std::string> hook_names;
    for (auto& [hva, h] : an_.cfg.hooks) hook_names.insert(h.call);
    std::string prologue;
    LiveView live;
    if (!live_.empty()) {
        live.facts = &live_;
        live.icall = live_icall_;
        live.out = live_.at(entry).out;
        live.in = live_.at(entry).reads | (live_.at(entry).passes & live.out);
        LiveBody lb = DecodeLive(entry);
        SolveLive(lb, live.out);
        for (size_t i = 0; i < lb.va.size(); i++)
            if (lb.insns[i].call != LiveInsn::None) live.after[lb.va[i]] = lb.live_out[i];
        const char* poison = std::getenv("XBE_RECOMP_POISON");
        live.poison = poison && *poison == '1';
    }
    body_ = PromoteRegs(body_, hook_names, reg_summaries_, live, prologue);
    out += prologue;
    if (x87_static_) out += X87Prologue();
    // code below the entry (a shared tail reached by a jump) is emitted first, so enter by label
    bool entry_first = !body.empty() && body.front() == entry;
    if (!entry_first) out += F("\tgoto loc_%08X;\n", entry);
    if (labels_.count(entry) && entry_first) out += F("loc_%08X:;\n", entry);
    out += body_;
    if (seh) out += "\t} catch (const X86Resume& r) {\n\t\tif (r.esp >= x86_frame) throw;\n\t\tx86_resume_in(ctx, base, r, x86_frame);\n\t}\n";
    out += "}\n";
    if (an_.cfg.trace.count(entry))
        out += F("X86_TRACED_FUNC(%s, __imp__%s, 0x%XU)\n\n", FuncName(entry).c_str(), FuncName(entry).c_str(), entry);
    else  // weak, so a host function of the same name replaces it
        out += F("X86_WEAK_ALIAS(%s, __imp__%s)\n\n", FuncName(entry).c_str(), FuncName(entry).c_str());
    return out;
}

int CodeGen::RetBytes(const std::vector<uint32_t>& body) const {
    int n = -1;
    for (uint32_t va : body) {
        const Insn* i = an_.InsnAt(va);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!i || i->flow != Flow::Ret) continue;
        if (!an_.Decode(va, in, ops)) return -1;
        int k = in.operand_count_visible && ops[0].type == ZYDIS_OPERAND_TYPE_IMMEDIATE ? int(ops[0].imm.value.u) : 0;
        if (n >= 0 && n != k) return -1;
        n = k;
    }
    return n;
}

bool CodeGen::CheckHooks(const std::vector<uint32_t>& funcs) const {
    bool ok = true;
    auto fail = [&](const Hook& h, uint32_t f, const char* why) {
        std::fprintf(stderr, "[[hook]] %s at %08X%s: %s\n", h.call.c_str(), h.at, f ? F(" in %s", FuncName(f).c_str()).c_str() : "",
                     why);
        ok = false;
    };
    std::set<uint32_t> placed;
    for (uint32_t f : funcs) {
        std::vector<uint32_t> body = an_.Body(f);
        std::set<uint32_t> in(body.begin(), body.end());
        for (uint32_t va : body)
            for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it) {
                const Hook& h = it->second;
                Flow flow = an_.InsnAt(va)->flow;
                placed.insert(va);
                if (h.after && flow != Flow::Normal && flow != Flow::Call && flow != Flow::CallIndirect)
                    fail(h, f, "after = true on a control transfer");
                for (auto* x : {&h.on_true, &h.on_false}) {
                    if (x->ret && RetBytes(body) < 0)
                        fail(h, f, "\"ret\" needs a function with one ret form, name an address instead");
                    if (x->set && !x->ret && !in.count(x->to)) fail(h, f, "jump target is not an instruction of the function");
                }
            }
    }
    std::map<std::string, bool> kind;
    for (auto& [va, h] : an_.cfg.hooks) {
        if (!placed.count(va)) fail(h, 0, "not an instruction in a recompiled function");
        bool ident = !h.call.empty() && !std::isdigit((unsigned char)h.call[0]);
        for (char c : h.call) ident &= std::isalnum((unsigned char)c) || c == '_';
        if (!ident) fail(h, 0, "call is not an identifier");
        if (auto [k, fresh] = kind.emplace(h.call, h.Returns()); !fresh && k->second != h.Returns())
            fail(h, 0, "call used both with and without on_true/on_false");
    }
    return ok;
}

// the hook sees guest flags in ctx and may change them, so they are stored before and reloaded after
void CodeGen::EmitHooks(uint32_t va, bool after) {
    for (auto [it, e] = an_.cfg.hooks.equal_range(va); it != e; ++it) {
        const Hook& h = it->second;
        if (h.after != after) continue;
        auto leave = [&](const Hook::Exit& x) {
            if (x.ret) return F("ctx.esp += %d; return;", 4 + ret_bytes_);  // return address plus the ret n bytes
            return ((x.to <= va && va - x.to <= 64) ? std::string("X86_BARRIER(); ") : std::string()) + Target(x.to);
        };
        Line("\tX86_SAVE_FLAGS();");
        std::string reload = "cf = ctx.cf; zf = ctx.zf; sf = ctx.sf; of = ctx.of; pf = ctx.pf;";
        if (!h.Returns()) {
            Line(F("\t%s(ctx, base); %s", h.call.c_str(), reload.c_str()));
        } else {
            std::string s = F("\t{ bool hook = %s(ctx, base); %s", h.call.c_str(), reload.c_str());
            if (h.on_true.set) s += " if (hook) { " + leave(h.on_true) + " }";
            if (h.on_false.set) s += (h.on_true.set ? " else { " : " if (!hook) { ") + leave(h.on_false) + " }";
            Line(s + " }");
        }
        pending_.valid = false;
    }
}

bool CodeGen::Run() {
    std::vector<uint32_t> funcs(an_.functions.begin(), an_.functions.end());
    std::sort(funcs.begin(), funcs.end());
    if (!an_.cfg.hooks.empty() && !CheckHooks(funcs)) return false;
    for (auto& [va, code] : an_.cfg.inlines)
        if (!an_.InsnAt(va)) {
            std::fprintf(stderr, "[[inline]] at %08X: not an instruction\n", va);
            return false;
        }

    // symbols the host binds to by name; one missing from this image gets a placeholder address whose
    // recompiled body traps, so the host override still links
    std::string syms = "#pragma once\n";
    syms += F("#define IMAGE_XBE \"%s\"\n", fs::path(an_.cfg.xbe_path).filename().string().c_str());
    std::vector<uint32_t> absent;
    std::map<std::string, uint32_t> functions = an_.cfg.symbols;
    functions.insert(an_.cfg.names.begin(), an_.cfg.names.end());
    std::string ids;   // [xbe] named: every name, for xdk/hle.h
    std::string rows;  // and its address in this image, exported as X86Symbols
    for (auto& [name, va] : functions) {
        uint32_t a = va ? va : 0xFFFF0000u + uint32_t(absent.size());
        if (!va) absent.push_back(a);
        syms += F("#define SYM_%s %08X\n#define HAS_%s %d\n", name.c_str(), a, name.c_str(), va ? 1 : 0);
        if (!an_.cfg.named) continue;
        auto [at, fresh] = named_.emplace(a, name);
        if (!fresh) {
            std::fprintf(stderr, "[xbe] named: %s and %s are one function, %08X\n", at->second.c_str(), name.c_str(), a);
            return false;
        }
        ids += " \\\n\tX(" + name + ")";
        rows += F("\t{\"%s\", 0x%Xu},\n", name.c_str(), a);
    }
    for (auto& [name, va] : an_.cfg.data) {
        syms += F("#define SYM_%s %08X\n#define HAS_%s %d\n", name.c_str(), va, name.c_str(), va ? 1 : 0);
        ids += " \\\n\tX(" + name + ")";
        rows += F("\t{\"%s\", 0x%Xu},\n", name.c_str(), va);
    }
    if (an_.cfg.named) syms += "#define IMAGE_NAMED 1\n#define IMAGE_SYMBOLS(X)" + ids + "\n";
    for (auto& [name, v] : an_.cfg.layout) syms += F("#define XDK_%s 0x%X\n", name.c_str(), v);
    // argument maps, one X(name, location...) row each; xdk/hle.h makes the table
    if (!an_.cfg.abi.empty()) {
        syms += "#define IMAGE_ABI(X)";
        for (auto& [name, locs] : an_.cfg.abi) {
            syms += " \\\n\tX(" + name;
            for (auto& l : locs) syms += ", " + l;
            syms += ")";
        }
        syms += "\n";
    }
    WriteIfChanged(out_ / "image_symbols.h", syms);

    // shared declarations
    std::string shared = "#pragma once\n#include \"cpu/x86_ops.h\"\n\n";
    for (uint32_t f : funcs) shared += F("X86_EXTERN_FUNC(%s);\n", FuncName(f).c_str());
    for (uint32_t f : absent) shared += F("X86_EXTERN_FUNC(%s);\n", FuncName(f).c_str());
    std::map<std::string, bool> hooks;
    for (auto& [va, h] : an_.cfg.hooks) hooks.emplace(h.call, h.Returns());
    for (auto& [name, returns] : hooks)
        shared += F("X86_HOST_API %s %s(X86Context& ctx, uint8_t* base);\n", returns ? "bool" : "void", name.c_str());
    WriteIfChanged(out_ / "x86_recomp_shared.h", shared);

    // the executable exports the hooks under their C++ names (app/game_code.cpp includes this)
    std::string hook_exports = "#pragma once\n";
    for (auto& [name, returns] : hooks) {
        const char* result = returns ? "_N" : "X";
        hook_exports += F("#pragma comment(linker, \"/EXPORT:?%s@@YA%sAEAUX86Context@@PEAE@Z\")\n", name.c_str(), result);
    }
    WriteIfChanged(out_ / "hook_exports.h", hook_exports);

    ComputeRegSummaries(funcs);
    if (const char* off = std::getenv("XBE_RECOMP_NO_LIVENESS"); !off || *off != '1') ComputeLiveness(funcs);

    // partition by instruction count so the files compile in similar time
    size_t total = 0;
    std::vector<size_t> weight(funcs.size());
    for (size_t i = 0; i < funcs.size(); i++) {
        weight[i] = an_.Body(funcs[i]).size() + 8;
        total += weight[i];
    }
    uint32_t parts = std::max<uint32_t>(1, an_.cfg.partitions);
    size_t per = total / parts + 1;
    size_t fi = 0;
    for (uint32_t p = 0; p < parts; p++) {
        std::string text = "#include \"x86_recomp_shared.h\"\n\n";
        size_t acc = 0;
        while (fi < funcs.size() && (acc < per || p == parts - 1)) {
            text += EmitFunction(funcs[fi]);
            acc += weight[fi];
            fi++;
        }
        WriteIfChanged(out_ / F("x86_recomp.%u.cpp", p), text);
    }

    std::string map = "#include \"x86_recomp_shared.h\"\n\n";
    uint32_t lo = 0xFFFFFFFF, hi = 0;
    for (auto& s : an_.img.sections) {
        bool code = false;
        for (auto& n : an_.cfg.code_sections) code |= s.name == n;
        for (auto& pfx : an_.cfg.code_prefixes) code |= s.name.rfind(pfx, 0) == 0;
        if (!code) continue;
        lo = std::min(lo, s.va);
        hi = std::max(hi, s.va + s.rsize);
    }
    map += F("const uint32_t X86CodeBase = 0x%Xu;\nconst uint32_t X86CodeEnd = 0x%Xu;\n", lo, hi);
    map += F("const uint32_t X86ImageBase = 0x%Xu;\nconst uint32_t X86ImageEnd = 0x%Xu;\n", an_.img.base,
             an_.img.base + an_.img.image_size);
    map += F("const uint32_t X86EntryPoint = 0x%Xu;\nconst uint32_t X86KernelThunk = 0x%Xu;\n\n", an_.img.entry,
             an_.img.kernel_thunk);
    map += "const X86FuncMapping X86FuncMappings[] = {\n";
    for (uint32_t f : funcs) map += F("\t{0x%Xu, %s},\n", f, FuncName(f).c_str());
    map += "\t{0, nullptr},\n};\n";
    map += "\nconst uint32_t X86Continuations[] = {\n";
    for (uint32_t c : an_.continuations) map += F("\t0x%Xu,\n", c);
    map += "\t0,\n};\n";
    if (an_.cfg.named) map += "\nconst X86Symbol X86Symbols[] = {\n" + rows + "\t{nullptr, 0},\n};\n";
    for (uint32_t f : absent) {
        map += F("\nX86_FUNC(__imp__%s) { x86_trap(ctx, 0x%Xu, \"not in this image\"); }\n", FuncName(f).c_str(), f);
        map += F("X86_WEAK_ALIAS(%s, __imp__%s)\n", FuncName(f).c_str(), FuncName(f).c_str());
    }
    WriteIfChanged(out_ / "x86_func_mapping.cpp", map);

    // the game code DLL exports its tables and each recompiled body (one name a function: PE allows 65535); the
    // executable's import library also takes a function's own name, for the calls it makes where it has no override.
    // Without [xbe] library (ports that link the game code into the executable) there is no DLL and no .def
    if (!an_.cfg.library.empty()) {
        std::string library = F("LIBRARY %s\nEXPORTS\n", an_.cfg.library.c_str());
        std::string exports;
        std::string aliases;
        for (const char* table : {"X86FuncMappings", "X86Continuations", "X86CodeBase", "X86CodeEnd", "X86EntryPoint"})
            exports += F("    %s DATA\n", table);
        if (an_.cfg.named) exports += "    X86Symbols DATA\n";
        for (const std::vector<uint32_t>* list : {&funcs, &absent}) {
            for (uint32_t f : *list) {
                std::string name = FuncName(f);
                exports += F("    __imp__%s\n", name.c_str());
                aliases += F("    %s == __imp__%s\n", name.c_str(), name.c_str());
            }
        }
        WriteIfChanged(out_ / "exports.def", library + exports);
        WriteIfChanged(out_ / "imports.def", library + exports + aliases);
    }

    std::string stats = F("functions %zu\ninstructions %zu\n", funcs.size(), insn_count_);
    if (an_.cfg.x87_static_stack) {
        stats += F("x87 functions %zu, static stack %zu\n", x87_funcs_, x87_static_funcs_);
        for (auto& [why, n] : x87_fallback_) stats += F("x87 dynamic (%s) %zu\n", why.c_str(), n);
        for (uint32_t f : x87_fallback_funcs_) stats += F("x87 dynamic %s\n", FuncName(f).c_str());
    }
    for (auto& [k, v] : unimpl_) stats += F("unimplemented %s %zu\n", k.c_str(), v);
    WriteIfChanged(out_ / "x86_recomp_stats.txt", stats);
    std::fprintf(stderr, "%s", stats.c_str());
    return true;
}
