// Display driver for BB10's window server (/sbin/screen): the panel is a layer list handed to the phone's GPU.
#include "bb.h"
#define PIPES 4
typedef struct { u32 buf; s32 sx, sy, sw, sh, dx, dy, dw, dh; u32 alpha, transp, rot, flip, mirror, source, pipeline; } Layer;
typedef struct { Image* im; } Source;
static Layer pend[PIPES], live[PIPES]; static struct { u32 type, pipeline, source; } ev; static s32 info[5]; static int power = 0x7683; static float gammaV = 1.0f; static s32 bg[3];
enum { DEV = 0x10, PORT = 0x20, MODE = 0x30, PIPE = 0x40, EVT = 0x50 };
static Layer* pl(u32 p) { return p > PIPE && p <= PIPE + PIPES ? &pend[p - PIPE - 1] : &pend[0]; }
static const char* const exts = "WFD_QNX_egl_images WFD_QNX_vsync WFD_QNX_port_mode_info";
static void setup(void) { if (!info[0]) { host(0x105, (u32)info, 0, 0, 0); for (int i = 0; i < PIPES; i++) { pend[i].alpha = 255; pend[i].pipeline = i + 1; } } }
API int wfdGetStrings(u32 d, int name, const char** s, int n) { static const char* v; v = name == 0x7500 ? "BB10 runtime" : name == 0x7501 ? "GPU compositor" : name == 0x7502 ? "1.0" : name == 0x7503 ? exts : 0; if (!v) return 0; if (s && n > 0) s[0] = v; return 1; }
API int wfdIsExtensionSupported(u32 d, const char* s) { return !strcmp(s, "WFD_QNX_egl_images") || !strcmp(s, "WFD_QNX_vsync") || !strcmp(s, "WFD_QNX_port_mode_info"); }
API int wfdGetError(u32 d) { return 0; }
API int wfdEnumerateDevices(s32* ids, int n, const s32* f) { if (ids && n > 0) ids[0] = 1; return 1; }
API u32 wfdCreateDevice(int id, const s32* at) { setup(); return DEV; }
API int wfdDestroyDevice(u32 d) { return 0; }
API void wfdDeviceCommit(u32 d, int type, u32 h) {
    Layer out[PIPES]; int n = 0; if (type == 0x7552 && h > PIPE && h <= PIPE + PIPES) live[h - PIPE - 1] = pend[h - PIPE - 1]; else memcpy(live, pend, sizeof live);
    for (int i = 0; i < PIPES; i++) if (live[i].buf && power == 0x7683) out[n++] = live[i];
    host(0x102, (u32)out, n, 0, 0);
}
API int wfdGetDeviceAttribi(u32 d, int a) { return a == 0x7560 ? 1 : 0; }
API void wfdSetDeviceAttribi(u32 d, int a, int v) {}
API u32 wfdCreateEvent(u32 d, const s32* a) { return EVT; }
API void wfdDestroyEvent(u32 d, u32 e) {}
API int wfdGetEventAttribi(u32 d, u32 e, int a) { return a == 0x75C1 ? ev.type : a == 0x75C5 ? ev.pipeline : a == 0x75C6 ? ev.source : a == 0x75C0 ? 32 : a == 0x75C2 || a == 0x75C4 ? 1 : a == 0x75C3 ? 1 : 0; }
API void wfdDeviceEventAsync(u32 d, u32 e, void* a, void* b) {}
API int wfdDeviceEventWait(u32 d, u32 e, u64 timeout) { if (host(0x103, (u32)&ev, 0, (u32)timeout, (u32)(timeout >> 32))) return ev.type; ev.type = 0x7581; return ev.type; }
API void wfdDeviceEventFilter(u32 d, u32 e, const s32* f) {}
API int wfdEnumeratePorts(u32 d, s32* ids, int n, const s32* f) { if (ids && n > 0) ids[0] = 1; return 1; }
API u32 wfdCreatePort(u32 d, int id, const s32* a) { setup(); return PORT; }
API void wfdDestroyPort(u32 d, u32 p) {}
API int wfdGetPortModes(u32 d, u32 p, u32* m, int n) { if (m && n > 0) m[0] = MODE; return 1; }
API int wfdGetPortModeAttribi(u32 d, u32 p, u32 m, int a) { switch (a) { case 0x7600: return info[0]; case 0x7601: return info[1]; case 0x7602: return info[4]; case 0x7604: return 0x76D0; case 0x7607: return 1; } return 0; }
API float wfdGetPortModeAttribf(u32 d, u32 p, u32 m, int a) { return a == 0x7602 ? (float)info[4] : a == 0x7606 ? (float)info[0] / (float)info[1] : 0; }
API void wfdSetPortMode(u32 d, u32 p, u32 m) {}
API u32 wfdGetCurrentPortMode(u32 d, u32 p) { return MODE; }
API int wfdGetPortAttribi(u32 d, u32 p, int a) { switch (a) { case 0x7620: return 1; case 0x7621: return 0x7660; case 0x7623: return 1; case 0x7626: return 1; case 0x762B: return power; case 0x762E: return 0x7690; case 0x7632: return PIPES; } return 0; }
API float wfdGetPortAttribf(u32 d, u32 p, int a) { return a == 0x762D ? gammaV : 0; }
API void wfdGetPortAttribiv(u32 d, u32 p, int a, int n, s32* v) { if (a == 0x7624 && n >= 2) { v[0] = info[0]; v[1] = info[1]; } else if (a == 0x7633) for (int i = 0; i < n; i++) v[i] = i < PIPES ? i + 1 : 0; else if (a == 0x7627) for (int i = 0; i < n && i < 3; i++) v[i] = bg[i]; else for (int i = 0; i < n; i++) v[i] = 0; }
API void wfdGetPortAttribfv(u32 d, u32 p, int a, int n, float* v) { for (int i = 0; i < n; i++) v[i] = 0; if (a == 0x7625 && n >= 2) { v[0] = info[2]; v[1] = info[3]; } if (a == 0x762C && n >= 2) { v[0] = 1; v[1] = 1; } if (a == 0x7627 && n >= 3) for (int i = 0; i < 3; i++) v[i] = bg[i] / 255.0f; }
API void wfdSetPortAttribi(u32 d, u32 p, int a, int v) { if (a == 0x762B) power = v; }
API void wfdSetPortAttribf(u32 d, u32 p, int a, float v) { if (a == 0x762D) gammaV = v; }
API void wfdSetPortAttribiv(u32 d, u32 p, int a, int n, const s32* v) { if (a == 0x7627) for (int i = 0; i < n && i < 3; i++) bg[i] = v[i]; }
API void wfdSetPortAttribfv(u32 d, u32 p, int a, int n, const float* v) {}
API int wfdGetDisplayDataFormats(u32 d, u32 p, s32* f, int n) { return 0; }
API int wfdGetDisplayData(u32 d, u32 p, int f, u8* b, int n) { return 0; }
API int wfdEnumeratePipelines(u32 d, s32* ids, int n, const s32* f) { if (ids) for (int i = 0; i < n && i < PIPES; i++) ids[i] = i + 1; return PIPES; }
API u32 wfdCreatePipeline(u32 d, int id, const s32* a) { setup(); return id >= 1 && id <= PIPES ? PIPE + id : 0; }
API void wfdDestroyPipeline(u32 d, u32 p) {}
API u32 wfdCreateSourceFromImage(u32 d, u32 p, Image* im, const s32* a) { Source* s = calloc(1, sizeof *s); if (s) s->im = im; return (u32)s; }
API u32 wfdCreateSourceFromStream(u32 d, u32 p, u32 s, const s32* a) { return 0; }
API void wfdDestroySource(u32 d, u32 s) { free((void*)s); }
API u32 wfdCreateMaskFromImage(u32 d, u32 p, Image* i, const s32* a) { return 0; }
API u32 wfdCreateMaskFromStream(u32 d, u32 p, u32 s, const s32* a) { return 0; }
API void wfdDestroyMask(u32 d, u32 m) {}
API void wfdBindSourceToPipeline(u32 d, u32 p, u32 s, int tr, const s32* r) { Layer* y = pl(p); y->source = s; y->buf = s ? (u32)(((Source*)s)->im->paddr >> 12) - 0x10000 : 0; }
API void wfdBindMaskToPipeline(u32 d, u32 p, u32 m, int tr) {}
API void wfdBindPipelineToPort(u32 d, u32 port, u32 p) {}
API int wfdGetPipelineLayerOrder(u32 d, u32 port, u32 p) { return p - PIPE; }
API int wfdGetPipelineAttribi(u32 d, u32 p, int a) { Layer* y = pl(p); switch (a) { case 0x7720: return p - PIPE; case 0x7721: return 1; case 0x7722: return p - PIPE; case 0x7729: return 0x76D0; case 0x772A: return y->rot; case 0x7727: return y->flip; case 0x7728: return y->mirror; case 0x772C: return 0x7761; case 0x772E: return y->transp; case 0x772F: return y->alpha; } return 0; }
API float wfdGetPipelineAttribf(u32 d, u32 p, int a) { return a == 0x772F ? pl(p)->alpha / 255.0f : 0; }
API void wfdGetPipelineAttribiv(u32 d, u32 p, int a, int n, s32* v) { Layer* y = pl(p); for (int i = 0; i < n; i++) v[i] = 0; if (a == 0x7725 && n >= 2) v[0] = v[1] = 4096; if (a == 0x7726 && n >= 4) memcpy(v, &y->sx, 16); if (a == 0x772D && n >= 4) memcpy(v, &y->dx, 16); }
API void wfdGetPipelineAttribfv(u32 d, u32 p, int a, int n, float* v) { for (int i = 0; i < n; i++) v[i] = 0; if (a == 0x772B && n >= 2) { v[0] = 0.05f; v[1] = 20.0f; } }
API void wfdSetPipelineAttribi(u32 d, u32 p, int a, int v) { Layer* y = pl(p); if (a == 0x7727) y->flip = v; else if (a == 0x7728) y->mirror = v; else if (a == 0x772A) y->rot = v; else if (a == 0x772E) y->transp = v; else if (a == 0x772F) y->alpha = v; }
API void wfdSetPipelineAttribf(u32 d, u32 p, int a, float v) { if (a == 0x772F) pl(p)->alpha = (u32)(v * 255.0f); }
API void wfdSetPipelineAttribiv(u32 d, u32 p, int a, int n, const s32* v) { Layer* y = pl(p); if (n >= 4 && a == 0x7726) memcpy(&y->sx, v, 16); if (n >= 4 && a == 0x772D) memcpy(&y->dx, v, 16); }
API void wfdSetPipelineAttribfv(u32 d, u32 p, int a, int n, const float* v) { Layer* y = pl(p); s32* o = a == 0x7726 ? &y->sx : a == 0x772D ? &y->dx : 0; if (o) for (int i = 0; i < 4 && i < n; i++) o[i] = (s32)v[i]; }
API int wfdGetPipelineTransparency(u32 d, u32 p, u32* v, int n) { static const u32 t[4] = {0, 2, 4, 6}; if (v) for (int i = 0; i < n && i < 4; i++) v[i] = t[i]; return 4; }
API void wfdSetPipelineTSColor(u32 d, u32 p, int f, int n, const void* c) {}
API int wfdWaitForVSyncQNX(u32 d, u32 p) { host(0x104, 0, 0, 0, 0); return 0; }
API u32 wfdCreateDestinationFromImageQNX(u32 d, u32 p, Image* i, const s32* a) { return 0; }
API u32 wfdCreateDestinationFromStreamQNX(u32 d, u32 p, u32 s, const s32* a) { return 0; }
API void wfdDestroyDestinationQNX(u32 d, u32 x) {}
API void wfdBindDestinationToPortQNX(u32 d, u32 p, u32 x, int t, const s32* r) {}
API int wfdDestroyWFDEGLImagesQNX(u32 d, int n, Image** im) { for (int i = 0; i < n; i++) if (im[i]) { host(0x101, (u32)(im[i]->paddr >> 12) - 0x10000, 0, 0, 0); if (im[i]->vaddr) munmap(im[i]->vaddr, im[i]->size); if (im[i]->fd >= 0) close(im[i]->fd); free(im[i]); im[i] = 0; } return 0; }
API int wfdCreateWFDEGLImagesQNX(u32 d, int w, int h, int fmt, int usage, int n, Image** out) {
    static u32 serial; int bpp = fmt == 8 || fmt == 9 ? 4 : fmt == 7 ? 3 : fmt == 1 ? 1 : fmt >= 10 && fmt <= 13 ? 1 : 2; if (w <= 0 || h <= 0) return 0x7511;
    for (int i = 0; i < n; i++) {
        Image* m = calloc(1, sizeof *m); char nm[40]; if (!m) return 0x7510; int st = (w * bpp + 63) & ~63, sz = st * h; m->planar[0] = 0;
        if (fmt == 12) { m->planar[1] = m->planar[2] = sz; sz += st * ((h + 1) / 2); } else if (fmt == 11 || fmt == 13) { int c = st / 2 * ((h + 1) / 2); m->planar[1] = sz + c; m->planar[2] = sz; sz += 2 * c; } sz = (sz + 4095) & ~4095;
        snprintf(nm, sizeof nm, "/gpubuf-%d-%u", getpid(), __atomic_add_fetch(&serial, 1, __ATOMIC_RELAXED)); int fd = shm_open(nm, 0x502 /* O_RDWR|O_CREAT|O_EXCL */, 0600); if (fd < 0) { free(m); LOG("gpu driver: shm_open failed"); return 0x7510; } shm_unlink(nm);
        if (ftruncate(fd, sz) || (m->vaddr = mmap(0, sz, 0x300, 1, fd, 0)) == (u8*)-1) { close(fd); free(m); LOG("gpu driver: cannot map a buffer"); return 0x7510; }
        m->w = w; m->h = h; m->format = fmt; m->usage = usage; m->fd = fd; m->size = sz; m->stride = m->stride2 = st; m->flags = 0; m->egl = m; u32 id = host(0x100, (u32)m, 0, 0, 0); if (!id) return 0x7510; m->paddr = (u64)(id + 0x10000) << 12; out[i] = m;
    }
    return 0;
}
