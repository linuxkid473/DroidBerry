// User-mode QNX Neutrino kernel. All BB10 processes live in this one host process, each in its own Space,
// so passing a message is a memory copy. One lock (K) guards kernel state; guest code never holds it.
#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include "cpu.h"

namespace q {
enum Err { EOK_ = 0, EPERM_ = 1, ENOENT_ = 2, ESRCH_ = 3, EINTR_ = 4, EIO_ = 5, ENXIO_ = 6, E2BIG_ = 7, ENOEXEC_ = 8, EBADF_ = 9, ECHILD_ = 10, EAGAIN_ = 11, ENOMEM_ = 12, EACCES_ = 13,
    EFAULT_ = 14, EBUSY_ = 16, EEXIST_ = 17, EXDEV_ = 18, ENODEV_ = 19, ENOTDIR_ = 20, EISDIR_ = 21, EINVAL_ = 22, ENOTTY_ = 25, ESPIPE_ = 29, EROFS_ = 30, EPIPE_ = 32, ERANGE_ = 34, ESRVRFAULT_ = 312,
    EDEADLK_ = 45, ENOTSUP_ = 48, ENAMETOOLONG_ = 78, ENOSYS_ = 89, ELOOP_ = 90, ENOTEMPTY_ = 93, ETIMEDOUT_ = 260, EBADRPC_ = 272 };
int fromHost(int e);           // host errno to QNX errno
constexpr u32 kSide = 0x40000000, kMagic = 0xFFF00000, kSyspage = 0xFFE00000;
enum State { S_RUNNING = 1, S_SEND = 4, S_RECEIVE = 5, S_REPLY = 6, S_SIGSUSPEND = 10, S_SIGWAIT = 11, S_NANOSLEEP = 12, S_MUTEX = 13, S_CONDVAR = 14, S_JOIN = 15, S_INTR = 16, S_SEM = 17 };

struct Process; struct Thread; struct Channel; struct Kernel;
struct HIov { u8* p; u32 n; };
using Iovs = std::vector<HIov>;
u32 total(const Iovs& v);
u32 copyIov(const Iovs& d, u32 doff, const Iovs& s, u32 soff, u32 max = ~0u);

// An open object served by the kernel itself: files, directories, /dev/null and so on.
using Lk_ = std::unique_lock<std::mutex>;
struct Msg;
struct Ocb { virtual ~Ocb() = default; virtual int handle(Kernel&, Process&, Msg&) = 0; u32 ioflag = 0; std::string path; virtual int hostFd() { return -1; } };
// Server side view of one client process connected to one channel.
struct ServerConn { int scoid; std::weak_ptr<Channel> ch; int clientPid; int refs = 0;
    // Request ids are numbered per connection. Servers keep the id of a request that registered for an event and use it long after the
    // reply, so the thread behind each id is remembered, and an id with a registration is not given out again until that is replaced.
    int seq = 0; std::vector<u16> tidOf; std::map<std::pair<int, int>, int> armed;     // {thread, descriptor} -> number
};
struct Connection { int pid = 0, chid = 0; std::weak_ptr<Channel> ch; std::shared_ptr<ServerConn> sc; std::shared_ptr<Ocb> ocb; u32 flags = 0; bool system = false; };

struct Msg {
    Iovs s, r; u32 sOff = 0, rOff = 0; Thread* from = nullptr; Process* client = nullptr; int coid = 0; std::shared_ptr<ServerConn> sc;
    int status = 0, err = 0, rcvid = 0, prio = 10; bool received = false, done = false, unblockSent = false; Thread* server = nullptr; int serverPid = 0;
    template <class T> T in(u32 off = 0) const { T v{}; HIov d{(u8*)&v, sizeof v}; copyIov({d}, 0, s, off + sOff); return v; }
    std::string bytes(u32 off, u32 n) const { std::string b(n, 0); b.resize(copyIov({{(u8*)b.data(), n}}, 0, s, off + sOff)); return b; }
    template <class T> void out(const T& v, u32 off = 0) { copyIov(r, off + rOff, {{(u8*)&v, sizeof v}}, 0); }
    u32 write(const void* p, u32 n, u32 off = 0) { return copyIov(r, off + rOff, {{(u8*)p, n}}, 0); }
};
struct MsgInfo_ { u32 nd, srcnd; s32 pid, tid, chid, scoid, coid, msglen, srcmsglen, dstmsglen; s16 prio, flags; u32 res; };
struct Pulse { s32 scoid; s32 code; u32 value; int prio; };
struct Channel : std::enable_shared_from_this<Channel> {
    int pid, chid; u32 flags; std::deque<Msg*> sendq; std::deque<Pulse> pulses; std::deque<Thread*> receivers; std::map<int, std::shared_ptr<ServerConn>> conns; bool dead = false;
};
struct SigEvent { s32 notify = 0; u32 a = 0, value = 0; s16 code = 0, prio = 0; };
struct SigAct { u32 handler = 0; u32 flags = 0; u32 mask[2] = {0, 0}; };
struct SigInfo { s32 signo = 0, code = 0, err = 0; u32 pad[7] = {}; };
struct Timer { int id; int clock; SigEvent ev; int pid, tid; u64 next = 0, interval = 0; bool abs = false; u32 overruns = 0; };

struct Thread {
    Process* p; int tid; std::unique_ptr<Cpu> cpu; size_t slot; u32 tls = 0, stackLo = 0, stackSize = 0; bool ownStack = false;
    std::condition_variable cv; int state = S_RUNNING; bool wake = false; int wakeErr = 0; u32 wakeVal = 0;
    std::function<void(Lk_&, Thread&)> first; bool detached = false, dead = false, joined = false; u32 exitStatus = 0; int prio = 10, policy = 2; std::string name;
    u32 sigmask[2] = {0, 0}, sigwait[2] = {0, 0} /* what SignalWaitinfo waits for: those end the wait even while blocked */; std::deque<SigInfo> pending; bool kill = false, cancel = false; u32 cancelStub = 0;
    u32 toMask = 0; u64 toAt = 0; SigEvent toEv; bool toActive = false;       // armed by TimerTimeout for the next kernel call
    std::vector<Msg*> serving; u32 regsAtSvc = 0; Channel* waitCh = nullptr; Msg* gotMsg = nullptr; Pulse gotPulse{}; bool gotIsPulse = false, wantPulseOnly = false;
    u32 syncAddr = 0; u32 syncMutex = 0; bool intrPending = false; u32 lastCall = 0; u64 started = 0;
};
struct Process {
    int pid, ppid = 0, pgrp = 0, sid = 0; Space mem; std::string exe, cwd = "/", root = "/"; u32 uid = 0, euid = 0, suid = 0, gid = 0, egid = 0, sgid = 0; std::vector<u32> groups; u32 umask = 022;
    std::map<int, std::shared_ptr<Connection>> coids; std::map<int, std::shared_ptr<Channel>> chans; std::map<int, Thread*> threads; int nextChid = 1, nextTid = 1, nextScoid = 0x400;
    std::map<int, SigAct> acts; u32 sigstub = 0; std::deque<SigInfo> pending; std::map<int, Timer> timers; u32 pls = 0; u32 flags = 0;
    bool hold = false /* stopped by a debugger or its spawner */, fdsReady = false, dying = false, zombie = false, hasChildWait = false; int exitCode = 0, exitSig = 0; std::map<int, std::string> confStr; std::vector<std::string> argv; u64 started = 0;
    std::vector<std::pair<std::unique_ptr<Cpu>, size_t>> parked;     // processors of finished threads, with their translated code
    Msg* spawnMsg = nullptr; std::vector<std::function<void()>> onExit; void flushCode(u32 a, u32 len); Process(int id) : pid(id) {}
};
struct Mount { std::string path; int pid, chid; u32 handle, fileType, flags; int id; };

struct Kernel {
    std::mutex K; std::map<int, std::unique_ptr<Process>> procs; std::map<int, Msg*> rcvids; int nextPid = 1, nextRcvid = 1; std::vector<Mount> mounts; int nextMount = 1; std::vector<bool> slots = std::vector<bool>(Cpu::kSlots);
    std::condition_variable idle; std::condition_variable timerCv; bool trace = false; std::string traceExe /* trace only programs whose path contains this */; std::set<std::string> warned; std::string fsRoot;   // host directory with boot/ os/ user/ rw/
    std::vector<int> stdio{0, 1, 2}; int numCpu = 4; u64 bootNs = 0;
    void init(const std::string& root);
    // Starts a program and returns its pid, or -errno.
    int spawn(const std::string& path, std::vector<std::string> argv, std::vector<std::string> env, Process* parent, const std::function<void(Process&)>& setup = {}, Process* reuse = nullptr);
    void svc(Thread& t, u32 imm);
    void exitProcess(Process& p, int code, int sig);
    int waitFor(int pid);
    void warnOnce(const std::string& s);
    // Debugging: who holds K, as call << 32 | pid << 16 | message type. stallWatch() logs every hold over 6 ms.
    std::atomic<u64> holder{0}; void stallWatch();
    std::string report();                                // every process and what each thread waits for

