// Turns the user's own BB10 image into the folders the runtime starts from.
#include "bb10.h"
#include "fwimage.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <map>
#include <set>
namespace fw {
// Left out: they need hardware or servers that do not exist here, and together take over a gigabyte.
static const char* const kSkip[] = {"/.seed", "/apps/sys.android", "/apps/sys.data.nuance", "/apps/sys.dxtg", "/apps/sys.retaildemo", "/apps/com.rim.bb.app.retaildemoshim", "/apps/sys.data.pbcd"};
static bool readAll(const std::string& p, std::string& o) { FILE* f = fopen(p.c_str(), "rb"); if (!f) return false; char b[65536]; size_t n; o.clear(); while ((n = fread(b, 1, sizeof b, f)) > 0) o.append(b, n); fclose(f); return true; }
static std::string key(const std::string& l) { size_t a = 0; if (!l.empty() && l[0] == '[') { a = l.find(']'); a = a == l.npos ? 0 : a + 1; } return l.substr(a, l.find_first_of(",:\n", a) - a); }
// The navigator crashes at its first start on a listed app that is not there, so the lists only keep what was unpacked.
static void pruneApps(const std::string& u) {
    std::set<std::string> have, gone; if (DIR* d = opendir((u + "/apps").c_str())) { while (dirent* e = readdir(d)) have.insert(e->d_name); closedir(d); }
    std::string reg = "/var/pps/system/installer/registeredapps/applications", t; if (!readAll(u + reg, t)) return;
    auto lines = [](const std::string& s, auto f) { for (size_t a = 0; a < s.size();) { size_t e = s.find('\n', a); e = e == s.npos ? s.size() : e + 1; f(s.substr(a, e - a)); a = e; } };
    lines(t, [&](const std::string& l) { if (l[0] != '@' && !have.count(key(l))) gone.insert(key(l)); });
    std::vector<std::string> files{reg, "/var/pps/system/navigator/applications/applications", "/var/pps/system/installer/appdetails/applications"}; if (DIR* d = opendir((u + "/var/etc").c_str())) { while (dirent* e = readdir(d)) if (!strncmp(e->d_name, "default_", 8)) files.push_back("/var/etc/" + std::string(e->d_name)); closedir(d); }
    for (auto& p : files) { if (!readAll(u + p, t)) continue; std::string o; lines(t, [&](const std::string& l) { if (!gone.count(key(l))) o += l; }); if (o == t) continue; if (FILE* f = fopen((u + p).c_str(), "wb")) { fwrite(o.data(), 1, o.size(), f); fclose(f); } }
}
std::string importImage(int fd, const std::string& root, const std::function<bool(int, const char*)>& progress) try {
    struct stat st; if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 1 << 20) return "This is not a BB10 image file.";
    void* map = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0); if (map == MAP_FAILED) return std::string("The file cannot be read: ") + strerror(errno);
    struct Un { void* p; size_t n; ~Un() { munmap(p, n); } } un{map, (size_t)st.st_size}; madvise(map, st.st_size, MADV_SEQUENTIAL); Bytes f{(const uint8_t*)map, (uint64_t)st.st_size};
    auto ps = partitions(f); const Partition *boot = nullptr, *os = nullptr, *user = nullptr;
    for (auto& p : ps) { if (p.kind == Kind::Ifs && !boot) boot = &p; if (p.kind == Kind::Rcfs && (!os || p.size > os->size)) os = &p; if (p.kind == Kind::Qnx6 && (!user || p.size > user->size)) user = &p; }
    if (!boot || !os || !user || user->size < 100u << 20) return "This file does not hold a complete BB10 system. Choose the autoloader (.exe) for a BlackBerry Passport.";
    mkdir(root.c_str(), 0700); std::string error; uint64_t total = os->size * 2 + user->size / 2, done = 0; int last = -1; bool stop = false;
    auto unpack = [&](const Partition& p, const char* dir, const char* prefix, const char* text) {
        std::string base = root + "/" + dir; mkdir(base.c_str(), 0755); FILE* meta = prefix ? fopen((root + "/" + dir + ".meta").c_str(), "wb") : nullptr; int out = -1; Sink s;
        s.open = [&](const Entry& e) {
            if (stop) throw std::runtime_error("stopped"); if (p.kind == Kind::Qnx6) for (auto k : kSkip) if (!e.path.compare(0, strlen(k), k)) return false;
            uint32_t t = e.mode & 0xF000; std::string h = base + e.path; if (meta && t != 0xA000) fprintf(meta, "%04o %u %u %s%s\n", e.mode & 07777, e.uid, e.gid, prefix, e.path.c_str());
            if (p.kind == Kind::Ifs) for (size_t i = base.size() + 1; (i = h.find('/', i)) != h.npos; i++) mkdir(h.substr(0, i).c_str(), 0755);
            if (t == 0x4000) { mkdir(h.c_str(), 0755); return false; } struct stat q; if (!lstat(h.c_str(), &q)) return false;
            if (t == 0xA000) { if (symlink(e.link.c_str(), h.c_str())) error = strerror(errno); return false; } if (t != 0x8000) return false;     // links are stored as text and never followed
            out = open(h.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0644); if (out < 0) throw std::runtime_error(std::string("cannot write ") + e.path + ": " + strerror(errno)); return true;
        };
        s.data = [&](const uint8_t* d, size_t n) { done += n; while (n) { ssize_t k = write(out, d, n); if (k <= 0) { int er = errno; close(out); out = -1; throw std::runtime_error(er == ENOSPC ? "there is not enough free space on this phone" : strerror(er)); } d += k; n -= k; } int pc = (int)std::min<uint64_t>(99, done * 100 / total); if (pc != last) { last = pc; stop = !progress(pc, text); } };
        s.close = [&] { if (out >= 0) close(out); out = -1; };
        auto b = f.sub(p.offset, p.size); if (p.kind == Kind::Rcfs) walkRcfs(b, s); else if (p.kind == Kind::Qnx6) walkQnx6(b, s); else walkIfs(b, s); if (meta) fclose(meta);
    };
    unpack(*boot, "boot", nullptr, "Unpacking the boot files"); unpack(*os, "os", "/base", "Unpacking BlackBerry 10"); unpack(*user, "user", "", "Unpacking the apps");
    pruneApps(root + "/user"); if (!error.empty()) return "Some links could not be made: " + error; if (FILE* m = fopen((root + "/ready").c_str(), "wb")) fclose(m); progress(100, "Done"); return "";
} catch (std::exception& e) { return std::string("The image could not be unpacked: ") + e.what() + "."; }
}
