#include "input.h"
#include "gpu.h"
#include "kernel.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <unistd.h>
namespace q {
static std::mutex m; static std::condition_variable cv; static std::deque<InputEvent> ev;
static void put(const InputEvent& e) {
    std::lock_guard<std::mutex> l(m);
    if (e.kind == 1 && e.v[0] == 101) for (auto i = ev.rbegin(); i != ev.rend() && i->kind == 1; ++i) if (i->v[1] == e.v[1]) { if (i->v[0] != 101) break; *i = e; return; }     // moves not fetched yet are replaced
    ev.push_back(e); cv.notify_one();
}
void inputTouch(int event, int finger, int x, int y) { put({1, {u32(event == 0 ? 100 : event == 1 ? 101 : 102), (u32)finger, (u32)x, (u32)y}}); }
void inputKey(u32 sym, bool down, u32 mods, u32 cap, bool repeat) { put({2, {sym, (down ? 1u : 0u) | (repeat ? 2u : 0u) | 0x40 | 0x80 | 0x20, mods, cap ? cap : sym, cap ? cap : sym}}); }
void inputBattery(int level, int state) { put({3, {(u32)level, (u32)state}}); }
void inputNetwork(int kind) { put({4, {(u32)kind}}); }
bool inputWait(InputEvent& e, int ms) { std::unique_lock<std::mutex> l(m); if (!cv.wait_for(l, std::chrono::milliseconds(ms), [] { return !ev.empty(); })) return false; e = ev.front(); ev.pop_front(); return true; }
void inputCommand(const char* s) {
    int a, b, c, d, t = 200; unsigned k; char f[256];
    if (sscanf(s, "tap %d %d", &a, &b) == 2) { inputTouch(0, 0, a, b); usleep(60000); inputTouch(2, 0, a, b); }
    else if (sscanf(s, "swipe %d %d %d %d %d", &a, &b, &c, &d, &t) >= 4) { int n = std::max(2, t / 8); inputTouch(0, 0, a, b); for (int i = 1; i <= n; i++) { usleep(8000); inputTouch(1, 0, a + (c - a) * i / n, b + (d - b) * i / n); } usleep(8000); inputTouch(2, 0, c, d); }
    else if (sscanf(s, "key %x", &k) == 1) { inputKey(k, true); usleep(30000); inputKey(k, false); }
    else if (!strncmp(s, "text ", 5)) for (const char* p = s + 5; *p && *p != '\n'; p++) { inputKey((u8)*p, true); usleep(30000); inputKey((u8)*p, false); usleep(30000); }
    else if (sscanf(s, "wait %d", &t) == 1) usleep(t * 1000);
    else if (sscanf(s, "snap %255s", f) == 1) logf("snapshot %s", gpuSnapshot(f) ? f : "failed");
}
}
