#include "elf.h"
#include <elf.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
Image loadElf(Space& s, int fd, const std::string& name, u32 hint) {
    Image im; struct stat st{}; Elf32_Ehdr h{};
    auto fail = [&](const char* e) { im.error = name + ": " + e; return im; };
    if (fstat(fd, &st) || pread(fd, &h, sizeof h, 0) != sizeof h || memcmp(h.e_ident, ELFMAG, 4)) return fail("not an ELF file");
    if (h.e_ident[EI_CLASS] != ELFCLASS32 || h.e_ident[EI_DATA] != ELFDATA2LSB || h.e_machine != EM_ARM) return fail("not little-endian 32-bit ARM");
    if (h.e_type != ET_EXEC && h.e_type != ET_DYN) return fail("not executable");
    if (h.e_phentsize != sizeof(Elf32_Phdr) || !h.e_phnum || h.e_phnum > 64) return fail("bad program headers");
    std::vector<Elf32_Phdr> ph(h.e_phnum);
    ssize_t want = (ssize_t)(ph.size() * sizeof ph[0]);
    if (pread(fd, ph.data(), want, h.e_phoff) != want) return fail("truncated program headers");
    u64 lo = ~0ull, hi = 0;
    for (auto& p : ph) {
        if ((u64)p.p_offset + p.p_filesz > (u64)st.st_size && (p.p_type == PT_LOAD || p.p_type == PT_INTERP)) return fail("segment past end of file");
        if (p.p_type == PT_LOAD) {
            if (p.p_filesz > p.p_memsz || (u64)p.p_vaddr + p.p_memsz > 0xF0000000ull) return fail("bad segment size");
            lo = std::min<u64>(lo, pageDown(p.p_vaddr)); hi = std::max<u64>(hi, pageUp(p.p_vaddr + p.p_memsz));
        } else if (p.p_type == PT_INTERP && p.p_filesz && p.p_filesz < 256) {
            im.interp.resize(p.p_filesz); if (pread(fd, im.interp.data(), p.p_filesz, p.p_offset) < 0) return fail("read error");
            im.interp = im.interp.c_str();
        }
    }
    if (lo >= hi) return fail("nothing to load");
    bool fixed = h.e_type == ET_EXEC;
    u32 at = s.map(fixed ? (u32)lo : hint, (u32)(hi - lo), P_READ | P_WRITE, fixed, name.c_str());
    if (!at) return fail("no address space");
    im.base = at - (u32)lo; im.lo = at; im.hi = at + (u32)(hi - lo); im.entry = im.base + h.e_entry; im.phnum = h.e_phnum;
    for (auto& p : ph) {
        if (p.p_type != PT_LOAD) continue;
        for (u32 d = 0; d < p.p_filesz;) {
            ssize_t n = pread(fd, s.host(im.base + p.p_vaddr + d), p.p_filesz - d, p.p_offset + d);
            if (n <= 0) return fail("read error"); d += (u32)n;
        }
        if (h.e_phoff >= p.p_offset && h.e_phoff + want <= p.p_offset + p.p_filesz) im.phdr = im.base + p.p_vaddr + (h.e_phoff - p.p_offset);
    }
    for (auto& p : ph) if (p.p_type == PT_LOAD) {
        u32 pr = ((p.p_flags & PF_R) ? P_READ : 0) | ((p.p_flags & PF_W) ? P_WRITE : 0) | ((p.p_flags & PF_X) ? P_EXEC : 0);
        s.protect(pageDown(im.base + p.p_vaddr), pageUp(p.p_vaddr + p.p_memsz) - pageDown(p.p_vaddr), pr);
    }
    return im;
}
