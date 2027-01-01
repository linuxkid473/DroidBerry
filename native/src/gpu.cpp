#include "gpu.h"
#include "input.h"
#include "audio.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <android/native_window.h>
#include <arm_neon.h>
#include <sys/mman.h>
#include <atomic>
#include <thread>
#include <unistd.h>
#include "../gen/gles.inc"
namespace q {
extern std::atomic<int> gpuKeyboard;
namespace {
// Registers and stack of a softfp ARM call.
struct Args {
    Kernel& k; Thread& t; Cpu& c; Space& m;
    u32 w(int i) const { return i < 4 ? c.r(i) : m.rd<u32>(c.r(13) + 4 * (i - 4)); }
    float f(int i) const { u32 v = w(i); float x; memcpy(&x, &v, 4); return x; }
    u64 u64_(int i) const { return (u64)w(i) | (u64)w(i + 1) << 32; }
    void* p(int i) const { u32 v = w(i); return v ? m.host(v) : nullptr; }
    template <class T> T* at(int i) const { return (T*)p(i); }
    void* obj(int) const { return nullptr; }
    void ret(u32 v) { c.r(0) = v; }
};
EGLDisplay dpy = EGL_NO_DISPLAY; EGLConfig cfg8888; int W = 1440, H = 1440, MMW = 81, MMH = 81;
PFNEGLCREATEIMAGEKHRPROC xCreateImage; PFNEGLDESTROYIMAGEKHRPROC xDestroyImage; PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC xClientBuffer; PFNGLEGLIMAGETARGETTEXTURE2DOESPROC xImageTarget;
PFNEGLCREATESYNCKHRPROC xCreateSync; PFNEGLDESTROYSYNCKHRPROC xDestroySync; PFNEGLCLIENTWAITSYNCKHRPROC xClientWaitSync; PFNEGLWAITSYNCKHRPROC xWaitSync; PFNEGLGETSYNCATTRIBKHRPROC xSyncAttrib;
void initEgl() {
    static std::once_flag once; std::call_once(once, [] {
        dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY); EGLint a, b; if (!eglInitialize(dpy, &a, &b)) { logf("no EGL on this device"); return; }
        EGLint at[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR, EGL_NONE}, n = 0; eglChooseConfig(dpy, at, &cfg8888, 1, &n);
#define P(v, n) v = (decltype(v))eglGetProcAddress(n)
        P(xCreateImage, "eglCreateImageKHR"); P(xDestroyImage, "eglDestroyImageKHR"); P(xClientBuffer, "eglGetNativeClientBufferANDROID"); P(xImageTarget, "glEGLImageTargetTexture2DOES");
        P(xCreateSync, "eglCreateSyncKHR"); P(xDestroySync, "eglDestroySyncKHR"); P(xClientWaitSync, "eglClientWaitSyncKHR"); P(xWaitSync, "eglWaitSyncKHR"); P(xSyncAttrib, "eglGetSyncAttribKHR");
    });
}
void* fn(int i) { static std::atomic<void*> f[sizeof kGl / sizeof *kGl]; void* p = f[i].load(std::memory_order_relaxed); if (!p) { p = (void*)eglGetProcAddress(kGl[i]); if (!p) { static std::atomic<bool> said[sizeof kGl / sizeof *kGl]; if (!said[i].exchange(true)) logf("GL function %s is missing on this device", kGl[i]); } f[i] = p; } return p; }

// A window or pixmap buffer: guest shared memory for the CPU side, a hardware buffer for the GPU side.
enum { U_READ = 2, U_WRITE = 4 };
struct Buf {
    u32 id = 0; int w = 0, h = 0, fmt = 8, usage = 0, pid = 0; u32 stride = 0, size = 0; u8* cpu = nullptr; AHardwareBuffer* ahb = nullptr; EGLImageKHR img = EGL_NO_IMAGE_KHR;
    std::mutex m; bool flip = false, gpuOwned = false; EGLSyncKHR fence = EGL_NO_SYNC_KHR; std::shared_ptr<void> read;      // read: done once the compositor has sampled it. flip: rendered by GL, so row 0 is the bottom
    ~Buf() { if (fence) xDestroySync(dpy, fence); if (img) xDestroyImage(dpy, img); if (ahb) AHardwareBuffer_release(ahb); if (cpu) munmap(cpu, size); }
    bool rgb565() const { return fmt == 6; } bool opaque() const { return fmt == 6 || fmt == 9 || fmt == 7 || fmt == 3 || fmt == 5; }
    bool gpu() {
        if (img) return true; initEgl(); AHardwareBuffer_Desc d{}; d.width = w; d.height = h; d.layers = 1; d.format = rgb565() ? AHARDWAREBUFFER_FORMAT_R5G6B5_UNORM : AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM; d.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT;
        if (AHardwareBuffer_allocate(&d, &ahb)) { logf("cannot allocate a %dx%d GPU buffer", w, h); ahb = nullptr; return false; }
        EGLint at[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE}; img = xCreateImage(dpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, xClientBuffer(ahb), at); if (!img) logf("cannot use a %dx%d buffer as an image: %x", w, h, eglGetError()); return img != EGL_NO_IMAGE_KHR;
    }
};
using BufP = std::shared_ptr<Buf>;
std::mutex G; std::map<u32, BufP> bufs; u32 nextId = 1;
BufP buf(u32 id) { std::lock_guard<std::mutex> l(G); auto i = bufs.find(id); return i == bufs.end() ? nullptr : i->second; }

// BB10 stores RGBA8888 as 0xAARRGGBB words: bytes B,G,R,A. GPU buffers hold R,G,B,A.
void swizzle(u8* d, const u8* s, int n, bool opaque) {
    int i = 0; for (; i + 16 <= n; i += 16) { uint8x16x4_t v = vld4q_u8(s + 4 * i); std::swap(v.val[0], v.val[2]); if (opaque) v.val[3] = vdupq_n_u8(255); vst4q_u8(d + 4 * i, v); }
    for (; i < n; i++) { u8 b = s[4 * i], g = s[4 * i + 1], r = s[4 * i + 2], a = s[4 * i + 3]; d[4 * i] = r; d[4 * i + 1] = g; d[4 * i + 2] = b; d[4 * i + 3] = opaque ? 255 : a; }
}
// Copies what the CPU drew into the GPU buffer bound to GL_TEXTURE_2D of the current context.
void upload(Buf& b, int x, int y, int w, int h) {
    x = std::max(x, 0); y = std::max(y, 0); w = std::min(w, b.w - x); h = std::min(h, b.h - y); if (w <= 0 || h <= 0 || !b.cpu) return;
    static thread_local std::vector<u8> tmp; GLint al, rl; glGetIntegerv(GL_UNPACK_ALIGNMENT, &al); glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rl); glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (b.rgb565()) { glPixelStorei(GL_UNPACK_ROW_LENGTH, b.stride / 2); glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGB, GL_UNSIGNED_SHORT_5_6_5, b.cpu + (size_t)y * b.stride + 2 * x); }
    else if (b.fmt == 8 || b.fmt == 9) { tmp.resize((size_t)w * h * 4); for (int j = 0; j < h; j++) swizzle(tmp.data() + (size_t)j * w * 4, b.cpu + (size_t)(y + j) * b.stride + 4 * x, w, b.fmt == 9); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, tmp.data()); }
    glPixelStorei(GL_UNPACK_ALIGNMENT, al); glPixelStorei(GL_UNPACK_ROW_LENGTH, rl);
}

