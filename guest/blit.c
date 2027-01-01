// Blitter plug-in for /sbin/screen (blit-config = gpu): copies and fills run on the phone's GPU.
#include "bb.h"
typedef struct { void *r0, *r1; Image* im; s32 w; u32 id; } Handle;
static int ctx_init(void** c) { static int one; *c = &one; return 0; }
static void ctx_fini(void* c) {}
static Handle* wrap(void* c, Image* im) { Handle* h = calloc(1, sizeof *h); if (h) { h->r0 = h; h->im = im; h->w = im->w; h->id = (u32)(im->paddr >> 12) - 0x10000; } return h; }
static void unwrap(void* c, Handle* h) { free(h); }
static int fill(void* c, Handle* d, const s32* rect, u32 color, u8 alpha) { host(0x107, d->id, (u32)rect, color, alpha); return 0; }
static int blit(void* c, Handle* s, Handle* d, const s32* b) { host(0x106, s->id, d->id, (u32)b, 0); return 0; }
static void flush(void* c) {}
static void finish(void* c) { host(0x108, 0, 0, 0, 0); }
static int prefx(void* c) { return 0; }
API void win_blit_module_getfuncs(void** f) { f[3] = ctx_init; f[4] = ctx_fini; f[5] = wrap; f[6] = unwrap; f[7] = fill; f[8] = blit; f[9] = flush; f[10] = finish; f[11] = prefx; }
