// Whole-program liveness of the volatile guest registers (eax, ecx, edx, xmm0 to xmm7), for PromoteRegs: a register
// nobody reads before writing it again need not go back to ctx at a return or before a call, nor come back after one.
// Compiled x86 code leaves all of them dead at nearly every return, and each store is one the Switch's CPU pays for.
//
// It follows the machine code, not the calling convention, so functions with their own register arguments or results
// (link time code generation, hand written code) come out right: each function has the registers it may read before it
// writes them (reads), those that may come through it unchanged (passes) and those a caller may read after it returns
// (out), grown to a fixed point over direct calls, tail calls and, as one set for all targets, indirect calls. What is
// live before a call is what the callee reads, and what passes through it if it is live after this call. An SSE register has three parts, lane 0, lane 1 and lanes 2
// and 3, since movlps and movhps load one half each, and cvtsi2ss and movss between registers keep the upper lanes of registers that hold nothing.
// The callee saved registers and esp are always live here; PromoteRegs treats them as before.
#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "codegen.h"

namespace {
constexpr uint32_t kAll = 0xFFFFFFFFu;
constexpr uint32_t kGprBits = 0xFFu;
constexpr uint32_t kXmmBits = 0xFFFFFF00u;
constexpr uint32_t kResult = 1u << 0 | 1u << 2;  // eax, edx: what host code may take from a guest function

uint32_t Low(int x) { return 1u << (8 + x); }
uint32_t Second(int x) { return 1u << (16 + x); }
uint32_t High(int x) { return 1u << (24 + x); }

int Xmm(const ZydisDecodedOperand& o) {
    if (o.type != ZYDIS_OPERAND_TYPE_REGISTER) return -1;
    ZydisRegister r = o.reg.value;
    return r >= ZYDIS_REGISTER_XMM0 && r <= ZYDIS_REGISTER_XMM7 ? int(r - ZYDIS_REGISTER_XMM0) : -1;
}

int Gpr(ZydisRegister r, bool& whole) {
    whole = r >= ZYDIS_REGISTER_EAX && r <= ZYDIS_REGISTER_EDI;
    ZydisRegister full = ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LEGACY_32, r);
    return full >= ZYDIS_REGISTER_EAX && full <= ZYDIS_REGISTER_EDI ? int(full - ZYDIS_REGISTER_EAX) : -1;
}
}  // namespace

// instructions compiled code for a flat address space does not have: a function with one is data read as code
static bool Nonsense(const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) {
    switch (in.mnemonic) {
        case ZYDIS_MNEMONIC_AAA: case ZYDIS_MNEMONIC_AAD: case ZYDIS_MNEMONIC_AAM: case ZYDIS_MNEMONIC_AAS:
        case ZYDIS_MNEMONIC_DAA: case ZYDIS_MNEMONIC_DAS: case ZYDIS_MNEMONIC_ARPL: case ZYDIS_MNEMONIC_BOUND:
        case ZYDIS_MNEMONIC_LES: case ZYDIS_MNEMONIC_LDS: case ZYDIS_MNEMONIC_INTO: case ZYDIS_MNEMONIC_SALC:
            return true;
        case ZYDIS_MNEMONIC_CALL: case ZYDIS_MNEMONIC_JMP:
            return in.meta.branch_type == ZYDIS_BRANCH_TYPE_FAR;
        case ZYDIS_MNEMONIC_PUSH: case ZYDIS_MNEMONIC_POP:
            return ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                   ZydisRegisterGetClass(ops[0].reg.value) == ZYDIS_REGCLASS_SEGMENT;
        default: return false;
    }
}