// Marks buffers as being read by the GPU work just queued, so that a program drawing the next frame into one waits for it.
// Without this the display can show a buffer half redrawn.
static void readingNow(std::initializer_list<BufP> one, const std::vector<BufP>* many = nullptr) {
    EGLSyncKHR s = xCreateSync(dpy, EGL_SYNC_FENCE_KHR, nullptr); if (s == EGL_NO_SYNC_KHR) return; std::shared_ptr<void> f((void*)s, [](void* p) { xDestroySync(dpy, (EGLSyncKHR)p); }); glFlush();
    auto mark = [&](const BufP& b) { if (b) { std::lock_guard<std::mutex> l(b->m); b->read = f; } }; for (auto& b : one) mark(b); if (many) for (auto& b : *many) mark(b);
}
// ---- compositor: one thread, one context. Blits and frames run in the order the window server asked for them.
struct Layer { u32 buf; s32 sx, sy, sw, sh, dx, dy, dw, dh; u32 alpha, transp, rot, flip, mirror, source, pipeline; };
struct Event { u32 type, pipeline, source; };
} bool gpuLogFrames = false; namespace {
struct Render {
    std::mutex m; std::condition_variable cv, done; std::deque<std::function<void()>> q; u64 posted = 0, finished = 0; std::thread th; bool started = false;
    EGLContext ctx = EGL_NO_CONTEXT; EGLSurface pb = EGL_NO_SURFACE, win = EGL_NO_SURFACE; ANativeWindow* nw = nullptr; int ww = 0, wh = 0;
    struct Tex { std::weak_ptr<Buf> b; GLuint tex = 0, fbo = 0; }; std::map<u32, Tex> tex; GLuint prog = 0, uDst, uSrc, uCol, uMode; GLuint sceneTex = 0, sceneFbo = 0;
    std::vector<Layer> scene; std::vector<BufP> held; std::mutex em; std::condition_variable ecv; std::deque<Event> events; std::atomic<u64> frames{0}, blits{0}, fills{0};
    u64 post(std::function<void()> f) { std::unique_lock<std::mutex> l(m); if (!started) { started = true; th = std::thread([this] { loop(); }); th.detach(); } q.push_back(std::move(f)); cv.notify_one(); return ++posted; }
    void finish() { std::unique_lock<std::mutex> l(m); u64 want = posted; done.wait(l, [&] { return finished >= want; }); }
    void loop() {
        pthread_setname_np(pthread_self(), "compositor"); initEgl(); EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, pa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
        ctx = eglCreateContext(dpy, cfg8888, EGL_NO_CONTEXT, ca); pb = eglCreatePbufferSurface(dpy, cfg8888, pa); if (!eglMakeCurrent(dpy, pb, pb, ctx)) logf("compositor has no GL context: %x", eglGetError());
        setup(); for (;;) { std::function<void()> f; { std::unique_lock<std::mutex> l(m); cv.wait(l, [&] { return !q.empty(); }); f = std::move(q.front()); q.pop_front(); } { u64 t0 = gpuLogFrames ? monoNs() : 0; f(); if (t0 && monoNs() - t0 > 40000000) logf("compositor job took %.0f ms, %zu waiting; %s", (monoNs() - t0) / 1e6, q.size(), recent.empty() ? "" : recent.back().c_str()); } f = nullptr; { std::lock_guard<std::mutex> l(m); finished++; } done.notify_all(); }
    }
    static GLuint shader(GLenum t, const char* s) { GLuint h = glCreateShader(t); glShaderSource(h, 1, &s, nullptr); glCompileShader(h); GLint ok; glGetShaderiv(h, GL_COMPILE_STATUS, &ok); if (!ok) { char b[500]; glGetShaderInfoLog(h, 500, nullptr, b); logf("compositor shader: %s", b); } return h; }
    void setup() {
        logf("GPU: %s, %s", glGetString(GL_RENDERER), glGetString(GL_VERSION)); prog = glCreateProgram();
        glAttachShader(prog, shader(GL_VERTEX_SHADER, "#version 300 es\nuniform vec4 dst; uniform vec4 src; out highp vec2 uv; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); uv = src.xy + p * src.zw; gl_Position = vec4(dst.xy + p * dst.zw, 0., 1.); }"));
        // mode: 0 texture with alpha, 1 opaque, 2 solid colour, 3 not premultiplied, 4 colour key on alpha
        glAttachShader(prog, shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float; uniform sampler2D t; uniform vec4 col; uniform int mode; in highp vec2 uv; out vec4 o; void main() { if (mode == 2) { o = col; return; } vec4 c = texture(t, uv); if (mode == 1) c.a = 1.; if (mode == 3) c.rgb *= c.a; if (mode == 4 && c.a <= 0.) discard; o = c * col.a; }"));
        glLinkProgram(prog); glUseProgram(prog); uDst = glGetUniformLocation(prog, "dst"); uSrc = glGetUniformLocation(prog, "src"); uCol = glGetUniformLocation(prog, "col"); uMode = glGetUniformLocation(prog, "mode"); glUniform1i(glGetUniformLocation(prog, "t"), 0);
        glGenTextures(1, &sceneTex); glBindTexture(GL_TEXTURE_2D, sceneTex); glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGBA8, W, H); glGenFramebuffers(1, &sceneFbo); glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, sceneTex, 0); glDisable(GL_DEPTH_TEST); glDisable(GL_DITHER);
    }
    Tex* use(const BufP& b, bool target) {
        Tex& x = tex[b->id]; if (!x.tex) { std::lock_guard<std::mutex> l(b->m); if (!b->gpu()) { tex.erase(b->id); return nullptr; } x.b = b; glGenTextures(1, &x.tex); glBindTexture(GL_TEXTURE_2D, x.tex); xImageTarget(GL_TEXTURE_2D, (GLeglImageOES)b->img); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0); }
        else glBindTexture(GL_TEXTURE_2D, x.tex);
        if (target) { if (!x.fbo) { glGenFramebuffers(1, &x.fbo); glBindFramebuffer(GL_FRAMEBUFFER, x.fbo); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, x.tex, 0); if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) logf("cannot draw into a %dx%d buffer", b->w, b->h); } else glBindFramebuffer(GL_FRAMEBUFFER, x.fbo); }
        if (tex.size() > 64) for (auto i = tex.begin(); i != tex.end();) if (i->second.b.expired()) { glDeleteTextures(1, &i->second.tex); if (i->second.fbo) glDeleteFramebuffers(1, &i->second.fbo); i = tex.erase(i); } else ++i;
        return &tex[b->id];
    }
    void waitFor(Buf& b) { std::lock_guard<std::mutex> l(b.m); if (b.fence) { xWaitSync(dpy, b.fence, 0); xDestroySync(dpy, b.fence); b.fence = EGL_NO_SYNC_KHR; } }
    // Draws part of a buffer. Coordinates are top-left based; yUp says the target's row 0 is its bottom row.
    void quad(const BufP& s, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh, int tw, int th, bool yUp, int mode, float alpha, bool nearest) {
        if (s) { bool fl = s->flip; float u = sx / s->w, v = sy / s->h, uw = sw / s->w, vh = sh / s->h; if (fl) { v = 1 - v; vh = -vh; } glUniform4f(uSrc, u, v, uw, vh); GLint f = nearest ? GL_NEAREST : GL_LINEAR; glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, f); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, f); }
        float x = 2 * dx / tw - 1, y = 2 * dy / th - 1, w = 2 * dw / tw, h = 2 * dh / th; if (yUp) { y = -y; h = -h; } glUniform4f(uDst, x, y, w, h); glUniform1i(uMode, mode); if (mode != 2) glUniform4f(uCol, 1, 1, 1, alpha); glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    }
    void prepare(const BufP& b, int x, int y, int w, int h) { waitFor(*b); if ((b->usage & U_WRITE) && !b->gpuOwned) upload(*b, x, y, w, h); }
    void readback(const BufP& b, int x, int y, int w, int h) {      // for buffers the CPU also reads or draws on
        if (!b->cpu || (b->fmt != 8 && b->fmt != 9)) return; x = std::max(x, 0); y = std::max(y, 0); w = std::min(w, b->w - x); h = std::min(h, b->h - y); if (w <= 0 || h <= 0) return; std::vector<u8> t((size_t)w * h * 4); glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(x, y, w, h, GL_RGBA, GL_UNSIGNED_BYTE, t.data()); for (int j = 0; j < h; j++) swizzle(b->cpu + (size_t)(y + j) * b->stride + 4 * x, t.data() + (size_t)j * w * 4, w, false);
    }
    struct Blit { s32 sx, sy, sw, sh, dx, dy, dw, dh, op, mode, alpha, filter; };
    void target(const BufP& d) { if ((d->usage & U_WRITE) && !d->gpuOwned && !d->rgb565()) { use(d, false); prepare(d, 0, 0, d->w, d->h); } use(d, true); glViewport(0, 0, d->w, d->h); }
    std::deque<std::string> recent; void note(const std::string& s) { recent.push_back(s); if (recent.size() > 24) recent.pop_front(); }
    void blit(BufP s, BufP d, Blit b) {
        { char n[200]; snprintf(n, sizeof n, "blit %u to %u: %d,%d %dx%d at %d,%d %dx%d op %d mode %d alpha %d", s ? s->id : 0, d ? d->id : 0, b.sx, b.sy, b.sw, b.sh, b.dx, b.dy, b.dw, b.dh, b.op, b.mode, b.alpha); note(n); }
        if (!d || !s || d == s) return; target(d); if (!use(s, false)) return; prepare(s, b.sx, b.sy, b.sw, b.sh); blits++; bool over = b.op == 3 || b.op == 5; float al = b.op == 0 || b.op == 1 ? 1.f : b.alpha / 255.f; int mode = b.op == 1 ? 4 : over ? (s->opaque() ? 1 : b.mode ? 0 : 3) : b.op == 0 ? (s->opaque() ? 1 : 0) : 1;
        if (over || al < 1 || b.op == 1) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); } else glDisable(GL_BLEND);
        quad(s, b.sx, b.sy, b.sw, b.sh, b.dx, b.dy, b.dw, b.dh, d->w, d->h, d->flip, mode, al, b.sw == b.dw && b.sh == b.dh); readingNow({s}); if ((d->usage & (U_READ | U_WRITE)) && !d->gpuOwned) readback(d, b.dx, b.dy, b.dw, b.dh);
    }
    void fill(BufP d, int x0, int y0, int x1, int y1, u32 c, u32 al) {
        if (!d) return; target(d); fills++; float a = al / 255.f; if (al < 255) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); } else glDisable(GL_BLEND);
        glUniform4f(uCol, (c >> 16 & 255) / 255.f * a, (c >> 8 & 255) / 255.f * a, (c & 255) / 255.f * a, al < 255 ? a : (c >> 24) / 255.f); quad(nullptr, 0, 0, 0, 0, x0, y0, x1 - x0, y1 - y0, d->w, d->h, d->flip, 2, 1, true); if ((d->usage & (U_READ | U_WRITE)) && !d->gpuOwned) readback(d, x0, y0, x1 - x0, y1 - y0);
    }
    void compose(int tw, int th, bool yUp) {
        glViewport(0, 0, tw, th); glDisable(GL_SCISSOR_TEST); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT); float kx = (float)tw / W, ky = (float)th / H;
        for (size_t i = 0; i < scene.size(); i++) { Layer& y = scene[i]; const BufP& b = held[i]; if (!b || !y.dw || !y.dh || !use(b, false)) continue; prepare(b, y.sx, y.sy, y.sw, y.sh); float al = y.transp & 2 ? y.alpha / 255.f : 1.f; bool src = (y.transp & 4) && !b->opaque(); if (src || al < 1) { glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); } else glDisable(GL_BLEND);
            quad(b, y.sx, y.sy, y.sw, y.sh, y.dx * kx, y.dy * ky, y.dw * kx, y.dh * ky, tw, th, yUp, src ? 0 : 1, al, y.sw == y.dw * kx && y.sh == y.dh * ky); }
        readingNow({}, &held);
    }
    std::atomic<bool> lit{false};      // the clock in the status bar has been drawn once: BB10 is up
    void look(int tw, int th, bool yUp) { if (lit || frames % 6) return; int w = tw / 6; std::vector<u8> v((size_t)w * 8 * 4); glPixelStorei(GL_PACK_ALIGNMENT, 1); int y = th * 36 / H - 4; glReadPixels(tw * 5 / 12, yUp ? th - y - 8 : y, w, 8, GL_RGBA, GL_UNSIGNED_BYTE, v.data()); for (size_t i = 0; i < v.size(); i += 4) if (v[i] > 150) { lit = true; logf("BB10 is up"); return; } }
    void present() {
        if (win != EGL_NO_SURFACE) { glBindFramebuffer(GL_FRAMEBUFFER, 0); compose(ww, wh, true); look(ww, wh, true); if (!eglSwapBuffers(dpy, win)) { logf("the display surface went away: %x", eglGetError()); dropWindow(); } }
        else { glBindFramebuffer(GL_FRAMEBUFFER, sceneFbo); compose(W, H, false); look(W, H, false); glFlush(); }
        frames++; static const bool slow = getenv("FRAMES") != nullptr; if (slow || gpuLogFrames) { static u64 last; u64 n = monoNs(); if (n - last > 30000000 && n - last < 1500000000) logf("frame gap %.0f ms", (n - last) / 1e6); last = n; }
    }
    // The next frame to show. A newer one replaces it, like on a display controller, so that frames never pile up. The window server
    // hears of the buffers of replaced frames together with those of the frame that is shown.
    struct Next { bool set = false; u64 job = 0; std::vector<Layer> scene; std::vector<BufP> held; std::vector<Event> done; } next; std::vector<Layer> asked; std::mutex nm; std::atomic<u64> skipped{0};
    void show(std::vector<Layer> v, std::vector<BufP> h) {
        std::lock_guard<std::mutex> l(nm); for (auto& y : v) { bool same = false; for (auto& o : asked) same |= o.pipeline == y.pipeline && o.source == y.source; if (!same) next.done.push_back({0x7585, y.pipeline, y.source}); }
        asked = v; if (next.set) skipped++; next.scene = std::move(v); next.held = std::move(h); bool queued; { std::lock_guard<std::mutex> k(m); queued = next.set && next.job == posted; }       // copies asked for since then must come first
        next.set = true; if (!queued) next.job = post([this] { showNext(); });
    }
    void showNext() {
        std::vector<Event> ev; { std::lock_guard<std::mutex> l(nm); if (!next.set || next.job > finished + 1) return; next.set = false; scene = std::move(next.scene); held = std::move(next.held); ev.swap(next.done); }
        present(); { std::lock_guard<std::mutex> l(em); for (auto& e : ev) events.push_back(e); while (events.size() > 32) events.pop_front(); } ecv.notify_all();
    }
    void dropWindow() { eglMakeCurrent(dpy, pb, pb, ctx); if (win != EGL_NO_SURFACE) eglDestroySurface(dpy, win); win = EGL_NO_SURFACE; if (nw) ANativeWindow_release(nw); nw = nullptr; }
    void setWindow(ANativeWindow* n) { dropWindow(); if (!n) return; nw = n; win = eglCreateWindowSurface(dpy, cfg8888, n, nullptr); if (win == EGL_NO_SURFACE || !eglMakeCurrent(dpy, win, win, ctx)) { logf("cannot draw on the display surface: %x", eglGetError()); dropWindow(); return; } eglQuerySurface(dpy, win, EGL_WIDTH, &ww); eglQuerySurface(dpy, win, EGL_HEIGHT, &wh); present(); }
} R;

