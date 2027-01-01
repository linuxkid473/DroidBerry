// What the Android app calls.
#include "bb10.h"
#include "gpu.h"
#include "input.h"
#include <android/native_window_jni.h>
#include <jni.h>
#include <malloc.h>
#include <sys/stat.h>
#include <unistd.h>
#include <thread>
using namespace q;
#ifdef PGO
extern "C" { void __llvm_profile_set_filename(const char*); int __llvm_profile_write_file(void); }
#endif
static std::string str(JNIEnv* e, jstring s) { const char* c = e->GetStringUTFChars(s, nullptr); std::string r = c; e->ReleaseStringUTFChars(s, c); return r; }
#define F(ret, name) extern "C" JNIEXPORT ret JNICALL Java_bb10_passport_Native_##name
F(void, start)(JNIEnv* e, jclass, jstring dir, jint w, jint h, jboolean touch) {
    static std::once_flag once; std::string root = str(e, dir);
    std::call_once(once, [&] { std::thread([root, d = Device{w, h, touch != 0}] { static Kernel k;
#ifdef PGO
        static std::string prof = root + "/pgo.profraw"; __llvm_profile_set_filename(prof.c_str());
#endif
        if (FILE* f = fopen((root + "/trace").c_str(), "r")) { char b[128] = {}; if (fgets(b, sizeof b, f)) k.traceExe = std::string(b, strcspn(b, "\n")); fclose(f); } bb10Setup(k, root, d); int p = k.spawn("/proc/boot/ksh", {"/proc/boot/ksh", "/gpu/boot.sh"}, bb10Env(), nullptr); if (p < 0) logf("BB10 cannot start: error %d", -p); const bool dbg = access((root + "/debug").c_str(), F_OK) == 0; if (dbg) { gpuLogFrames = true; k.stallWatch(); } for (int tick = 0;; tick++) { if (!dbg) sleep(5); if (tick % (dbg ? 100 : 4) == 0) mallopt(M_PURGE, 0); /* translating leaves a lot of free memory behind */ if (!dbg) continue; if (tick % 5 == 0) gpuRate(); std::string c = root + "/cmd"; if (FILE* s = fopen(c.c_str(), "r")) { char b[512]; std::vector<std::string> v; while (fgets(b, sizeof b, s)) v.push_back(b); fclose(s); unlink(c.c_str()); for (auto& x : v) if (x == "profile\n") {
#ifdef PGO
            __llvm_profile_write_file();
#endif
        } else if (x == "report\n") { if (FILE* o = fopen((root + "/report.txt").c_str(), "w")) { fprintf(o, "%s%s", gpuStats().c_str(), k.report().c_str()); fclose(o); } } else if (!x.compare(0, 6, "trace ")) { std::lock_guard<std::mutex> g(k.K); k.traceExe = x.substr(6, x.size() - 7); if (k.traceExe == "off") { k.traceExe.clear(); k.trace = false; } } else if (!x.compare(0, 3, "sh ")) k.spawn("/proc/boot/ksh", {"/proc/boot/ksh", "-c", "(" + x.substr(3, x.size() - 4) + ") > /var/tmp/out 2>&1; echo done >> /var/tmp/out"}, bb10Env(), nullptr); else inputCommand(x.c_str()); } usleep(200000); } }).detach(); });
}
F(void, surface)(JNIEnv* e, jclass, jobject s) { ANativeWindow* w = s ? ANativeWindow_fromSurface(e, s) : nullptr; gpuSetWindow(w); if (w) ANativeWindow_release(w); }
F(void, touch)(JNIEnv*, jclass, jint ev, jint id, jint x, jint y) { inputTouch(ev, id, x, y); }
F(void, key)(JNIEnv*, jclass, jint sym, jint cap, jint mods, jboolean down, jboolean repeat) { inputKey(sym, down, mods, cap, repeat); }
F(void, battery)(JNIEnv*, jclass, jint level, jint state) { inputBattery(level, state); }
F(void, network)(JNIEnv*, jclass, jint kind) { inputNetwork(kind); }
F(jboolean, awake)(JNIEnv*, jclass) { return gpuAwake(); }
F(jstring, importImage)(JNIEnv* e, jclass, jint fd, jstring dir, jobject cb) {
    jmethodID m = e->GetMethodID(e->GetObjectClass(cb), "progress", "(ILjava/lang/String;)Z");
    std::string r = fw::importImage(fd, str(e, dir), [&](int pc, const char* t) { jstring s = e->NewStringUTF(t); bool go = e->CallBooleanMethod(cb, m, pc, s); e->DeleteLocalRef(s); if (e->ExceptionCheck()) { e->ExceptionClear(); return false; } return go; }); return e->NewStringUTF(r.c_str());
}
F(jint, keyboard)(JNIEnv*, jclass) { return gpuKeyboard; }
