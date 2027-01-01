#include "audio.h"
#include "kernel.h"
#include <aaudio/AAudio.h>
#include <algorithm>
#include <atomic>
#include <unistd.h>

namespace q {
namespace {
struct Stream {
    std::mutex m; AAudioStream* s = nullptr; int pid = 0, rate = 0, voices = 0, format = 0, out = 0, fragment = 0; bool started = false;
    void drop() { if (s) AAudioStream_close(s); s = nullptr; started = false; }
    ~Stream() { drop(); }
    bool open() {
        if (s) return true; AAudioStreamBuilder* b; if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) return false;
        const int frames = std::max(fragment * 4, rate / 5);
        AAudioStreamBuilder_setSampleRate(b, rate); AAudioStreamBuilder_setChannelCount(b, out); AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT); AAudioStreamBuilder_setBufferCapacityInFrames(b, frames);
        const aaudio_result_t r = AAudioStreamBuilder_openStream(b, &s); AAudioStreamBuilder_delete(b);
        if (r != AAUDIO_OK) { logf("sound: cannot open %d Hz, %d channels: %s", rate, out, AAudio_convertResultToText(r)); s = nullptr; return false; }
        AAudioStream_setBufferSizeInFrames(s, std::max(fragment * 2, rate / 12)); return true;      // 80 ms or two of the program's pieces: no crackle, little delay
    }
};
using StreamP = std::shared_ptr<Stream>;
std::mutex G; std::map<int, StreamP> streams; int nextId = 1; std::atomic<bool> muted{false};
StreamP find(int pid, int id) { std::lock_guard<std::mutex> l(G); auto i = streams.find(id); return i != streams.end() && i->second->pid == pid ? i->second : nullptr; }
int sampleBytes(int f) { switch (f) { case 0: case 1: return 1; case 2: case 4: return 2; case 10: case 12: case 19: return 4; default: return 0; } }
float sample(const u8* p, int f) {
    u16 h; u32 w; switch (f) {
    case 0: return (p[0] - 128) / 128.f; case 1: return (signed char)p[0] / 128.f;
    case 2: memcpy(&h, p, 2); return (h - 32768) / 32768.f; case 4: memcpy(&h, p, 2); return (short)h / 32768.f;
    case 10: memcpy(&w, p, 4); return (float)((w - 2147483648.0) / 2147483648.0); case 12: memcpy(&w, p, 4); return (float)((int)w / 2147483648.0);
    default: float x; memcpy(&x, p, 4); return x;
    }
}
}
int audioOpen(int pid, int rate, int voices, int format, int fragment) {
    if (rate < 4000 || rate > 192000 || voices < 1 || voices > 8 || !sampleBytes(format)) { logf("sound: unsupported stream, %d Hz, %d channels, format %d", rate, voices, format); return -22; }
    auto s = std::make_shared<Stream>(); s->pid = pid; s->rate = rate; s->voices = voices; s->out = std::min(voices, 2); s->format = format; s->fragment = std::clamp(fragment / (voices * sampleBytes(format)), 0, rate / 4);
    std::lock_guard<std::mutex> l(G); if (streams.size() >= 64) return -24; const int id = nextId++; streams[id] = s; logf("sound: %d plays %d Hz, %d channels, format %d", pid, rate, voices, format); return id;
}
int audioWrite(int pid, int id, const u8* data, u32 bytes, bool nonblock) {
    StreamP x = find(pid, id); if (!x) return -9; std::lock_guard<std::mutex> l(x->m);
    const int step = sampleBytes(x->format), frame = step * x->voices; const u32 frames = bytes / frame;
    if (muted) { if (x->started) { AAudioStream_requestPause(x->s); x->started = false; } usleep((useconds_t)std::min<u64>(frames * 1000000ull / x->rate, 500000)); return (int)(frames * frame); }
    float b[2048]; u32 done = 0; int reopened = 0;
    while (done < frames) {
        if (!x->open()) return -19;
        if (!x->started) { AAudioStream_requestStart(x->s); x->started = true; }
        const u32 n = std::min<u32>(frames - done, 1024);
        for (u32 i = 0; i < n; i++) for (int c = 0; c < x->out; c++) b[i * x->out + c] = sample(data + (done + i) * frame + c * step, x->format);
        const aaudio_result_t r = AAudioStream_write(x->s, b, (int)n, nonblock ? 0 : 500000000);
        if (r < 0) { x->drop(); if (reopened++) return -5; continue; }      // headphones came or went
        done += r; if (r < (int)n && (nonblock || r == 0)) break;
    }
    return (int)(done * frame);
}
void audioControl(int pid, int id, int what) {
    StreamP x = find(pid, id); if (!x) return;
    if (what == 0) { std::lock_guard<std::mutex> l(G); streams.erase(id); return; }
    std::lock_guard<std::mutex> l(x->m); if (!x->s) return;
    if (what == 1) x->drop();
    else if (what == 2) { const int64_t left = AAudioStream_getFramesWritten(x->s) - AAudioStream_getFramesRead(x->s); if (x->started && left > 0) usleep((useconds_t)std::min<int64_t>(left * 1000000 / x->rate, 1000000)); }
    else if (what == 3 && x->started) { AAudioStream_requestPause(x->s); x->started = false; }
    else if (what == 4 && !x->started) { AAudioStream_requestStart(x->s); x->started = true; }
}
void audioProcessExit(int pid) { std::lock_guard<std::mutex> l(G); std::erase_if(streams, [pid](auto& e) { return e.second->pid == pid; }); }
void audioMute(bool m) { muted = m; }
}
