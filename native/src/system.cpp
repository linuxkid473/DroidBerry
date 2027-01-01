// What procnto does besides messaging: memory, processes, the path space, and the built-in files.
#include "kernel.h"
#include <dirent.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include "elf.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
namespace q {
enum { Q_CREAT = 0x100, Q_TRUNC = 0x200, Q_EXCL = 0x400, Q_APPEND = 8, Q_NONBLOCK = 0x80, Q_CLOEXEC = 0x2000 };
enum : u32 { RET_FLAG = 0x80000000, RET_LINK = 0x10000, RET_UMASK = 0x20000 };
#pragma pack(push, 4)
struct Connect { u16 type, subtype; u32 fileType; u16 replyMax, entryMax; u32 key, handle, ioflag, mode; u16 sflag, access, zero, pathLen; u8 eflag, extraType; u16 extraLen; };
struct LinkReply { u32 r; u32 fileType; u8 eflag, r2; u16 chrootLen; u32 umask; u16 nentries, pathLen; };
struct Entry { u32 nd; s32 pid, chid; u32 handle, key, fileType; u16 prefixLen, z[3]; };
struct Stat { u64 ino, size; u32 dev, rdev, uid, gid, mtime, atime, ctime, mode, nlink, blocksize; s32 nblocks; u32 blksize; u64 blocks; };
#pragma pack(pop)
static_assert(sizeof(Connect) == 40 && sizeof(LinkReply) == 20 && sizeof(Entry) == 32 && sizeof(Stat) == 72);
static int memfd(const char* n) { return (int)syscall(__NR_memfd_create, n, 1u); }
static std::string dirOf(const std::string& p) { auto i = p.rfind('/'); return i == 0 || i == std::string::npos ? "/" : p.substr(0, i); }
static std::string baseOf(const std::string& p) { return p.substr(p.rfind('/') + 1); }
static bool under(const std::string& p, const std::string& dir) { return dir == "/" || (p.compare(0, dir.size(), dir) == 0 && (p.size() == dir.size() || p[dir.size()] == '/')); }
static std::string hex(const std::string& b, size_t n = 64) { std::string s; char t[4]; for (size_t i = 0; i < b.size() && i < n; i++) { snprintf(t, 4, "%02x%s", (u8)b[i], i % 4 == 3 ? " " : ""); s += t; } return s; }

// ---- path space
static int procPid(const std::string& path, std::string* rest = nullptr) { if (path.compare(0, 6, "/proc/") || path.size() < 7 || path[6] < '0' || path[6] > '9') return 0; size_t e = path.find('/', 6); if (rest) *rest = e == std::string::npos ? "" : path.substr(e + 1); return atoi(path.c_str() + 6); }
static const char* const kDevs[] = {"null", "zero", "random", "urandom", "tty", "text", "console", "shmem", "socket"};
std::string Kernel::pathOf(Process& p, const std::string& s) { return s.empty() ? p.cwd : s[0] == '/' ? s : p.cwd == "/" ? "/" + s : p.cwd + "/" + s; }
bool Kernel::mountCovers(const std::string& path) { for (auto& m : mounts) if (m.path != "/" && !(m.flags & 0x10000) && ((m.flags & 0x100) ? under(path, m.path) : path == m.path)) return true; return false; }
// Names deleted from the read-only trees, and everything that lay beneath them. rw.log keeps these and the owners across runs.
bool Kernel::isGone(const std::string& g) { if (gone.empty()) return false; for (size_t e = g.size(); e && e != std::string::npos; e = g.rfind('/', e - 1)) if (gone.count(g.substr(0, e))) return true; return false; }
void Kernel::fsLog(const std::string& s) { if (logFd < 0) logFd = open((fsRoot + "/rw.log").c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600); std::string x = s + "\n"; if (logFd >= 0 && ::write(logFd, x.data(), x.size()) < 0) logf("rw.log: %s", strerror(errno)); }
void Kernel::setGone(const std::string& g) { if (gone.insert(g).second) fsLog("G " + g); }
void Kernel::setMeta(const std::string& g, const Meta& m) { meta[g] = m; char b[64]; snprintf(b, sizeof b, "M %o %u %u ", m.mode, m.uid, m.gid); fsLog(b + g); }
void Kernel::setAcl(const std::string& g, const std::vector<u32>& v) { acls[g] = v; std::string s = "A "; char b[12]; for (u32 x : v) { snprintf(b, sizeof b, "%08x", x); s += b; } fsLog(s + " " + g); }
void Kernel::dropMeta(const std::string& g) { acls.erase(g); bool tag = domains.erase(g); if (meta.erase(g) || tag) fsLog("D " + g); }
void Kernel::setDomain(const std::string& g, u32 d) { domains[g] = d; fsLog("E " + std::to_string(d) + " " + g); }
u32 Kernel::domainOf(std::string g) { for (;;) { auto i = domains.find(g); if (i != domains.end()) return i->second; size_t s = g.rfind('/'); if (s == std::string::npos || g.size() < 2) return 0; g.resize(s ? s : 1); } }
void Kernel::loadFsLog() {
    domains = {{"/var/certdb", 2}};
    struct stat st; if (lstat((fsRoot + "/rw").c_str(), &st)) { ::unlink((fsRoot + "/rw.log").c_str()); return; }     // the writable tree was cleared, so its history goes too
    FILE* f = fopen((fsRoot + "/rw.log").c_str(), "r"); if (!f) return; static thread_local char b[32768];
    while (fgets(b, sizeof b, f)) { size_t n = strlen(b); if (n < 3 || b[n - 1] != '\n') continue; b[--n] = 0; if (*b == 'G') gone.insert(b + 2); else if (*b == 'E') { char* q; u32 v = (u32)strtoul(b + 2, &q, 10); if (*q == ' ') domains[q + 1] = v; } else if (*b == 'D') { domains.erase(b + 2); meta.erase(b + 2); acls.erase(b + 2); } else if (*b == 'A') { std::vector<u32> v; char* q = b + 2; while (*q && *q != ' ' && strlen(q) >= 8) { char w[9]{}; memcpy(w, q, 8); v.push_back((u32)strtoul(w, nullptr, 16)); q += 8; } if (*q == ' ') acls[q + 1] = v; } else { unsigned m, u, g; int o = 0; if (sscanf(b, "M %o %u %u%n", &m, &u, &g, &o) == 3 && b[o] == ' ') meta[b + o + 1] = {u, g, m}; } }
    fclose(f);
}
static bool copyFile(const std::string& from, const std::string& to, mode_t mode) {
    int a = open(from.c_str(), O_RDONLY | O_CLOEXEC), b = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600 | (mode & 0777)); bool ok = a >= 0 && b >= 0; char buf[65536]; ssize_t n = 0;
    while (ok && (n = read(a, buf, sizeof buf)) > 0) ok = write(b, buf, n) == n; ok = ok && n == 0; if (a >= 0) close(a); if (b >= 0) close(b); return ok;
}
// Brings a whole subtree up into the writable tree, so that it can be renamed as one.
int Kernel::copyUp(const std::string& g) {
    struct stat st; std::string h = hostPath(g, false), top = fsRoot + "/rw" + g; if (lstat(h.c_str(), &st)) return 0; makeParents(g);
    if (S_ISDIR(st.st_mode)) { mkdir(top.c_str(), 0777); std::string pre = g + "/"; for (auto& n : listDir(g)) if (n != "." && n != "..") if (int e = copyUp(pre + n)) return e; return 0; }
    if (h == top) return 0; if (S_ISLNK(st.st_mode)) { char b[4096]; ssize_t n = readlink(h.c_str(), b, sizeof b - 1); if (n < 0) return EIO_; b[n] = 0; return symlink(b, top.c_str()) ? fromHost(errno) : 0; }
    return copyFile(h, top, st.st_mode) ? 0 : EIO_;
}
std::string Kernel::hostPath(const std::string& g, bool write) {
    std::string top = fsRoot + "/rw" + g; struct stat st;
    if (write || !lstat(top.c_str(), &st) || isGone(g)) return top;
    for (auto& y : layers) if (under(g, y.at)) { std::string h = y.host + (y.at == "/" ? g : g.substr(y.at.size())); if (!lstat(h.c_str(), &st)) return h; }
    return top;
}
std::string Kernel::canon(const std::string& path, bool followLast, int& err, int self) {
    if (!path.compare(0, 10, "/proc/self") && self && (path.size() == 10 || path[10] == '/')) return canon("/proc/" + std::to_string(self) + path.substr(10), followLast, err, 0);
    std::vector<std::string> todo; auto push = [&](const std::string& s) { size_t e = s.size(); while (e) { size_t b = s.rfind('/', e - 1); size_t st = b == std::string::npos ? 0 : b + 1; if (st < e) todo.push_back(s.substr(st, e - st)); if (b == std::string::npos) break; e = b; } };
    push(path); std::string cur; int depth = 0; err = 0;
    while (!todo.empty()) {
        std::string c = todo.back(); todo.pop_back();
        if (c == ".") continue; if (c == "..") { cur = cur.empty() ? "" : dirOf(cur) == "/" ? "" : dirOf(cur); continue; }
        std::string next = cur + "/" + c;
        if (mountCovers(next)) { cur = next; continue; }
        if (!todo.empty() || followLast) {
            std::string target; auto l = links.find(next);
            if (l != links.end()) target = l->second; else { char b[4096]; ssize_t n = readlink(hostPath(next, false).c_str(), b, sizeof b); if (n > 0) target.assign(b, n); }
            if (!target.empty()) { if (++depth > 40) { err = ELOOP_; return cur; } if (target[0] == '/') cur.clear(); push(target); continue; }
        }
        cur = next;
    }
    return cur.empty() ? "/" : cur;
}
int Kernel::makeParents(const std::string& g) { std::string d = dirOf(g), h = fsRoot + "/rw"; for (size_t i = 1; i <= d.size();) { size_t e = d.find('/', i); if (e == std::string::npos) e = d.size(); if (d.size() > 1) mkdir((h + d.substr(0, e)).c_str(), 0777); i = e + 1; } return 0; }
void Kernel::fillStat(const std::string& path, const void* hs, void* out) {
    const struct stat& h = *(const struct stat*)hs; Stat s{}; auto m = meta.find(path); s.ino = h.st_ino; s.size = h.st_size; s.dev = (u32)h.st_dev & 0xffff; s.uid = m == meta.end() ? 0 : m->second.uid; s.gid = m == meta.end() ? 0 : m->second.gid;
    s.mode = (h.st_mode & 0xf000) | ((m == meta.end() || !m->second.mode ? h.st_mode | 0755 : m->second.mode) & 07777); s.mtime = (u32)h.st_mtime; s.atime = (u32)h.st_atime; s.ctime = (u32)h.st_ctime; s.nlink = (u32)h.st_nlink; s.blocksize = 512; s.nblocks = (s32)((h.st_size + 511) / 512); s.blksize = 4096; s.blocks = s.nblocks; memcpy(out, &s, 72);
}
static void devStat(u32 mode, u32 rdev, void* out) { Stat s{}; s.ino = rdev; s.dev = 1; s.rdev = rdev; s.mode = mode; s.nlink = 1; s.blksize = 4096; s.mtime = s.atime = s.ctime = (u32)(nowNs() / 1000000000); memcpy(out, &s, 72); }
int Kernel::statPath(const std::string& path, void* out) {
    // /proc/mount/PATH shows who serves PATH: a folder with one entry "node,pid,channel,handle,type" for each server.
    if (under(path, "/proc/mount")) { std::string at = path.size() > 11 ? path.substr(11) : "/"; for (auto& m : mounts) { if (under(m.path, at)) { devStat(0x4000 | 0555, 0x700, out); return 0; } if (m.path == dirOf(at) && baseOf(at).find(',') != std::string::npos) { devStat(0x4000 | 0555, 0x701, out); return 0; } } return path == "/proc/mount" ? (devStat(0x4000 | 0555, 0x700, out), 0) : ENOENT_; }
    if (under(path, "/dev/shmem") && path != "/dev/shmem") { auto i = shm.find(path); if (i == shm.end()) { for (auto j = shm.upper_bound(path); j != shm.end() && !j->first.compare(0, path.size(), path); ++j) if (j->first[path.size()] == '/') { devStat(0x4000 | 0777, 0x4002, out); return 0; } return ENOENT_; } struct stat h; fstat(i->second->fd, &h); Stat s{}; fillStat("", &h, &s); s.mode = 0x8000 | (i->second->mode & 07777); s.uid = i->second->uid; s.gid = i->second->gid; s.ino = i->second->ino; memcpy(out, &s, 72); return 0; }
    if (dirOf(path) == "/dev") for (size_t i = 0; i < std::size(kDevs); i++) if (baseOf(path) == kDevs[i]) { devStat(i >= 7 ? 0x4000 | 01777 : 0x2000 | 0666, 0x100 + (u32)i, out); return 0; }
    auto l = links.find(path); if (l != links.end()) { devStat(0xa000 | 0777, 0, out); return 0; }
    for (auto& m : mounts) if ((m.flags & 0x10000) && m.path == path) { devStat(0x5000 | 0666, 0x5002, out); return 0; }
    std::string pr; if (int id = procPid(path, &pr)) { auto i = procs.find(id); if (i == procs.end() || i->second->dying || !(pr.empty() || pr == "as" || pr == "ctl")) return ENOENT_; devStat(pr.empty() ? 0x4000 | 0555 : 0x8000 | 0666, 0, out); ((Stat*)out)->uid = i->second->uid; ((Stat*)out)->gid = i->second->gid; ((Stat*)out)->ino = (u64)id << 4 | !pr.empty(); return 0; }
    struct stat h; if (!lstat(hostPath(path, false).c_str(), &h)) { fillStat(path, &h, out); return 0; }
    for (auto& m : mounts) if (m.path != path && under(m.path, path)) { devStat(0x4000 | 0755, 0x4000, out); return 0; }
    for (auto& [k, v] : links) if (k != path && under(k, path)) { devStat(0x4000 | 0755, 0x4000, out); return 0; }
    if (path == "/" || path == "/dev" || path == "/proc") { devStat(0x4000 | 0755, 0x4001, out); return 0; }
    return ENOENT_;
}
std::vector<std::string> Kernel::listDir(const std::string& path) {
    if (under(path, "/proc/mount")) { std::string at = path.size() > 11 ? path.substr(11) : "/"; std::set<std::string> v{".", ".."}; for (auto& m : mounts) { if (m.path == at) v.insert("0," + std::to_string(m.pid) + "," + std::to_string(m.chid) + "," + std::to_string(m.handle) + "," + std::to_string((int)m.fileType)); else if (under(m.path, at)) { std::string r = m.path.substr(at == "/" ? 1 : at.size() + 1); v.insert(r.substr(0, r.find('/'))); } } return {v.begin(), v.end()}; }
    std::set<std::string> s{".", ".."}; auto host = [&](const std::string& h) { if (DIR* d = opendir(h.c_str())) { while (dirent* e = readdir(d)) s.insert(e->d_name); closedir(d); } };
    std::string at = path == "/" ? "/" : path + "/"; if (!isGone(path)) for (auto& y : layers) if (under(path, y.at)) host(y.host + (y.at == "/" ? path : path.substr(y.at.size()))); if (!gone.empty()) for (auto i = s.begin(); i != s.end();) i = gone.count(at + *i) ? s.erase(i) : std::next(i);
    host(fsRoot + "/rw" + path); for (auto& y : layers) { if (y.at != "/" && dirOf(y.at) == path) s.insert(baseOf(y.at)); }
    std::string pre = path == "/" ? "/" : path + "/"; auto child = [&](const std::string& k) { if (k.size() > pre.size() && !k.compare(0, pre.size(), pre)) { std::string r = k.substr(pre.size()); s.insert(r.substr(0, r.find('/'))); } };
    for (auto& m : mounts) child(m.path); for (auto& [k, v] : links) child(k); for (auto& [k, v] : shm) child(k); if (path == "/dev") for (auto d : kDevs) s.insert(d); if (path == "/") { s.insert("dev"); s.insert("proc"); } if (path == "/proc") for (auto& [id, p] : procs) if (!p->dying) s.insert(std::to_string(id)); if (procPid(path)) s.insert("as");
    return {s.begin(), s.end()};
}
int Kernel::openHost(const std::string& g, u32 io, u32 mode, int& err) {
    int f = (io & 3) == 3 ? O_RDWR : (io & 2) ? O_WRONLY : O_RDONLY; f |= O_CLOEXEC; if (io & Q_APPEND) f |= O_APPEND; struct stat st; std::string h = hostPath(g, false); bool have = !lstat(h.c_str(), &st);
    if ((io & Q_CREAT) && (io & Q_EXCL) && have) { err = EEXIST_; return -1; }
    if ((io & 2) || ((io & Q_CREAT) && !have)) {
        std::string top = fsRoot + "/rw" + g; bool inTop = have && h == top;
        if (!have && !(io & Q_CREAT)) { err = ENOENT_; return -1; }
        if (!have) { u8 st72[72]; if (int e = statPath(dirOf(g), st72)) { err = e; return -1; } }
        if (!inTop) { if (under(g, "/base")) { err = EROFS_; return -1; } makeParents(g); if (have && !(io & Q_TRUNC) && !copyFile(h, top, st.st_mode)) { err = EIO_; return -1; } }
        h = top; f |= O_CREAT; if (io & Q_TRUNC) f |= O_TRUNC;
    } else if (!have) { err = ENOENT_; return -1; }
    if (have && S_ISDIR(st.st_mode)) { err = EISDIR_; return -1; }
    int fd = open(h.c_str(), f, 0600 | (mode & 0777)); if (fd < 0) { err = fromHost(errno); return -1; }
    if (!have) setMeta(g, {0, 0, mode & 07777}); return fd;
}

