#include <stdint.h>
#include <stddef.h>

typedef unsigned long pthread_t;

int pthread_create(pthread_t *thread, const void *attr,
                   void *(*start_routine)(void *), void *arg);
int pthread_detach(pthread_t thread);
int usleep(unsigned int useconds);
int mprotect(void *addr, unsigned long len, int prot);
long sysconf(int name);
int open(const char *pathname, int flags, ...);
long read(int fd, void *buf, unsigned long count);
int close(int fd);
int __android_log_print(int prio, const char *tag, const char *fmt, ...);

#define PROT_READ  1
#define PROT_WRITE 2
#define PROT_EXEC  4
#define TAG "DockHide"

#define ORIG_W0 0xa9bf79fdU
#define ORIG_W1 0xaa0f03fdU
#define ORIG_W2 0xd10021efU
#define ORIG_W3 0x94432a53U
#define ORIG_W4 0x372000a0U
#define ORIG_W5 0xd2800140U

#define HT_W2   0xd2800000U
#define HT_W3   0xaa1d03efU
#define HT_W4   0xa8c179fdU
#define HT_W5   0xd65f03c0U

/* Patch the first BL at func+0x0c with B func+0x2c (the mov x0,#0 epilogue). */
#define PATCH_OFF  0x0cUL
#define PATCH_INSN 0x14000008U

/* Offsets in the currently installed launcher libapp.so. */
#define M_OFF_FUNC   0x943994UL
#define M_OFF_HOOK1  0xa8a3f4UL
#define M_OFF_HOOK2  0x1a1bbb4UL

/*
 * In _fetchAndProcessRecommendItems, when the getter above returns 0 the
 * caller normally falls back to a count of 3. That fallback is what kept the
 * two recent apps visible even after the getter was forced to return 0.
 */
#define CALLER_FALLBACK_DELTA 0x10d82c0UL /* 0x1a1bc54 - 0x943994 */
#define CALLER_RESULT_DELTA   0x10d82c8UL /* 0x1a1bc5c - 0x943994 */
#define CALLER_MOV3 0xd2800065U           /* mov x5, #3 */
#define CALLER_MOV0 0xd2800005U           /* mov x5, #0 */
#define CALLER_LOADX5 0xf85503a5U         /* ldur x5, [x29, #-176] */

static char maps_buf[4U * 1024U * 1024U];

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int contains(const char *s, const char *e, const char *needle) {
    const char *n = needle;
    while (*n) n++;
    if (n == needle) return 1;
    for (const char *p = s; p + (n - needle) <= e; p++) {
        const char *a = p;
        const char *b = needle;
        while (b < n && *a == *b) { a++; b++; }
        if (b == n) return 1;
    }
    return 0;
}

static int maps_contain(const char *needle) {
    int fd = open("/proc/self/maps", 0);
    if (fd < 0) return 0;
    unsigned long total = 0;
    while (total + 1 < sizeof(maps_buf)) {
        long n = read(fd, maps_buf + total, sizeof(maps_buf) - 1 - total);
        if (n <= 0) break;
        total += (unsigned long)n;
    }
    close(fd);
    maps_buf[total] = 0;
    const char *p = maps_buf;
    while (*p) {
        const char *eol = p;
        while (*eol && *eol != '\n') eol++;
        if (contains(p, eol, needle)) return 1;
        p = eol;
        if (*p == '\n') p++;
    }
    return 0;
}

