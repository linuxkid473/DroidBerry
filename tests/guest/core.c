// Freestanding ARMv7 test for the CPU core. svc 1: report(id, value). svc 2: exit(code).
typedef unsigned u32; typedef unsigned long long u64;
static void report(u32 id, u32 v) { register u32 a __asm__("r0") = id; register u32 b __asm__("r1") = v; __asm__ volatile("svc #1" :: "r"(a), "r"(b) : "memory"); }
static void leave(u32 c) { register u32 a __asm__("r0") = c; __asm__ volatile("svc #2" :: "r"(a)); for (;;) ; }
static u32 bss[4096]; static u32 data = 0x1234;
__attribute__((target("arm"), noinline)) static u32 armFn(u32 x) { return x * 3 + 1; }
__attribute__((noinline)) static u32 fib(u32 n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
void _start(void) {
    report(1, bss[4095] + data);
    report(2, armFn(5));                                   // Thumb to ARM and back
    u32 tls; __asm__ volatile("mrc p15,0,%0,c13,c0,3" : "=r"(tls)); report(3, tls);
    u32 c = 0; for (int i = 0; i < 1000; i++) __atomic_fetch_add(&c, 2, __ATOMIC_SEQ_CST); report(4, c);
    float f[4] = {1, 2, 3, 4}; __asm__ volatile("vld1.32 {q0},[%0]\n vadd.f32 q0,q0,q0\n vst1.32 {q0},[%0]" :: "r"(f) : "q0", "memory"); report(5, (u32)(f[0] + f[1] + f[2] + f[3]));
    volatile double d = 2; double s = 0; for (int i = 0; i < 100; i++) s += d / 4; report(6, (u32)s);
    report(7, fib(32));
    u32 h = 2166136261u; for (u32 i = 0; i < 100000000u; i++) h = (h ^ (i & 255)) * 16777619u; report(8, h);
    *(volatile u32*)0x10 = 1;                              // must arrive as a fault, not a crash
    leave(9);
}
