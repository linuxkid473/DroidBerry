// EGL for BB10 programs: window and pixmap surfaces draw into the window server's buffers through the phone's GLES driver.
#include "bb.h"
extern int* __get_errno_ptr(void);
typedef struct Cfg { int fmt, r, g, b, a, depth, stencil, samples; } Cfg;
static const Cfg cfgs[] = {{8, 8, 8, 8, 8, 0, 0, 0}, {8, 8, 8, 8, 8, 24, 8, 0}, {9, 8, 8, 8, 0, 0, 0, 0}, {9, 8, 8, 8, 0, 24, 8, 0}, {6, 5, 6, 5, 0, 0, 0, 0}, {6, 5, 6, 5, 0, 24, 8, 0}, {8, 8, 8, 8, 8, 24, 8, 4}, {9, 8, 8, 8, 0, 24, 8, 4}, {6, 5, 6, 5, 0, 24, 8, 4}};
#define NCFG ((int)(sizeof cfgs / sizeof *cfgs))
typedef struct Surface { u32 id; int kind; /* 0 pbuffer 1 window 2 pixmap */ void* native; const Cfg* cfg; int w, h; void* buf; int interval, preserved; } Surface;
typedef struct Context { u32 id; const Cfg* cfg; int version; } Context;
typedef struct Tls { Context* c; Surface* s; int err, api; } Tls;
static u32 key; static int keyInit; static int mu[2] = {0, 0x80000000 - 0x7fffffff - 1};
static struct { int (*wiv)(void*, int, int*); int (*wset)(void*, int, const int*); int (*wpv)(void*, int, void**); int (*wcreate)(void*, int); int (*wpost)(void*, void*, int, const int*, int); int (*piv)(void*, int, int*); int (*ppv)(void*, int, void**); int (*bpv)(void*, int, void**); int (*biv)(void*, int, int*); } sc;
static Tls* tls(void) { static Tls none; if (!keyInit) { if (!__atomic_exchange_n(&keyInit, 1, __ATOMIC_ACQ_REL)) { pthread_key_create(&key, free); __atomic_store_n(&keyInit, 2, __ATOMIC_RELEASE); } } while (__atomic_load_n(&keyInit, __ATOMIC_ACQUIRE) != 2) usleep(100); Tls* t = pthread_getspecific(key); if (!t) { t = calloc(1, sizeof *t); if (!t) return &none; t->err = 0x3000; t->api = 0x30A0; pthread_setspecific(key, t); } return t; }
static u32 fail(int e) { tls()->err = e; return 0; } static u32 good(u32 v) { tls()->err = 0x3000; return v; }
static int screenLib(void) {
    if (sc.wpost) return 1; void* h = dlopen("libscreen.so.1", 1); if (!h) { LOG("egl: no libscreen"); return 0; }
    sc.wiv = dlsym(h, "screen_get_window_property_iv"); sc.wset = dlsym(h, "screen_set_window_property_iv"); sc.wpv = dlsym(h, "screen_get_window_property_pv"); sc.wcreate = dlsym(h, "screen_create_window_buffers"); sc.piv = dlsym(h, "screen_get_pixmap_property_iv"); sc.ppv = dlsym(h, "screen_get_pixmap_property_pv"); sc.bpv = dlsym(h, "screen_get_buffer_property_pv"); sc.biv = dlsym(h, "screen_get_buffer_property_iv"); sc.wpost = dlsym(h, "screen_post_window"); return sc.wpost != 0;
}
static u32 bufId(void* buf) { Image* m = 0; if (!buf || sc.bpv(buf, 113, (void**)&m) || !m) return 0; return (u32)(m->paddr >> 12) - 0x10000; }
static const Cfg* cfgOf(void* c) { u32 i = (u32)c; return i >= 1 && i <= NCFG ? &cfgs[i - 1] : 0; }
API int eglGetError(void) { Tls* t = tls(); int e = t->err; t->err = 0x3000; return e; }
API void* eglGetDisplay(void* n) { return (void*)1; }
API int eglInitialize(void* d, int* a, int* b) { if (a) *a = 1; if (b) *b = 4; return good(1); }
API int eglTerminate(void* d) { return good(1); }
API int eglBindAPI(u32 a) { if (a != 0x30A0) return fail(0x300C); tls()->api = a; return good(1); }
API u32 eglQueryAPI(void) { return tls()->api; }
API const char* eglQueryString(void* d, int n) { switch (n) { case 0x3053: return "BB10 runtime"; case 0x3054: return "1.4"; case 0x308D: return "OpenGL_ES"; case 0x3055: return "EGL_KHR_image EGL_KHR_image_base EGL_KHR_image_pixmap EGL_KHR_gl_texture_2D_image EGL_KHR_fence_sync EGL_QNX_swap_interval "; } fail(0x300C); return 0; }
static int attr(int i, int a, int* v) {
    const Cfg* c = &cfgs[i]; switch (a) { case 0x3020: *v = c->r + c->g + c->b + c->a; break; case 0x3021: *v = c->a; break; case 0x3022: *v = c->b; break; case 0x3023: *v = c->g; break; case 0x3024: *v = c->r; break; case 0x3025: *v = c->depth; break; case 0x3026: *v = c->stencil; break; case 0x3027: *v = 0x3038; break; case 0x3028: *v = i + 1; break; case 0x3029: *v = 0; break;
    case 0x302A: case 0x302C: *v = 4096; break; case 0x302B: *v = 4096 * 4096; break; case 0x302D: *v = 1; break; case 0x302E: *v = c->fmt; break; case 0x302F: *v = c->fmt; break; case 0x3031: *v = c->samples; break; case 0x3032: *v = c->samples ? 1 : 0; break; case 0x3033: *v = 0x0007 | 0x0400; break; case 0x3034: *v = 0x3038; break; case 0x3035: case 0x3036: case 0x3037: *v = 0; break;
    case 0x3039: *v = 0; break; case 0x303A: *v = 0; break; case 0x303B: *v = 0; break; case 0x303C: *v = 10; break; case 0x303D: case 0x303E: *v = 0; break; case 0x303F: *v = 0x308E; break; case 0x3040: case 0x3042: *v = 0x0004 | 0x0040; break; default: return 0; } return 1;
}
API int eglGetConfigAttrib(void* d, void* c, int a, int* v) { if (!cfgOf(c)) return fail(0x3005); return attr((int)c - 1, a, v) ? good(1) : fail(0x3004); }
API int eglGetConfigs(void* d, void** o, int n, int* num) { int k = o ? (n < NCFG ? n : NCFG) : NCFG; if (o) for (int i = 0; i < k; i++) o[i] = (void*)(i + 1); *num = k; return good(1); }
API int eglChooseConfig(void* d, const int* at, void** o, int n, int* num) {
    int hit[NCFG], score[NCFG], k = 0; if (!num) return fail(0x300C);
    for (int i = 0; i < NCFG; i++) {
        int ok = 1, sc_ = 0, wantA = 0; for (const int* p = at; p && p[0] != 0x3038; p += 2) { int v, w = p[1]; if (w == -1) continue; if (p[0] == 0x3039 || p[0] == 0x302A || p[0] == 0x302B || p[0] == 0x302C) continue; if (!attr(i, p[0], &v)) { ok = p[0] == 0x3041; continue; }
            if (p[0] == 0x3033 || p[0] == 0x3040 || p[0] == 0x3042) { if ((v & w) != w && p[0] != 0x3033) ok = 0; } else if (p[0] >= 0x3020 && p[0] <= 0x3026) { if (v < w) ok = 0; if (p[0] == 0x3021 && w) wantA = 1; } else if (p[0] == 0x3031 || p[0] == 0x3032 || p[0] == 0x303D || p[0] == 0x303E) { if (v < w) ok = 0; } else if (v != w) ok = 0; }
        if (!ok) continue; const Cfg* c = &cfgs[i]; sc_ = c->samples * 1000 + c->depth + (wantA || !at ? 0 : c->a) + (c->fmt == 6 ? 100 : 0); score[k] = sc_; hit[k++] = i + 1;
    }
    for (int i = 1; i < k; i++) for (int j = i; j > 0 && score[j] < score[j - 1]; j--) { int t = score[j]; score[j] = score[j - 1]; score[j - 1] = t; t = hit[j]; hit[j] = hit[j - 1]; hit[j - 1] = t; }
    if (o) { if (k > n) k = n; for (int i = 0; i < k; i++) o[i] = (void*)hit[i]; } *num = k; return good(1);
}
static Surface* add(int kind, void* nat, const Cfg* c, int w, int h, void* buf, u32 id) { Surface* s = calloc(1, sizeof *s); if (!s) { fail(0x3003); return 0; } s->kind = kind; s->native = nat; s->cfg = c; s->w = w; s->h = h; s->buf = buf; s->interval = 1; s->id = host(0x203, w, h, c->depth != 0, id); good(1); return s; }
API void* eglCreateWindowSurface(void* d, void* cf, void* win, const int* at) {
    const Cfg* c = cfgOf(cf); void* bufs[16] = {0}; int size[2] = {0, 0}, n = 0; if (!c) { fail(0x3005); return 0; } if (!win || !screenLib()) { fail(0x300B); return 0; }
    if (sc.wiv(win, 53, &n) || n <= 0) { if (sc.wcreate(win, 2)) { LOG("egl: the window server gave no buffers"); fail(0x3003); return 0; } sc.wiv(win, 53, &n); }
    if (n > 16 || sc.wpv(win, 37, bufs) || !bufs[0]) { fail(0x300B); return 0; } sc.wiv(win, 5, size); u32 id = bufId(bufs[0]); if (!id) { fail(0x3003); return 0; } return add(1, win, c, size[0], size[1], bufs[0], id);
}
API void* eglCreatePixmapSurface(void* d, void* cf, void* pix, const int* at) { const Cfg* c = cfgOf(cf); void* b[4] = {0}; int size[2] = {0, 0}; if (!c) { fail(0x3005); return 0; } if (!pix || !screenLib() || sc.ppv(pix, 37, b) || !b[0]) { fail(0x300A); return 0; } sc.piv(pix, 5, size); return add(2, pix, c, size[0], size[1], b[0], bufId(b[0])); }
API void* eglCreatePbufferSurface(void* d, void* cf, const int* at) { const Cfg* c = cfgOf(cf); int w = 1, h = 1; if (!c) { fail(0x3005); return 0; } for (; at && *at != 0x3038; at += 2) { if (at[0] == 0x3057) w = at[1]; if (at[0] == 0x3056) h = at[1]; } return add(0, 0, c, w > 0 ? w : 1, h > 0 ? h : 1, 0, 0); }
API void* eglCreatePbufferFromClientBuffer(void* d, u32 t, void* b, void* c, const int* a) { fail(0x300C); return 0; }
API int eglDestroySurface(void* d, Surface* s) { if (!s) return fail(0x300D); if (tls()->s == s) { host(0x202, tls()->c ? tls()->c->id : 0, 0, 0, 0); tls()->s = 0; } host(0x204, s->id, 0, 0, 0); free(s); return good(1); }
API int eglSurfaceAttrib(void* d, Surface* s, int a, int v) { if (a == 0x3060) s->interval = v; if (a == 0x3093) s->preserved = v == 0x3094; return good(1); }
API int eglQuerySurface(void* d, Surface* s, int a, int* v) { if (!s) return fail(0x300D); switch (a) { case 0x3057: *v = s->w; break; case 0x3056: *v = s->h; break; case 0x3028: *v = (int)(s->cfg - cfgs) + 1; break; case 0x3093: *v = s->preserved ? 0x3094 : 0x3095; break; case 0x3086: *v = 0x3084; break; case 0x3060: *v = s->interval; break; case 0x3080: case 0x3081: *v = 0x305C; break; case 0x3058: *v = 0; break; case 0x3090: case 0x3091: case 0x3092: *v = -1; break; case 0x3099: *v = 0x309A; break; default: return fail(0x3004); } return good(1); }
API void* eglCreateContext(void* d, void* cf, Context* sh, const int* at) { const Cfg* c = cfgOf(cf); int v = 1; if (!c) { fail(0x3005); return 0; } for (; at && *at != 0x3038; at += 2) if (at[0] == 0x3098) v = at[1]; u32 id = host(0x200, v, sh ? sh->id : 0, 0, 0); if (!id) { fail(0x3005); return 0; } Context* x = calloc(1, sizeof *x); x->id = id; x->cfg = c; x->version = v; good(1); return x; }
API int eglDestroyContext(void* d, Context* c) { if (!c) return fail(0x3006); if (tls()->c == c) { host(0x202, 0, 0, 0, 0); tls()->c = 0; tls()->s = 0; } host(0x201, c->id, 0, 0, 0); free(c); return good(1); }
API int eglMakeCurrent(void* d, Surface* w, Surface* r, Context* c) { Tls* t = tls(); if (!host(0x202, c ? c->id : 0, w ? w->id : 0, 0, 0)) return fail(0x3009); t->c = c; t->s = w; return good(1); }
API void* eglGetCurrentContext(void) { return tls()->c; }
API void* eglGetCurrentSurface(int w) { return tls()->s; }
API void* eglGetCurrentDisplay(void) { return tls()->c ? (void*)1 : 0; }
API int eglQueryContext(void* d, Context* c, int a, int* v) { if (!c) return fail(0x3006); switch (a) { case 0x3028: *v = (int)(c->cfg - cfgs) + 1; break; case 0x3097: *v = 0x30A0; break; case 0x3098: *v = c->version; break; case 0x3086: *v = 0x3084; break; default: return fail(0x3004); } return good(1); }
static int swapRects(Surface* s, const int* rects, int n) {
    if (!s) return fail(0x300D); if (s->kind != 1) { host(0x20d, 0, 0, 0, 0); return good(1); } host(0x205, s->id, 0, 0, 0); void* bufs[16] = {0}; int full[4], size[2];
    if (n <= 0) { full[0] = full[1] = 0; full[2] = s->w; full[3] = s->h; rects = full; n = 1; }
    int bad = sc.wpost(s->native, s->buf, n, rects, 0); for (int i = 0; bad && *__get_errno_ptr() == 16 && i < 16; i++) { usleep(2000); bad = sc.wpost(s->native, s->buf, n, rects, 0); }      // the window server is still busy with this buffer
    if (bad) { host(0x10f, (u32)"post failed", *__get_errno_ptr(), bufId(s->buf), 0); return fail(0x300B); } if (sc.wpv(s->native, 37, bufs) || !bufs[0]) return fail(0x300B); s->buf = bufs[0]; if (!sc.biv(bufs[0], 5, size)) { s->w = size[0]; s->h = size[1]; } host(0x206, s->id, bufId(bufs[0]), 0, 0); if (s->interval > 0) host(0x20e, s->id, s->interval, 0, 0); return good(1);
}
API int eglSwapBuffers(void* d, Surface* s) { return swapRects(s, 0, 0); }
API int eglSwapBuffersRegionEXT(void* d, Surface* s, int n, const int* r) { return swapRects(s, 0, 0); }
API int eglPostSubBufferNV(void* d, Surface* s, int x, int y, int w, int h) { int r[4]; if (!s) return fail(0x300D); r[0] = x; r[1] = s->h - y - h; r[2] = x + w; r[3] = s->h - y; return swapRects(s, r, 1); }
API int eglSwapInterval(void* d, int i) { Surface* s = tls()->s; if (s && s->kind == 1) { s->interval = i; sc.wset(s->native, 45, &i); } return good(1); }
API int eglWaitGL(void) { host(0x20d, 0, 0, 0, 0); return good(1); }
API int eglWaitClient(void) { return eglWaitGL(); }
API int eglWaitNative(int e) { return good(1); }
API int eglReleaseThread(void) { host(0x202, 0, 0, 0, 0); tls()->c = 0; tls()->s = 0; return good(1); }
API int eglCopyBuffers(void* d, Surface* s, void* pix) { void* b[4] = {0}; if (!s || !screenLib() || sc.ppv(pix, 37, b) || !b[0]) return fail(0x300A); host(0x20d, 0, 0, 0, 0); if (s->buf && bufId(s->buf) != bufId(b[0])) { s32 r[12] = {0, 0, s->w, s->h, 0, 0, s->w, s->h, 0, 1, 255, 0}; host(0x106, bufId(s->buf), bufId(b[0]), (u32)r, 0); host(0x108, 0, 0, 0, 0); } return good(1); }
API int eglBindTexImage(void* d, void* s, int b) { return fail(0x3008); }
API int eglReleaseTexImage(void* d, void* s, int b) { return fail(0x3008); }
API void* eglCreateImageKHR(void* d, Context* c, u32 t, void* b, const int* a) {
    u32 id = 0; if (t == 0x30B0 && b && screenLib()) { void* bf[4] = {0}; if (sc.ppv(b, 37, bf) || !bf[0]) { fail(0x300A); return 0; } id = host(0x207, 0, bufId(bf[0]), 0, 0); } else if (t == 0x30B1) id = host(0x207, t, (u32)b, 0, 0); if (!id) { fail(0x300C); return 0; } good(1); return (void*)id;
}
API int eglDestroyImageKHR(void* d, void* i) { host(0x208, (u32)i, 0, 0, 0); return good(1); }
API void* eglCreateSyncKHR(void* d, u32 t, const int* a) { u32 id = t == 0x30F9 ? host(0x209, 0, 0, 0, 0) : 0; if (!id) fail(0x3004); return (void*)id; }
API int eglDestroySyncKHR(void* d, void* s) { host(0x20b, (u32)s, 0, 0, 0); return good(1); }
API int eglClientWaitSyncKHR(void* d, void* s, int f, u64 to) { return host(0x20a, (u32)s, f, (u32)to, (u32)(to >> 32)); }
API int eglSignalSyncKHR(void* d, void* s, u32 m) { return fail(0x3009); }
API int eglGetSyncAttribKHR(void* d, void* s, int a, int* v) { *v = host(0x20c, (u32)s, a, 0, 0); return good(1); }
API int eglLockSurfaceKHR(void* d, void* s, const int* a) { return fail(0x300A); }
API int eglUnlockSurfaceKHR(void* d, void* s) { return fail(0x300A); }
API int eglStartApiTraceQNX(void) { return 1; } API int eglStopApiTraceQNX(void) { return 1; }
API int eglQueryMetrics(void* d, void* a, void* b, void* c) { return 0; }
#define NOSTREAM(n) API int n(void) { return fail(0x3004); }
NOSTREAM(eglCreateStreamKHR) NOSTREAM(eglDestroyStreamKHR) NOSTREAM(eglStreamAttribKHR) NOSTREAM(eglQueryStreamKHR) NOSTREAM(eglQueryStreamu64KHR) NOSTREAM(eglStreamConsumerAcquireKHR) NOSTREAM(eglStreamConsumerReleaseKHR) NOSTREAM(eglStreamConsumerGLTextureExternalKHR) NOSTREAM(eglStreamProducerConnectQNX) NOSTREAM(eglShareImageQNX) NOSTREAM(eglQueryImageQCOM)
API void* eglGetProcAddress(const char* n) { static void *g, *e; if (!g) g = dlopen("libGLESv2.so.1", 1); if (!e) e = dlopen("libEGL.so.1", 1); void* p = n[0] == 'e' ? dlsym(e, n) : g ? dlsym(g, n) : 0; return p; }
