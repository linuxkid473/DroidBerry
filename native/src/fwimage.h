// Reads BlackBerry 10 firmware: autoloader / .signed container, RCFS (core OS) and QNX6 (user) filesystems.
// Every offset comes from an untrusted file, so all access goes through Bytes::at.
#pragma once
#include <cstdint>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>
namespace fw {
struct Bytes {
    const uint8_t* p = nullptr; uint64_t n = 0;
    const uint8_t* at(uint64_t o, uint64_t len) const { if (o > n || len > n - o) throw std::runtime_error("image truncated"); return p + o; }
    Bytes sub(uint64_t o, uint64_t len) const { return {at(o, len), len}; }
    uint16_t u16(uint64_t o) const { auto q = at(o, 2); return (uint16_t)(q[0] | q[1] << 8); }
    uint32_t u32(uint64_t o) const { auto q = at(o, 4); return q[0] | q[1] << 8 | q[2] << 16 | (uint32_t)q[3] << 24; }
    uint64_t u64(uint64_t o) const { return u32(o) | (uint64_t)u32(o + 4) << 32; }
};
enum class Kind { Unknown, Rcfs, Qnx6, Ifs };
struct Partition { Kind kind; int type; uint64_t offset, size; };
std::vector<Partition> partitions(Bytes file);
struct Entry { std::string path; uint32_t mode, uid, gid, mtime; uint64_t size; std::string link; };
// emit receives file contents in order; open is called first for every entry and returns false to skip data.
struct Sink { std::function<bool(const Entry&)> open; std::function<void(const uint8_t*, size_t)> data; std::function<void()> close; };
void walkRcfs(Bytes part, const Sink& s);
void walkQnx6(Bytes part, const Sink& s);
void walkIfs(Bytes part, const Sink& s);   // boot image: libc, loader, kernel and the boot script
}
