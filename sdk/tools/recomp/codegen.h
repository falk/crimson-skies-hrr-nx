#pragma once
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <unordered_map>

#include "analysis.h"

class CodeGen {
public:
    CodeGen(const Analysis& an, std::filesystem::path out) : an_(an), out_(std::move(out)) {}
    bool Run();

private:
    struct Op {
        const ZydisDecodedOperand* o = nullptr;
        std::string ea;  // name of the address temp when memory
    };

    std::string EmitFunction(uint32_t entry);
    bool CheckHooks(const std::vector<uint32_t>& funcs) const;
    int RetBytes(const std::vector<uint32_t>& body) const;  // the one ret n of a body, or -1
    void EmitHooks(uint32_t va, bool after);
    void EmitInsn(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops, uint32_t next_body);

    // operand helpers
    std::string RegRead(ZydisRegister r) const;
    std::string RegWrite(ZydisRegister r, const std::string& v) const;
    std::string AddrExpr(const ZydisDecodedOperand& o, bool with_segment = true) const;
    std::string MemAddrExpr(const ZydisDecodedOperand& o) const;
    std::string Read(const ZydisDecodedOperand& o, const std::string& ea) const;
    std::string Write(const ZydisDecodedOperand& o, const std::string& ea, const std::string& v) const;
    std::string Mem(unsigned bits, const std::string& ea) const;
    std::string CType(unsigned bits, bool is_signed = false) const;

    std::string Cond(ZydisMnemonic m);
    std::string Target(uint32_t t);  // goto or tail call
    bool NeedsBarrier(uint32_t t, uint32_t va) const;
    std::string Hex(uint32_t v) const;
    std::string FuncName(uint32_t va) const;
    void Line(const std::string& s) { body_ += s; body_ += '\n'; }
    void Unimpl(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    std::string Text(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops) const;

    // instruction groups
    bool EmitInteger(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitString(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitX87(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitSse(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);
    bool EmitMmx(uint32_t va, const ZydisDecodedInstruction& in, const ZydisDecodedOperand* ops);

    const Analysis& an_;
    std::filesystem::path out_;
    std::string body_;
    uint32_t entry_ = 0;
    std::set<uint32_t> body_set_;
    std::set<uint32_t> labels_;
    // cmp/test/comiss peephole: the operands of the last compare, in ca/cb (integer) or fa/fb (comiss/ucomiss)
    struct Pending {
        bool valid = false;
        bool is_test = false;
        unsigned bits = 32;
        bool is_float = false;
    } pending_;
    std::map<uint32_t, std::string> named_;  // [xbe] named: the functions named for their symbol
    std::map<std::string, size_t> unimpl_;
    size_t insn_count_ = 0;
    int ret_bytes_ = -1;

    // Static x87 stack (codegen_x87.cpp): in a function where the stack depth relative to entry is known at every
    // instruction, st(i) is a local double (x87_fN, N the ring slot relative to the base x87_T) and the control word
    // the local x87_cw; they go back to ctx before anything that may read it and are reloaded after.
    struct X87Point {
        int in = 0, out = 0;              // depth before and after the instruction
        uint16_t dirty_in = 0, dirty_out = 0;  // changed since the last sync: slots (bits 0-7), control word (8), TOP (9)
        bool sync = false;                // a call or an instruction that sets TOP: out is a new base
    };
    bool X87Plan(const std::vector<uint32_t>& body, std::string& why);
    std::string X87Out() const;  // locals to ctx at the current point (x87_depth_, x87_dirty_), "" without the plan
    std::string X87In(int depth) const;  // ctx to locals after a call, the depth after it given
    std::string X87Prologue() const;
    void X87Check(uint32_t va, const std::string& emitted) const;  // the instruction kept to the plan
    static std::string X87BeforeTraps(const std::string& emitted, const std::string& out);  // out before each x86_trap and x86_priv
    bool x87_static_ = false;
    std::map<uint32_t, X87Point> x87_;
    uint8_t x87_used_ = 0;  // slots the function may touch
    int x87_depth_ = 0;
    uint16_t x87_dirty_ = 0;
    size_t x87_funcs_ = 0, x87_static_funcs_ = 0;
    std::map<std::string, size_t> x87_fallback_;  // reason -> functions
    std::vector<uint32_t> x87_fallback_funcs_;

    // Whole-program inter-procedural register summary (used by PromoteRegs to elide dead ctx spills around direct calls)
public:
    struct RegSummary {
        uint8_t gpr_read = 0;   // bits 0..7: GPRs the callee may read (including push/pop saves)
        uint8_t gpr_clob = 0;   // bits 0..7: GPRs whose exit value may differ from entry value
        uint8_t xmm = 0;        // bits 0..7: xmm0..xmm7 touched
        bool mxcsr = false;     // may execute ldmxcsr
    };

    // Liveness of eax, ecx, edx and the SSE registers (codegen_live.cpp). Sets: bits 0-7 the integer registers,
    // 8-15 lane 0 of xmm0-7, 16-23 lane 1, 24-31 lanes 2 and 3
    struct LiveFacts {
        uint32_t reads = 0;   // read before written, from the entry on
        uint32_t passes = 0;  // may still hold the caller's value at a return
        uint32_t out = 0;  // read by some caller after a return
    };
    struct LiveInsn {
        uint32_t use = 0, kill = 0;
        uint32_t before = 0, after = 0;  // read by an [[inline]] or a hook ahead of it, by a hook after it
        int copy_d = -1, copy_s = -1;  // a move between SSE registers: the source is live if the destination is
        bool copy_high = false;
        int lanes_d = -1, lanes_s = -1;  // packed arithmetic
        enum Call : uint8_t { None, Direct, Indirect, Kernel } call = None;
        bool ret = false, leaves = false, unknown = false;
        uint32_t callee = 0;
        std::vector<int> succ;
        std::vector<uint32_t> tails;  // functions it jumps to
    };
    struct LiveBody {
        std::vector<uint32_t> va;
        std::vector<LiveInsn> insns;
        std::vector<uint32_t> live_in, live_out;
        int entry = -1;
        bool seh = false, data = false;
    };
    // what PromoteRegs needs of it for one function
    struct LiveView {
        const std::unordered_map<uint32_t, LiveFacts>* facts = nullptr;
        LiveFacts icall;  // of the functions an indirect call can reach, together
        uint32_t in = 0xFFFFFFFFu, out = 0xFFFFFFFFu;  // live at the entry, and at the returns
        std::unordered_map<uint32_t, uint32_t> after;  // a call's address -> live after it
        bool poison = false;  // fill what is skipped with garbage, to find a wrong answer (XBE_RECOMP_POISON=1)
    };

private:
    void ComputeLiveness(const std::vector<uint32_t>& funcs);
    LiveBody DecodeLive(uint32_t f) const;
    void SolveLive(LiveBody& b, uint32_t out) const;
    uint32_t LiveBefore(const LiveInsn& li, uint32_t after) const;
    std::unordered_map<uint32_t, LiveFacts> live_;
    LiveFacts live_icall_;
    void ComputeRegSummaries(const std::vector<uint32_t>& funcs);
    std::unordered_map<uint32_t, RegSummary> reg_summaries_;
};
