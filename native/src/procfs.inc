// /proc/<pid>/as: what other programs may ask about a process. Included by system.cpp.
#pragma pack(push, 4)
struct ProcInfo { s32 pid, parent; u32 flags, umask; s32 child, sibling, pgrp, sid; u64 base, stack; u32 uid, gid, euid, egid, suid, sgid; u32 sigIgnore[2], sigQueue[2], sigPending[2]; u32 chancons, fdcons, threads, timers; u64 start, utime, stime, cutime, cstime; u8 prio, r2[7], ext[8]; u64 pls, sigstub, canstub, priv; u32 appid, r3; u64 r4[8]; };
struct ThreadInfo { s32 pid, tid; u32 flags; u16 why, what; u64 ip, sp, stkbase, tls; u32 stksize, tidFlags; u8 prio, realPrio, policy, state; s16 call; u16 cpu; u32 timeout; s32 lastChid; u32 blocked[2], pending[2]; SigInfo info; u32 on[8]; u64 start, sutime; u8 ext[8]; u64 since, r2[4]; };
struct ProcMap { u64 vaddr, size; u32 flags, dev; u64 off, ino, paddr; };
struct ProcChan { u32 chid; u8 type, z; u16 flags; u32 send, pulse, recv, reply, pad[6]; };
#pragma pack(pop)
static_assert(sizeof(ProcInfo) == 0x110 && sizeof(ThreadInfo) == 0xe0 && sizeof(ProcMap) == 0x30 && sizeof(ProcChan) == 0x30);
struct ProcOcb : PathOcb {
    int pid, cur = 1; u64 pos = 0; ProcOcb(int i) : pid(i) {}
    Process* find(Kernel& k) { auto i = k.procs.find(pid); return i == k.procs.end() || i->second->dying ? nullptr : i->second.get(); }
    static u32 baseOf_(Process& p) { for (auto& [a, r] : p.mem.regions()) if (r.tag == p.exe) return a; return 0; }
    int seek(int w, s64 o, u64& r) override { if (w == 0) pos = (u64)o; else if (w == 1) pos += o; else return EINVAL_; r = pos; return 0; }
    int read(Kernel& k, Msg& m, u32 n) override { Process* p = find(k); if (!p) return ESRCH_; n = std::min(n, total(m.r) - std::min(total(m.r), m.rOff)); u32 got = 0; while (got < n) { u64 a = pos + got; u32 c = std::min<u32>(n - got, kPage - (a & (kPage - 1))); if (a >> 32 || !p->mem.check((u32)a, c, P_READ)) break; m.write(p->mem.host<u8>((u32)a), c, got); got += c; } if (n && !got) return EFAULT_; pos += got; m.status = (int)got; return 0; }
    int write(Kernel& k, Process&, Msg& m, u32 n) override { Process* p = find(k); if (!p) return ESRCH_; std::string b = m.bytes(16, n); if (pos >> 32 || !p->mem.check((u32)pos, (u32)b.size(), P_READ)) return EFAULT_; memcpy(p->mem.host<u8>((u32)pos), b.data(), b.size()); pos += b.size(); m.status = (int)b.size(); return 0; }
    static void info(Kernel& k, Process& p, ProcInfo& o) {
        o.pid = p.pid; o.parent = p.ppid; o.flags = (p.hold ? 0x100 : 0) | (p.pid == p.sid ? 0x10000 : 0) | (p.zombie ? 8 : 0) | (p.flags & 1 ? 0x10 : 0); o.umask = p.umask; for (auto& [id, c] : k.procs) { if (c->ppid == p.pid && !o.child) o.child = id; if (c->ppid == p.ppid && id > p.pid && !o.sibling) o.sibling = id; }
        o.pgrp = p.pgrp; o.sid = p.sid; o.base = baseOf_(p); if (!p.threads.empty()) { auto* t = p.threads.begin()->second; o.stack = t->stackLo + t->stackSize; o.prio = (u8)t->prio; }
        o.uid = p.uid; o.gid = p.gid; o.euid = p.euid; o.egid = p.egid; o.suid = p.suid; o.sgid = p.sgid; for (auto& [s, a] : p.acts) if (a.handler == 1) o.sigIgnore[(s - 1) / 32] |= 1u << ((s - 1) % 32); for (auto& s : p.pending) o.sigPending[(s.signo - 1) / 32] |= 1u << ((s.signo - 1) % 32);
        for (auto& [id, c] : p.coids) (id < (int)kSide ? o.fdcons : o.chancons)++; for (auto& [id, t] : p.threads) o.threads += !t->dead; o.timers = (u32)p.timers.size(); o.start = nowNs() - (monoNs() - p.started); o.pls = p.pls; o.sigstub = p.sigstub; for (auto& [a, r] : p.mem.regions()) if (!r.fd) o.priv += r.end - a; o.appid = (u32)p.sid;
    }
    static void thread(Process& p, Thread& t, ThreadInfo& o) {
        o.pid = p.pid; o.tid = t.tid; o.flags = p.hold ? 3 : 0; o.ip = t.cpu ? t.cpu->r(15) : 0; o.sp = t.cpu ? t.cpu->r(13) : 0; o.stkbase = t.stackLo; o.stksize = t.stackSize; o.tls = t.tls; o.prio = o.realPrio = (u8)t.prio; o.policy = (u8)t.policy; o.state = t.dead ? 0 : p.hold ? 3 : (u8)t.state; o.call = (s16)t.lastCall; memcpy(o.blocked, t.sigmask, 8); o.start = nowNs() - (monoNs() - t.started);
        if (t.state == S_REPLY || t.state == S_SEND) { auto c = p.coids.find((int)t.syncAddr); if (c != p.coids.end()) { o.on[1] = c->second->pid; o.on[2] = t.syncAddr; o.on[3] = c->second->chid; } } else if (t.state == S_MUTEX || t.state == S_CONDVAR || t.state == S_SEM) o.on[1] = t.syncAddr;
    }
    int devctl(Kernel& k, Process&, Msg& m, u32 d, u32 n) override {
        struct Rep { u32 z; s32 ret; u32 n; s32 z2; } r{0, 0, 0, 0}; Process* p = find(k); if (!p) return ESRCH_; if (((d >> 8) & 0xff) != 8) return ENOTTY_;
        auto give = [&](const void* v, size_t len) { r.n = (u32)std::min<size_t>(len, n); m.out(r); m.write(v, r.n, 16); return 0; }; auto done = [&] { m.out(r); return 0; };
        auto list = [&](auto& v) { r.ret = (s32)v.size(); size_t c = std::min(v.size() * sizeof v[0], (size_t)n / sizeof v[0] * sizeof v[0]); return give(v.data(), c); }; u32 cmd = d & 0xff;
        auto status = [&](int tid, bool exact) { for (auto i = p->threads.lower_bound(tid); i != p->threads.end(); ++i) if (!i->second->dead && (!exact || i->first == tid)) { ThreadInfo o{}; thread(*p, *i->second, o); return give(&o, sizeof o); } return (int)ESRCH_; };
        switch (cmd) {
        case 0: { u32 a = kSyspage; if (!p->mem.check(a, 4, P_READ)) return EIO_; u32 sz = p->mem.rd<u16>(a + 2); sz = std::min(sz, n); if (!p->mem.check(a, sz, P_READ)) return EIO_; return give(p->mem.host<u8>(a), sz); }
        case 1: { ProcInfo o{}; info(k, *p, o); return give(&o, sizeof o); }
        case 2: case 20: { std::vector<ProcMap> v; u32 sp = 0; for (auto& [id, t] : p->threads) if (t->tls) sp = std::max(sp, t->stackLo); for (auto& [a, g] : p->mem.regions()) { ProcMap e{}; e.vaddr = a; e.size = g.end - a; e.flags = (g.fd ? 1u : 2u) | (g.prot & 7) << 8 | (g.tag.size() && g.tag[0] == '/' ? 0 : 0x80000) | (a == sp ? 0x1000 : 0); e.off = g.off; e.ino = g.ino; e.dev = 1; e.paddr = a; v.push_back(e); } return list(v); }
        case 3: { u64 at = d >> 31 ? m.in<u64>(16) : baseOf_(*p); std::string nm = p->exe; if (d >> 31) for (auto& [a, g] : p->mem.regions()) if (at >= a && at < g.end) nm = g.tag; std::string o((char*)&at, 8); o += nm; o += '\0'; return give(o.data(), o.size()); }
        case 4: { s32 tid = m.in<s32>(16), sig = m.in<s32>(20); if (sig <= 0) return EINVAL_; SigInfo si; si.signo = sig; si.code = m.in<s32>(24); auto t = p->threads.find(tid); k.signal(*p, t == p->threads.end() ? nullptr : t->second, si); return done(); }
        case 5: p->hold = true; for (auto& [id, t] : p->threads) if (t->cpu) t->cpu->stop(); return n >= sizeof(ThreadInfo) ? status(cur, false) : done();
        case 6: return n >= sizeof(ThreadInfo) ? status(cur, false) : done();
        case 7: return d >> 31 ? status(m.in<s32>(20), false) : status(cur, false);
        case 8: { s32 t = m.in<s32>(16); if (!p->threads.count(t)) return ESRCH_; cur = t; return done(); }
        case 9: p->hold = false; for (auto& [id, t] : p->threads) t->cv.notify_all(); return done();
        case 10: { auto t = p->threads.find(cur); if (t == p->threads.end() || !t->second->cpu) return ESRCH_; u32 g[17]; for (int i = 0; i < 16; i++) g[i] = t->second->cpu->r(i); g[16] = t->second->cpu->cpsr(); r.ret = 68; return give(g, 68); }
        case 18: case 19: return done();
        case 23: case 24: return done();
        case 29: { std::vector<ProcChan> v; for (auto& [id, c] : p->chans) { ProcChan e{}; e.chid = (u32)id; e.flags = (u16)c->flags; e.send = (u32)c->sendq.size(); e.pulse = (u32)c->pulses.size(); e.recv = (u32)c->receivers.size(); v.push_back(e); } return list(v); }
        }
        k.warnOnce("process info request " + hex(std::string((char*)&d, 4))); return ENOTTY_;
    }
};