static uintptr_t find_function(void) {
    int fd = open("/proc/self/maps", 0);
    if (fd < 0) return 0;
    unsigned long total = 0;
    while (total + 1 < sizeof(maps_buf)) {
        long n = read(fd, maps_buf + total, sizeof(maps_buf) - 1 - total);
        if (n <= 0) break;
        total += (unsigned long)n;
    }
    close(fd);
    maps_buf[total] = 0;

    const char *p = maps_buf;
    while (*p) {
        const char *line = p;
        const char *eol = p;
        while (*eol && *eol != '\n') eol++;

        const char *q = line;
        uintptr_t start = 0;
        int h;
        while ((h = hexval(*q)) >= 0) { start = (start << 4) | (uintptr_t)h; q++; }
        if (*q != '-') { p = eol + (*eol ? 1 : 0); continue; }
        q++;
        uintptr_t end = 0;
        while ((h = hexval(*q)) >= 0) { end = (end << 4) | (uintptr_t)h; q++; }
        if (*q != ' ') { p = eol + (*eol ? 1 : 0); continue; }
        q++;
        if (q[0] == 'r' && q[2] == 'x' &&
            contains(line, eol, "com.miui.home") &&
            contains(line, eol, "base.apk")) {
            if (end >= start && (end - start) >= 24) {
                uintptr_t last = end - 24;
                for (uintptr_t a = start; a <= last; a += 4) {
                    volatile uint32_t *w = (volatile uint32_t *)a;
                    if (w[0] == ORIG_W0 && w[1] == ORIG_W1) {
                        uint32_t w2 = w[2], w3 = w[3], w4 = w[4], w5 = w[5];
                        int orig = (w2 == ORIG_W2 && w3 == ORIG_W3 &&
                                    w4 == ORIG_W4 && w5 == ORIG_W5);
                        int ht = (w2 == HT_W2 && w3 == HT_W3 &&
                                  w4 == HT_W4 && w5 == HT_W5);
                        int ours = (w2 == ORIG_W2 && w3 == PATCH_INSN &&
                                    w4 == ORIG_W4 && w5 == ORIG_W5);
                        if (orig || ht || ours) return a;
                    }
                }
            }
        }
        p = eol;
        if (*p == '\n') p++;
    }
    return 0;
}

static int hooked_at(uintptr_t func, unsigned long hook_off) {
    uintptr_t a = func + (hook_off - M_OFF_FUNC);
    volatile uint32_t *w = (volatile uint32_t *)a;
    return ((w[0] & 0x9f000000U) == 0x90000000U) && (w[2] == 0xd61f0220U);
}

static int miDuo_hook_present(uintptr_t func) {
    return hooked_at(func, M_OFF_HOOK1) || hooked_at(func, M_OFF_HOOK2);
}

static void flush_code(uintptr_t addr) {
    uintptr_t line = addr & ~(uintptr_t)63;
    __asm__ volatile("dc cvau, %0" : : "r"(line) : "memory");
    __asm__ volatile("dsb ish" : : : "memory");
    __asm__ volatile("ic ivau, %0" : : "r"(line) : "memory");
    __asm__ volatile("dsb ish" : : : "memory");
    __asm__ volatile("isb" : : : "memory");
}

static int write_word_rwx(uintptr_t target, uint32_t value) {
    long ps = sysconf(39); /* _SC_PAGESIZE */
    if (ps <= 0) ps = 4096;
    uintptr_t page = target & ~((uintptr_t)ps - 1);

    /* Keep EXEC while writable: a page that loses X can fault another thread. */
    int rc = mprotect((void *)page, (unsigned long)ps,
                      PROT_READ | PROT_WRITE | PROT_EXEC);
    if (rc != 0) {
        __android_log_print(6, TAG, "mprotect(RWX) failed at %p rc=%d", (void *)target, rc);
        return 0;
    }
    /* Single aligned 32-bit store: no half-written multi-instruction state. */
    *(volatile uint32_t *)target = value;
    flush_code(target);
    rc = mprotect((void *)page, (unsigned long)ps, PROT_READ | PROT_EXEC);
    if (rc != 0)
        __android_log_print(6, TAG, "mprotect(RX) failed at %p rc=%d (page left RWX)",
                            (void *)target, rc);
    return 1;
}

