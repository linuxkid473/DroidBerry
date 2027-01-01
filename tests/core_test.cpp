#include "../native/src/cpu.h"
#include "../native/src/elf.h"
#include <fcntl.h>
#include <chrono>
#include <cstdio>
#include <map>
int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    Space s; int fd = open(argv[1], O_RDONLY); Image im = loadElf(s, fd, "core", 0x10000000);
    if (!im) { printf("FAIL load %s\n", im.error.c_str()); return 1; }
    u32 st = s.map(0x7F000000, 0x40000, P_READ | P_WRITE, true, "stack"); s.wr<u32>(st, 0);
    std::map<u32, u32> got; auto t0 = std::chrono::steady_clock::now(); int bad = 0;
    std::map<u32, u32> want{{1, 0x1234}, {2, 16}, {3, 0xCAFE0000}, {4, 2000}, {5, 20}, {6, 50}, {7, 2178309}};
    u32 h = 2166136261u; auto n0 = std::chrono::steady_clock::now(); for (u32 i = 0; i < 100000000u; i++) h = (h ^ (i & 255)) * 16777619u;
    volatile u32 keep = h; double native = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - n0).count(); want[8] = keep;
    Cpu c(s, 0, [&](Cpu& c, u32 imm) {
        auto now = std::chrono::steady_clock::now();
        if (imm == 1) { got[c.r(0)] = c.r(1); printf("  test %u = %u (%.1f ms)\n", c.r(0), c.r(1), std::chrono::duration<double, std::milli>(now - t0).count()); t0 = now; }
        else c.stop();
    });
    c.r(13) = st + 0x3FF00; c.setTls(0xCAFE0000); c.jump(im.entry); t0 = std::chrono::steady_clock::now();
    Fault f = c.run();
    for (auto& [k, v] : want) if (got[k] != v) { printf("FAIL test %u: got %u want %u\n", k, got[k], v); bad++; }
    if (f.kind != Fault::Memory || f.addr != 0x10 || !f.write) { printf("FAIL fault kind=%d addr=%x\n%s\n", f.kind, f.addr, c.dump().c_str()); bad++; } else printf("  fault caught at %s\n", s.describe(f.pc).c_str());
    printf("native loop %.1f ms\n%s\n", native, bad ? "FAILED" : "ALL PASSED"); return bad;
}
