#pragma once
#include "space.h"
// Maps a 32-bit ARM ELF the way procnto does: segments only, relocation is left to the guest's own loader.
struct Image { u32 base = 0, entry = 0, phdr = 0, phnum = 0, lo = 0, hi = 0; std::string interp; std::string error; explicit operator bool() const { return error.empty(); } };
Image loadElf(Space& s, int fd, const std::string& name, u32 hint);