// ---- open files
struct Unlock { std::mutex& m; Unlock(std::mutex& k) : m(k) { m.unlock(); } ~Unlock() { m.lock(); } };
struct BaseOcb : Ocb {
    virtual int read(Kernel&, Msg&, u32) { return EBADF_; } virtual int write(Kernel&, Process&, Msg&, u32) { return EBADF_; } virtual int stat(Kernel&, void*) { return ENOSYS_; } virtual int seek(int, s64, u64&) { return ESPIPE_; } virtual int trunc(u64) { return EINVAL_; }
    virtual u32 ready() { return 0x30000000 | 0x40000000; } virtual int devctl(Kernel&, Process&, Msg&, u32, u32) { return ENOTTY_; }
    int handle(Kernel& k, Process& p, Msg& m) override {
        u16 type = m.in<u16>(); if (k.trace && type > 0x102) logf("   %s: message %x %s", path.c_str(), type, hex(m.bytes(0, 32)).c_str());
        switch (type) {
        case 0x101: { if (!(ioflag & 1)) return EBADF_; u32 n = m.in<u32>(4); if ((m.in<u32>(8) & 0xff) == 5) { u64 save, d; u64 off = m.in<u64>(16); seek(1, 0, save); if (int e = seek(0, (s64)off, d)) return e; int e = read(k, m, n); seek(0, (s64)save, d); return e; } return read(k, m, n); }
        case 0x102: { if (!(ioflag & 2)) return EBADF_; u32 n = m.in<u32>(4); if ((m.in<u32>(8) & 0xff) == 5) { u64 save, d; u64 off = m.in<u64>(16); seek(1, 0, save); if (int e = seek(0, (s64)off, d)) return e; m.sOff += 8; int e = write(k, p, m, n); m.sOff -= 8; seek(0, (s64)save, d); return e; } return write(k, p, m, n); }
        case 0x104: { u8 st[72]; if (int e = stat(k, st)) return e; m.write(st, 72); return 0; }
        case 0x105: { s32 act = m.in<s32>(4), fl = m.in<s32>(8); u32 r = ready() & (u32)fl & 0x70000000; struct { u32 z, flags, f2; } o{0, r, 0}; (void)act; m.out(o); return 0; }
        case 0x106: { u32 d = m.in<u32>(4), n = m.in<u32>(8); struct Rep { u32 z; s32 ret; u32 n; s32 z2; } r{0, 0, 0, 0};
            if (d == 0x40040101) { r.n = 4; m.out(r); u32 v = (ioflag & ~3u) | (((ioflag & 3) - 1) & 3); m.out(v, 16); return 0; }
            if (d == 0x80040102) { u32 v = m.in<u32>(16); const u32 can = Q_APPEND | Q_NONBLOCK | 0x10 | 0x20 | 0x40; ioflag = (ioflag & ~can) | (v & can); m.out(r); return 0; }
            if (d == 0x40040103) { r.n = 4; m.out(r); m.out<u32>(0, 16); return 0; } if (d == 0x40040104 || d == 0x80040105) { r.n = 4; m.out(r); m.out<u32>(0, 16); return 0; } if ((d & 0xffff) == 0x0106) { m.out(r); return 0; }
            if (d == 0x40a8020d) { struct statvfs v; u32 o[42]{}; if (::statvfs(k.fsRoot.c_str(), &v)) return EIO_; o[0] = o[1] = 4096; u64 q[] = {v.f_blocks * v.f_frsize / 4096, v.f_bfree * v.f_frsize / 4096, v.f_bavail * v.f_frsize / 4096, v.f_files, v.f_ffree, v.f_favail}; memcpy(o + 2, q, 48); memcpy(o + 14, "qnx6", 5); bool base = under(path, "/base"); o[18] = base ? 1 : 2; o[19] = base ? 1 : 0; o[20] = 255; r.n = 168; m.out(r); m.write(o, 168, 16); return 0; }
            if (((d >> 16) & 0x3fff) == 184) { struct statvfs v; u32 o[46]{}; if (::statvfs(k.fsRoot.c_str(), &v)) return EIO_; o[0] = o[1] = 4096; u64 q[] = {v.f_blocks * v.f_frsize / 4096, v.f_bfree * v.f_frsize / 4096, v.f_bavail * v.f_frsize / 4096, v.f_files, v.f_ffree, v.f_favail}; memcpy(o + 2, q, 48); memcpy(o + 15, "qnx6", 5); o[20] = 255; r.n = 184; m.out(r); m.write(o, 184, 16); return 0; }
            if (d == 0xc0180218 && n >= 24) {      // encryption domains: {u32 command; u16 domain, a, b, reply; ...}. Our files are not encrypted, so every domain exists and is open.
u8 q[24]; std::string b = m.bytes(16, 24); b.resize(24); memcpy(q, b.data(), 24); u32 cmd = q[0]; u16 dom; memcpy(&dom, q + 4, 2); q[10] = 16 /* done */; q[11] = 0;
                if (cmd == 4) q[10] = 15 /* open */; else if (cmd == 7) k.setDomain(path, dom); else if (cmd == 8) { dom = (u16)k.domainOf(path); memcpy(q + 4, &dom, 2); } else k.warnOnce(p.exe + " encryption command " + std::to_string(cmd) + " on " + path + ": " + hex(b));
                r.n = 24; m.out(r); m.write(q, 24, 16); return 0; }
            int e = devctl(k, p, m, d, n); if (e == ENOTTY_ && d != 0x318) { char b[64]; snprintf(b, sizeof b, " request %08x (%u bytes) ", d, n); k.warnOnce(p.exe + b + path + ": " + hex(m.bytes(16, 32))); } return e; }
        case 0x108: { switch (m.in<s16>(4)) { case 1: m.status = 32767; break; case 2: m.status = 255; break; case 3: m.status = 255; break; case 4: m.status = 255; break; case 5: m.status = 1023; break; case 6: m.status = 5120; break; case 7: m.status = 1; break; case 8: m.status = 1; break; default: return EINVAL_; } return 0; }
        case 0x109: { u64 r = 0; if (int e = seek(m.in<s16>(4), m.in<s64>(8), r)) return e; m.out(r); return 0; }
        case 0x10a: { u8 st[72]; if (int e = stat(k, st)) return e; auto& x = k.meta[path]; x.mode = m.in<u32>(4) & 07777; x.uid = ((Stat*)st)->uid; x.gid = ((Stat*)st)->gid; auto s = k.shm.find(path); if (s != k.shm.end()) s->second->mode = x.mode; else k.setMeta(path, Kernel::Meta(x)); return 0; }
        case 0x10b: { u8 st[72]; if (int e = stat(k, st)) return e; auto& x = k.meta[path]; s32 g = m.in<s32>(4), u = m.in<s32>(8); x.mode = ((Stat*)st)->mode & 07777; x.uid = u == -1 ? ((Stat*)st)->uid : u; x.gid = g == -1 ? ((Stat*)st)->gid : g; auto s = k.shm.find(path); if (s != k.shm.end()) { s->second->uid = x.uid; s->second->gid = x.gid; } else k.setMeta(path, Kernel::Meta(x)); return 0; }
        case 0x10c: { int fd = hostFd(); timespec t[2]{}; if (m.in<s32>(4)) t[0].tv_nsec = t[1].tv_nsec = UTIME_NOW; else { t[0].tv_sec = m.in<u32>(8); t[1].tv_sec = m.in<u32>(12); } if (fd >= 0) futimens(fd, t); else utimensat(AT_FDCWD, k.hostPath(path, false).c_str(), t, 0); return 0; }
        case 0x10e: { u8 o[64]{}; u32 pl = m.in<u32>(8); m.write(o, std::min(64u, total(m.r))); if (pl) m.write(path.c_str(), std::min<u32>(pl, (u32)path.size() + 1), 64); m.status = (int)path.size() + 1; return 0; }
        case 0x10f: { char z[12]{}; m.write(z, 12); return 0; }
        case 0x110: { u64 st = m.in<u64>(8), len = m.in<u64>(16); u16 sub = m.in<u16>(4); s16 wh = m.in<s16>(6); u8 s72[72]; if (int e = stat(k, s72)) return e; u64 size = ((Stat*)s72)->size, cur = 0; if (wh == 1) { seek(1, 0, cur); st += cur; } else if (wh == 2) st += size; if ((sub == 11 || sub == 111) && len == 0) { if (int e = trunc(st)) return e; } else if ((sub == 10 || sub == 110) && st + len > size) { if (int e = trunc(st + len)) return e; } m.out<u64>(std::max(size, st + len)); return 0; }
        case 0x11b: {     // access control list: {bytes, kind, count, {tag << 24 | rwx, id}...}; tags 1 owner, 2 user, 3 group, 4 named group, 5 mask, 6 others
            u32 op = m.in<u32>(4); u8 st[72]; if (int e = stat(k, st)) return e; u32 mode = ((Stat*)st)->mode & 0777; if (op == 2) return 0;
            if (op == 0) { u32 h[4]{}; m.out(h); auto a = k.acls.find(path); std::vector<u32> v; if (a != k.acls.end()) { v = a->second; for (size_t i = 2; i + 1 < v.size(); i += 2) { u32 tag = v[i] >> 24; if (tag == 1) v[i] = 1u << 24 | mode >> 6; if (tag == 6) v[i] = 6u << 24 | (mode & 7); } } else v = {32, 3u << 16, 1u << 24 | mode >> 6, ~0u, 3u << 24 | (mode >> 3 & 7), ~0u, 6u << 24 | (mode & 7), ~0u}; m.write(v.data(), (u32)v.size() * 4, 16); return 0; }
            u32 kind = m.in<u16>(20), n = m.in<u16>(22); if (n > 1024 || (kind == 0 && n < 3)) return EINVAL_; std::vector<u32> v{8 + 8 * n, kind | n << 16}; u32 own = 0, grp = 0, oth = 0, mask = ~0u; for (u32 i = 0; i < n; i++) { u32 e = m.in<u32>(24 + 8 * i); v.push_back(e); v.push_back(m.in<u32>(28 + 8 * i)); (e >> 24 == 1 ? own : e >> 24 == 3 ? grp : e >> 24 == 5 ? mask : e >> 24 == 6 ? oth : e) = e & 7; }
            if (kind) return 0; k.setAcl(path, v); Kernel::Meta x{((Stat*)st)->uid, ((Stat*)st)->gid, (((Stat*)st)->mode & 07000) | own << 6 | (mask == ~0u ? grp : mask) << 3 | oth}; auto s = k.shm.find(path); if (s != k.shm.end()) s->second->mode = x.mode; else k.setMeta(path, x); return 0; }
        case 0x111: case 0x116: case 0x119: return 0;
        case 0x112: { struct { u32 z, prot; u64 off; s32 coid, fd; } r{0, 0x700, m.in<u64>(8), m.coid, m.coid}; m.out(r); return 0; }
        }
        k.warnOnce("built-in file " + path + ": unhandled message " + std::to_string(type) + " " + hex(m.bytes(0, 32))); return ENOSYS_;
    }
};
struct FileOcb : BaseOcb {
    int fd = -1; s64 pos = -1 /* used instead of the descriptor's own position when not negative */; ~FileOcb() override { if (fd >= 0) close(fd); } int hostFd() override { return fd; }
    int io(Kernel& k, Msg& m, u32 n, bool wr) {
        Iovs v; u32 skip = wr ? 16 + m.sOff : m.rOff, left = n; for (auto& i : wr ? m.s : m.r) { if (skip >= i.n) { skip -= i.n; continue; } u32 c = std::min(i.n - skip, left); if (c) v.push_back({i.p + skip, c}); left -= c; skip = 0; if (!left) break; }
        Unlock u(k.K); u32 done = 0; for (auto& i : v) { ssize_t r; if (pos < 0) r = wr ? ::write(fd, i.p, i.n) : ::read(fd, i.p, i.n); else { if (wr && (ioflag & Q_APPEND)) pos = lseek(fd, 0, SEEK_END); r = wr ? ::pwrite(fd, i.p, i.n, pos) : ::pread(fd, i.p, i.n, pos); if (r > 0) pos += r; } if (r < 0) { if (!done) return fromHost(errno); break; } done += (u32)r; if ((u32)r < i.n) break; } m.status = (int)done; return 0;
    }
    int read(Kernel& k, Msg& m, u32 n) override { return io(k, m, n, false); } int write(Kernel& k, Process&, Msg& m, u32 n) override { return io(k, m, n, true); }
    int stat(Kernel& k, void* o) override { struct stat h; if (fstat(fd, &h)) return fromHost(errno); if (!k.shm.count(path) || k.statPath(path, o)) k.fillStat(path, &h, o); ((Stat*)o)->size = h.st_size; return 0; }
    int seek(int w, s64 o, u64& r) override { if (pos >= 0) { struct stat st; s64 b = w == 0 ? 0 : w == 1 ? pos : fstat(fd, &st) ? 0 : st.st_size; if (b + o < 0) return EINVAL_; r = (u64)(pos = b + o); return 0; } off_t x = lseek(fd, o, w); if (x < 0) return fromHost(errno); r = x; return 0; } int trunc(u64 n) override { return ftruncate(fd, (off_t)n) ? fromHost(errno) : 0; }
};
struct PathOcb : BaseOcb { int stat(Kernel& k, void* o) override { return k.statPath(path, o); } };          // opened only to look at
// A name_attach() registration: the name exists for as long as its descriptor stays open.
struct NameOcb : PathOcb { Kernel& k; int id; NameOcb(Kernel& k_, int i) : k(k_), id(i) {} ~NameOcb() override { auto& v = k.mounts; v.erase(std::remove_if(v.begin(), v.end(), [&](Mount& m) { return m.id == id; }), v.end()); } int stat(Kernel&, void* o) override { devStat(0x5000 | 0666, 0x5002, o); return 0; } };
#include "procfs.inc"
struct DirOcb : PathOcb {
    int devctl(Kernel& k, Process& p, Msg& m, u32 d, u32 n) override { int id = procPid(path); if (!id) return ENOTTY_; ProcOcb o(id); return o.devctl(k, p, m, d, n); }     // /proc/<pid> takes the same requests as its "as"
    std::vector<std::string> names; size_t pos = 0;
    int read(Kernel& k, Msg& m, u32 n) override {
        n = std::min(n, total(m.r) - std::min(total(m.r), m.rOff)); std::string out; bool extra = m.in<u32>(8) & 0x100;
        while (pos < names.size()) { auto& s = names[pos]; u32 len = (u32)((20 + s.size() + 1 + 7) & ~7u), all = len + (extra ? 80 : 0); if (out.size() + all > n) break; std::string e(all, 0); Stat st{}; bool ok = !k.statPath(path == "/" ? "/" + s : path + "/" + s, &st); u64 ino = ok && st.ino ? st.ino : pos + 1, off = pos + 1; u16 rl = (u16)all, nl = (u16)s.size(); memcpy(&e[0], &ino, 8); memcpy(&e[8], &off, 8); memcpy(&e[16], &rl, 2); memcpy(&e[18], &nl, 2); memcpy(&e[20], s.data(), s.size()); if (extra && ok) { u16 dl = 72, ty = 2; memcpy(&e[len], &dl, 2); memcpy(&e[len + 2], &ty, 2); memcpy(&e[len + 8], &st, 72); } else if (extra) { e.resize(len); memcpy(&e[16], &(rl = (u16)len), 2); } out += e; pos++; }
        if (out.empty() && pos < names.size()) return EINVAL_; m.write(out.data(), (u32)out.size()); m.status = (int)out.size(); return 0;
    }
    int seek(int w, s64 o, u64& r) override { if (w == 0) pos = (size_t)std::max<s64>(0, std::min<s64>(o, (s64)names.size())); r = pos; return 0; }
};
struct DevOcb : PathOcb {
    int kind; int in = -1, out = -1; DevOcb(int k, int i = -1, int o = -1) : kind(k), in(i), out(o) {}
    int stat(Kernel& k, void* o) override { if (kind < 7 && k.statPath(path, o)) devStat(0x2000 | 0666, 0x100 + kind, o); return 0; }
    int read(Kernel& k, Msg& m, u32 n) override {
        if (kind == 0) { m.status = 0; return 0; } std::string b(std::min(n, 65536u), 0);
        if (kind == 2 || kind == 3) arc4random_buf(b.data(), b.size());
        if (kind >= 4) { if (in < 0) { m.status = 0; return 0; } ssize_t r; { Unlock u(k.K); r = ::read(in, b.data(), b.size()); } if (r < 0) return fromHost(errno); b.resize(r); }
        m.status = (int)m.write(b.data(), (u32)b.size()); return 0;
    }
    int write(Kernel& k, Process& p, Msg& m, u32 n) override {
        if (kind >= 4) { std::string b = m.bytes(16, n); if (out >= 0) { Unlock u(k.K); if (::write(out, b.data(), b.size()) < 0) return EIO_; } else { while (!b.empty() && b.back() == '\n') b.pop_back(); if (!b.empty()) logf("%s(%d): %s", p.exe.c_str(), p.pid, b.c_str()); } }
        m.status = (int)n; return 0;
    }
    int seek(int, s64, u64& r) override { if (kind >= 4) return ESPIPE_; r = 0; return 0; }
};
std::shared_ptr<Ocb> Kernel::stdioOcb(int fd) { auto o = std::make_shared<DevOcb>(6, fd == 0 ? 0 : -1, fd == 0 ? -1 : fd); o->path = "/dev/console"; o->ioflag = 3; return o; }
#include "net.inc"
int Kernel::serveSocket(Lk& l, Thread& t, Connection& c, Msg& m, int& e) { auto o = std::dynamic_pointer_cast<SockOcb>(c.ocb); if (!o) return 0; e = o->serve(l, t, m); return 1; }
int Kernel::acceptOn(Lk& l, Thread& t, Connection& from, Connection& c, Msg& m) { auto o = std::dynamic_pointer_cast<SockOcb>(from.ocb); return o ? o->accept(l, t, c, m) : N_NOTSOCK; }
int Kernel::openNode(Process& p, const std::string& path, u32 io, u32 mode, u32 access, std::shared_ptr<Ocb>& out) {
    u8 raw[72]; Stat& st = *(Stat*)raw; int e = statPath(path, raw); (void)p;
    if (!e && (io & Q_CREAT) && (io & Q_EXCL)) return EEXIST_;
    auto fin = [&](std::shared_ptr<Ocb> o) { o->path = path; o->ioflag = io; out = std::move(o); return 0; };
    if (under(path, "/dev/shmem") && path != "/dev/shmem" && !(!e && (st.mode & 0xf000) == 0x4000)) {
        auto i = shm.find(path); if (i == shm.end()) { if (!(io & Q_CREAT)) return ENOENT_; auto s = std::make_shared<Shm>(); s->fd = memfd(baseOf(path).c_str()); if (s->fd < 0) return ENOMEM_; s->mode = mode & 07777; s->uid = p.euid; s->gid = p.egid; s->ino = nextIno++; i = shm.emplace(path, s).first; }
        if (io & Q_TRUNC) if (ftruncate(i->second->fd, 0)) return EIO_;
        auto o = std::make_shared<FileOcb>(); o->fd = fcntl(i->second->fd, F_DUPFD_CLOEXEC, 0); o->pos = 0; if (o->fd < 0) return fromHost(errno); return fin(o);     // an app may not open shared memory again, so the position is kept here
    }
    if (dirOf(path) == "/dev") for (int i = 0; i < 7; i++) if (baseOf(path) == kDevs[i]) return fin(std::make_shared<DevOcb>(i));
    if (std::string pr; int id = procPid(path, &pr)) if (!e && pr.size()) return fin(std::make_shared<ProcOcb>(id));
    if (e && !(io & Q_CREAT)) return e;
    if (!e && (st.mode & 0xf000) == 0x4000) { if (io & 2) return EISDIR_; auto o = std::make_shared<DirOcb>(); o->names = listDir(path); return fin(o); }
    if (access && trace) logf("   access %x", access);
    if (!(io & 3) || (!e && (st.mode & 0xf000) == 0xa000)) { if (e) return e; return fin(std::make_shared<PathOcb>()); }
    auto o = std::make_shared<FileOcb>(); o->fd = openHost(path, io, mode, e = 0); if (o->fd < 0) return e; if (!e && !meta.count(path) && p.euid) setMeta(path, {p.euid, p.egid, meta[path].mode}); return fin(o);
}

