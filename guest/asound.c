// BlackBerry's libasound.so.2, replaced: programs play sound through the same calls, and the phone's speaker does the rest.
// Playback only. Recording and the mixer report that there is no such device.
#include "bb.h"
int open(const char*, int, ...);
typedef struct { int id, fd, rate, voices, format, fragment, fragments, nonblock; u32 played; } Pcm;
typedef struct { u32 *w; } Words;
// Where the fields sit in QNX's structures, in 32-bit words.
enum { P_CHANNEL = 0, P_MODE = 1, P_FORMAT = 7, P_RATE = 8, P_VOICES = 9, P_FRAGMENT = 122, P_FRAGMENTS = 124 };      // channel_params
enum { S_CHANNEL = 0, S_MODE = 1, S_INTERLEAVE = 2, S_FORMAT = 3, S_RATE = 4, S_VOICES = 5, S_FRAGMENT = 114, S_FRAGMENTS = 115 };   // channel_setup
#define GONE (-19)
static void say(const char* what, u32 a, u32 b) { host(0x10f, (u32)what, a, b, 0); }
static int opened(Pcm** h, int mode) {
    say("sound: open, mode", mode, 0);
    if (!h || (mode & 3) == 2) return GONE;      // no microphone
    Pcm* p = calloc(1, sizeof *p); if (!p) return -12;
    p->rate = 44100; p->voices = 2; p->format = 4; p->fragment = 4096; p->fragments = 4; p->fd = open("/dev/null", 1); p->nonblock = !!(mode & 0x8000); *h = p; return 0;
}
static void control(Pcm* p, int what) { if (p && p->id) host(0x312, p->id, what, 0, 0); }
// One card with one playback device. Programs (SDL among them) list these before they open anything.
API int snd_cards(void) { return 1; }
API int snd_cards_list(int* cards, int size, int* more) { int n = cards && size > 0; if (n) cards[0] = 0; if (more) *more = 1 - n; return n; }
static int name(char* b, u32 size) { if (!b || !size) return -22; const char* s = "DroidBerry"; u32 i = 0; for (; s[i] && i + 1 < size; i++) b[i] = s[i]; b[i] = 0; return 0; }
API int snd_card_get_name(int card, char* b, u32 size) { return card ? GONE : name(b, size); }
API int snd_card_get_longname(int card, char* b, u32 size) { return card ? GONE : name(b, size); }
API int snd_ctl_open(void** h, int card) { if (!h || card) return GONE; *h = calloc(1, 4); return *h ? 0 : -12; }
API int snd_ctl_close(void* h) { free(h); return 0; }
API int snd_ctl_hw_info(void* h, u32* info) { if (!h || !info) return -22; memset(info, 0, 24); info[2] = 1; return 0; }      // word 2: how many PCM devices
API int snd_pcm_open(Pcm** h, int card, int device, int mode) { return opened(h, mode); }
API int snd_pcm_open_name(Pcm** h, const char* name, int mode) { return opened(h, mode); }
API int snd_pcm_open_preferred(Pcm** h, int* card, int* device, int mode) { if (card) *card = 0; if (device) *device = 0; return opened(h, mode); }
API int snd_pcm_close(Pcm* p) { if (!p) return -22; control(p, 0); close(p->fd); free(p); return 0; }
API int snd_pcm_file_descriptor(Pcm* p, int channel) { return p ? p->fd : -22; }      // /dev/null: always ready, and the write itself waits
API int snd_pcm_nonblock_mode(Pcm* p, int on) { if (!p) return -22; p->nonblock = on; return 0; }
API int snd_pcm_info(Pcm* p, void* info) { if (info) memset(info, 0, 4); return p ? 0 : -22; }
API int snd_pcm_channel_info(Pcm* p, u32* info) {
    if (!p || !info) return -22; if (info[10]) return GONE;      // word 10: which direction
    info[17] = 1u << 0 | 1u << 1 | 1u << 4 | 1u << 12 | 1u << 19; info[18] = 254; info[19] = 4000; info[20] = 192000; info[21] = 1; info[22] = 2;
    info[23] = 65536; info[24] = 256; info[25] = 16384; info[26] = 4; return 0;
}
API int snd_pcm_plugin_info(Pcm* p, u32* info) { return snd_pcm_channel_info(p, info); }
API int snd_pcm_channel_params(Pcm* p, const u32* a) {
    if (!p || !a) return -22; if (a[P_CHANNEL]) return GONE;
    say("sound: asked for rate, channels", a[P_RATE], a[P_VOICES]); say("sound: asked for format, piece size", a[P_FORMAT], a[P_FRAGMENT]);
    int rate = a[P_RATE], voices = a[P_VOICES], format = a[P_FORMAT]; u32 fragment = a[P_MODE] == 1 ? a[P_FRAGMENT] : 0, n = a[P_FRAGMENTS];
    if (rate < 4000 || rate > 192000 || voices < 1 || voices > 8) return -22;
    control(p, 0); p->id = 0; p->rate = rate; p->voices = voices; p->format = format;
    p->fragment = fragment >= 64 && fragment <= 65536 ? fragment : 4096; p->fragments = n >= 1 && n <= 32 ? n : 4; return 0;
}
API int snd_pcm_plugin_params(Pcm* p, const u32* a) { return snd_pcm_channel_params(p, a); }
API int snd_pcm_channel_setup(Pcm* p, u32* s) {
    if (!p || !s) return -22; if (s[S_CHANNEL]) return GONE;
    s[S_MODE] = 1; s[S_INTERLEAVE] = 1; s[S_FORMAT] = p->format; s[S_RATE] = p->rate; s[S_VOICES] = p->voices; s[S_FRAGMENT] = p->fragment; s[S_FRAGMENTS] = p->fragments; return 0;
}
API int snd_pcm_plugin_setup(Pcm* p, u32* s) { return snd_pcm_channel_setup(p, s); }
API int snd_pcm_channel_status(Pcm* p, u32* s) { if (!p || !s) return -22; if (s[0]) return GONE; s[1] = 1; s[2] = 3; s[3] = p->played; return 0; }   // running
API int snd_pcm_plugin_status(Pcm* p, u32* s) { return snd_pcm_channel_status(p, s); }
API int snd_pcm_write(Pcm* p, const void* data, u32 bytes) {
    if (!p) return -22;
    if (!p->id) { int id = (int)host(0x310, p->rate, p->voices, p->format, p->fragment); if (id < 0) return id; p->id = id; }
    int n = (int)host(0x311, p->id, (u32)data, bytes, p->nonblock);
    if (n > 0) p->played += n; else if (!n && bytes && p->nonblock) { *__get_errno_ptr() = 11; return -11; }
    return n;
}
API int snd_pcm_plugin_write(Pcm* p, const void* data, u32 bytes) { return snd_pcm_write(p, data, bytes); }
#define FOR_PLAYBACK(name, body) API int name(Pcm* p, int channel) { if (!p) return -22; if (channel) return GONE; body; return 0; }
FOR_PLAYBACK(snd_pcm_channel_prepare, )
FOR_PLAYBACK(snd_pcm_plugin_prepare, )
FOR_PLAYBACK(snd_pcm_channel_go, )
FOR_PLAYBACK(snd_pcm_channel_drain, control(p, 2))
FOR_PLAYBACK(snd_pcm_channel_flush, control(p, 2))
FOR_PLAYBACK(snd_pcm_plugin_flush, control(p, 2))
FOR_PLAYBACK(snd_pcm_channel_pause, control(p, 3))
FOR_PLAYBACK(snd_pcm_channel_resume, control(p, 4))
#define PLAYBACK(name, body) API int name(Pcm* p) { if (!p) return -22; body; return 0; }
PLAYBACK(snd_pcm_playback_prepare, )
PLAYBACK(snd_pcm_playback_go, )
PLAYBACK(snd_pcm_playback_drain, control(p, 2))
PLAYBACK(snd_pcm_plugin_playback_drain, control(p, 2))
PLAYBACK(snd_pcm_playback_flush, control(p, 2))
PLAYBACK(snd_pcm_playback_pause, control(p, 3))
PLAYBACK(snd_pcm_playback_resume, control(p, 4))
// Settings of BlackBerry's converters and audio manager that make no difference here.
API int snd_pcm_plugin_set_disable(Pcm* p, u32 mask) { return 0; }
API int snd_pcm_plugin_set_enable(Pcm* p, u32 mask) { return 0; }
API int snd_pcm_plugin_set_src_method(Pcm* p, int a) { return 0; }
API int snd_pcm_plugin_set_src_mode(Pcm* p, int a, int b) { return 0; }
API int snd_pcm_plugin_update_src(Pcm* p, void* s, int a) { return 0; }
API int snd_pcm_plugin_set_voice_conversion(Pcm* p, int channel, void* c) { return 0; }
API int snd_pcm_plugin_reset_voice_conversion(Pcm* p, int channel) { return 0; }
API int snd_pcm_plugin_set_best_fit_voices(Pcm* p, int a) { return 0; }
API int snd_pcm_set_audioman_handle(Pcm* p, u32 h) { return 0; }
API int snd_pcm_set_audioman_handle_type(Pcm* p, u32 h) { return 0; }
// About sample formats.
static int bits(int f) { return f < 0 ? -22 : f <= 1 ? 8 : f <= 5 ? 16 : f <= 9 ? 24 : f <= 13 ? 32 : f == 19 || f == 20 ? 32 : f == 22 || f == 23 ? 64 : -22; }
API int snd_pcm_format_width(int f) { return bits(f); }
API int snd_pcm_format_physical_width(int f) { int b = bits(f); return b == 24 ? 32 : b; }
API int snd_pcm_format_size(int f, u32 samples) { int b = bits(f); return b < 0 ? b : (int)((b == 24 ? 4 : b / 8) * samples); }
API int snd_pcm_format_signed(int f) { return f == 1 || f == 4 || f == 5 || f == 8 || f == 9 || f == 12 || f == 13; }
API int snd_pcm_format_unsigned(int f) { return f == 0 || f == 2 || f == 3 || f == 6 || f == 7 || f == 10 || f == 11; }
API int snd_pcm_format_linear(int f) { return f >= 0 && f <= 13; }
API int snd_pcm_format_little_endian(int f) { return f == 2 || f == 4 || f == 6 || f == 8 || f == 10 || f == 12 || f == 19 || f == 22; }
API const char* snd_pcm_get_format_name(int f) { return f == 0 ? "Unsigned 8-bit" : f == 1 ? "Signed 8-bit" : f == 4 ? "Signed 16-bit Little Endian" : f == 12 ? "Signed 32-bit Little Endian" : f == 19 ? "Float Little Endian" : "Unknown"; }
API const char* snd_strerror(int e) { return e == GONE ? "No such device" : e == -22 ? "Invalid argument" : e == -11 ? "Resource temporarily unavailable" : "Sound error"; }