// ---- EGL objects of guest programs
struct Surf; struct Ctx { int pid, version; EGLContext c; EGLSurface pb = EGL_NO_SURFACE; std::map<u32, Render::Tex> tex; std::map<u32, std::array<GLuint, 3>> own; GLuint boundDraw = 0, boundRead = 0; u32 bound[4] = {}; GLuint vao = 0; std::map<GLenum, std::array<u32, 5>> maps; std::string ext; std::map<GLenum, u32> strs; };
struct Surf { int pid, w, h; bool depth; BufP b; u32 id; u64 shown = 0, at = 0; };
struct Img { int pid; BufP b; EGLImageKHR raw = EGL_NO_IMAGE_KHR; };
std::map<u32, std::shared_ptr<Ctx>> ctxs; std::map<u32, std::shared_ptr<Surf>> surfs; std::map<u32, Img> imgs; std::map<u32, std::pair<int, void*>> syncs;
thread_local std::shared_ptr<Ctx> C; thread_local std::shared_ptr<Surf> S; thread_local GLuint defFbo = 0;

// Framebuffer 0 of the guest is a private texture. finishFrame() copies it, the right way up, into the window's buffer, so that
// everything outside the drawing program sees rows from the top like on the real hardware.
void dropOwn(std::array<GLuint, 3>& o) { if (o[0]) glDeleteRenderbuffers(1, &o[0]); if (o[1]) glDeleteTextures(1, &o[1]); if (o[2]) glDeleteFramebuffers(1, &o[2]); o = {}; }
void bindDefault() {
    defFbo = 0; if (!C || !S) return;
    std::vector<u32> gone; { std::lock_guard<std::mutex> l(G); for (auto& [id, o] : C->own) if (!surfs.count(id) && id != S->id) gone.push_back(id); } for (u32 id : gone) { dropOwn(C->own[id]); C->own.erase(id); }
    auto& o = C->own[S->id]; if (!o[2]) {
        GLint act, tx, rb; glGetIntegerv(GL_RENDERBUFFER_BINDING, &rb); glGetIntegerv(GL_ACTIVE_TEXTURE, &act); glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx);
        if (S->depth) { glGenRenderbuffers(1, &o[0]); glBindRenderbuffer(GL_RENDERBUFFER, o[0]); glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, S->w, S->h); }
        glGenTextures(1, &o[1]); glBindTexture(GL_TEXTURE_2D, o[1]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, S->w, S->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glGenFramebuffers(1, &o[2]); glBindFramebuffer(GL_FRAMEBUFFER, o[2]); glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, o[1], 0); if (o[0]) { glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, o[0]); glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, o[0]); }
        GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER); if (st != GL_FRAMEBUFFER_COMPLETE) logf("app surface %dx%d is not drawable: %x", S->w, S->h, st);
        glBindRenderbuffer(GL_RENDERBUFFER, rb); glBindTexture(GL_TEXTURE_2D, tx); glActiveTexture(act);
    }
    defFbo = o[2]; if (S->b) S->b->gpuOwned = true; glBindFramebuffer(GL_DRAW_FRAMEBUFFER, C->boundDraw ? C->boundDraw : defFbo); glBindFramebuffer(GL_READ_FRAMEBUFFER, C->boundRead ? C->boundRead : defFbo);
    for (auto i = C->tex.begin(); i != C->tex.end();) if (i->second.b.expired()) { glDeleteTextures(1, &i->second.tex); if (i->second.fbo) glDeleteFramebuffers(1, &i->second.fbo); i = C->tex.erase(i); } else ++i;
}
void finishFrame(Surf& s) {
    if (!C || !s.b) return; auto o = C->own.find(s.id); if (o == C->own.end() || !o->second[2]) return; auto& x = C->tex[s.b->id];
    if (!x.tex) { GLint act, tx; { std::lock_guard<std::mutex> l(s.b->m); if (!s.b->gpu()) return; } glGetIntegerv(GL_ACTIVE_TEXTURE, &act); glActiveTexture(GL_TEXTURE0); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx); x.b = s.b; glGenTextures(1, &x.tex); glBindTexture(GL_TEXTURE_2D, x.tex); xImageTarget(GL_TEXTURE_2D, (GLeglImageOES)s.b->img); glGenFramebuffers(1, &x.fbo); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, x.fbo); glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, x.tex, 0); glBindTexture(GL_TEXTURE_2D, tx); glActiveTexture(act); }
    { std::shared_ptr<void> r; { std::lock_guard<std::mutex> l(s.b->m); r = s.b->read; } if (r) xWaitSync(dpy, (EGLSyncKHR)r.get(), 0); }
    GLboolean sc = glIsEnabled(GL_SCISSOR_TEST); if (sc) glDisable(GL_SCISSOR_TEST); glBindFramebuffer(GL_READ_FRAMEBUFFER, o->second[2]); glBindFramebuffer(GL_DRAW_FRAMEBUFFER, x.fbo); glBlitFramebuffer(0, 0, s.w, s.h, 0, s.h, s.w, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST); if (sc) glEnable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, C->boundDraw ? C->boundDraw : defFbo); glBindFramebuffer(GL_READ_FRAMEBUFFER, C->boundRead ? C->boundRead : defFbo);
    EGLSyncKHR f = xCreateSync(dpy, EGL_SYNC_FENCE_KHR, nullptr); glFlush(); std::lock_guard<std::mutex> l(s.b->m); if (s.b->fence) xDestroySync(dpy, s.b->fence); s.b->fence = f; s.b->gpuOwned = true;
}
u32 makeCurrent(u32 ci, u32 si) {
    std::shared_ptr<Ctx> c; std::shared_ptr<Surf> s; { std::lock_guard<std::mutex> l(G); if (ci) { auto i = ctxs.find(ci); if (i == ctxs.end()) return 0; c = i->second; } if (si) { auto i = surfs.find(si); if (i == surfs.end()) return 0; s = i->second; } }
    if (c == C && s == S) return 1; if (c != C && C) glFlush();
    if (c != C && !eglMakeCurrent(dpy, c ? c->pb : EGL_NO_SURFACE, c ? c->pb : EGL_NO_SURFACE, c ? c->c : EGL_NO_CONTEXT)) { logf("eglMakeCurrent failed: %x", eglGetError()); return 0; }
    bool first = c && c->ext.empty(); C = c; S = s; if (first) { C->ext = " "; if (s) { glViewport(0, 0, s->w, s->h); glScissor(0, 0, s->w, s->h); } } bindDefault(); return 1;
}
u32 guestString(Args& a, GLenum name, const std::string& s) { auto i = C->strs.find(name); if (i != C->strs.end()) return i->second; u32 p = a.m.map(0, pageUp(s.size() + 1), P_READ | P_WRITE, false, "gl strings"); if (p) memcpy(a.m.host(p), s.c_str(), s.size() + 1); return C->strs[name] = p; }