// Step one of every open(): tell the client which servers might own the path.
int Kernel::pathConnect(Thread& t, Msg& m) {
    Process& p = *t.p; Connect c = m.in<Connect>(); std::string raw = m.bytes(40, c.pathLen); raw = raw.c_str(); bool trailing = raw.size() > 1 && raw.back() == '/';
    if (raw.empty() && c.pathLen > 1) return ENOENT_;
    bool noFollow = (c.mode & 0xf000) == 0xa000 || c.subtype == 3 || c.subtype == 4 || c.subtype == 5 || c.subtype == 6 || c.subtype == 7; int err = 0;
    std::string path = canon(pathOf(p, raw), !noFollow || trailing, err, p.pid); if (err) return err;
    if (c.fileType == 5 && !under(path, "/dev/shmem")) path = path == "/" ? "/dev/shmem" : "/dev/shmem" + path;      // shm_open() names live there
    if (c.subtype == 7 || c.subtype == 3) {                                       // path-space links: resource managers and procmgr symlinks
        std::string ex = m.bytes((40 + c.pathLen + 7) & ~7u, c.extraLen);
        if (c.subtype == 7 && c.extraType == 7 && ex.size() >= 24) {
            struct { u32 nd; s32 pid, chid; u32 handle, flags, ftype; } x; memcpy(&x, ex.data(), 24); Mount mt{path, x.pid ? x.pid : p.pid, x.chid, x.handle, x.ftype, x.flags, nextMount++};
            if (x.flags & 2) mounts.push_back(mt); else mounts.insert(mounts.begin(), mt); m.status = mt.id; logf("%s(%d) serves %s (type %d flags %x)", p.exe.c_str(), p.pid, path.c_str(), (int)x.ftype, x.flags); trigger(2, 0); return 0;
        }
        if (c.subtype == 3 && c.extraType == 7 && ex.size() >= 24) { struct { u32 nd; s32 pid, chid; u32 handle, flags, ftype; } x; memcpy(&x, ex.data(), 24); int pid = x.pid ? x.pid : p.pid; size_t n = mounts.size(); mounts.erase(std::remove_if(mounts.begin(), mounts.end(), [&](Mount& q) { return q.pid == pid && q.chid == x.chid && q.handle == x.handle && (c.pathLen <= 1 || q.path == path); }), mounts.end()); trigger(2, 0); return n == mounts.size() ? ENOENT_ : 0; }
        if (c.subtype == 7 && c.extraType == 8) { links[path] = ex.c_str(); trigger(2, 0); return 0; }
        if (c.subtype == 3 && links.erase(path)) { trigger(2, 0); return 0; }
    }
    // A program that offers a PPS object ("/pps/x/control?server") attaches no path of its own, and bslauncher, which waits for the object, only
    // looks again when paths change. So count this as a change, a moment later, when the open has been answered.
    if (c.subtype == 2 && under(path, "/pps") && (path.find("?server") != std::string::npos || path.find(",server") != std::string::npos)) { u64 at = monoNs() + 30000000; if (!pathsAgain || at < pathsAgain) { pathsAgain = at; timerCv.notify_all(); } }
    std::vector<Entry> es; std::vector<const Mount*> hit; for (auto& q : mounts) {
        if ((q.flags & 0x10000) || !((q.flags & 0x100) ? under(path, q.path) : path == q.path)) continue;
        if (q.pid == p.pid && !(q.flags & 0xf000)) continue;                      // a server does not get its own requests, or it would wait for itself
        // Typed servers (message queues, pipes, sockets) sit on "/" and only see requests of their own type.
        bool typed = q.fileType && q.fileType != 0xffffffff; if (!(q.flags & 0x10) && typed && q.fileType != c.fileType && ((q.flags & 8) || c.fileType || q.path == "/")) continue;
        hit.push_back(&q);
    }
    std::stable_sort(hit.begin(), hit.end(), [](auto* a, auto* b) { return a->path.size() > b->path.size(); });
    auto pre = [&](const std::string& at) { u16 n = at == "/" ? 1 : (u16)at.size(); if (n < path.size() && path[n] == '/') n++; return n; };
    for (auto* q : hit) { es.push_back({0, q->pid, q->chid, q->handle, 0, q->fileType, pre(q->path), {}}); if (q->flags & 4) break; }
    es.push_back({0, 1, 2, 0, 0, 0xffffffff, 1, {}}); if (es.size() > 8) es.erase(es.begin() + 7, es.end() - 1);
    if (trailing && path != "/") { u8 st[72]; if (!statPath(path, st) && (((Stat*)st)->mode & 0xf000) != 0x4000 && hit.empty()) return ENOTDIR_; }
    u32 need = 20 + 32 * (u32)es.size() + (u32)path.size() + 1; if (need > c.replyMax && c.replyMax) return ENAMETOOLONG_;
    if (trace) logf("%s(%d) resolves %s type %d subtype %d -> %s, %zu servers", p.exe.c_str(), p.pid, raw.c_str(), (int)c.fileType, c.subtype, path.c_str(), es.size());
    LinkReply r{}; r.umask = p.umask; r.nentries = (u16)es.size(); r.pathLen = (u16)(path.size() + 1); m.out(r); m.write(es.data(), 32 * (u32)es.size(), 20); m.write(path.c_str(), r.pathLen, 20 + 32 * (u32)es.size()); m.status = (int)(RET_FLAG | RET_LINK | RET_UMASK); return 0;
}
// Step two, for paths no other server claimed.
int Kernel::fsConnect(Thread& t, Connection& cn, Msg& m) {
    Process& p = *t.p; Connect c = m.in<Connect>(); std::string rel = m.bytes(40, c.pathLen); rel = rel.c_str(); std::string path = rel.empty() ? "/" : rel[0] == '/' ? rel : "/" + rel; if (path.size() > 1 && path.back() == '/') path.pop_back(); u32 exAt = (40 + c.pathLen + 7) & ~7u; u8 st[72]; Stat& s = *(Stat*)st;
    if (trace) logf("%s(%d) file request %d: %s flags %x mode %x", p.exe.c_str(), p.pid, c.subtype, path.c_str(), c.ioflag, c.mode);
    if (c.subtype == 2 && c.extraType == 7) {
        struct { u32 nd; s32 pid, chid; u32 handle, flags, ftype; } x = m.in<decltype(x)>(exAt); for (auto& q : mounts) if (q.path == path && q.fileType == x.ftype) return EEXIST_;
        Mount mt{path, x.pid ? x.pid : p.pid, x.chid, x.handle, x.ftype, 0x10000, nextMount++}; auto o = std::make_shared<NameOcb>(*this, mt.id); o->path = path; o->ioflag = 3; mounts.insert(mounts.begin(), mt); cn.ocb = o; logf("%s(%d) names %s", p.exe.c_str(), p.pid, path.c_str()); trigger(2, 0); return 0;
    }
    if (under(path, "/dev/socket") && path != "/dev/socket" && c.subtype <= 2) {
        if (path == "/dev/socket/autoconnect") return ENOENT_; u16 ty = c.extraType == 5 ? m.in<u16>(exAt) : 1, pr = c.extraType == 5 ? m.in<u16>(exAt + 2) : 0; static std::once_flag once; std::call_once(once, [&] { std::string d = fsRoot + "/net"; mkdir(d.c_str(), 0700); if (DIR* h = opendir(d.c_str())) { while (auto* x = readdir(h)) if (x->d_name[0] != '.') ::unlink((d + "/" + x->d_name).c_str()); closedir(h); } });
        auto o = std::make_shared<SockOcb>(*this, atoi(path.c_str() + 12), ty, pr); o->path = path; o->ioflag = 3; if (int e = o->open()) return e; cn.ocb = o; return 0;
    }
    // Opening a name yields the address of the server behind it; the client then connects there directly.
    if (c.subtype <= 2) for (auto& q : mounts) if ((q.flags & 0x10000) && q.path == path) {
        if (c.subtype != 2) break; LinkReply r{}; m.out(r); MsgInfo_ mi{}; mi.pid = q.pid; mi.chid = q.chid; m.out(mi, 20); m.status = (int)0x80100000; return 0;
    }
    switch (c.subtype) {
    case 0: case 1: case 2: {
        std::shared_ptr<Ocb> o; if (int e = openNode(p, path, c.ioflag, c.mode, c.access, o)) return e;
        if (c.subtype != 1) cn.ocb = o; if (c.subtype == 2 || !c.extraLen) return 0;
        u32 s0 = m.sOff; m.sOff = exAt; for (u32 off = exAt;;) { u16 ty = m.in<u16>(), cl = m.in<u16>(2); m.sOff = off; if (int e = o->handle(*this, p, m)) { m.sOff = s0; if (c.subtype == 0) cn.ocb = nullptr; return e; } if (!(cl & 0x8000)) break; off += cl & 0x7fff; if (ty == 0x104) m.rOff += 72; m.sOff = off; if (off >= exAt + c.extraLen) break; } m.sOff = s0; m.rOff = 0; return 0; }
    case 3: { if (shm.erase(path)) return 0; if (int e = statPath(path, st)) return e; if (under(path, "/base")) return EROFS_; bool dir = (c.mode & 0xf000) == 0x4000, isDir = (s.mode & 0xf000) == 0x4000; if (isDir != dir) return dir ? ENOTDIR_ : EPERM_;
        if (dir && listDir(path).size() > 2) return ENOTEMPTY_; std::string top = fsRoot + "/rw" + path; if ((dir ? rmdir(top.c_str()) : unlink(top.c_str())) && errno != ENOENT) return fromHost(errno);
        links.erase(path); struct stat h; if (!lstat(hostPath(path, false).c_str(), &h)) setGone(path); dropMeta(path); return 0; }
    case 4: { int e = 0; std::string b = m.bytes(exAt, c.extraLen).c_str(); if (b.empty() || b[0] != '/') b = "/" + b; b = canon(b, false, e); std::string from = b, to = path; if (statPath(from, st)) std::swap(from, to); if (int x = statPath(from, st)) return x;
        auto sh = shm.find(from); if (sh != shm.end()) { auto v = sh->second; shm.erase(sh); shm[to] = v; return 0; } if (from == to) return 0; if (under(from, "/base") || under(to, "/base")) return EROFS_; bool dir = (s.mode & 0xf000) == 0x4000; if (dir && under(to, from)) return EINVAL_;
        u8 st2[72]; if (!statPath(to, st2)) { bool d2 = (((Stat*)st2)->mode & 0xf000) == 0x4000; if (d2 != dir) return d2 ? EISDIR_ : ENOTDIR_; if (d2 && listDir(to).size() > 2) return ENOTEMPTY_; }
        if (int x = statPath(dirOf(to), st2)) return x; if (int x = copyUp(from)) return x; makeParents(to); std::string hf = fsRoot + "/rw" + from, ht = fsRoot + "/rw" + to; if (::rename(hf.c_str(), ht.c_str())) return fromHost(errno);
        std::vector<std::pair<std::string, Meta>> mv; for (auto i = meta.lower_bound(from); i != meta.end() && !i->first.compare(0, from.size(), from); ++i) if (under(i->first, from)) mv.push_back(*i); if (mv.empty()) dropMeta(to); for (auto& [k, v] : mv) { std::string nk = to + k.substr(from.size()); setMeta(nk, v); auto a = acls.find(k); if (a != acls.end()) setAcl(nk, std::vector<u32>(a->second)); dropMeta(k); }
        std::vector<std::pair<std::string, std::string>> lk; for (auto& x : links) if (under(x.first, from)) lk.push_back(x); for (auto& [k, v] : lk) { links.erase(k); links[to + k.substr(from.size())] = v; }
        struct stat h; if (!lstat(hostPath(from, false).c_str(), &h)) setGone(from); for (auto& y : layers) if (under(to, y.at)) { std::string l = y.host + (y.at == "/" ? to : to.substr(y.at.size())); if (!lstat(l.c_str(), &h)) { setGone(to); break; } } return 0; }
    case 5: { if (!statPath(path, st)) return EEXIST_; if (int e = statPath(dirOf(path), st)) return e; if (under(path, "/base")) return EROFS_; makeParents(path); std::string top = fsRoot + "/rw" + path; u32 ty = c.mode & 0xf000; if (ty == 0x4000 ? mkdir(top.c_str(), 0700) : ty == 0x8000 || !ty ? ({ int f = open(top.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600); if (f >= 0) close(f); f < 0; }) : mkfifo(top.c_str(), 0600)) return fromHost(errno); setMeta(path, {p.euid, p.egid, c.mode & 07777}); return 0; }
    case 6: { std::string tg; auto l = links.find(path); if (l != links.end()) tg = l->second; else { char b[4096]; ssize_t n = readlink(hostPath(path, false).c_str(), b, sizeof b); if (n < 0) return statPath(path, st) ? ENOENT_ : EINVAL_; tg.assign(b, n); } LinkReply r{}; r.pathLen = (u16)tg.size(); m.out(r); m.write(tg.c_str(), (u32)tg.size() + 1, 20); return 0; }
    case 7: { std::string ex = m.bytes(exAt, c.extraLen); if (!statPath(path, st)) return EEXIST_; if (int e = statPath(dirOf(path), st)) return e; if (under(path, "/base")) return EROFS_; makeParents(path); if (c.extraType == 2) return symlink(ex.c_str(), (fsRoot + "/rw" + path).c_str()) ? fromHost(errno) : 0; return ENOTSUP_; }
    }
    warnOnce("file server: unhandled connect " + std::to_string(c.subtype) + " " + path); return ENOSYS_;
}

