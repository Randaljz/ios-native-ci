/* Guest program we compile ourselves into an arm64 Mach-O executable.
   It imports only symbols our clean-room runtime implements. */
extern long write(int fd, const void *buf, unsigned long n);
extern void *malloc(unsigned long n);
extern void *memcpy(void *dst, const void *src, unsigned long n);
extern const char *ina_model(void);
extern const char *ina_device_name(void);
extern const char *ina_os_version(void);
extern const char *ina_foundation_version(void);

static unsigned long slen(const char *s) { unsigned long n = 0; while (s[n]) n++; return n; }
static void out(const char *s) { write(1, s, slen(s)); }
static long fib(long n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    out("hello from Mach-O arm64, native, no Apple bytes\n");
    out("device="); out(ina_device_name()); out("\n");
    out("model="); out(ina_model()); out("\n");
    out("os="); out(ina_os_version()); out("\n");
    out("foundation="); out(ina_foundation_version()); out("\n");
    char *buf = malloc(16);
    if (!buf) return 3;
    memcpy(buf, "malloc-ok", 10);
    out(buf); out("\n");
    if (fib(20) != 6765) return 4;
    out("fib(20)=6765\nPASS\n");
    return 7;
}
