// One guest thread's CPU: ARMv7 code recompiled to the phone's own ARM64 by dynarmic.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include "space.h"

struct Fault { u32 pc = 0, addr = 0; enum Kind { None, Memory, Undefined, Breakpoint } kind = None; bool write = false; };

class Cpu {
public:
    // onSvc runs between guest instructions with registers up to date and may change all of them, pc included.
    using Svc = std::function<void(Cpu&, u32 imm)>;
    Cpu(Space& s, size_t slot, Svc svc);
    ~Cpu();
    void reuse(Svc svc);           // back to power-on state for another thread of the same space, keeping the code translated so far
    u32& r(int i); u32 cpsr() const; void setCpsr(u32 v);
    u32* vfp(); u32 fpscr() const; void setFpscr(u32 v);
    void jump(u32 pc);             // honours the Thumb bit
    // Reads in [base, base+size) come from fn. The range must be left unmapped.
    using Magic = std::function<u32(u32 off)>;
    void setMagic(u32 base, u32 size, Magic fn);
    void setTls(u32 v);            // TPIDRURO, read with mrc p15,0,rX,c13,c0,3
    // Runs until stop() or a fault. Returns the fault, kind None if stopped.
    Fault run();
    void stop();                   // from any thread
    void invalidate(u32 a, u32 len);
    std::string dump() const;
    static constexpr size_t kSlots = 512;
    struct Impl;
private:
    std::unique_ptr<Impl> p_;
};