// reads and writes of one instruction
static void Effects(const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops, CodeGen::LiveInsn& li) {
    const int d = in.operand_count > 0 ? Xmm(ops[0]) : -1, s = in.operand_count > 1 ? Xmm(ops[1]) : -1;
    const bool same = in.operand_count > 1 && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                      ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER && ops[0].reg.value == ops[1].reg.value;
    const bool zero_gpr = same && (in.mnemonic == ZYDIS_MNEMONIC_XOR || in.mnemonic == ZYDIS_MNEMONIC_SUB);
    for (unsigned k = 0; k < in.operand_count; k++) {
        const auto& o = ops[k];
        bool whole = false;
        if (o.type == ZYDIS_OPERAND_TYPE_MEMORY) {
            for (ZydisRegister r : {o.mem.base, o.mem.index})
                if (int g = Gpr(r, whole); g >= 0) li.use |= 1u << g;
        } else if (o.type == ZYDIS_OPERAND_TYPE_REGISTER) {
            int g = Gpr(o.reg.value, whole);
            if (g < 0) continue;
            if ((o.actions & ZYDIS_OPERAND_ACTION_MASK_READ) && !zero_gpr) li.use |= 1u << g;
            // bsf and bsr leave the register as it was when the source is 0
            const bool keeps = in.mnemonic == ZYDIS_MNEMONIC_BSF || in.mnemonic == ZYDIS_MNEMONIC_BSR;
            if ((o.actions & ZYDIS_OPERAND_ACTION_WRITE) && whole && !keeps) li.kill |= 1u << g;  // a part, or maybe: no kill
        }
    }
    const bool rep = in.attributes & (ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE);
    if (rep && !(d >= 0 || s >= 0)) li.kill = 0;  // a count of 0 writes nothing
    if (d < 0 && s < 0) return;
    auto half = [&](int x) { return x >= 0 ? Low(x) | Second(x) : 0u; };  // lanes 0 and 1
    auto high = [&](int x) { return x >= 0 ? High(x) : 0u; };
    auto both = [&](int x) { return half(x) | high(x); };
    auto low = [&](int x) { return x >= 0 ? Low(x) : 0u; };
    switch (in.mnemonic) {
        case ZYDIS_MNEMONIC_MOVSS:
            if (d >= 0 && s >= 0) {
                li.copy_d = d;
                li.copy_s = s;
            } else if (d >= 0) {
                li.kill |= both(d);
            } else {
                li.use |= low(s);
            }
            return;
        case ZYDIS_MNEMONIC_MOVAPS:
        case ZYDIS_MNEMONIC_MOVUPS:
            if (d >= 0 && s >= 0) {
                li.copy_d = d;
                li.copy_s = s;
                li.copy_high = true;
            } else if (d >= 0) {
                li.kill |= both(d);
            } else {
                li.use |= both(s);
            }
            return;
        case ZYDIS_MNEMONIC_ADDSS:
        case ZYDIS_MNEMONIC_SUBSS:
        case ZYDIS_MNEMONIC_MULSS:
        case ZYDIS_MNEMONIC_DIVSS:
        case ZYDIS_MNEMONIC_MINSS:
        case ZYDIS_MNEMONIC_MAXSS:
        case ZYDIS_MNEMONIC_CMPSS:
        case ZYDIS_MNEMONIC_COMISS:
        case ZYDIS_MNEMONIC_UCOMISS:
            li.use |= low(d) | low(s);
            return;
        case ZYDIS_MNEMONIC_SQRTSS:
        case ZYDIS_MNEMONIC_RCPSS:
        case ZYDIS_MNEMONIC_RSQRTSS:
            li.kill |= low(d);
            li.use |= low(s);
            return;
        case ZYDIS_MNEMONIC_CVTSI2SS:
            li.kill |= low(d);
            return;
        case ZYDIS_MNEMONIC_CVTSS2SI:
        case ZYDIS_MNEMONIC_CVTTSS2SI:
            li.use |= low(s);
            return;
        case ZYDIS_MNEMONIC_MOVLPS:  // a load or a store of lanes 0 and 1
            li.kill |= half(d);
            li.use |= half(s);
            return;
        case ZYDIS_MNEMONIC_MOVHPS:  // of lanes 2 and 3
            li.kill |= high(d);
            li.use |= high(s);
            return;
        case ZYDIS_MNEMONIC_MOVLHPS:
            li.kill |= high(d);
            li.use |= half(s);
            return;
        case ZYDIS_MNEMONIC_MOVHLPS:
            li.kill |= half(d);
            li.use |= high(s);
            return;
        case ZYDIS_MNEMONIC_XORPS:
            if (d == s) {
                li.kill |= both(d);
                return;
            }
            [[fallthrough]];
        case ZYDIS_MNEMONIC_ANDPS:
        case ZYDIS_MNEMONIC_ORPS:
        case ZYDIS_MNEMONIC_ADDPS:
        case ZYDIS_MNEMONIC_SUBPS:
        case ZYDIS_MNEMONIC_MULPS:
        case ZYDIS_MNEMONIC_DIVPS:
        case ZYDIS_MNEMONIC_MINPS:
        case ZYDIS_MNEMONIC_MAXPS:
            li.lanes_d = d;  // each lane of d from the same lanes of d and s: andps for an absolute value is a scalar one
            li.lanes_s = s;
            return;
        default: break;
    }
    li.use |= both(d) | both(s);  // anything else: reads what it names and ends nothing
}