// ---- GL calls that need more than their arguments converted
#define GLF(n) ((decltype(&n))fn(G_##n))
template <class T> const T* vptr(Args& a, int i, int slot) { u32 v = a.w(i); if (C && C->bound[slot]) return (const T*)(uintptr_t)v; return (const T*)(v ? a.m.host(v) : nullptr); }   // slots: 0 array, 1 element, 2 unpack, 3 pack
int slotOf(GLenum t) { return t == GL_ARRAY_BUFFER ? 0 : t == GL_ELEMENT_ARRAY_BUFFER ? 1 : t == GL_PIXEL_UNPACK_BUFFER ? 2 : t == GL_PIXEL_PACK_BUFFER ? 3 : -1; }
void h_glBindBuffer(Args& a) { int s = slotOf(a.w(0)); if (C && s >= 0) C->bound[s] = a.w(1); glBindBuffer(a.w(0), a.w(1)); }
void elem() { GLint v = 0; glGetIntegerv(GL_ELEMENT_ARRAY_BUFFER_BINDING, &v); if (C) C->bound[1] = v; }
void h_glBindVertexArray(Args& a) { glBindVertexArray(a.w(0)); elem(); }
void h_glBindVertexArrayOES(Args& a) { glBindVertexArray(a.w(0)); elem(); }
void h_glVertexAttribPointer(Args& a) { glVertexAttribPointer(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), vptr<void>(a, 5, 0)); }
void h_glVertexAttribPointerBounds(Args& a) { h_glVertexAttribPointer(a); }
void h_glVertexAttribIPointer(Args& a) { glVertexAttribIPointer(a.w(0), a.w(1), a.w(2), a.w(3), vptr<void>(a, 4, 0)); }
void h_glDrawElements(Args& a) { glDrawElements(a.w(0), a.w(1), a.w(2), vptr<void>(a, 3, 1)); }
void h_glDrawElementsInstanced(Args& a) { glDrawElementsInstanced(a.w(0), a.w(1), a.w(2), vptr<void>(a, 3, 1), a.w(4)); }
void h_glDrawRangeElements(Args& a) { glDrawRangeElements(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), vptr<void>(a, 5, 1)); }
void h_glMultiDrawArraysEXT(Args& a) { auto f = a.at<GLint>(1); auto n = a.at<GLsizei>(2); for (u32 i = 0; i < a.w(3); i++) glDrawArrays(a.w(0), f[i], n[i]); }
void h_glMultiDrawElementsEXT(Args& a) { auto n = a.at<GLsizei>(1); auto p = a.at<u32>(3); for (u32 i = 0; i < a.w(4); i++) glDrawElements(a.w(0), n[i], a.w(2), C->bound[1] ? (void*)(uintptr_t)p[i] : a.m.host(p[i])); }
void h_glShaderSource(Args& a) {
    u32 n = a.w(1); auto p = a.at<u32>(2); auto len = a.at<GLint>(3); std::vector<const char*> s(n); std::vector<GLint> l(n); for (u32 i = 0; i < n; i++) { s[i] = a.m.host<char>(p[i]); l[i] = len && len[i] >= 0 ? len[i] : (GLint)strlen(s[i]); }
    if (getenv("BB_SHADERS")) for (u32 i = 0; i < n; i++) logf("shader %u: %.*s", a.w(0), l[i], s[i]); glShaderSource(a.w(0), n, s.data(), l.data());
}
std::vector<const char*> strs(Args& a, int n, int p) { std::vector<const char*> s(a.w(n)); auto q = a.at<u32>(p); for (size_t i = 0; i < s.size(); i++) s[i] = a.m.host<char>(q[i]); return s; }
void h_glTransformFeedbackVaryings(Args& a) { auto s = strs(a, 1, 2); glTransformFeedbackVaryings(a.w(0), a.w(1), s.data(), a.w(3)); }
void h_glGetUniformIndices(Args& a) { auto s = strs(a, 1, 2); glGetUniformIndices(a.w(0), a.w(1), s.data(), a.at<GLuint>(3)); }
void h_glGetString(Args& a) {
    if (!C) { a.ret(0); return; } GLenum n = a.w(0); const char* h = (const char*)glGetString(n); if (!h) { a.ret(0); return; } std::string s = h;
    if (n == GL_VERSION && C->version < 3) s = "OpenGL ES 2.0 " + s; if (n == GL_SHADING_LANGUAGE_VERSION && C->version < 3) s = "OpenGL ES GLSL ES 1.00";
    if (n == GL_EXTENSIONS) { std::string o; for (auto e : {"GL_OES_EGL_image", "GL_OES_rgb8_rgba8", "GL_OES_depth24", "GL_OES_packed_depth_stencil", "GL_OES_texture_npot", "GL_OES_element_index_uint", "GL_OES_standard_derivatives", "GL_EXT_texture_format_BGRA8888", "GL_OES_vertex_half_float", "GL_EXT_discard_framebuffer", "GL_OES_vertex_array_object", "GL_OES_mapbuffer", "GL_OES_compressed_ETC1_RGB8_texture", "GL_EXT_texture_filter_anisotropic", "GL_OES_texture_half_float", "GL_OES_texture_float", "GL_OES_fbo_render_mipmap", "GL_OES_depth_texture", "GL_EXT_blend_minmax"}) if ((" " + s + " ").find(std::string(" ") + e + " ") != std::string::npos || (glGetString(GL_VERSION) && strstr((const char*)glGetString(GL_VERSION), "ES 3") && (strstr(e, "npot") || strstr(e, "vertex_array") || strstr(e, "rgb8") || strstr(e, "depth24") || strstr(e, "packed_depth")))) o += std::string(e) + " "; s = o; }
    a.ret(guestString(a, n, s));
}
void h_glGetStringi(Args& a) { const char* h = (const char*)glGetStringi(a.w(0), a.w(1)); a.ret(h && C ? guestString(a, 0x80000000u + a.w(1), h) : 0); }
void h_glBindFramebuffer(Args& a) { GLenum t = a.w(0); GLuint f = a.w(1); if (C) { if (t != GL_READ_FRAMEBUFFER) C->boundDraw = f; if (t != GL_DRAW_FRAMEBUFFER) C->boundRead = f; } glBindFramebuffer(t, f ? f : defFbo); }
void h_glDeleteFramebuffers(Args& a) { auto p = a.at<GLuint>(1); int n = a.w(0); glDeleteFramebuffers(n, p); for (int i = 0; C && i < n; i++) { if (p[i] && p[i] == C->boundDraw) { C->boundDraw = 0; glBindFramebuffer(C->version < 3 ? GL_FRAMEBUFFER : GL_DRAW_FRAMEBUFFER, defFbo); } if (p[i] && p[i] == C->boundRead) { C->boundRead = 0; if (C->version >= 3) glBindFramebuffer(GL_READ_FRAMEBUFFER, defFbo); } } }
void h_glGetIntegerv(Args& a) { GLenum n = a.w(0); auto o = a.at<GLint>(1); if (n == GL_FRAMEBUFFER_BINDING && C) { *o = C->boundDraw; return; } if (n == GL_READ_FRAMEBUFFER_BINDING && C) { *o = C->boundRead; return; } if (n == GL_NUM_PROGRAM_BINARY_FORMATS || n == GL_NUM_SHADER_BINARY_FORMATS) { *o = 0; return; } if (n == GL_PROGRAM_BINARY_FORMATS || n == GL_SHADER_BINARY_FORMATS) return; glGetIntegerv(n, o); }
std::vector<GLenum> atts(Args& a, int n, int p, bool def) { std::vector<GLenum> v(a.at<GLenum>(p), a.at<GLenum>(p) + a.w(n)); if (def) for (auto& x : v) x = x == 0x1800 ? GL_COLOR_ATTACHMENT0 : x == 0x1801 ? GL_DEPTH_ATTACHMENT : x == 0x1802 ? GL_STENCIL_ATTACHMENT : x; return v; }
bool onDef(GLenum t) { return C && defFbo && !(t == GL_READ_FRAMEBUFFER ? C->boundRead : C->boundDraw); }
void h_glDiscardFramebufferEXT(Args& a) { auto v = atts(a, 1, 2, onDef(a.w(0))); glInvalidateFramebuffer(a.w(0), v.size(), v.data()); }
void h_glInvalidateFramebuffer(Args& a) { h_glDiscardFramebufferEXT(a); }
void h_glInvalidateSubFramebuffer(Args& a) { auto v = atts(a, 1, 2, onDef(a.w(0))); glInvalidateSubFramebuffer(a.w(0), v.size(), v.data(), a.w(3), a.w(4), a.w(5), a.w(6)); }
void h_glGetFramebufferAttachmentParameteriv(Args& a) { GLenum t = a.w(1); if (onDef(a.w(0))) t = t == GL_BACK || t == 0x1800 ? GL_COLOR_ATTACHMENT0 : t == 0x1801 ? GL_DEPTH_ATTACHMENT : t == 0x1802 ? GL_STENCIL_ATTACHMENT : t; glGetFramebufferAttachmentParameteriv(a.w(0), t, a.w(2), a.at<GLint>(3)); }
void h_glDrawBuffers(Args& a) { std::vector<GLenum> v(a.at<GLenum>(1), a.at<GLenum>(1) + a.w(0)); if (onDef(GL_DRAW_FRAMEBUFFER)) for (auto& x : v) if (x == GL_BACK) x = GL_COLOR_ATTACHMENT0; glDrawBuffers(v.size(), v.data()); }
void h_glReadBuffer(Args& a) { GLenum v = a.w(0); if (v == GL_BACK && onDef(GL_READ_FRAMEBUFFER)) v = GL_COLOR_ATTACHMENT0; glReadBuffer(v); }
// BB10 keeps colours in B,G,R,A order and uploads them that way. Some drivers accept that and then drop partial updates without
// an error, so it is tried once; where it does not work the bytes are put in R,G,B,A order on the way.
bool bgraWorks() {
    static int ok = -1; static std::mutex m; std::lock_guard<std::mutex> l(m); if (ok >= 0) return ok; GLint old, rf, al, rl; glGetIntegerv(GL_TEXTURE_BINDING_2D, &old); glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rf); glGetIntegerv(GL_UNPACK_ALIGNMENT, &al); glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rl);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); while (glGetError()) {} GLuint t, f; glGenTextures(1, &t); glBindTexture(GL_TEXTURE_2D, t); glTexImage2D(GL_TEXTURE_2D, 0, GL_BGRA_EXT, 4, 4, 0, GL_BGRA_EXT, GL_UNSIGNED_BYTE, nullptr); u8 px[16], out[4] = {}; for (int i = 0; i < 4; i++) { px[4 * i] = 10; px[4 * i + 1] = 20; px[4 * i + 2] = 200; px[4 * i + 3] = 255; }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 1, 2, 2, GL_BGRA_EXT, GL_UNSIGNED_BYTE, px); glGenFramebuffers(1, &f); glBindFramebuffer(GL_READ_FRAMEBUFFER, f); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t, 0); glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, out);
    ok = !glGetError() && out[0] == 200 && out[1] == 20 && out[2] == 10 && out[3] == 255; while (glGetError()) {} glBindFramebuffer(GL_READ_FRAMEBUFFER, rf); glDeleteFramebuffers(1, &f); glBindTexture(GL_TEXTURE_2D, old); glDeleteTextures(1, &t); glPixelStorei(GL_UNPACK_ALIGNMENT, al); glPixelStorei(GL_UNPACK_ROW_LENGTH, rl);
    logf("this GPU driver %s textures in BGRA order", ok ? "takes" : "mishandles"); return ok;
}
template <class F> void bgraUpload(const void* src, int w, int h, F go) {
    if (!src || w <= 0 || h <= 0) { go(src); return; } if (C && C->bound[2]) { logf("BGRA upload from a buffer object is not converted"); go(src); return; }
    GLint al, rl, sr, sp; glGetIntegerv(GL_UNPACK_ALIGNMENT, &al); glGetIntegerv(GL_UNPACK_ROW_LENGTH, &rl); glGetIntegerv(GL_UNPACK_SKIP_ROWS, &sr); glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &sp); size_t stride = ((size_t)(rl ? rl : w) * 4 + al - 1) / al * al;
    static thread_local std::vector<u8> tmp; tmp.resize((size_t)w * h * 4); const u8* s = (const u8*)src + sr * stride + sp * 4; for (int y = 0; y < h; y++) swizzle(tmp.data() + (size_t)y * w * 4, s + y * stride, w, false);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4); glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0); go(tmp.data()); glPixelStorei(GL_UNPACK_ALIGNMENT, al); glPixelStorei(GL_UNPACK_ROW_LENGTH, rl); glPixelStorei(GL_UNPACK_SKIP_ROWS, sr); glPixelStorei(GL_UNPACK_SKIP_PIXELS, sp);
}
void h_glTexImage2D(Args& a) {
    const void* p = vptr<void>(a, 8, 2); if (a.w(6) == GL_BGRA_EXT && a.w(7) == GL_UNSIGNED_BYTE && !bgraWorks()) { bgraUpload(p, a.w(3), a.w(4), [&](const void* q) { glTexImage2D(a.w(0), a.w(1), GL_RGBA, a.w(3), a.w(4), a.w(5), GL_RGBA, GL_UNSIGNED_BYTE, q); }); return; }
    glTexImage2D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), p);
}
void h_glTexSubImage2D(Args& a) {
    const void* p = vptr<void>(a, 8, 2); if (a.w(6) == GL_BGRA_EXT && a.w(7) == GL_UNSIGNED_BYTE && !bgraWorks()) { bgraUpload(p, a.w(4), a.w(5), [&](const void* q) { glTexSubImage2D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), GL_RGBA, GL_UNSIGNED_BYTE, q); }); return; }
    glTexSubImage2D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), p);
}
void h_glTexImage3D(Args& a) { glTexImage3D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), a.w(8), vptr<void>(a, 9, 2)); }
void h_glTexImage3DOES(Args& a) { h_glTexImage3D(a); }
void h_glTexSubImage3D(Args& a) { glTexSubImage3D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), a.w(8), a.w(9), vptr<void>(a, 10, 2)); }
void h_glTexSubImage3DOES(Args& a) { h_glTexSubImage3D(a); }
void h_glCompressedTexImage2D(Args& a) { glCompressedTexImage2D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), vptr<void>(a, 7, 2)); }
void h_glCompressedTexSubImage2D(Args& a) { glCompressedTexSubImage2D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), vptr<void>(a, 8, 2)); }
void h_glCompressedTexImage3D(Args& a) { glCompressedTexImage3D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), vptr<void>(a, 8, 2)); }
void h_glCompressedTexSubImage3D(Args& a) { glCompressedTexSubImage3D(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), a.w(6), a.w(7), a.w(8), a.w(9), vptr<void>(a, 10, 2)); }
void h_glReadPixels(Args& a) { glReadPixels(a.w(0), a.w(1), a.w(2), a.w(3), a.w(4), a.w(5), (void*)vptr<void>(a, 6, 3)); }
void h_glGetVertexAttribPointerv(Args& a) { void* p = nullptr; glGetVertexAttribPointerv(a.w(0), a.w(1), &p); uintptr_t v = (uintptr_t)p, b = (uintptr_t)a.m.base(); a.m.wr<u32>(a.w(2), v >= b && v < b + (1ull << 32) ? (u32)(v - b) : (u32)v); }
// Mapped buffers live outside guest memory, so the guest gets a copy that is written back on unmap.
void mapRange(Args& a, GLenum t, u32 off, u32 len, u32 acc) {
    if (!C) { a.ret(0); return; } u32 g = a.m.map(0, pageUp(std::max(len, 1u)), P_READ | P_WRITE, false, "gl buffer"); if (g && !(acc & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT))) if (void* h = glMapBufferRange(t, off, len, GL_MAP_READ_BIT)) { memcpy(a.m.host(g), h, len); glUnmapBuffer(t); } glGetError(); C->maps[t] = {g, off, len, acc, 0}; a.ret(g);
}
void putBack(Args& a, GLenum t, u32 off, u32 len) { auto& x = C->maps[t]; if (void* h = glMapBufferRange(t, x[1] + off, len, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_RANGE_BIT)) { memcpy(h, a.m.host(x[0] + off), len); glUnmapBuffer(t); } }
void h_glMapBufferRange(Args& a) { mapRange(a, a.w(0), a.w(1), a.w(2), a.w(3)); }
void h_glMapBufferOES(Args& a) { GLint n = 0; glGetBufferParameteriv(a.w(0), GL_BUFFER_SIZE, &n); mapRange(a, a.w(0), 0, n, GL_MAP_WRITE_BIT); }
void h_glFlushMappedBufferRange(Args& a) { if (C && C->maps.count(a.w(0))) putBack(a, a.w(0), a.w(1), a.w(2)); }
void h_glUnmapBuffer(Args& a) { GLenum t = a.w(0); auto i = C ? C->maps.find(t) : std::map<GLenum, std::array<u32, 5>>::iterator{}; if (!C || i == C->maps.end()) { a.ret(0); return; } auto x = i->second; if ((x[3] & GL_MAP_WRITE_BIT) && !(x[3] & GL_MAP_FLUSH_EXPLICIT_BIT)) putBack(a, t, 0, x[2]); a.m.unmap(x[0], pageUp(std::max(x[2], 1u))); C->maps.erase(t); a.ret(1); }
void h_glUnmapBufferOES(Args& a) { h_glUnmapBuffer(a); }
void h_glGetBufferPointerv(Args& a) { u32 v = 0; if (C) { auto i = C->maps.find(a.w(0)); if (i != C->maps.end()) v = i->second[0]; } a.m.wr<u32>(a.w(2), v); }
void h_glGetBufferPointervOES(Args& a) { h_glGetBufferPointerv(a); }
Img image(u32 id) { std::lock_guard<std::mutex> l(G); auto i = imgs.find(id); return i == imgs.end() ? Img{} : i->second; }
void h_glEGLImageTargetTexture2DOES(Args& a) {
    Img i = image(a.w(1)); GLenum t = a.w(0); if (i.raw) { xImageTarget(t, (GLeglImageOES)i.raw); return; } if (!i.b) { logf("%s uses an unknown image %x", a.t.p->exe.c_str(), a.w(1)); return; }
    { std::lock_guard<std::mutex> l(i.b->m); if (!i.b->gpu()) return; if (i.b->fence) xWaitSync(dpy, i.b->fence, 0); } xImageTarget(t, (GLeglImageOES)i.b->img); if ((i.b->usage & U_WRITE) && !i.b->gpuOwned && t == GL_TEXTURE_2D) upload(*i.b, 0, 0, i.b->w, i.b->h);
}
void h_glEGLImageTargetRenderbufferStorageOES(Args& a) { static auto f = (PFNGLEGLIMAGETARGETRENDERBUFFERSTORAGEOESPROC)eglGetProcAddress("glEGLImageTargetRenderbufferStorageOES"); Img i = image(a.w(1)); if (i.b) { std::lock_guard<std::mutex> l(i.b->m); if (!i.b->gpu()) return; i.b->flip = i.b->gpuOwned = true; } if (f) f(a.w(0), (GLeglImageOES)(i.raw ? i.raw : i.b ? i.b->img : nullptr)); }
u32 addSync(int pid, void* s) { std::lock_guard<std::mutex> l(G); u32 id = nextId++; syncs[id] = {pid, s}; return id; } void* sync(u32 id) { std::lock_guard<std::mutex> l(G); auto i = syncs.find(id); return i == syncs.end() ? nullptr : i->second.second; }
void h_glFenceSync(Args& a) { GLsync s = glFenceSync(a.w(0), a.w(1)); a.ret(s ? addSync(a.t.p->pid, s) : 0); }
void h_glClientWaitSync(Args& a) { a.ret(glClientWaitSync((GLsync)sync(a.w(0)), a.w(1), a.u64_(2))); }
void h_glWaitSync(Args& a) { glWaitSync((GLsync)sync(a.w(0)), a.w(1), a.u64_(2)); }
void h_glIsSync(Args& a) { a.ret(sync(a.w(0)) != nullptr); }
void h_glDeleteSync(Args& a) { if (void* s = sync(a.w(0))) { glDeleteSync((GLsync)s); std::lock_guard<std::mutex> l(G); syncs.erase(a.w(0)); } }
void h_glGetSynciv(Args& a) { glGetSynciv((GLsync)sync(a.w(0)), a.w(1), a.w(2), a.at<GLsizei>(3), a.at<GLint>(4)); }
void missing(const char* n) { logf("GL function %s has no bridge", n); }
// GLTRACE=program keeps the GL calls of that program's last frame, with errors, for the snapshot to print.
struct GlTrace { std::string exe; int pid = 0; bool on = false; std::vector<std::string> cur, last; std::mutex m; GlTrace() { if (const char* e = getenv("GLTRACE")) exe = e; } void add(const std::string& s) { cur.push_back(s); } } T;
// TEXDUMP=file,id,w,h saves a texture of the traced program every 20 frames.
void dumpTexture() {
    static const char* e = getenv("TEXDUMP"); static int n = 0; if (!e || n++ % 20) return; std::string f = e; size_t c = f.find(','); int id = 0, w = 0, h = 0; if (c == std::string::npos || sscanf(f.c_str() + c, ",%d,%d,%d", &id, &w, &h) != 3) return; f.resize(c);
    GLint old, pk; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old); glGetIntegerv(GL_PACK_ALIGNMENT, &pk); GLuint fb; glGenFramebuffers(1, &fb); glBindFramebuffer(GL_READ_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, id, 0); std::vector<u8> v((size_t)w * h * 4); glPixelStorei(GL_PACK_ALIGNMENT, 1);
    GLenum st = glCheckFramebufferStatus(GL_READ_FRAMEBUFFER); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, v.data()); GLenum er = glGetError(); size_t any = 0; for (size_t i = 3; i < v.size(); i += 4) any += v[i] != 0; logf("texture %d: status %x error %x, %zu of %zu pixels not transparent", id, st, er, any, v.size() / 4); for (size_t i = 3; i < v.size(); i += 4) v[i] = 255;
    glPixelStorei(GL_PACK_ALIGNMENT, pk); glBindFramebuffer(GL_READ_FRAMEBUFFER, old); glDeleteFramebuffers(1, &fb); if (FILE* o = fopen(f.c_str(), "wb")) { s32 d[2] = {w, h}; fwrite(d, 4, 2, o); fwrite(v.data(), 1, v.size(), o); fclose(o); }
}
void traceSwap(Args& a) { if (T.exe.empty() || a.t.p->exe.find(T.exe) == std::string::npos) return; dumpTexture(); T.on = true; T.pid = a.t.p->pid; std::lock_guard<std::mutex> l(T.m); if (T.cur.size() > 40) T.last.swap(T.cur); T.cur.clear(); }
void traceCall(Args& a, int n) {
    std::string s; char b[64]; for (int i = 0; i < 9; i++) { u32 v = a.w(i); float f; memcpy(&f, &v, 4); if ((v & 0x7f800000) > 0x38000000 && (v & 0x7f800000) < 0x4a000000) snprintf(b, sizeof b, " %.4g", f); else snprintf(b, sizeof b, " %x", v); s += b; }
    if (!strncmp(kGl[n], "glDraw", 6)) { GLint pr = 0, tx = 0, fb = 0, vp[4], bl = 0, cm[4], sb[4]; glGetIntegerv(GL_CURRENT_PROGRAM, &pr); glGetIntegerv(GL_TEXTURE_BINDING_2D, &tx); glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fb); glGetIntegerv(GL_VIEWPORT, vp); glGetIntegerv(GL_BLEND, &bl); glGetIntegerv(GL_COLOR_WRITEMASK, cm); glGetIntegerv(GL_SCISSOR_BOX, sb);
        char c[240]; snprintf(c, sizeof c, " | prog %d tex %d fbo %d view %d,%d %dx%d blend %d mask %d%d%d%d scissor %d (%d,%d %dx%d) stencil %d depth %d", pr, tx, fb, vp[0], vp[1], vp[2], vp[3], bl, cm[0], cm[1], cm[2], cm[3], glIsEnabled(GL_SCISSOR_TEST), sb[0], sb[1], sb[2], sb[3], glIsEnabled(GL_STENCIL_TEST), glIsEnabled(GL_DEPTH_TEST)); s += c; }
    T.add(std::string(kGl[n]) + s);
}
void glCall(Args& a, int i) {
    // GLERR logs every failing call, and texture uploads, of all programs.
    static const bool errs = getenv("GLERR") != nullptr; bool on = T.on && a.t.p->pid == T.pid; u32 sv[9]; if (errs) for (int q = 0; q < 9; q++) sv[q] = a.w(q);
    if (errs) { static std::map<std::pair<int, int>, int> n; static std::mutex m; std::lock_guard<std::mutex> l(m); int& c = n[{a.t.p->pid, i}]; if (c++ < 3 && !strstr(kGl[i], "Uniform") && !strstr(kGl[i], "Shader") && !strstr(kGl[i], "Attrib")) logf("GLUSE %d.%d %s(%x,%x,%x,%x,%x,%x)", a.t.p->pid, a.t.tid, kGl[i], sv[0], sv[1], sv[2], sv[3], sv[4], sv[5]); }
    struct After { bool on; int pid, i; const u32* sv; const u8* gp; ~After() { if (!on && !errs) return; GLenum e = glGetError(); if (e && on) { char b[32]; snprintf(b, sizeof b, "  error %x", e); T.add(b); }
        if (errs && (e || !strncmp(kGl[i], "glTexImage2D", 12) || !strncmp(kGl[i], "glTexSubImage", 13) || !strncmp(kGl[i], "glTexStorage", 12))) { static std::map<std::string, int> seen; static std::mutex m; std::lock_guard<std::mutex> l(m); char b[64]; snprintf(b, sizeof b, "%d %s %x %x", pid, kGl[i], e, sv[6]); if (seen[b]++ < 40) { GLint t2 = 0; glGetIntegerv(GL_TEXTURE_BINDING_2D, &t2); size_t back = 0; if (!strncmp(kGl[i], "glTexSubImage2D", 15)) { GLint old; glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &old); GLuint fb; glGenFramebuffers(1, &fb); glBindFramebuffer(GL_READ_FRAMEBUFFER, fb); glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t2, 0); std::vector<u8> v((size_t)sv[4] * sv[5] * 4); glReadPixels(sv[2], sv[3], sv[4], sv[5], GL_RGBA, GL_UNSIGNED_BYTE, v.data()); for (u8 x : v) back += x != 0; glBindFramebuffer(GL_READ_FRAMEBUFFER, old); glDeleteFramebuffers(1, &fb); glGetError(); } size_t nz = 0; if (sv[8] && !strncmp(kGl[i], "glTexSubImage2D", 15) && sv[7] == 0x1401 && gp) { const u8* q = gp + sv[8]; for (size_t k = 0; k < (size_t)sv[4] * sv[5] * (sv[6] == 0x80e1 || sv[6] == 0x1908 ? 4 : 1); k++) nz += q[k] != 0; } logf("   %zu bytes set, %zu in the texture", nz, back); logf("GLERR %d %s(%x,%x,%x,%x,%x,%x,%x,%x,%x) tex %d error %x", pid, kGl[i], sv[0], sv[1], sv[2], sv[3], sv[4], sv[5], sv[6], sv[7], sv[8], t2, e); } } } } after{on, a.t.p->pid, i, sv, a.m.base()}; if (on) traceCall(a, i);
    switch (i) {
#define GL_CASES
#include "../gen/gles.inc"
#undef GL_CASES
    }
}