static void apply_patch(uintptr_t func) {
    volatile uint32_t *w = (volatile uint32_t *)func;
    if (w[2] == HT_W2 && w[3] == HT_W3 && w[4] == HT_W4 && w[5] == HT_W5) {
        __android_log_print(6, TAG, "HomeTweaks patch is present; refusing to patch");
        return;
    }

    if (w[3] == PATCH_INSN) {
        __android_log_print(4, TAG, "function already patched");
    } else if (w[3] == ORIG_W3) {
        uintptr_t target = func + PATCH_OFF;
        if (write_word_rwx(target, PATCH_INSN) && w[3] == PATCH_INSN) {
            __android_log_print(4, TAG, "patched function %p", (void *)target);
        } else {
            __android_log_print(6, TAG, "function patch failed/verify failed");
            return;
        }
    } else {
        __android_log_print(6, TAG, "unexpected function instruction; not patching function");
        return;
    }

    volatile uint32_t *fb = (volatile uint32_t *)(func + CALLER_FALLBACK_DELTA);
    if (*fb == CALLER_MOV0) {
        __android_log_print(4, TAG, "caller fallback already patched");
    } else if (*fb == CALLER_MOV3) {
        uintptr_t target = func + CALLER_FALLBACK_DELTA;
        if (write_word_rwx(target, CALLER_MOV0) && *fb == CALLER_MOV0)
            __android_log_print(4, TAG, "patched caller fallback %p", (void *)target);
        else
            __android_log_print(6, TAG, "caller fallback patch failed/verify failed");
    } else {
        __android_log_print(6, TAG, "unexpected caller fallback instruction; not patching caller");
    }

    /*
     * MiDuo's post-call hook may replace the getter's 0 with its own count.
     * The branch target used to load that count must also be neutralized;
     * otherwise x5 becomes non-zero again and the icons stay.
     */
    volatile uint32_t *res = (volatile uint32_t *)(func + CALLER_RESULT_DELTA);
    if (*res == CALLER_MOV0) {
        __android_log_print(4, TAG, "caller result already patched");
    } else if (*res == CALLER_LOADX5) {
        uintptr_t target = func + CALLER_RESULT_DELTA;
        if (write_word_rwx(target, CALLER_MOV0) && *res == CALLER_MOV0)
            __android_log_print(4, TAG, "patched caller result %p", (void *)target);
        else
            __android_log_print(6, TAG, "caller result patch failed/verify failed");
    } else {
        __android_log_print(6, TAG, "unexpected caller result instruction; not patching result");
    }
}

static void *worker(void *unused) {
    (void)unused;
    uintptr_t func = 0;
    for (int i = 0; i < 240; i++) { /* up to ~30 seconds */
        func = find_function();
        if (func) break;
        usleep(125000);
    }
    if (!func) {
        __android_log_print(6, TAG, "launcher function not found; giving up");
        return 0;
    }
    __android_log_print(4, TAG, "found function %p", (void *)func);

    if (!maps_contain("dev.duo.hookprobe")) {
        __android_log_print(4, TAG, "MiDuo absent; patching immediately");
        apply_patch(func);
        return 0;
    }

    /*
     * With MiDuo loaded, wait until its post-call hook is actually in place.
     * Patching before that raced with MiDuo's guard/hook installation; patching
     * too late left the first recents list cached. 5ms polling hits the window
     * after the guard completed and before the launcher builds the dock list.
     */
    __android_log_print(4, TAG, "MiDuo loaded; waiting for its hook");
    int hooked = 0;
    for (int i = 0; i < 2000; i++) { /* up to 10 seconds */
        if (miDuo_hook_present(func)) { hooked = 1; break; }
        usleep(5000);
    }
    if (!hooked) {
        __android_log_print(6, TAG, "MiDuo hook not seen; refusing to patch");
        return 0;
    }
    __android_log_print(4, TAG, "MiDuo hook detected; patching immediately");
    apply_patch(func);
    return 0;
}

__attribute__((visibility("default")))
void native_init(void *param) {
    (void)param;
    __android_log_print(4, TAG, "native_init");
    pthread_t th;
    if (pthread_create(&th, 0, worker, 0) == 0) {
        pthread_detach(th);
    } else {
        __android_log_print(6, TAG, "pthread_create failed");
    }
}