// the integer registers an [[inline]] statement reads as ctx.eax ...; false if it uses ctx in any other way
static bool InlineReads(const std::string& code, uint32_t& regs) {
    static const char* const names[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
    regs = 0;
    for (size_t p = code.find("ctx"); p != std::string::npos; p = code.find("ctx", p + 3)) {
        int g = 0;
        while (g < 8 && code.compare(p + 3, 4, std::string(".") + names[g]) != 0) g++;
        if (g == 8) return false;
        regs |= 1u << g;
    }
    return true;
}

uint32_t CodeGen::LiveBefore(const LiveInsn& li, uint32_t after) const {
    uint32_t live = after;
    if (li.copy_d >= 0) {
        const uint32_t dl = Low(li.copy_d), d1 = Second(li.copy_d), dh = High(li.copy_d);
        uint32_t r = live & ~(li.copy_high ? dl | d1 | dh : dl);
        if (live & dl) r |= Low(li.copy_s);
        if (li.copy_high && (live & d1)) r |= Second(li.copy_s);
        if (li.copy_high && (live & dh)) r |= High(li.copy_s);
        return r;
    }
    if (li.lanes_d >= 0) {
        uint32_t r = live | li.use;
        if (li.lanes_s >= 0)
            for (auto part : {Low, Second, High})
                if (live & part(li.lanes_d)) r |= part(li.lanes_s);
        return r;
    }
    switch (li.call) {
        case LiveInsn::None: break;
        case LiveInsn::Direct: {
            const LiveFacts& g = live_.at(li.callee);
            return g.reads | (g.passes & after) | li.use;
        }
        case LiveInsn::Indirect: return live_icall_.reads | (live_icall_.passes & after) | li.use;
        case LiveInsn::Kernel: return kGprBits | (after & kXmmBits);  // host code: reads no SSE register
    }
    return (live & ~li.kill) | li.use;
}

// The function's instructions with their successors, and the live sets at each for the facts known so far.
CodeGen::LiveBody CodeGen::DecodeLive(uint32_t f) const {
    LiveBody b;
    b.va = an_.Body(f);
    std::unordered_map<uint32_t, int> at;
    for (size_t i = 0; i < b.va.size(); i++) at[b.va[i]] = int(i);
    b.insns.resize(b.va.size());
    b.live_in.assign(b.va.size(), 0);
    b.live_out.assign(b.va.size(), 0);
    auto it = at.find(f);
    b.entry = it == at.end() ? -1 : it->second;
    auto edge = [&](LiveInsn& li, uint32_t t) {
        auto e = at.find(t);
        if (e != at.end()) li.succ.push_back(e->second);
        else if (live_.count(t)) li.tails.push_back(t);
        else if (an_.InsnAt(t)) li.leaves = true;  // emitted as an indirect jump
        // anything else is a trap
    };
    for (size_t i = 0; i < b.va.size(); i++) {
        const uint32_t va = b.va[i];
        LiveInsn& li = b.insns[i];
        const Insn* info = an_.InsnAt(va);
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        if (!info || info->flow == Flow::Invalid || info->flow == Flow::Stop || !an_.Decode(va, in, ops))
            continue;  // emitted as a trap, which does not return: nothing is read after it
        Effects(in, ops, li);
        b.data |= Nonsense(in, ops);
        // A setjmp returns a second time with eax and the saved registers set by the longjmp; by its C convention the
        // code after it takes nothing from ecx, edx or an SSE register, so it needs nothing special here.
        for (auto [h, e] = an_.cfg.hooks.equal_range(va); h != e; ++h) {
            (h->second.after ? li.after : li.before) |= h->second.reads_sse ? kAll : kGprBits;
            for (auto* x : {&h->second.on_true, &h->second.on_false})
                if (x->ret) li.ret = true;
                else if (x->set) edge(li, x->to);
        }
        for (auto [c, e] = an_.cfg.inlines.equal_range(va); c != e; ++c)
            if (uint32_t r; InlineReads(c->second, r)) li.before |= r;
            else li.unknown = true;
        if (in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
            ops[0].mem.segment == ZYDIS_REGISTER_FS)
            b.seh = true;
        const uint32_t next = va + info->len;
        const bool thunk = in.operand_count && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                           ops[0].mem.base == ZYDIS_REGISTER_NONE && ops[0].mem.index == ZYDIS_REGISTER_NONE &&
                           uint32_t(ops[0].mem.disp.value) >= an_.img.kernel_thunk &&
                           uint32_t(ops[0].mem.disp.value) < an_.img.kernel_thunk + 0x400;
        switch (info->flow) {
            case Flow::Normal: edge(li, next); break;
            case Flow::Jcc:
                edge(li, info->target);
                edge(li, next);
                break;
            case Flow::Jmp: edge(li, info->target); break;
            case Flow::Call:
                if (info->target != next) {
                    li.call = live_.count(info->target) ? LiveInsn::Direct : LiveInsn::Indirect;
                    li.callee = info->target;
                }
                edge(li, next);
                break;
            case Flow::CallIndirect:
                li.call = thunk ? LiveInsn::Kernel : LiveInsn::Indirect;
                edge(li, next);
                break;
            case Flow::JmpIndirect: {
                auto jt = an_.jump_tables.find(va);
                if (jt != an_.jump_tables.end())
                    for (uint32_t t : jt->second.targets) edge(li, t);
                li.leaves = jt == an_.jump_tables.end();  // a jump table's default is never taken
                // an unread switch table jumps into code that shares this function's registers; a jump through a
                // register or a vtable slot is a tail call
                if (jt == an_.jump_tables.end() && ops[0].type == ZYDIS_OPERAND_TYPE_MEMORY &&
                    ops[0].mem.index != ZYDIS_REGISTER_NONE)
                    li.unknown = true;
                break;
            }
            case Flow::Ret: li.ret = true; break;
            default: li.unknown = true; break;
        }
    }
    return b;
}

void CodeGen::SolveLive(LiveBody& b, uint32_t out) const {
    for (bool changed = true; changed;) {
        changed = false;
        for (size_t i = b.insns.size(); i-- > 0;) {
            const LiveInsn& li = b.insns[i];
            uint32_t after = b.live_out[i];
            for (int s : li.succ) after |= b.live_in[s];
            for (uint32_t t : li.tails) after |= live_.at(t).reads | (live_.at(t).passes & out);
            if (li.ret) after |= out;
            after |= li.after;
            if (li.leaves) after |= live_icall_.reads | (live_icall_.passes & out);
            // a hook may return from the function or jump in it, with the registers as they are
            uint32_t skipped = 0;
            if (li.before) skipped = after;
            const uint32_t before = b.live_in[i] | li.before | skipped | (li.unknown ? kAll : LiveBefore(li, after));
            if (li.unknown) after = kAll;
            if (after != b.live_out[i] || before != b.live_in[i]) {
                b.live_out[i] = after;
                b.live_in[i] = before;
                changed = true;
            }
        }
    }
}

void CodeGen::ComputeLiveness(const std::vector<uint32_t>& funcs) {
    live_.clear();
    live_icall_ = {};
    live_icall_.out = kResult;
    for (uint32_t f : funcs) live_[f] = {};
    // functions host code replaces or calls by name: it may take any integer register, and their results
    std::set<uint32_t> host;
    for (auto* names : {&an_.cfg.symbols, &an_.cfg.names})
        for (auto& [name, va] : *names)
            if (live_.count(va)) host.insert(va);
    // functions an indirect call or jump can reach: their address is somewhere in the image, in data or an instruction
    std::set<uint32_t> indirect(an_.continuations.begin(), an_.continuations.end());
    indirect.insert(an_.img.entry);
    const std::vector<uint8_t>& file = an_.img.file;
    for (size_t o = 0; o + 4 <= file.size(); o++)
        if (uint32_t v = an_.img.U32(uint32_t(o)); live_.count(v)) indirect.insert(v);

    std::vector<LiveBody> bodies;
    bodies.reserve(funcs.size());
    for (uint32_t f : funcs) bodies.push_back(DecodeLive(f));
    // An entry the code before it runs or branches into is a label inside a function (a constant that looks like its
    // address made it an entry): nothing calls that through a pointer.
    for (const LiveBody& b : bodies)
        for (size_t i = 0; i < b.insns.size(); i++) {
            const Insn* info = an_.InsnAt(b.va[i]);
            if (!info || info->flow == Flow::Call || info->flow == Flow::CallIndirect) continue;
            const uint32_t next = b.va[i] + info->len;
            if (info->flow == Flow::Normal || info->flow == Flow::Jcc) indirect.erase(next);
            if (info->flow == Flow::Jcc) indirect.erase(info->target);
        }
    // So is one in the middle of a 16 byte block with no padding or return before it, and the padding itself (lea and
    // mov of a register to itself). A function that is data read as code is not called at all.
    for (const LiveBody& b : bodies) {
        if (b.entry < 0) continue;
        ZydisDecodedInstruction in;
        ZydisDecodedOperand ops[ZYDIS_MAX_OPERAND_COUNT];
        const uint32_t f = b.va[b.entry];
        const bool ok = an_.Decode(f, in, ops);
        const bool pad = ok && in.operand_count > 1 && ops[0].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                         ((in.mnemonic == ZYDIS_MNEMONIC_LEA && ops[1].mem.base == ops[0].reg.value &&
                           ops[1].mem.index == ZYDIS_REGISTER_NONE && ops[1].mem.disp.value == 0) ||
                          (in.mnemonic == ZYDIS_MNEMONIC_MOV && ops[1].type == ZYDIS_OPERAND_TYPE_REGISTER &&
                           ops[1].reg.value == ops[0].reg.value));
        if (pad || b.data) indirect.erase(f);
    }
    std::erase_if(indirect, [&](uint32_t f) {
        const int64_t o = an_.img.Offset(f - 3);
        if (!(f & 15) || o < 0) return false;
        const uint8_t* p = file.data() + o;  // the three bytes before it: cc or 90 (padding), c3 (ret), c2 n 00 (ret n)
        return p[2] != 0xCC && p[2] != 0x90 && p[2] != 0xC3 && !(p[0] == 0xC2 && p[2] == 0);
    });
    indirect.insert(an_.continuations.begin(), an_.continuations.end());
    indirect.insert(an_.img.entry);
    int rounds = 0;
    bool changed = true;
    auto grow = [&](uint32_t& set, uint32_t more) {
        if ((set | more) == set) return;
        set |= more;
        changed = true;
    };
    // what each function reads (live at its entry with nothing live at its returns) and lets through (live there only
    // with everything live at its returns)
    std::vector<LiveBody> through = bodies;
    if (const char* list = std::getenv("XBE_RECOMP_LIVE_INDIRECT"))  // the functions taken as reached through pointers
        if (FILE* f = std::fopen(list, "w")) {
            for (uint32_t va : indirect) std::fprintf(f, "%X\n", va);
            std::fclose(f);
        }
    for (; changed; rounds++) {
        changed = false;
        for (size_t k = funcs.size(); k-- > 0;) {
            const uint32_t f = funcs[k];
            LiveFacts& facts = live_[f];
            LiveBody &r = bodies[k], &t = through[k];
            SolveLive(r, 0);
            SolveLive(t, kAll);
            grow(facts.reads, r.entry < 0 ? kAll : r.live_in[r.entry]);
            grow(facts.passes, t.entry < 0 ? kAll : t.live_in[t.entry]);
            if (host.count(f)) {
                grow(facts.reads, kGprBits);
                grow(facts.passes, kAll);
            }
            if (indirect.count(f)) {
                grow(live_icall_.reads, facts.reads);
                grow(live_icall_.passes, facts.passes);
            }
        }
    }
    through.clear();
    if (const char* why = std::getenv("XBE_RECOMP_LIVE_WHY")) {  // function:bit, the path to the instruction that reads it
        char* rest = nullptr;
        uint32_t f = uint32_t(std::strtoul(why, &rest, 16));
        const uint32_t bit = 1u << std::strtoul(rest + 1, nullptr, 10);
        std::set<uint32_t> seen;
        while (seen.insert(f).second) {
            const LiveBody& b = bodies[size_t(std::lower_bound(funcs.begin(), funcs.end(), f) - funcs.begin())];
            std::vector<int> todo{b.entry};
            std::set<int> walked;
            uint32_t next = 0;
            while (!todo.empty() && !next) {
                int i = todo.back();
                todo.pop_back();
                if (i < 0 || !walked.insert(i).second || !(b.live_in[i] & bit)) continue;
                const LiveInsn& li = b.insns[i];
                if (li.unknown || ((li.use | li.before) & bit) || li.call == LiveInsn::Indirect || li.copy_d >= 0)
                    std::fprintf(stderr, "why: %08X in %08X%s\n", b.va[i], f, li.call == LiveInsn::Indirect ? " (indirect)" : li.copy_d >= 0 ? " (copy)" : "");
                if (li.call == LiveInsn::Direct && (live_.at(li.callee).reads & bit)) next = li.callee;
                for (uint32_t t : li.tails)
                    if (live_.at(t).reads & bit) next = t;
                if (next) std::fprintf(stderr, "why: %08X in %08X goes to %08X\n", b.va[i], f, next);
                for (int n : li.succ) todo.push_back(n);
            }
            if (!next) break;
            f = next;
        }
    }
    // what is read after each function's returns
    for (changed = true; changed; rounds++) {
        changed = false;
        for (size_t k = funcs.size(); k-- > 0;) {
            const uint32_t f = funcs[k];
            LiveBody& b = bodies[k];
            LiveFacts& facts = live_[f];
            if (indirect.count(f)) grow(facts.out, live_icall_.out);
            if (host.count(f)) grow(facts.out, kResult);
            SolveLive(b, facts.out);
            if (b.seh) grow(live_icall_.out, facts.out);  // a catch block returns to this function's callers
            for (size_t i = 0; i < b.insns.size(); i++) {
                const LiveInsn& li = b.insns[i];
                if (li.call == LiveInsn::Direct) grow(live_.at(li.callee).out, b.live_out[i]);
                if ((li.call == LiveInsn::Indirect || li.leaves) && !b.data) grow(live_icall_.out, li.leaves ? facts.out : b.live_out[i]);
                for (uint32_t t : li.tails) grow(live_.at(t).out, facts.out);
            }
        }
    }
    size_t dead[3] = {}, none = 0;
    for (auto& [f, facts] : live_) {
        for (int r = 0; r < 3; r++) dead[r] += !(facts.out >> r & 1);
        none += !(facts.out & kXmmBits);
    }
    std::fprintf(stderr,
                 "liveness: %d rounds, %zu functions (%zu reached indirectly); dead at return: eax %zu ecx %zu edx %zu, "
                 "every xmm %zu; indirect calls read %08X, leave %08X\n",
                 rounds, live_.size(), indirect.size(), dead[0], dead[1], dead[2], none, live_icall_.reads, live_icall_.out);
}