// ---- driver calls
u32 bufCreate(Args& a) {
    struct { s32 w, h, fmt, usage, flags, fd; u64 off; u32 size, pad; u64 paddr; s32 stride, stride2; u32 vaddr; } im = a.m.rd<decltype(im)>(a.w(0)); auto b = std::make_shared<Buf>(); b->w = im.w; b->h = im.h; b->fmt = im.fmt; b->usage = im.usage; b->stride = im.stride; b->size = im.size; b->pid = a.t.p->pid;
    for (auto& [at, r] : a.m.regions()) if (at <= im.vaddr && im.vaddr < r.end && r.fd) { void* p = mmap(nullptr, im.size, PROT_READ | PROT_WRITE, MAP_SHARED, *r.fd, r.off + (im.vaddr - at)); if (p != MAP_FAILED) b->cpu = (u8*)p; }
    if (!b->cpu) { logf("window buffer %dx%d has no shared memory", b->w, b->h); return 0; } std::lock_guard<std::mutex> l(G); b->id = nextId++; bufs[b->id] = b; return b->id;
}
u32 eventWait(Args& a) {
    s64 left = (s64)a.u64_(2); u64 end = left < 0 ? ~0ull : monoNs() + left; std::unique_lock<std::mutex> l(R.em);
    for (;;) { if (!R.events.empty()) { Event e = R.events.front(); R.events.pop_front(); a.m.wr(a.w(0), e); return 1; } u64 n = monoNs(); if (n >= end || a.t.kill || a.t.cancel || a.t.p->dying) return 0; R.ecv.wait_for(l, std::chrono::nanoseconds(std::min<u64>(end - n, 50000000))); }
}
void vsync(Args&) { const u64 per = 16666667; u64 n = monoNs(); struct timespec ts; u64 at = (n / per + 1) * per; ts.tv_sec = at / 1000000000; ts.tv_nsec = at % 1000000000; clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, nullptr); }
void present(Args& a) {
    u32 n = std::min(a.w(1), 16u); std::vector<Layer> v(n); for (u32 i = 0; i < n; i++) v[i] = a.m.rd<Layer>(a.w(0) + i * sizeof(Layer)); std::vector<BufP> h; for (auto& y : v) h.push_back(buf(y.buf));
    R.show(std::move(v), std::move(h));
}
u32 ctxCreate(Args& a) {
    initEgl(); int v = a.w(0); EGLContext sh = EGL_NO_CONTEXT; if (a.w(1)) { std::lock_guard<std::mutex> l(G); auto i = ctxs.find(a.w(1)); if (i != ctxs.end()) sh = i->second->c; } EGLint at[] = {EGL_CONTEXT_CLIENT_VERSION, v < 2 ? 1 : 3, EGL_NONE}; EGLContext c = eglCreateContext(dpy, cfg8888, sh, at); if (c == EGL_NO_CONTEXT) { logf("cannot create a GLES %d context: %x", v, eglGetError()); return 0; }
    auto x = std::make_shared<Ctx>(); x->pid = a.t.p->pid; x->version = v; x->c = c; const char* ex = eglQueryString(dpy, EGL_EXTENSIONS); if (!ex || !strstr(ex, "EGL_KHR_surfaceless_context")) { EGLint pa[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE}; x->pb = eglCreatePbufferSurface(dpy, cfg8888, pa); } std::lock_guard<std::mutex> l(G); u32 id = nextId++; ctxs[id] = x; return id;
}
void swap(Args& a) { std::shared_ptr<Surf> s; { std::lock_guard<std::mutex> l(G); auto i = surfs.find(a.w(0)); if (i != surfs.end()) s = i->second; } if (s) finishFrame(*s); }
// Holds a program that draws faster than the display shows: at most one of its frames per refresh, the rhythm set by the compositor.
void pace(Args& a) {
    std::shared_ptr<Surf> s; { std::lock_guard<std::mutex> l(G); auto i = surfs.find(a.w(0)); if (i != surfs.end()) s = i->second; } if (!s) return;
    u64 end = s->at + 16666667ull * std::min(a.w(1), 4u); { std::unique_lock<std::mutex> l(R.em); while (R.frames == s->shown && !a.t.kill) { u64 n = monoNs(); if (n >= end) break; R.ecv.wait_for(l, std::chrono::nanoseconds(end - n)); } } s->shown = R.frames; s->at = monoNs();
}
u32 target(Args& a) { std::shared_ptr<Surf> s; { std::lock_guard<std::mutex> l(G); auto i = surfs.find(a.w(0)); if (i != surfs.end()) s = i->second; } BufP b = buf(a.w(1)); if (!s || !b) return 0; if (b->w != s->w || b->h != s->h) { s->w = b->w; s->h = b->h; if (C) { auto i = C->own.find(s->id); if (i != C->own.end()) { dropOwn(i->second); C->own.erase(i); } } } s->b = b; if (S == s) bindDefault(); return 1; }
u32 surfCreate(Args& a) { auto s = std::make_shared<Surf>(); s->pid = a.t.p->pid; s->w = a.w(0); s->h = a.w(1); s->depth = a.w(2); s->b = buf(a.w(3)); std::lock_guard<std::mutex> l(G); s->id = nextId++; surfs[s->id] = s; return s->id; }
u32 imageCreate(Args& a) { Img i{a.t.p->pid, nullptr}; if (a.w(0) == 0) { i.b = buf(a.w(1)); if (!i.b) return 0; } else { EGLint at[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE}; if (!C) return 0; i.raw = xCreateImage(dpy, C->c, a.w(0), (EGLClientBuffer)(uintptr_t)a.w(1), at); if (!i.raw) return 0; } std::lock_guard<std::mutex> l(G); u32 id = nextId++; imgs[id] = i; return id; }
void imageDestroy(u32 id) { std::lock_guard<std::mutex> l(G); auto i = imgs.find(id); if (i == imgs.end()) return; if (i->second.raw) xDestroyImage(dpy, i->second.raw); imgs.erase(i); }
}

