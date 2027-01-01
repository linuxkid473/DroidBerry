// Hands touches and keys from the phone to BB10's window server through screen_inject_event(). Runs as LD_PRELOAD in a sleeping process.
#include "bb.h"
int pthread_create(int*, const void*, void* (*)(void*), void*);
typedef struct { u32 kind, a, b, c, d, e, f, g; } In;      // kind 1: touch {event, finger, x, y}; kind 2: key {sym, flags, modifiers, scan, cap}
static struct { int (*ctx)(void**, int), (*ev)(void**), (*cpv)(void*, int, void**), (*civ)(void*, int, int*), (*set)(void*, int, const int*), (*setp)(void*, int, void**), (*setl)(void*, int, const long long*), (*inject)(void*, void*), (*send)(void*, void*, int); } sc;
int read(int, void*, unsigned); char* strstr(const char*, const char*);
int open(const char*, int, ...); int write(int, const void*, unsigned); int close(int); int access(const char*, int);
static void publish(const char* path, const char* text) { int f = open(path, 0x102, 0644); if (f < 0) { host(0x10f, (u32)"status not published, error", *__get_errno_ptr(), 0, 0); return; } write(f, text, strlen(text)); close(f); }
// The phone's battery, in the form that BlackBerry's battery manager publishes: level in percent, state 0 on battery, 1 plugged in, 2 charging.
static void battery(int level, int state) {
    char b[700]; for (int i = 0; i < 100 && access("/pps/system/BattMgr", 0); i++) usleep(100000);
    int n = snprintf(b, sizeof b, "BatteryInfo:json:{\"BatteryState\":\"READY\",\"ActiveBattery\":0,\"BatteryStatus\":[{\"BatteryName\":\"Battery\",\"BatteryPresent\":\"true\",\"BatteryId\":1,\"StateOfBattery\":\"OK\",\"StateOfCharge\":%d,\"StateOfHealth\":100,\"BatteryVoltage\":4000,\"BatteryAlert\":\"OK\",\"AverageCurrent\":0,\"Temperature\":25,\"CycleCount\":1,\"TimeToEmpty\":0,\"TimeToFull\":0,\"DesignCapacity\":3450,\"FullChargeCap\":3450}]}\nChargerInfo:json:{\"ChargerState\":\"READY\",\"ActiveCharger\":0,\"ChargerParams\":[{\"ChargerName\":\"%s\",\"ChargerStatus\":\"%s\",\"MaxInputCurrent\":%d,\"MaxChargeCurrent\":%d}]}\n", level, state ? "AC" : "NONE", state == 2 ? "CHARGING" : state ? "PLUGGED" : "NONE", state ? 1500 : 0, state ? 1500 : 0);
    (void)n; publish("/pps/system/BattMgr/status", b);
    snprintf(b, sizeof b, "dat:json:{\"battery\":{\"percentage\":%d,\"state\":\"%s\"}}\n", level, state == 2 ? "CHARGE" : state ? "PLUGGED" : "NONE"); publish("/pps/system/navigator/status/battery", b);      // the icon in the status bar
}
int mkdir(const char*, int);
// The phone's connection: 0 none, 1 Wi-Fi, 2 mobile. Apps look here before they try anything.
static void network(int kind) {
    char b[700]; const char *n = kind == 2 ? "msm0" : "bcm0", *yes = kind ? "yes" : "no", *t = kind ? "true" : "false"; for (int i = 0; i < 100 && access("/pps/services/networking", 0); i++) usleep(100000);
    mkdir("/pps/services/networking/interfaces", 0755); snprintf(b, sizeof b, "name::%s\ntype::%s\nup:b:%s\nconnected:b:%s\nip_ok::%s\nip4_ok::%s\nip6_ok::no\nip_address:json:[\"10.0.0.2\"]\nip_address_netmask:json:[\"255.255.255.0\"]\nnum_ip_addresses:n:1\nip_gateway:json:[\"10.0.0.1\"]\nnum_ip_gateways:n:1\nnameserver:json:[\"127.0.0.1\"]\nnum_nameservers:n:1\nmtu:n:1500\n", n, kind == 2 ? "cellular" : "wifi", t, t, yes, yes); char at[80]; snprintf(at, sizeof at, "/pps/services/networking/interfaces/%s", n); publish(at, b);
    snprintf(b, sizeof b, "default_interface::%s\ndefault_interface4::%s\nip_ok::%s\nip4_ok::%s\nip6_ok::no\ndefault_gateway:json:[\"10.0.0.1\"]\nnum_default_gateways:n:%d\nnameserver:json:[\"127.0.0.1\"]\nnum_nameservers:n:%d\n", kind ? n : "", kind ? n : "", yes, yes, kind != 0, kind != 0); publish("/pps/services/networking/status_public", b);
    snprintf(b, sizeof b, "dat:json:{\"wifi\":{\"state\":\"%s\",\"signal_strength_bars\":%d,\"name\":\"Wi-Fi\"}}\n", kind == 1 ? "connected" : "off", kind == 1 ? 4 : 0); publish("/pps/system/navigator/status/wifi", b);
}
// A touch-only phone's on-screen keyboard. screen_inject_event() gives touches to the program that has the focus, never to the
// keyboard lying over it, so touches that begin on the keys are sent to its process. It says itself whether and how high it is up.
// The height of the on-screen keyboard while it is up, 0 otherwise. The app is told too: it vibrates for touches on the keys.
// The window server knows whether the keyboard's window shows; /pps/system/keyboard/status does not always say (not on a Pixel).
// The window's number is not known beforehand, so it is looked for once and remembered.
static int keyboard(void) {
    static int win; int size = 0, pid = (int)host(0x301, 0, 0, 0, 0); char b[2048], at[64];
    for (int i = 0; pid && i <= 128; i++) {
        int w = i ? i : win, f, n; if (w <= 0) continue; snprintf(at, sizeof at, "/dev/screen/%d/win-%d/win-%d", pid, w, w); if ((f = open(at, 0)) < 0) continue;
        n = read(f, b, sizeof b - 1); close(f); win = w; if (n > 0) { b[n] = 0; if (strstr(b, "WIN_FLAG_VISIBLE")) size = 522; } break;      // 522 rows: the Z10 keyboard
    }
    host(0x302, size, 0, 0, 0); return size;
}
static int onKeys(int y) {
    static int height; if (!height) { int info[5] = {0}; host(0x105, (u32)info, 0, 0, 0); height = info[1]; }
    int size = keyboard(), pid = size > 0 && y >= height - size && y < height ? (int)host(0x301, 0, 0, 0, 0) : 0;
    if (y >= height / 2) host(0x10f, (u32)"touch in the lower half: keyboard height, sent to", size, pid, 0);
    return pid;
}
static void* run(void* z) {
    void *l = 0, *ctx = 0, *ev = 0, *dpy[8] = {0}; int n = 0, i, w = 1; while (!(l = dlopen("libscreen.so.1", 1))) usleep(200000);
    *(void**)&sc.ctx = dlsym(l, "screen_create_context"); *(void**)&sc.ev = dlsym(l, "screen_create_event"); *(void**)&sc.cpv = dlsym(l, "screen_get_context_property_pv"); *(void**)&sc.civ = dlsym(l, "screen_get_context_property_iv"); *(void**)&sc.set = dlsym(l, "screen_set_event_property_iv"); *(void**)&sc.setp = dlsym(l, "screen_set_event_property_pv"); *(void**)&sc.setl = dlsym(l, "screen_set_event_property_llv"); *(void**)&sc.inject = dlsym(l, "screen_inject_event"); *(void**)&sc.send = dlsym(l, "screen_send_event");
    while (sc.ctx(&ctx, 2)) usleep(200000); sc.ev(&ev); sc.civ(ctx, 59, &n); if (n > 0 && n <= 8) sc.cpv(ctx, 60, dpy);
    host(0x10f, (u32)"input ready, displays, first", n, (u32)dpy[0], 0); u32 seq = 0; int keys[32] = {0};      // per finger: the keyboard's process, if that is where it went down
    for (;;) {
        In e; int bad = 0; if (!host(0x300, (u32)&e, 0, 0, 0)) { keyboard(); continue; }
        if (e.kind == 3) { battery(e.a, e.b); continue; } if (e.kind == 4) { network(e.a); continue; }
        if (e.kind == 1) { int p[2] = {(int)e.c, (int)e.d}, one = 1, sz[2] = {20, 20}, pr = 1; bad |= sc.set(ev, 47, (int*)&e.a); bad |= sc.set(ev, 73, (int*)&e.b) << 1; bad |= sc.set(ev, 35, p) << 2; bad |= sc.set(ev, 41, p) << 3; seq++; sc.set(ev, 72, (int*)&seq); sc.set(ev, 40, sz); sc.set(ev, 75, &pr); }
        else { bad |= sc.set(ev, 47, (int[]){7}); bad |= sc.set(ev, 28, (int*)&e.a) << 1; bad |= sc.set(ev, 25, (int*)&e.b) << 2; bad |= sc.set(ev, 26, (int*)&e.c) << 3; sc.set(ev, 27, (int*)&e.d); sc.set(ev, 24, (int*)&e.e); }
        int to = 0; if (e.kind == 1) { if (e.a == 100) keys[e.b & 31] = onKeys((int)e.d); to = keys[e.b & 31]; if (e.a == 102) keys[e.b & 31] = 0; }
        if (e.kind == 1 && e.a == 102) keyboard();
        if (to ? sc.send(ctx, ev, to) : sc.inject(dpy[0], ev)) host(0x10f, (u32)"input refused: kind, error", e.kind, *__get_errno_ptr(), 0); static int said; if (bad && !said++) host(0x10f, (u32)"input property not taken", e.kind, bad, 0);
    }
    return 0;
}
__attribute__((constructor)) static void start(void) { int t; pthread_create(&t, 0, run, 0); }
