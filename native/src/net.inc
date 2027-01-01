// Sockets: what io-pkt does on a phone. /dev/socket/<family> opens a socket, everything else is a request on it.
// Included by system.cpp. Internet sockets are sockets of the phone. Connections between BB10 programs (127.0.0.1) never reach the
// phone's network: they are private socket files in the app's own folder, so no other app can talk to BlackBerry's services.
// Name lookups go to 127.0.0.1:53, where the phone's own resolver answers.
#ifdef __ANDROID__
#include <android/multinetwork.h>
#endif
namespace {
constexpr int N_NOTSOCK = 238, N_OPNOTSUPP = 103, N_AFNOSUPPORT = 247, N_ADDRINUSE = 248, N_ADDRNOTAVAIL = 249, N_CONNRESET = 254, N_ISCONN = 256, N_NOTCONN = 257, N_CONNREFUSED = 261, N_INPROGRESS = 236, N_ALREADY = 237, N_NOPROTOOPT = 242, N_DESTADDRREQ = 239;
int netErr(int e) {
    switch (e) { case 0: return 0; case EINPROGRESS: return N_INPROGRESS; case EALREADY: return N_ALREADY; case ENOTSOCK: return N_NOTSOCK; case EDESTADDRREQ: return N_DESTADDRREQ; case EMSGSIZE: return 240; case EPROTOTYPE: return 241; case ENOPROTOOPT: return N_NOPROTOOPT; case EPROTONOSUPPORT: return 243; case EOPNOTSUPP: return N_OPNOTSUPP; case EAFNOSUPPORT: return N_AFNOSUPPORT; case EADDRINUSE: return N_ADDRINUSE; case EADDRNOTAVAIL: return N_ADDRNOTAVAIL;
        case ENETDOWN: return 250; case ENETUNREACH: return 251; case ENETRESET: return 252; case ECONNABORTED: return 253; case ECONNRESET: return N_CONNRESET; case ENOBUFS: return 255; case EISCONN: return N_ISCONN; case ENOTCONN: return N_NOTCONN; case ESHUTDOWN: return 258; case ETIMEDOUT: return ETIMEDOUT_; case ECONNREFUSED: return N_CONNREFUSED; case EHOSTDOWN: return 264; case EHOSTUNREACH: return 265; default: return fromHost(e); }
}
struct SockOcb;
// One thread polls for everybody who waits: guest threads inside a call, and programs that asked for an event with select() or poll().
struct NetPoller {
    struct Wait { int fd; short ev; u64 until; Thread* t; SockOcb* s; int pid, tid; SigEvent e; u32 want, ext; }; std::vector<Wait> v; int wake = -1; bool started = false;
    void kick() { u64 one = 1; if (::write(wake, &one, 8) < 0) { } }
    void add(Kernel& k, const Wait& w) { if (!started) { started = true; wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK); std::thread([this, &k] { run(k); }).detach(); } v.push_back(w); kick(); }
    void drop(Thread* t) { std::erase_if(v, [&](auto& w) { return w.t == t; }); } void drop(SockOcb* s, int pid) { std::erase_if(v, [&](auto& w) { return w.s == s && !w.t && w.pid == pid; }); } void drop(SockOcb* s) { std::erase_if(v, [&](auto& w) { return w.s == s && !w.t; }); if (started) kick(); }
    void run(Kernel& k);
} poller;

