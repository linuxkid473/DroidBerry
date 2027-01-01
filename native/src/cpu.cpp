#include "cpu.h"
#include <dynarmic/interface/A32/a32.h>
#include <dynarmic/interface/A32/config.h>
#include <dynarmic/interface/A32/coprocessor.h>
#include <mutex>
#include <dynarmic/interface/exclusive_monitor.h>
#include <cstdio>
namespace A32 = Dynarmic::A32;
using Dynarmic::HaltReason;

static Dynarmic::ExclusiveMonitor& monitor() { static Dynarmic::ExclusiveMonitor m(Cpu::kSlots); return m; }

// The code of a program is translated once and used by all its threads, so everything here serves whichever thread asks.
struct Cp15 final : A32::Coprocessor {
    using C = A32::CoprocReg;
    static u64 barrier(void*, u32, u32) { std::atomic_thread_fence(std::memory_order_seq_cst); return 0; }
    std::optional<Callback> CompileInternalOperation(bool, unsigned, C, C, C, unsigned) override { return std::nullopt; }
    CallbackOrAccessOneWord CompileSendOneWord(bool two, unsigned o1, C n, C m, unsigned o2) override {
        if (!two && o1 == 0 && n == C::C7) return Callback{barrier, nullptr};             // CP15 DMB/DSB/ISB
        if (!two && o1 == 0 && n == C::C13 && m == C::C0 && o2 == 2) return A32::ThreadRegPointer(1);
        return std::monostate{};
    }
    CallbackOrAccessTwoWords CompileSendTwoWords(bool, unsigned, C) override { return std::monostate{}; }
    CallbackOrAccessOneWord CompileGetOneWord(bool two, unsigned o1, C n, C m, unsigned o2) override {
        if (!two && o1 == 0 && n == C::C13 && m == C::C0) { if (o2 == 3) return A32::ThreadRegPointer(0); if (o2 == 2) return A32::ThreadRegPointer(1); }
        return std::monostate{};
    }
    CallbackOrAccessTwoWords CompileGetTwoWords(bool, unsigned, C) override { return std::monostate{}; }
    std::optional<Callback> CompileLoadWords(bool, bool, C, std::optional<u8>) override { return std::nullopt; }
    std::optional<Callback> CompileStoreWords(bool, bool, C, std::optional<u8>) override { return std::nullopt; }
};

struct Cpu::Impl final {
    Space& s; Svc svc; Cpu* self; size_t slot = 0; static thread_local Impl* now;
    std::unique_ptr<A32::Jit> jit; Fault fault; std::atomic<bool> stopReq{false}; u32 mBase = 0, mSize = 0; Magic magic;
    Impl(Space& sp, Svc f, Cpu* c) : s(sp), svc(std::move(f)), self(c) {}

