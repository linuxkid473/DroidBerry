// A QNX process address space: a 4 GiB window of host memory. guest address = host - base.
#pragma once
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
using u8 = uint8_t; using u16 = uint16_t; using u32 = uint32_t; using u64 = uint64_t;
using s8 = int8_t; using s16 = int16_t; using s32 = int32_t; using s64 = int64_t;

constexpr u32 kPage = 0x1000;
inline u32 pageUp(u32 v) { return (v + kPage - 1) & ~(kPage - 1); }
inline u32 pageDown(u32 v) { return v & ~(kPage - 1); }

enum Prot : u32 { P_READ = 0x100, P_WRITE = 0x200, P_EXEC = 0x400 };  // QNX PROT_* values

class Space {
public:
    Space(); ~Space();
    Space(const Space&) = delete; Space& operator=(const Space&) = delete;
    u8* base() const { return base_; }
    template <class T = void> T* host(u32 a) const { return reinterpret_cast<T*>(base_ + a); }
    template <class T> T rd(u32 a) const { T v; memcpy(&v, base_ + a, sizeof v); return v; }
    template <class T> void wr(u32 a, T v) { memcpy(base_ + a, &v, sizeof v); }

    // True when [a, a+len) is mapped with every bit of `prot`. Used to validate guest pointers
    // before the kernel touches them, so a bad pointer is EFAULT and not a host crash.
    bool check(u32 a, u64 len, u32 prot) const;
    std::string str(u32 a, u32 max = 4096) const;

    // hint==0 lets the space choose. Returns 0 on failure. fixed replaces what is there.
    u32 map(u32 hint, u32 len, u32 prot, bool fixed, const char* tag);
    // Maps fd (memfd or file). shared mappings are visible to every space mapping the same fd.
    // Copies when the host page size makes a direct mapping impossible (16 KiB kernels).
    u32 mapFd(u32 hint, u32 len, u32 prot, bool fixed, bool shared, int fd, u64 off, const char* tag);
    bool unmap(u32 a, u32 len);
    bool protect(u32 a, u32 len, u32 prot);
    struct Region { u32 end; u32 prot; std::string tag; std::shared_ptr<int> fd; u64 off = 0, ino = 0; };   // fd set for shared mappings
    std::map<u32, Region> regions() const { std::lock_guard<std::mutex> l(mu_); return r_; }
    std::string describe(u32 a) const;
    // Identifies the memory behind an address: the same for every process that shares it.
    std::pair<u64, u64> key(u32 a) const;
    std::shared_ptr<void> code;      // the translated program, shared by its threads (see cpu.cpp)
    void clone(const Space& from);   // fork: private memory is copied, shared memory stays shared
    bool ok() const { return base_ != nullptr; }      // false when the phone had no address range left, and after release()
    void release();                  // the program has ended: gives everything back, on another thread since it takes a while
private:
    u32 pick(u32 hint, u32 len, bool fixed);
    void carve(u32 a, u32 end);
    void apply(u32 a, u32 end);
    u8* base_ = nullptr; void* raw_ = nullptr;
    mutable std::mutex mu_;
    std::map<u32, Region> r_;
};
