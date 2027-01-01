#include "fwimage.h"
#include <cstring>
#include <set>
namespace fw {
static Kind detect(Bytes f, uint64_t o) {
    if (o + 4 > f.n) return Kind::Unknown;
    switch (f.u32(o)) { case 0x686d6972: return Kind::Rcfs; case 0x009010eb: return Kind::Qnx6; case 0xea0003fe: case 0xea0001fe: return Kind::Ifs; }
    return Kind::Unknown;
}
static void container(Bytes f, uint64_t a, uint64_t end, std::vector<Partition>& out) {
    if (memcmp(f.at(a, 4), "mfcq", 4)) return;
    uint64_t pos = a + f.u32(a + 16), i = f.u32(a + 24);
    for (; i < 4000 && a + 12 + i + 64 < end; i += 4) {
        uint64_t e = a + 12 + i;                                   // offsets are relative to the table at +12
        if (memcmp(f.at(e, 4), "pfcq", 4)) continue;
        uint32_t runs = f.u32(e + 20); uint64_t blocks = 0;
        if (runs > 64) throw std::runtime_error("bad partition table");
        for (uint32_t r = 0; r < runs; r++) blocks += f.u32(e + 56 + r * 16);
        uint64_t size = std::min<uint64_t>(blocks << 16, end - pos);
        out.push_back({detect(f, pos), (int)f.u32(e + 12), pos, size}); pos += size;
        if (pos >= end) break;
    }
}
std::vector<Partition> partitions(Bytes f) {
    std::vector<Partition> out;
    if (!memcmp(f.at(0, 4), "mfcq", 4)) { container(f, 0, f.n, out); return out; }
    uint64_t head = 0, lim = std::min<uint64_t>(f.n - 32, 0x2000000);
    for (uint64_t i = 0x100000; i < lim; i++) if (f.p[i] == 0x9c && f.u32(i) == 0x97c5d59c && f.u32(i + 8) == 0x97c5d59c) head = i + 20;
    if (!head) throw std::runtime_error("not a BlackBerry autoloader");
    for (int k = 0; k < 64; k++) {
        uint64_t p = head + 8 * k, v = f.u64(p);
        if (v < p - 500 || v > p + 508) continue;
        uint64_t n = f.u64(p - 8); if (!n || n > 20) break;
        for (uint64_t j = 0; j < n; j++) { uint64_t b = f.u64(p + 8 * j), e = j + 1 < n ? f.u64(p + 8 * j + 8) : f.n; if (e > f.n || b >= e) throw std::runtime_error("bad file table"); container(f, b, e, out); }
        return out;
    }
    throw std::runtime_error("autoloader file table not found");
}

// LZO1X stream decoder. Returns bytes written; throws on malformed input.
static size_t lzo1x(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t i = 0, o = 0; auto die = [] { throw std::runtime_error("bad LZO data"); };
    auto next = [&]() -> uint32_t { if (i >= n) die(); return in[i++]; };
    auto lits = [&](size_t k) { if (k > n - i || k > cap - o) die(); memcpy(out + o, in + i, k); i += k; o += k; };
    auto copy = [&](size_t d, size_t k) { if (d > o || !d || k > cap - o) die(); for (; k; k--, o++) out[o] = out[o - d]; };
    auto ext = [&](size_t base) { size_t v = 0; uint32_t b; while (!(b = next())) v += 255; return v + base + b; };
    uint32_t t; int state = 0;                                    // literals copied by the previous step: 0..3, 4 = long run
    if (n && in[0] > 17) { size_t k = in[i++] - 17; lits(k); state = k < 4 ? (int)k : 4; }
    for (;;) {
        t = next(); size_t len, dist; uint32_t tail;
        if (t < 16) {
            if (state == 0) { len = t ? t + 3 : ext(18); lits(len); state = 4; continue; }
            uint32_t h = next(); tail = t & 3;
            if (state == 4) { dist = (h << 2) + (t >> 2) + 2049; len = 3; } else { dist = (h << 2) + (t >> 2) + 1; len = 2; }
        } else if (t >= 64) { uint32_t h = next(); dist = (h << 3) + ((t >> 2) & 7) + 1; len = (t >> 5) + 1; tail = t & 3; }
        else if (t >= 32) { len = (t & 31) ? (t & 31) + 2 : ext(33); uint32_t a = next(), b = next(); dist = (b << 6) + (a >> 2) + 1; tail = a & 3; }
        else {
            len = (t & 7) ? (t & 7) + 2 : ext(9); uint32_t a = next(), b = next(); dist = ((t & 8) << 11) + (b << 6) + (a >> 2); tail = a & 3;
            if (!dist) return o;
            dist += 0x4000;
        }
        copy(dist, len); lits(tail); state = (int)tail;
    }
}

static bool safeName(const std::string& s) { return !s.empty() && s != "." && s != ".." && s.find('/') == std::string::npos && s.find('\0') == std::string::npos; }

struct Rcfs {
    Bytes b; const Sink& s; std::set<uint32_t> open;
    std::string cstr(uint64_t o, size_t max) { std::string r; while (r.size() < max) { char c = (char)*b.at(o++, 1); if (!c) break; r += c; } return r; }
    void file(uint32_t mode, uint32_t off, uint32_t size) {
        if (!size) return;
        if (!(mode & 0x00800000)) { s.data(b.at(off, size), size); return; }
        uint32_t first = b.u32(off), n = first / 4; std::vector<uint8_t> buf(1 << 20); uint64_t done = 0;
        for (uint32_t k = 0; k + 1 < n; k++) {
            uint32_t x = b.u32(off + 4ull * k), y = b.u32(off + 4ull * (k + 1)); if (y < x) throw std::runtime_error("bad chunk table");
            size_t w = lzo1x(b.at((uint64_t)off + x, y - x), y - x, buf.data(), buf.size()); s.data(buf.data(), w); done += w;
        }
        if (done != size) throw std::runtime_error("decompressed size mismatch");
    }
    void dir(uint32_t off, uint32_t count, const std::string& path, int depth) {
        if (depth > 64 || !open.insert(off).second) throw std::runtime_error("directory loop");
        for (uint32_t i = 0; i < count; i++) {
            uint64_t e = off + 32ull * i; Entry n; n.mode = b.u32(e + 4); uint32_t o = b.u32(e + 12), sz = b.u32(e + 16);
            std::string name = cstr(b.u32(e + 8), 512); n.mtime = b.u32(e + 20); n.uid = b.u32(e + 24); n.gid = b.u32(e + 28); n.size = sz;
            bool root = !depth && (name.empty() || name == ".");
            if (!root && !safeName(name)) continue;
            n.path = root ? path : path + "/" + name;
            uint32_t t = n.mode & 0xF000;
            if (t == 0xA000) { n.link = cstr(o, 1024); if (n.link.size() > sz) n.link.resize(sz); };
            if (t == 0x4000) { if (!root) { s.open(n); s.close(); } if (sz) dir(o, sz / 32, n.path, depth + 1); continue; }
            if (s.open(n) && t == 0x8000) file(n.mode, o, sz);
            s.close();
        }
        open.erase(off);
    }
};
void walkRcfs(Bytes b, const Sink& s) { Rcfs r{b, s, {}}; r.dir(b.u32(0x1038), 1, "", 0); }

struct Qnx6 {
    Bytes b; const Sink& s; uint32_t bs = 0; uint64_t data = 0; bool compact = false; uint32_t delta = 0, inodes = 0;
    struct Tree { uint64_t size; uint32_t ptr[16]; uint8_t levels; };
    std::vector<uint32_t> inodeMap, lfnMap; std::set<uint32_t> open;
    Tree tree(uint64_t o, uint64_t ptrs, uint64_t lv) { Tree t; t.size = b.u64(o); for (int i = 0; i < 16; i++) t.ptr[i] = b.u32(ptrs + 4 * i); t.levels = *b.at(lv, 1); return t; }
    const uint8_t* blk(uint32_t n) { if (n < delta) throw std::runtime_error("block below data area"); n -= delta; return b.at(data + (uint64_t)n * bs, bs); }
    void collect(uint32_t p, int lv, uint64_t& left, std::vector<uint32_t>& out) {
        if (!left) return;
        if (!lv) { out.push_back(p); left--; return; }
        uint64_t span = 1; for (int i = 0; i < lv; i++) span *= bs / 4;
        if (p == ~0u) { uint64_t k = std::min(left, span); out.insert(out.end(), k, ~0u); left -= k; return; }
        Bytes x{blk(p), bs}; for (uint32_t i = 0; i < bs / 4 && left; i++) collect(x.u32(4ull * i), lv - 1, left, out);
    }
    std::vector<uint32_t> blocks(const Tree& t) {
        if (t.levels > 4 || t.size > (64ull << 30)) throw std::runtime_error("bad inode");
        std::vector<uint32_t> v; uint64_t left = (t.size + bs - 1) / bs;
        for (int i = 0; i < 16 && left; i++) collect(t.ptr[i], t.levels, left, v);
        return v;
    }
    Bytes inode(uint32_t n) {
        if (!n) throw std::runtime_error("inode 0");
        if (compact) { if (n > inodes) throw std::runtime_error("inode out of range"); return b.sub(data + (n - 1) * 128ull, 128); }
        uint64_t o = (n - 1) * 128ull, k = o / bs; if (k >= inodeMap.size() || inodeMap[k] == ~0u) throw std::runtime_error("inode out of range"); return {blk(inodeMap[k]) + o % bs, 128}; }
    void contents(Bytes in, const std::function<void(const uint8_t*, size_t)>& f) {
        Tree t; t.size = in.u64(0); for (int i = 0; i < 16; i++) t.ptr[i] = in.u32(36 + 4 * i); t.levels = *in.at(100, 1);
        static const std::vector<uint8_t> zero(65536); uint64_t left = t.size;
        for (uint32_t p : blocks(t)) { size_t k = std::min<uint64_t>(left, bs); f(p == ~0u ? zero.data() : blk(p), k); left -= k; }
    }
    void dir(uint32_t ino, const std::string& path, int depth) {
        if (depth > 64 || !open.insert(ino).second) throw std::runtime_error("directory loop");
        std::vector<uint8_t> d; contents(inode(ino), [&](const uint8_t* p, size_t n) { d.insert(d.end(), p, p + n); });
        Bytes x{d.data(), d.size()};
        for (uint64_t o = 0; o + 32 <= d.size(); o += 32) {
            uint32_t child = x.u32(o); if (!child) continue;
            uint8_t len = d[o + 4]; std::string name;
            if (len == 0xff) { uint32_t k = x.u32(o + 8); if (k >= lfnMap.size() || lfnMap[k] == ~0u) continue; Bytes l{blk(lfnMap[k]), bs}; uint16_t m = l.u16(0); name.assign((const char*)l.at(2, m), m); }
            else name.assign((const char*)x.at(o + 5, std::min<int>(len, 27)), std::min<int>(len, 27));
            if (!safeName(name)) continue;
            Bytes in = inode(child); Entry n; n.path = path + "/" + name; n.size = in.u64(0); n.uid = in.u32(8); n.gid = in.u32(12); n.mtime = in.u32(20); n.mode = in.u16(32);
            uint32_t t = n.mode & 0xF000;
            if (t == 0xA000) contents(in, [&](const uint8_t* p, size_t k) { n.link.append((const char*)p, k); });
            if (t == 0x4000) { s.open(n); s.close(); dir(child, n.path, depth + 1); continue; }
            if (s.open(n) && t == 0x8000) contents(in, s.data);
            s.close();
        }
        open.erase(ino);
    }
};
void walkQnx6(Bytes b, const Sink& s) {
    Qnx6 q{b, s}; uint64_t sb = 0x2000;
    uint32_t magic = b.u32(sb); q.compact = magic == 0x97e6eedd;   // factory images: inodes stored in one run at the front
    if (magic != 0x68191122 && !q.compact) throw std::runtime_error("QNX6 superblock not found");
    q.bs = b.u32(sb + 48); if (q.bs < 512 || q.bs > 65536 || (q.bs & (q.bs - 1))) throw std::runtime_error("bad block size");
    q.data = sb + 0x1000; q.inodes = b.u32(sb + 52);
    if (q.compact) {
        // Block numbers still count the space left out of the image. The root directory reveals how much:
        // its first entry is "." and refers to inode 1.
        uint32_t root = q.inode(1).u32(36); uint64_t limit = (b.n - q.data) / q.bs; bool ok = false;
        for (uint64_t k = 0; k < limit && k <= root; k++) {
            const uint8_t* d = b.at(q.data + k * q.bs, 64);
            static const uint8_t dot[6] = {1, 0, 0, 0, 1, '.'}, dotdot[7] = {1, 0, 0, 0, 2, '.', '.'};
            if (!memcmp(d, dot, 6) && !memcmp(d + 32, dotdot, 7)) { q.delta = root - (uint32_t)k; ok = true; break; }
        }
        if (!ok) throw std::runtime_error("root directory not found");
    } else q.inodeMap = q.blocks(q.tree(sb + 72, sb + 80, sb + 144));
    q.lfnMap = q.blocks(q.tree(sb + 232, sb + 240, sb + 304));
    q.dir(1, "", 0);
}

void walkIfs(Bytes b, const Sink& s) {
    uint64_t h = 0; bool found = false;
    for (; h + 256 < b.n; h += 4) if (b.u32(h) == 0x00ff7eeb && b.u16(h + 10) == 0x28 && b.u16(h + 8) >= 0x40) { found = true; break; }
    if (!found) throw std::runtime_error("startup header not found");
    uint8_t flags = *b.at(h + 6, 1); uint32_t startup = b.u32(h + 32), image = b.u32(h + 44);
    if (image > (256u << 20)) throw std::runtime_error("bad boot image size");
    std::vector<uint8_t> raw; uint64_t o = h + startup;
    if ((flags & 0x1c) == 0) { auto q = b.at(o, image); raw.assign(q, q + image); }
    else if ((flags & 0x1c) == 0x08) {                             // LZO blocks, each after a big-endian length
        std::vector<uint8_t> buf(1 << 20);
        while (raw.size() < image) { uint32_t n = *b.at(o, 1) << 8 | *b.at(o + 1, 1); o += 2; if (!n) break; size_t w = lzo1x(b.at(o, n), n, buf.data(), buf.size()); raw.insert(raw.end(), buf.data(), buf.data() + w); o += n; }
    } else throw std::runtime_error("unsupported boot image compression");
    Bytes r{raw.data(), raw.size()};
    if (memcmp(r.at(0, 7), "imagefs", 7)) throw std::runtime_error("imagefs header not found");
    uint64_t end = r.u32(12);
    for (uint64_t d = r.u32(16); d + 24 <= end;) {
        uint32_t sz = r.u16(d); if (sz < 24) break;
        Entry e; e.mode = r.u32(d + 8); e.gid = r.u32(d + 12); e.uid = r.u32(d + 16); e.mtime = r.u32(d + 20); e.size = 0;
        uint32_t t = e.mode & 0xF000; auto text = [&](uint32_t at) { std::string v; for (uint32_t i = at; i < sz; i++) { char c = (char)*r.at(d + i, 1); if (!c) break; v += c; } return v; };
        std::string name;
        if (t == 0x8000) { name = text(32); e.size = r.u32(d + 28); }
        else if (t == 0xA000) { uint32_t so = r.u16(d + 24); name = text(28); e.link = text(28 + so); }
        else name = text(24);
        bool ok = !name.empty() && name[0] != '/'; for (size_t i = 0; ok && i < name.size();) { size_t j = std::min(name.find('/', i), name.size()); ok = safeName(name.substr(i, j - i)); i = j + 1; }
        if (ok) { e.path = "/" + name; if (s.open(e) && t == 0x8000 && e.size) s.data(r.at(r.u32(d + 24), e.size), e.size); s.close(); }
        d += sz;
    }
}
}