// ---- memory
int Kernel::memMap(Thread& t, Process& p, Msg& m) {     // maps into p what t's process has open
    struct { u16 type, z; u32 r; u64 addr, len; u32 prot, flags; s32 fd; u32 preload; u64 align; s64 off; } q = m.in<decltype(q)>(); Space& s = p.mem; u32 len = pageUp((u32)q.len), prot = q.prot & 0x700; bool fixed = q.flags & 0x10, shared = (q.flags & 3) == 1; u32 a = 0;
    if (!q.len || q.len > 0x80000000ull) return EINVAL_; 
    // A page offset is carried through: the pages are mapped and the caller gets the address inside them.
    u32 skew = (q.flags & 0x80000) ? (fixed ? (u32)q.addr & 0xfff : 0) : (u32)q.off & 0xfff; if (fixed && !(q.flags & 0x80000) && ((u32)q.addr & 0xfff) != skew) return EINVAL_;
    if (skew) { if (fixed) q.addr -= skew; if (!(q.flags & 0x80000)) q.off -= skew; len = pageUp((u32)q.len + skew); }
    if (q.flags & 0x80000) {
        if (shared) { int f = memfd("anon"); if (f < 0 || ftruncate(f, len)) return ENOMEM_; a = s.mapFd((u32)q.addr, len, prot, fixed, true, f, 0, "shared"); close(f); } else a = s.map((u32)q.addr, len, prot, fixed, "heap");
    } else if (q.flags & 0x10000) { warnOnce("physical memory request at " + std::to_string((u64)q.off) + " from " + p.exe); return ENXIO_; }
    else if (q.fd == -1) return EBADF_;
    else {
        auto i = t.p->coids.find(q.fd); if (i == t.p->coids.end()) return EBADF_; if (!i->second->ocb) { warnOnce("mmap of a file served by process " + std::to_string(i->second->pid)); return ENODEV_; }
        auto& o = *i->second->ocb; int fd = o.hostFd(); if (fd < 0) return ENODEV_; if (shared && (prot & P_WRITE) && !(o.ioflag & 2)) return EACCES_;
        a = s.mapFd((u32)q.addr, len, prot, fixed, shared, fd, (u64)q.off, o.path.c_str());
    }
    if (!a) return ENOMEM_; if (fixed) p.flushCode(a, len);
    u64 r[3] = {len, a + skew, a + skew}; m.out(r); return 0;
}
int Kernel::memCtrl(Process& p, Msg& m) {
    struct { u16 type, sub; u32 flags; u64 addr, len; } q = m.in<decltype(q)>(); u32 a = (u32)q.addr, n = (u32)q.len;
    switch (q.sub) { case 0: if (a & 0xfff) return EINVAL_; p.mem.unmap(a, n); p.flushCode(a, pageUp(n)); return 0; case 1: { u32 b = pageDown(a); return p.mem.protect(b, a + n - b, q.flags & 0x700) ? 0 : ENOMEM_; } case 2: case 3: case 4: case 5: case 6: case 7: p.flushCode(pageDown(a), pageUp(n + (a & 0xfff))); return 0; }     // msync() is how compilers inside BB10 announce changed code
    return EINVAL_;
}