struct SockOcb : BaseOcb {
    Kernel& k; int fd = -1, dom, type, proto; bool local = false /* talks inside the app */, listening = false, connected = false, connecting = false, dns = false; std::string file, mine, peer; u64 rcvTo = 0, sndTo = 0; std::map<std::pair<int, int>, std::string> opts; int query = -1; std::string answer; bool resolver = false;
    SockOcb(Kernel& k_, int d, int t, int p) : k(k_), dom(d), type(t), proto(p) {}
    ~SockOcb() override { poller.drop(this); if (fd >= 0) close(fd); if (query >= 0) close(query); if (listening && !file.empty()) ::unlink(file.c_str()); }
    int hostFd() override { return -1; } int stat(Kernel&, void* o) override { devStat(0xc000 | 0666, 0x600, o); return 0; }
    bool inet() const { return dom == 2 || dom == 24; }
    std::string portFile(int port) const { return k.fsRoot + "/net/" + (type == 1 ? "t" : "u") + std::to_string(port); }
    // ---- addresses. A guest address is {length, family, ...}
    static int portOf(const std::string& a) { return a.size() >= 4 ? (u8)a[2] << 8 | (u8)a[3] : 0; }
    static bool any(const std::string& a) { size_t o = (u8)a[1] == 24 ? 8 : 4, n = (u8)a[1] == 24 ? 16 : 4; for (size_t i = o; i < o + n && i < a.size(); i++) if (a[i]) return false; return true; }
    static bool loop(const std::string& a) { if ((u8)a[1] == 2) return a.size() >= 8 && (u8)a[4] == 127; if (a.size() < 24) return false; bool z = true; for (int i = 8; i < 18; i++) z &= !a[i]; return z && ((!a[18] && !a[19] && !a[20] && !a[21] && !a[22] && a[23] == 1) || ((u8)a[18] == 255 && (u8)a[19] == 255 && (u8)a[20] == 127)); }
    std::string local4(int port) const { std::string a; if (dom == 24) { a.assign(28, 0); a[0] = 28; a[1] = 24; a[23] = 1; } else { a.assign(16, 0); a[0] = 16; a[1] = 2; a[4] = 127; a[7] = 1; } a[2] = (char)(port >> 8); a[3] = (char)port; return a; }
    static socklen_t toHost(const std::string& a, sockaddr_storage& s) { memset(&s, 0, sizeof s); memcpy(&s, a.data(), std::min(a.size(), sizeof s)); s.ss_family = (u8)a[1] == 24 ? AF_INET6 : AF_INET; return (u8)a[1] == 24 ? sizeof(sockaddr_in6) : sizeof(sockaddr_in); }
    static std::string toGuest(const sockaddr_storage& s, socklen_t n) { if (s.ss_family != AF_INET && s.ss_family != AF_INET6) return {}; n = s.ss_family == AF_INET6 ? 28 : 16; std::string a((const char*)&s, n); a[0] = (char)n; a[1] = s.ss_family == AF_INET6 ? 24 : 2; return a; }
    int unixAddr(const std::string& f, sockaddr_un& u) { memset(&u, 0, sizeof u); u.sun_family = AF_UNIX; if (f.size() >= sizeof u.sun_path) return 78; memcpy(u.sun_path, f.c_str(), f.size()); return 0; }
    std::string pathFile(const std::string& a) const { std::string g(a.data() + 2, strnlen(a.data() + 2, a.size() - 2)); return k.fsRoot + "/net/f" + std::to_string(std::hash<std::string>{}(g)); }
    int open() { int d = dom == 1 ? AF_UNIX : dom == 24 ? AF_INET6 : dom == 2 ? AF_INET : -1; if (d < 0) return N_AFNOSUPPORT; if (d != AF_UNIX && type == 3) return EPERM_; local = d == AF_UNIX; fd = ::socket(d, (type == 1 ? SOCK_STREAM : type == 5 ? SOCK_SEQPACKET : SOCK_DGRAM) | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); return fd < 0 ? netErr(errno) : 0; }
    int goLocal() { if (local) return 0; int n = ::socket(AF_UNIX, (type == 1 ? SOCK_STREAM : SOCK_DGRAM) | SOCK_CLOEXEC | SOCK_NONBLOCK, 0); if (n < 0) return netErr(errno); if (dup3(n, fd, O_CLOEXEC) < 0) { close(n); return netErr(errno); } close(n); local = true; return 0; }
    // ---- waiting: gives up the kernel lock until the socket is ready
    int wait(Lk_& l, Thread& t, short ev, u64 ns, int f = -2) {
        u64 until = ns ? monoNs() + ns : 0; poller.add(k, {f == -2 ? fd : f, ev, until, &t, this, 0, 0, {}, 0, 0}); int e = k.block(l, t, S_REPLY); poller.drop(&t); return e;
    }
    bool blocking(u32 flags = 0) const { return !(ioflag & Q_NONBLOCK) && !(flags & 0x80); }
    static int hostFlags(u32 f) { return (f & 1 ? MSG_OOB : 0) | (f & 2 ? MSG_PEEK : 0) | (f & 0x40 ? MSG_WAITALL : 0) | MSG_NOSIGNAL | MSG_DONTWAIT; }
    static std::vector<iovec> slice(const Iovs& v, u32 off, u32 len) { std::vector<iovec> o; for (auto& x : v) { if (off >= x.n) { off -= x.n; continue; } u32 n = std::min(x.n - off, len); if (n) o.push_back({x.p + off, n}); len -= n; off = 0; if (!len || o.size() >= 1000) break; } return o; }

