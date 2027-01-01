#include "kernel.h"
#include "gpu.h"
#include "elf.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <algorithm>
#include <thread>
#ifdef __ANDROID__
#include <android/log.h>
#endif
namespace q {
void logf(const char* f, ...) {
    va_list a; va_start(a, f); char b[2048]; vsnprintf(b, sizeof b, f, a); va_end(a);
    static const auto t0 = std::chrono::steady_clock::now(); fprintf(stderr, "[k] %7.3f %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), b);
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_INFO, "bb10k", b);
#endif
}
static u64 clk(clockid_t c) { timespec t; clock_gettime(c, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }
u64 nowNs() { return clk(CLOCK_REALTIME); } u64 monoNs() { return clk(CLOCK_MONOTONIC); }
int fromHost(int e) {
    if (e >= 0 && e <= 34) return e;
    switch (e) { case EDEADLK: return EDEADLK_; case ENAMETOOLONG: return ENAMETOOLONG_; case ENOSYS: return ENOSYS_; case ENOTEMPTY: return ENOTEMPTY_; case ELOOP: return ELOOP_; case EOPNOTSUPP: return ENOTSUP_; case ETIMEDOUT: return ETIMEDOUT_; }
    return EIO_;
}
u32 total(const Iovs& v) { u32 n = 0; for (auto& i : v) n += i.n; return n; }
u32 copyIov(const Iovs& d, u32 doff, const Iovs& s, u32 soff, u32 max) {
    size_t di = 0, si = 0; u32 done = 0;
    while (di < d.size() && doff >= d[di].n) doff -= d[di++].n;
    while (si < s.size() && soff >= s[si].n) soff -= s[si++].n;
    while (di < d.size() && si < s.size() && done < max) {
        u32 n = std::min({d[di].n - doff, s[si].n - soff, max - done});
        if (n) memmove(d[di].p + doff, s[si].p + soff, n);
        done += n; doff += n; soff += n;
        if (doff == d[di].n) { di++; doff = 0; } if (soff == s[si].n) { si++; soff = 0; }
    }
    return done;
}
void Kernel::warnOnce(const std::string& s) { if (warned.insert(s).second) logf("%s", s.c_str()); }

// ---- system page and per-thread page
static const u32 kTlsSize = 128;
// Touching a shared mapping past the end of its file raises SIGBUS. One bad app must not take the others down with it,
// so the page becomes private zero memory and the app carries on.
static void onBus(int, siginfo_t* si, void*) { uintptr_t g = (uintptr_t)sysconf(_SC_PAGESIZE), a = (uintptr_t)si->si_addr & ~(g - 1); if (mmap((void*)a, g, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED) _exit(135); }
void Kernel::init(const std::string& root) {
    fsRoot = root; bootNs = monoNs(); struct sigaction sa{}; sa.sa_sigaction = onBus; sa.sa_flags = SA_SIGINFO | SA_ONSTACK; sigaction(SIGBUS, &sa, nullptr);
    syspage.assign(0x2000, 0); auto w16 = [&](u32 o, u16 v) { memcpy(&syspage[o], &v, 2); }; auto w32 = [&](u32 o, u32 v) { memcpy(&syspage[o], &v, 4); };
    u32 cpu = 0x200, qt = 0x400, str = 0x500, priv = 0x600, hw = 0x700, cache = 0x780;
    w16(0, 0x100); w16(2, 0x1000); w16(4, 4); w16(6, (u16)numCpu);
    auto ent = [&](int i, u32 off, u32 n) { w16(8 + 4 * i, (u16)off); w16(10 + 4 * i, (u16)n); };
    ent(0, priv, 96); ent(3, hw, 8); ent(4, cpu, 32 * numCpu); ent(5, cache, 32); ent(6, qt, 96); ent(9, str, 4); ent(10, str + 16, 64);
    w32(priv + 48, kPage); w32(priv + 52, 0xC0000000);
    for (int i = 0; i < numCpu; i++) { u32 o = cpu + 32 * i; w32(o, 0x512f06f0); w32(o + 4, 2265); w32(o + 8, 0xC0000000 | 0x20 | 0x10 | 0x08 | 0x40 | 0x400); w16(o + 28, 8); syspage[o + 30] = syspage[o + 31] = 0xff; }
    w32(qt, 1000000000); w32(qt + 4, 0);                      // cycles_per_sec: ClockCycles counts nanoseconds
    w32(qt + 24, 1000000); w32(qt + 28, (u32)(nowNs() / 1000000000 - monoNs() / 1000000000)); w32(qt + 68, 0x8);
    memcpy(&syspage[str + 16 + 8], "Krait", 6);
    // Values the Passport (Quad-core Krait, 3 GB) reports through sysconf() and confstr().
    confStr = {{1, "/proc/boot:/base/bin:/base/usr/bin"}, {2, "BLACKBERRY-PASSPORT"}, {3, "8.0.0"}, {4, "2016/01/01-00:00:00EST"}, {5, "WINDERMEREEMEA"}, {6, "armle"}, {7, "00000000"}, {8, "BlackBerry"}, {9, ""}, {11, "QNX"}, {517, "WINDERMEREEMEA"}, {519, "MSM8974"}, {520, "2.2"}, {521, "MSM8974AA"}, {522, "WINDERMERE"}, {523, "WINDERMEREEMEA"}, {524, "8"}, {200, "/proc/boot:/base/lib:/base/usr/lib:/base/lib/dll"}, {202, "nameserver_127.0.0.1"}, {203, "UTC0"}, {204, "en_US"}};
    confNum = {{1, 61440}, {2, 400}, {3, 1000}, {4, 384}, {5, 1000}, {6, 1}, {7, 1}, {8, 200112}, {9, 255}, {10, 255}, {11, kPage}, {13, 16}, {14, 6}, {15, 1024}, {16, 1024}, {18, 32767}, {19, 1000}, {20, 32}, {21, 16}, {22, 0x7fffffff}, {23, 0x7fffffff}, {24, 1024}, {25, 1000}, {34, 200112}, {35, 200112}, {36, 200112}, {37, 200112}, {39, 200112}, {40, 4096}, {41, 4096}, {42, 255}, {43, 4}, {44, 128}, {45, 4096}, {46, 4096}, {47, 32}, {48, 200112}, {67, 0x40000}, {90, numCpu}, {91, numCpu}, {93, 0xC0000}, {140, 200112}, {154, 255}, {155, 1024}, {161, 32}, {174, 0x10000}, {175, 0x80000000ll}};
    // Ownership and modes as recorded in the image; an app cannot chown files on the phone itself.
    for (auto mf : {"/os.meta", "/user.meta"}) if (FILE* f = fopen((root + mf).c_str(), "r")) { unsigned md, u, g; char b[1024]; while (fscanf(f, "%o %u %u %1023[^\n]", &md, &u, &g, b) == 4) meta[b] = {u, g, md}; fclose(f); }
    loadFsLog();
    procs[1] = std::make_unique<Process>(1); nextPid = 2; std::thread([this] { timerLoop(); }).detach();
}
u32 Kernel::magic(Thread& t, u32 off) {
    if (off >= kMagic - kSyspage) {                          // cpupage
        switch (off - (kMagic - kSyspage)) { case 0: return t.tls; case 4: return t.p->pls; case 8: return kSyspage; case 12: return (u32)t.slot % numCpu; case 16: return 0; }
        return 0;
    }
    u32 q = 0x400;
    if (off >= q + 8 && off < q + 24) { u64 v = off < q + 16 ? nowNs() - monoNs() : monoNs(); return off & 4 ? v >> 32 : (u32)v; }
    if (off >= q + 72 && off < q + 80) { u64 v = monoNs(); return off & 4 ? v >> 32 : (u32)v; }
    if (off + 4 > syspage.size()) return 0;
    u32 v; memcpy(&v, &syspage[off], 4); return v;
}

// ---- threads
Thread* Kernel::findThread(Process& p, int tid, Thread& self) { if (tid <= 0) return &self; auto i = p.threads.find(tid); return i == p.threads.end() || i->second->dead ? nullptr : i->second; }
void Process::flushCode(u32 a, u32 len) { for (auto& [id, th] : threads) if (th->cpu && !th->dead) { th->cpu->invalidate(a, len); return; } }     // one speaks for all: the code is shared
Thread* Kernel::newThread(Process& p, u32 func, u32 arg, u32 attr, int& err, bool main) {
    struct { s32 flags; u32 size, addr, exitfn; s32 policy, prio, cur, res[8]; u32 guard, prealloc; } a{};
    if (attr) { if (!p.mem.check(attr, 60, P_READ)) { err = EFAULT_; return nullptr; } memcpy(&a, p.mem.host(attr), sizeof a); }
    std::unique_ptr<Cpu> old; size_t slot = 0; if (!p.parked.empty()) { old = std::move(p.parked.back().first); slot = p.parked.back().second; p.parked.pop_back(); slots[slot] = false; } else while (slot < slots.size() && slots[slot]) slot++;
    if (slot == slots.size()) { err = EAGAIN_; return nullptr; }
    auto* t = new Thread; t->p = &p; t->tid = p.nextTid++; t->slot = slot; t->started = monoNs();
    if (a.addr) { t->stackLo = a.addr; t->stackSize = a.size; }
    else { t->stackSize = std::max(pageUp(a.size ? a.size : main ? 0x100000 : 0x40000), 0x10000u); t->ownStack = true; t->stackLo = p.mem.map(0, t->stackSize + kPage, P_READ | P_WRITE, false, "stack"); if (t->stackLo) { p.mem.protect(t->stackLo, kPage, 0); t->stackLo += kPage; } }
    if (!t->stackLo || !p.mem.check(t->stackLo, t->stackSize, P_WRITE)) { delete t; err = a.addr ? EFAULT_ : EAGAIN_; return nullptr; }
    slots[slot] = true; t->detached = a.flags & 1; if (a.flags & 2) { t->prio = a.prio; t->policy = a.policy; }
    t->tls = (t->stackLo + t->stackSize - kTlsSize) & ~15u; memset(p.mem.host(t->tls), 0, kTlsSize);
    u32 tl[] = {a.exitfn, arg, t->tls + 12, 0, (u32)a.flags, (u32)p.pid, (u32)t->tid, ((u32)p.pid << 16 | (u32)t->tid) & 0x7fffffff, t->stackLo}; memcpy(p.mem.host(t->tls), tl, sizeof tl);
    if (old) { t->cpu = std::move(old); t->cpu->reuse([this, t](Cpu&, u32 imm) { svc(*t, imm); }); } else t->cpu = std::make_unique<Cpu>(p.mem, slot, [this, t](Cpu&, u32 imm) { svc(*t, imm); });
    t->cpu->setTls(t->tls); t->cpu->setMagic(kSyspage, 0x200000, [this, t](u32 o) { return magic(*t, o); });
    t->cpu->r(13) = t->tls & ~7u; t->cpu->r(0) = arg; t->cpu->r(14) = a.exitfn; t->cpu->jump(func);
    p.threads[t->tid] = t; return t;
}
void Kernel::startThread(Thread* t) {
    pthread_attr_t a; pthread_attr_init(&a); pthread_attr_setstacksize(&a, 1 << 20); pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_t h; struct A { Kernel* k; Thread* t; };
    if (pthread_create(&h, &a, [](void* v) -> void* { auto x = std::unique_ptr<A>((A*)v); x->k->threadMain(x->t); return nullptr; }, new A{this, t})) logf("out of host threads");
    pthread_attr_destroy(&a);
}
static const char* faultName(int k) { return k == Fault::Memory ? "bad memory access" : k == Fault::Undefined ? "illegal instruction" : "breakpoint"; }
void Kernel::threadMain(Thread* t) {
    char nm[16]; snprintf(nm, sizeof nm, "bb%d.%d", t->p->pid, t->tid);
#ifdef __ANDROID__
    pthread_setname_np(pthread_self(), nm);
#endif
    if (t->first) { Lk l(K); auto f = std::move(t->first); t->first = nullptr; f(l, *t); }
    for (;;) {
        { Lk l(K); while (t->p->hold && !t->kill) t->cv.wait(l); if (t->kill || !deliverSignals(l, *t)) { l.unlock(); gpuThreadExit(); l.lock(); finishThread(l, t); return; } }
        Fault f = t->cpu->run();
        if (f.kind == Fault::None) continue;
        Lk l(K); if (t->kill) continue;
        SigInfo si; si.signo = f.kind == Fault::Memory ? 11 : f.kind == Fault::Undefined ? 4 : 5; si.code = 1; si.pad[2] = f.addr; si.pad[1] = f.pc;
        auto a = t->p->acts.find(si.signo); bool handled = a != t->p->acts.end() && a->second.handler > 1;
        logf("%s(%d).%d %s: %s address %08x at %s%s\n%s", t->p->exe.c_str(), t->p->pid, t->tid, faultName(f.kind), f.write ? "write" : "read", f.addr, t->p->mem.describe(f.pc).c_str(), handled ? " (app handles it)" : "", t->cpu->dump().c_str());
        if (!handled) {
            std::string bt; u32 sp = t->cpu->r(13); for (int i = 0, n = 0; i < 512 && n < 16 && t->p->mem.check(sp + 4 * i, 4, P_READ); i++) { u32 v = t->p->mem.rd<u32>(sp + 4 * i); if (v > 0x1000 && t->p->mem.check(v & ~1u, 4, P_READ | P_EXEC)) { bt += "\n    " + t->p->mem.describe(v & ~1u); n++; } }
            if (const char* pk = getenv("PEEK")) { u32 a = (u32)strtoul(pk, nullptr, 16); for (int i = 0; i < 24; i++) if (t->p->mem.check(a + 16 * i, 16, P_READ)) logf("%08x: %08x %08x %08x %08x", a + 16 * i, t->p->mem.rd<u32>(a + 16 * i), t->p->mem.rd<u32>(a + 16 * i + 4), t->p->mem.rd<u32>(a + 16 * i + 8), t->p->mem.rd<u32>(a + 16 * i + 12)); }
            if (trace) for (int r = 0; r < 13; r++) { u32 a = t->cpu->r(r) & ~3u; if (!t->p->mem.check(a, 32, P_READ)) continue; char b[128]; int k = snprintf(b, sizeof b, "r%-2d", r); for (int i = 0; i < 8; i++) k += snprintf(b + k, sizeof b - k, " %08x", t->p->mem.rd<u32>(a + 4 * i)); logf("%s", b); }
            logf("stack candidates:%s", bt.c_str()); exitProcess(*t->p, 0, si.signo);
        } else { t->sigmask[(si.signo - 1) / 32] &= ~(1u << ((si.signo - 1) % 32)); t->pending.push_front(si); }
    }
}
void Kernel::finishThread(Lk& l, Thread* t) {
    Process& p = *t->p; t->dead = true; holder = (u64)9999 << 32 | (u64)(p.pid & 0xffff) << 16; p.mem.check(0, 0, 0);
    // Requests this thread took and has not answered: another thread of the server may still do so, unless the whole program is ending.
    auto serving = t->serving; if (!p.dying) { for (Msg* m : serving) m->server = nullptr; t->serving.clear(); serving.clear(); }
    for (Msg* m : serving) if (!m->done) { m->err = ESRVRFAULT_; m->done = true; rcvids.erase(m->rcvid); if (m->from) wakeUp(*m->from); }
    if (t->ownStack && !p.dying && t->tid != 1 /* holds the program's arguments and environment */) p.mem.unmap(t->stackLo - kPage, t->stackSize + kPage);
    for (auto& [id, c] : p.chans) if (!p.dying && (c->flags & 4)) putPulse(*c, {0, -34, (u32)t->tid, t->prio});
    if (!p.dying && t->tid != 1 && p.parked.size() < 6) p.parked.emplace_back(std::move(t->cpu), t->slot); else { slots[t->slot] = false; t->cpu.reset(); }
    for (auto& [id, o] : p.threads) if (o->state == S_JOIN && o->syncAddr == (u32)t->tid) wakeUp(*o);
    bool last = true; for (auto& [id, o] : p.threads) if (!o->dead) last = false;
    if (t->detached && !last) { p.threads.erase(t->tid); delete t; }
    if (!last) return;
    // The last thread takes the process with it.
    for (auto& x : p.parked) slots[x.second] = false; p.parked.clear();
    p.dying = true; int pid = p.pid;
    while (!p.chans.empty()) destroyChannel(l, p.chans.begin()->second);
    while (!p.coids.empty()) detach(l, p, p.coids.begin()->first);
    mounts.erase(std::remove_if(mounts.begin(), mounts.end(), [&](Mount& m) { return m.pid == pid; }), mounts.end());
    p.timers.clear(); for (auto& f : p.onExit) f(); for (auto& [id, o] : p.threads) delete o; p.threads.clear();
    logf("%s(%d) ended, %s %d", p.exe.c_str(), pid, p.exitSig ? "signal" : "status", p.exitSig ? p.exitSig : p.exitCode); p.zombie = true; gpuProcessExit(p.pid); p.mem.release();
    for (auto& [id, c] : procs) if (c->ppid == pid) { c->ppid = 1; }
    auto par = procs.find(p.ppid); if (par != procs.end() && par->first != 1 && !par->second->dying) { SigInfo si; si.signo = 18; si.code = p.exitSig ? 2 : 1; si.pad[0] = pid; si.pad[2] = p.exitSig ? p.exitSig : p.exitCode; for (auto& [id, o] : par->second->threads) if (o->state == S_REPLY && o->lastCall == 1000) wakeUp(*o); signal(*par->second, nullptr, si); }
    for (auto i = procs.begin(); i != procs.end();) { if (i->second->zombie && i->first != pid && i->second->ppid == 1) i = procs.erase(i); else ++i; }
    idle.notify_all();
}
void Kernel::exitProcess(Process& p, int code, int sig) {
    if (p.dying) return;
    p.dying = true; p.exitCode = code; p.exitSig = sig;
    for (auto& [id, t] : p.threads) if (!t->dead) { t->kill = true; t->cv.notify_all(); if (t->cpu) t->cpu->stop(); }
}
int Kernel::waitFor(int pid) { Lk l(K); idle.wait(l, [&] { auto i = procs.find(pid); return i == procs.end() || i->second->zombie; }); auto i = procs.find(pid); return i == procs.end() ? -1 : i->second->exitSig ? 128 + i->second->exitSig : i->second->exitCode; }

std::string Kernel::report() {
    static const char* const st[] = {"dead", "run", "ready", "stop", "send", "receive", "reply", "stack", "waitthread", "waitpage", "sigsuspend", "sigwaitinfo", "nanosleep", "mutex", "condvar", "join", "intr", "sem"};
    Lk l(K); std::string o; char b[512];
    for (auto& [pid, p] : procs) { if (pid == 1 || p->zombie) continue; snprintf(b, sizeof b, "%d %s parent %d\n", pid, p->exe.c_str(), p->ppid); o += b;
        for (auto& [id, t] : p->threads) { if (t->dead) continue; std::string on; if (t->state == S_SEND || t->state == S_REPLY) for (auto& [cid, c] : p->coids) if (cid == (int)t->syncAddr && c->pid != 1) on = " to " + std::to_string(c->pid) + " (coid " + std::to_string(cid) + " chid " + std::to_string(c->chid) + ")"; if (t->state == S_MUTEX || t->state == S_CONDVAR || t->state == S_SEM) { char z[96]; snprintf(z, sizeof z, " on %s = %08x %08x", p->mem.describe(t->syncAddr).c_str(), p->mem.rd<u32>(t->syncAddr), p->mem.rd<u32>(t->syncAddr + 4)); on = z; } snprintf(b, sizeof b, "   %d.%d %-10s call %u%s pc %s lr %s %s\n", pid, id, t->state < 18 ? st[t->state] : "?", t->lastCall, on.c_str(), p->mem.describe(t->cpu->r(15)).c_str(), p->mem.describe(t->cpu->r(14)).c_str(), t->name.c_str()); o += b;
            if (t->state == S_MUTEX) { if (t->toActive) o += "        gives up in " + std::to_string((s64)(t->toAt - monoNs()) / 1000000) + " ms\n"; u32 sp = t->cpu->r(13); for (int i = 0, n = 0; i < 700 && n < 14 && p->mem.check(sp + 4 * i, 4, P_READ); i++) { u32 v = p->mem.rd<u32>(sp + 4 * i); if ((v & 1) && v > 0x1000 && p->mem.check(v & ~1u, 4, P_READ | P_EXEC)) { u16 c = p->mem.rd<u16>(v - 5), c2 = p->mem.rd<u16>(v - 3); if (((c & 0xf800) == 0xf000 && (c2 & 0xc000) == 0xc000) || (c2 & 0xff80) == 0x4780) { o += "        " + p->mem.describe(v & ~1u) + "\n"; n++; } } } } } }
    return o;
}
int Kernel::block(Lk& l, Thread& t, int state) {
    t.state = state; t.wake = false; t.wakeErr = 0; u64 at = 0; bool to = t.toActive && (t.toMask & (1u << state)); if (to) at = t.toAt;
    auto sig = [&] { if (t.pending.empty() && t.p->pending.empty()) return false; for (auto* q : {&t.pending, &t.p->pending}) for (auto& s : *q) { u32 w = (s.signo - 1) / 32, b = 1u << ((s.signo - 1) % 32); if (!(t.sigmask[w] & b) || (state == S_SIGWAIT && (t.sigwait[w] & b))) return true; } return false; };
    int r = 0; bool uninterruptible = state == S_MUTEX;
    for (;;) {
        if (t.wake) { r = t.wakeErr; break; }
        if (t.kill) { r = EINTR_; break; }
        if (!uninterruptible && sig()) { r = EINTR_; break; }
        if (to) { u64 n = monoNs(); if (n >= at) { r = ETIMEDOUT_; break; } t.cv.wait_for(l, std::chrono::nanoseconds(std::min<u64>(at - n, 3600000000000ull))); } else t.cv.wait(l);
    }
    t.state = S_RUNNING; return r;
}
int Kernel::blockOn(Lk& l, Thread& t, int state, u32 addr) {
    auto k = t.p->mem.key(addr); t.syncAddr = addr; waiters[k].push_back(&t); int r = block(l, t, state);
    auto i = waiters.find(k); auto& v = i->second; v.erase(std::remove(v.begin(), v.end(), &t), v.end()); if (v.empty()) waiters.erase(i); return r;
}
// Highest priority thread waiting there, first come first served among equals.
Thread* Kernel::waiter(const std::pair<u64, u64>& k, int state, Thread* not_) { auto i = waiters.find(k); if (i == waiters.end()) return nullptr; Thread* b = nullptr; for (auto* o : i->second) if (o != not_ && o->state == state && !o->wake && (!b || o->prio > b->prio)) b = o; return b; }
void Kernel::wakeUp(Thread& t, int err, u32 val) { t.wake = true; t.wakeErr = err; t.wakeVal = val; t.cv.notify_all(); }

// ---- channels, connections, messages
bool Kernel::iovs(Process& p, u32 a, s32 parts, bool wr, Iovs& out) {
    u32 need = wr ? P_WRITE : P_READ;
    if (parts < 0) { u32 n = -(u32)parts; if (n && !p.mem.check(a, n, need)) return false; out.push_back({p.mem.host<u8>(a), n}); return true; }
    if (parts > 1024 * 64 || (parts && !p.mem.check(a, 8ull * parts, P_READ))) return false;
    for (s32 i = 0; i < parts; i++) { u32 b = p.mem.rd<u32>(a + 8 * i), n = p.mem.rd<u32>(a + 8 * i + 4); if (!n) continue; if (!p.mem.check(b, n, need)) return false; out.push_back({p.mem.host<u8>(b), n}); }
    return true;
}
int Kernel::connect(Process& p, int pid, int chid, u32 index, u32 flags, int& coid) {
    auto c = std::make_shared<Connection>(); if (!pid) pid = p.pid; c->pid = pid; c->chid = chid; c->flags = flags;
    if (pid == 1) { if (chid == 1) c->system = true; else if (chid != 2) return ESRCH_; }
    else {
        auto i = procs.find(pid); if (i == procs.end() || i->second->dying) return ESRCH_;
        auto j = i->second->chans.find(chid); if (j == i->second->chans.end()) return ESRCH_;
        auto& ch = *j->second; c->ch = j->second; std::shared_ptr<ServerConn> sc; for (auto& [id, s] : ch.conns) if (s->clientPid == p.pid && s->refs > 0) sc = s;     // one whose clients all left is waiting for its server to let go
        if (!sc) { sc = std::make_shared<ServerConn>(); int& next = i->second->nextScoid; if (next > 0x7fff) next = 0x400; int id = next;      // apart from the server's own descriptors: ConnectDetach takes either
            for (bool used = true; used; id += used) { used = false; for (auto& [cid, o] : i->second->chans) used |= o->conns.count(id) != 0; } next = id + 1; sc->scoid = id; sc->ch = j->second; sc->clientPid = p.pid; ch.conns[id] = sc; }
        sc->refs++; c->sc = sc; if (trace) logf("   conn %x of %d to %d.%d now %d", sc->scoid, p.pid, pid, chid, sc->refs);
    }
    int id = (int)index; while (p.coids.count(id)) id++;
    p.coids[id] = c; coid = id; return 0;
}
int Kernel::detach(Lk& l, Process& p, int coid) {
    auto i = p.coids.find(coid); if (i == p.coids.end() || (coid == (int)kSide && !p.dying)) return EINVAL_;
    auto c = i->second; p.coids.erase(i); if (trace && c->sc) logf("   drop %x of %d to %d (client %d), %d left, held %ld", c->sc->scoid, p.pid, c->pid, c->sc->clientPid, c->sc->refs - 1, c.use_count());
    if (c->sc && --c->sc->refs == 0) if (auto ch = c->sc->ch.lock()) { if (ch->flags & 8) putPulse(*ch, {c->sc->scoid, -33, 0, 10}); else ch->conns.erase(c->sc->scoid); }
    return 0;
}
void Kernel::destroyChannel(Lk& l, std::shared_ptr<Channel> c) {
    c->dead = true; auto q = c->sendq; c->sendq.clear(); for (Msg* m : q) { m->err = ESRCH_; m->done = true; if (m->from) wakeUp(*m->from); }
    for (auto r = rcvids.begin(); r != rcvids.end();) { Msg* m = r->second; if (m->sc && m->sc->ch.lock() == c) { r = rcvids.erase(r); m->err = ESRCH_; m->done = true; if (m->from) wakeUp(*m->from); } else ++r; }
    for (Thread* t : c->receivers) wakeUp(*t, ESRCH_); c->receivers.clear();
    for (auto& [id, pr] : procs) for (auto& [co, x] : pr->coids) if (x->ch.lock() == c) for (auto& [cid, ch] : pr->chans) if (ch->flags & 0x40) putPulse(*ch, {0, -35, (u32)co, 10});
    auto i = procs.find(c->pid); if (i != procs.end()) i->second->chans.erase(c->chid);
}
void Kernel::putPulse(Channel& c, Pulse p) { c.pulses.push_back(p); if (!c.receivers.empty()) { Thread* t = c.receivers.front(); c.receivers.pop_front(); wakeUp(*t); } }
using MsgInfo = MsgInfo_;
static MsgInfo infoOf(const Msg& m, const Channel& c, u32 got) { return {0, 0, m.client->pid, m.from ? m.from->tid : 0, c.chid, m.sc->scoid, m.coid, (s32)got, (s32)total(m.s), (s32)total(m.r), (s16)m.prio, 0, 0}; }

int Kernel::sendMsg(Lk& l, Thread& t, int coid, Msg& m, bool nc) {
    auto i = t.p->coids.find(coid); if (i == t.p->coids.end()) { return EBADF_; }
    auto c = i->second; m.from = &t; m.client = t.p; m.coid = coid; m.prio = t.prio; m.sc = c->sc;
    if (c->system) { bool d = false; return system(l, t, m, d); }
    if (c->pid == 1) { u16 type = m.in<u16>(); if (type == 0x100) return fsConnect(t, *c, m); if (type == 0x115 || type == 0x10d) { u32 at = type == 0x115 ? 4 : 12; auto o = procs.find(m.in<s32>(at + 8)); if (o == procs.end()) return EBADF_; auto x = o->second->coids.find(m.in<s32>(at + 24)); if (x == o->second->coids.end()) return EBADF_; if (type == 0x10d && m.in<u16>(10) == 3) { auto from = x->second; return acceptOn(l, t, *from, *c, m); } c->ocb = x->second->ocb; return 0; } if (!c->ocb) return type == 0x116 ? 0 : EBADF_; int e = 0; if (serveSocket(l, t, *c, m, e)) return e; auto o = c->ocb; return o->handle(*this, *t.p, m); }
    auto ch = c->ch.lock(); if (!ch || ch->dead) return EBADF_;
    t.syncAddr = (u32)coid; ch->sendq.push_back(&m); for (auto r = ch->receivers.begin(); r != ch->receivers.end(); ++r) if (!(*r)->wantPulseOnly) { Thread* w = *r; ch->receivers.erase(r); wakeUp(*w); break; }      // one that takes messages, not only pulses
    for (;;) {
        int e = block(l, t, m.received ? S_REPLY : S_SEND);
        if (m.done) break;
        if (e == 0) continue;
        bool force = t.kill || !m.received;
        if (!force && (ch->flags & 2) && !nc) {               // server asked to be told and decides itself
            if (!m.unblockSent) { m.unblockSent = true; putPulse(*ch, {m.sc->scoid, -32, (u32)m.rcvid, t.prio}); }
            t.toActive = false; t.state = S_REPLY; t.wake = false; while (!m.done && !t.kill) t.cv.wait(l); t.state = S_RUNNING; if (m.done) break; force = true;
        }
        if (nc && !force && !t.kill && e == EINTR_) { while (!m.done && !t.kill) t.cv.wait(l); if (m.done) break; }
        if (!m.received) { auto q = std::find(ch->sendq.begin(), ch->sendq.end(), &m); if (q != ch->sendq.end()) ch->sendq.erase(q); }
        else { rcvids.erase(m.rcvid); if (m.server) { auto& sv = m.server->serving; sv.erase(std::remove(sv.begin(), sv.end(), &m), sv.end()); } }
        return e;
    }
    return m.err;
}
void Kernel::nameRequest(Msg& m) {
    ServerConn& c = *m.sc; int tid = m.from ? m.from->tid : 0; for (int tries = 0;; tries++) { c.seq = c.seq % 0x7fff + 1; m.rcvid = c.seq << 16 | c.scoid; if (rcvids.count(m.rcvid)) continue; bool held = false; if (tries < 0x7fff && c.seq < (int)c.tidOf.size()) for (auto& [k, n] : c.armed) held |= n == c.seq; if (!held) break; }
    if ((int)c.tidOf.size() <= c.seq) c.tidOf.resize(c.seq + 1); c.tidOf[c.seq] = (u16)tid; if (m.in<u16>() == 0x105) c.armed[{tid, m.coid}] = c.seq;
}
int Kernel::receive(Lk& l, Thread& t, int chid, const Iovs& iov, u32 info, bool pulseOnly, u32& ret) {
    auto i = t.p->chans.find(chid); if (i == t.p->chans.end()) return ESRCH_;
    auto c = i->second;
    t.wantPulseOnly = pulseOnly; for (;;) {
        if (c->dead) return ESRCH_;
        if (!c->pulses.empty()) {
            Pulse p = c->pulses.front(); c->pulses.pop_front(); struct { u16 type, sub; s8 code; u8 z[3]; u32 value; s32 scoid; } pl{0, 0, (s8)p.code, {}, p.value, p.scoid};
            copyIov(iov, 0, {{(u8*)&pl, sizeof pl}}, 0); if (info && t.p->mem.check(info, 48, P_WRITE)) { MsgInfo mi{}; mi.pid = 0; mi.chid = chid; mi.scoid = p.scoid; mi.msglen = 16; mi.srcmsglen = 16; mi.prio = (s16)p.prio; memcpy(t.p->mem.host(info), &mi, 48); }
            ret = 0; return 0;
        }
        if (!pulseOnly && !c->sendq.empty()) {
            Msg* m = c->sendq.front(); c->sendq.pop_front(); u32 n = copyIov(iov, 0, m->s, 0); m->received = true; nameRequest(*m); m->server = &t; m->serverPid = t.p->pid; rcvids[m->rcvid] = m; t.serving.push_back(m); if (m->from) m->from->state = S_REPLY;
            if (info && t.p->mem.check(info, 48, P_WRITE)) { MsgInfo mi = infoOf(*m, *c, n); memcpy(t.p->mem.host(info), &mi, 48); }
            ret = m->rcvid; return 0;
        }
        c->receivers.push_back(&t); int e = block(l, t, S_RECEIVE); auto q = std::find(c->receivers.begin(), c->receivers.end(), &t); if (q != c->receivers.end()) c->receivers.erase(q);
        if (e) return e;
    }
}
int Kernel::reply(Lk& l, Thread& t, int rcvid, int status, const Iovs& v, int err) {
    auto i = rcvids.find(rcvid); if (i == rcvids.end() || i->second->serverPid != t.p->pid) return ESRCH_;
    Msg* m = i->second; rcvids.erase(i); if (m->server) { auto& s = m->server->serving; s.erase(std::remove(s.begin(), s.end(), m), s.end()); }
    if (!err) copyIov(m->r, 0, v, 0); m->status = status; m->err = err; m->done = true; if (m->from) wakeUp(*m->from); return 0;
}

// ---- events, signals, timers
void Kernel::deliver(Process& p, Thread* t, const SigEvent& e, int) {
    switch (e.notify & 0xff) {
    case 1: case 2: case 3: { SigInfo si; si.signo = (s32)e.a; si.code = (e.notify & 0xff) == 1 ? -3 : e.code; si.pad[0] = p.pid; si.pad[2] = e.value; signal(p, (e.notify & 0xff) == 3 ? t : nullptr, si); break; }
    case 4: { auto i = p.coids.find((int)e.a); if (i == p.coids.end()) return; if (auto c = i->second->ch.lock()) putPulse(*c, {i->second->sc ? i->second->sc->scoid : 0, e.code, e.value, e.prio < 0 ? 10 : e.prio}); break; }
    case 5: if (t) wakeUp(*t, ETIMEDOUT_); break;
    case 6: if (t) { t->intrPending = true; if (t->state == S_INTR) wakeUp(*t); } break;
    case 7: { int err = 0; Thread* n = newThread(p, e.a, e.value, 0, err, false); if (n) { n->detached = true; startThread(n); } break; }
    case 8: if (p.mem.check(e.a, 4, P_WRITE)) { u32* w = p.mem.host<u32>(e.a); switch (e.code) { case 1: __atomic_store_n(w, e.value, 5); break; case 2: __atomic_fetch_add(w, e.value, 5); break; case 3: __atomic_fetch_sub(w, e.value, 5); break; case 4: __atomic_fetch_or(w, e.value, 5); break; case 5: __atomic_fetch_and(w, ~e.value, 5); break; case 6: __atomic_fetch_xor(w, e.value, 5); } } break;
    }
}
static bool ignoredByDefault(int s) { return s == 18 || s == 20 || s == 21 || s == 22 || s == 25 || (s >= 23 && s <= 27); }
int Kernel::signal(Process& p, Thread* t, const SigInfo& si) {
    if (si.signo < 1 || si.signo > 64) return si.signo ? EINVAL_ : 0; if (p.dying) return ESRCH_;
    if (si.signo == 23 || si.signo == 25) { p.hold = si.signo == 23; for (auto& [id, o] : p.threads) { if (p.hold && o->cpu) o->cpu->stop(); o->cv.notify_all(); } if (p.hold) return 0; }
    if (si.signo >= 57) {      // select() and friends: these are never delivered, only fetched, so they always wait in the queue
        if (t) { t->pending.push_back(si); t->cv.notify_all(); } else { p.pending.push_back(si); for (auto& [id, o] : p.threads) if (o->state == S_SIGWAIT) o->cv.notify_all(); } return 0; }
    auto a = p.acts.find(si.signo); u32 h = a == p.acts.end() ? 0 : a->second.handler;
    bool waited = false; for (auto& [id, o] : p.threads) if (o->state == S_SIGWAIT) waited = true;
    if (si.signo == 9 || (h == 0 && !ignoredByDefault(si.signo) && !waited)) { if (p.pid == 1) return EPERM_; exitProcess(p, 0, si.signo); return 0; }
    if ((h == 1 || h == 0) && !waited) return 0;
    if (t) { t->pending.push_back(si); t->cv.notify_all(); if (t->cpu) t->cpu->stop(); return 0; }
    p.pending.push_back(si); for (auto& [id, o] : p.threads) if (!o->dead && !(o->sigmask[(si.signo - 1) / 32] >> ((si.signo - 1) % 32) & 1)) { o->cv.notify_all(); if (o->cpu) o->cpu->stop(); break; }
    return 0;
}
// libc's stub expects r0 -> { siginfo, handler, ucontext* } and saves r1-r12 into the ucontext itself.
bool Kernel::deliverSignals(Lk&, Thread& t) {
    if (t.kill) return false;
    Process& p = *t.p;
    if (t.cancel && t.cancelStub && !(t.p->mem.rd<u32>(t.tls + 16) & 0x10)) { t.cancel = false; t.cpu->jump(t.cancelStub); return true; }
    for (auto* q : {&t.pending, &p.pending}) for (auto i = q->begin(); i != q->end(); ++i) {
        SigInfo s = *i; u32 w = (s.signo - 1) / 32, b = 1u << ((s.signo - 1) % 32); if (t.sigmask[w] & b) continue;
        q->erase(i); auto a = p.acts.find(s.signo); if (a == p.acts.end() || a->second.handler < 2 || !p.sigstub) return true;
        SigAct act = a->second; if (act.flags & 4) p.acts.erase(s.signo);
        Cpu& c = *t.cpu; const u32 ucSize = 24 + 68 + 272, sz = 48 + ucSize + 4; u32 sp = (c.r(13) - 64 - sz) & ~7u; if (!p.mem.check(sp, sz, P_WRITE)) { exitProcess(p, 0, 11); return false; }
        u32 info = sp, uc = sp + 48; memset(p.mem.host(sp), 0, sz); memcpy(p.mem.host(info), &s, 40); p.mem.wr<u32>(info + 40, act.handler); p.mem.wr<u32>(info + 44, uc);
        p.mem.wr<u32>(uc + 4, t.sigmask[0]); p.mem.wr<u32>(uc + 8, t.sigmask[1]); for (int k = 0; k < 16; k++) p.mem.wr<u32>(uc + 24 + 4 * k, c.r(k)); p.mem.wr<u32>(uc + 88, c.cpsr()); memcpy(p.mem.host(uc + 96), c.vfp(), 256); p.mem.wr<u32>(uc + 352, c.fpscr());
        t.sigmask[0] |= act.mask[0]; t.sigmask[1] |= act.mask[1]; if (!(act.flags & 0x10)) t.sigmask[w] |= b;
        c.r(0) = info; c.r(13) = sp; c.jump(p.sigstub); return true;
    }
    return true;
}
void Kernel::sigReturn(Thread& t, u32 info) {
    Process& p = *t.p; Cpu& c = *t.cpu; if (!p.mem.check(info, 48, P_READ)) return exitProcess(p, 0, 11);
    u32 uc = p.mem.rd<u32>(info + 44); if (!p.mem.check(uc, 360, P_READ)) return exitProcess(p, 0, 11);
    t.sigmask[0] = p.mem.rd<u32>(uc + 4); t.sigmask[1] = p.mem.rd<u32>(uc + 8); for (int k = 0; k < 16; k++) c.r(k) = p.mem.rd<u32>(uc + 24 + 4 * k); c.setCpsr(p.mem.rd<u32>(uc + 88)); memcpy(c.vfp(), p.mem.host(uc + 96), 256); c.setFpscr(p.mem.rd<u32>(uc + 352));
}
void Kernel::timerLoop() {
    Lk l(K);
    for (;;) {
        u64 n = monoNs(), next = n + 3600000000000ull; if (pathsAgain && pathsAgain <= n) { pathsAgain = 0; trigger(2, 0, true); } if (pathsAgain) next = pathsAgain;
        for (auto& [id, p] : procs) if (!p->dying) for (auto& [ti, tm] : p->timers) { if (!tm.next) continue; if (tm.next <= n) { SigEvent e = tm.ev; Thread* th = nullptr; auto x = p->threads.find(tm.tid); if (x != p->threads.end() && !x->second->dead) th = x->second; if (tm.interval) { u64 miss = (n - tm.next) / tm.interval; tm.overruns = (u32)miss; tm.next += tm.interval * (miss + 1); } else tm.next = 0; deliver(*p, th, e); } if (tm.next) next = std::min(next, tm.next); }
        n = monoNs(); if (next > n) timerCv.wait_for(l, std::chrono::nanoseconds(next - n));
    }
}

// ---- synchronisation objects (slow paths: libc handles the uncontended case itself)
static const u32 WAITING = 0x80000000u, FREE_INIT = 0xffffffffu;
struct SyncKey { const void* a; };
void Kernel::svc(Thread& t, u32 imm) {
    Cpu& c = *t.cpu; Process& p = *t.p; Space& m = p.mem; u32 n = c.r(12), a0 = c.r(0), a1 = c.r(1), a2 = c.r(2), a3 = c.r(3), a4 = c.r(4), a5 = c.r(5); int e = 0; u32 ret = 0; bool pair = false; u32 ret1 = 0;
    if (imm == 0x60) { gpuSvc(*this, t); return; }
    if (imm != 0x51) { Lk l(K); logf("%s(%d) unexpected svc #%x", p.exe.c_str(), p.pid, imm); exitProcess(p, 0, 12); return; }
    if (n == 0xFE000000) { u64 v = monoNs(); c.r(0) = (u32)v; c.r(1) = v >> 32; return; }           // ClockCycles
    if (n == 65) {                                                                                     // ClockTime needs no lock
        if (a2) { if (!m.check(a2, 8, P_WRITE)) { e = EFAULT_; } else { u64 v = a0 == 2 ? monoNs() : a0 == 0 || a0 == 1 ? nowNs() : clk(CLOCK_PROCESS_CPUTIME_ID); m.wr<u64>(a2, v); } }
        if (e) { c.r(0) = e; c.r(15) += 4; } else c.r(0) = 0; return;
    }
    Lk l(K); t.lastCall = n; bool keepTo = false; holder.store((u64)n << 32 | (u64)(p.pid & 0xffff) << 16, std::memory_order_relaxed);
    if (!traceExe.empty()) { trace = false; for (size_t a = 0; a <= traceExe.size() && !trace;) { size_t e = std::min(traceExe.find(',', a), traceExe.size()); std::string x = traceExe.substr(a, e - a); size_t h = x.find('#'); trace = p.exe.find(x.substr(0, h)) != std::string::npos && (h == std::string::npos || atoi(x.c_str() + h + 1) == t.tid); a = e + 1; } }      // "program" or "program#thread", several with commas
    if (trace) logf("%s(%d).%d call %u (%x,%x,%x,%x,%x) from %s", p.exe.c_str(), p.pid, t.tid, n, a0, a1, a2, a3, a4, m.describe(c.r(14)).c_str());
    auto ok = [&](u32 a, u32 len, u32 prot) { return m.check(a, len, prot); };
    auto ev = [&](u32 a, SigEvent& o) { if (!ok(a, 16, P_READ)) return false; o.notify = m.rd<s32>(a); o.a = m.rd<u32>(a + 4); o.value = m.rd<u32>(a + 8); o.code = m.rd<s16>(a + 12); o.prio = m.rd<s16>(a + 14); if ((o.notify & 0xff) == 8) o.code = (s16)m.rd<s32>(a + 12); return true; };
    auto lockMutex = [&](u32 s) -> int {
        for (;;) {
            u32* w = m.host<u32>(s + 4); u32 me = m.rd<u32>(t.tls + 28), v = __atomic_load_n(w, __ATOMIC_SEQ_CST);
            if (v == 0 || v == FREE_INIT) { u32 nw = me; if (waiter(m.key(s), S_MUTEX, &t)) nw |= WAITING; if (__atomic_compare_exchange_n(w, &v, nw, false, 5, 5)) return 0; continue; /* libc keeps the recursion count */ }
            if (v >= 0xfffffffa) return EINVAL_;
            if ((v & ~WAITING) == me) return EDEADLK_;
            if (!(v & WAITING) && !__atomic_compare_exchange_n(w, &v, v | WAITING, false, 5, 5)) continue;
            int r = blockOn(l, t, S_MUTEX, s); if (r) return r;
        }
    };
    auto unlockMutex = [&](u32 s) { __atomic_store_n(m.host<u32>(s + 4), 0, 5); if (Thread* b = waiter(m.key(s), S_MUTEX)) wakeUp(*b); };

    switch (n) {
    case 0: break;
    case 7: ret = a0 == 0xffffffff ? kMagic : a0 == 0 ? t.tls : a0 == 1 ? p.pls : a0 == 2 ? kSyspage : a0 == 3 ? 0 : 0; break;
    case 8: if (a0 == 1) p.pls = a1; else if (a0 == 0) t.tls = a1; break;
    case 3: p.flushCode(a0, a1); break;
    case 11: case 12: { Msg ms; if (!iovs(p, a1, (s32)a2, false, ms.s) || !iovs(p, a3, (s32)a4, true, ms.r)) { e = EFAULT_; break; } if (trace) { u16 ty = 0; copyIov({{(u8*)&ty, 2}}, 0, ms.s, 0); if (ty == 0x102) { char b[201] = {}; u32 g = copyIov({{(u8*)b, 200}}, 0, ms.s, 16); for (u32 q = 0; q < g; q++) if (b[q] < 32) b[q] = ' '; logf("   %d writes to %d: %s", p.pid, (int)a0, b); } } u32 nq[8] = {}; if (trace) copyIov({{(u8*)nq, 32}}, 0, ms.s, 0); e = sendMsg(l, t, (int)a0, ms, n == 12); if ((nq[0] & 0xffff) == 0x105) { { u32 *q = nq, r[3] = {}; copyIov({{(u8*)r, 12}}, 0, ms.r, 0); logf("   %d.%d notify on %x: action %x flags %x event %x %x %x %x -> %d, %x %x id %x", p.pid, t.tid, a0, q[1], q[2], q[3], q[4], q[5], q[6], e, r[0], r[1], ms.rcvid); } } ret = ms.status; if (ms.err && !e) e = ms.err; if (t.lastCall == 1001) return; break; }
    case 13: e = reply(l, t, (int)a0, 0, {}, (int)a1); break;
    case 14: case 24: { Iovs v; if (!iovs(p, a1, (s32)a2, true, v)) { e = EFAULT_; break; } e = receive(l, t, (int)a0, v, a3, n == 24, ret); break; }
    case 15: { Iovs v; if (!iovs(p, a2, (s32)a3, false, v)) { e = EFAULT_; break; } e = reply(l, t, (int)a0, (s32)a1, v, 0); break; }
    case 16: case 17: case 23: {
        bool wr = n == 17; Iovs v; if (!iovs(p, a1, (s32)a2, !wr, v)) { e = EFAULT_; break; }
        auto i = rcvids.find((int)a0); if (i == rcvids.end() || i->second->serverPid != p.pid) { e = ESRCH_; break; }
        ret = wr ? copyIov(i->second->r, a3, v, 0) : copyIov(v, 0, (n == 23 && a4 == 1) ? i->second->r : i->second->s, a3); break; }
    case 19: { auto i = rcvids.find((int)a0); if (i == rcvids.end()) { e = ESRCH_; break; } if (!ok(a1, 48, P_WRITE)) { e = EFAULT_; break; } auto ch = i->second->sc->ch.lock(); if (!ch) { e = ESRCH_; break; } MsgInfo mi = infoOf(*i->second, *ch, total(i->second->s)); memcpy(m.host(a1), &mi, 48); break; }
    case 20: { auto i = p.coids.find((int)a0); if (i == p.coids.end()) { e = EBADF_; break; } auto ch = i->second->ch.lock(); if (!ch) { e = i->second->pid == 1 ? 0 : EBADF_; break; } putPulse(*ch, {i->second->sc->scoid, (s32)a2, a3, (int)a1 < 0 ? t.prio : (int)a1}); break; }
    case 21: { SigEvent x; if (!ev(a1, x)) { e = EFAULT_; break; } auto i = rcvids.find((int)a0); Process* cp = nullptr; Thread* ct = nullptr;
        if (i != rcvids.end()) { cp = i->second->client; ct = i->second->from; } else if (a0 == 0) { cp = &p; ct = &t; } else { int sc = (int)(a0 & 0xffff); for (auto& [id, ch] : p.chans) { auto s = ch->conns.find(sc); if (s != ch->conns.end()) { auto j = procs.find(s->second->clientPid); if (j != procs.end()) cp = j->second.get(); } } }
        if (!cp) { e = ESRCH_; break; } if (!ct && (int)a0 > 0) { int tid = 0; for (auto& [id, ch] : p.chans) { auto sc = ch->conns.find((int)(a0 & 0xffff)); if (sc != ch->conns.end() && (a0 >> 16) < sc->second->tidOf.size()) tid = sc->second->tidOf[a0 >> 16]; } auto o = cp->threads.find(tid); if (o != cp->threads.end() && !o->second->dead) ct = o->second; } if (trace) logf("   event for %d.%d: %x %x %x %x", cp->pid, ct ? ct->tid : 0, x.notify, x.a, x.value, x.code); deliver(*cp, ct, x); break; }
    case 25: case 10: case 9: break;
    case 22: if (a3 && ok(a3, 4, P_WRITE)) m.wr<u32>(a3, a2 ^ 0x5a5a1234); break;
    case 26: { int pid = (int)a1; SigInfo si; si.signo = (s32)(a3 & 0xffff); si.code = (s32)a4; si.pad[0] = p.pid; si.pad[1] = p.uid; si.pad[2] = a5; if (pid == 0) { pid = a2 ? p.pid : 0; }
        if (pid <= 0) { int g = pid ? -pid : p.pgrp; std::vector<Process*> v; for (auto& [id, q] : procs) if (q->pgrp == g && !q->zombie) v.push_back(q.get()); if (v.empty()) e = ESRCH_; for (auto* q : v) signal(*q, nullptr, si); break; }
        auto i = procs.find(pid); if (i == procs.end() || i->second->zombie) { e = ESRCH_; break; } Thread* th = nullptr; if (a2) { th = findThread(*i->second, (int)a2, t); if (!th) { e = ESRCH_; break; } } if (si.signo) e = signal(*i->second, th, si); break; }
    case 27: sigReturn(t, a0); return;
    case 28: exitProcess(p, 0, 11); break;
    case 29: { int sg = (int)a2; if (sg < 1 || sg > 64) { e = EINVAL_; break; } if (a1) p.sigstub = a1; auto& act = p.acts; SigAct nw, old = act.count(sg) ? act[sg] : SigAct{}; if (a3) { if (!ok(a3, 16, P_READ)) { e = EFAULT_; break; } memcpy(&nw, m.host(a3), 16); } /* signal() passes one buffer for both */ if (a4) { if (!ok(a4, 16, P_WRITE)) { e = EFAULT_; break; } memcpy(m.host(a4), &old, 16); } if (a3) act[sg] = nw; break; }
    case 30: { Thread* th = findThread(p, (int)a1, t); if (!th) { e = ESRCH_; break; } u32 s0 = 0, s1 = 0; if (a3) { if (!ok(a3, 8, P_READ)) { e = EFAULT_; break; } s0 = m.rd<u32>(a3); s1 = m.rd<u32>(a3 + 4); } if (a4) { if (!ok(a4, 8, P_WRITE)) { e = EFAULT_; break; } m.wr<u32>(a4, a2 == 5 ? 0 : th->sigmask[0]); m.wr<u32>(a4 + 4, a2 == 5 ? 0 : th->sigmask[1]); }
        if (a3) { if (a2 == 0) { th->sigmask[0] |= s0; th->sigmask[1] |= s1; } else if (a2 == 1) { th->sigmask[0] &= ~s0; th->sigmask[1] &= ~s1; } else if (a2 == 2) { th->sigmask[0] = s0; th->sigmask[1] = s1; } } break; }
    case 31: { if (!ok(a0, 8, P_READ)) { e = EFAULT_; break; } u32 o0 = t.sigmask[0], o1 = t.sigmask[1]; t.sigmask[0] = m.rd<u32>(a0); t.sigmask[1] = m.rd<u32>(a0 + 4); e = block(l, t, S_SIGSUSPEND); c.r(0) = e ? e : EINTR_; c.r(15) += 4; deliverSignals(l, t); (void)o0; (void)o1; return; }
    case 32: { if (!ok(a0, 8, P_READ)) { e = EFAULT_; break; } u32 w[2] = {m.rd<u32>(a0), m.rd<u32>(a0 + 4)}; t.sigwait[0] = w[0]; t.sigwait[1] = w[1]; for (;;) { bool got = false; for (auto* q : {&t.pending, &p.pending}) { for (auto i = q->begin(); i != q->end(); ++i) if (w[(i->signo - 1) / 32] >> ((i->signo - 1) % 32) & 1) { if (a1 && ok(a1, 40, P_WRITE)) memcpy(m.host(a1), &*i, 40); ret = i->signo; q->erase(i); got = true; break; } if (got) break; } if (got) break; e = block(l, t, S_SIGWAIT); if (e == EINTR_ && !t.kill) { bool any = false; for (auto* q : {&t.pending, &p.pending}) for (auto& s : *q) if (w[(s.signo - 1) / 32] >> ((s.signo - 1) % 32) & 1) any = true; if (any) { e = 0; continue; } } if (e) break; } break; }
    case 35: { auto ch = std::make_shared<Channel>(); ch->pid = p.pid; ch->chid = p.nextChid++; ch->flags = a0; p.chans[ch->chid] = ch; ret = ch->chid; break; }
    case 36: { auto i = p.chans.find((int)a0); if (i == p.chans.end()) e = EINVAL_; else destroyChannel(l, i->second); break; }
    case 39: { int co = 0; e = connect(p, (int)a1, (int)a2, a3, a4, co); ret = co; break; }
    case 40: { auto i = p.coids.find((int)a0); if (i != p.coids.end()) { e = detach(l, p, (int)a0); break; } bool f = false; for (auto& [id, ch] : p.chans) if (auto s = ch->conns.find((int)a0); s != ch->conns.end()) { f = true; if (s->second->refs <= 0) ch->conns.erase(s); } if (!f) e = EINVAL_; break; }
    case 41: { Process* q = &p; if (a0) { auto i = procs.find((int)a0); if (i == procs.end()) { e = EINVAL_; break; } q = i->second.get(); } auto i = q->coids.lower_bound((int)a1); if (i == q->coids.end()) { e = EINVAL_; break; } MsgInfo mi{}; mi.pid = i->second->pid; mi.chid = i->second->chid; mi.scoid = i->second->sc ? i->second->sc->scoid : 0; mi.coid = i->first; mi.flags = (s16)i->second->flags; if (a2) { if (!ok(a2, 48, P_WRITE)) { e = EFAULT_; break; } memcpy(m.host(a2), &mi, 48); } ret = i->first; break; }
    case 42: { Process* q = nullptr; for (auto& [id, ch] : p.chans) { auto s = ch->conns.find((int)a0); if (s != ch->conns.end()) { auto j = procs.find(s->second->clientPid); if (j != procs.end()) q = j->second.get(); } } if (!q && (int)a0 == -1) q = &p; if (!q) { e = EINVAL_; break; } u32 ng = std::min<u32>(a2, (u32)q->groups.size()); u32 h[] = {0, (u32)q->pid, (u32)q->sid, 0, q->uid, q->euid, q->suid, q->gid, q->egid, q->sgid, (u32)q->groups.size()}; if (!ok(a1, sizeof h + 4 * ng, P_WRITE)) { e = EFAULT_; break; } memcpy(m.host(a1), h, sizeof h); memcpy(m.host(a1 + sizeof h), q->groups.data(), 4 * ng); break; }
    case 43: { auto i = p.coids.find((int)a1); if (i == p.coids.end()) { e = EBADF_; break; } ret = i->second->flags; i->second->flags = (i->second->flags & ~a2) | (a3 & a2); break; }
    case 37: ret = 0; break;
    case 46: { Thread* n2 = newThread(p, a1, a2, a3, e, false); if (!n2) break; n2->sigmask[0] = t.sigmask[0]; n2->sigmask[1] = t.sigmask[1]; if (!a3 || !(m.rd<u32>(a3) & 2)) { n2->prio = t.prio; n2->policy = t.policy; } ret = n2->tid; startThread(n2); break; }
    case 47: { if ((s32)a0 == -1) { exitProcess(p, (int)a2, 0); cpuStop: t.cpu->stop(); return; } Thread* th = findThread(p, (int)a0, t); if (!th) { e = ESRCH_; break; } th->exitStatus = a2; th->kill = true; if (th == &t) goto cpuStop; th->cv.notify_all(); th->cpu->stop(); break; }
    case 48: for (auto& [id, o] : p.threads) if (o != &t && !o->dead) { o->kill = true; o->cv.notify_all(); if (o->cpu) o->cpu->stop(); } break;
    case 49: { auto i = p.threads.find((int)a0 ? (int)a0 : t.tid); if (i == p.threads.end()) { e = ESRCH_; break; } if (i->second->detached) { e = EINVAL_; break; } i->second->detached = true; if (i->second->dead) { delete i->second; p.threads.erase(i); } break; }
    case 50: { auto i = p.threads.find((int)a0); if (i == p.threads.end()) { e = ESRCH_; break; } Thread* th = i->second; if (th == &t) { e = EDEADLK_; break; } if (th->detached || th->joined) { e = EINVAL_; break; } th->joined = true; while (!th->dead && !e) { t.syncAddr = a0; e = block(l, t, S_JOIN); if (e == EINTR_ && !t.kill && !t.toActive) { /* signals do not end a join */ if (t.pending.empty() && p.pending.empty()) e = 0; } } if (e) { th->joined = false; break; } if (a1 && ok(a1, 4, P_WRITE)) m.wr<u32>(a1, th->exitStatus); p.threads.erase((int)a0); delete th; break; }
    case 51: { Thread* th = findThread(p, (int)a0, t); if (!th) { e = ESRCH_; break; } th->cancel = true; th->cancelStub = a1; th->cv.notify_all(); th->cpu->stop(); break; }
    case 52: case 53: { u32 cmd = n == 52 ? a0 : a2, d = n == 52 ? a1 : a3; Thread* th = n == 52 ? &t : findThread(p, (int)a1, t); if (cmd == 11 && th && ok(d, 8, P_READ)) { s32 nl = m.rd<s32>(d), bl = m.rd<s32>(d + 4); std::string old = th->name; if (nl >= 0) th->name = m.str(d + 8, std::min(nl, 100)); if (bl > 0 && ok(d + 8, bl, P_WRITE)) { memset(m.host(d + 8), 0, bl); memcpy(m.host(d + 8), old.data(), std::min<size_t>(bl - 1, old.size())); } } break; }
    case 55: case 56: case 57: e = n == 55 ? EPERM_ : 0; break;
    case 58: if (!t.intrPending) e = block(l, t, S_INTR); t.intrPending = false; break;
    case 59: case 60: case 61: break;
    case 66: if (a2 && ok(a2, 8, P_WRITE)) m.wr<u64>(a2, 0); break;
    case 67: if (a2 && ok(a2, 8, P_WRITE)) { m.wr<u32>(a2, 1000000); m.wr<u32>(a2 + 4, 0); } break;
    case 68: ret = a1 ? 4 : 3; break;
    case 70: { Timer tm; int id = 1; while (p.timers.count(id)) id++; tm.id = id; tm.clock = (int)a0; tm.pid = p.pid; tm.tid = t.tid; if (a1) { if (!ev(a1, tm.ev)) { e = EFAULT_; break; } } else { tm.ev.notify = 1; tm.ev.a = 14; } p.timers[id] = tm; ret = id; break; }
    case 71: if (!p.timers.erase((int)a0)) e = EINVAL_; break;
    case 72: case 74: { Timer* tm; if (n == 74) { auto& x = p.timers[0]; x.id = 0; x.clock = 0; x.pid = p.pid; x.tid = 0; x.ev.notify = 1; x.ev.a = 14; tm = &x; } else { auto i = p.timers.find((int)a0); if (i == p.timers.end()) { e = EINVAL_; break; } tm = &i->second; } u32 in = n == 74 ? a1 : a2, ou = n == 74 ? a2 : a3; u32 fl = n == 74 ? 0 : a1; u64 nw = monoNs(); if (ou) { if (!ok(ou, 16, P_WRITE)) { e = EFAULT_; break; } m.wr<u64>(ou, tm->next > nw ? tm->next - nw : 0); m.wr<u64>(ou + 8, tm->interval); } if (in) { if (!ok(in, 16, P_READ)) { e = EFAULT_; break; } u64 v = m.rd<u64>(in); tm->interval = m.rd<u64>(in + 8); if (tm->interval && tm->interval < 1000000) tm->interval = 1000000; tm->next = !v ? 0 : (fl & 0x80000000u) ? (tm->clock == 2 ? v : v > nowNs() ? nw + (v - nowNs()) : nw) : nw + v; timerCv.notify_all(); } break; }
    case 73: { Process* q = &p; if (a0) { auto i = procs.find((int)a0); if (i == procs.end()) { e = ESRCH_; break; } q = i->second.get(); } auto i = (a2 & 1) ? q->timers.lower_bound((int)a1) : q->timers.find((int)a1); if (i == q->timers.end()) { e = EINVAL_; break; } if (!ok(a3, 64, P_WRITE)) { e = EFAULT_; break; } memset(m.host(a3), 0, 64); u64 nw = monoNs(); u64 rem = i->second.next > nw ? i->second.next - nw : 0; m.wr<u64>(a3, i->second.interval); m.wr<u64>(a3 + 8, rem); m.wr<u64>(a3 + 16, i->second.interval); m.wr<u64>(a3 + 24, rem); m.wr<u32>(a3 + 32, i->second.next ? 1 : 0); m.wr<u32>(a3 + 36, i->second.tid); m.wr<u32>(a3 + 40, (u32)i->second.ev.notify); ret = i->first; break; }
    case 75: { t.toEv = SigEvent{}; t.toEv.notify = 5; if (a2 && !ev(a2, t.toEv)) { e = EFAULT_; break; } u64 v = 0; if (a3) { if (!ok(a3, 8, P_READ)) { e = EFAULT_; break; } v = m.rd<u64>(a3); } u64 nw = monoNs(); u32 fl = a1; t.toMask = fl & 0x00ffffff; t.toActive = true; t.toAt = (fl & (1u << 25)) || !v ? nw : (fl & 0x80000000u) ? ((a0 & 0xff) == 2 ? v : v > nowNs() ? nw + (v - nowNs()) : nw) : nw + v; keepTo = true;
        // A QNX clock ticks once a millisecond and no timed wait ends sooner. BlackBerry's data service has Python switch threads every
        // 10 microseconds and relies on that: honoured exactly, the threads only ever hand its lock to each other.
        if (v && (t.toMask & (1u << S_CONDVAR))) t.toAt = std::max<u64>(t.toAt, nw + 1000000);
        if (t.toMask & (1u << S_NANOSLEEP)) { t.toMask = 1u << S_NANOSLEEP; int r = block(l, t, S_NANOSLEEP); keepTo = false; if (a4 && ok(a4, 8, P_WRITE)) { u64 z = monoNs(); m.wr<u64>(a4, t.toAt > z ? t.toAt - z : 0); } e = r; } break; }
    case 78: { if (!ok(a1, 8, P_WRITE)) { e = EFAULT_; break; } s32 pr = 0, fl = 0, ck = 0; if (a2 && ok(a2, 32, P_READ)) { pr = m.rd<s32>(a2); fl = m.rd<s32>(a2 + 4); ck = m.rd<s32>(a2 + 12); } u32 ty = a0; if (ty == 0xffffffff || ty == 0) { u32 cnt = 0; if (!(fl & 2)) cnt |= 0x80000000; if (fl & 4) cnt |= 0x40000000; if (pr == 1) cnt |= 0x10000000; m.wr<u32>(a1, cnt); m.wr<u32>(a1 + 4, 0); } else if (ty == 0xfffffffb) { m.wr<u32>(a1, (u32)ck); m.wr<u32>(a1 + 4, ty); } else if (ty == 0xfffffffc) { m.wr<u32>(a1, a2 ? (u32)ck : 0); if (a2) m.wr<u32>(a1, m.rd<u32>(a2)); m.wr<u32>(a1 + 4, ty); } else { m.wr<u32>(a1 + 4, ty); } break; }
    case 79: if (ok(a0, 8, P_WRITE)) m.wr<u32>(a0 + 4, 0xfffffffe); else e = EFAULT_; break;
    case 80: if (!ok(a0, 8, P_WRITE)) e = EFAULT_; else e = lockMutex(a0); break;
    case 81: if (!ok(a0, 8, P_WRITE)) e = EFAULT_; else unlockMutex(a0); break;
    case 82: { if (!ok(a0, 8, P_WRITE) || !ok(a1, 8, P_WRITE)) { e = EFAULT_; break; } if (m.rd<u32>(a0 + 4) == FREE_INIT || m.rd<u32>(a0 + 4) == 0) m.wr<u32>(a0 + 4, 0xfffffffb); u32 held = m.rd<u32>(a1) & 0xffffff; __atomic_fetch_and(m.host<u32>(a1), 0xff000000u, 5); /* libc leaves the hold count to the kernel here */ unlockMutex(a1); e = blockOn(l, t, S_CONDVAR, a0); bool to = t.toActive; t.toActive = false; int r = lockMutex(a1); if (!r) m.wr<u32>(a1, (m.rd<u32>(a1) & 0xff000000u) | held); t.toActive = to; if (r && !e) e = r; if (e == EINTR_ && !t.kill) e = 0; break; }
    case 83: { if (!ok(a0, 8, P_WRITE)) { e = EFAULT_; break; } auto k = m.key(a0); while (Thread* o = waiter(k, S_CONDVAR)) { wakeUp(*o); if (!a1) break; } break; }
    case 84: { if (!ok(a0, 8, P_WRITE)) { e = EFAULT_; break; } __atomic_fetch_add(m.host<u32>(a0), 1, 5); if (Thread* b = waiter(m.key(a0), S_SEM)) wakeUp(*b); break; }
    case 85: { if (!ok(a0, 8, P_WRITE)) { e = EFAULT_; break; } for (;;) { u32* w = m.host<u32>(a0); u32 v = __atomic_load_n(w, 5); if ((s32)v > 0) { if (__atomic_compare_exchange_n(w, &v, v - 1, false, 5, 5)) break; continue; } if (a1) { e = EAGAIN_; break; } e = blockOn(l, t, S_SEM, a0); if (e) break; } break; }
    case 86: case 87: break;
    case 88: { Process* q = &p; if (a0) { auto i = procs.find((int)a0); if (i == procs.end()) { e = ESRCH_; break; } q = i->second.get(); } Thread* th = q == &p ? findThread(p, (int)a1, t) : q->threads.empty() ? nullptr : q->threads.begin()->second; if (!th) { e = ESRCH_; break; } if (a2) { if (!ok(a2, 40, P_WRITE)) { e = EFAULT_; break; } memset(m.host(a2), 0, 40); m.wr<s32>(a2, th->prio); m.wr<s32>(a2 + 4, th->prio); } ret = th->policy; break; }
    case 89: { Thread* th = a0 && (int)a0 != p.pid ? nullptr : findThread(p, (int)a1, t); if (th && a3 && ok(a3, 4, P_READ)) { th->prio = m.rd<s32>(a3); if (a2) th->policy = (int)a2; } break; }
    case 90: l.unlock(); std::this_thread::yield(); c.r(0) = 0; return;
    case 91: if (!ok(a2, 64, P_WRITE)) { e = EFAULT_; break; } memset(m.host(a2), 0, 64); m.wr<s32>(a2, 1); m.wr<s32>(a2 + 4, 63); m.wr<u64>(a2 + 8, 4000000); m.wr<s32>(a2 + 16, 63); break;
    case 92: e = ENOSYS_; break;
    case 1: break;
    default: warnOnce("unimplemented kernel call " + std::to_string(n) + " from " + p.exe); e = ENOSYS_;
    }
    if (!keepTo) t.toActive = false;
    (void)pair; (void)ret1;
    if (t.kill) { t.cpu->stop(); return; }
    if (!traceExe.empty()) trace = p.exe.find(traceExe) != std::string::npos;
    if (trace && e) logf("   %d.%d -> error %d", p.pid, t.tid, e);
    if (e && !traceExe.empty() && p.exe.find(traceExe.substr(0, traceExe.find_first_of(",#"))) != std::string::npos) logf("%s(%d).%d call %u gives error %d", p.exe.c_str(), p.pid, t.tid, n, e);
    if (e) { c.r(0) = (u32)e; c.r(15) += 4; } else c.r(0) = ret;
    if (!t.pending.empty() || !p.pending.empty() || t.cancel) t.cpu->stop();
}
}

namespace q {
void Kernel::stallWatch() {
    std::thread([this] {
        for (;;) {
            usleep(1500); if (K.try_lock()) { K.unlock(); continue; } u64 t0 = monoNs(), w = holder; int same = 0;
            while (!K.try_lock()) { usleep(300); u64 n = holder; if (n != w) { w = n; t0 = monoNs(); } same++; } K.unlock(); u64 d = monoNs() - t0;
            if (d > 6000000) logf("kernel lock held %.1f ms by process %u call %u detail %x", d / 1e6, (u32)(w >> 16 & 0xffff), (u32)(w >> 32), (u32)(w & 0xffff));
        }
    }).detach();
}
}
