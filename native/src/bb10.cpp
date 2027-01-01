#include "bb10.h"
#include "gpu.h"
#include <sys/stat.h>
#include <dirent.h>
#include <cstdio>
#include <cstring>
#ifdef __ANDROID__
#include <sys/system_properties.h>
#endif
namespace q {
// Seconds of the year at which a rule such as "M10.1.0/3" (month, week, weekday) or "J60" takes effect, in local time.
static s64 ruleAt(const char*& r, int year) {
    auto num = [&] { int v = 0; bool neg = *r == '-'; if (*r == '-' || *r == '+') r++; while (*r >= '0' && *r <= '9') v = v * 10 + *r++ - '0'; return neg ? -v : v; };
    bool leap = year % 4 == 0 && (year % 100 || year % 400 == 0); int day = 0; if (*r == ',') r++;
    if (*r == 'M') {
        r++; int m = num(), w = (r++, num()), d = (r++, num()); static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334, 365}; if (m < 1 || m > 12) return 0; int first = before[m - 1] + (leap && m > 2), len = before[m] - before[m - 1] + (leap && m == 2);
        s64 y = year - 1, jan1 = (1 + 365 * y + y / 4 - y / 100 + y / 400) % 7; day = (int)((d - (jan1 + first) % 7 + 7) % 7) + (w - 1) * 7; if (day >= len) day -= 7; day += first;
    } else if (*r == 'J') { r++; day = num(); if (!(leap && day >= 60)) day--; } else day = num();
    s64 t = 7200; if (*r == '/') { r++; bool neg = *r == '-'; if (neg) r++; t = num() * 3600; if (*r == ':') { r++; t += num() * 60; } if (*r == ':') { r++; t += num(); } if (neg) t = -t; } return (s64)day * 86400 + t;
}
// Today's zone files keep their data in a second, 64-bit part and give coming changes as a rule. BB10's libc is from 2014 and reads only the
// first, 32-bit part, so write that one: every change from 1970 to 2037.
static std::string oldZone(const std::string& f) {
    auto be = [&](size_t o, int n) { s64 v = o < f.size() && (f[o] & 0x80) ? -1 : 0; for (int i = 0; i < n; i++) v = v << 8 | (o + i < f.size() ? (u8)f[o + i] : 0); return v; }; if (f.size() < 44 || f.compare(0, 4, "TZif") || f[4] < '2') return f;
    auto size = [&](size_t h, int t) { return 44 + be(h + 32, 4) * (t + 1) + be(h + 36, 4) * 6 + be(h + 40, 4) + be(h + 28, 4) * (t + 4) + be(h + 24, 4) + be(h + 20, 4); }; size_t h = size(0, 4); if (h + 44 > f.size()) return f;
    size_t nt = be(h + 32, 4), ny = be(h + 36, 4), nc = be(h + 40, 4), at = h + 44, ix = at + nt * 8, ty = ix + nt, ch = ty + ny * 6; size_t end = h + size(h, 8); if (end > f.size() || !ny) return f;
    struct Type { s32 off; bool dst; std::string name; bool operator==(const Type&) const = default; }; std::vector<Type> types; std::vector<std::pair<s64, int>> changes; auto put = [&](Type t) { for (size_t i = 0; i < types.size(); i++) if (types[i] == t) return (int)i; types.push_back(t); return (int)types.size() - 1; };
    auto type = [&](size_t i) { return Type{(s32)be(ty + i * 6, 4), f[ty + i * 6 + 4] != 0, std::string(f.c_str() + ch + std::min<size_t>((u8)f[ty + i * 6 + 5], nc))}; };
    int start = -1; s64 last = 0; for (size_t i = 0; i < nt; i++) { s64 t = be(at + i * 8, 8); u8 k = f[ix + i]; if (k >= ny) return f; if (t < 0) { start = k; continue; } if (types.empty()) put(type(start < 0 ? 0 : start)); if (t < 0x7fffffff) changes.push_back({t, put(type(k))}); last = t; }
    if (types.empty()) put(type(start < 0 ? 0 : start));
    if (end < f.size() && f[end] == '\n') {
        std::string rule = f.substr(end + 1, f.find('\n', end + 1) - end - 1); const char* r = rule.c_str(); auto name = [&] { std::string n; if (*r == '<') { r++; while (*r && *r != '>') n += *r++; if (*r) r++; } else while (isalpha((u8)*r)) n += *r++; return n; };
        auto offset = [&] { int sign = -1, v[3] = {}; if (*r == '-' || *r == '+') sign = *r++ == '-' ? 1 : -1; for (int i = 0; i < 3; i++) { while (*r >= '0' && *r <= '9') v[i] = v[i] * 10 + *r++ - '0'; if (*r != ':') break; r++; } return sign * (v[0] * 3600 + v[1] * 60 + v[2]); };
        Type std, dst; std.name = name(); std.off = offset(); std.dst = false; if (*r) {
            dst.name = name(); dst.dst = true; dst.off = *r && *r != ',' ? offset() : std.off + 3600; const char* from = r; int a = put(std), b = put(dst);
            for (int y = 1970; y < 2038; y++) { r = from; s64 days = 365LL * (y - 1970) + (y - 1969) / 4, on = days * 86400 + ruleAt(r, y) - std.off, off = days * 86400 + ruleAt(r, y) - dst.off; std::pair<s64, int> two[] = {{on, b}, {off, a}}; if (off < on) std::swap(two[0], two[1]); for (auto& c : two) if (c.first > last && c.first < 0x7fffffff) changes.push_back(c); }
        } else if (changes.empty() && nt == 0) types[0] = std;
    }
    std::string chars, o; auto w32 = [&](s64 v) { for (int i = 3; i >= 0; i--) o += (char)(v >> i * 8); }; std::vector<int> names; for (auto& t : types) { size_t p = chars.find(t.name + '\0'); if (p == std::string::npos) { p = chars.size(); chars += t.name; chars += '\0'; } names.push_back((int)p); }
    if (types.size() > 20 || chars.size() > 50 || changes.size() > 370) return f; o = "TZif"; o.append(16, '\0'); for (size_t n : {size_t(0), size_t(0), size_t(0), changes.size(), types.size(), chars.size()}) w32((s64)n);
    for (auto& c : changes) w32(c.first); for (auto& c : changes) o += (char)c.second; for (size_t i = 0; i < types.size(); i++) { w32(types[i].off); o += (char)types[i].dst; o += (char)names[i]; } return o + chars;
}
// BB10's time zone files are not in the unpacked image. Android has them, and newer ones, in a single file: a header with the offsets
// of index, data and zone.tab, and an index of {name[40], start, length, unused}, all big-endian.
static void zoneFiles(const std::string& dir) {
    const std::string tz = "/apex/com.android.tzdata/etc/tz/"; std::vector<std::string> at{tz + "tzdata", "/system/usr/share/zoneinfo/tzdata"}; if (DIR* v = opendir((tz + "versioned").c_str())) { while (dirent* e = readdir(v)) if (e->d_name[0] != '.') at.insert(at.begin(), tz + "versioned/" + e->d_name + "/tzdata"); closedir(v); }      // newer phones number them
    std::string d; for (auto& p : at) { if (FILE* f = fopen(p.c_str(), "rb")) { char b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) d.append(b, n); fclose(f); break; } }
    if (d.size() < 24) return; auto be = [&](size_t o) { return o + 4 <= d.size() ? (u32)(u8)d[o] << 24 | (u32)(u8)d[o + 1] << 16 | (u32)(u8)d[o + 2] << 8 | (u8)d[o + 3] : 0; }; std::string ver(d.c_str(), strnlen(d.c_str(), 12)), have; ver += "-2"; if (FILE* f = fopen((dir + "/+VERSION").c_str(), "r")) { char b[32] = {}; if (fgets(b, sizeof b, f)) have = b; fclose(f); } if (have == ver) return;
    auto put = [&](const std::string& name, size_t at, size_t n) { if (at + n > d.size() || name.empty() || name[0] == '/' || name.find("..") != std::string::npos) return; for (size_t i = 0; (i = name.find('/', i)) != std::string::npos; i++) mkdir((dir + "/" + name.substr(0, i)).c_str(), 0755); if (FILE* f = fopen((dir + "/" + name).c_str(), "wb")) { std::string z = oldZone(d.substr(at, n)); fwrite(z.data(), 1, z.size(), f); fclose(f); } };
    u32 idx = be(12), data = be(16), tab = be(20); mkdir(dir.c_str(), 0755); for (size_t o = idx; o + 52 <= data; o += 52) put(std::string(d.c_str() + o, strnlen(d.c_str() + o, 40)), data + be(o + 40), be(o + 44)); if (tab < d.size()) put("zone.tab", tab, d.size() - tab); if (FILE* f = fopen((dir + "/+VERSION").c_str(), "w")) { fputs(ver.c_str(), f); fclose(f); }
}
static Device device;
void bb10Setup(Kernel& k, const std::string& root, Device d) {
    // millimetres of the real panels: the Passport's is 81 square, the Z10's 55 wide
    device = d; if (d.touch) gpuConfigure(d.w, d.h, 55, d.h * 55 / d.w);
    const std::string nav = d.touch ? "/base/etc/system/config/nav_phone.conf" : "/base/etc/system/config/nav_keypad.conf";
    k.init(root); mkdir((root + "/rw").c_str(), 0755); for (auto d : {"/var", "/var/log", "/var/tmp", "/accounts", "/var/run"}) mkdir((root + "/rw" + d).c_str(), 0755);
    zoneFiles(root + "/zone");
    k.layers = {{"/usr/share/zoneinfo", root + "/zone"}, {"/gpu", root + "/gpu"}, {"/base", root + "/os"}, {"/", root + "/user"}, {"/", root + "/boot"}, {"/", root + "/os"}};
    // Links that BB10's own startup scripts make on the phone, and the three libraries that lead to this phone's GPU.
    k.links = {
        {"/apps/sys.navigator", "/base/usr/hmi/sys.navigator"}, {"/apps/sys.systemtray", "/base/usr/hmi/sys.systemtray"},
        {"/apps/sys.airservices", "/base/usr/hmi/sys.airservices"}, {"/apps/sys.dialogservice", "/base/usr/hmi/sys.dialogservice"},
        {"/apps/sys.keyboard", "/base/usr/hmi/sys.keyboard"}, {"/db", "/accounts/1000/db"},
        {"/base/etc/system/config/nav.conf", nav}, {"/base/etc/system/config/homescreen_device_conf.conf", "/var/etc/homescreen.conf"},
        {"/etc/system/config/nav.conf", nav}, {"/etc/system/config/homescreen_device_conf.conf", "/var/etc/homescreen.conf"},
        {"/var/etc/default_personal", "/var/etc/default_order_personal"}, {"/var/etc/default_work", "/var/etc/default_order_work"},
        {"/var/etc/default_kids", "/var/etc/default_order_kids"}, {"/tmp", "/dev/shmem"},
        {"/bin/sh", "/proc/boot/ksh"}, {"/usr/lib/ldqnx.so.2", "/proc/boot/libc.so.3"},
        {"/base/lib/libasound.so.2", "/gpu/libasound.so.2"}, {"/lib/libasound.so.2", "/gpu/libasound.so.2"},
        {"/base/usr/lib/libEGL.so.1", "/gpu/libEGL.so.1"}, {"/base/usr/lib/libGLESv2.so.1", "/gpu/libGLESv2.so.1"},
        {"/base/usr/lib/libGLESv1_CM.so.1", "/gpu/libGLESv1_CM.so.1"}, {"/usr/lib/libGLESv1_CM.so.1", "/gpu/libGLESv1_CM.so.1"}, {"/usr/lib/libEGL.so.1", "/gpu/libEGL.so.1"}, {"/usr/lib/libGLESv2.so.1", "/gpu/libGLESv2.so.1"}};
    // Languages come as packages. Each lists the links its installer makes: "ln:assets/data/:/usr/share/imf/data". Text input waits for them.
    if (DIR* v = opendir((root + "/user/apps").c_str())) {
        while (dirent* e = readdir(v)) {
            std::string n = e->d_name; if (n.compare(0, 13, "sys.data.imf.")) continue; FILE* f = fopen((root + "/user/apps/" + n + "/assets/links").c_str(), "r"); if (!f) continue; char b[1024];
            while (fgets(b, sizeof b, f)) { std::string l = b; while (!l.empty() && isspace((u8)l.back())) l.pop_back(); size_t c = l.rfind(":/"); if (l.compare(0, 3, "ln:") || c == std::string::npos || c <= 3) continue; std::string from = l.substr(3, c - 3); while (!from.empty() && from.back() == '/') from.pop_back(); if (from.find("..") == std::string::npos) k.links[l.substr(c + 1)] = "/apps/" + n + "/" + from; }
            fclose(f);
        }
        closedir(v);
    }
}
// The phone's time zone, for boot.sh.
static std::string timeZone() {
#ifdef __ANDROID__
    char b[PROP_VALUE_MAX] = {}; __system_property_get("persist.sys.timezone", b); return b;
#else
    return "";
#endif
}
std::vector<std::string> bb10Env() { return {"PHONE_TZ=" + timeZone(), "SCREEN_W=" + std::to_string(device.w), "SCREEN_H=" + std::to_string(device.h), std::string("TOUCH=") + (device.touch ? "1" : ""), "SYSNAME=nto", "TERM=ansi", "HOME=/var", "PATH=/proc/boot:/base/bin:/base/sbin:/base/usr/bin:/base/usr/sbin", "GRAPHICS_ROOT=/gpu", "LD_LIBRARY_PATH=/gpu:/proc/boot:/base/lib:/base/usr/lib:/base/lib/dll:/base/usr/lib/qt4/lib", "MALLOC_ARENA_SIZE=16384"}; }
}