    int bindTo(Process& p, const std::string& a) {
        if (a.size() < 2) return EINVAL_;
        if (dom == 1) { std::string g(a.data() + 2, strnlen(a.data() + 2, a.size() - 2)); int e = 0; g = k.canon(k.pathOf(p, g), true, e); u8 st[72]; if (!k.statPath(g, st)) return N_ADDRINUSE; k.makeParents(g); int n = ::open((k.fsRoot + "/rw" + g).c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600); if (n < 0) return fromHost(errno); close(n); k.setMeta(g, {p.euid, p.egid, 0777}); file = pathFile("  " + g); ::unlink(file.c_str()); sockaddr_un u; if (int x = unixAddr(file, u)) return x; if (::bind(fd, (sockaddr*)&u, sizeof u)) return netErr(errno); mine = a; return 0; }
        if (a.size() < 8) return EINVAL_; if (type == 1) {      // a TCP address is only noted: who connects or listens decides where it leads
            int port = portOf(a); struct stat s; if (!port) { static int next = 49152; do { port = next; next = next >= 65000 ? 49152 : next + 1; } while (!lstat(portFile(port).c_str(), &s)); } mine = a; mine[2] = (char)(port >> 8); mine[3] = (char)port; return 0; }
        if (loop(a)) { if (int e = goLocal()) return e; int port = portOf(a); struct stat s; if (!port) { static int next = 49152; do { port = next++; } while (!lstat(portFile(port).c_str(), &s)); } file = portFile(port); ::unlink(file.c_str()); sockaddr_un u; if (int x = unixAddr(file, u)) return x; if (::bind(fd, (sockaddr*)&u, sizeof u)) return netErr(errno); listening = true; mine = local4(port); return 0; }
        sockaddr_storage s; socklen_t n = toHost(a, s); if (::bind(fd, (sockaddr*)&s, n)) return netErr(errno); return 0;
    }
    int listenOn(int back) {
        if (type != 1 && type != 5) return N_OPNOTSUPP; if (listening) return 0; if (dom != 1) { if (mine.empty()) return N_DESTADDRREQ; int e = goLocal(); if (e) return e; file = portFile(portOf(mine)); sockaddr_un u; if (int x = unixAddr(file, u)) return x;
            int c = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0); bool used = c >= 0 && !::connect(c, (sockaddr*)&u, sizeof u); if (c >= 0) close(c); if (used) return N_ADDRINUSE; ::unlink(file.c_str()); if (::bind(fd, (sockaddr*)&u, sizeof u)) return netErr(errno); }
        if (::listen(fd, 128)) return netErr(errno); listening = true; return 0;
    }
    int connectTo(Lk_& l, Thread& t, const std::string& a) {
        if (a.size() < 2) return EINVAL_; bool dg = type == 2; if (connected && !dg) return N_ISCONN; if (connecting) return N_ALREADY;
        if (dg && inet() && (a[1] == 0 || (a.size() >= 8 && any(a) && !portOf(a)))) { connected = resolver = false; peer.clear(); return 0; }
        if (inet() && a.size() < 8) return EINVAL_; if (inet() && portOf(a) == 53 && dg && loop(a)) { resolver = connected = true; peer = a; return 0; }
        if (dom == 1 || loop(a) || any(a)) {
            std::string f; if (dom == 1) { std::string g(a.data() + 2, strnlen(a.data() + 2, a.size() - 2)); int e = 0; g = k.canon(k.pathOf(*t.p, g), true, e); f = pathFile("  " + g); } else { if (int e = goLocal()) return e; f = portFile(portOf(a)); }
            sockaddr_un u; if (int x = unixAddr(f, u)) return x; for (;;) { if (!::connect(fd, (sockaddr*)&u, sizeof u)) break; if (errno == ENOENT || errno == ECONNREFUSED) return dom == 1 && errno == ENOENT ? ENOENT_ : N_CONNREFUSED; if (errno != EAGAIN) return netErr(errno); int e = wait(l, t, 0, 5000000, -1); if (e && e != ETIMEDOUT_) return e; }
            connected = true; peer = a; if (inet() && mine.empty()) { static int eph = 40000; mine = local4(eph = eph >= 49000 ? 40000 : eph + 1); } return 0;
        }
        sockaddr_storage s; socklen_t n = toHost(a, s); peer = a; if (!::connect(fd, (sockaddr*)&s, n)) { connected = true; return 0; } if (errno != EINPROGRESS) return netErr(errno); connecting = true; if (!blocking()) return N_INPROGRESS;
        int e = wait(l, t, POLLOUT, sndTo); if (e) return e; return settle();
    }
    int settle() { int e = 0; socklen_t n = sizeof e; if (!connecting) return 0; ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n); connecting = false; connected = !e; return netErr(e); }
    int accept(Lk_& l, Thread& t, Connection& c, Msg& m) {
        if (!listening) return EINVAL_; for (;;) {
            sockaddr_storage s; socklen_t n = sizeof s; int a = ::accept4(fd, (sockaddr*)&s, &n, SOCK_CLOEXEC | SOCK_NONBLOCK); if (a < 0) { if (errno == EINTR || errno == ECONNABORTED) continue; if (errno != EAGAIN) return netErr(errno); if (!blocking()) return EAGAIN_; if (int e = wait(l, t, POLLIN, rcvTo)) return e == ETIMEDOUT_ ? EAGAIN_ : e; continue; }
            auto o = std::make_shared<SockOcb>(k, dom, type, proto); o->fd = a; o->local = local; o->connected = true; o->ioflag = ioflag; o->path = path; o->mine = mine; static int eph = 50000; if (inet()) o->peer = local4(eph = eph >= 60000 ? 50000 : eph + 1); else o->peer = std::string("\2\1", 2); m.write(o->peer.data(), (u32)o->peer.size()); m.status = (int)o->peer.size(); c.ocb = o; return 0;
        }
    }
    // ---- the phone's resolver, which knows about VPNs and private DNS
    int ask(const std::string& q) {
#ifdef __ANDROID__
        if (query >= 0) close(query); query = android_res_nsend(NETWORK_UNSPECIFIED, (const u8*)q.data(), q.size(), 0); if (query < 0) { int e = -query; query = -1; return netErr(e); }
#endif
        return 0;
    }
    int getAnswer() {
        if (!answer.empty()) return 1; if (query < 0) return 0; pollfd f{query, POLLIN, 0}; if (::poll(&f, 1, 0) <= 0) return 0; answer.assign(8192, 0); int rc = 0, n = -1;
#ifdef __ANDROID__
        n = android_res_nresult(query, &rc, (u8*)answer.data(), answer.size());
#endif
        query = -1; if (n < 0) { answer.clear(); return -1; } answer.resize(n); return 1;
    }
    // ---- data. "from" receives the sender's address
    int recvIn(Lk_& l, Thread& t, const Iovs& r, u32 off, u32 len, u32 flags, std::string* from, u32& got, u32* outFlags) {
        if (resolver) { for (;;) { int a = getAnswer(); if (a < 0) return N_CONNREFUSED; if (a) break; if (!blocking(flags)) return EAGAIN_; if (query < 0) return EAGAIN_; if (int e = wait(l, t, POLLIN, rcvTo, query)) return e == ETIMEDOUT_ ? EAGAIN_ : e; } got = std::min(len, (u32)answer.size()); copyIov(r, off, {{(u8*)answer.data(), got}}, 0); if (!(flags & 2)) answer.clear(); if (from) *from = peer; return 0; }
        if (connecting) { pollfd f{fd, POLLOUT, 0}; if (::poll(&f, 1, 0) > 0) if (int e = settle()) return e; } u32 done = 0;
        for (;;) {
            auto v = slice(r, off + done, len - done); sockaddr_storage s; msghdr h{}; h.msg_name = &s; h.msg_namelen = sizeof s; h.msg_iov = v.data(); h.msg_iovlen = v.size(); ssize_t n = ::recvmsg(fd, &h, hostFlags(flags & ~0x40u));
            if (n >= 0) { done += (u32)n; if (outFlags) *outFlags = (h.msg_flags & MSG_TRUNC ? 0x10 : 0) | (h.msg_flags & MSG_OOB ? 1 : 0); if (from) *from = type == 2 && h.msg_namelen && !local ? toGuest(s, h.msg_namelen) : type == 2 ? peer.empty() && inet() ? local4(0) : peer : std::string(); if (type == 1 && (flags & 0x40) && n && done < len && blocking(flags)) continue; got = done; return 0; }
            if (errno == EINTR) continue; if (errno != EAGAIN) { if (done) { got = done; return 0; } return netErr(errno); } if (!blocking(flags)) { if (done) { got = done; return 0; } return EAGAIN_; }
            if (int e = wait(l, t, POLLIN, rcvTo)) { if (done) { got = done; return 0; } return e == ETIMEDOUT_ ? EAGAIN_ : e; }
        }
    }
    int sendOut(Lk_& l, Thread& t, const Iovs& v, u32 off, u32 len, u32 flags, const std::string& to, u32& put) {
        if ((resolver && to.empty()) || (type == 2 && to.size() >= 8 && inet() && portOf(to) == 53 && loop(to))) { std::string q(len, 0); q.resize(copyIov({{(u8*)q.data(), len}}, 0, v, off)); resolver = true; peer = to.empty() ? peer : to; answer.clear(); put = len; return ask(q); }
        if (connecting) { pollfd f{fd, POLLOUT, 0}; if (::poll(&f, 1, 0) > 0) if (int e = settle()) return e; } u32 done = 0; sockaddr_storage s; sockaddr_un u; socklen_t sn = 0; void* sa = nullptr;
        if (!to.empty() && type == 2) { if (dom == 1) { int e = 0; std::string g(to.data() + 2, strnlen(to.data() + 2, to.size() - 2)); if (unixAddr(pathFile("  " + k.canon(k.pathOf(*t.p, g), true, e)), u)) return 78; sa = &u; sn = sizeof u; } else if (to.size() < 8) return EINVAL_; else if (loop(to)) { if (int e = goLocal()) return e; if (unixAddr(portFile(portOf(to)), u)) return 78; sa = &u; sn = sizeof u; } else { sn = toHost(to, s); sa = &s; } }
        for (;;) {
            auto w = slice(v, off + done, len - done); msghdr h{}; h.msg_name = sa; h.msg_namelen = sn; h.msg_iov = w.data(); h.msg_iovlen = w.size(); ssize_t n = ::sendmsg(fd, &h, hostFlags(flags & 1));
            if (n >= 0) { done += (u32)n; if (type != 1 || done >= len || !blocking(flags)) { put = done; return 0; } continue; }
            if (errno == EINTR) continue; if (errno == ENOENT) return N_CONNREFUSED; if (errno != EAGAIN) return done ? (put = done, 0) : netErr(errno); if (!blocking(flags)) return done ? (put = done, 0) : EAGAIN_;
            if (int e = wait(l, t, POLLOUT, sndTo)) return done ? (put = done, 0) : e == ETIMEDOUT_ ? EAGAIN_ : e;
        }
    }
    // ---- options
    int option(bool set, int level, int name, Msg& m, u32 at, u32 len) {
        int hl = -1, hn = -1; if (level == 0xffff) { hl = SOL_SOCKET; switch (name) { case 4: hn = SO_REUSEADDR; break; case 8: hn = SO_KEEPALIVE; break; case 0x20: hn = SO_BROADCAST; break; case 0x80: hn = SO_LINGER; break; case 0x100: hn = SO_OOBINLINE; break; case 0x1001: hn = SO_SNDBUF; break; case 0x1002: hn = SO_RCVBUF; break; case 0x1005: case 0x1006: { u64& v = name == 0x1005 ? sndTo : rcvTo; if (set) { u32 s = m.in<u32>(at), us = m.in<u32>(at + 4); v = s * 1000000000ull + us * 1000ull; } else { u32 o[2] = {(u32)(v / 1000000000), (u32)(v % 1000000000 / 1000)}; m.write(o, 8); m.status = 8; } return 0; }
            case 0x1007: { if (set) return N_NOPROTOOPT; int e = 0; socklen_t n = sizeof e; if (connecting) { pollfd f{fd, POLLOUT, 0}; if (::poll(&f, 1, 0) > 0) e = settle(); } else { ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &n); e = netErr(e); } m.out(e); m.status = 4; return 0; } case 0x1008: if (set) return N_NOPROTOOPT; m.out(type); m.status = 4; return 0; } }
        else if (level == 6) { hl = IPPROTO_TCP; if (name == 1) hn = TCP_NODELAY; } else if (level == 41) { hl = IPPROTO_IPV6; if (name == 27) hn = IPV6_V6ONLY; } else if (level == 0) { hl = IPPROTO_IP; if (name == 3) hn = IP_TOS; if (name == 4) hn = IP_TTL; }
        if (set) { std::string v = m.bytes(at, len); opts[{level, name}] = v; if (hn >= 0 && !(local && hl != SOL_SOCKET) && ::setsockopt(fd, hl, hn, v.data(), (socklen_t)v.size()) && errno != ENOPROTOOPT && errno != EOPNOTSUPP) return netErr(errno); return 0; }
        auto i = opts.find({level, name}); if (hn >= 0 && !(local && hl != SOL_SOCKET)) { char b[64]; socklen_t n = std::min<u32>(len, sizeof b); if (::getsockopt(fd, hl, hn, b, &n)) return netErr(errno); m.write(b, n); m.status = (int)n; return 0; }
        std::string v = i == opts.end() ? std::string(4, 0) : i->second; m.write(v.data(), std::min(len, (u32)v.size())); m.status = (int)std::min(len, (u32)v.size()); return 0;
    }
    // ---- readiness. Bits as in the reply of a notify request: 1 input, 2 output, 4 urgent data, 0x20 error, 0x40 hang-up
    static u32 bits(short r) { return (r & (POLLIN | POLLHUP | POLLERR) ? 1 : 0) | (r & (POLLOUT | POLLERR) ? 2 : 0) | (r & POLLPRI ? 4 : 0) | (r & POLLERR ? 0x20 : 0) | (r & POLLHUP ? 0x40 : 0); }
    static u32 reply(u32 b, u32 want, bool ext) { u32 r = (b & want & 7) << 28; if (ext && (b & 0x60)) r |= b & 0x60; return r; }
    int notify(Thread& t, Msg& m) {
        s32 act = m.in<s32>(4); u32 fl = m.in<u32>(8), want = (fl >> 28 & 7) | (fl & 7 & (fl & 0x80000000 ? 7 : 0)); bool ext = fl & 0x80000000; short pe = (want & 1 ? POLLIN : 0) | (want & 2 ? POLLOUT : 0) | (want & 4 ? POLLPRI : 0); u32 now = 0; int f = fd;
        if (resolver) { if (!answer.empty()) now = 1; else if (query >= 0) f = query; else pe &= ~POLLIN; now |= 2; } bool idle = type == 1 && !connected && !connecting && !listening && !resolver; if (!idle) { pollfd q{f, pe, 0}; if (::poll(&q, 1, 0) > 0) now |= bits(q.revents) & (resolver ? 1 | 2 : ~0u); } now &= want | 0x60; if (!ext) now &= 7;
        poller.drop(this, t.p->pid); struct { u32 z, flags, f2; } o{0, reply(now, want, ext), 0}; bool arm = act == 0 || act == 4 || ((act == 1 || act == 3) && !now); if (act == 0) o.flags = 0;
        if (arm && want) { SigEvent e; e.notify = m.in<s32>(12); e.a = m.in<u32>(16); e.value = m.in<u32>(20); e.code = m.in<s16>(24); e.prio = m.in<s16>(26); poller.add(k, {f, pe, 0, nullptr, this, t.p->pid, t.tid, e, want, ext}); } m.out(o); return 0;
    }
    int handle(Kernel&, Process&, Msg&) override { return ENOSYS_; }
    int serve(Lk_& l, Thread& t, Msg& m) {
        Process& p = *t.p; u16 type_ = m.in<u16>(), cl = m.in<u16>(2) & 0x7fff; u32 got = 0;
        switch (type_) {
        case 0x101: { u32 n = m.in<u32>(4), x = m.in<u32>(8) & 0xff; if (x == 3) { u32 fl = m.in<u16>(16), nl = m.in<u16>(18); std::string from; if (int e = recvIn(l, t, m.r, 2 + nl, n, fl, &from, got, nullptr)) return e; m.write(from.data(), std::min(nl, (u32)from.size()), 2); u16 w = (u16)std::min<size_t>(from.size(), nl); m.out(w); }
            else if (x == 7) { u32 fl = m.in<u32>(16), nl = m.in<u32>(20), cc = m.in<u32>(24); std::string from; u32 of = 0, base = 20 + nl; (void)cc; u32 room = total(m.r); u32 ctl = room > base + n ? room - base - n : 0; if (int e = recvIn(l, t, m.r, base + ctl, n, fl, &from, got, &of)) return e; u32 h[5] = {of, (u32)from.size(), 0, 0, 0}; m.write(h, 20); m.write(from.data(), std::min(nl, (u32)from.size()), 20); }
            else if (int e = recvIn(l, t, m.r, 0, n, 0, nullptr, got, nullptr)) return e; m.status = (int)got; return 0; }
        case 0x102: { u32 n = m.in<u32>(4), x = m.in<u32>(8) & 0xff, fl = 0, off = cl ? cl : 16; std::string to; if (x == 3) { fl = m.in<u16>(16); u32 nl = m.in<u16>(18); to = m.bytes(20, nl); off = 20 + nl; } else if (x == 4) { fl = m.in<u16>(18); u32 nl = m.in<u16>(20), cc = m.in<u16>(22); to = m.bytes(24, nl); off = 24 + nl + cc; if (cc) k.warnOnce(p.exe + " sends control data on a socket"); n = total(m.s) - std::min(total(m.s), off); } if (int e = sendOut(l, t, m.s, off, n, fl, to, got)) return e; m.status = (int)got; return 0; }
        case 0x105: return notify(t, m);
        case 0x106: { u32 d = m.in<u32>(4), n = m.in<u32>(8); struct Rep { u32 z; s32 ret; u32 n; s32 z2; } r{0, 0, 0, 0}; int e = 0;
            switch (d) {
            case 0x80100601: e = bindTo(p, m.bytes(16, n)); if (!e) m.out(r); return e; case 0x80100603: e = connectTo(l, t, m.bytes(16, n)); if (!e) m.out(r); return e; case 0x80040604: e = listenOn(m.in<s32>(16)); if (!e) m.out(r); return e;
            case 0x80040605: { if (resolver) { m.out(r); return 0; } if (::shutdown(fd, m.in<s32>(16))) return netErr(errno); m.out(r); return 0; }
            case 0x40100600: case 0x40100602: { std::string a = d == 0x40100600 ? mine : peer; if (inet() && !local && !resolver) { sockaddr_storage s; socklen_t sn = sizeof s; if (d == 0x40100600 ? ::getsockname(fd, (sockaddr*)&s, &sn) : ::getpeername(fd, (sockaddr*)&s, &sn)) { if (d == 0x40100602) return netErr(errno); } else if (type != 1 || connected || d == 0x40100602) a = toGuest(s, sn); } else if (d == 0x40100602 && !connected) return N_NOTCONN; if (a.empty()) { a = inet() ? local4(0) : std::string("\2\1", 2); if (inet()) a[dom == 24 ? 23 : 4] = a[7] = 0; } r.ret = (s32)a.size(); r.n = (u32)std::min<size_t>(a.size(), n); m.out(r); m.write(a.data(), r.n, 16); return 0; }
            case 0x8004667e: ioflag = m.in<u32>(16) ? ioflag | Q_NONBLOCK : ioflag & ~(u32)Q_NONBLOCK; m.out(r); return 0;
            case 0x4004667f: { int c = 0; if (resolver) c = (int)answer.size(); else ::ioctl(fd, FIONREAD, &c); r.n = 4; m.out(r); m.out(c, 16); return 0; }
            }
            if ((d & 0xff00) == 0x0600 || (d >> 8 & 0xff) == 'i' || (d >> 8 & 0xff) == 'r' || (d >> 8 & 0xff) == 's') { char b[48]; snprintf(b, sizeof b, " socket request %08x (%u bytes)", d, n); k.warnOnce(p.exe + b); return N_OPNOTSUPP; } return BaseOcb::handle(k, p, m); }
        case 0x113: { u16 mgr = m.in<u16>(4), sub = m.in<u16>(6); if (mgr == 6 && (sub == 5 || sub == 6)) return option(sub == 5, m.in<s32>(8), m.in<s32>(12), m, 24, m.in<u32>(16)); k.warnOnce(p.exe + " socket message " + std::to_string(mgr) + "/" + std::to_string(sub)); return ENOSYS_; }
        }
        return BaseOcb::handle(k, p, m);
    }
};
void NetPoller::run(Kernel& k) {
    pthread_setname_np(pthread_self(), "network"); for (;;) {
        std::vector<pollfd> f{{wake, POLLIN, 0}}; std::vector<Wait> w; int ms = -1; { std::lock_guard<std::mutex> l(k.K); w = v; } u64 now = monoNs(); for (auto& x : w) { f.push_back({x.fd, x.ev, 0}); if (x.until) { s64 d = ((s64)x.until - (s64)now) / 1000000 + 1; ms = std::min<unsigned>((unsigned)ms, (unsigned)std::max<s64>(d, 0)); } }
        ::poll(f.data(), f.size(), ms); if (f[0].revents) { u64 n; if (::read(wake, &n, 8) < 0) { } } std::lock_guard<std::mutex> l(k.K); now = monoNs();
        for (size_t i = 0; i < w.size(); i++) { Wait& x = w[i]; bool late = x.until && now >= x.until; short r = f[i + 1].revents; if (!r && !late) continue; auto at = std::find_if(v.begin(), v.end(), [&](Wait& y) { return y.t == x.t && y.s == x.s && y.pid == x.pid && y.fd == x.fd && y.until == x.until; }); if (at == v.end()) continue; v.erase(at);
            if (x.t) { k.wakeUp(*x.t, r ? 0 : ETIMEDOUT_); continue; } auto p = k.procs.find(x.pid); if (p == k.procs.end() || p->second->dying) continue; u32 b = SockOcb::bits(r), hit = b & x.want & 7; if (!hit && !(x.ext && (b & 0x60))) hit = x.want & 7; SigEvent e = x.e;
            if ((e.notify & 0xff) >= 1 && (e.notify & 0xff) <= 4 && e.code == -6) { e.value = (e.value & 0x0fffffff) | hit << 28; if (x.ext) { e.value |= 0x80000000; e.code = (s16)-(s32)(hit | (b & 0x60)); } } auto th = p->second->threads.find(x.tid); k.deliver(*p->second, th != p->second->threads.end() && !th->second->dead ? th->second : nullptr, e); }
    }
}
}