void gpuSvc(Kernel& k, Thread& t) {
    Cpu& c = *t.cpu; Args a{k, t, c, t.p->mem}; u32 n = c.r(12); if (n >= 0x1000) { glCall(a, n - 0x1000); return; }
    switch (n) {
    case 0x100: a.ret(bufCreate(a)); break;
    case 0x101: { BufP b = buf(a.w(0)); std::lock_guard<std::mutex> l(G); bufs.erase(a.w(0)); break; }
    case 0x102: present(a); break;
    case 0x103: a.ret(eventWait(a)); break;
    case 0x104: vsync(a); break;
    case 0x105: { s32 v[5] = {W, H, MMW, MMH, 60}; memcpy(a.p(0), v, sizeof v); break; }
    case 0x106: { auto b = a.m.rd<Render::Blit>(a.w(2)); BufP s = buf(a.w(0)), d = buf(a.w(1)); R.post([=] { R.blit(s, d, b); }); break; }
    case 0x107: { auto r = a.m.rd<std::array<s32, 4>>(a.w(1)); BufP d = buf(a.w(0)); u32 col = a.w(2), al = a.w(3); R.post([=] { R.fill(d, r[0], r[1], r[2], r[3], col, al); }); break; }
    case 0x10f: logf("guest %d.%d: %s %x %x", a.t.p->pid, a.t.tid, a.m.str(a.w(0), 80).c_str(), a.w(1), a.w(2)); break;
    case 0x108: R.post([] { glFlush(); }); R.finish(); break;
    case 0x301: { std::lock_guard<std::mutex> g(k.K); u32 pid = 0; for (auto& [id, p] : k.procs) if (p->exe.find("sys.keyboard") != std::string::npos && !p->zombie) pid = id; a.ret(pid); break; }      // where the on-screen keyboard runs
    case 0x302: gpuKeyboard = (int)a.w(0); break;
    case 0x310: a.ret(audioOpen(a.t.p->pid, a.w(0), a.w(1), a.w(2), a.w(3))); break;      // sound: see audio.h
    case 0x311: { u32 at = a.w(1), len = std::min(a.w(2), 1u << 20); a.ret(a.m.check(at, len, P_READ) ? audioWrite(a.t.p->pid, a.w(0), a.m.host<u8>(at), len, a.w(3)) : -14); break; }
    case 0x312: audioControl(a.t.p->pid, a.w(0), a.w(1)); break;
    case 0x300: { InputEvent e; bool ok = inputWait(e, 1000); if (ok) a.m.wr(a.w(0), e); a.ret(ok); break; }
    case 0x200: a.ret(ctxCreate(a)); break;
    case 0x201: { std::shared_ptr<Ctx> x; { std::lock_guard<std::mutex> l(G); auto i = ctxs.find(a.w(0)); if (i != ctxs.end()) { x = i->second; ctxs.erase(i); } } if (x) { eglDestroyContext(dpy, x->c); if (x->pb) eglDestroySurface(dpy, x->pb); } break; }
    case 0x202: a.ret(makeCurrent(a.w(0), a.w(1))); break;
    case 0x203: a.ret(surfCreate(a)); break;
    case 0x204: { std::lock_guard<std::mutex> l(G); surfs.erase(a.w(0)); break; }
    case 0x205: swap(a); break;
    case 0x206: traceSwap(a); a.ret(target(a)); break;
    case 0x20e: pace(a); break;
    case 0x207: a.ret(imageCreate(a)); break;
    case 0x208: imageDestroy(a.w(0)); break;
    case 0x209: { EGLSyncKHR s = xCreateSync(dpy, EGL_SYNC_FENCE_KHR, nullptr); a.ret(s ? addSync(t.p->pid, s) : 0); break; }
    case 0x20a: { u64 to = a.u64_(2); a.ret(xClientWaitSync(dpy, (EGLSyncKHR)sync(a.w(0)), a.w(1), to)); break; }
    case 0x20b: if (void* s = sync(a.w(0))) { xDestroySync(dpy, (EGLSyncKHR)s); std::lock_guard<std::mutex> l(G); syncs.erase(a.w(0)); } break;
    case 0x20c: { EGLint v = 0; xSyncAttrib(dpy, (EGLSyncKHR)sync(a.w(0)), a.w(1), &v); a.ret(v); break; }
    case 0x20d: if (S) finishFrame(*S); glFinish(); break;
    default: logf("%s calls unknown GPU function %x", t.p->exe.c_str(), n); a.ret(0);
    }
}
std::atomic<int> gpuKeyboard{0};
void gpuConfigure(int w, int h, int mw, int mh) { W = w; H = h; MMW = mw; MMH = mh; }
void gpuSetWindow(ANativeWindow* w) { audioMute(!w); if (w) ANativeWindow_acquire(w); R.post([w] { R.setWindow(w); }); if (!w) R.finish(); }
void gpuThreadExit() { if (C) { eglMakeCurrent(dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); C = nullptr; S = nullptr; } if (dpy != EGL_NO_DISPLAY) eglReleaseThread(); }
void gpuProcessExit(int pid) {
    audioProcessExit(pid);
    std::vector<EGLContext> dead; std::lock_guard<std::mutex> l(G); for (auto i = ctxs.begin(); i != ctxs.end();) if (i->second->pid == pid) { dead.push_back(i->second->c); i = ctxs.erase(i); } else ++i; for (auto c : dead) eglDestroyContext(dpy, c);
    std::erase_if(surfs, [&](auto& x) { return x.second->pid == pid; }); for (auto i = imgs.begin(); i != imgs.end();) if (i->second.pid == pid) { if (i->second.raw) xDestroyImage(dpy, i->second.raw); i = imgs.erase(i); } else ++i; std::erase_if(bufs, [&](auto& x) { return x.second->pid == pid; }); std::erase_if(syncs, [&](auto& x) { return x.second.first == pid; });
}
bool gpuSnapshot(const std::string& path) {
    bool ok = false; if (!R.started) return false; R.post([&] { std::vector<u8> v((size_t)W * H * 4); glBindFramebuffer(GL_FRAMEBUFFER, R.sceneFbo); R.compose(W, H, false); glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, v.data()); if (FILE* f = fopen(path.c_str(), "wb")) { s32 d[2] = {W, H}; fwrite(d, 4, 2, f); fwrite(v.data(), 1, v.size(), f); fclose(f); ok = true; }
        // A second picture shows every buffer in a 6x6 grid, in the order they are listed.
        { std::lock_guard<std::mutex> l(T.m); for (auto& s : T.last) logf("GL %s", s.c_str()); }
        for (auto& s : R.recent) logf("recent: %s", s.c_str());
        for (size_t i = 0; i < R.scene.size(); i++) { auto& y = R.scene[i]; logf("layer %zu: buffer %u from %d,%d %dx%d at %d,%d %dx%d alpha %u blend %u turn %u pipeline %u", i, y.buf, y.sx, y.sy, y.sw, y.sh, y.dx, y.dy, y.dw, y.dh, y.alpha, y.transp, y.rot, y.pipeline); }
        std::vector<BufP> all; { std::lock_guard<std::mutex> l(G); for (auto& [id, b] : bufs) all.push_back(b); } glViewport(0, 0, W, H); glClearColor(.5f, 0, .5f, 1); glClear(GL_COLOR_BUFFER_BIT); int cw = W / 6, ch = H / 6; size_t n = 0;
        for (auto& b : all) { if (n >= 36) break; logf("tile %zu: buffer %u of %d, %dx%d format %d usage %x %s%s", n, b->id, b->pid, b->w, b->h, b->fmt, b->usage, b->gpuOwned ? "GPU " : "", b->flip ? "flipped" : ""); if (R.use(b, false)) { R.prepare(b, 0, 0, b->w, b->h); glDisable(GL_BLEND); R.quad(b, 0, 0, b->w, b->h, (float)(n % 6) * cw, (float)(n / 6) * ch, cw - 4.f, ch - 4.f, W, H, false, 1, 1.f, false); } n++; }
        glReadPixels(0, 0, W, H, GL_RGBA, GL_UNSIGNED_BYTE, v.data()); if (FILE* f = fopen((path + ".sheet").c_str(), "wb")) { s32 d[2] = {W, H}; fwrite(d, 4, 2, f); fwrite(v.data(), 1, v.size(), f); fclose(f); }
    }); R.finish(); return ok;
}
bool gpuAwake() { return R.lit; }
void gpuRate() { static u64 f, k; u64 a = R.frames, b = R.skipped; if (a != f || b != k) logf("rate: %llu shown, %llu replaced", (unsigned long long)(a - f), (unsigned long long)(b - k)); f = a; k = b; }
std::string gpuStats() { std::lock_guard<std::mutex> l(G); char b[200]; snprintf(b, sizeof b, "GPU: %zu buffers, %zu contexts, %llu frames, %llu blits, %llu fills, %llu frames replaced\n", bufs.size(), ctxs.size(), (unsigned long long)R.frames, (unsigned long long)R.blits, (unsigned long long)R.fills, (unsigned long long)R.skipped); return b; }
}
