// Shared by the guest driver libraries: types, the call into the runtime, and the few libc functions used.
typedef unsigned u32; typedef int s32; typedef unsigned long long u64; typedef unsigned char u8; typedef unsigned short u16; typedef __SIZE_TYPE__ size_t;
#define NULL ((void*)0)
#define API __attribute__((visibility("default")))
static inline u32 host(u32 op, u32 a, u32 b, u32 c, u32 d) { register u32 r0 __asm__("r0") = a, r1 __asm__("r1") = b, r2 __asm__("r2") = c, r3 __asm__("r3") = d, r12 __asm__("r12") = op; __asm__ volatile("svc #0x60" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r3), "r"(r12) : "memory", "cc"); return r0; }
void* calloc(size_t, size_t); void* malloc(size_t); void free(void*); void* memcpy(void*, const void*, size_t); void* memset(void*, int, size_t); int strcmp(const char*, const char*); size_t strlen(const char*); char* strstr(const char*, const char*); int snprintf(char*, size_t, const char*, ...);
int shm_open(const char*, int, int); int shm_unlink(const char*); int ftruncate(int, s32); void* mmap(void*, size_t, int, int, int, s32); int munmap(void*, size_t); int close(int); int getpid(void); int usleep(u32); int* __get_errno_ptr(void); void* dlopen(const char*, int); void* dlsym(void*, const char*); int slogf(int, int, const char*, ...);
int pthread_mutex_lock(void*); int pthread_mutex_unlock(void*); int pthread_key_create(u32*, void (*)(void*)); void* pthread_getspecific(u32); int pthread_setspecific(u32, const void*);
#define LOG(...) slogf(0x12c00008, 2, __VA_ARGS__)
// A window or pixmap buffer as the window server and libscreen describe it. paddr is the runtime's buffer number.
typedef struct { s32 w, h, format, usage, flags, fd; u64 offset; u32 size, r0; u64 paddr; s32 stride, stride2; u8* vaddr; s32 r1; void* egl; s32 planar[3]; s32 extra[8]; } Image;