    // kernel internals; K held unless noted
    using Lk = std::unique_lock<std::mutex>;
    Thread* newThread(Process& p, u32 func, u32 arg, u32 attr, int& err, bool main);
    void startThread(Thread* t);
    void threadMain(Thread* t);
    void finishThread(Lk& l, Thread* t);
    int block(Lk& l, Thread& t, int state);             // returns 0 when woken, else errno
    void wakeUp(Thread& t, int err = 0, u32 val = 0);
    bool iovs(Process& p, u32 addr, s32 parts, bool write, Iovs& out);
    int sendMsg(Lk& l, Thread& t, int coid, Msg& m, bool nc);
    void nameRequest(Msg& m); int receive(Lk& l, Thread& t, int chid, const Iovs& iov, u32 info, bool pulseOnly, u32& ret);
    int reply(Lk& l, Thread& t, int rcvid, int status, const Iovs& v, int err);
    void putPulse(Channel& c, Pulse p);
    int connect(Process& p, int pid, int chid, u32 index, u32 flags, int& coid);
    int detach(Lk& l, Process& p, int coid);
    void destroyChannel(Lk& l, std::shared_ptr<Channel> c);
    void deliver(Process& p, Thread* t, const SigEvent& e, int rcvScoid = -1);
    int signal(Process& p, Thread* t, const SigInfo& si);
    bool deliverSignals(Lk& l, Thread& t);              // sets up a handler frame when one is due
    void sigReturn(Thread& t, u32 info);
    void timerLoop();
    Thread* findThread(Process& p, int tid, Thread& self);
    u32 magic(Thread& t, u32 off);
    // system manager (pid 1): processes, memory, path space
    int system(Lk& l, Thread& t, Msg& m, bool& deferred);
    int memMap(Thread& t, Process& p, Msg& m); int memCtrl(Process& p, Msg& m); int pathConnect(Thread& t, Msg& m); int procSpawn(Lk& l, Thread& t, Msg& m, bool& deferred); int procWait(Lk& l, Thread& t, Msg& m); int procFork(Lk& l, Thread& t, Msg& m);
    int sysConf(Thread& t, Msg& m);
    // file server (pid 1, chid 2)
    std::string canon(const std::string& path, bool followLast, int& err, int self = 0); std::string hostPath(const std::string& guest, bool forWrite); int fsConnect(Thread& t, Connection& c, Msg& m);
    int serveSocket(Lk& l, Thread& t, Connection& c, Msg& m, int& e); int acceptOn(Lk& l, Thread& t, Connection& from, Connection& c, Msg& m);
    int openHost(const std::string& guest, u32 ioflag, u32 mode, int& err);
    std::shared_ptr<Ocb> stdioOcb(int fd);
    std::vector<u8> syspage; std::map<std::pair<u64, u64>, std::vector<Thread*>> waiters;     // threads blocked on a mutex, condvar or semaphore
    int blockOn(Lk& l, Thread& t, int state, u32 addr); Thread* waiter(const std::pair<u64, u64>& k, int state, Thread* except = nullptr);
    struct Layer { std::string at, host; }; std::vector<Layer> layers;                      // read-only trees, first match wins; fsRoot/rw is on top of all
    struct Meta { u32 uid = 0, gid = 0, mode = 0; }; std::map<std::string, Meta> meta; std::set<std::string> gone; int logFd = -1; bool isGone(const std::string& g); void setGone(const std::string& g); void setMeta(const std::string& g, const Meta& m); void dropMeta(const std::string& g); std::map<std::string, std::vector<u32>> acls; std::map<std::string, u32> domains /* encryption domain tags; a file has that of its nearest tagged folder */; void setDomain(const std::string& g, u32 d); u32 domainOf(std::string g); void setAcl(const std::string& g, const std::vector<u32>& v); void fsLog(const std::string& s); void loadFsLog(); int copyUp(const std::string& g); std::map<std::string, std::string> links;
    struct Shm { int fd = -1; u32 mode = 0666, uid = 0, gid = 0; u64 ino = 0; }; std::map<std::string, std::shared_ptr<Shm>> shm;
    struct Watch { int id, pid; u32 flags; SigEvent ev; }; std::vector<Watch> watches; int nextWatch = 1; void trigger(u32 flags, u32 value, bool again = false); u64 pathsAgain = 0;
    std::map<int, std::string> confStr; std::map<int, s64> confNum; u64 nextIno = 1u << 20;
    std::map<int, std::vector<SigInfo>> daemonised;                                          // parent pid -> children that detached and count as ended
    std::string pathOf(Process& p, const std::string& s); bool mountCovers(const std::string& path); int statPath(const std::string& path, void* st72); void fillStat(const std::string& path, const void* hostStat, void* st72);
    std::vector<std::string> listDir(const std::string& path); int makeParents(const std::string& guest); int openNode(Process& p, const std::string& path, u32 ioflag, u32 mode, u32 access, std::shared_ptr<Ocb>& out);
    int load(Process& p, const std::string& path, std::vector<std::string>& argv, const std::vector<std::string>& env, u32& entry, u32& sp, int depth = 0);
    void waitFds(Lk& l, int pid); struct Inherit { int pid = 0; std::vector<std::array<int, 3>> fds; }; void inheritFds(Lk& l, Thread& t, const Inherit& in);     // source pid; {source fd, new fd, source scoid}
    int launch(Lk& l, Process* parent, Thread* caller, const std::string& path, std::vector<std::string> argv, std::vector<std::string> env, std::vector<std::array<int, 2>> fds, const std::function<int(Lk&, Process&, Thread&)>& pre, bool replace, int& pid);
};
u64 nowNs(); u64 monoNs(); void logf(const char* f, ...) __attribute__((format(printf, 1, 2)));
}
