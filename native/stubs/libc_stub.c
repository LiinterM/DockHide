/* Link-time placeholder only. The real symbols are provided by Android's libc.so. */
typedef unsigned long ulong;
int pthread_create(void *a, const void *b, void *c, void *d) { return 0; }
int pthread_detach(void *a) { return 0; }
int usleep(unsigned int a) { return 0; }
int mprotect(void *a, ulong b, int c) { return 0; }
long sysconf(int a) { return 4096; }
int open(const char *a, int b, ...) { return -1; }
long read(int a, void *b, ulong c) { return 0; }
int close(int a) { return 0; }
void *memcpy(void *a, const void *b, ulong c) { return a; }
