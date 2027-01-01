// Runs one BB10 program from an unpacked firmware tree: boot [-t] ROOT PROGRAM [ARGS...]
#include "../native/src/bb10.h"
#include "../native/src/gpu.h"
#include "../native/src/input.h"
#include <sys/stat.h>
#include <unistd.h>
#include <signal.h>
#include <malloc.h>
#include <thread>
int main(int c, char** v) {
    sigset_t s; sigemptyset(&s); sigaddset(&s, SIGTERM); pthread_sigmask(SIG_BLOCK, &s, nullptr);
    int a = 1; static q::Kernel k; if (const char* f = getenv("TRACE")) k.traceExe = f; if (a < c && std::string(v[a]) == "-t") { k.trace = true; a++; } if (c - a < 2) return 2;
    std::string root = v[a++]; q::bb10Setup(k, root); std::thread([s] { int g; sigwait(&s, &g); if (const char* sn = getenv("SNAP")) q::gpuSnapshot(sn); fprintf(stderr, "%s", q::gpuStats().c_str()); fprintf(stderr, "%s", k.report().c_str()); if (getenv("MEMINFO")) malloc_info(0, stderr); fflush(nullptr); _exit(124); }).detach();
    std::vector<std::string> args(v + a, v + c), env = q::bb10Env();
    if (getenv("LD_DEBUG")) env.push_back(std::string("LD_DEBUG=") + getenv("LD_DEBUG"));
    if (const char* f = getenv("INPUT")) std::thread([f] { for (;;) { FILE* s = fopen(f, "r"); if (!s) { usleep(50000); continue; } char b[512]; std::vector<std::string> v; while (fgets(b, sizeof b, s)) v.push_back(b); fclose(s); unlink(f); for (auto& x : v) q::inputCommand(x.c_str()); } }).detach();     // test input: a file that is read, then removed
    int pid = k.spawn(args[0], args, env, nullptr); if (pid < 0) { fprintf(stderr, "cannot start: error %d\n", -pid); return 1; }
    int r = k.waitFor(pid); fflush(nullptr); _exit(r);
}
