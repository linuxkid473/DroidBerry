#include "space.h"
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <thread>

static const u64 kSpan = 1ull << 32;
static const u32 kLow = 0x01000000, kHigh = 0xF0000000;
static u32 hostPage() { static u32 p = (u32)sysconf(_SC_PAGESIZE); return p; }

Space::Space() {
    // One extra page on top: an access that straddles 4 GiB must not reach someone else's memory.
    raw_ = mmap(nullptr, kSpan + 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (raw_ == MAP_FAILED) raw_ = nullptr; base_ = (u8*)raw_;
}
Space::~Space() { if (raw_) munmap(raw_, kSpan + 0x10000); }
void Space::release() {
    std::map<u32, Region> r; void* raw; std::shared_ptr<void> c; { std::lock_guard<std::mutex> l(mu_); r.swap(r_); raw = raw_; raw_ = nullptr; base_ = nullptr; c.swap(code); }
    std::thread([raw, r = std::move(r), c = std::move(c)]() mutable { c.reset(); if (raw) munmap(raw, kSpan + 0x10000); r.clear(); }).detach();
}

bool Space::check(u32 a, u64 len, u32 prot) const {
    if (!len) return true;
    std::lock_guard<std::mutex> l(mu_);
    u64 cur = a, end = (u64)a + len;
    if (end > kSpan) return false;
    while (cur < end) {
        auto it = r_.upper_bound((u32)cur);
        if (it == r_.begin()) return false;
        --it;
        if (it->second.end <= cur || (it->second.prot & prot) != prot) return false;
        cur = it->second.end;
    }
    return true;
}
std::string Space::str(u32 a, u32 max) const {
    std::string s;
    while (s.size() < max) {
        u32 n = kPage - (a & (kPage - 1));
        if (!check(a, 1, P_READ)) break;
        const char* p = host<char>(a);
        size_t k = strnlen(p, n); s.append(p, k);
        if (k < n) break;
        a += n;
    }
    if (s.size() > max) s.resize(max);
    return s;
}
u32 Space::pick(u32 hint, u32 len, bool fixed) {
    auto fits = [&](u64 a) {
        if (a + len > kHigh || a < kPage) return false;
        auto it = r_.lower_bound((u32)a);
        if (it != r_.end() && it->first < a + len) return false;
        if (it != r_.begin()) { --it; if (it->second.end > a) return false; }
        return true;
    };
    if (fixed) return hint;
    u32 g = hostPage();
    if (hint && fits(pageDown(hint))) return pageDown(hint);
    u64 a = kLow;
    for (auto& [s, r] : r_) {
        if (s < a) { a = std::max<u64>(a, ((u64)r.end + g - 1) & ~(u64)(g - 1)); continue; }
        if (a + len <= s) break;
        a = ((u64)r.end + g - 1) & ~(u64)(g - 1);
    }
    return a + len <= kHigh ? (u32)a : 0;
}
void Space::carve(u32 a, u32 end) {
    auto it = r_.lower_bound(a);
    if (it != r_.begin()) { auto p = std::prev(it); if (p->second.end > a) it = p; }
    while (it != r_.end() && it->first < end) {
        u32 s = it->first; Region r = it->second;
        it = r_.erase(it);
        if (s < a) { Region l = r; l.end = a; r_[s] = l; }
        if (r.end > end) { r.off += end - s; r_[end] = r; break; }
    }
}
// Host protection is per host page, so on 16 KiB kernels a page gets the union of its guest pages.
// Guest code is translated, never executed in place, hence PROT_EXEC is not needed.
void Space::apply(u32 a, u32 end) {
    u32 g = hostPage(); u64 runStart = 0, runEnd = 0; int runProt = -1;
    auto flush = [&] { if (runProt >= 0) mprotect(base_ + runStart, runEnd - runStart, runProt); runProt = -1; };
    u64 p = a & ~(u64)(g - 1); auto it = r_.upper_bound((u32)p); if (it != r_.begin()) --it;
    while (p < end) {
        while (it != r_.end() && it->second.end <= p) ++it;
        u32 prot = 0; for (auto j = it; j != r_.end() && j->first < p + g; ++j) if (j->second.end > p) prot |= j->second.prot;
        // Skip ahead while one region covers whole host pages.
        u64 q = p + g; if (it != r_.end() && it->first <= p) q = std::max<u64>(q, std::min<u64>(it->second.end & ~(u64)(g - 1), ((u64)end + g - 1) & ~(u64)(g - 1)));
        int hp = (prot & P_WRITE) ? PROT_READ | PROT_WRITE : (prot & (P_READ | P_EXEC)) ? PROT_READ : PROT_NONE;
        if (hp != runProt) { flush(); runStart = p; runProt = hp; } runEnd = q; p = q;
    }
    flush();
}
u32 Space::map(u32 hint, u32 len, u32 prot, bool fixed, const char* tag) {
    len = pageUp(len); if (!len) return 0;
    std::lock_guard<std::mutex> l(mu_);
    u32 a = pick(hint, len, fixed); if (!a) return 0;
    u32 g = hostPage(), end = a + len;
    carve(a, end);
    // Fresh memory must read as zero. Whole host pages are replaced; edges are cleared by hand.
    u32 hs = (a + g - 1) & ~(g - 1), he = end & ~(g - 1);
    if (hs < he) mmap(base_ + hs, he - hs, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    auto edge = [&](u32 s, u32 e) {
        if (s >= e) return;
        u32 p = s & ~(g - 1); mprotect(base_ + p, g, PROT_READ | PROT_WRITE); memset(base_ + s, 0, e - s);
    };
    if (hs < he) { edge(a, hs); edge(he, end); } else { for (u32 s = a; s < end;) { u32 e = std::min(end, (s & ~(g - 1)) + g); edge(s, e); s = e; } }
    r_[a] = {end, prot, tag ? tag : ""};
    if (!(prot & P_WRITE) || hs != a || he != end) apply(a, end);
    return a;
}
u32 Space::mapFd(u32 hint, u32 len, u32 prot, bool fixed, bool shared, int fd, u64 off, const char* tag) {
    u32 g = hostPage(); len = pageUp(len);
    u32 a;
    {
        std::lock_guard<std::mutex> l(mu_);
        a = pick(hint, len, fixed); if (!a) return 0;
        if (!(a & (g - 1)) && !(off & (g - 1)) && (g == kPage || shared)) {
            int hp = PROT_READ | ((prot & P_WRITE) || !shared ? PROT_WRITE : 0);
            void* p = mmap(base_ + a, len, hp, MAP_FIXED | (shared ? MAP_SHARED : MAP_PRIVATE), fd, (off_t)off);
            if (p != MAP_FAILED) {
                carve(a, a + len); Region r{a + len, prot, tag ? tag : "", nullptr, off}; struct stat fst; if (shared) r.fd = std::shared_ptr<int>(new int(dup(fd)), [](int* f) { close(*f); delete f; }), fstat(fd, &fst) ? r.ino = 0 : r.ino = fst.st_ino; r_[a] = r; apply(a, a + len);
                return a;
            }
        }
        if (shared) return 0;
    }
    a = map(a, len, P_READ | P_WRITE, true, tag); if (!a) return 0;
    for (u32 d = 0; d < len;) { ssize_t n = pread(fd, base_ + a + d, len - d, (off_t)(off + d)); if (n <= 0) break; d += n; }
    protect(a, len, prot);
    return a;
}
bool Space::unmap(u32 a, u32 len) {
    len = pageUp(len); u32 end = a + len, g = hostPage();
    std::lock_guard<std::mutex> l(mu_);
    carve(a, end);
    u32 hs = (a + g - 1) & ~(g - 1), he = end & ~(g - 1);
    if (hs < he) mmap(base_ + hs, he - hs, PROT_NONE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (hs != a || he != end) apply(a, end);
    return true;
}
bool Space::protect(u32 a, u32 len, u32 prot) {
    len = pageUp(len); u32 end = a + len;
    if (!check(a, len, 0)) return false;
    std::lock_guard<std::mutex> l(mu_);
    std::map<u32, Region> add;
    for (auto& [s, r] : r_) if (s < end && r.end > a) { Region n = r; u32 b = std::max(s, a); n.off += b - s; n.end = std::min(r.end, end); n.prot = prot; add[b] = n; }
    carve(a, end);
    for (auto& e : add) r_[e.first] = e.second;
    apply(a, end);
    return true;
}
std::string Space::describe(u32 a) const {
    std::lock_guard<std::mutex> l(mu_);
    auto it = r_.upper_bound(a); char b[256];
    if (it != r_.begin() && (--it)->second.end > a) snprintf(b, sizeof b, "%s+0x%x", it->second.tag.c_str(), a - it->first);
    else snprintf(b, sizeof b, "unmapped");
    return b;
}

void Space::clone(const Space& f) {
    std::scoped_lock l(mu_, f.mu_); r_.clear(); mmap(base_, kSpan, PROT_NONE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    const u32 g = hostPage();
    for (auto& [s, r] : f.r_) {
        if (r.fd) {                                      // files opened read-only refuse a writable mapping
            if (mmap(base_ + s, r.end - s, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_SHARED, *r.fd, (off_t)r.off) == MAP_FAILED && mmap(base_ + s, r.end - s, PROT_READ, MAP_FIXED | MAP_SHARED, *r.fd, (off_t)r.off) == MAP_FAILED) perror("clone");
            r_[s] = r; continue;
        }
        r_[s] = r; if (!r.prot) continue;
        u32 p = s & ~(g - 1), e = (r.end + g - 1) & ~(g - 1); mprotect(base_ + p, e - p, PROT_READ | PROT_WRITE);
        // Untouched pages stay untouched: copying them would only cost memory.
        for (u32 a = s; a < r.end; a += kPage) { const u64* q = (const u64*)(f.base_ + a); bool any = false; for (u32 i = 0; i < kPage / 8 && !any; i++) any = q[i]; if (any) memcpy(base_ + a, q, kPage); }
    }
    for (auto& [s, r] : r_) apply(s, r.end);
}
std::pair<u64, u64> Space::key(u32 a) const {
    std::lock_guard<std::mutex> l(mu_); auto it = r_.upper_bound(a);
    if (it != r_.begin() && (--it)->second.end > a && it->second.fd) return {it->second.ino | 1ull << 63, it->second.off + (a - it->first)};
    return {(u64)(uintptr_t)this, a};
}