// ---- programs
static std::shared_ptr<Connection> systemConn() { auto c = std::make_shared<Connection>(); c->pid = c->chid = 1; c->system = true; return c; }     // coid 0x40000000 exists in every process
// Programs that generate code flush it through libc, which finds no cache to flush in the system page and returns. The runtime
// has to know, to drop what it translated, so libc's _cache_control_r(address, length, flags) becomes kernel call 3, CacheFlush().
static void hookCacheControl(Space& s, const Image& im) {
    u32 dyn = 0; for (u32 i = 0; i < im.phnum; i++) { u32 h = im.phdr + 32 * i; if (s.check(h, 32, P_READ) && s.rd<u32>(h) == 2) dyn = im.base + s.rd<u32>(h + 8); }
    u32 sym = 0, str = 0, n = 0; for (u32 d = dyn; dyn && s.check(d, 8, P_READ) && s.rd<u32>(d); d += 8) { u32 tag = s.rd<u32>(d), v = s.rd<u32>(d + 4); if (tag == 6) sym = im.base + v; if (tag == 5) str = im.base + v; } if (str > sym) n = (str - sym) / 16;     // the names follow the symbols directly
    for (u32 i = 0; i < n && sym && str; i++) { u32 y = sym + 16 * i; if (!s.check(y, 16, P_READ)) return; if (s.str(str + s.rd<u32>(y), 32) != "_cache_control_r") continue;
        u32 f = im.base + (s.rd<u32>(y + 4) & ~1u); static const u32 code[] = {0xe3a0c003 /* mov r12, #3 */, 0xef000051 /* svc #0x51 */, 0xe3a00000 /* mov r0, #0 */, 0xe12fff1e /* bx lr */}; if (!s.check(f, sizeof code, P_READ | P_EXEC)) return;
        u32 pg = pageDown(f), len = pageUp(f + sizeof code) - pg; s.protect(pg, len, P_READ | P_WRITE); memcpy(s.host(f), code, sizeof code); s.protect(pg, len, P_READ | P_EXEC); return; }
    static bool said = false; if (!said) { said = true; logf("no _cache_control_r in the loader"); }
}
int Kernel::load(Process& p, const std::string& path0, std::vector<std::string>& argv, const std::vector<std::string>& env, u32& entry, u32& sp, int depth) {
    int err = 0; std::string path = canon(pathOf(p, path0), true, err); if (err) return err; if (depth > 4) return ELOOP_; u8 st[72]; if (int e = statPath(path, st)) return e; if ((((Stat*)st)->mode & 0xf000) != 0x8000) return EACCES_;
    int fd = openHost(path, 1, 0, err); if (fd < 0) return err; char h[256]{}; ssize_t n = pread(fd, h, 255, 0);
    if (n > 2 && h[0] == '#' && h[1] == '!') { close(fd); std::string l(h + 2, strcspn(h + 2, "\r\n")); size_t a = l.find_first_not_of(" \t"); if (a == std::string::npos) return ENOEXEC_; size_t b = l.find_first_of(" \t", a); std::string in = l.substr(a, b == std::string::npos ? b : b - a), arg; if (b != std::string::npos) { size_t c = l.find_first_not_of(" \t", b); if (c != std::string::npos) { arg = l.substr(c); while (!arg.empty() && (arg.back() == ' ' || arg.back() == '\t')) arg.pop_back(); } } std::vector<std::string> v{in}; if (!arg.empty()) v.push_back(arg); v.push_back(path); for (size_t i = 1; i < argv.size(); i++) v.push_back(argv[i]); argv = v; return load(p, in, argv, env, entry, sp, depth + 1); }
    if (n < 52 || memcmp(h, "\177ELF", 4)) { close(fd); return ENOEXEC_; }
    Image im = loadElf(p.mem, fd, path, 0); close(fd); if (!im) { logf("cannot load %s: %s", path.c_str(), im.error.c_str()); return ENOEXEC_; }
    p.exe = path; entry = im.entry; u32 ibase = 0; Stat ist{};
    if (!im.interp.empty()) { std::string ip = canon(im.interp, true, err); int f = openHost(ip, 1, 0, err); if (f < 0) { logf("no loader %s for %s", im.interp.c_str(), path.c_str()); return ENOEXEC_; } statPath(ip, &ist); Image ld = loadElf(p.mem, f, ip, 0x01000000); close(f); if (!ld) return ENOEXEC_; ibase = ld.base; entry = ld.entry; hookCacheControl(p.mem, ld); }
    std::string blob; std::vector<u32> av, ev; auto add = [&](const std::string& s) { u32 o = (u32)blob.size(); blob += s; blob.push_back(0); return o; };
    for (auto& a : argv) av.push_back(add(a)); for (auto& e : env) ev.push_back(add(e)); u32 ex = add(path); std::string lp = "/proc/boot:/base/lib:/base/usr/lib"; for (auto& e : env) if (!e.compare(0, 16, "LD_LIBRARY_PATH=")) lp = e.substr(16); u32 lpo = add(lp);
    u32 vec = 4 * (u32)(1 + av.size() + 1 + ev.size() + 1) + 8 * 14, need = (vec + (u32)blob.size() + 64); if (need > 0x80000) return E2BIG_;
    u32 str = (sp - (u32)blob.size()) & ~15u, v = (str - vec) & ~15u; sp = v; memcpy(p.mem.host(str), blob.data(), blob.size()); auto w = [&](u32 x) { p.mem.wr<u32>(v, x); v += 4; };
    w((u32)av.size()); for (u32 o : av) w(str + o); w(0); for (u32 o : ev) w(str + o); w(0);
    u32 aux[][2] = {{3, im.phdr}, {4, 32}, {5, im.phnum}, {6, kPage}, {7, ibase}, {8, 0}, {9, im.entry}, {45, ist.dev}, {46, (u32)ist.ino}, {47, str + ex}, {48, str + lpo}, {0, 0}}; for (auto& a : aux) { w(a[0]); w(a[1]); } return 0;
}
// Copies parent's descriptors into the new process. Runs on the child's own thread because servers must be told about each copy.
void Kernel::inheritFds(Lk& l, Thread& t, const Inherit& in) {
    for (auto& d : in.fds) {
        auto i = t.p->coids.find(d[1]); if (i == t.p->coids.end()) continue; auto c = i->second; MsgInfo_ mi{}; mi.pid = in.pid; mi.chid = c->chid; mi.coid = d[0]; mi.scoid = d[2];
        struct { u16 type, cl; MsgInfo_ info; u32 r, key; } q{0x115, sizeof q, mi, 0, 0}; Msg m; m.s = {{(u8*)&q, sizeof q}}; int e = sendMsg(l, t, d[1], m, true); if (trace) logf("%s(%d) inherits %d as %d from server %d: %d", t.p->exe.c_str(), t.p->pid, d[0], d[1], c->pid, e); if (e || m.err) detach(l, *t.p, d[1]);
    }
    t.p->fdsReady = true; idle.notify_all();
}
// The parent may close its descriptors as soon as it continues, so it waits until every server has seen the child's copies.
void Kernel::waitFds(Lk& l, int pid) { idle.wait_for(l, std::chrono::seconds(2), [&] { auto i = procs.find(pid); return i == procs.end() || i->second->fdsReady || i->second->dying; }); }
int Kernel::launch(Lk& l, Process* par, Thread* caller, const std::string& path, std::vector<std::string> argv, std::vector<std::string> env, std::vector<std::array<int, 2>> fds, const std::function<int(Lk&, Process&, Thread&)>& pre, bool replace, int& pid) {
    int id = nextPid++; auto np = std::make_unique<Process>(id); Process& p = *np; if (!p.mem.ok()) return ENOMEM_; p.started = monoNs(); p.coids[(int)kSide] = systemConn(); p.pgrp = p.sid = id;
    if (par) { p.ppid = par->pid; p.pgrp = par->pgrp; p.sid = par->sid; p.cwd = par->cwd; p.uid = par->uid; p.euid = par->euid; p.suid = par->suid; p.gid = par->gid; p.egid = par->egid; p.sgid = par->sgid; p.groups = par->groups; p.umask = par->umask; for (auto& [s, a] : par->acts) if (a.handler == 1) p.acts[s] = a; } else p.ppid = 1;
    p.argv = argv; int err = 0; Thread* t = newThread(p, 0, 0, 0, err, true); if (!t) return err; if (caller) { t->prio = caller->prio; t->policy = caller->policy; t->sigmask[0] = caller->sigmask[0]; t->sigmask[1] = caller->sigmask[1]; }
    auto drop = [&](int e) { slots[t->slot] = false; p.threads.clear(); delete t; return e; }; u32 entry = 0, sp = t->tls; if (int e = load(p, path, argv, env, entry, sp)) return drop(e); t->cpu->r(13) = sp; t->cpu->r(0) = 0; t->cpu->r(14) = 0; t->cpu->jump(entry);
    Inherit remote; if (par) remote.pid = par->pid; if (par) for (auto& f : fds) { auto i = par->coids.find(f[0]); if (i == par->coids.end()) continue; auto& c = *i->second; if (c.pid == 1) { auto n = std::make_shared<Connection>(c); n->flags = 0; p.coids[f[1]] = n; } else { int co = 0; if (!connect(p, c.pid, c.chid, f[1], 0, co)) remote.fds.push_back({f[0], co, c.sc ? c.sc->scoid : 0}); } }
    if (pre) if (int e = pre(l, p, *t)) return drop(e);
    pid = id; if (!remote.fds.empty()) t->first = [this, remote](Lk& k, Thread& th) { inheritFds(k, th, remote); }; logf("start %s(%d)%s", p.exe.c_str(), id, par ? (" from " + par->exe).c_str() : ""); procs[id] = std::move(np);
    if (replace) {                                                                // exec: the new image takes over the caller's process id before anyone sees it
        auto n = procs.extract(id), old = procs.extract(par->pid); int keep = par->pid; n.key() = keep; old.key() = id; Process& o = *old.mapped(); o.pid = id; p.pid = keep; p.ppid = o.ppid; o.ppid = 1; pid = keep;
        p.mem.wr<u32>(t->tls + 20, (u32)keep); p.mem.wr<u32>(t->tls + 28, ((u32)keep << 16 | (u32)t->tid) & 0x7fffffff); procs.insert(std::move(n)); procs.insert(std::move(old));
        for (auto& [i, c] : p.coids) if (c->sc && c->sc->clientPid == id) c->sc->clientPid = -keep; for (auto& [i, c] : o.coids) if (c->sc) c->sc->clientPid = id; for (auto& [i, c] : p.coids) if (c->sc && c->sc->clientPid == -keep) c->sc->clientPid = keep;
        for (auto& [i, c] : procs) if (c->ppid == keep) c->ppid = keep;
    }
    bool wait = !remote.fds.empty(); startThread(t); if (wait) waitFds(l, p.pid); return 0;
}
int Kernel::spawn(const std::string& path, std::vector<std::string> argv, std::vector<std::string> env, Process* parent, const std::function<void(Process&)>& setup, Process*) {
    Lk l(K); int pid = 0; int e = launch(l, parent, nullptr, path, argv, env, {}, [&](Lk&, Process& p, Thread&) { for (int i = 0; i < 3; i++) if (stdio[i] >= 0) { auto c = std::make_shared<Connection>(); c->pid = 1; c->chid = 2; c->ocb = stdioOcb(stdio[i]); if (i == 0) ((BaseOcb&)*c->ocb).ioflag = 1; p.coids[i] = c; } if (setup) setup(p); return 0; }, false, pid); return e ? -e : pid;
}
static std::vector<std::string> split(const std::string& b, size_t& at, u32 n) { std::vector<std::string> v; while (n-- && at < b.size()) { std::string s = b.c_str() + at; at += s.size() + 1; v.push_back(s); } return v; }
int Kernel::procSpawn(Lk& l, Thread& t, Msg& m, bool&) {
    Process& p = *t.p; std::string b = m.bytes(0, total(m.s)); auto u16at = [&](size_t o) { u16 v = 0; if (o + 2 <= b.size()) memcpy(&v, &b[o], 2); return v; }; auto u32at = [&](size_t o) { u32 v = 0; if (o + 4 <= b.size()) memcpy(&v, &b[o], 4); return v; };
    std::vector<std::array<int, 2>> fds; std::string path, search; std::vector<std::string> argv, env; u32 flags = 0, mask[2]{}; s32 pgrp = 0; bool haveMask = false; std::vector<std::function<int(Lk&, Process&, Thread&)>> acts;
    if (u16at(0) == 0x10) {                                                       // spawn()
        if (u16at(2) != 0 && u16at(2) != 5) { warnOnce("spawn subtype " + std::to_string(u16at(2))); return ENOSYS_; }
        u32 sl = u16at(4), pl = u16at(6), nf = u16at(96); flags = u32at(8); pgrp = (s32)u32at(12); mask[0] = u32at(16); mask[1] = u32at(20); haveMask = flags & 2; size_t at = 108;
        if (nf) for (u32 i = 0; i < nf; i++) { s32 f = (s32)u32at(at + 4 * i); if (f >= 0) fds.push_back({f, (int)i}); } else for (auto& [id, c] : p.coids) if (id < (int)kSide && !(c->flags & 1)) fds.push_back({id, id});
        at += 4 * nf; search = b.substr(at, sl).c_str(); at += sl; path = b.substr(at, pl).c_str(); at += pl; argv = split(b, at, u16at(98)); env = split(b, at, u16at(100));
    } else {                                                                       // posix_spawn()
        u32 fb = u32at(16), ob = u32at(20), ab = u32at(28); size_t at = 32; std::string attr = b.substr(at, ab); at += ab; std::string fa = b.substr(at, fb); at += fb; size_t blob = at; at += ob;
        auto a32 = [&](size_t o) { u32 v = 0; if (o + 4 <= attr.size()) memcpy(&v, &attr[o], 4); return v; }; flags = a32(0); pgrp = (s32)a32(4); mask[0] = a32(24); mask[1] = a32(28); haveMask = flags & 2;
        search = b.substr(at, u16at(10)).c_str(); at += u16at(10); path = b.substr(at, u16at(4)).c_str(); at += u16at(4); argv = split(b, at, u16at(6)); env = split(b, at, u16at(8));
        std::map<int, int> fm; for (auto& [id, c] : p.coids) if (id < (int)kSide && !(c->flags & 1)) fm[id] = id; struct Op { int fd; std::string path; u32 fl, mode; }; std::vector<Op> opens; u32 cnt = 0; if (fa.size() >= 4) memcpy(&cnt, &fa[0], 4);
        for (u32 i = 0; i < cnt && 16 + 12 * i <= fa.size(); i++) { u32 w[3]; memcpy(w, &fa[4 + 12 * i], 12); if (w[0] == 1) fm.erase((int)w[1]); else if (w[0] == 2) { auto f = fm.find((int)w[1]); if (f != fm.end()) fm[(int)w[2]] = f->second; else if (p.coids.count((int)w[1])) fm[(int)w[2]] = (int)w[1]; else { bool ok = false; for (auto& o : opens) if (o.fd == (int)w[1]) { Op c = o; c.fd = (int)w[2]; opens.push_back(c); ok = true; break; } if (!ok) return EBADF_; } } else if (w[0] == 3) { u32 sz = u32at(blob); opens.push_back({(int)u32at(blob + 12), b.c_str() + blob + 16, u32at(blob + 8), u32at(blob + 4)}); fm.erase(opens.back().fd); blob += sz; } }
        for (auto& [d, s] : fm) fds.push_back({s, d});
        for (auto& o : opens) acts.push_back([this, o](Lk&, Process& c, Thread&) { int e = 0; std::string pt = canon(pathOf(c, o.path), true, e); if (e) return e; if (mountCovers(pt)) { logf("spawn open of %s goes to a server; using null", pt.c_str()); pt = "/dev/null"; } auto cn = std::make_shared<Connection>(); cn->pid = 1; cn->chid = 2; if (int x = openNode(c, pt, (o.fl & ~3u) | ((o.fl & 3) + 1), o.mode & ~c.umask, 0, cn->ocb)) return x; c.coids[o.fd] = cn; return 0; });
    }
    if (path.find('/') == std::string::npos) { std::string sp = search; if (sp.empty()) for (auto& e : env) if (!e.compare(0, 5, "PATH=")) sp = e.substr(5); size_t a = 0; bool ok = false; while (a <= sp.size() && !ok) { size_t e = sp.find(':', a); if (e == std::string::npos) e = sp.size(); std::string c = sp.substr(a, e - a); c = (c.empty() ? "." : c) + "/" + path; int er = 0; std::string q = canon(pathOf(p, c), true, er); u8 st[72]; if (!er && !statPath(q, st) && (((Stat*)st)->mode & 0xf000) == 0x8000) { path = c; ok = true; } a = e + 1; } if (!ok) return ENOENT_; }
    int pid = 0; bool exec = flags & 0x10000; int e = launch(l, &p, &t, path, argv, env, fds, [&](Lk& k, Process& c, Thread& th) { if (haveMask) { th.sigmask[0] = mask[0]; th.sigmask[1] = mask[1]; } if (flags & 1) c.pgrp = pgrp ? pgrp : c.pid; if (flags & 0x200) c.pgrp = c.sid = c.pid; if (flags & 0x80) { c.euid = c.uid; c.egid = c.gid; } if (flags & 0x2000) c.flags |= 1; if (flags & 0xc000) c.hold = true; for (auto& a : acts) if (int x = a(k, c, th)) return x; return 0; }, exec, pid);
    if (e) return e; m.status = pid; if (!exec) return 0;
    exitProcess(p, 0, 0); return 0;
}
int Kernel::procFork(Lk& l, Thread& t, Msg& m) {
    Process& p = *t.p; int id = nextPid++; auto np = std::make_unique<Process>(id); Process& c = *np; if (!c.mem.ok()) return ENOMEM_; c.coids[(int)kSide] = systemConn(); c.mem.clone(p.mem); c.ppid = p.pid; c.pgrp = p.pgrp; c.sid = p.sid; c.exe = p.exe; c.cwd = p.cwd; c.uid = p.uid; c.euid = p.euid; c.suid = p.suid; c.gid = p.gid; c.egid = p.egid; c.sgid = p.sgid; c.groups = p.groups; c.umask = p.umask; c.acts = p.acts; c.sigstub = p.sigstub; c.pls = p.pls; c.argv = p.argv; c.started = monoNs();
    size_t slot = 0; while (slot < slots.size() && slots[slot]) slot++; if (slot == slots.size()) return EAGAIN_; slots[slot] = true; auto* n = new Thread; n->p = &c; n->tid = 1; c.nextTid = 2; n->slot = slot; n->tls = t.tls; n->stackLo = t.stackLo; n->stackSize = t.stackSize; n->prio = t.prio; n->policy = t.policy; n->sigmask[0] = t.sigmask[0]; n->sigmask[1] = t.sigmask[1]; n->started = monoNs();
    n->cpu = std::make_unique<Cpu>(c.mem, slot, [this, n](Cpu&, u32 imm) { svc(*n, imm); }); n->cpu->setTls(n->tls); n->cpu->setMagic(kSyspage, 0x200000, [this, n](u32 o) { return magic(*n, o); }); for (int i = 0; i < 16; i++) n->cpu->r(i) = t.cpu->r(i); n->cpu->setCpsr(t.cpu->cpsr()); memcpy(n->cpu->vfp(), t.cpu->vfp(), 256); n->cpu->setFpscr(t.cpu->fpscr()); n->cpu->r(0) = 0;
    c.mem.wr<u32>(n->tls + 20, (u32)id); c.mem.wr<u32>(n->tls + 24, 1); c.mem.wr<u32>(n->tls + 28, ((u32)id << 16 | 1) & 0x7fffffff); c.threads[1] = n;
    Inherit remote; remote.pid = p.pid; if (!(m.in<u32>(4) & 2)) for (auto& [co, x] : p.coids) { if (co >= (int)kSide) continue; if (x->pid == 1) c.coids[co] = std::make_shared<Connection>(*x); else { int r = 0; if (!connect(c, x->pid, x->chid, co, x->flags, r)) remote.fds.push_back({co, r, x->sc ? x->sc->scoid : 0}); } }
    if (!remote.fds.empty()) n->first = [this, remote](Lk& k, Thread& th) { inheritFds(k, th, remote); }; procs[id] = std::move(np); m.status = id; bool wait = !remote.fds.empty(); startThread(n); if (wait) waitFds(l, id); return 0;
}
int Kernel::procWait(Lk& l, Thread& t, Msg& m) {
    struct { u16 type; s16 idtype; s32 options; s32 id; } q = m.in<decltype(q)>(); Process& p = *t.p;
    for (;;) {
        bool any = false; auto want = [&](int pid, int pg) { return q.idtype == 1 ? pid == q.id : q.idtype == 2 ? pg == (q.id ? q.id : p.pgrp) : true; };
        auto& d = daemonised[p.pid]; for (auto i = d.begin(); i != d.end(); ++i) if (want((int)i->pad[0], 0)) { m.write(&*i, 40); if (!(q.options & 0x80)) d.erase(i); return 0; }
        for (auto i = procs.begin(); i != procs.end(); ++i) { Process& c = *i->second; if (c.ppid != p.pid || !want(c.pid, c.pgrp)) continue; any = true; if (!c.zombie) continue; SigInfo si; si.signo = 18; si.code = c.exitSig ? 2 : 1; si.pad[0] = c.pid; si.pad[2] = c.exitSig ? c.exitSig : c.exitCode; m.write(&si, 40); if (!(q.options & 0x80)) procs.erase(i); return 0; }
        if (!any) return ECHILD_; if (q.options & 0x40) { SigInfo z; m.write(&z, 40); return 0; }
        t.lastCall = 1000; int e = block(l, t, S_REPLY); if (e == EINTR_ && !t.kill) { bool zed = false; for (auto& [id, c] : procs) if (c->ppid == p.pid && c->zombie && want(c->pid, c->pgrp)) zed = true; if (zed) continue; } if (e) return e;
    }
}
// "Paths changed" is told twice, at once and when things have settled: bslauncher looks at all paths of a new service at the first word of
// one, and on this kernel that word comes before the service has opened its second (Search: a channel, then a PPS object).
void Kernel::trigger(u32 flags, u32 value, bool again) { if (flags == 2 && !again) { pathsAgain = monoNs() + 150000000; timerCv.notify_all(); } auto w = watches; for (auto& x : w) if (x.flags & flags) { auto i = procs.find(x.pid); if (i != procs.end() && !i->second->dying) { SigEvent e = x.ev; if (value) e.value = value; deliver(*i->second, nullptr, e); } } }
int Kernel::sysConf(Thread&, Msg& m) {
    u16 sub = m.in<u16>(2); s32 cmd = m.in<s32>(4), name = m.in<s32>(8); struct { u32 z[3]; s32 match; s64 value; } r{}; bool str = cmd & (1 << 20);
    if (sub == 1) { if (str) { confStr[name] = m.bytes(24, 1024).c_str(); trigger(0x20000, 0); } else confNum[name] = m.in<s64>(16); return 0; }
    if (str) { auto i = confStr.find(name); if (i == confStr.end()) { r.match = -1; m.out(r); return 0; } r.value = (s64)i->second.size() + 1; m.out(r); m.write(i->second.c_str(), (u32)i->second.size() + 1, 24); return 0; }
    auto i = confNum.find(name); if (i != confNum.end()) r.value = i->second; else { r.match = -1; if (trace) logf("   unknown sysconf %d", name); } m.out(r); return 0;
}
int Kernel::system(Lk& l, Thread& t, Msg& m, bool& d) {
    Process& p = *t.p; m.from = &t; m.client = &p; u16 type = m.in<u16>(), sub = m.in<u16>(2); holder.fetch_or(type, std::memory_order_relaxed); auto proc = [&](s32 pid) -> Process* { if (!pid) return &p; auto i = procs.find(pid); return i == procs.end() ? nullptr : i->second.get(); };
    switch (type) {
    case 0x00: return sysConf(t, m);
    case 0x01: logf("%s asked for a restart or power state change; ignored", p.exe.c_str()); return 0;
    case 0x02: { u32 n = m.in<u32>(4); std::string s; for (char c : m.bytes(16, n)) if ((u8)c >= 32 && (u8)c < 127) s += c; if (s.size()) logf("%s(%d) logs: %s", p.exe.c_str(), p.pid, s.c_str()); m.status = (int)n; return 0; }
    case 0x05: { u32 pg = kPage; m.out(pg); m.status = 1; return 0; }
    case 0x10: case 0x1b: case 0x1c: return procSpawn(l, t, m, d);
    case 0x11: return procWait(l, t, m);
    case 0x12: return procFork(l, t, m);
    case 0x13: { Process* q = proc(m.in<s32>(4)); if (!q) return ESRCH_; u32 e = m.in<u32>(8), r = m.in<u32>(12);
        switch (sub) { case 0: { u32 o[14] = {0, (u32)q->pgrp, (u32)q->ppid, (u32)q->sid, 0, 0, 0, q->uid, q->euid, q->suid, q->gid, q->egid, q->sgid, (u32)q->groups.size()}; m.write(o, 56); m.write(q->groups.data(), 4 * (u32)q->groups.size(), 56); m.status = q->pid; return 0; }
        case 1: q->uid = q->euid = q->suid = e; return 0; case 2: q->gid = q->egid = q->sgid = e; return 0; case 3: q->euid = e; return 0; case 4: q->egid = e; return 0; case 5: if (r != ~0u) q->uid = r; if (e != ~0u) q->euid = q->suid = e; return 0; case 6: if (r != ~0u) q->gid = r; if (e != ~0u) q->egid = q->sgid = e; return 0;
        case 7: { s32 n = m.in<s32>(16); if (n < 0 || n > 384) return EINVAL_; q->groups.resize(n); std::string b = m.bytes(20, 4 * n); memcpy(q->groups.data(), b.data(), b.size()); return 0; } } return EINVAL_; }
    case 0x14: { Process* q = proc(m.in<s32>(4)); if (!q) return ESRCH_; s32 g = m.in<s32>(8); q->pgrp = g ? g : q->pid; return 0; }
    case 0x15: { Process* q = proc(m.in<s32>(8)); if (!q) return ESRCH_; u32 o[2] = {0, q->umask}; if (sub == 0) q->umask = m.in<u32>(4) & 0777; m.out(o); return 0; }
    case 0x16: { u32 o[2]{}; m.out(o); return 0; }
    case 0x17: { if (sub == 0) { p.sid = p.pgrp = p.pid; m.status = p.pid; } return 0; }
    case 0x18: { s32 st = m.in<s32>(4); u32 fl = m.in<u32>(8); if (!(fl & 1)) p.cwd = "/"; if (!(fl & 2)) for (int i = 0; i < 3; i++) { auto c = p.coids.find(i); if (c == p.coids.end()) continue; if (c->second->pid != 1) detach(l, p, i); auto n = std::make_shared<Connection>(); n->pid = 1; n->chid = 2; auto o = std::make_shared<DevOcb>((fl & 4) ? 4 : 0); o->path = "/dev/null"; o->ioflag = 3; n->ocb = o; p.coids[i] = n; } if (!(fl & 8)) p.umask = 0; p.sid = p.pgrp = p.pid;
        int pp = p.ppid; auto i = procs.find(pp); p.ppid = 1; if (i != procs.end() && pp != 1) { SigInfo si; si.signo = 18; si.code = 1; si.pad[0] = p.pid; si.pad[2] = st; daemonised[pp].push_back(si); for (auto& [id, o] : i->second->threads) if (o->state == S_REPLY && o->lastCall == 1000) wakeUp(*o); signal(*i->second, nullptr, si); } return 0; }
    case 0x19: { if (sub == 2 || sub == 0) { Watch w; w.id = nextWatch++; w.pid = p.pid; w.flags = m.in<u32>(4); w.ev.notify = m.in<s32>(8); w.ev.a = m.in<u32>(12); w.ev.value = m.in<u32>(16); w.ev.code = m.in<s16>(20); w.ev.prio = m.in<s16>(22); if (sub == 0) watches.erase(std::remove_if(watches.begin(), watches.end(), [&](Watch& x) { return x.pid == p.pid; }), watches.end()); watches.push_back(w); m.status = w.id; return 0; } if (sub == 3) { int id = m.in<s32>(4); watches.erase(std::remove_if(watches.begin(), watches.end(), [&](Watch& x) { return x.id == id && x.pid == p.pid; }), watches.end()); return 0; } trigger(m.in<u32>(4), sub == 4 ? m.in<u32>(16) : 0); return 0; }
    case 0x1a: { if (sub == 1) { u32 n = m.in<u32>(8); bool big = total(m.r) >= 16 * n; for (u32 i = 0; i < n; i++) { u32 res = m.in<u32>(16 + 4 * i); u64 v = res == 5 ? 1000 : res == 3 ? 0x100000 : ~0ull >> 1; if (big) { u64 x[2] = {v, v}; m.write(x, 16, 16 * i); } else { u32 x[2] = {(u32)std::min<u64>(v, 0x7fffffff), (u32)std::min<u64>(v, 0x7fffffff)}; m.write(x, 8, 8 * i); } } return 0; } if (sub == 0) { char z[72]{}; m.write(z, 72); return 0; } if (sub == 4 || sub == 5) { m.status = 64; return 0; } return 0; }
    case 0x1d: case 0x1e: { u64 z = 0; m.out(z); return 0; }
    case 0x40: return memMap(t, p, m); case 0x41: return memCtrl(p, m);
    case 0x47: {     // a server acting on its client's memory: {type, 16, pid, 0, 0} and then the ordinary request
        auto i = procs.find(m.in<s32>(4)); if (i == procs.end() || i->second->dying) return ESRCH_; m.sOff += 16; u16 in = m.in<u16>(); int e = in == 0x40 ? memMap(t, *i->second, m) : in == 0x41 ? memCtrl(*i->second, m) : ENOSYS_; m.sOff -= 16; return e; }
    case 0x44: return 0;                                                          // names a mapping for debuggers
    case 0x71: { Connect c = m.in<Connect>(); int e = 0; std::string n = canon(pathOf(p, m.bytes(40, c.pathLen).c_str()), true, e); if (e) return e; if (!mountCovers(n)) { u8 st[72]; if (int x = statPath(n, st)) return x; if ((((Stat*)st)->mode & 0xf000) != 0x4000) return ENOTDIR_; } p.cwd = n; return 0; }
    case 0x73: return 0;
    case 0xd0: {                                                                  // resource database: only device numbers matter here
        static s32 nextDev = 1; if (sub == 0x608) { struct { s32 maj, min, fl; u32 name; } q = m.in<decltype(q)>(20); if (!q.maj) q.maj = 1; if (q.min < 0) q.min = nextDev++ & 0x3ff; m.out(q); return 0; } if (trace) logf("resource request %s", hex(m.bytes(0, 80), 80).c_str());
        m.status = 0; return 0; }
    case 0x100: return pathConnect(t, m);
    case 0x10a: case 0x10b: return 0;                                             // mode and owner of a registered name
    case 0x104: { u8 st[72]; devStat(0x5000 | 0666, 0x5001, st); m.write(st, 72); return 0; }              // fstat on the system connection
    }
    warnOnce("system message " + std::to_string(type) + "/" + std::to_string(sub) + " from " + p.exe + ": " + hex(m.bytes(0, 64))); return ENOSYS_;
}
}
