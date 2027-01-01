// fwx <image> list            partitions
// fwx <image> ls <n>          every entry of partition n
// fwx <image> x <n> <dir>     extract partition n
#include "../native/src/fwimage.h"
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
int main(int c, char** v) try {
    if (c < 3) { fprintf(stderr, "usage: fwx image list|ls|x [n] [dir]\n"); return 2; }
    int fd = open(v[1], O_RDONLY); struct stat st; if (fd < 0 || fstat(fd, &st)) { perror(v[1]); return 1; }
    fw::Bytes f{(const uint8_t*)mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0), (uint64_t)st.st_size};
    auto ps = fw::partitions(f); std::string cmd = v[2]; const char* kn[] = {"?", "rcfs", "qnx6", "ifs"};
    if (cmd == "list") { for (size_t i = 0; i < ps.size(); i++) printf("%zu type=0x%x %-4s offset=0x%llx size=%llu KB\n", i, ps[i].type, kn[(int)ps[i].kind], (unsigned long long)ps[i].offset, (unsigned long long)ps[i].size >> 10); return 0; }
    if (c < 4) return 2;
    auto& p = ps.at(atoi(v[3])); bool x = cmd == "x"; std::string root = x && c > 4 ? v[4] : ""; int out = -1; bool err = false; long files = 0, dirs = 0, links = 0, clash = 0; unsigned long long bytes = 0;
    if (x) { if (root.empty()) return 2; mkdir(root.c_str(), 0755); }
    fw::Sink s; std::vector<std::string> skip; if (const char* q = getenv("FWX_SKIP")) for (std::string a = q; !a.empty();) { auto i = a.find(','); skip.push_back(a.substr(0, i)); a = i == a.npos ? "" : a.substr(i + 1); }
    s.open = [&](const fw::Entry& e) {
        uint32_t t = e.mode & 0xF000;
        for (auto& k : skip) if (!e.path.compare(0, k.size(), k)) return false;        // FWX_SKIP=prefix,prefix...
        if (!x) { printf("%06o %04x %5u:%-5u %10llu %s%s%s\n", e.mode & 0177777, e.mode >> 16, e.uid, e.gid, (unsigned long long)e.size, e.path.c_str(), e.link.empty() ? "" : " -> ", e.link.c_str()); return false; }
        std::string h = root + e.path; struct stat q;
        if (p.kind == fw::Kind::Ifs) for (size_t i = root.size() + 1; (i = h.find('/', i)) != std::string::npos; i++) mkdir(h.substr(0, i).c_str(), 0755);  // boot image lists files without their directories
        if (t == 0x4000) { dirs++; if (mkdir(h.c_str(), 0755) && !(lstat(h.c_str(), &q) == 0 && S_ISDIR(q.st_mode))) err = true; return false; }
        if (!lstat(h.c_str(), &q)) { clash++; fprintf(stderr, "exists or differs only by case: %s\n", e.path.c_str()); return false; }
        // Links are stored as text, never followed: O_NOFOLLOW|O_EXCL below keeps writes inside root.
        if (t == 0xA000) { links++; if (symlink(e.link.c_str(), h.c_str())) err = true; return false; }
        if (t != 0x8000) return false;
        out = open(h.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW, (e.mode & 0111) ? 0755 : 0644); if (out < 0) { perror(h.c_str()); err = true; return false; }
        files++; return true;
    };
    s.data = [&](const uint8_t* d, size_t n) { bytes += n; while (n) { ssize_t k = write(out, d, n); if (k <= 0) { perror("write"); exit(1); } d += k; n -= k; } };
    s.close = [&] { if (out >= 0) close(out); out = -1; };
    if (p.kind == fw::Kind::Rcfs) fw::walkRcfs(f.sub(p.offset, p.size), s); else if (p.kind == fw::Kind::Qnx6) fw::walkQnx6(f.sub(p.offset, p.size), s); else if (p.kind == fw::Kind::Ifs) fw::walkIfs(f.sub(p.offset, p.size), s); else { fprintf(stderr, "unsupported filesystem\n"); return 1; }
    if (x) printf("%ld files, %ld dirs, %ld links, %llu MB, %ld name clashes%s\n", files, dirs, links, bytes >> 20, clash, err ? ", WITH ERRORS" : "");
    return err;
} catch (std::exception& e) { fprintf(stderr, "error: %s\n", e.what()); return 1; }