    // These run only when the direct access faulted, or for exclusive accesses.
    void bad(u32 a, bool w) {
        if (fault.kind == Fault::None) fault = {jit->Regs()[15], a, Fault::Memory, w};
        jit->HaltExecution(HaltReason::MemoryAbort);
    }
    template <class T> T rd(u32 a) {
        if (a - mBase < mSize) { u64 v = magic((a - mBase) & ~3u) | (sizeof(T) == 8 ? (u64)magic(((a - mBase) & ~3u) + 4) << 32 : 0); v >>= (a & 3) * 8; if (sizeof(T) < 8) v &= (1ull << (8 * sizeof(T) % 64)) - 1; asm volatile("" : "+r"(v)); return (T)v; }  // the JIT expects narrow results zero-extended
        if (!s.check(a, sizeof(T), P_READ)) { bad(a, false); return 0; } return s.rd<T>(a); }
    template <class T> void wr(u32 a, T v) { if (!s.check(a, sizeof(T), P_WRITE)) { bad(a, true); return; } s.wr<T>(a, v); }
    template <class T> bool cas(u32 a, T v, T e) {
        if (!s.check(a, sizeof(T), P_WRITE)) { bad(a, true); return true; }
        return __atomic_compare_exchange_n(s.host<T>(a), &e, v, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    std::optional<u32> MemoryReadCode(u32 a) { if (!s.check(a, 4, P_READ)) return std::nullopt; return s.rd<u32>(a); }
    u8 MemoryRead8(u32 a) { return rd<u8>(a); }
    u16 MemoryRead16(u32 a) { return rd<u16>(a); }
    u32 MemoryRead32(u32 a) { return rd<u32>(a); }
    u64 MemoryRead64(u32 a) { return rd<u64>(a); }
    void MemoryWrite8(u32 a, u8 v) { wr(a, v); }
    void MemoryWrite16(u32 a, u16 v) { wr(a, v); }
    void MemoryWrite32(u32 a, u32 v) { wr(a, v); }
    void MemoryWrite64(u32 a, u64 v) { wr(a, v); }
    bool MemoryWriteExclusive8(u32 a, u8 v, u8 e) { return cas(a, v, e); }
    bool MemoryWriteExclusive16(u32 a, u16 v, u16 e) { return cas(a, v, e); }
    bool MemoryWriteExclusive32(u32 a, u32 v, u32 e) { return cas(a, v, e); }
    bool MemoryWriteExclusive64(u32 a, u64 v, u64 e) { return cas(a, v, e); }
    void InterpreterFallback(u32 pc, size_t) { fault = {pc, pc, Fault::Undefined}; jit->HaltExecution(); }
    void CallSVC(u32 imm) { svc(*self, imm); }
    void ExceptionRaised(u32 pc, A32::Exception e) {
        using E = A32::Exception;
        if (e == E::NoExecuteFault) fault = {pc, pc, Fault::Memory};
        else if (e == E::Breakpoint) fault = {pc, pc, Fault::Breakpoint};
        else if (e == E::UndefinedInstruction || e == E::UnpredictableInstruction || e == E::DecodeError) fault = {pc, pc, Fault::Undefined};
        else return;
        jit->HaltExecution();
    }
};
thread_local Cpu::Impl* Cpu::Impl::now = nullptr;
struct Router final : A32::UserCallbacks {
    static Cpu::Impl& c() { return *Cpu::Impl::now; }
    std::optional<u32> MemoryReadCode(u32 a) override { return c().MemoryReadCode(a); }
    u8 MemoryRead8(u32 a) override { return c().MemoryRead8(a); } u16 MemoryRead16(u32 a) override { return c().MemoryRead16(a); } u32 MemoryRead32(u32 a) override { return c().MemoryRead32(a); } u64 MemoryRead64(u32 a) override { return c().MemoryRead64(a); }
    void MemoryWrite8(u32 a, u8 v) override { c().MemoryWrite8(a, v); } void MemoryWrite16(u32 a, u16 v) override { c().MemoryWrite16(a, v); } void MemoryWrite32(u32 a, u32 v) override { c().MemoryWrite32(a, v); } void MemoryWrite64(u32 a, u64 v) override { c().MemoryWrite64(a, v); }
    bool MemoryWriteExclusive8(u32 a, u8 v, u8 e) override { return c().MemoryWriteExclusive8(a, v, e); } bool MemoryWriteExclusive16(u32 a, u16 v, u16 e) override { return c().MemoryWriteExclusive16(a, v, e); }
    bool MemoryWriteExclusive32(u32 a, u32 v, u32 e) override { return c().MemoryWriteExclusive32(a, v, e); } bool MemoryWriteExclusive64(u32 a, u64 v, u64 e) override { return c().MemoryWriteExclusive64(a, v, e); }
    void InterpreterFallback(u32 pc, size_t n) override { c().InterpreterFallback(pc, n); } void CallSVC(u32 imm) override { c().CallSVC(imm); } void ExceptionRaised(u32 pc, A32::Exception e) override { c().ExceptionRaised(pc, e); }
    void AddTicks(u64) override {} u64 GetTicksRemaining() override { return ~0ull; }
};

Cpu::Cpu(Space& s, size_t slot, Svc svc) : p_(new Impl(s, std::move(svc), this)) {
    static Router router; static auto cp15 = std::make_shared<Cp15>(); A32::UserConfig c{}; p_->slot = slot;
    c.callbacks = &router; c.current_processor_id = [] { return Impl::now->slot; }; c.global_monitor = &monitor();
    { static std::mutex m; std::lock_guard<std::mutex> l(m); if (!s.code) s.code = A32::MakeSharedCode(); c.shared_code = std::static_pointer_cast<A32::SharedCode>(s.code); }
    c.arch_version = A32::ArchVersion::v7;
    c.fastmem_pointer = reinterpret_cast<uintptr_t>(s.base());
    c.fastmem_exclusive_access = false;       // two processes share memory at different host addresses
    c.enable_cycle_counting = false; c.always_little_endian = true; c.define_unpredictable_behaviour = true;
    c.code_cache_size = 128u << 20; c.coprocessors[15] = cp15;
    p_->jit = std::make_unique<A32::Jit>(c);
    setCpsr(0x10);
}
Cpu::~Cpu() = default;
u32& Cpu::r(int i) { return p_->jit->Regs()[i]; }
u32 Cpu::cpsr() const { return p_->jit->Cpsr(); }
void Cpu::setCpsr(u32 v) { p_->jit->SetCpsr(v); }
u32* Cpu::vfp() { return p_->jit->ExtRegs().data(); }
u32 Cpu::fpscr() const { return p_->jit->Fpscr(); }
void Cpu::setFpscr(u32 v) { p_->jit->SetFpscr(v); }
void Cpu::jump(u32 pc) { setCpsr((cpsr() & ~0x20u) | ((pc & 1) ? 0x20u : 0)); r(15) = pc & ~((pc & 1) ? 1u : 3u); }
void Cpu::setMagic(u32 b, u32 n, Magic f) { p_->mBase = b; p_->mSize = n; p_->magic = std::move(f); }
void Cpu::reuse(Svc svc) { p_->svc = std::move(svc); p_->fault = {}; p_->stopReq = false; p_->jit->ClearHalt(HaltReason::MemoryAbort); p_->jit->ClearHalt(); p_->jit->ClearExclusiveState(); p_->jit->Regs().fill(0); p_->jit->ExtRegs().fill(0); p_->jit->SetFpscr(0); p_->jit->ThreadRegs() = {}; setCpsr(0x10); }
void Cpu::setTls(u32 v) { p_->jit->ThreadRegs()[0] = v; }
void Cpu::invalidate(u32 a, u32 len) { p_->jit->InvalidateCacheRange(a, len); }
void Cpu::stop() { p_->stopReq = true; p_->jit->HaltExecution(); }
Fault Cpu::run() {
    Impl::now = p_.get(); p_->fault = {};
    while (!p_->stopReq && p_->fault.kind == Fault::None) p_->jit->Run();
    p_->jit->ClearHalt(HaltReason::MemoryAbort); p_->jit->ClearHalt();
    p_->stopReq = false;
    return p_->fault;
}
std::string Cpu::dump() const {
    std::string o; char b[96]; auto& g = p_->jit->Regs();
    for (int i = 0; i < 16; i++) { snprintf(b, sizeof b, "r%-2d=%08x%s", i, g[i], i % 4 == 3 ? "\n" : "  "); o += b; }
    snprintf(b, sizeof b, "cpsr=%08x pc in %s, lr in ", cpsr(), p_->s.describe(g[15]).c_str()); o += b;
    return o + p_->s.describe(g[14]);
}
