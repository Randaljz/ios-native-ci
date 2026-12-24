/* Clean-room ObjC/C/C++ surface for the symbols a real guest (Feather)
   imports that no sibling file provided yet: 61 ObjC classes (+2 listed
   metaclasses), C/OpenSSL/zlib/libSystem functions, libc++ symbols.
   - Classes are real host classes (InaHostClassDef) with safe basic
     methods; superclass is NSObject except NSBlockOperation->NSOperation
     (the only in-set superclass), so alloc/init/description always work.
   - C/OpenSSL/zlib/C++ functions forward for real to the host library
     that exports the same name without the leading underscore, found
     lazily with dlopen/dlsym (libcrypto, libssl, libz, libc++, libstdc++,
     libgcc_s, libc, libm). Each import gets a tail-call trampoline that
     preserves every argument register (arm64 x0-x8/d0-d7, x86_64
     rdi-r9/xmm0-xmm7/al) and the stack, so variadic, float and
     struct-return calls forward unchanged. On Android the same names
     resolve against BoringSSL/libz/libc++/bionic where present.
   - Names no host library exports resolve to a default handler that
     returns NULL/0. Data symbols (NSString constants, vtables, typeinfo,
     __stderrp/__stdoutp/__stack_chk_guard, empty Swift storages) get real
     storage; vtable/typeinfo bytes and the stack guard are copied from
     the host library when it has them.
   - A small set with no host equivalent but trivially safe semantics
     (objc_retain_xN/release_xN, autorelease pool, associated objects,
     NSLog, mach_port_* no-ops, ...) is implemented here directly.
   SideStore C/C++ lane (swarm2/c-surface): the 368 C/other + 69 C++
   imports of SideStore 0.7.0-alpha not covered above. OpenSSL/SSL/BIO/
   EVP/X509, libc, __Unwind and libc++ std::__1::* join the forwarding
   table (host name = guest name minus the leading underscore; CC_SHA1/
   CC_SHA256 map to host SHA1/SHA256, sigsetjmp to __sigsetjmp); names
   no host library exports fall to the default NULL/0 handler. That
   includes every libc++ symbol on a host without libc++ (this VM) --
   Android libc++/BoringSSL resolution is NOT proven here. NS/UI/kCF/
   kCA/kCG constants get real storage (NSString-layout string constants
   whose value is the constant name unless a well-known value exists;
   numeric/struct constants with their usual values). A small set is
   implemented locally with honest semantics: CACurrentMediaTime,
   CGAffineTransformMakeScale/Rotate/Scale/Translate, CCKeyDerivationPBKDF
   (via host PKCS5_PBKDF2_HMAC), CFError getters (+CFErrorCreate),
   stateful CFHTTPMessage, CFNotificationCenter dummy (posts are not
   delivered), NSHomeDirectory/NSTemporaryDirectory, _NSGetExecutablePath,
   protocol_getMethodDescription, swift_task_isCancelled=NO,
   dynamicCastUnknownClass=identity. compression_stream_init/process
   return COMPRESSION_STATUS_ERROR (-1) instead of faking success;
   CFStreamCreatePairWithSocketToHost yields NULL streams;
   SSLGetPeerDomainName returns errSecUnimplemented (-4);
   vImageBoxConvolve_ARGB8888 is a no-op success (image unchanged);
   swift asyncLet/readAtKeyPath are present-but-inert (no scheduler).
   Known layout caveat: forwarded stat/lstat/fstat/readdir/fts/sigaction fill host-layout structs, not Darwin-layout ones.
   No Apple code. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__has_include)
#  if __has_include(<malloc.h>)
#    include <malloc.h>
#  endif
#endif

/* ---------- refcount helpers (header convention from objc.c) ---------- */
#define INA_OC_MAGIC 0x696e614f626a21L
static int ina_oc_has_header(void *obj) {
    return obj && !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 && (uintptr_t)obj < ((uintptr_t)1 << 48) && ((long *)obj)[-1] == INA_OC_MAGIC;
}
__attribute__((used)) void *ina_oc_retain(void *obj) {
    if (ina_oc_has_header(obj)) ((long *)obj)[-2]++;
    return obj;
}
__attribute__((used)) void ina_oc_release(void *obj) {
    if (!ina_oc_has_header(obj)) return;
    if (--((long *)obj)[-2] <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(((char *)obj) - 16);
    }
}

/* ---------- host classes ---------- */
typedef struct { void *isa; void *a, *b, *c, *d; double d0, d1; } InaOCObj;
static void *oc_init(void *self, void *sel) { (void)sel; return self; }
static void *oc_init_any(void *self, void *sel, ...) { (void)sel; return self; }
static void oc_dealloc(void *self, void *sel) { (void)self; (void)sel; }
static void *oc_description(void *self, void *sel) {
    (void)sel;
    char buf[160];
    snprintf(buf, sizeof(buf), "<%s: %p>",
             self ? ina_class_name(*(InaClass **)self) : "nil", self);
    return ina_nsstring_new(buf, -1);
}
static void *oc_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone; return ina_oc_retain(self);
}
static void *oc_alloc(InaClass *cls, void *sel) {
    (void)sel; return ina_alloc_object(cls);
}
static void *oc_new(InaClass *cls, void *sel) {
    (void)sel;
    void *obj = ina_alloc_object(cls);
    InaIMP init = obj ? (InaIMP)ina_lookup_imp(cls, "init") : NULL;
    return init ? init(obj, (void *)"init") : obj;
}
static void *oc_class_description(InaClass *cls, void *sel) {
    (void)sel; return ina_nsstring_new(ina_class_name(cls), -1);
}
static const InaHostMethod ina_oc_methods[] = {
    {"init", "@16@0:8", (void *)oc_init},
    {"initWithCoder:", "@24@0:8@16", (void *)oc_init_any},
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16", (void *)oc_init_any},
    {"dealloc", "v16@0:8", (void *)oc_dealloc},
    {"description", "@16@0:8", (void *)oc_description},
    {"debugDescription", "@16@0:8", (void *)oc_description},
    {"copyWithZone:", "@24@0:8^{_NSZone=}16", (void *)oc_copy},
    {"mutableCopyWithZone:", "@24@0:8^{_NSZone=}16", (void *)oc_copy},
};
static const InaHostMethod ina_oc_class_methods[] = {
    {"alloc", "@16@0:8", (void *)oc_alloc},
    {"new", "@16@0:8", (void *)oc_new},
    {"description", "@16@0:8", (void *)oc_class_description},
};
#define INA_OC_CLASS(cname, super) \
    static InaHostClassDef ina_def_##cname = { \
        .methods = {sizeof(ina_oc_methods) / sizeof(ina_oc_methods[0]), ina_oc_methods}, \
        .class_methods = {sizeof(ina_oc_class_methods) / sizeof(ina_oc_class_methods[0]), \
                          ina_oc_class_methods}, \
        .name = #cname, .super_name = super, .instance_size = sizeof(InaOCObj), \
    }

INA_OC_CLASS(NSPropertyListSerialization, "NSObject");
INA_OC_CLASS(NSBundle, "NSObject");
INA_OC_CLASS(NSCharacterSet, "NSObject");
INA_OC_CLASS(NSScanner, "NSObject");
INA_OC_CLASS(OS_dispatch_queue, "NSObject");
INA_OC_CLASS(UINotificationFeedbackGenerator, "NSObject");
INA_OC_CLASS(NSURLSessionDownloadTask, "NSObject");
INA_OC_CLASS(UIGraphicsImageRenderer, "NSObject");
INA_OC_CLASS(NSProcessInfo, "NSObject");
INA_OC_CLASS(NSPersistentStoreDescription, "NSObject");
INA_OC_CLASS(NSBatchDeleteRequest, "NSObject");
INA_OC_CLASS(UIImpactFeedbackGenerator, "NSObject");
INA_OC_CLASS(NSDate, "NSObject");
INA_OC_CLASS(NSRegularExpression, "NSObject");
INA_OC_CLASS(AVAudioEngine, "NSObject");
INA_OC_CLASS(AVAudioSourceNode, "NSObject");
INA_OC_CLASS(BGContinuedProcessingTaskRequest, "NSObject");
INA_OC_CLASS(BGContinuedProcessingTask, "NSObject");
INA_OC_CLASS(UIAlertAction, "NSObject");
INA_OC_CLASS(UIAlertController, "NSObject");
INA_OC_CLASS(NSCache, "NSObject");
INA_OC_CLASS(UIActivityViewController, "NSObject");
INA_OC_CLASS(NSNotificationCenter, "NSObject");
INA_OC_CLASS(UIDevice, "NSObject");
INA_OC_CLASS(NSURLCache, "NSObject");
INA_OC_CLASS(NSHTTPCookieStorage, "NSObject");
INA_OC_CLASS(NSByteCountFormatter, "NSObject");
INA_OC_CLASS(UIPasteboard, "NSObject");
INA_OC_CLASS(NSDateFormatter, "NSObject");
INA_OC_CLASS(UIContextMenuConfiguration, "NSObject");
INA_OC_CLASS(UIMenuElement, "NSObject");
INA_OC_CLASS(UIMenu, "NSObject");
INA_OC_CLASS(UIAction, "NSObject");
INA_OC_CLASS(UITableView, "NSObject");
INA_OC_CLASS(UITableViewCell, "NSObject");
INA_OC_CLASS(UITableViewHeaderFooterView, "NSObject");
INA_OC_CLASS(UIDocumentPickerViewController, "NSObject");
INA_OC_CLASS(SFSafariViewController, "NSObject");
INA_OC_CLASS(NSDateComponentsFormatter, "NSObject");
INA_OC_CLASS(UIActivity, "NSObject");
INA_OC_CLASS(UITabBarController, "NSObject");
INA_OC_CLASS(NSProgress, "NSObject");
INA_OC_CLASS(UIGraphicsImageRendererFormat, "NSObject");
INA_OC_CLASS(NSDateComponents, "NSObject");
INA_OC_CLASS(NSCalendar, "NSObject");
INA_OC_CLASS(NSTimeZone, "NSObject");
INA_OC_CLASS(NSLock, "NSObject");
INA_OC_CLASS(NSThread, "NSObject");
INA_OC_CLASS(NSISO8601DateFormatter, "NSObject");
INA_OC_CLASS(OS_dispatch_source, "NSObject");
INA_OC_CLASS(NSRunLoop, "NSObject");
INA_OC_CLASS(UIActivityIndicatorView, "NSObject");
INA_OC_CLASS(NSOperationQueue, "NSObject");
INA_OC_CLASS(UITraitCollection, "NSObject");
INA_OC_CLASS(OS_os_log, "NSObject");
INA_OC_CLASS(CIFilter, "NSObject");
INA_OC_CLASS(CIContext, "NSObject");
INA_OC_CLASS(CIImage, "NSObject");
INA_OC_CLASS(NSBlockOperation, "NSOperation");
INA_OC_CLASS(NSOperation, "NSObject");
INA_OC_CLASS(_TtCs12_SwiftObject, "NSObject");

/* ---------- self-implemented functions ---------- */
static void ina_oc_noop0(void) {}
static void ina_oc_noop1(void *a) { (void)a; }
static void ina_oc_noop2(void *a, void *b) { (void)a; (void)b; }
static void ina_oc_noop3(void *a, void *b, void *c) { (void)a; (void)b; (void)c; }
static void ina_oc_noop_variadic(void *a, ...) { (void)a; }
static void *ina_oc_null0(void) { return NULL; }
static void *ina_oc_null1(void *a) { (void)a; return NULL; }
static long ina_oc_zero0(void) { return 0; }
static long ina_oc_zero1(void *a) { (void)a; return 0; }
static long ina_oc_zero3(void *a, void *b, void *c) { (void)a; (void)b; (void)c; return 0; }
static long ina_oc_zero4(void *a, void *b, void *c, void *d) {
    (void)a; (void)b; (void)c; (void)d; return 0;
}
static long ina_oc_one1(void *a) { (void)a; return 1; }
static long ina_oc_one4(void *a, void *b, void *c, void *d) {
    (void)a; (void)b; (void)c; (void)d; return 1;
}
static void *ina_oc_identity(void *a) { return a; }
static void *ina_oc_retain_fn(void *a) { return ina_oc_retain(a); }
static void *ina_oc_alloc_with_zone(InaClass *cls, void *zone) {
    (void)zone; return ina_alloc_object(cls);
}
static char ina_oc_pool_token;
static void *ina_oc_pool_push(void) { return &ina_oc_pool_token; }
static void ina_oc_pool_pop(void *token) { (void)token; }
static void *ina_oc_class_get_instance_method(InaClass *cls, const char *sel) {
    return cls && sel ? ina_lookup_imp(cls, sel) : NULL;
}
struct InaOCAssoc { void *obj, *key, *value; };
static struct InaOCAssoc ina_oc_assocs[256];
static void *ina_oc_get_assoc(void *obj, void *key) {
    for (int i = 0; i < 256; i++)
        if (ina_oc_assocs[i].obj == obj && ina_oc_assocs[i].key == key)
            return ina_oc_assocs[i].value;
    return NULL;
}
static void ina_oc_set_assoc(void *obj, void *key, void *value, long policy) {
    (void)policy;
    int free_slot = -1;
    for (int i = 0; i < 256; i++) {
        if (ina_oc_assocs[i].obj == obj && ina_oc_assocs[i].key == key) {
            ina_oc_retain(value);
            ina_oc_release(ina_oc_assocs[i].value);
            ina_oc_assocs[i].value = value;
            if (!value) ina_oc_assocs[i].obj = NULL;
            return;
        }
        if (!ina_oc_assocs[i].obj && free_slot < 0) free_slot = i;
    }
    if (value && free_slot >= 0) {
        ina_oc_assocs[free_slot].obj = obj;
        ina_oc_assocs[free_slot].key = key;
        ina_oc_assocs[free_slot].value = ina_oc_retain(value);
    }
}
static void *ina_oc_get_property(void *self, long offset) {
    return self ? ina_oc_retain(*(void **)((char *)self + offset)) : NULL;
}
static void ina_oc_set_property(void *self, long offset, void *value, int atomic) {
    (void)atomic;
    if (!self) return;
    void **slot = (void **)((char *)self + offset);
    ina_oc_retain(value);
    ina_oc_release(*slot);
    *slot = value;
}
static void ina_oc_nslog(void *format, ...) {
    const char *s = format ? ina_nsstring_utf8(format) : "";
    fprintf(stderr, "%s\n", s ? s : "");
}
static const char *ina_oc_sel_from_string(void *str) {
    return str ? ina_nsstring_utf8(str) : NULL;
}
static int ina_oc_cc_random(void *bytes, size_t count) {
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t done = 0;
    while (done < count) {
        ssize_t n = read(fd, (char *)bytes + done, count - done);
        if (n <= 0) { close(fd); return -1; }
        done += (size_t)n;
    }
    close(fd);
    return 0;
}
static void ina_oc_assert_rtn(const char *fn, const char *file, int line,
                              const char *expr) {
    fprintf(stderr, "Assertion failed: (%s), function %s, file %s, line %d.\n",
            expr ? expr : "?", fn ? fn : "?", file ? file : "?", line);
    abort();
}
#if defined(__aarch64__)
__asm__(".text\n.globl ina_oc_chkstk\n.type ina_oc_chkstk, %function\n"
        "ina_oc_chkstk:\n  ret\n");
#else
static void ina_oc_chkstk(void) {}
#endif
static int *ina_oc_error(void) { return &errno; }
static double ina_oc_exp10(double x) { return exp(x * 2.302585092994046); }
static float ina_oc_exp10f(float x) { return expf(x * 2.302585092994046f); }
static uint64_t ina_oc_clock_nsec(int clock_id) {
    struct timespec ts;
    clock_gettime(clock_id == 0 ? CLOCK_REALTIME : CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
static int ina_oc_kqueue(void) { errno = ENOSYS; return -1; }
static int ina_oc_kevent(void *a, void *b, void *c, void *d, void *e, void *f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    errno = ENOSYS; return -1;
}
static int ina_oc_mach_allocate(void *task, int right, unsigned *name) {
    (void)task; (void)right;
    if (name) *name = 1;
    return 0;
}
static int ina_oc_mach_extract(void *task, unsigned name, int right,
                               unsigned *poly, unsigned *poly_cnt) {
    (void)task; (void)name; (void)right;
    if (poly) *poly = 1;
    if (poly_cnt) *poly_cnt = 1;
    return 0;
}
static int ina_oc_mach_get_attr(void *task, unsigned name, int flavor,
                                void *info, unsigned *cnt) {
    (void)task; (void)name; (void)flavor; (void)info;
    if (cnt) *cnt = 0;
    return 0;
}
static size_t ina_oc_malloc_size(const void *ptr) {
#if defined(__GLIBC__) || defined(__ANDROID__)
    return ptr ? malloc_usable_size((void *)ptr) : 0;
#else
    (void)ptr; return 0;
#endif
}
static void ina_oc_memset_pattern16(void *dst, const void *pattern, size_t size) {
    unsigned char *d = dst;
    for (size_t i = 0; i < size; i++) d[i] = ((const unsigned char *)pattern)[i & 15];
}
static int ina_oc_mkpath(const char *path, mode_t mode) {
    if (!path || !*path) return -1;
    char *tmp = strdup(path);
    if (!tmp) return -1;
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(tmp, mode); *p = '/'; }
    }
    int rc = mkdir(tmp, mode);
    free(tmp);
    return rc == 0 || errno == EEXIST ? 0 : -1;
}
static void ina_oc_unfair_lock(uint32_t *lock) {
    while (__atomic_exchange_n(lock, 1u, __ATOMIC_ACQUIRE) != 0) sched_yield();
}
static void ina_oc_unfair_unlock(uint32_t *lock) {
    __atomic_store_n(lock, 0u, __ATOMIC_RELEASE);
}
static pthread_t ina_oc_main_thread;
static int ina_oc_pthread_main(void) {
    return pthread_equal(pthread_self(), ina_oc_main_thread) ? 1 : 0;
}
static int ina_oc_pthread_threadid(void *thread, uint64_t *tid) {
    if (tid) *tid = (uint64_t)(uintptr_t)(thread ? thread : (void *)pthread_self());
    return 0;
}
static int ina_oc_pthread_yield(void) { return sched_yield(); }
static unsigned ina_oc_qos_main(void) { return 0x21; /* USER_INTERACTIVE */ }
static int ina_oc_renamex(const char *from, const char *to, unsigned flags) {
    (void)flags; return rename(from, to);
}
static int ina_oc_sysctlbyname(const char *name, void *oldp, size_t *oldlenp,
                               void *newp, size_t newlen) {
    (void)name; (void)oldp; (void)oldlenp; (void)newp; (void)newlen;
    errno = ENOENT; return -1;
}
struct InaOCVersion { long major, minor, patch; };
static struct InaOCVersion ina_oc_os_version(void) {
    struct InaOCVersion v = {17, 0, 0};
    return v;
}
static double ina_oc_strtod_clocale(const char *s, char **end, void *locale) {
    (void)locale; return strtod(s, end);
}
static float ina_oc_strtof_clocale(const char *s, char **end, void *locale) {
    (void)locale; return strtof(s, end);
}
struct InaOCSize { double w, h; };
struct InaOCRect { double x, y, w, h; };
static struct InaOCRect ina_oc_av_make_rect(struct InaOCSize aspect,
                                            struct InaOCRect bounds) {
    struct InaOCRect r = bounds;
    if (aspect.w > 0 && aspect.h > 0 && bounds.w > 0 && bounds.h > 0) {
        double scale = bounds.w / aspect.w;
        if (aspect.h * scale > bounds.h) scale = bounds.h / aspect.h;
        r.w = aspect.w * scale;
        r.h = aspect.h * scale;
        r.x = bounds.x + (bounds.w - r.w) / 2;
        r.y = bounds.y + (bounds.h - r.h) / 2;
    }
    return r;
}
static double ina_oc_cf_abs_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9 - 978307200.0;
}


/* objc_retain_xN / objc_release_xN: argument (and retain result) in xN,
   every other register preserved, as the compiler expects. */
#if defined(__aarch64__)
#define INA_OC_X_HELPER(name, reg, fn, keep_result) \
    __asm__(".text\n" \
            ".globl " #name "\n" \
            ".type " #name ", %function\n" \
            #name ":\n" \
            "  stp x29, x30, [sp, #-0xd0]!\n" \
            "  mov x29, sp\n" \
            "  stp x0, x1, [sp, #0x10]\n" \
            "  stp x2, x3, [sp, #0x20]\n" \
            "  stp x4, x5, [sp, #0x30]\n" \
            "  stp x6, x7, [sp, #0x40]\n" \
            "  stp x8, x9, [sp, #0x50]\n" \
            "  stp x10, x11, [sp, #0x60]\n" \
            "  stp x12, x13, [sp, #0x70]\n" \
            "  stp x14, x15, [sp, #0x80]\n" \
            "  stp d0, d1, [sp, #0x90]\n" \
            "  stp d2, d3, [sp, #0xa0]\n" \
            "  stp d4, d5, [sp, #0xb0]\n" \
            "  stp d6, d7, [sp, #0xc0]\n" \
            "  mov x0, " #reg "\n" \
            "  bl " #fn "\n" \
            "  mov x16, x0\n" \
            "  ldp x0, x1, [sp, #0x10]\n" \
            "  ldp x2, x3, [sp, #0x20]\n" \
            "  ldp x4, x5, [sp, #0x30]\n" \
            "  ldp x6, x7, [sp, #0x40]\n" \
            "  ldp x8, x9, [sp, #0x50]\n" \
            "  ldp x10, x11, [sp, #0x60]\n" \
            "  ldp x12, x13, [sp, #0x70]\n" \
            "  ldp x14, x15, [sp, #0x80]\n" \
            "  ldp d0, d1, [sp, #0x90]\n" \
            "  ldp d2, d3, [sp, #0xa0]\n" \
            "  ldp d4, d5, [sp, #0xb0]\n" \
            "  ldp d6, d7, [sp, #0xc0]\n" \
            "  ldp x29, x30, [sp], #0xd0\n" \
            keep_result \
            "  ret\n")
#define INA_OC_RETAIN_X(n) INA_OC_X_HELPER(ina_oc_retain_x##n, x##n, ina_oc_retain, \
                                           "  mov x" #n ", x16\n")
#define INA_OC_RELEASE_X(n) INA_OC_X_HELPER(ina_oc_release_x##n, x##n, ina_oc_release, "")
#else
#define INA_OC_RETAIN_X(n) static void *ina_oc_retain_x##n(void *o) { return ina_oc_retain(o); }
#define INA_OC_RELEASE_X(n) static void ina_oc_release_x##n(void *o) { ina_oc_release(o); }
#endif

#if defined(__aarch64__)
extern void *ina_oc_retain_x1(void *), *ina_oc_retain_x19(void *), *ina_oc_retain_x2(void *),
    *ina_oc_retain_x20(void *), *ina_oc_retain_x21(void *), *ina_oc_retain_x22(void *),
    *ina_oc_retain_x23(void *), *ina_oc_retain_x24(void *), *ina_oc_retain_x25(void *),
    *ina_oc_retain_x26(void *), *ina_oc_retain_x27(void *), *ina_oc_retain_x28(void *),
    *ina_oc_retain_x3(void *), *ina_oc_retain_x4(void *), *ina_oc_retain_x8(void *),
    *ina_oc_retain_x9(void *);
extern void ina_oc_release_x1(void *), ina_oc_release_x10(void *), ina_oc_release_x11(void *),
    ina_oc_release_x19(void *), ina_oc_release_x20(void *), ina_oc_release_x21(void *),
    ina_oc_release_x22(void *), ina_oc_release_x23(void *), ina_oc_release_x24(void *),
    ina_oc_release_x25(void *), ina_oc_release_x26(void *), ina_oc_release_x27(void *),
    ina_oc_release_x28(void *), ina_oc_release_x8(void *), ina_oc_release_x9(void *);
extern void ina_oc_chkstk(void);
#endif

INA_OC_RETAIN_X(1);
INA_OC_RETAIN_X(19);
INA_OC_RETAIN_X(2);
INA_OC_RETAIN_X(20);
INA_OC_RETAIN_X(21);
INA_OC_RETAIN_X(22);
INA_OC_RETAIN_X(23);
INA_OC_RETAIN_X(24);
INA_OC_RETAIN_X(25);
INA_OC_RETAIN_X(26);
INA_OC_RETAIN_X(27);
INA_OC_RETAIN_X(28);
INA_OC_RETAIN_X(3);
INA_OC_RETAIN_X(4);
INA_OC_RETAIN_X(8);
INA_OC_RETAIN_X(9);
INA_OC_RELEASE_X(1);
INA_OC_RELEASE_X(10);
INA_OC_RELEASE_X(11);
INA_OC_RELEASE_X(19);
INA_OC_RELEASE_X(20);
INA_OC_RELEASE_X(21);
INA_OC_RELEASE_X(22);
INA_OC_RELEASE_X(23);
INA_OC_RELEASE_X(24);
INA_OC_RELEASE_X(25);
INA_OC_RELEASE_X(26);
INA_OC_RELEASE_X(27);
INA_OC_RELEASE_X(28);
INA_OC_RELEASE_X(8);
INA_OC_RELEASE_X(9);


/* ---------- SideStore lane: local implementations ---------- */
extern void *ina_lookup_symbol(const char *name);
extern const char *ina_cf_string_utf8(void *o);
static void *ina_oc_host_sym(const char *name);
static void *ina_ss_null2(void *a, void *b) { (void)a; (void)b; return NULL; }
static void ina_ss_noop4(void *a, void *b, void *c, void *d) {
    (void)a; (void)b; (void)c; (void)d;
}
static void *ina_ss_identity_variadic(void *a, ...) { return a; }
static double ina_ss_media_time(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
static void *ina_ss_home_dir(void) {
    const char *h = getenv("HOME");
    return ina_nsstring_new(h && *h ? h : "/", -1);
}
static void *ina_ss_tmp_dir(void) {
    const char *t = getenv("TMPDIR");
    return ina_nsstring_new(t && *t ? t : "/tmp", -1);
}
static void *ina_ss_uncaught_handler;
static void ina_ss_set_uncaught(void *handler) {
    ina_ss_uncaught_handler = handler; /* recorded, never invoked */
}
static int ina_ss_get_executable_path(char *buf, uint32_t *size) {
    char path[4096];
    ssize_t n = readlink("/proc/self/exe", path, sizeof(path) - 1);
    if (n < 0) { snprintf(path, sizeof(path), "/proc/self/exe"); n = (ssize_t)strlen(path); }
    path[n] = 0;
    if (!buf || !size || *size <= (uint32_t)n) {
        if (size) *size = (uint32_t)n + 1;
        return -1;
    }
    memcpy(buf, path, (size_t)n + 1);
    *size = (uint32_t)n + 1;
    return 0;
}
static const char *ina_ss_getprogname(void) { return "ina-loader"; }
static long ina_ss_maskrune(long c, unsigned long mask) {
    (void)c; (void)mask; return 0;
}
static void *ina_ss_funopen_null(void *cookie, void *r, void *w, void *s, void *c) {
    (void)cookie; (void)r; (void)w; (void)s; (void)c;
    errno = ENOSYS; return NULL;
}
static int ina_ss_sysctl_enosys(void *a, unsigned b, void *c, size_t *d,
                                void *e, size_t f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    errno = ENOSYS; return -1;
}
static long ina_ss_compression_error(void *stream, long a, long b) {
    (void)stream; (void)a; (void)b;
    return -1; /* COMPRESSION_STATUS_ERROR: honest failure, no fake codec */
}
static long ina_ss_vimage_noop(void *a, void *b, void *c, void *d, void *e,
                               unsigned long f) {
    (void)a; (void)b; (void)c; (void)d; (void)e; (void)f;
    return 0; /* kvImageNoError, image unchanged */
}
static int ina_ss_ssl_peer_name(void *ctx, char *buf, size_t *len) {
    (void)ctx; (void)buf;
    if (len) *len = 0;
    return -4; /* errSecUnimplemented: no SecureTransport context here */
}
static long ina_ss_stream_set_property(void *stream, void *key, void *value) {
    (void)stream; (void)key; (void)value; return 1;
}
static void ina_ss_stream_pair_null(void *alloc, const char *host, long port,
                                    void **read_stream, void **write_stream) {
    (void)alloc; (void)host; (void)port;
    if (read_stream) *read_stream = NULL;
    if (write_stream) *write_stream = NULL;
}
static unsigned long ina_ss_cf_encoding(unsigned long cf_enc) {
    switch (cf_enc) {
    case 0x08000100ul: return 4;  /* UTF-8 -> NSUTF8StringEncoding */
    case 0x0600ul: return 1;      /* ASCII */
    case 0x0201ul: return 5;      /* ISO Latin 1 */
    case 0x0100ul: return 10;     /* UTF-16 */
    case 0x0c00ul: return 30;     /* UTF-32 */
    default: return cf_enc;
    }
}
/* CCKeyDerivationPBKDF via host OpenSSL PKCS5_PBKDF2_HMAC. */
static int ina_ss_cc_pbkdf(unsigned algorithm, const char *password,
                           size_t password_len, const unsigned char *salt,
                           size_t salt_len, unsigned prf, unsigned rounds,
                           unsigned char *derived, size_t derived_len) {
    (void)algorithm; /* kCCPBKDF2 */
    const char *md_name;
    switch (prf) {
    case 1: md_name = "EVP_sha1"; break;
    case 2: md_name = "EVP_sha224"; break;
    case 3: md_name = "EVP_sha256"; break;
    case 4: md_name = "EVP_sha384"; break;
    case 5: md_name = "EVP_sha512"; break;
    default: return -4300; /* kCCParamError */
    }
    void *(*md_fn)(void) = (void *(*)(void))ina_oc_host_sym(md_name);
    int (*pbkdf2)(const char *, int, const unsigned char *, int, int,
                  const void *, int, unsigned char *) =
        (int (*)(const char *, int, const unsigned char *, int, int,
                 const void *, int, unsigned char *))
            ina_oc_host_sym("PKCS5_PBKDF2_HMAC");
    if (!md_fn || !pbkdf2 || !derived) return -4300;
    int ok = pbkdf2(password, (int)password_len, salt, (int)salt_len,
                    (int)rounds, md_fn(), (int)derived_len, derived);
    return ok == 1 ? 0 : -4300;
}
/* CGAffineTransform {a,b,c,d,tx,ty} real math. */
struct InaSSAffine { double a, b, c, d, tx, ty; };
static struct InaSSAffine ina_ss_affine_make_scale(double sx, double sy) {
    struct InaSSAffine t = {sx, 0, 0, sy, 0, 0};
    return t;
}
static struct InaSSAffine ina_ss_affine_rotate(struct InaSSAffine t, double angle) {
    double cs = cos(angle), sn = sin(angle);
    struct InaSSAffine r = {t.a * cs + t.c * sn, t.b * cs + t.d * sn,
                            t.c * cs - t.a * sn, t.d * cs - t.b * sn,
                            t.tx, t.ty};
    return r;
}
static struct InaSSAffine ina_ss_affine_scale(struct InaSSAffine t, double sx,
                                              double sy) {
    struct InaSSAffine r = {t.a * sx, t.b * sx, t.c * sy, t.d * sy, t.tx, t.ty};
    return r;
}
static struct InaSSAffine ina_ss_affine_translate(struct InaSSAffine t, double tx,
                                                  double ty) {
    struct InaSSAffine r = t;
    r.tx = t.tx + t.a * tx + t.c * ty;
    r.ty = t.ty + t.b * tx + t.d * ty;
    return r;
}
/* CFError: layout shared with security.c (keep in sync). */
#define INA_SS_ERROR_MAGIC 0x494e414552523031ull /* 'INAERR01' */
struct InaSSError { uint64_t magic; long code; char domain[64]; void *userinfo; };
static void *ina_ss_cf_error_create(void *alloc, void *domain, long code,
                                    void *userinfo) {
    (void)alloc;
    struct InaSSError *e = calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->magic = INA_SS_ERROR_MAGIC;
    e->code = code;
    const char *d = domain ? ina_cf_string_utf8(domain) : "";
    snprintf(e->domain, sizeof(e->domain), "%s", d ? d : "");
    e->userinfo = userinfo;
    return e;
}
static int ina_ss_is_error(void *o) {
    return o && *(uint64_t *)o == INA_SS_ERROR_MAGIC;
}
static long ina_ss_cf_error_code(void *o) {
    return ina_ss_is_error(o) ? ((struct InaSSError *)o)->code : 0;
}
static void *ina_ss_cf_error_domain(void *o) {
    return ina_nsstring_new(ina_ss_is_error(o)
                                ? ((struct InaSSError *)o)->domain : "", -1);
}
static void *ina_ss_cf_error_userinfo(void *o) {
    if (ina_ss_is_error(o) && ((struct InaSSError *)o)->userinfo)
        return ((struct InaSSError *)o)->userinfo;
    return ina_nsdictionary_new(NULL, NULL, 0);
}
/* CFNotificationCenter: dummy center, observers recorded nowhere,
   posts are NOT delivered (documented limit). */
static char ina_ss_darwin_center_storage[64];
static void *ina_ss_darwin_center(void) { return ina_ss_darwin_center_storage; }
static void ina_ss_notif_noop(void *a, void *b, void *c, void *d, void *e) {
    (void)a; (void)b; (void)c; (void)d; (void)e;
}
static void *ina_ss_dummy_create(void *alloc, void *options) {
    (void)alloc; (void)options;
    return calloc(1, 64);
}
struct InaSSMethodDesc { void *name; const char *types; };
static struct InaSSMethodDesc ina_ss_protocol_method_desc(void *proto, void *sel,
                                                          int required,
                                                          int instance) {
    (void)proto; (void)required; (void)instance;
    struct InaSSMethodDesc r = {sel, "@16@0:8"};
    return r;
}
static void ina_ss_continuation_resume(void *continuation, void *result) {
    if (continuation) ((void **)continuation)[1] = result;
}
/* CFHTTPMessage: stateful minimal subset. Request serialization uses
   "/" as the path (the CFURL/NSURL target is not decoded here). */
#define INA_SS_HTTP_MAGIC 0x494e414854545031ull /* 'INAHTTP1' */
struct InaSSHTTP {
    uint64_t magic; int is_response; long status; int header_complete;
    char *method; char *version;
    char **hkeys; char **hvals; long hcount, hcap;
    unsigned char *body; long body_len;
    char *raw; long raw_len, raw_cap;
};
static const char *ina_ss_str_utf8(void *o) {
    return o ? ina_cf_string_utf8(o) : "";
}
static struct InaSSHTTP *ina_ss_http_new(int is_response) {
    struct InaSSHTTP *m = calloc(1, sizeof(*m));
    if (m) { m->magic = INA_SS_HTTP_MAGIC; m->is_response = is_response; }
    return m;
}
static int ina_ss_is_http(void *o) {
    return o && *(uint64_t *)o == INA_SS_HTTP_MAGIC;
}
static void ina_ss_http_set_header_raw(struct InaSSHTTP *m, const char *key,
                                       const char *value) {
    for (long i = 0; i < m->hcount; i++) {
        if (!strcasecmp(m->hkeys[i], key)) {
            free(m->hvals[i]);
            if (value) { m->hvals[i] = strdup(value); return; }
            free(m->hkeys[i]);
            memmove(&m->hkeys[i], &m->hkeys[i + 1],
                    (size_t)(m->hcount - i - 1) * sizeof(char *));
            memmove(&m->hvals[i], &m->hvals[i + 1],
                    (size_t)(m->hcount - i - 1) * sizeof(char *));
            m->hcount--;
            return;
        }
    }
    if (!value) return;
    if (m->hcount == m->hcap) {
        m->hcap = m->hcap ? m->hcap * 2 : 8;
        m->hkeys = realloc(m->hkeys, (size_t)m->hcap * sizeof(char *));
        m->hvals = realloc(m->hvals, (size_t)m->hcap * sizeof(char *));
    }
    m->hkeys[m->hcount] = strdup(key);
    m->hvals[m->hcount] = strdup(value);
    m->hcount++;
}
static void *ina_ss_http_create_empty(int is_request) {
    return ina_ss_http_new(!is_request);
}
static void *ina_ss_http_create_request(void *alloc, void *method, void *url,
                                        void *version) {
    (void)alloc; (void)url;
    struct InaSSHTTP *m = ina_ss_http_new(0);
    if (m) {
        m->method = strdup(ina_ss_str_utf8(method));
        m->version = strdup(ina_ss_str_utf8(version));
    }
    return m;
}
static void *ina_ss_http_create_response(void *alloc, long status, void *desc,
                                         void *version) {
    (void)alloc; (void)desc;
    struct InaSSHTTP *m = ina_ss_http_new(1);
    if (m) { m->status = status; m->version = strdup(ina_ss_str_utf8(version)); }
    return m;
}
static void ina_ss_http_set_header(void *o, void *field, void *value) {
    if (!ina_ss_is_http(o)) return;
    ina_ss_http_set_header_raw(o, ina_ss_str_utf8(field),
                               value ? ina_ss_str_utf8(value) : NULL);
}
static void ina_ss_http_set_body(void *o, void *data) {
    if (!ina_ss_is_http(o)) return;
    struct InaSSHTTP *m = o;
    const unsigned char *bytes = NULL; long len = 0;
    if (data && *(int *)data == 5) { /* CF_DATA layout {type,refcount,{bytes,len}} */
        bytes = *(unsigned char **)((char *)data + 16);
        len = *(long *)((char *)data + 24);
    } else if (data && (uintptr_t)*(void **)data >= 4096) { /* NSData */
        void *isa = *(void **)data;
        const unsigned char *(*b_fn)(void *, void *) =
            (const unsigned char *(*)(void *, void *))ina_lookup_imp(isa, "bytes");
        long (*l_fn)(void *, void *) =
            (long (*)(void *, void *))ina_lookup_imp(isa, "length");
        if (b_fn && l_fn) { bytes = b_fn(data, (void *)"bytes"); len = l_fn(data, (void *)"length"); }
    }
    free(m->body);
    m->body = NULL; m->body_len = 0;
    if (bytes && len > 0) {
        m->body = malloc((size_t)len);
        memcpy(m->body, bytes, (size_t)len);
        m->body_len = len;
    }
}
static long ina_ss_http_status(void *o) {
    return ina_ss_is_http(o) ? ((struct InaSSHTTP *)o)->status : 0;
}
static int ina_ss_http_header_complete(void *o) {
    return ina_ss_is_http(o) ? ((struct InaSSHTTP *)o)->header_complete : 0;
}
static void *ina_ss_http_copy_method(void *o) {
    const char *m = ina_ss_is_http(o) && ((struct InaSSHTTP *)o)->method
                        ? ((struct InaSSHTTP *)o)->method : "";
    return ina_nsstring_new(m, -1);
}
static void *ina_ss_http_copy_headers(void *o) {
    if (!ina_ss_is_http(o)) return ina_nsdictionary_new(NULL, NULL, 0);
    struct InaSSHTTP *m = o;
    void **keys = calloc((size_t)(m->hcount ? m->hcount : 1), sizeof(void *));
    void **vals = calloc((size_t)(m->hcount ? m->hcount : 1), sizeof(void *));
    for (long i = 0; i < m->hcount; i++) {
        keys[i] = ina_nsstring_new(m->hkeys[i], -1);
        vals[i] = ina_nsstring_new(m->hvals[i], -1);
    }
    void *dict = ina_nsdictionary_new(keys, vals, m->hcount);
    free(keys); free(vals);
    return dict;
}
static void *ina_ss_http_serialize(void *o) {
    if (!ina_ss_is_http(o)) return ina_nsdata_new(NULL, 0);
    struct InaSSHTTP *m = o;
    size_t cap = 1024 + (size_t)m->body_len;
    for (long i = 0; i < m->hcount; i++)
        cap += strlen(m->hkeys[i]) + strlen(m->hvals[i]) + 4;
    char *buf = malloc(cap);
    if (!buf) return ina_nsdata_new(NULL, 0);
    int n;
    if (m->is_response)
        n = snprintf(buf, cap, "%s %ld\r\n",
                     m->version && *m->version ? m->version : "HTTP/1.1",
                     m->status ? m->status : 200);
    else
        n = snprintf(buf, cap, "%s / %s\r\n",
                     m->method && *m->method ? m->method : "GET",
                     m->version && *m->version ? m->version : "HTTP/1.1");
    for (long i = 0; i < m->hcount; i++)
        n += snprintf(buf + n, cap - (size_t)n, "%s: %s\r\n",
                      m->hkeys[i], m->hvals[i]);
    n += snprintf(buf + n, cap - (size_t)n, "\r\n");
    if (m->body_len > 0) {
        memcpy(buf + n, m->body, (size_t)m->body_len);
        n += (int)m->body_len;
    }
    void *data = ina_nsdata_new(buf, n);
    free(buf);
    return data;
}
static int ina_ss_http_append(void *o, const unsigned char *bytes, long len) {
    if (!ina_ss_is_http(o) || !bytes || len < 0) return 0;
    struct InaSSHTTP *m = o;
    if (m->raw_len + len + 1 > m->raw_cap) {
        m->raw_cap = (m->raw_len + len + 1) * 2;
        m->raw = realloc(m->raw, (size_t)m->raw_cap);
        if (!m->raw) return 0;
    }
    memcpy(m->raw + m->raw_len, bytes, (size_t)len);
    m->raw_len += len;
    m->raw[m->raw_len] = 0;
    if (m->header_complete) return 1;
    char *end = strstr(m->raw, "\r\n\r\n");
    if (!end) return 1;
    m->header_complete = 1;
    char *line_end = strstr(m->raw, "\r\n");
    if (line_end && !strncmp(m->raw, "HTTP/", 5)) {
        char *sp = strchr(m->raw, ' ');
        if (sp) m->status = strtol(sp + 1, NULL, 10);
        m->is_response = 1;
    } else if (line_end) {
        *line_end = 0;
        char *sp = strchr(m->raw, ' ');
        if (sp) *sp = 0;
        free(m->method);
        m->method = strdup(m->raw);
        *line_end = '\r';
        if (sp) *sp = ' ';
    }
    char *p = line_end ? line_end + 2 : m->raw;
    while (p < end) {
        char *eol = strstr(p, "\r\n");
        if (!eol || eol > end) break;
        char *colon = memchr(p, ':', (size_t)(eol - p));
        if (colon) {
            char *key = strndup(p, (size_t)(colon - p));
            char *val = colon + 1;
            while (val < eol && (*val == ' ' || *val == '\t')) val++;
            char *value = strndup(val, (size_t)(eol - val));
            ina_ss_http_set_header_raw(m, key, value);
            free(key); free(value);
        }
        p = eol + 2;
    }
    long body_off = (long)(end + 4 - m->raw);
    if (m->raw_len > body_off) {
        free(m->body);
        m->body_len = m->raw_len - body_off;
        m->body = malloc((size_t)m->body_len);
        memcpy(m->body, m->raw + body_off, (size_t)m->body_len);
    }
    return 1;
}

/* ---------- data symbols ---------- */
/* NSString-layout constant: {isa, flags, utf8, len, cap} as in
   foundation.c; isa wired to NSConstantString at constructor time. */
typedef struct { void *isa; long flags; const char *utf8; long len; long cap; }
    InaOCConstStr;
extern InaHostClassDef ina_def_NSConstantString __attribute__((weak));
extern InaHostClassDef ina_def_NSString __attribute__((weak));

static InaOCConstStr ina_oc_const__NSFileCreationDate = {NULL, 1, "NSFileCreationDate", 18, 0};
static void *ina_oc_slot__NSFileCreationDate = &ina_oc_const__NSFileCreationDate;
static InaOCConstStr ina_oc_const__NSFileModificationDate = {NULL, 1, "NSFileModificationDate", 22, 0};
static void *ina_oc_slot__NSFileModificationDate = &ina_oc_const__NSFileModificationDate;
static InaOCConstStr ina_oc_const__NSFilePosixPermissions = {NULL, 1, "NSFilePosixPermissions", 22, 0};
static void *ina_oc_slot__NSFilePosixPermissions = &ina_oc_const__NSFilePosixPermissions;
static InaOCConstStr ina_oc_const__NSFileSize = {NULL, 1, "NSFileSize", 10, 0};
static void *ina_oc_slot__NSFileSize = &ina_oc_const__NSFileSize;
static InaOCConstStr ina_oc_const__NSFileType = {NULL, 1, "NSFileType", 10, 0};
static void *ina_oc_slot__NSFileType = &ina_oc_const__NSFileType;
static InaOCConstStr ina_oc_const__NSFileTypeSymbolicLink = {NULL, 1, "NSFileTypeSymbolicLink", 22, 0};
static void *ina_oc_slot__NSFileTypeSymbolicLink = &ina_oc_const__NSFileTypeSymbolicLink;
static InaOCConstStr ina_oc_const__NSProgressKindFile = {NULL, 1, "NSProgressKindFile", 18, 0};
static void *ina_oc_slot__NSProgressKindFile = &ina_oc_const__NSProgressKindFile;
static InaOCConstStr ina_oc_const__NSMergeByPropertyObjectTrumpMergePolicy = {NULL, 1, "NSMergeByPropertyObjectTrumpMergePolicy", 39, 0};
static void *ina_oc_slot__NSMergeByPropertyObjectTrumpMergePolicy = &ina_oc_const__NSMergeByPropertyObjectTrumpMergePolicy;
static InaOCConstStr ina_oc_const__NSCalendarIdentifierGregorian = {NULL, 1, "gregorian", 9, 0};
static void *ina_oc_slot__NSCalendarIdentifierGregorian = &ina_oc_const__NSCalendarIdentifierGregorian;
static InaOCConstStr ina_oc_const__NSURLContentAccessDateKey = {NULL, 1, "NSURLContentAccessDateKey", 25, 0};
static void *ina_oc_slot__NSURLContentAccessDateKey = &ina_oc_const__NSURLContentAccessDateKey;
static InaOCConstStr ina_oc_const__NSURLFileResourceIdentifierKey = {NULL, 1, "NSURLFileResourceIdentifierKey", 30, 0};
static void *ina_oc_slot__NSURLFileResourceIdentifierKey = &ina_oc_const__NSURLFileResourceIdentifierKey;
static InaOCConstStr ina_oc_const__NSURLFileSizeKey = {NULL, 1, "NSURLFileSizeKey", 16, 0};
static void *ina_oc_slot__NSURLFileSizeKey = &ina_oc_const__NSURLFileSizeKey;
static InaOCConstStr ina_oc_const__NSURLIsDirectoryKey = {NULL, 1, "NSURLIsDirectoryKey", 19, 0};
static void *ina_oc_slot__NSURLIsDirectoryKey = &ina_oc_const__NSURLIsDirectoryKey;
static InaOCConstStr ina_oc_const__NSURLIsUbiquitousItemKey = {NULL, 1, "NSURLIsUbiquitousItemKey", 24, 0};
static void *ina_oc_slot__NSURLIsUbiquitousItemKey = &ina_oc_const__NSURLIsUbiquitousItemKey;
static InaOCConstStr ina_oc_const__NSURLTotalFileAllocatedSizeKey = {NULL, 1, "NSURLTotalFileAllocatedSizeKey", 30, 0};
static void *ina_oc_slot__NSURLTotalFileAllocatedSizeKey = &ina_oc_const__NSURLTotalFileAllocatedSizeKey;
static InaOCConstStr ina_oc_const__kCFPreferencesCurrentApplication = {NULL, 1, "kCFPreferencesCurrentApplication", 32, 0};
static void *ina_oc_slot__kCFPreferencesCurrentApplication = &ina_oc_const__kCFPreferencesCurrentApplication;
static InaOCConstStr ina_oc_const__kCIContextPriorityRequestLow = {NULL, 1, "kCIContextPriorityRequestLow", 28, 0};
static void *ina_oc_slot__kCIContextPriorityRequestLow = &ina_oc_const__kCIContextPriorityRequestLow;
static InaOCConstStr ina_oc_const__kCIInputImageKey = {NULL, 1, "inputImage", 10, 0};
static void *ina_oc_slot__kCIInputImageKey = &ina_oc_const__kCIInputImageKey;
static InaOCConstStr ina_oc_const__kCGImageDestinationLossyCompressionQuality = {NULL, 1, "kCGImageDestinationLossyCompressionQuality", 42, 0};
static void *ina_oc_slot__kCGImageDestinationLossyCompressionQuality = &ina_oc_const__kCGImageDestinationLossyCompressionQuality;
static InaOCConstStr ina_oc_const__kCGImageSourceCreateThumbnailFromImageAlways = {NULL, 1, "kCGImageSourceCreateThumbnailFromImageAlways", 44, 0};
static void *ina_oc_slot__kCGImageSourceCreateThumbnailFromImageAlways = &ina_oc_const__kCGImageSourceCreateThumbnailFromImageAlways;
static InaOCConstStr ina_oc_const__kCGImageSourceCreateThumbnailFromImageIfAbsent = {NULL, 1, "kCGImageSourceCreateThumbnailFromImageIfAbsent", 46, 0};
static void *ina_oc_slot__kCGImageSourceCreateThumbnailFromImageIfAbsent = &ina_oc_const__kCGImageSourceCreateThumbnailFromImageIfAbsent;
static InaOCConstStr ina_oc_const__kCGImageSourceCreateThumbnailWithTransform = {NULL, 1, "kCGImageSourceCreateThumbnailWithTransform", 42, 0};
static void *ina_oc_slot__kCGImageSourceCreateThumbnailWithTransform = &ina_oc_const__kCGImageSourceCreateThumbnailWithTransform;
static InaOCConstStr ina_oc_const__kCGImageSourceShouldCache = {NULL, 1, "kCGImageSourceShouldCache", 25, 0};
static void *ina_oc_slot__kCGImageSourceShouldCache = &ina_oc_const__kCGImageSourceShouldCache;
static InaOCConstStr ina_oc_const__kCGImageSourceShouldCacheImmediately = {NULL, 1, "kCGImageSourceShouldCacheImmediately", 36, 0};
static void *ina_oc_slot__kCGImageSourceShouldCacheImmediately = &ina_oc_const__kCGImageSourceShouldCacheImmediately;
static InaOCConstStr ina_oc_const__kCGImageSourceThumbnailMaxPixelSize = {NULL, 1, "kCGImageSourceThumbnailMaxPixelSize", 35, 0};
static void *ina_oc_slot__kCGImageSourceThumbnailMaxPixelSize = &ina_oc_const__kCGImageSourceThumbnailMaxPixelSize;
static InaOCConstStr ina_oc_const__UIApplicationDidEnterBackgroundNotification = {NULL, 1, "UIApplicationDidEnterBackgroundNotification", 43, 0};
static void *ina_oc_slot__UIApplicationDidEnterBackgroundNotification = &ina_oc_const__UIApplicationDidEnterBackgroundNotification;
static InaOCConstStr ina_oc_const__UIApplicationWillEnterForegroundNotification = {NULL, 1, "UIApplicationWillEnterForegroundNotification", 44, 0};
static void *ina_oc_slot__UIApplicationWillEnterForegroundNotification = &ina_oc_const__UIApplicationWillEnterForegroundNotification;
static InaOCConstStr ina_oc_const__UIFontTextStyleBody = {NULL, 1, "UICTFontTextStyleBody", 21, 0};
static void *ina_oc_slot__UIFontTextStyleBody = &ina_oc_const__UIFontTextStyleBody;
static char ina_oc_data___DefaultRuneLocale[256];
static char ina_oc_data___swiftEmptyArrayStorage[64];
static char ina_oc_data___swiftEmptyDictionarySingleton[64];
static char ina_oc_data___swiftEmptySetSingleton[64];
static char ina_oc_data___ZTISt20bad_array_new_length[128];
static char ina_oc_data___ZTVSt12length_error[128];
static char ina_oc_data___ZTVSt12out_of_range[128];
static char ina_oc_data___ZTISt12length_error[128];
static char ina_oc_data___ZTISt12out_of_range[128];
static char ina_oc_data___ZTVN10__cxxabiv117__class_type_infoE[128];
static char ina_oc_data___ZTVN10__cxxabiv120__si_class_type_infoE[128];
static char ina_oc_data___ZTISt9exception[128];
static char ina_oc_data___ZTINSt3__119__shared_weak_countE[128];
static char ina_oc_data___ZTVN10__cxxabiv120__function_type_infoE[128];
static char ina_oc_data___ZTVN10__cxxabiv119__pointer_type_infoE[128];

static void *ina_oc_slot____stderrp;
static void *ina_oc_slot____stdoutp;
static uintptr_t ina_oc_slot____stack_chk_guard = (uintptr_t)0x696e614f626a2100ull;
static unsigned ina_oc_slot__mach_task_self_ = 1;

/* SideStore lane data constants: real storage. */
static InaOCConstStr ina_oc_const__NSBackgroundColorAttributeName = {NULL, 1, "NSBackgroundColorAttributeName", 30, 0};
static void *ina_oc_slot__NSBackgroundColorAttributeName = &ina_oc_const__NSBackgroundColorAttributeName;
static InaOCConstStr ina_oc_const__NSDebugDescriptionErrorKey = {NULL, 1, "NSDebugDescriptionErrorKey", 26, 0};
static void *ina_oc_slot__NSDebugDescriptionErrorKey = &ina_oc_const__NSDebugDescriptionErrorKey;
static InaOCConstStr ina_oc_const__NSDefaultRunLoopMode = {NULL, 1, "kCFRunLoopDefaultMode", 21, 0};
static void *ina_oc_slot__NSDefaultRunLoopMode = &ina_oc_const__NSDefaultRunLoopMode;
static InaOCConstStr ina_oc_const__NSFilePathErrorKey = {NULL, 1, "NSFilePathErrorKey", 18, 0};
static void *ina_oc_slot__NSFilePathErrorKey = &ina_oc_const__NSFilePathErrorKey;
static InaOCConstStr ina_oc_const__NSFontAttributeName = {NULL, 1, "NSFontAttributeName", 19, 0};
static void *ina_oc_slot__NSFontAttributeName = &ina_oc_const__NSFontAttributeName;
static InaOCConstStr ina_oc_const__NSForegroundColorAttributeName = {NULL, 1, "NSForegroundColorAttributeName", 30, 0};
static void *ina_oc_slot__NSForegroundColorAttributeName = &ina_oc_const__NSForegroundColorAttributeName;
static InaOCConstStr ina_oc_const__NSKeyValueChangeNewKey = {NULL, 1, "NSKeyValueChangeNewKey", 22, 0};
static void *ina_oc_slot__NSKeyValueChangeNewKey = &ina_oc_const__NSKeyValueChangeNewKey;
static InaOCConstStr ina_oc_const__NSLinkAttributeName = {NULL, 1, "NSLinkAttributeName", 19, 0};
static void *ina_oc_slot__NSLinkAttributeName = &ina_oc_const__NSLinkAttributeName;
static InaOCConstStr ina_oc_const__NSLocalizedFailureErrorKey = {NULL, 1, "NSLocalizedFailureErrorKey", 26, 0};
static void *ina_oc_slot__NSLocalizedFailureErrorKey = &ina_oc_const__NSLocalizedFailureErrorKey;
static InaOCConstStr ina_oc_const__NSLocalizedFailureReasonErrorKey = {NULL, 1, "NSLocalizedFailureReasonErrorKey", 32, 0};
static void *ina_oc_slot__NSLocalizedFailureReasonErrorKey = &ina_oc_const__NSLocalizedFailureReasonErrorKey;
static InaOCConstStr ina_oc_const__NSLocalizedRecoverySuggestionErrorKey = {NULL, 1, "NSLocalizedRecoverySuggestionErrorKey", 37, 0};
static void *ina_oc_slot__NSLocalizedRecoverySuggestionErrorKey = &ina_oc_const__NSLocalizedRecoverySuggestionErrorKey;
static InaOCConstStr ina_oc_const__NSManagedObjectContextObjectsDidChangeNotification = {NULL, 1, "NSManagedObjectContextObjectsDidChangeNotification", 50, 0};
static void *ina_oc_slot__NSManagedObjectContextObjectsDidChangeNotification = &ina_oc_const__NSManagedObjectContextObjectsDidChangeNotification;
static InaOCConstStr ina_oc_const__NSManagedObjectContextWillSaveNotification = {NULL, 1, "NSManagedObjectContextWillSaveNotification", 42, 0};
static void *ina_oc_slot__NSManagedObjectContextWillSaveNotification = &ina_oc_const__NSManagedObjectContextWillSaveNotification;
static InaOCConstStr ina_oc_const__NSMultipleUnderlyingErrorsKey = {NULL, 1, "NSMultipleUnderlyingErrorsKey", 29, 0};
static void *ina_oc_slot__NSMultipleUnderlyingErrorsKey = &ina_oc_const__NSMultipleUnderlyingErrorsKey;
static InaOCConstStr ina_oc_const__NSNetServicesErrorCode = {NULL, 1, "NSNetServicesErrorCode", 22, 0};
static void *ina_oc_slot__NSNetServicesErrorCode = &ina_oc_const__NSNetServicesErrorCode;
static InaOCConstStr ina_oc_const__NSOSStatusErrorDomain = {NULL, 1, "NSOSStatusErrorDomain", 21, 0};
static void *ina_oc_slot__NSOSStatusErrorDomain = &ina_oc_const__NSOSStatusErrorDomain;
static InaOCConstStr ina_oc_const__NSOverwriteMergePolicy = {NULL, 1, "NSOverwriteMergePolicy", 22, 0};
static void *ina_oc_slot__NSOverwriteMergePolicy = &ina_oc_const__NSOverwriteMergePolicy;
static InaOCConstStr ina_oc_const__NSParagraphStyleAttributeName = {NULL, 1, "NSParagraphStyleAttributeName", 29, 0};
static void *ina_oc_slot__NSParagraphStyleAttributeName = &ina_oc_const__NSParagraphStyleAttributeName;
static InaOCConstStr ina_oc_const__NSRefreshedObjectsKey = {NULL, 1, "NSRefreshedObjectsKey", 21, 0};
static void *ina_oc_slot__NSRefreshedObjectsKey = &ina_oc_const__NSRefreshedObjectsKey;
static InaOCConstStr ina_oc_const__NSRunLoopCommonModes = {NULL, 1, "kCFRunLoopCommonModes", 21, 0};
static void *ina_oc_slot__NSRunLoopCommonModes = &ina_oc_const__NSRunLoopCommonModes;
static InaOCConstStr ina_oc_const__NSSQLitePragmasOption = {NULL, 1, "NSSQLitePragmasOption", 21, 0};
static void *ina_oc_slot__NSSQLitePragmasOption = &ina_oc_const__NSSQLitePragmasOption;
static InaOCConstStr ina_oc_const__NSStrikethroughStyleAttributeName = {NULL, 1, "NSStrikethroughStyleAttributeName", 33, 0};
static void *ina_oc_slot__NSStrikethroughStyleAttributeName = &ina_oc_const__NSStrikethroughStyleAttributeName;
static InaOCConstStr ina_oc_const__NSURLContentModificationDateKey = {NULL, 1, "NSURLContentModificationDateKey", 31, 0};
static void *ina_oc_slot__NSURLContentModificationDateKey = &ina_oc_const__NSURLContentModificationDateKey;
static InaOCConstStr ina_oc_const__NSURLErrorKey = {NULL, 1, "NSURLErrorKey", 13, 0};
static void *ina_oc_slot__NSURLErrorKey = &ina_oc_const__NSURLErrorKey;
static InaOCConstStr ina_oc_const__NSURLIsRegularFileKey = {NULL, 1, "NSURLIsRegularFileKey", 21, 0};
static void *ina_oc_slot__NSURLIsRegularFileKey = &ina_oc_const__NSURLIsRegularFileKey;
static InaOCConstStr ina_oc_const__NSURLIsSymbolicLinkKey = {NULL, 1, "NSURLIsSymbolicLinkKey", 22, 0};
static void *ina_oc_slot__NSURLIsSymbolicLinkKey = &ina_oc_const__NSURLIsSymbolicLinkKey;
static InaOCConstStr ina_oc_const__NSURLNameKey = {NULL, 1, "NSURLNameKey", 12, 0};
static void *ina_oc_slot__NSURLNameKey = &ina_oc_const__NSURLNameKey;
static InaOCConstStr ina_oc_const__NSURLVolumeAvailableCapacityForImportantUsageKey = {NULL, 1, "NSURLVolumeAvailableCapacityForImportantUsageKey", 48, 0};
static void *ina_oc_slot__NSURLVolumeAvailableCapacityForImportantUsageKey = &ina_oc_const__NSURLVolumeAvailableCapacityForImportantUsageKey;
static InaOCConstStr ina_oc_const__NSURLVolumeAvailableCapacityKey = {NULL, 1, "NSURLVolumeAvailableCapacityKey", 31, 0};
static void *ina_oc_slot__NSURLVolumeAvailableCapacityKey = &ina_oc_const__NSURLVolumeAvailableCapacityKey;
static InaOCConstStr ina_oc_const__NSURLVolumeTotalCapacityKey = {NULL, 1, "NSURLVolumeTotalCapacityKey", 27, 0};
static void *ina_oc_slot__NSURLVolumeTotalCapacityKey = &ina_oc_const__NSURLVolumeTotalCapacityKey;
static InaOCConstStr ina_oc_const__NSUnderlyingErrorKey = {NULL, 1, "NSUnderlyingErrorKey", 20, 0};
static void *ina_oc_slot__NSUnderlyingErrorKey = &ina_oc_const__NSUnderlyingErrorKey;
static InaOCConstStr ina_oc_const__NSUpdatedObjectsKey = {NULL, 1, "NSUpdatedObjectsKey", 19, 0};
static void *ina_oc_slot__NSUpdatedObjectsKey = &ina_oc_const__NSUpdatedObjectsKey;
static InaOCConstStr ina_oc_const__UIAccessibilityAnnouncementNotification = {NULL, 1, "UIAccessibilityAnnouncementNotification", 39, 0};
static void *ina_oc_slot__UIAccessibilityAnnouncementNotification = &ina_oc_const__UIAccessibilityAnnouncementNotification;
static InaOCConstStr ina_oc_const__UIAccessibilitySpeechAttributePunctuation = {NULL, 1, "UIAccessibilitySpeechAttributePunctuation", 41, 0};
static void *ina_oc_slot__UIAccessibilitySpeechAttributePunctuation = &ina_oc_const__UIAccessibilitySpeechAttributePunctuation;
static InaOCConstStr ina_oc_const__UIAccessibilitySpeechAttributeSpellOut = {NULL, 1, "UIAccessibilitySpeechAttributeSpellOut", 38, 0};
static void *ina_oc_slot__UIAccessibilitySpeechAttributeSpellOut = &ina_oc_const__UIAccessibilitySpeechAttributeSpellOut;
static InaOCConstStr ina_oc_const__UIApplicationDidBecomeActiveNotification = {NULL, 1, "UIApplicationDidBecomeActiveNotification", 40, 0};
static void *ina_oc_slot__UIApplicationDidBecomeActiveNotification = &ina_oc_const__UIApplicationDidBecomeActiveNotification;
static InaOCConstStr ina_oc_const__UICollectionElementKindSectionFooter = {NULL, 1, "UICollectionElementKindSectionFooter", 36, 0};
static void *ina_oc_slot__UICollectionElementKindSectionFooter = &ina_oc_const__UICollectionElementKindSectionFooter;
static InaOCConstStr ina_oc_const__UICollectionElementKindSectionHeader = {NULL, 1, "UICollectionElementKindSectionHeader", 36, 0};
static void *ina_oc_slot__UICollectionElementKindSectionHeader = &ina_oc_const__UICollectionElementKindSectionHeader;
static InaOCConstStr ina_oc_const__UIFontTextStyleCallout = {NULL, 1, "UICTFontTextStyleCallout", 24, 0};
static void *ina_oc_slot__UIFontTextStyleCallout = &ina_oc_const__UIFontTextStyleCallout;
static InaOCConstStr ina_oc_const__UIFontTextStyleFootnote = {NULL, 1, "UICTFontTextStyleFootnote", 25, 0};
static void *ina_oc_slot__UIFontTextStyleFootnote = &ina_oc_const__UIFontTextStyleFootnote;
static InaOCConstStr ina_oc_const__UIFontTextStyleHeadline = {NULL, 1, "UICTFontTextStyleHeadline", 25, 0};
static void *ina_oc_slot__UIFontTextStyleHeadline = &ina_oc_const__UIFontTextStyleHeadline;
static InaOCConstStr ina_oc_const__UIFontTextStyleLargeTitle = {NULL, 1, "UICTFontTextStyleLargeTitle", 27, 0};
static void *ina_oc_slot__UIFontTextStyleLargeTitle = &ina_oc_const__UIFontTextStyleLargeTitle;
static InaOCConstStr ina_oc_const__UIFontTextStyleSubheadline = {NULL, 1, "UICTFontTextStyleSubheadline", 28, 0};
static void *ina_oc_slot__UIFontTextStyleSubheadline = &ina_oc_const__UIFontTextStyleSubheadline;
static InaOCConstStr ina_oc_const__UIFontTextStyleTitle1 = {NULL, 1, "UICTFontTextStyleTitle1", 23, 0};
static void *ina_oc_slot__UIFontTextStyleTitle1 = &ina_oc_const__UIFontTextStyleTitle1;
static InaOCConstStr ina_oc_const__UIFontTextStyleTitle2 = {NULL, 1, "UICTFontTextStyleTitle2", 23, 0};
static void *ina_oc_slot__UIFontTextStyleTitle2 = &ina_oc_const__UIFontTextStyleTitle2;
static InaOCConstStr ina_oc_const__UIFontTextStyleTitle3 = {NULL, 1, "UICTFontTextStyleTitle3", 23, 0};
static void *ina_oc_slot__UIFontTextStyleTitle3 = &ina_oc_const__UIFontTextStyleTitle3;
static InaOCConstStr ina_oc_const__UIImagePickerControllerEditedImage = {NULL, 1, "UIImagePickerControllerEditedImage", 34, 0};
static void *ina_oc_slot__UIImagePickerControllerEditedImage = &ina_oc_const__UIImagePickerControllerEditedImage;
static InaOCConstStr ina_oc_const__UISheetPresentationControllerDetentIdentifierLarge = {NULL, 1, "UISheetPresentationControllerDetentIdentifierLarge", 50, 0};
static void *ina_oc_slot__UISheetPresentationControllerDetentIdentifierLarge = &ina_oc_const__UISheetPresentationControllerDetentIdentifierLarge;
static InaOCConstStr ina_oc_const__UISheetPresentationControllerDetentIdentifierMedium = {NULL, 1, "UISheetPresentationControllerDetentIdentifierMedium", 51, 0};
static void *ina_oc_slot__UISheetPresentationControllerDetentIdentifierMedium = &ina_oc_const__UISheetPresentationControllerDetentIdentifierMedium;
static InaOCConstStr ina_oc_const__UITextContentTypePassword = {NULL, 1, "password", 8, 0};
static void *ina_oc_slot__UITextContentTypePassword = &ina_oc_const__UITextContentTypePassword;
static InaOCConstStr ina_oc_const__UITextContentTypeURL = {NULL, 1, "URL", 3, 0};
static void *ina_oc_slot__UITextContentTypeURL = &ina_oc_const__UITextContentTypeURL;
static InaOCConstStr ina_oc_const__UITextContentTypeUsername = {NULL, 1, "username", 8, 0};
static void *ina_oc_slot__UITextContentTypeUsername = &ina_oc_const__UITextContentTypeUsername;
static InaOCConstStr ina_oc_const__UITextFieldTextDidChangeNotification = {NULL, 1, "UITextFieldTextDidChangeNotification", 36, 0};
static void *ina_oc_slot__UITextFieldTextDidChangeNotification = &ina_oc_const__UITextFieldTextDidChangeNotification;
static InaOCConstStr ina_oc_const__kCACornerCurveContinuous = {NULL, 1, "continuous", 10, 0};
static void *ina_oc_slot__kCACornerCurveContinuous = &ina_oc_const__kCACornerCurveContinuous;
static InaOCConstStr ina_oc_const__kCAMediaTimingFunctionEaseInEaseOut = {NULL, 1, "easeInEaseOut", 13, 0};
static void *ina_oc_slot__kCAMediaTimingFunctionEaseInEaseOut = &ina_oc_const__kCAMediaTimingFunctionEaseInEaseOut;
static InaOCConstStr ina_oc_const__kCFBundleIdentifierKey = {NULL, 1, "kCFBundleIdentifierKey", 22, 0};
static void *ina_oc_slot__kCFBundleIdentifierKey = &ina_oc_const__kCFBundleIdentifierKey;
static InaOCConstStr ina_oc_const__kCFBundleVersionKey = {NULL, 1, "kCFBundleVersionKey", 19, 0};
static void *ina_oc_slot__kCFBundleVersionKey = &ina_oc_const__kCFBundleVersionKey;
static InaOCConstStr ina_oc_const__kCFHTTPVersion1_1 = {NULL, 1, "HTTP/1.1", 8, 0};
static void *ina_oc_slot__kCFHTTPVersion1_1 = &ina_oc_const__kCFHTTPVersion1_1;
static InaOCConstStr ina_oc_const__kCFStreamPropertySSLContext = {NULL, 1, "kCFStreamPropertySSLContext", 27, 0};
static void *ina_oc_slot__kCFStreamPropertySSLContext = &ina_oc_const__kCFStreamPropertySSLContext;
static InaOCConstStr ina_oc_const__kCFStreamPropertySSLPeerTrust = {NULL, 1, "kCFStreamPropertySSLPeerTrust", 29, 0};
static void *ina_oc_slot__kCFStreamPropertySSLPeerTrust = &ina_oc_const__kCFStreamPropertySSLPeerTrust;
static InaOCConstStr ina_oc_const__kCFStreamPropertySocketSecurityLevel = {NULL, 1, "kCFStreamPropertySocketSecurityLevel", 36, 0};
static void *ina_oc_slot__kCFStreamPropertySocketSecurityLevel = &ina_oc_const__kCFStreamPropertySocketSecurityLevel;
static InaOCConstStr ina_oc_const__kCFStreamSSLPeerName = {NULL, 1, "kCFStreamSSLPeerName", 20, 0};
static void *ina_oc_slot__kCFStreamSSLPeerName = &ina_oc_const__kCFStreamSSLPeerName;
static InaOCConstStr ina_oc_const__kCFStreamSocketSecurityLevelNegotiatedSSL = {NULL, 1, "kCFStreamSocketSecurityLevelNegotiatedSSL", 41, 0};
static void *ina_oc_slot__kCFStreamSocketSecurityLevelNegotiatedSSL = &ina_oc_const__kCFStreamSocketSecurityLevelNegotiatedSSL;
static InaOCConstStr ina_oc_const__kCGImagePropertyJFIFDictionary = {NULL, 1, "kCGImagePropertyJFIFDictionary", 30, 0};
static void *ina_oc_slot__kCGImagePropertyJFIFDictionary = &ina_oc_const__kCGImagePropertyJFIFDictionary;
static InaOCConstStr ina_oc_const__kCGImagePropertyJFIFIsProgressive = {NULL, 1, "kCGImagePropertyJFIFIsProgressive", 33, 0};
static void *ina_oc_slot__kCGImagePropertyJFIFIsProgressive = &ina_oc_const__kCGImagePropertyJFIFIsProgressive;
static double ina_oc_num__NSFoundationVersionNumber = 3000.0;
static unsigned long long ina_oc_num__UIAccessibilityTraitButton = 1ull;
static unsigned long long ina_oc_num__UIAccessibilityTraitHeader = 64ull;
static unsigned long long ina_oc_num__UIAccessibilityTraitNotEnabled = 8ull;
static unsigned long long ina_oc_num__UIAccessibilityTraitUpdatesFrequently = 1024ull;
static unsigned long long ina_oc_num__UIBackgroundTaskInvalid = 0ull;
static double ina_oc_num__UIFontWeightBold = 0.4;
static double ina_oc_num__UIFontWeightMedium = 0.23;
static double ina_oc_num__UIFontWeightRegular = 0.0;
static double ina_oc_num__UIFontWeightSemibold = 0.3;
static double ina_oc_num__UITableViewAutomaticDimension = -1.0;
static double ina_oc_num__UIViewNoIntrinsicMetric = -1.0;
static double ina_oc_num__kCFAbsoluteTimeIntervalSince1970 = 978307200.0;
static unsigned long long ina_oc_num__swift_isaMask = 0x00007ffffffffff8ull;
static char ina_oc_zero__NSDirectionalEdgeInsetsZero[32];
static char ina_oc_zero__UIEdgeInsetsZero[32];
static char ina_oc_zero__UILayoutFittingCompressedSize[16];
static char ina_oc_data___ZNSt3__14coutE[1024];
static char ina_oc_data___ZNSt3__15ctypeIcE2idE[512];
static char ina_oc_data___ZTINSt3__113basic_istreamIcNS_11char_traitsIcEEEE[512];
static char ina_oc_data___ZTINSt3__113basic_ostreamIcNS_11char_traitsIcEEEE[512];
static char ina_oc_data___ZTINSt3__114basic_iostreamIcNS_11char_traitsIcEEEE[512];
static char ina_oc_data___ZTINSt3__115basic_streambufIcNS_11char_traitsIcEEEE[512];
static char ina_oc_data___ZTVNSt3__115basic_streambufIcNS_11char_traitsIcEEEE[512];


/* ---------- host forwarding (lazy dlopen/dlsym) ---------- */
struct InaOCFwd { const char *host; void *cache; int state; };
static struct InaOCFwd ina_oc_fwds[] = {
    {"_ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4findEcm", NULL, 0}, /* __ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4findEcm */
    {"_ZNSt11logic_errorC2EPKc", NULL, 0}, /* __ZNSt11logic_errorC2EPKc */
    {"_ZNSt12length_errorD1Ev", NULL, 0}, /* __ZNSt12length_errorD1Ev */
    {"_ZNSt12out_of_rangeD1Ev", NULL, 0}, /* __ZNSt12out_of_rangeD1Ev */
    {"_ZNSt20bad_array_new_lengthC1Ev", NULL, 0}, /* __ZNSt20bad_array_new_lengthC1Ev */
    {"_ZNSt20bad_array_new_lengthD1Ev", NULL, 0}, /* __ZNSt20bad_array_new_lengthD1Ev */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE2atEm", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE2atEm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKcm", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKcm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC2ERKS5_mmRKS4_", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC2ERKS5_mmRKS4_ */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_ */
    {"_ZNSt3__119__shared_weak_count14__release_weakEv", NULL, 0}, /* __ZNSt3__119__shared_weak_count14__release_weakEv */
    {"_ZNSt3__119__shared_weak_countD2Ev", NULL, 0}, /* __ZNSt3__119__shared_weak_countD2Ev */
    {"_ZNSt3__19to_stringEm", NULL, 0}, /* __ZNSt3__19to_stringEm */
    {"_ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_", NULL, 0}, /* __ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_ */
    {"_ZNSt9exceptionD2Ev", NULL, 0}, /* __ZNSt9exceptionD2Ev */
    {"_ZSt9terminatev", NULL, 0}, /* __ZSt9terminatev */
    {"__cxa_allocate_exception", NULL, 0}, /* ___cxa_allocate_exception */
    {"__cxa_begin_catch", NULL, 0}, /* ___cxa_begin_catch */
    {"__cxa_end_catch", NULL, 0}, /* ___cxa_end_catch */
    {"__cxa_free_exception", NULL, 0}, /* ___cxa_free_exception */
    {"__cxa_guard_acquire", NULL, 0}, /* ___cxa_guard_acquire */
    {"__cxa_guard_release", NULL, 0}, /* ___cxa_guard_release */
    {"__cxa_rethrow", NULL, 0}, /* ___cxa_rethrow */
    {"__cxa_throw", NULL, 0}, /* ___cxa_throw */
    {"__gxx_personality_v0", NULL, 0}, /* ___gxx_personality_v0 */
    {"crc32", NULL, 0}, /* _crc32 */
    {"deflate", NULL, 0}, /* _deflate */
    {"deflateBound", NULL, 0}, /* _deflateBound */
    {"deflateEnd", NULL, 0}, /* _deflateEnd */
    {"deflateInit2_", NULL, 0}, /* _deflateInit2_ */
    {"get_crc_table", NULL, 0}, /* _get_crc_table */
    {"inflate", NULL, 0}, /* _inflate */
    {"inflateEnd", NULL, 0}, /* _inflateEnd */
    {"inflateInit2_", NULL, 0}, /* _inflateInit2_ */
    {"ACCESS_DESCRIPTION_free", NULL, 0}, /* _ACCESS_DESCRIPTION_free */
    {"ASN1_TIME_to_tm", NULL, 0}, /* _ASN1_TIME_to_tm */
    {"ASN1_TYPE_free", NULL, 0}, /* _ASN1_TYPE_free */
    {"ASN1_generate_nconf", NULL, 0}, /* _ASN1_generate_nconf */
    {"BIO_ctrl", NULL, 0}, /* _BIO_ctrl */
    {"BIO_free", NULL, 0}, /* _BIO_free */
    {"BIO_new", NULL, 0}, /* _BIO_new */
    {"BIO_new_file", NULL, 0}, /* _BIO_new_file */
    {"BIO_new_mem_buf", NULL, 0}, /* _BIO_new_mem_buf */
    {"BIO_puts", NULL, 0}, /* _BIO_puts */
    {"BIO_s_mem", NULL, 0}, /* _BIO_s_mem */
    {"BIO_write", NULL, 0}, /* _BIO_write */
    {"CMS_ContentInfo_free", NULL, 0}, /* _CMS_ContentInfo_free */
    {"CMS_add1_signer", NULL, 0}, /* _CMS_add1_signer */
    {"CMS_final", NULL, 0}, /* _CMS_final */
    {"CMS_get0_content", NULL, 0}, /* _CMS_get0_content */
    {"CMS_sign", NULL, 0}, /* _CMS_sign */
    {"CMS_signed_add1_attr", NULL, 0}, /* _CMS_signed_add1_attr */
    {"CMS_signed_add1_attr_by_OBJ", NULL, 0}, /* _CMS_signed_add1_attr_by_OBJ */
    {"CRYPTO_free", NULL, 0}, /* _CRYPTO_free */
    {"ERR_print_errors_fp", NULL, 0}, /* _ERR_print_errors_fp */
    {"EVP_sha256", NULL, 0}, /* _EVP_sha256 */
    {"NCONF_free", NULL, 0}, /* _NCONF_free */
    {"NCONF_get_string", NULL, 0}, /* _NCONF_get_string */
    {"NCONF_load_bio", NULL, 0}, /* _NCONF_load_bio */
    {"NCONF_new", NULL, 0}, /* _NCONF_new */
    {"OBJ_obj2nid", NULL, 0}, /* _OBJ_obj2nid */
    {"OBJ_txt2obj", NULL, 0}, /* _OBJ_txt2obj */
    {"OCSP_BASICRESP_free", NULL, 0}, /* _OCSP_BASICRESP_free */
    {"OCSP_CERTID_free", NULL, 0}, /* _OCSP_CERTID_free */
    {"OCSP_REQUEST_free", NULL, 0}, /* _OCSP_REQUEST_free */
    {"OCSP_REQUEST_new", NULL, 0}, /* _OCSP_REQUEST_new */
    {"OCSP_RESPONSE_free", NULL, 0}, /* _OCSP_RESPONSE_free */
    {"OCSP_cert_to_id", NULL, 0}, /* _OCSP_cert_to_id */
    {"OCSP_request_add0_id", NULL, 0}, /* _OCSP_request_add0_id */
    {"OCSP_resp_find_status", NULL, 0}, /* _OCSP_resp_find_status */
    {"OCSP_response_get1_basic", NULL, 0}, /* _OCSP_response_get1_basic */
    {"OCSP_response_status", NULL, 0}, /* _OCSP_response_status */
    {"OPENSSL_die", NULL, 0}, /* _OPENSSL_die */
    {"OPENSSL_sk_new_null", NULL, 0}, /* _OPENSSL_sk_new_null */
    {"OPENSSL_sk_num", NULL, 0}, /* _OPENSSL_sk_num */
    {"OPENSSL_sk_pop_free", NULL, 0}, /* _OPENSSL_sk_pop_free */
    {"OPENSSL_sk_push", NULL, 0}, /* _OPENSSL_sk_push */
    {"OPENSSL_sk_value", NULL, 0}, /* _OPENSSL_sk_value */
    {"OSSL_PROVIDER_load", NULL, 0}, /* _OSSL_PROVIDER_load */
    {"PEM_read_bio_PrivateKey", NULL, 0}, /* _PEM_read_bio_PrivateKey */
    {"PEM_read_bio_X509", NULL, 0}, /* _PEM_read_bio_X509 */
    {"PKCS12_free", NULL, 0}, /* _PKCS12_free */
    {"PKCS12_parse", NULL, 0}, /* _PKCS12_parse */
    {"PKCS12_verify_mac", NULL, 0}, /* _PKCS12_verify_mac */
    {"SHA1", NULL, 0}, /* _SHA1 */
    {"SHA256", NULL, 0}, /* _SHA256 */
    {"X509_ATTRIBUTE_new", NULL, 0}, /* _X509_ATTRIBUTE_new */
    {"X509_ATTRIBUTE_set1_data", NULL, 0}, /* _X509_ATTRIBUTE_set1_data */
    {"X509_ATTRIBUTE_set1_object", NULL, 0}, /* _X509_ATTRIBUTE_set1_object */
    {"X509_NAME_ENTRY_get_data", NULL, 0}, /* _X509_NAME_ENTRY_get_data */
    {"X509_NAME_get_entry", NULL, 0}, /* _X509_NAME_get_entry */
    {"X509_NAME_get_index_by_NID", NULL, 0}, /* _X509_NAME_get_index_by_NID */
    {"X509_check_private_key", NULL, 0}, /* _X509_check_private_key */
    {"X509_free", NULL, 0}, /* _X509_free */
    {"X509_get0_notAfter", NULL, 0}, /* _X509_get0_notAfter */
    {"X509_get_ext_d2i", NULL, 0}, /* _X509_get_ext_d2i */
    {"X509_get_subject_name", NULL, 0}, /* _X509_get_subject_name */
    {"X509_issuer_name_hash", NULL, 0}, /* _X509_issuer_name_hash */
    {"d2i_CMS_bio", NULL, 0}, /* _d2i_CMS_bio */
    {"d2i_OCSP_RESPONSE", NULL, 0}, /* _d2i_OCSP_RESPONSE */
    {"d2i_PKCS12_bio", NULL, 0}, /* _d2i_PKCS12_bio */
    {"d2i_PrivateKey_bio", NULL, 0}, /* _d2i_PrivateKey_bio */
    {"d2i_X509_bio", NULL, 0}, /* _d2i_X509_bio */
    {"i2d_CMS_bio", NULL, 0}, /* _i2d_CMS_bio */
    {"i2d_OCSP_REQUEST", NULL, 0}, /* _i2d_OCSP_REQUEST */
    {"objc_setHook_getClass", NULL, 0}, /* _objc_setHook_getClass */
    {"_Unwind_Backtrace", NULL, 0}, /* __Unwind_Backtrace */
    {"_Unwind_GetDataRelBase", NULL, 0}, /* __Unwind_GetDataRelBase */
    {"_Unwind_GetIP", NULL, 0}, /* __Unwind_GetIP */
    {"_Unwind_GetIPInfo", NULL, 0}, /* __Unwind_GetIPInfo */
    {"_Unwind_GetLanguageSpecificData", NULL, 0}, /* __Unwind_GetLanguageSpecificData */
    {"_Unwind_GetRegionStart", NULL, 0}, /* __Unwind_GetRegionStart */
    {"_Unwind_GetTextRelBase", NULL, 0}, /* __Unwind_GetTextRelBase */
    {"_Unwind_SetGR", NULL, 0}, /* __Unwind_SetGR */
    {"_Unwind_SetIP", NULL, 0}, /* __Unwind_SetIP */
    {"__cxa_atexit", NULL, 0}, /* ___cxa_atexit */
    {"__memcpy_chk", NULL, 0}, /* ___memcpy_chk */
    {"__memset_chk", NULL, 0}, /* ___memset_chk */
    {"__stack_chk_fail", NULL, 0}, /* ___stack_chk_fail */
    {"accept", NULL, 0}, /* _accept */
    {"access", NULL, 0}, /* _access */
    {"acos", NULL, 0}, /* _acos */
    {"acosf", NULL, 0}, /* _acosf */
    {"acosh", NULL, 0}, /* _acosh */
    {"acoshf", NULL, 0}, /* _acoshf */
    {"arc4random", NULL, 0}, /* _arc4random */
    {"asin", NULL, 0}, /* _asin */
    {"asinf", NULL, 0}, /* _asinf */
    {"asinh", NULL, 0}, /* _asinh */
    {"asinhf", NULL, 0}, /* _asinhf */
    {"atan", NULL, 0}, /* _atan */
    {"atan2", NULL, 0}, /* _atan2 */
    {"atan2f", NULL, 0}, /* _atan2f */
    {"atanf", NULL, 0}, /* _atanf */
    {"atanh", NULL, 0}, /* _atanh */
    {"atanhf", NULL, 0}, /* _atanhf */
    {"basename", NULL, 0}, /* _basename */
    {"bind", NULL, 0}, /* _bind */
    {"bsearch", NULL, 0}, /* _bsearch */
    {"bzero", NULL, 0}, /* _bzero */
    {"cbrt", NULL, 0}, /* _cbrt */
    {"cbrtf", NULL, 0}, /* _cbrtf */
    {"chmod", NULL, 0}, /* _chmod */
    {"clock_gettime", NULL, 0}, /* _clock_gettime */
    {"close", NULL, 0}, /* _close */
    {"closedir", NULL, 0}, /* _closedir */
    {"confstr", NULL, 0}, /* _confstr */
    {"connect", NULL, 0}, /* _connect */
    {"copyfile", NULL, 0}, /* _copyfile */
    {"cosf", NULL, 0}, /* _cosf */
    {"cosh", NULL, 0}, /* _cosh */
    {"coshf", NULL, 0}, /* _coshf */
    {"dirfd", NULL, 0}, /* _dirfd */
    {"dlclose", NULL, 0}, /* _dlclose */
    {"dlerror", NULL, 0}, /* _dlerror */
    {"dlopen", NULL, 0}, /* _dlopen */
    {"dlsym", NULL, 0}, /* _dlsym */
    {"dup", NULL, 0}, /* _dup */
    {"dup2", NULL, 0}, /* _dup2 */
    {"erf", NULL, 0}, /* _erf */
    {"erfc", NULL, 0}, /* _erfc */
    {"erfcf", NULL, 0}, /* _erfcf */
    {"erff", NULL, 0}, /* _erff */
    {"errx", NULL, 0}, /* _errx */
    {"exp2", NULL, 0}, /* _exp2 */
    {"exp2f", NULL, 0}, /* _exp2f */
    {"expf", NULL, 0}, /* _expf */
    {"expm1", NULL, 0}, /* _expm1 */
    {"expm1f", NULL, 0}, /* _expm1f */
    {"fchmod", NULL, 0}, /* _fchmod */
    {"fclose", NULL, 0}, /* _fclose */
    {"fcntl", NULL, 0}, /* _fcntl */
    {"fcopyfile", NULL, 0}, /* _fcopyfile */
    {"fdopen", NULL, 0}, /* _fdopen */
    {"fdopendir", NULL, 0}, /* _fdopendir */
    {"feof", NULL, 0}, /* _feof */
    {"ferror", NULL, 0}, /* _ferror */
    {"fflush", NULL, 0}, /* _fflush */
    {"fgets", NULL, 0}, /* _fgets */
    {"fgetxattr", NULL, 0}, /* _fgetxattr */
    {"flistxattr", NULL, 0}, /* _flistxattr */
    {"flockfile", NULL, 0}, /* _flockfile */
    {"fopen", NULL, 0}, /* _fopen */
    {"fopen", NULL, 0}, /* _fopen$DARWIN_EXTSN */
    {"fputc", NULL, 0}, /* _fputc */
    {"fputs", NULL, 0}, /* _fputs */
    {"fread", NULL, 0}, /* _fread */
    {"freeaddrinfo", NULL, 0}, /* _freeaddrinfo */
    {"freeifaddrs", NULL, 0}, /* _freeifaddrs */
    {"fremovexattr", NULL, 0}, /* _fremovexattr */
    {"fseek", NULL, 0}, /* _fseek */
    {"fseeko", NULL, 0}, /* _fseeko */
    {"fsetxattr", NULL, 0}, /* _fsetxattr */
    {"fstat", NULL, 0}, /* _fstat */
    {"fsync", NULL, 0}, /* _fsync */
    {"ftell", NULL, 0}, /* _ftell */
    {"ftello", NULL, 0}, /* _ftello */
    {"ftruncate", NULL, 0}, /* _ftruncate */
    {"fts_close", NULL, 0}, /* _fts_close */
    {"fts_open", NULL, 0}, /* _fts_open */
    {"fts_read", NULL, 0}, /* _fts_read */
    {"funlockfile", NULL, 0}, /* _funlockfile */
    {"futimens", NULL, 0}, /* _futimens */
    {"fwrite", NULL, 0}, /* _fwrite */
    {"gai_strerror", NULL, 0}, /* _gai_strerror */
    {"getaddrinfo", NULL, 0}, /* _getaddrinfo */
    {"getcwd", NULL, 0}, /* _getcwd */
    {"getenv", NULL, 0}, /* _getenv */
    {"getifaddrs", NULL, 0}, /* _getifaddrs */
    {"getnameinfo", NULL, 0}, /* _getnameinfo */
    {"getpeername", NULL, 0}, /* _getpeername */
    {"getsectiondata", NULL, 0}, /* _getsectiondata */
    {"getsockname", NULL, 0}, /* _getsockname */
    {"getsockopt", NULL, 0}, /* _getsockopt */
    {"gettimeofday", NULL, 0}, /* _gettimeofday */
    {"gmtime_r", NULL, 0}, /* _gmtime_r */
    {"hypot", NULL, 0}, /* _hypot */
    {"hypotf", NULL, 0}, /* _hypotf */
    {"if_nametoindex", NULL, 0}, /* _if_nametoindex */
    {"inet_ntop", NULL, 0}, /* _inet_ntop */
    {"inet_pton", NULL, 0}, /* _inet_pton */
    {"lgamma_r", NULL, 0}, /* _lgamma_r */
    {"lgammaf_r", NULL, 0}, /* _lgammaf_r */
    {"link", NULL, 0}, /* _link */
    {"listen", NULL, 0}, /* _listen */
    {"localtime", NULL, 0}, /* _localtime */
    {"localtime_r", NULL, 0}, /* _localtime_r */
    {"log10", NULL, 0}, /* _log10 */
    {"log10f", NULL, 0}, /* _log10f */
    {"log1p", NULL, 0}, /* _log1p */
    {"log1pf", NULL, 0}, /* _log1pf */
    {"log2", NULL, 0}, /* _log2 */
    {"log2f", NULL, 0}, /* _log2f */
    {"logf", NULL, 0}, /* _logf */
    {"lroundf", NULL, 0}, /* _lroundf */
    {"lseek", NULL, 0}, /* _lseek */
    {"lstat", NULL, 0}, /* _lstat */
    {"memchr", NULL, 0}, /* _memchr */
    {"mkdir", NULL, 0}, /* _mkdir */
    {"mktime", NULL, 0}, /* _mktime */
    {"mlock", NULL, 0}, /* _mlock */
    {"mmap", NULL, 0}, /* _mmap */
    {"msync", NULL, 0}, /* _msync */
    {"munlock", NULL, 0}, /* _munlock */
    {"munmap", NULL, 0}, /* _munmap */
    {"newlocale", NULL, 0}, /* _newlocale */
    {"nftw", NULL, 0}, /* _nftw */
    {"open", NULL, 0}, /* _open */
    {"opendir", NULL, 0}, /* _opendir */
    {"perror", NULL, 0}, /* _perror */
    {"pipe", NULL, 0}, /* _pipe */
    {"poll", NULL, 0}, /* _poll */
    {"posix_memalign", NULL, 0}, /* _posix_memalign */
    {"powf", NULL, 0}, /* _powf */
    {"pread", NULL, 0}, /* _pread */
    {"pthread_attr_destroy", NULL, 0}, /* _pthread_attr_destroy */
    {"pthread_attr_init", NULL, 0}, /* _pthread_attr_init */
    {"pthread_attr_setstacksize", NULL, 0}, /* _pthread_attr_setstacksize */
    {"pthread_cond_broadcast", NULL, 0}, /* _pthread_cond_broadcast */
    {"pthread_cond_destroy", NULL, 0}, /* _pthread_cond_destroy */
    {"pthread_cond_init", NULL, 0}, /* _pthread_cond_init */
    {"pthread_cond_signal", NULL, 0}, /* _pthread_cond_signal */
    {"pthread_cond_timedwait", NULL, 0}, /* _pthread_cond_timedwait */
    {"pthread_cond_wait", NULL, 0}, /* _pthread_cond_wait */
    {"pthread_create", NULL, 0}, /* _pthread_create */
    {"pthread_detach", NULL, 0}, /* _pthread_detach */
    {"pthread_equal", NULL, 0}, /* _pthread_equal */
    {"pthread_getname_np", NULL, 0}, /* _pthread_getname_np */
    {"pthread_getspecific", NULL, 0}, /* _pthread_getspecific */
    {"pthread_join", NULL, 0}, /* _pthread_join */
    {"pthread_key_create", NULL, 0}, /* _pthread_key_create */
    {"pthread_key_delete", NULL, 0}, /* _pthread_key_delete */
    {"pthread_mutex_destroy", NULL, 0}, /* _pthread_mutex_destroy */
    {"pthread_mutex_init", NULL, 0}, /* _pthread_mutex_init */
    {"pthread_mutex_lock", NULL, 0}, /* _pthread_mutex_lock */
    {"pthread_mutex_trylock", NULL, 0}, /* _pthread_mutex_trylock */
    {"pthread_mutex_unlock", NULL, 0}, /* _pthread_mutex_unlock */
    {"pthread_mutexattr_destroy", NULL, 0}, /* _pthread_mutexattr_destroy */
    {"pthread_mutexattr_init", NULL, 0}, /* _pthread_mutexattr_init */
    {"pthread_mutexattr_settype", NULL, 0}, /* _pthread_mutexattr_settype */
    {"pthread_once", NULL, 0}, /* _pthread_once */
    {"pthread_rwlock_destroy", NULL, 0}, /* _pthread_rwlock_destroy */
    {"pthread_rwlock_init", NULL, 0}, /* _pthread_rwlock_init */
    {"pthread_rwlock_rdlock", NULL, 0}, /* _pthread_rwlock_rdlock */
    {"pthread_rwlock_unlock", NULL, 0}, /* _pthread_rwlock_unlock */
    {"pthread_rwlock_wrlock", NULL, 0}, /* _pthread_rwlock_wrlock */
    {"pthread_self", NULL, 0}, /* _pthread_self */
    {"pthread_setname_np", NULL, 0}, /* _pthread_setname_np */
    {"pthread_setspecific", NULL, 0}, /* _pthread_setspecific */
    {"putc_unlocked", NULL, 0}, /* _putc_unlocked */
    {"pwrite", NULL, 0}, /* _pwrite */
    {"qsort", NULL, 0}, /* _qsort */
    {"rand", NULL, 0}, /* _rand */
    {"readdir", NULL, 0}, /* _readdir */
    {"readdir_r", NULL, 0}, /* _readdir_r */
    {"readlink", NULL, 0}, /* _readlink */
    {"readpassphrase", NULL, 0}, /* _readpassphrase */
    {"realpath", NULL, 0}, /* _realpath$DARWIN_EXTSN */
    {"recv", NULL, 0}, /* _recv */
    {"recvmsg", NULL, 0}, /* _recvmsg */
    {"remove", NULL, 0}, /* _remove */
    {"rename", NULL, 0}, /* _rename */
    {"sched_yield", NULL, 0}, /* _sched_yield */
    {"select", NULL, 0}, /* _select */
    {"send", NULL, 0}, /* _send */
    {"sendfile", NULL, 0}, /* _sendfile */
    {"sendmsg", NULL, 0}, /* _sendmsg */
    {"setenv", NULL, 0}, /* _setenv */
    {"setsockopt", NULL, 0}, /* _setsockopt */
    {"shutdown", NULL, 0}, /* _shutdown */
    {"sigaction", NULL, 0}, /* _sigaction */
    {"signal", NULL, 0}, /* _signal */
    {"sinf", NULL, 0}, /* _sinf */
    {"sinh", NULL, 0}, /* _sinh */
    {"sinhf", NULL, 0}, /* _sinhf */
    {"socket", NULL, 0}, /* _socket */
    {"socketpair", NULL, 0}, /* _socketpair */
    {"srand", NULL, 0}, /* _srand */
    {"sscanf", NULL, 0}, /* _sscanf */
    {"stat", NULL, 0}, /* _stat */
    {"strerror", NULL, 0}, /* _strerror */
    {"strerror_r", NULL, 0}, /* _strerror_r */
    {"strftime", NULL, 0}, /* _strftime */
    {"strnlen", NULL, 0}, /* _strnlen */
    {"strpbrk", NULL, 0}, /* _strpbrk */
    {"strptime_l", NULL, 0}, /* _strptime_l */
    {"strtol", NULL, 0}, /* _strtol */
    {"strtoll", NULL, 0}, /* _strtoll */
    {"symlink", NULL, 0}, /* _symlink */
    {"sysconf", NULL, 0}, /* _sysconf */
    {"tanf", NULL, 0}, /* _tanf */
    {"tanh", NULL, 0}, /* _tanh */
    {"tanhf", NULL, 0}, /* _tanhf */
    {"tgamma", NULL, 0}, /* _tgamma */
    {"tgammaf", NULL, 0}, /* _tgammaf */
    {"timegm", NULL, 0}, /* _timegm */
    {"unlink", NULL, 0}, /* _unlink */
    {"unsetenv", NULL, 0}, /* _unsetenv */
    {"vsnprintf", NULL, 0}, /* _vsnprintf */
    {"waitpid", NULL, 0}, /* _waitpid */
    {"writev", NULL, 0}, /* _writev */
    {"CFDataCreateMutable", NULL, 0}, /* _CFDataCreateMutable */
    {"CGBitmapContextCreateImage", NULL, 0}, /* _CGBitmapContextCreateImage */
    {"CGColorSpaceCreateDeviceRGB", NULL, 0}, /* _CGColorSpaceCreateDeviceRGB */
    {"CGColorSpaceGetNumberOfComponents", NULL, 0}, /* _CGColorSpaceGetNumberOfComponents */
    {"CGContextAddPath", NULL, 0}, /* _CGContextAddPath */
    {"CGContextSetLineWidth", NULL, 0}, /* _CGContextSetLineWidth */
    {"CGContextSetStrokeColorWithColor", NULL, 0}, /* _CGContextSetStrokeColorWithColor */
    {"CGContextStrokePath", NULL, 0}, /* _CGContextStrokePath */
    {"CGPathCreateWithRoundedRect", NULL, 0}, /* _CGPathCreateWithRoundedRect */
    {"CGImageSourceCreateThumbnailAtIndex", NULL, 0}, /* _CGImageSourceCreateThumbnailAtIndex */
    {"SecCertificateCreateWithData", NULL, 0}, /* _SecCertificateCreateWithData */
    {"SecPolicyCreateSSL", NULL, 0}, /* _SecPolicyCreateSSL */
    {"SecTrustCreateWithCertificates", NULL, 0}, /* _SecTrustCreateWithCertificates */
    {"SecTrustEvaluateAsync", NULL, 0}, /* _SecTrustEvaluateAsync */
    {"SecTrustEvaluateAsyncWithError", NULL, 0}, /* _SecTrustEvaluateAsyncWithError */
    {"SecTrustSetAnchorCertificates", NULL, 0}, /* _SecTrustSetAnchorCertificates */
    {"SecTrustSetAnchorCertificatesOnly", NULL, 0}, /* _SecTrustSetAnchorCertificatesOnly */
    {"sec_protocol_metadata_get_negotiated_protocol", NULL, 0}, /* _sec_protocol_metadata_get_negotiated_protocol */
    {"sec_protocol_options_add_tls_application_protocol", NULL, 0}, /* _sec_protocol_options_add_tls_application_protocol */
    {"sec_protocol_options_set_max_tls_protocol_version", NULL, 0}, /* _sec_protocol_options_set_max_tls_protocol_version */
    {"sec_protocol_options_set_min_tls_protocol_version", NULL, 0}, /* _sec_protocol_options_set_min_tls_protocol_version */
    {"sec_protocol_options_set_tls_max_version", NULL, 0}, /* _sec_protocol_options_set_tls_max_version */
    {"sec_protocol_options_set_tls_min_version", NULL, 0}, /* _sec_protocol_options_set_tls_min_version */
    {"sec_protocol_options_set_tls_server_name", NULL, 0}, /* _sec_protocol_options_set_tls_server_name */
    {"sec_protocol_options_set_verify_block", NULL, 0}, /* _sec_protocol_options_set_verify_block */
    {"sec_trust_copy_ref", NULL, 0}, /* _sec_trust_copy_ref */
    {"_ZdaPv", NULL, 0}, /* __ZdaPv */
    {"_ZdlPv", NULL, 0}, /* __ZdlPv */
    {"_Znam", NULL, 0}, /* __Znam */
    {"_Znwm", NULL, 0}, /* __Znwm */
    {"_ZNKSt9exception4whatEv", NULL, 0}, /* __ZNKSt9exception4whatEv */    {"ASN1_INTEGER_free", NULL, 0}, /* _ASN1_INTEGER_free */
    {"ASN1_INTEGER_new", NULL, 0}, /* _ASN1_INTEGER_new */
    {"ASN1_INTEGER_set", NULL, 0}, /* _ASN1_INTEGER_set */
    {"ASN1_TIME_free", NULL, 0}, /* _ASN1_TIME_free */
    {"ASN1_TIME_new", NULL, 0}, /* _ASN1_TIME_new */
    {"ASN1_TIME_set", NULL, 0}, /* _ASN1_TIME_set */
    {"BIO_f_base64", NULL, 0}, /* _BIO_f_base64 */
    {"BIO_free_all", NULL, 0}, /* _BIO_free_all */
    {"BIO_get_callback_arg", NULL, 0}, /* _BIO_get_callback_arg */
    {"BIO_push", NULL, 0}, /* _BIO_push */
    {"BIO_read", NULL, 0}, /* _BIO_read */
    {"BIO_s_null", NULL, 0}, /* _BIO_s_null */
    {"BIO_set_callback_arg", NULL, 0}, /* _BIO_set_callback_arg */
    {"BIO_set_callback_ex", NULL, 0}, /* _BIO_set_callback_ex */
    {"BIO_set_flags", NULL, 0}, /* _BIO_set_flags */
    {"SHA1", NULL, 0}, /* _CC_SHA1 */
    {"SHA256", NULL, 0}, /* _CC_SHA256 */
    {"ERR_error_string", NULL, 0}, /* _ERR_error_string */
    {"ERR_error_string_n", NULL, 0}, /* _ERR_error_string_n */
    {"ERR_get_error", NULL, 0}, /* _ERR_get_error */
    {"EVP_CIPHER_CTX_ctrl", NULL, 0}, /* _EVP_CIPHER_CTX_ctrl */
    {"EVP_CIPHER_CTX_free", NULL, 0}, /* _EVP_CIPHER_CTX_free */
    {"EVP_CIPHER_CTX_new", NULL, 0}, /* _EVP_CIPHER_CTX_new */
    {"EVP_DecryptFinal_ex", NULL, 0}, /* _EVP_DecryptFinal_ex */
    {"EVP_DecryptInit_ex", NULL, 0}, /* _EVP_DecryptInit_ex */
    {"EVP_DecryptUpdate", NULL, 0}, /* _EVP_DecryptUpdate */
    {"EVP_DigestSign", NULL, 0}, /* _EVP_DigestSign */
    {"EVP_DigestSignInit", NULL, 0}, /* _EVP_DigestSignInit */
    {"EVP_EncryptFinal_ex", NULL, 0}, /* _EVP_EncryptFinal_ex */
    {"EVP_EncryptInit_ex", NULL, 0}, /* _EVP_EncryptInit_ex */
    {"EVP_EncryptUpdate", NULL, 0}, /* _EVP_EncryptUpdate */
    {"EVP_KDF_CTX_free", NULL, 0}, /* _EVP_KDF_CTX_free */
    {"EVP_KDF_CTX_new", NULL, 0}, /* _EVP_KDF_CTX_new */
    {"EVP_KDF_derive", NULL, 0}, /* _EVP_KDF_derive */
    {"EVP_KDF_fetch", NULL, 0}, /* _EVP_KDF_fetch */
    {"EVP_KDF_free", NULL, 0}, /* _EVP_KDF_free */
    {"EVP_MD_CTX_free", NULL, 0}, /* _EVP_MD_CTX_free */
    {"EVP_MD_CTX_new", NULL, 0}, /* _EVP_MD_CTX_new */
    {"EVP_PKEY_CTX_free", NULL, 0}, /* _EVP_PKEY_CTX_free */
    {"EVP_PKEY_CTX_new", NULL, 0}, /* _EVP_PKEY_CTX_new */
    {"EVP_PKEY_CTX_new_id", NULL, 0}, /* _EVP_PKEY_CTX_new_id */
    {"EVP_PKEY_Q_keygen", NULL, 0}, /* _EVP_PKEY_Q_keygen */
    {"EVP_PKEY_derive", NULL, 0}, /* _EVP_PKEY_derive */
    {"EVP_PKEY_derive_init", NULL, 0}, /* _EVP_PKEY_derive_init */
    {"EVP_PKEY_derive_set_peer", NULL, 0}, /* _EVP_PKEY_derive_set_peer */
    {"EVP_PKEY_free", NULL, 0}, /* _EVP_PKEY_free */
    {"EVP_PKEY_get_raw_private_key", NULL, 0}, /* _EVP_PKEY_get_raw_private_key */
    {"EVP_PKEY_get_raw_public_key", NULL, 0}, /* _EVP_PKEY_get_raw_public_key */
    {"EVP_PKEY_keygen", NULL, 0}, /* _EVP_PKEY_keygen */
    {"EVP_PKEY_keygen_init", NULL, 0}, /* _EVP_PKEY_keygen_init */
    {"EVP_PKEY_new_raw_private_key", NULL, 0}, /* _EVP_PKEY_new_raw_private_key */
    {"EVP_PKEY_new_raw_public_key", NULL, 0}, /* _EVP_PKEY_new_raw_public_key */
    {"EVP_chacha20_poly1305", NULL, 0}, /* _EVP_chacha20_poly1305 */
    {"EVP_sha1", NULL, 0}, /* _EVP_sha1 */
    {"OPENSSL_init_crypto", NULL, 0}, /* _OPENSSL_init_crypto */
    {"OPENSSL_init_ssl", NULL, 0}, /* _OPENSSL_init_ssl */
    {"OSSL_PARAM_construct_end", NULL, 0}, /* _OSSL_PARAM_construct_end */
    {"OSSL_PARAM_construct_octet_string", NULL, 0}, /* _OSSL_PARAM_construct_octet_string */
    {"OSSL_PARAM_construct_utf8_string", NULL, 0}, /* _OSSL_PARAM_construct_utf8_string */
    {"PEM_read_bio_PUBKEY", NULL, 0}, /* _PEM_read_bio_PUBKEY */
    {"PEM_write_bio_PrivateKey", NULL, 0}, /* _PEM_write_bio_PrivateKey */
    {"PEM_write_bio_X509", NULL, 0}, /* _PEM_write_bio_X509 */
    {"SSL_CIPHER_get_name", NULL, 0}, /* _SSL_CIPHER_get_name */
    {"SSL_CTX_ctrl", NULL, 0}, /* _SSL_CTX_ctrl */
    {"SSL_CTX_free", NULL, 0}, /* _SSL_CTX_free */
    {"SSL_CTX_new", NULL, 0}, /* _SSL_CTX_new */
    {"SSL_CTX_set_cipher_list", NULL, 0}, /* _SSL_CTX_set_cipher_list */
    {"SSL_CTX_set_options", NULL, 0}, /* _SSL_CTX_set_options */
    {"SSL_CTX_set_psk_client_callback", NULL, 0}, /* _SSL_CTX_set_psk_client_callback */
    {"SSL_CTX_set_security_level", NULL, 0}, /* _SSL_CTX_set_security_level */
    {"SSL_CTX_use_PrivateKey", NULL, 0}, /* _SSL_CTX_use_PrivateKey */
    {"SSL_CTX_use_certificate", NULL, 0}, /* _SSL_CTX_use_certificate */
    {"SSL_connect", NULL, 0}, /* _SSL_connect */
    {"SSL_do_handshake", NULL, 0}, /* _SSL_do_handshake */
    {"SSL_free", NULL, 0}, /* _SSL_free */
    {"SSL_get_current_cipher", NULL, 0}, /* _SSL_get_current_cipher */
    {"SSL_get_error", NULL, 0}, /* _SSL_get_error */
    {"SSL_get_ex_data", NULL, 0}, /* _SSL_get_ex_data */
    {"SSL_get_version", NULL, 0}, /* _SSL_get_version */
    {"SSL_new", NULL, 0}, /* _SSL_new */
    {"SSL_pending", NULL, 0}, /* _SSL_pending */
    {"SSL_read", NULL, 0}, /* _SSL_read */
    {"SSL_set_bio", NULL, 0}, /* _SSL_set_bio */
    {"SSL_set_connect_state", NULL, 0}, /* _SSL_set_connect_state */
    {"SSL_set_ex_data", NULL, 0}, /* _SSL_set_ex_data */
    {"SSL_set_fd", NULL, 0}, /* _SSL_set_fd */
    {"SSL_set_shutdown", NULL, 0}, /* _SSL_set_shutdown */
    {"SSL_set_verify", NULL, 0}, /* _SSL_set_verify */
    {"SSL_shutdown", NULL, 0}, /* _SSL_shutdown */
    {"SSL_write", NULL, 0}, /* _SSL_write */
    {"TLS_client_method", NULL, 0}, /* _TLS_client_method */
    {"TLS_method", NULL, 0}, /* _TLS_method */
    {"X509V3_EXT_conf_nid", NULL, 0}, /* _X509V3_EXT_conf_nid */
    {"X509V3_set_ctx", NULL, 0}, /* _X509V3_set_ctx */
    {"X509_EXTENSION_free", NULL, 0}, /* _X509_EXTENSION_free */
    {"X509_add_ext", NULL, 0}, /* _X509_add_ext */
    {"X509_new", NULL, 0}, /* _X509_new */
    {"X509_set1_notAfter", NULL, 0}, /* _X509_set1_notAfter */
    {"X509_set1_notBefore", NULL, 0}, /* _X509_set1_notBefore */
    {"X509_set_pubkey", NULL, 0}, /* _X509_set_pubkey */
    {"X509_set_serialNumber", NULL, 0}, /* _X509_set_serialNumber */
    {"X509_set_version", NULL, 0}, /* _X509_set_version */
    {"X509_sign", NULL, 0}, /* _X509_sign */
    {"_Unwind_DeleteException", NULL, 0}, /* __Unwind_DeleteException */
    {"_Unwind_RaiseException", NULL, 0}, /* __Unwind_RaiseException */
    {"_ZNKSt3__16locale9use_facetERNS0_2idE", NULL, 0}, /* __ZNKSt3__16locale9use_facetERNS0_2idE */
    {"_ZNKSt3__18ios_base6getlocEv", NULL, 0}, /* __ZNKSt3__18ios_base6getlocEv */
    {"_ZNSt3__112__next_primeEm", NULL, 0}, /* __ZNSt3__112__next_primeEm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKcm", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKcm */
    {"_ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKc", NULL, 0}, /* __ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKc */
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE3putEc", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE3putEc */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE5flushEv", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE5flushEv */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryC1ERS3_", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryC1ERS3_ */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryD1Ev", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryD1Ev */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED2Ev", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED2Ev */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEi", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEi */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEj", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEj */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEm", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEm */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEt", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEt */
    {"_ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEy", NULL, 0}, /* __ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEy */
    {"_ZNSt3__113random_deviceC1ERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEE", NULL, 0}, /* __ZNSt3__113random_deviceC1ERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEE */
    {"_ZNSt3__113random_deviceD1Ev", NULL, 0}, /* __ZNSt3__113random_deviceD1Ev */
    {"_ZNSt3__113random_deviceclEv", NULL, 0}, /* __ZNSt3__113random_deviceclEv */
    {"_ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED2Ev", NULL, 0}, /* __ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED2Ev */
    {"_ZNSt3__115__thread_structC1Ev", NULL, 0}, /* __ZNSt3__115__thread_structC1Ev */
    {"_ZNSt3__115__thread_structD1Ev", NULL, 0}, /* __ZNSt3__115__thread_structD1Ev */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE4syncEv", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE4syncEv */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5imbueERKNS_6localeE", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5imbueERKNS_6localeE */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5uflowEv", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5uflowEv */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6setbufEPcl", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6setbufEPcl */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsgetnEPcl", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsgetnEPcl */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsputnEPKcl", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsputnEPKcl */
    {"_ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE9showmanycEv", NULL, 0}, /* __ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE9showmanycEv */
    {"_ZNSt3__118condition_variable10notify_allEv", NULL, 0}, /* __ZNSt3__118condition_variable10notify_allEv */
    {"_ZNSt3__118condition_variable15__do_timed_waitERNS_11unique_lockINS_5mutexEEENS_6chrono10time_pointINS5_12system_clockENS5_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE", NULL, 0}, /* __ZNSt3__118condition_variable15__do_timed_waitERNS_11unique_lockINS_5mutexEEENS_6chrono10time_pointINS5_12system_clockENS5_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE */
    {"_ZNSt3__118condition_variableD1Ev", NULL, 0}, /* __ZNSt3__118condition_variableD1Ev */
    {"_ZNSt3__119__thread_local_dataEv", NULL, 0}, /* __ZNSt3__119__thread_local_dataEv */
    {"_ZNSt3__120__throw_system_errorEiPKc", NULL, 0}, /* __ZNSt3__120__throw_system_errorEiPKc */
    {"_ZNSt3__15mutex4lockEv", NULL, 0}, /* __ZNSt3__15mutex4lockEv */
    {"_ZNSt3__15mutex6unlockEv", NULL, 0}, /* __ZNSt3__15mutex6unlockEv */
    {"_ZNSt3__15mutexD1Ev", NULL, 0}, /* __ZNSt3__15mutexD1Ev */
    {"_ZNSt3__15stoulERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEEPmi", NULL, 0}, /* __ZNSt3__15stoulERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEEPmi */
    {"_ZNSt3__16chrono12steady_clock3nowEv", NULL, 0}, /* __ZNSt3__16chrono12steady_clock3nowEv */
    {"_ZNSt3__16chrono12system_clock3nowEv", NULL, 0}, /* __ZNSt3__16chrono12system_clock3nowEv */
    {"_ZNSt3__16localeC1Ev", NULL, 0}, /* __ZNSt3__16localeC1Ev */
    {"_ZNSt3__16localeD1Ev", NULL, 0}, /* __ZNSt3__16localeD1Ev */
    {"_ZNSt3__16thread4joinEv", NULL, 0}, /* __ZNSt3__16thread4joinEv */
    {"_ZNSt3__16threadD1Ev", NULL, 0}, /* __ZNSt3__16threadD1Ev */
    {"_ZNSt3__18ios_base33__set_badbit_and_consider_rethrowEv", NULL, 0}, /* __ZNSt3__18ios_base33__set_badbit_and_consider_rethrowEv */
    {"_ZNSt3__18ios_base4initEPv", NULL, 0}, /* __ZNSt3__18ios_base4initEPv */
    {"_ZNSt3__18ios_base5clearEj", NULL, 0}, /* __ZNSt3__18ios_base5clearEj */
    {"_ZNSt3__19basic_iosIcNS_11char_traitsIcEEED2Ev", NULL, 0}, /* __ZNSt3__19basic_iosIcNS_11char_traitsIcEEED2Ev */
    {"_ZNSt3__19to_stringEi", NULL, 0}, /* __ZNSt3__19to_stringEi */
    {"_ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev */
    {"_ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", NULL, 0}, /* __ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev */
    {"_ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", NULL, 0}, /* __ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev */
    {"__memmove_chk", NULL, 0}, /* ___memmove_chk */
    {"__sprintf_chk", NULL, 0}, /* ___sprintf_chk */
    {"fileno", NULL, 0}, /* _fileno */
    {"flock", NULL, 0}, /* _flock */
    {"getpagesize", NULL, 0}, /* _getpagesize */
    {"getppid", NULL, 0}, /* _getppid */
    {"gmtime", NULL, 0}, /* _gmtime */
    {"ioctl", NULL, 0}, /* _ioctl */
    {"lchmod", NULL, 0}, /* _lchmod */
    {"lutimes", NULL, 0}, /* _lutimes */
    {"madvise", NULL, 0}, /* _madvise */
    {"mprotect", NULL, 0}, /* _mprotect */
    {"nanosleep", NULL, 0}, /* _nanosleep */
    {"pthread_attr_setdetachstate", NULL, 0}, /* _pthread_attr_setdetachstate */
    {"pthread_sigmask", NULL, 0}, /* _pthread_sigmask */
    {"raise", NULL, 0}, /* _raise */
    {"recvfrom", NULL, 0}, /* _recvfrom */
    {"rmdir", NULL, 0}, /* _rmdir */
    {"sendto", NULL, 0}, /* _sendto */
    {"setvbuf", NULL, 0}, /* _setvbuf */
    {"siglongjmp", NULL, 0}, /* _siglongjmp */
    {"__sigsetjmp", NULL, 0}, /* _sigsetjmp */
    {"stpncpy", NULL, 0}, /* _stpncpy */
    {"strcasecmp", NULL, 0}, /* _strcasecmp */
    {"strrchr", NULL, 0}, /* _strrchr */
    {"strtod", NULL, 0}, /* _strtod */
    {"umask", NULL, 0}, /* _umask */
    {"usleep", NULL, 0}, /* _usleep */
    {"vasprintf", NULL, 0}, /* _vasprintf */
    {"vprintf", NULL, 0}, /* _vprintf */
};
static const char *const ina_oc_lib_names[] = {
    "libcrypto.so.3", "libcrypto.so", "libssl.so.3", "libssl.so",
    "libz.so.1", "libz.so", "libc++.so.1", "libc++.so",
    "libstdc++.so.6", "libc++_shared.so", "libgcc_s.so.1", "libc.so.6", "libc.so",
    "libm.so.6", "libm.so", "libpthread.so.0", "libdl.so.2",
};
#define INA_OC_NLIBS (sizeof(ina_oc_lib_names) / sizeof(ina_oc_lib_names[0]))
static void *ina_oc_lib_handles[INA_OC_NLIBS];
static pthread_once_t ina_oc_libs_once = PTHREAD_ONCE_INIT;
static void ina_oc_open_libs(void) {
    for (size_t i = 0; i < INA_OC_NLIBS; i++)
        ina_oc_lib_handles[i] = dlopen(ina_oc_lib_names[i], RTLD_NOW | RTLD_LOCAL);
}
static void *ina_oc_host_sym(const char *name) {
    pthread_once(&ina_oc_libs_once, ina_oc_open_libs);
    for (size_t i = 0; i < INA_OC_NLIBS; i++) {
        if (!ina_oc_lib_handles[i]) continue;
        void *p = dlsym(ina_oc_lib_handles[i], name);
        if (p) return p;
    }
    return NULL;
}
#if defined(__aarch64__) || defined(__x86_64__)
extern void *ina_oc_default(void);
#endif
#if defined(__aarch64__)
__asm__(".text\n.globl ina_oc_default\n.type ina_oc_default, %function\n"
        "ina_oc_default:\n  mov x0, #0\n  fmov d0, xzr\n  ret\n");
#elif defined(__x86_64__)
__asm__(".text\n.globl ina_oc_default\n.type ina_oc_default, @function\n"
        "ina_oc_default:\n  xor %eax, %eax\n  xorps %xmm0, %xmm0\n  ret\n");
#else
static void *ina_oc_default(void) { return NULL; }
#endif
void *ina_oc_resolve(long idx);
void *ina_oc_resolve(long idx) {
    struct InaOCFwd *f = &ina_oc_fwds[idx];
    if (!f->state) {
        f->cache = ina_oc_host_sym(f->host);
        if (!f->cache) f->cache = (void *)ina_oc_default;
        f->state = 1;
    }
    return f->cache;
}


/* Tail-call trampolines: preserve all argument registers + stack. */
#if defined(__aarch64__)
__asm__(
    ".text\n"
    ".macro INA_OC_STUB idx\n"
    ".globl ina_oc_stub_\\idx\n"
    ".type ina_oc_stub_\\idx, %function\n"
    "ina_oc_stub_\\idx:\n"
    "  stp x29, x30, [sp, #-0xb0]!\n"
    "  mov x29, sp\n"
    "  stp x0, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  stp x4, x5, [sp, #0x30]\n"
    "  stp x6, x7, [sp, #0x40]\n"
    "  stp d0, d1, [sp, #0x50]\n"
    "  stp d2, d3, [sp, #0x60]\n"
    "  stp d4, d5, [sp, #0x70]\n"
    "  stp d6, d7, [sp, #0x80]\n"
    "  str x8, [sp, #0x90]\n"
    "  mov x0, #\\idx\n"
    "  bl ina_oc_resolve\n"
    "  mov x16, x0\n"
    "  ldp x0, x1, [sp, #0x10]\n"
    "  ldp x2, x3, [sp, #0x20]\n"
    "  ldp x4, x5, [sp, #0x30]\n"
    "  ldp x6, x7, [sp, #0x40]\n"
    "  ldp d0, d1, [sp, #0x50]\n"
    "  ldp d2, d3, [sp, #0x60]\n"
    "  ldp d4, d5, [sp, #0x70]\n"
    "  ldp d6, d7, [sp, #0x80]\n"
    "  ldr x8, [sp, #0x90]\n"
    "  ldp x29, x30, [sp], #0xb0\n"
    "  br x16\n"
    ".endm\n"

    "INA_OC_STUB 0\nINA_OC_STUB 1\nINA_OC_STUB 2\nINA_OC_STUB 3\nINA_OC_STUB 4\nINA_OC_STUB 5\nINA_OC_STUB 6\nINA_OC_STUB 7\n"
    "INA_OC_STUB 8\nINA_OC_STUB 9\nINA_OC_STUB 10\nINA_OC_STUB 11\nINA_OC_STUB 12\nINA_OC_STUB 13\nINA_OC_STUB 14\nINA_OC_STUB 15\n"
    "INA_OC_STUB 16\nINA_OC_STUB 17\nINA_OC_STUB 18\nINA_OC_STUB 19\nINA_OC_STUB 20\nINA_OC_STUB 21\nINA_OC_STUB 22\nINA_OC_STUB 23\n"
    "INA_OC_STUB 24\nINA_OC_STUB 25\nINA_OC_STUB 26\nINA_OC_STUB 27\nINA_OC_STUB 28\nINA_OC_STUB 29\nINA_OC_STUB 30\nINA_OC_STUB 31\n"
    "INA_OC_STUB 32\nINA_OC_STUB 33\nINA_OC_STUB 34\nINA_OC_STUB 35\nINA_OC_STUB 36\nINA_OC_STUB 37\nINA_OC_STUB 38\nINA_OC_STUB 39\n"
    "INA_OC_STUB 40\nINA_OC_STUB 41\nINA_OC_STUB 42\nINA_OC_STUB 43\nINA_OC_STUB 44\nINA_OC_STUB 45\nINA_OC_STUB 46\nINA_OC_STUB 47\n"
    "INA_OC_STUB 48\nINA_OC_STUB 49\nINA_OC_STUB 50\nINA_OC_STUB 51\nINA_OC_STUB 52\nINA_OC_STUB 53\nINA_OC_STUB 54\nINA_OC_STUB 55\n"
    "INA_OC_STUB 56\nINA_OC_STUB 57\nINA_OC_STUB 58\nINA_OC_STUB 59\nINA_OC_STUB 60\nINA_OC_STUB 61\nINA_OC_STUB 62\nINA_OC_STUB 63\n"
    "INA_OC_STUB 64\nINA_OC_STUB 65\nINA_OC_STUB 66\nINA_OC_STUB 67\nINA_OC_STUB 68\nINA_OC_STUB 69\nINA_OC_STUB 70\nINA_OC_STUB 71\n"
    "INA_OC_STUB 72\nINA_OC_STUB 73\nINA_OC_STUB 74\nINA_OC_STUB 75\nINA_OC_STUB 76\nINA_OC_STUB 77\nINA_OC_STUB 78\nINA_OC_STUB 79\n"
    "INA_OC_STUB 80\nINA_OC_STUB 81\nINA_OC_STUB 82\nINA_OC_STUB 83\nINA_OC_STUB 84\nINA_OC_STUB 85\nINA_OC_STUB 86\nINA_OC_STUB 87\n"
    "INA_OC_STUB 88\nINA_OC_STUB 89\nINA_OC_STUB 90\nINA_OC_STUB 91\nINA_OC_STUB 92\nINA_OC_STUB 93\nINA_OC_STUB 94\nINA_OC_STUB 95\n"
    "INA_OC_STUB 96\nINA_OC_STUB 97\nINA_OC_STUB 98\nINA_OC_STUB 99\nINA_OC_STUB 100\nINA_OC_STUB 101\nINA_OC_STUB 102\nINA_OC_STUB 103\n"
    "INA_OC_STUB 104\nINA_OC_STUB 105\nINA_OC_STUB 106\nINA_OC_STUB 107\nINA_OC_STUB 108\nINA_OC_STUB 109\nINA_OC_STUB 110\nINA_OC_STUB 111\n"
    "INA_OC_STUB 112\nINA_OC_STUB 113\nINA_OC_STUB 114\nINA_OC_STUB 115\nINA_OC_STUB 116\nINA_OC_STUB 117\nINA_OC_STUB 118\nINA_OC_STUB 119\n"
    "INA_OC_STUB 120\nINA_OC_STUB 121\nINA_OC_STUB 122\nINA_OC_STUB 123\nINA_OC_STUB 124\nINA_OC_STUB 125\nINA_OC_STUB 126\nINA_OC_STUB 127\n"
    "INA_OC_STUB 128\nINA_OC_STUB 129\nINA_OC_STUB 130\nINA_OC_STUB 131\nINA_OC_STUB 132\nINA_OC_STUB 133\nINA_OC_STUB 134\nINA_OC_STUB 135\n"
    "INA_OC_STUB 136\nINA_OC_STUB 137\nINA_OC_STUB 138\nINA_OC_STUB 139\nINA_OC_STUB 140\nINA_OC_STUB 141\nINA_OC_STUB 142\nINA_OC_STUB 143\n"
    "INA_OC_STUB 144\nINA_OC_STUB 145\nINA_OC_STUB 146\nINA_OC_STUB 147\nINA_OC_STUB 148\nINA_OC_STUB 149\nINA_OC_STUB 150\nINA_OC_STUB 151\n"
    "INA_OC_STUB 152\nINA_OC_STUB 153\nINA_OC_STUB 154\nINA_OC_STUB 155\nINA_OC_STUB 156\nINA_OC_STUB 157\nINA_OC_STUB 158\nINA_OC_STUB 159\n"
    "INA_OC_STUB 160\nINA_OC_STUB 161\nINA_OC_STUB 162\nINA_OC_STUB 163\nINA_OC_STUB 164\nINA_OC_STUB 165\nINA_OC_STUB 166\nINA_OC_STUB 167\n"
    "INA_OC_STUB 168\nINA_OC_STUB 169\nINA_OC_STUB 170\nINA_OC_STUB 171\nINA_OC_STUB 172\nINA_OC_STUB 173\nINA_OC_STUB 174\nINA_OC_STUB 175\n"
    "INA_OC_STUB 176\nINA_OC_STUB 177\nINA_OC_STUB 178\nINA_OC_STUB 179\nINA_OC_STUB 180\nINA_OC_STUB 181\nINA_OC_STUB 182\nINA_OC_STUB 183\n"
    "INA_OC_STUB 184\nINA_OC_STUB 185\nINA_OC_STUB 186\nINA_OC_STUB 187\nINA_OC_STUB 188\nINA_OC_STUB 189\nINA_OC_STUB 190\nINA_OC_STUB 191\n"
    "INA_OC_STUB 192\nINA_OC_STUB 193\nINA_OC_STUB 194\nINA_OC_STUB 195\nINA_OC_STUB 196\nINA_OC_STUB 197\nINA_OC_STUB 198\nINA_OC_STUB 199\n"
    "INA_OC_STUB 200\nINA_OC_STUB 201\nINA_OC_STUB 202\nINA_OC_STUB 203\nINA_OC_STUB 204\nINA_OC_STUB 205\nINA_OC_STUB 206\nINA_OC_STUB 207\n"
    "INA_OC_STUB 208\nINA_OC_STUB 209\nINA_OC_STUB 210\nINA_OC_STUB 211\nINA_OC_STUB 212\nINA_OC_STUB 213\nINA_OC_STUB 214\nINA_OC_STUB 215\n"
    "INA_OC_STUB 216\nINA_OC_STUB 217\nINA_OC_STUB 218\nINA_OC_STUB 219\nINA_OC_STUB 220\nINA_OC_STUB 221\nINA_OC_STUB 222\nINA_OC_STUB 223\n"
    "INA_OC_STUB 224\nINA_OC_STUB 225\nINA_OC_STUB 226\nINA_OC_STUB 227\nINA_OC_STUB 228\nINA_OC_STUB 229\nINA_OC_STUB 230\nINA_OC_STUB 231\n"
    "INA_OC_STUB 232\nINA_OC_STUB 233\nINA_OC_STUB 234\nINA_OC_STUB 235\nINA_OC_STUB 236\nINA_OC_STUB 237\nINA_OC_STUB 238\nINA_OC_STUB 239\n"
    "INA_OC_STUB 240\nINA_OC_STUB 241\nINA_OC_STUB 242\nINA_OC_STUB 243\nINA_OC_STUB 244\nINA_OC_STUB 245\nINA_OC_STUB 246\nINA_OC_STUB 247\n"
    "INA_OC_STUB 248\nINA_OC_STUB 249\nINA_OC_STUB 250\nINA_OC_STUB 251\nINA_OC_STUB 252\nINA_OC_STUB 253\nINA_OC_STUB 254\nINA_OC_STUB 255\n"
    "INA_OC_STUB 256\nINA_OC_STUB 257\nINA_OC_STUB 258\nINA_OC_STUB 259\nINA_OC_STUB 260\nINA_OC_STUB 261\nINA_OC_STUB 262\nINA_OC_STUB 263\n"
    "INA_OC_STUB 264\nINA_OC_STUB 265\nINA_OC_STUB 266\nINA_OC_STUB 267\nINA_OC_STUB 268\nINA_OC_STUB 269\nINA_OC_STUB 270\nINA_OC_STUB 271\n"
    "INA_OC_STUB 272\nINA_OC_STUB 273\nINA_OC_STUB 274\nINA_OC_STUB 275\nINA_OC_STUB 276\nINA_OC_STUB 277\nINA_OC_STUB 278\nINA_OC_STUB 279\n"
    "INA_OC_STUB 280\nINA_OC_STUB 281\nINA_OC_STUB 282\nINA_OC_STUB 283\nINA_OC_STUB 284\nINA_OC_STUB 285\nINA_OC_STUB 286\nINA_OC_STUB 287\n"
    "INA_OC_STUB 288\nINA_OC_STUB 289\nINA_OC_STUB 290\nINA_OC_STUB 291\nINA_OC_STUB 292\nINA_OC_STUB 293\nINA_OC_STUB 294\nINA_OC_STUB 295\n"
    "INA_OC_STUB 296\nINA_OC_STUB 297\nINA_OC_STUB 298\nINA_OC_STUB 299\nINA_OC_STUB 300\nINA_OC_STUB 301\nINA_OC_STUB 302\nINA_OC_STUB 303\n"
    "INA_OC_STUB 304\nINA_OC_STUB 305\nINA_OC_STUB 306\nINA_OC_STUB 307\nINA_OC_STUB 308\nINA_OC_STUB 309\nINA_OC_STUB 310\nINA_OC_STUB 311\n"
    "INA_OC_STUB 312\nINA_OC_STUB 313\nINA_OC_STUB 314\nINA_OC_STUB 315\nINA_OC_STUB 316\nINA_OC_STUB 317\nINA_OC_STUB 318\nINA_OC_STUB 319\n"
    "INA_OC_STUB 320\nINA_OC_STUB 321\nINA_OC_STUB 322\nINA_OC_STUB 323\nINA_OC_STUB 324\nINA_OC_STUB 325\nINA_OC_STUB 326\nINA_OC_STUB 327\n"
    "INA_OC_STUB 328\nINA_OC_STUB 329\nINA_OC_STUB 330\nINA_OC_STUB 331\nINA_OC_STUB 332\nINA_OC_STUB 333\nINA_OC_STUB 334\nINA_OC_STUB 335\n"
    "INA_OC_STUB 336\nINA_OC_STUB 337\nINA_OC_STUB 338\nINA_OC_STUB 339\nINA_OC_STUB 340\nINA_OC_STUB 341\nINA_OC_STUB 342\nINA_OC_STUB 343\n"
    "INA_OC_STUB 344\nINA_OC_STUB 345\nINA_OC_STUB 346\nINA_OC_STUB 347\nINA_OC_STUB 348\nINA_OC_STUB 349\nINA_OC_STUB 350\nINA_OC_STUB 351\n"
    "INA_OC_STUB 352\nINA_OC_STUB 353\nINA_OC_STUB 354\nINA_OC_STUB 355\nINA_OC_STUB 356\nINA_OC_STUB 357\nINA_OC_STUB 358\nINA_OC_STUB 359\n"
    "INA_OC_STUB 360\nINA_OC_STUB 361\nINA_OC_STUB 362\nINA_OC_STUB 363\nINA_OC_STUB 364\nINA_OC_STUB 365\nINA_OC_STUB 366\nINA_OC_STUB 367\n"
    "INA_OC_STUB 368\nINA_OC_STUB 369\nINA_OC_STUB 370\nINA_OC_STUB 371\nINA_OC_STUB 372\nINA_OC_STUB 373\nINA_OC_STUB 374\nINA_OC_STUB 375\n"
    "INA_OC_STUB 376\nINA_OC_STUB 377\nINA_OC_STUB 378\nINA_OC_STUB 379\nINA_OC_STUB 380\n"
    "INA_OC_STUB 381\nINA_OC_STUB 382\nINA_OC_STUB 383\nINA_OC_STUB 384\nINA_OC_STUB 385\nINA_OC_STUB 386\nINA_OC_STUB 387\nINA_OC_STUB 388\n"
    "INA_OC_STUB 389\nINA_OC_STUB 390\nINA_OC_STUB 391\nINA_OC_STUB 392\nINA_OC_STUB 393\nINA_OC_STUB 394\nINA_OC_STUB 395\nINA_OC_STUB 396\n"
    "INA_OC_STUB 397\nINA_OC_STUB 398\nINA_OC_STUB 399\nINA_OC_STUB 400\nINA_OC_STUB 401\nINA_OC_STUB 402\nINA_OC_STUB 403\nINA_OC_STUB 404\n"
    "INA_OC_STUB 405\nINA_OC_STUB 406\nINA_OC_STUB 407\nINA_OC_STUB 408\nINA_OC_STUB 409\nINA_OC_STUB 410\nINA_OC_STUB 411\nINA_OC_STUB 412\n"
    "INA_OC_STUB 413\nINA_OC_STUB 414\nINA_OC_STUB 415\nINA_OC_STUB 416\nINA_OC_STUB 417\nINA_OC_STUB 418\nINA_OC_STUB 419\nINA_OC_STUB 420\n"
    "INA_OC_STUB 421\nINA_OC_STUB 422\nINA_OC_STUB 423\nINA_OC_STUB 424\nINA_OC_STUB 425\nINA_OC_STUB 426\nINA_OC_STUB 427\nINA_OC_STUB 428\n"
    "INA_OC_STUB 429\nINA_OC_STUB 430\nINA_OC_STUB 431\nINA_OC_STUB 432\nINA_OC_STUB 433\nINA_OC_STUB 434\nINA_OC_STUB 435\nINA_OC_STUB 436\n"
    "INA_OC_STUB 437\nINA_OC_STUB 438\nINA_OC_STUB 439\nINA_OC_STUB 440\nINA_OC_STUB 441\nINA_OC_STUB 442\nINA_OC_STUB 443\nINA_OC_STUB 444\n"
    "INA_OC_STUB 445\nINA_OC_STUB 446\nINA_OC_STUB 447\nINA_OC_STUB 448\nINA_OC_STUB 449\nINA_OC_STUB 450\nINA_OC_STUB 451\nINA_OC_STUB 452\n"
    "INA_OC_STUB 453\nINA_OC_STUB 454\nINA_OC_STUB 455\nINA_OC_STUB 456\nINA_OC_STUB 457\nINA_OC_STUB 458\nINA_OC_STUB 459\nINA_OC_STUB 460\n"
    "INA_OC_STUB 461\nINA_OC_STUB 462\nINA_OC_STUB 463\nINA_OC_STUB 464\nINA_OC_STUB 465\nINA_OC_STUB 466\nINA_OC_STUB 467\nINA_OC_STUB 468\n"
    "INA_OC_STUB 469\nINA_OC_STUB 470\nINA_OC_STUB 471\nINA_OC_STUB 472\nINA_OC_STUB 473\nINA_OC_STUB 474\nINA_OC_STUB 475\nINA_OC_STUB 476\n"
    "INA_OC_STUB 477\nINA_OC_STUB 478\nINA_OC_STUB 479\nINA_OC_STUB 480\nINA_OC_STUB 481\nINA_OC_STUB 482\nINA_OC_STUB 483\nINA_OC_STUB 484\n"
    "INA_OC_STUB 485\nINA_OC_STUB 486\nINA_OC_STUB 487\nINA_OC_STUB 488\nINA_OC_STUB 489\nINA_OC_STUB 490\nINA_OC_STUB 491\nINA_OC_STUB 492\n"
    "INA_OC_STUB 493\nINA_OC_STUB 494\nINA_OC_STUB 495\nINA_OC_STUB 496\nINA_OC_STUB 497\nINA_OC_STUB 498\nINA_OC_STUB 499\nINA_OC_STUB 500\n"
    "INA_OC_STUB 501\nINA_OC_STUB 502\nINA_OC_STUB 503\nINA_OC_STUB 504\nINA_OC_STUB 505\nINA_OC_STUB 506\nINA_OC_STUB 507\nINA_OC_STUB 508\n"
    "INA_OC_STUB 509\nINA_OC_STUB 510\nINA_OC_STUB 511\nINA_OC_STUB 512\nINA_OC_STUB 513\nINA_OC_STUB 514\nINA_OC_STUB 515\nINA_OC_STUB 516\n"
    "INA_OC_STUB 517\nINA_OC_STUB 518\nINA_OC_STUB 519\nINA_OC_STUB 520\nINA_OC_STUB 521\nINA_OC_STUB 522\nINA_OC_STUB 523\nINA_OC_STUB 524\n"
    "INA_OC_STUB 525\nINA_OC_STUB 526\nINA_OC_STUB 527\nINA_OC_STUB 528\nINA_OC_STUB 529\nINA_OC_STUB 530\nINA_OC_STUB 531\nINA_OC_STUB 532\n"
    "INA_OC_STUB 533\nINA_OC_STUB 534\nINA_OC_STUB 535\nINA_OC_STUB 536\nINA_OC_STUB 537\nINA_OC_STUB 538\nINA_OC_STUB 539\nINA_OC_STUB 540\n"
    "INA_OC_STUB 541\nINA_OC_STUB 542\nINA_OC_STUB 543\nINA_OC_STUB 544\nINA_OC_STUB 545\nINA_OC_STUB 546\nINA_OC_STUB 547\nINA_OC_STUB 548\n"
    "INA_OC_STUB 549\nINA_OC_STUB 550\nINA_OC_STUB 551\nINA_OC_STUB 552\nINA_OC_STUB 553\nINA_OC_STUB 554\nINA_OC_STUB 555\nINA_OC_STUB 556\n"
    "INA_OC_STUB 557\nINA_OC_STUB 558\nINA_OC_STUB 559\nINA_OC_STUB 560\nINA_OC_STUB 561\nINA_OC_STUB 562\nINA_OC_STUB 563\nINA_OC_STUB 564\n"
    "INA_OC_STUB 565\nINA_OC_STUB 566\nINA_OC_STUB 567\nINA_OC_STUB 568\nINA_OC_STUB 569\nINA_OC_STUB 570\nINA_OC_STUB 571\nINA_OC_STUB 572\n"
    "INA_OC_STUB 573\nINA_OC_STUB 574\nINA_OC_STUB 575\nINA_OC_STUB 576\nINA_OC_STUB 577\n"
);
#elif defined(__x86_64__)
__asm__(
    ".text\n"
    ".macro INA_OC_STUB idx\n"
    ".globl ina_oc_stub_\\idx\n"
    ".type ina_oc_stub_\\idx, @function\n"
    "ina_oc_stub_\\idx:\n"
    "  sub $0xc8, %rsp\n"
    "  mov %rdi, 0x00(%rsp)\n"
    "  mov %rsi, 0x08(%rsp)\n"
    "  mov %rdx, 0x10(%rsp)\n"
    "  mov %rcx, 0x18(%rsp)\n"
    "  mov %r8, 0x20(%rsp)\n"
    "  mov %r9, 0x28(%rsp)\n"
    "  mov %rax, 0x30(%rsp)\n"
    "  movaps %xmm0, 0x40(%rsp)\n"
    "  movaps %xmm1, 0x50(%rsp)\n"
    "  movaps %xmm2, 0x60(%rsp)\n"
    "  movaps %xmm3, 0x70(%rsp)\n"
    "  movaps %xmm4, 0x80(%rsp)\n"
    "  movaps %xmm5, 0x90(%rsp)\n"
    "  movaps %xmm6, 0xa0(%rsp)\n"
    "  movaps %xmm7, 0xb0(%rsp)\n"
    "  mov $\\idx, %rdi\n"
    "  call ina_oc_resolve\n"
    "  mov %rax, %r11\n"
    "  mov 0x00(%rsp), %rdi\n"
    "  mov 0x08(%rsp), %rsi\n"
    "  mov 0x10(%rsp), %rdx\n"
    "  mov 0x18(%rsp), %rcx\n"
    "  mov 0x20(%rsp), %r8\n"
    "  mov 0x28(%rsp), %r9\n"
    "  mov 0x30(%rsp), %rax\n"
    "  movaps 0x40(%rsp), %xmm0\n"
    "  movaps 0x50(%rsp), %xmm1\n"
    "  movaps 0x60(%rsp), %xmm2\n"
    "  movaps 0x70(%rsp), %xmm3\n"
    "  movaps 0x80(%rsp), %xmm4\n"
    "  movaps 0x90(%rsp), %xmm5\n"
    "  movaps 0xa0(%rsp), %xmm6\n"
    "  movaps 0xb0(%rsp), %xmm7\n"
    "  add $0xc8, %rsp\n"
    "  jmp *%r11\n"
    ".endm\n"

    "INA_OC_STUB 0\nINA_OC_STUB 1\nINA_OC_STUB 2\nINA_OC_STUB 3\nINA_OC_STUB 4\nINA_OC_STUB 5\nINA_OC_STUB 6\nINA_OC_STUB 7\n"
    "INA_OC_STUB 8\nINA_OC_STUB 9\nINA_OC_STUB 10\nINA_OC_STUB 11\nINA_OC_STUB 12\nINA_OC_STUB 13\nINA_OC_STUB 14\nINA_OC_STUB 15\n"
    "INA_OC_STUB 16\nINA_OC_STUB 17\nINA_OC_STUB 18\nINA_OC_STUB 19\nINA_OC_STUB 20\nINA_OC_STUB 21\nINA_OC_STUB 22\nINA_OC_STUB 23\n"
    "INA_OC_STUB 24\nINA_OC_STUB 25\nINA_OC_STUB 26\nINA_OC_STUB 27\nINA_OC_STUB 28\nINA_OC_STUB 29\nINA_OC_STUB 30\nINA_OC_STUB 31\n"
    "INA_OC_STUB 32\nINA_OC_STUB 33\nINA_OC_STUB 34\nINA_OC_STUB 35\nINA_OC_STUB 36\nINA_OC_STUB 37\nINA_OC_STUB 38\nINA_OC_STUB 39\n"
    "INA_OC_STUB 40\nINA_OC_STUB 41\nINA_OC_STUB 42\nINA_OC_STUB 43\nINA_OC_STUB 44\nINA_OC_STUB 45\nINA_OC_STUB 46\nINA_OC_STUB 47\n"
    "INA_OC_STUB 48\nINA_OC_STUB 49\nINA_OC_STUB 50\nINA_OC_STUB 51\nINA_OC_STUB 52\nINA_OC_STUB 53\nINA_OC_STUB 54\nINA_OC_STUB 55\n"
    "INA_OC_STUB 56\nINA_OC_STUB 57\nINA_OC_STUB 58\nINA_OC_STUB 59\nINA_OC_STUB 60\nINA_OC_STUB 61\nINA_OC_STUB 62\nINA_OC_STUB 63\n"
    "INA_OC_STUB 64\nINA_OC_STUB 65\nINA_OC_STUB 66\nINA_OC_STUB 67\nINA_OC_STUB 68\nINA_OC_STUB 69\nINA_OC_STUB 70\nINA_OC_STUB 71\n"
    "INA_OC_STUB 72\nINA_OC_STUB 73\nINA_OC_STUB 74\nINA_OC_STUB 75\nINA_OC_STUB 76\nINA_OC_STUB 77\nINA_OC_STUB 78\nINA_OC_STUB 79\n"
    "INA_OC_STUB 80\nINA_OC_STUB 81\nINA_OC_STUB 82\nINA_OC_STUB 83\nINA_OC_STUB 84\nINA_OC_STUB 85\nINA_OC_STUB 86\nINA_OC_STUB 87\n"
    "INA_OC_STUB 88\nINA_OC_STUB 89\nINA_OC_STUB 90\nINA_OC_STUB 91\nINA_OC_STUB 92\nINA_OC_STUB 93\nINA_OC_STUB 94\nINA_OC_STUB 95\n"
    "INA_OC_STUB 96\nINA_OC_STUB 97\nINA_OC_STUB 98\nINA_OC_STUB 99\nINA_OC_STUB 100\nINA_OC_STUB 101\nINA_OC_STUB 102\nINA_OC_STUB 103\n"
    "INA_OC_STUB 104\nINA_OC_STUB 105\nINA_OC_STUB 106\nINA_OC_STUB 107\nINA_OC_STUB 108\nINA_OC_STUB 109\nINA_OC_STUB 110\nINA_OC_STUB 111\n"
    "INA_OC_STUB 112\nINA_OC_STUB 113\nINA_OC_STUB 114\nINA_OC_STUB 115\nINA_OC_STUB 116\nINA_OC_STUB 117\nINA_OC_STUB 118\nINA_OC_STUB 119\n"
    "INA_OC_STUB 120\nINA_OC_STUB 121\nINA_OC_STUB 122\nINA_OC_STUB 123\nINA_OC_STUB 124\nINA_OC_STUB 125\nINA_OC_STUB 126\nINA_OC_STUB 127\n"
    "INA_OC_STUB 128\nINA_OC_STUB 129\nINA_OC_STUB 130\nINA_OC_STUB 131\nINA_OC_STUB 132\nINA_OC_STUB 133\nINA_OC_STUB 134\nINA_OC_STUB 135\n"
    "INA_OC_STUB 136\nINA_OC_STUB 137\nINA_OC_STUB 138\nINA_OC_STUB 139\nINA_OC_STUB 140\nINA_OC_STUB 141\nINA_OC_STUB 142\nINA_OC_STUB 143\n"
    "INA_OC_STUB 144\nINA_OC_STUB 145\nINA_OC_STUB 146\nINA_OC_STUB 147\nINA_OC_STUB 148\nINA_OC_STUB 149\nINA_OC_STUB 150\nINA_OC_STUB 151\n"
    "INA_OC_STUB 152\nINA_OC_STUB 153\nINA_OC_STUB 154\nINA_OC_STUB 155\nINA_OC_STUB 156\nINA_OC_STUB 157\nINA_OC_STUB 158\nINA_OC_STUB 159\n"
    "INA_OC_STUB 160\nINA_OC_STUB 161\nINA_OC_STUB 162\nINA_OC_STUB 163\nINA_OC_STUB 164\nINA_OC_STUB 165\nINA_OC_STUB 166\nINA_OC_STUB 167\n"
    "INA_OC_STUB 168\nINA_OC_STUB 169\nINA_OC_STUB 170\nINA_OC_STUB 171\nINA_OC_STUB 172\nINA_OC_STUB 173\nINA_OC_STUB 174\nINA_OC_STUB 175\n"
    "INA_OC_STUB 176\nINA_OC_STUB 177\nINA_OC_STUB 178\nINA_OC_STUB 179\nINA_OC_STUB 180\nINA_OC_STUB 181\nINA_OC_STUB 182\nINA_OC_STUB 183\n"
    "INA_OC_STUB 184\nINA_OC_STUB 185\nINA_OC_STUB 186\nINA_OC_STUB 187\nINA_OC_STUB 188\nINA_OC_STUB 189\nINA_OC_STUB 190\nINA_OC_STUB 191\n"
    "INA_OC_STUB 192\nINA_OC_STUB 193\nINA_OC_STUB 194\nINA_OC_STUB 195\nINA_OC_STUB 196\nINA_OC_STUB 197\nINA_OC_STUB 198\nINA_OC_STUB 199\n"
    "INA_OC_STUB 200\nINA_OC_STUB 201\nINA_OC_STUB 202\nINA_OC_STUB 203\nINA_OC_STUB 204\nINA_OC_STUB 205\nINA_OC_STUB 206\nINA_OC_STUB 207\n"
    "INA_OC_STUB 208\nINA_OC_STUB 209\nINA_OC_STUB 210\nINA_OC_STUB 211\nINA_OC_STUB 212\nINA_OC_STUB 213\nINA_OC_STUB 214\nINA_OC_STUB 215\n"
    "INA_OC_STUB 216\nINA_OC_STUB 217\nINA_OC_STUB 218\nINA_OC_STUB 219\nINA_OC_STUB 220\nINA_OC_STUB 221\nINA_OC_STUB 222\nINA_OC_STUB 223\n"
    "INA_OC_STUB 224\nINA_OC_STUB 225\nINA_OC_STUB 226\nINA_OC_STUB 227\nINA_OC_STUB 228\nINA_OC_STUB 229\nINA_OC_STUB 230\nINA_OC_STUB 231\n"
    "INA_OC_STUB 232\nINA_OC_STUB 233\nINA_OC_STUB 234\nINA_OC_STUB 235\nINA_OC_STUB 236\nINA_OC_STUB 237\nINA_OC_STUB 238\nINA_OC_STUB 239\n"
    "INA_OC_STUB 240\nINA_OC_STUB 241\nINA_OC_STUB 242\nINA_OC_STUB 243\nINA_OC_STUB 244\nINA_OC_STUB 245\nINA_OC_STUB 246\nINA_OC_STUB 247\n"
    "INA_OC_STUB 248\nINA_OC_STUB 249\nINA_OC_STUB 250\nINA_OC_STUB 251\nINA_OC_STUB 252\nINA_OC_STUB 253\nINA_OC_STUB 254\nINA_OC_STUB 255\n"
    "INA_OC_STUB 256\nINA_OC_STUB 257\nINA_OC_STUB 258\nINA_OC_STUB 259\nINA_OC_STUB 260\nINA_OC_STUB 261\nINA_OC_STUB 262\nINA_OC_STUB 263\n"
    "INA_OC_STUB 264\nINA_OC_STUB 265\nINA_OC_STUB 266\nINA_OC_STUB 267\nINA_OC_STUB 268\nINA_OC_STUB 269\nINA_OC_STUB 270\nINA_OC_STUB 271\n"
    "INA_OC_STUB 272\nINA_OC_STUB 273\nINA_OC_STUB 274\nINA_OC_STUB 275\nINA_OC_STUB 276\nINA_OC_STUB 277\nINA_OC_STUB 278\nINA_OC_STUB 279\n"
    "INA_OC_STUB 280\nINA_OC_STUB 281\nINA_OC_STUB 282\nINA_OC_STUB 283\nINA_OC_STUB 284\nINA_OC_STUB 285\nINA_OC_STUB 286\nINA_OC_STUB 287\n"
    "INA_OC_STUB 288\nINA_OC_STUB 289\nINA_OC_STUB 290\nINA_OC_STUB 291\nINA_OC_STUB 292\nINA_OC_STUB 293\nINA_OC_STUB 294\nINA_OC_STUB 295\n"
    "INA_OC_STUB 296\nINA_OC_STUB 297\nINA_OC_STUB 298\nINA_OC_STUB 299\nINA_OC_STUB 300\nINA_OC_STUB 301\nINA_OC_STUB 302\nINA_OC_STUB 303\n"
    "INA_OC_STUB 304\nINA_OC_STUB 305\nINA_OC_STUB 306\nINA_OC_STUB 307\nINA_OC_STUB 308\nINA_OC_STUB 309\nINA_OC_STUB 310\nINA_OC_STUB 311\n"
    "INA_OC_STUB 312\nINA_OC_STUB 313\nINA_OC_STUB 314\nINA_OC_STUB 315\nINA_OC_STUB 316\nINA_OC_STUB 317\nINA_OC_STUB 318\nINA_OC_STUB 319\n"
    "INA_OC_STUB 320\nINA_OC_STUB 321\nINA_OC_STUB 322\nINA_OC_STUB 323\nINA_OC_STUB 324\nINA_OC_STUB 325\nINA_OC_STUB 326\nINA_OC_STUB 327\n"
    "INA_OC_STUB 328\nINA_OC_STUB 329\nINA_OC_STUB 330\nINA_OC_STUB 331\nINA_OC_STUB 332\nINA_OC_STUB 333\nINA_OC_STUB 334\nINA_OC_STUB 335\n"
    "INA_OC_STUB 336\nINA_OC_STUB 337\nINA_OC_STUB 338\nINA_OC_STUB 339\nINA_OC_STUB 340\nINA_OC_STUB 341\nINA_OC_STUB 342\nINA_OC_STUB 343\n"
    "INA_OC_STUB 344\nINA_OC_STUB 345\nINA_OC_STUB 346\nINA_OC_STUB 347\nINA_OC_STUB 348\nINA_OC_STUB 349\nINA_OC_STUB 350\nINA_OC_STUB 351\n"
    "INA_OC_STUB 352\nINA_OC_STUB 353\nINA_OC_STUB 354\nINA_OC_STUB 355\nINA_OC_STUB 356\nINA_OC_STUB 357\nINA_OC_STUB 358\nINA_OC_STUB 359\n"
    "INA_OC_STUB 360\nINA_OC_STUB 361\nINA_OC_STUB 362\nINA_OC_STUB 363\nINA_OC_STUB 364\nINA_OC_STUB 365\nINA_OC_STUB 366\nINA_OC_STUB 367\n"
    "INA_OC_STUB 368\nINA_OC_STUB 369\nINA_OC_STUB 370\nINA_OC_STUB 371\nINA_OC_STUB 372\nINA_OC_STUB 373\nINA_OC_STUB 374\nINA_OC_STUB 375\n"
    "INA_OC_STUB 376\nINA_OC_STUB 377\nINA_OC_STUB 378\nINA_OC_STUB 379\nINA_OC_STUB 380\n"
    "INA_OC_STUB 381\nINA_OC_STUB 382\nINA_OC_STUB 383\nINA_OC_STUB 384\nINA_OC_STUB 385\nINA_OC_STUB 386\nINA_OC_STUB 387\nINA_OC_STUB 388\n"
    "INA_OC_STUB 389\nINA_OC_STUB 390\nINA_OC_STUB 391\nINA_OC_STUB 392\nINA_OC_STUB 393\nINA_OC_STUB 394\nINA_OC_STUB 395\nINA_OC_STUB 396\n"
    "INA_OC_STUB 397\nINA_OC_STUB 398\nINA_OC_STUB 399\nINA_OC_STUB 400\nINA_OC_STUB 401\nINA_OC_STUB 402\nINA_OC_STUB 403\nINA_OC_STUB 404\n"
    "INA_OC_STUB 405\nINA_OC_STUB 406\nINA_OC_STUB 407\nINA_OC_STUB 408\nINA_OC_STUB 409\nINA_OC_STUB 410\nINA_OC_STUB 411\nINA_OC_STUB 412\n"
    "INA_OC_STUB 413\nINA_OC_STUB 414\nINA_OC_STUB 415\nINA_OC_STUB 416\nINA_OC_STUB 417\nINA_OC_STUB 418\nINA_OC_STUB 419\nINA_OC_STUB 420\n"
    "INA_OC_STUB 421\nINA_OC_STUB 422\nINA_OC_STUB 423\nINA_OC_STUB 424\nINA_OC_STUB 425\nINA_OC_STUB 426\nINA_OC_STUB 427\nINA_OC_STUB 428\n"
    "INA_OC_STUB 429\nINA_OC_STUB 430\nINA_OC_STUB 431\nINA_OC_STUB 432\nINA_OC_STUB 433\nINA_OC_STUB 434\nINA_OC_STUB 435\nINA_OC_STUB 436\n"
    "INA_OC_STUB 437\nINA_OC_STUB 438\nINA_OC_STUB 439\nINA_OC_STUB 440\nINA_OC_STUB 441\nINA_OC_STUB 442\nINA_OC_STUB 443\nINA_OC_STUB 444\n"
    "INA_OC_STUB 445\nINA_OC_STUB 446\nINA_OC_STUB 447\nINA_OC_STUB 448\nINA_OC_STUB 449\nINA_OC_STUB 450\nINA_OC_STUB 451\nINA_OC_STUB 452\n"
    "INA_OC_STUB 453\nINA_OC_STUB 454\nINA_OC_STUB 455\nINA_OC_STUB 456\nINA_OC_STUB 457\nINA_OC_STUB 458\nINA_OC_STUB 459\nINA_OC_STUB 460\n"
    "INA_OC_STUB 461\nINA_OC_STUB 462\nINA_OC_STUB 463\nINA_OC_STUB 464\nINA_OC_STUB 465\nINA_OC_STUB 466\nINA_OC_STUB 467\nINA_OC_STUB 468\n"
    "INA_OC_STUB 469\nINA_OC_STUB 470\nINA_OC_STUB 471\nINA_OC_STUB 472\nINA_OC_STUB 473\nINA_OC_STUB 474\nINA_OC_STUB 475\nINA_OC_STUB 476\n"
    "INA_OC_STUB 477\nINA_OC_STUB 478\nINA_OC_STUB 479\nINA_OC_STUB 480\nINA_OC_STUB 481\nINA_OC_STUB 482\nINA_OC_STUB 483\nINA_OC_STUB 484\n"
    "INA_OC_STUB 485\nINA_OC_STUB 486\nINA_OC_STUB 487\nINA_OC_STUB 488\nINA_OC_STUB 489\nINA_OC_STUB 490\nINA_OC_STUB 491\nINA_OC_STUB 492\n"
    "INA_OC_STUB 493\nINA_OC_STUB 494\nINA_OC_STUB 495\nINA_OC_STUB 496\nINA_OC_STUB 497\nINA_OC_STUB 498\nINA_OC_STUB 499\nINA_OC_STUB 500\n"
    "INA_OC_STUB 501\nINA_OC_STUB 502\nINA_OC_STUB 503\nINA_OC_STUB 504\nINA_OC_STUB 505\nINA_OC_STUB 506\nINA_OC_STUB 507\nINA_OC_STUB 508\n"
    "INA_OC_STUB 509\nINA_OC_STUB 510\nINA_OC_STUB 511\nINA_OC_STUB 512\nINA_OC_STUB 513\nINA_OC_STUB 514\nINA_OC_STUB 515\nINA_OC_STUB 516\n"
    "INA_OC_STUB 517\nINA_OC_STUB 518\nINA_OC_STUB 519\nINA_OC_STUB 520\nINA_OC_STUB 521\nINA_OC_STUB 522\nINA_OC_STUB 523\nINA_OC_STUB 524\n"
    "INA_OC_STUB 525\nINA_OC_STUB 526\nINA_OC_STUB 527\nINA_OC_STUB 528\nINA_OC_STUB 529\nINA_OC_STUB 530\nINA_OC_STUB 531\nINA_OC_STUB 532\n"
    "INA_OC_STUB 533\nINA_OC_STUB 534\nINA_OC_STUB 535\nINA_OC_STUB 536\nINA_OC_STUB 537\nINA_OC_STUB 538\nINA_OC_STUB 539\nINA_OC_STUB 540\n"
    "INA_OC_STUB 541\nINA_OC_STUB 542\nINA_OC_STUB 543\nINA_OC_STUB 544\nINA_OC_STUB 545\nINA_OC_STUB 546\nINA_OC_STUB 547\nINA_OC_STUB 548\n"
    "INA_OC_STUB 549\nINA_OC_STUB 550\nINA_OC_STUB 551\nINA_OC_STUB 552\nINA_OC_STUB 553\nINA_OC_STUB 554\nINA_OC_STUB 555\nINA_OC_STUB 556\n"
    "INA_OC_STUB 557\nINA_OC_STUB 558\nINA_OC_STUB 559\nINA_OC_STUB 560\nINA_OC_STUB 561\nINA_OC_STUB 562\nINA_OC_STUB 563\nINA_OC_STUB 564\n"
    "INA_OC_STUB 565\nINA_OC_STUB 566\nINA_OC_STUB 567\nINA_OC_STUB 568\nINA_OC_STUB 569\nINA_OC_STUB 570\nINA_OC_STUB 571\nINA_OC_STUB 572\n"
    "INA_OC_STUB 573\nINA_OC_STUB 574\nINA_OC_STUB 575\nINA_OC_STUB 576\nINA_OC_STUB 577\n"
);
#else
#define INA_OC_STUB_C(idx) \
    static void *ina_oc_stub_##idx(void) { return ina_oc_default(); }

INA_OC_STUB_C(0)
INA_OC_STUB_C(1)
INA_OC_STUB_C(2)
INA_OC_STUB_C(3)
INA_OC_STUB_C(4)
INA_OC_STUB_C(5)
INA_OC_STUB_C(6)
INA_OC_STUB_C(7)
INA_OC_STUB_C(8)
INA_OC_STUB_C(9)
INA_OC_STUB_C(10)
INA_OC_STUB_C(11)
INA_OC_STUB_C(12)
INA_OC_STUB_C(13)
INA_OC_STUB_C(14)
INA_OC_STUB_C(15)
INA_OC_STUB_C(16)
INA_OC_STUB_C(17)
INA_OC_STUB_C(18)
INA_OC_STUB_C(19)
INA_OC_STUB_C(20)
INA_OC_STUB_C(21)
INA_OC_STUB_C(22)
INA_OC_STUB_C(23)
INA_OC_STUB_C(24)
INA_OC_STUB_C(25)
INA_OC_STUB_C(26)
INA_OC_STUB_C(27)
INA_OC_STUB_C(28)
INA_OC_STUB_C(29)
INA_OC_STUB_C(30)
INA_OC_STUB_C(31)
INA_OC_STUB_C(32)
INA_OC_STUB_C(33)
INA_OC_STUB_C(34)
INA_OC_STUB_C(35)
INA_OC_STUB_C(36)
INA_OC_STUB_C(37)
INA_OC_STUB_C(38)
INA_OC_STUB_C(39)
INA_OC_STUB_C(40)
INA_OC_STUB_C(41)
INA_OC_STUB_C(42)
INA_OC_STUB_C(43)
INA_OC_STUB_C(44)
INA_OC_STUB_C(45)
INA_OC_STUB_C(46)
INA_OC_STUB_C(47)
INA_OC_STUB_C(48)
INA_OC_STUB_C(49)
INA_OC_STUB_C(50)
INA_OC_STUB_C(51)
INA_OC_STUB_C(52)
INA_OC_STUB_C(53)
INA_OC_STUB_C(54)
INA_OC_STUB_C(55)
INA_OC_STUB_C(56)
INA_OC_STUB_C(57)
INA_OC_STUB_C(58)
INA_OC_STUB_C(59)
INA_OC_STUB_C(60)
INA_OC_STUB_C(61)
INA_OC_STUB_C(62)
INA_OC_STUB_C(63)
INA_OC_STUB_C(64)
INA_OC_STUB_C(65)
INA_OC_STUB_C(66)
INA_OC_STUB_C(67)
INA_OC_STUB_C(68)
INA_OC_STUB_C(69)
INA_OC_STUB_C(70)
INA_OC_STUB_C(71)
INA_OC_STUB_C(72)
INA_OC_STUB_C(73)
INA_OC_STUB_C(74)
INA_OC_STUB_C(75)
INA_OC_STUB_C(76)
INA_OC_STUB_C(77)
INA_OC_STUB_C(78)
INA_OC_STUB_C(79)
INA_OC_STUB_C(80)
INA_OC_STUB_C(81)
INA_OC_STUB_C(82)
INA_OC_STUB_C(83)
INA_OC_STUB_C(84)
INA_OC_STUB_C(85)
INA_OC_STUB_C(86)
INA_OC_STUB_C(87)
INA_OC_STUB_C(88)
INA_OC_STUB_C(89)
INA_OC_STUB_C(90)
INA_OC_STUB_C(91)
INA_OC_STUB_C(92)
INA_OC_STUB_C(93)
INA_OC_STUB_C(94)
INA_OC_STUB_C(95)
INA_OC_STUB_C(96)
INA_OC_STUB_C(97)
INA_OC_STUB_C(98)
INA_OC_STUB_C(99)
INA_OC_STUB_C(100)
INA_OC_STUB_C(101)
INA_OC_STUB_C(102)
INA_OC_STUB_C(103)
INA_OC_STUB_C(104)
INA_OC_STUB_C(105)
INA_OC_STUB_C(106)
INA_OC_STUB_C(107)
INA_OC_STUB_C(108)
INA_OC_STUB_C(109)
INA_OC_STUB_C(110)
INA_OC_STUB_C(111)
INA_OC_STUB_C(112)
INA_OC_STUB_C(113)
INA_OC_STUB_C(114)
INA_OC_STUB_C(115)
INA_OC_STUB_C(116)
INA_OC_STUB_C(117)
INA_OC_STUB_C(118)
INA_OC_STUB_C(119)
INA_OC_STUB_C(120)
INA_OC_STUB_C(121)
INA_OC_STUB_C(122)
INA_OC_STUB_C(123)
INA_OC_STUB_C(124)
INA_OC_STUB_C(125)
INA_OC_STUB_C(126)
INA_OC_STUB_C(127)
INA_OC_STUB_C(128)
INA_OC_STUB_C(129)
INA_OC_STUB_C(130)
INA_OC_STUB_C(131)
INA_OC_STUB_C(132)
INA_OC_STUB_C(133)
INA_OC_STUB_C(134)
INA_OC_STUB_C(135)
INA_OC_STUB_C(136)
INA_OC_STUB_C(137)
INA_OC_STUB_C(138)
INA_OC_STUB_C(139)
INA_OC_STUB_C(140)
INA_OC_STUB_C(141)
INA_OC_STUB_C(142)
INA_OC_STUB_C(143)
INA_OC_STUB_C(144)
INA_OC_STUB_C(145)
INA_OC_STUB_C(146)
INA_OC_STUB_C(147)
INA_OC_STUB_C(148)
INA_OC_STUB_C(149)
INA_OC_STUB_C(150)
INA_OC_STUB_C(151)
INA_OC_STUB_C(152)
INA_OC_STUB_C(153)
INA_OC_STUB_C(154)
INA_OC_STUB_C(155)
INA_OC_STUB_C(156)
INA_OC_STUB_C(157)
INA_OC_STUB_C(158)
INA_OC_STUB_C(159)
INA_OC_STUB_C(160)
INA_OC_STUB_C(161)
INA_OC_STUB_C(162)
INA_OC_STUB_C(163)
INA_OC_STUB_C(164)
INA_OC_STUB_C(165)
INA_OC_STUB_C(166)
INA_OC_STUB_C(167)
INA_OC_STUB_C(168)
INA_OC_STUB_C(169)
INA_OC_STUB_C(170)
INA_OC_STUB_C(171)
INA_OC_STUB_C(172)
INA_OC_STUB_C(173)
INA_OC_STUB_C(174)
INA_OC_STUB_C(175)
INA_OC_STUB_C(176)
INA_OC_STUB_C(177)
INA_OC_STUB_C(178)
INA_OC_STUB_C(179)
INA_OC_STUB_C(180)
INA_OC_STUB_C(181)
INA_OC_STUB_C(182)
INA_OC_STUB_C(183)
INA_OC_STUB_C(184)
INA_OC_STUB_C(185)
INA_OC_STUB_C(186)
INA_OC_STUB_C(187)
INA_OC_STUB_C(188)
INA_OC_STUB_C(189)
INA_OC_STUB_C(190)
INA_OC_STUB_C(191)
INA_OC_STUB_C(192)
INA_OC_STUB_C(193)
INA_OC_STUB_C(194)
INA_OC_STUB_C(195)
INA_OC_STUB_C(196)
INA_OC_STUB_C(197)
INA_OC_STUB_C(198)
INA_OC_STUB_C(199)
INA_OC_STUB_C(200)
INA_OC_STUB_C(201)
INA_OC_STUB_C(202)
INA_OC_STUB_C(203)
INA_OC_STUB_C(204)
INA_OC_STUB_C(205)
INA_OC_STUB_C(206)
INA_OC_STUB_C(207)
INA_OC_STUB_C(208)
INA_OC_STUB_C(209)
INA_OC_STUB_C(210)
INA_OC_STUB_C(211)
INA_OC_STUB_C(212)
INA_OC_STUB_C(213)
INA_OC_STUB_C(214)
INA_OC_STUB_C(215)
INA_OC_STUB_C(216)
INA_OC_STUB_C(217)
INA_OC_STUB_C(218)
INA_OC_STUB_C(219)
INA_OC_STUB_C(220)
INA_OC_STUB_C(221)
INA_OC_STUB_C(222)
INA_OC_STUB_C(223)
INA_OC_STUB_C(224)
INA_OC_STUB_C(225)
INA_OC_STUB_C(226)
INA_OC_STUB_C(227)
INA_OC_STUB_C(228)
INA_OC_STUB_C(229)
INA_OC_STUB_C(230)
INA_OC_STUB_C(231)
INA_OC_STUB_C(232)
INA_OC_STUB_C(233)
INA_OC_STUB_C(234)
INA_OC_STUB_C(235)
INA_OC_STUB_C(236)
INA_OC_STUB_C(237)
INA_OC_STUB_C(238)
INA_OC_STUB_C(239)
INA_OC_STUB_C(240)
INA_OC_STUB_C(241)
INA_OC_STUB_C(242)
INA_OC_STUB_C(243)
INA_OC_STUB_C(244)
INA_OC_STUB_C(245)
INA_OC_STUB_C(246)
INA_OC_STUB_C(247)
INA_OC_STUB_C(248)
INA_OC_STUB_C(249)
INA_OC_STUB_C(250)
INA_OC_STUB_C(251)
INA_OC_STUB_C(252)
INA_OC_STUB_C(253)
INA_OC_STUB_C(254)
INA_OC_STUB_C(255)
INA_OC_STUB_C(256)
INA_OC_STUB_C(257)
INA_OC_STUB_C(258)
INA_OC_STUB_C(259)
INA_OC_STUB_C(260)
INA_OC_STUB_C(261)
INA_OC_STUB_C(262)
INA_OC_STUB_C(263)
INA_OC_STUB_C(264)
INA_OC_STUB_C(265)
INA_OC_STUB_C(266)
INA_OC_STUB_C(267)
INA_OC_STUB_C(268)
INA_OC_STUB_C(269)
INA_OC_STUB_C(270)
INA_OC_STUB_C(271)
INA_OC_STUB_C(272)
INA_OC_STUB_C(273)
INA_OC_STUB_C(274)
INA_OC_STUB_C(275)
INA_OC_STUB_C(276)
INA_OC_STUB_C(277)
INA_OC_STUB_C(278)
INA_OC_STUB_C(279)
INA_OC_STUB_C(280)
INA_OC_STUB_C(281)
INA_OC_STUB_C(282)
INA_OC_STUB_C(283)
INA_OC_STUB_C(284)
INA_OC_STUB_C(285)
INA_OC_STUB_C(286)
INA_OC_STUB_C(287)
INA_OC_STUB_C(288)
INA_OC_STUB_C(289)
INA_OC_STUB_C(290)
INA_OC_STUB_C(291)
INA_OC_STUB_C(292)
INA_OC_STUB_C(293)
INA_OC_STUB_C(294)
INA_OC_STUB_C(295)
INA_OC_STUB_C(296)
INA_OC_STUB_C(297)
INA_OC_STUB_C(298)
INA_OC_STUB_C(299)
INA_OC_STUB_C(300)
INA_OC_STUB_C(301)
INA_OC_STUB_C(302)
INA_OC_STUB_C(303)
INA_OC_STUB_C(304)
INA_OC_STUB_C(305)
INA_OC_STUB_C(306)
INA_OC_STUB_C(307)
INA_OC_STUB_C(308)
INA_OC_STUB_C(309)
INA_OC_STUB_C(310)
INA_OC_STUB_C(311)
INA_OC_STUB_C(312)
INA_OC_STUB_C(313)
INA_OC_STUB_C(314)
INA_OC_STUB_C(315)
INA_OC_STUB_C(316)
INA_OC_STUB_C(317)
INA_OC_STUB_C(318)
INA_OC_STUB_C(319)
INA_OC_STUB_C(320)
INA_OC_STUB_C(321)
INA_OC_STUB_C(322)
INA_OC_STUB_C(323)
INA_OC_STUB_C(324)
INA_OC_STUB_C(325)
INA_OC_STUB_C(326)
INA_OC_STUB_C(327)
INA_OC_STUB_C(328)
INA_OC_STUB_C(329)
INA_OC_STUB_C(330)
INA_OC_STUB_C(331)
INA_OC_STUB_C(332)
INA_OC_STUB_C(333)
INA_OC_STUB_C(334)
INA_OC_STUB_C(335)
INA_OC_STUB_C(336)
INA_OC_STUB_C(337)
INA_OC_STUB_C(338)
INA_OC_STUB_C(339)
INA_OC_STUB_C(340)
INA_OC_STUB_C(341)
INA_OC_STUB_C(342)
INA_OC_STUB_C(343)
INA_OC_STUB_C(344)
INA_OC_STUB_C(345)
INA_OC_STUB_C(346)
INA_OC_STUB_C(347)
INA_OC_STUB_C(348)
INA_OC_STUB_C(349)
INA_OC_STUB_C(350)
INA_OC_STUB_C(351)
INA_OC_STUB_C(352)
INA_OC_STUB_C(353)
INA_OC_STUB_C(354)
INA_OC_STUB_C(355)
INA_OC_STUB_C(356)
INA_OC_STUB_C(357)
INA_OC_STUB_C(358)
INA_OC_STUB_C(359)
INA_OC_STUB_C(360)
INA_OC_STUB_C(361)
INA_OC_STUB_C(362)
INA_OC_STUB_C(363)
INA_OC_STUB_C(364)
INA_OC_STUB_C(365)
INA_OC_STUB_C(366)
INA_OC_STUB_C(367)
INA_OC_STUB_C(368)
INA_OC_STUB_C(369)
INA_OC_STUB_C(370)
INA_OC_STUB_C(371)
INA_OC_STUB_C(372)
INA_OC_STUB_C(373)
INA_OC_STUB_C(374)
INA_OC_STUB_C(375)
INA_OC_STUB_C(376)
INA_OC_STUB_C(377)
INA_OC_STUB_C(378)
INA_OC_STUB_C(379)
INA_OC_STUB_C(380)
INA_OC_STUB_C(381)
INA_OC_STUB_C(382)
INA_OC_STUB_C(383)
INA_OC_STUB_C(384)
INA_OC_STUB_C(385)
INA_OC_STUB_C(386)
INA_OC_STUB_C(387)
INA_OC_STUB_C(388)
INA_OC_STUB_C(389)
INA_OC_STUB_C(390)
INA_OC_STUB_C(391)
INA_OC_STUB_C(392)
INA_OC_STUB_C(393)
INA_OC_STUB_C(394)
INA_OC_STUB_C(395)
INA_OC_STUB_C(396)
INA_OC_STUB_C(397)
INA_OC_STUB_C(398)
INA_OC_STUB_C(399)
INA_OC_STUB_C(400)
INA_OC_STUB_C(401)
INA_OC_STUB_C(402)
INA_OC_STUB_C(403)
INA_OC_STUB_C(404)
INA_OC_STUB_C(405)
INA_OC_STUB_C(406)
INA_OC_STUB_C(407)
INA_OC_STUB_C(408)
INA_OC_STUB_C(409)
INA_OC_STUB_C(410)
INA_OC_STUB_C(411)
INA_OC_STUB_C(412)
INA_OC_STUB_C(413)
INA_OC_STUB_C(414)
INA_OC_STUB_C(415)
INA_OC_STUB_C(416)
INA_OC_STUB_C(417)
INA_OC_STUB_C(418)
INA_OC_STUB_C(419)
INA_OC_STUB_C(420)
INA_OC_STUB_C(421)
INA_OC_STUB_C(422)
INA_OC_STUB_C(423)
INA_OC_STUB_C(424)
INA_OC_STUB_C(425)
INA_OC_STUB_C(426)
INA_OC_STUB_C(427)
INA_OC_STUB_C(428)
INA_OC_STUB_C(429)
INA_OC_STUB_C(430)
INA_OC_STUB_C(431)
INA_OC_STUB_C(432)
INA_OC_STUB_C(433)
INA_OC_STUB_C(434)
INA_OC_STUB_C(435)
INA_OC_STUB_C(436)
INA_OC_STUB_C(437)
INA_OC_STUB_C(438)
INA_OC_STUB_C(439)
INA_OC_STUB_C(440)
INA_OC_STUB_C(441)
INA_OC_STUB_C(442)
INA_OC_STUB_C(443)
INA_OC_STUB_C(444)
INA_OC_STUB_C(445)
INA_OC_STUB_C(446)
INA_OC_STUB_C(447)
INA_OC_STUB_C(448)
INA_OC_STUB_C(449)
INA_OC_STUB_C(450)
INA_OC_STUB_C(451)
INA_OC_STUB_C(452)
INA_OC_STUB_C(453)
INA_OC_STUB_C(454)
INA_OC_STUB_C(455)
INA_OC_STUB_C(456)
INA_OC_STUB_C(457)
INA_OC_STUB_C(458)
INA_OC_STUB_C(459)
INA_OC_STUB_C(460)
INA_OC_STUB_C(461)
INA_OC_STUB_C(462)
INA_OC_STUB_C(463)
INA_OC_STUB_C(464)
INA_OC_STUB_C(465)
INA_OC_STUB_C(466)
INA_OC_STUB_C(467)
INA_OC_STUB_C(468)
INA_OC_STUB_C(469)
INA_OC_STUB_C(470)
INA_OC_STUB_C(471)
INA_OC_STUB_C(472)
INA_OC_STUB_C(473)
INA_OC_STUB_C(474)
INA_OC_STUB_C(475)
INA_OC_STUB_C(476)
INA_OC_STUB_C(477)
INA_OC_STUB_C(478)
INA_OC_STUB_C(479)
INA_OC_STUB_C(480)
INA_OC_STUB_C(481)
INA_OC_STUB_C(482)
INA_OC_STUB_C(483)
INA_OC_STUB_C(484)
INA_OC_STUB_C(485)
INA_OC_STUB_C(486)
INA_OC_STUB_C(487)
INA_OC_STUB_C(488)
INA_OC_STUB_C(489)
INA_OC_STUB_C(490)
INA_OC_STUB_C(491)
INA_OC_STUB_C(492)
INA_OC_STUB_C(493)
INA_OC_STUB_C(494)
INA_OC_STUB_C(495)
INA_OC_STUB_C(496)
INA_OC_STUB_C(497)
INA_OC_STUB_C(498)
INA_OC_STUB_C(499)
INA_OC_STUB_C(500)
INA_OC_STUB_C(501)
INA_OC_STUB_C(502)
INA_OC_STUB_C(503)
INA_OC_STUB_C(504)
INA_OC_STUB_C(505)
INA_OC_STUB_C(506)
INA_OC_STUB_C(507)
INA_OC_STUB_C(508)
INA_OC_STUB_C(509)
INA_OC_STUB_C(510)
INA_OC_STUB_C(511)
INA_OC_STUB_C(512)
INA_OC_STUB_C(513)
INA_OC_STUB_C(514)
INA_OC_STUB_C(515)
INA_OC_STUB_C(516)
INA_OC_STUB_C(517)
INA_OC_STUB_C(518)
INA_OC_STUB_C(519)
INA_OC_STUB_C(520)
INA_OC_STUB_C(521)
INA_OC_STUB_C(522)
INA_OC_STUB_C(523)
INA_OC_STUB_C(524)
INA_OC_STUB_C(525)
INA_OC_STUB_C(526)
INA_OC_STUB_C(527)
INA_OC_STUB_C(528)
INA_OC_STUB_C(529)
INA_OC_STUB_C(530)
INA_OC_STUB_C(531)
INA_OC_STUB_C(532)
INA_OC_STUB_C(533)
INA_OC_STUB_C(534)
INA_OC_STUB_C(535)
INA_OC_STUB_C(536)
INA_OC_STUB_C(537)
INA_OC_STUB_C(538)
INA_OC_STUB_C(539)
INA_OC_STUB_C(540)
INA_OC_STUB_C(541)
INA_OC_STUB_C(542)
INA_OC_STUB_C(543)
INA_OC_STUB_C(544)
INA_OC_STUB_C(545)
INA_OC_STUB_C(546)
INA_OC_STUB_C(547)
INA_OC_STUB_C(548)
INA_OC_STUB_C(549)
INA_OC_STUB_C(550)
INA_OC_STUB_C(551)
INA_OC_STUB_C(552)
INA_OC_STUB_C(553)
INA_OC_STUB_C(554)
INA_OC_STUB_C(555)
INA_OC_STUB_C(556)
INA_OC_STUB_C(557)
INA_OC_STUB_C(558)
INA_OC_STUB_C(559)
INA_OC_STUB_C(560)
INA_OC_STUB_C(561)
INA_OC_STUB_C(562)
INA_OC_STUB_C(563)
INA_OC_STUB_C(564)
INA_OC_STUB_C(565)
INA_OC_STUB_C(566)
INA_OC_STUB_C(567)
INA_OC_STUB_C(568)
INA_OC_STUB_C(569)
INA_OC_STUB_C(570)
INA_OC_STUB_C(571)
INA_OC_STUB_C(572)
INA_OC_STUB_C(573)
INA_OC_STUB_C(574)
INA_OC_STUB_C(575)
INA_OC_STUB_C(576)
INA_OC_STUB_C(577)
#endif
extern char ina_oc_stub_0;
extern char ina_oc_stub_1;
extern char ina_oc_stub_2;
extern char ina_oc_stub_3;
extern char ina_oc_stub_4;
extern char ina_oc_stub_5;
extern char ina_oc_stub_6;
extern char ina_oc_stub_7;
extern char ina_oc_stub_8;
extern char ina_oc_stub_9;
extern char ina_oc_stub_10;
extern char ina_oc_stub_11;
extern char ina_oc_stub_12;
extern char ina_oc_stub_13;
extern char ina_oc_stub_14;
extern char ina_oc_stub_15;
extern char ina_oc_stub_16;
extern char ina_oc_stub_17;
extern char ina_oc_stub_18;
extern char ina_oc_stub_19;
extern char ina_oc_stub_20;
extern char ina_oc_stub_21;
extern char ina_oc_stub_22;
extern char ina_oc_stub_23;
extern char ina_oc_stub_24;
extern char ina_oc_stub_25;
extern char ina_oc_stub_26;
extern char ina_oc_stub_27;
extern char ina_oc_stub_28;
extern char ina_oc_stub_29;
extern char ina_oc_stub_30;
extern char ina_oc_stub_31;
extern char ina_oc_stub_32;
extern char ina_oc_stub_33;
extern char ina_oc_stub_34;
extern char ina_oc_stub_35;
extern char ina_oc_stub_36;
extern char ina_oc_stub_37;
extern char ina_oc_stub_38;
extern char ina_oc_stub_39;
extern char ina_oc_stub_40;
extern char ina_oc_stub_41;
extern char ina_oc_stub_42;
extern char ina_oc_stub_43;
extern char ina_oc_stub_44;
extern char ina_oc_stub_45;
extern char ina_oc_stub_46;
extern char ina_oc_stub_47;
extern char ina_oc_stub_48;
extern char ina_oc_stub_49;
extern char ina_oc_stub_50;
extern char ina_oc_stub_51;
extern char ina_oc_stub_52;
extern char ina_oc_stub_53;
extern char ina_oc_stub_54;
extern char ina_oc_stub_55;
extern char ina_oc_stub_56;
extern char ina_oc_stub_57;
extern char ina_oc_stub_58;
extern char ina_oc_stub_59;
extern char ina_oc_stub_60;
extern char ina_oc_stub_61;
extern char ina_oc_stub_62;
extern char ina_oc_stub_63;
extern char ina_oc_stub_64;
extern char ina_oc_stub_65;
extern char ina_oc_stub_66;
extern char ina_oc_stub_67;
extern char ina_oc_stub_68;
extern char ina_oc_stub_69;
extern char ina_oc_stub_70;
extern char ina_oc_stub_71;
extern char ina_oc_stub_72;
extern char ina_oc_stub_73;
extern char ina_oc_stub_74;
extern char ina_oc_stub_75;
extern char ina_oc_stub_76;
extern char ina_oc_stub_77;
extern char ina_oc_stub_78;
extern char ina_oc_stub_79;
extern char ina_oc_stub_80;
extern char ina_oc_stub_81;
extern char ina_oc_stub_82;
extern char ina_oc_stub_83;
extern char ina_oc_stub_84;
extern char ina_oc_stub_85;
extern char ina_oc_stub_86;
extern char ina_oc_stub_87;
extern char ina_oc_stub_88;
extern char ina_oc_stub_89;
extern char ina_oc_stub_90;
extern char ina_oc_stub_91;
extern char ina_oc_stub_92;
extern char ina_oc_stub_93;
extern char ina_oc_stub_94;
extern char ina_oc_stub_95;
extern char ina_oc_stub_96;
extern char ina_oc_stub_97;
extern char ina_oc_stub_98;
extern char ina_oc_stub_99;
extern char ina_oc_stub_100;
extern char ina_oc_stub_101;
extern char ina_oc_stub_102;
extern char ina_oc_stub_103;
extern char ina_oc_stub_104;
extern char ina_oc_stub_105;
extern char ina_oc_stub_106;
extern char ina_oc_stub_107;
extern char ina_oc_stub_108;
extern char ina_oc_stub_109;
extern char ina_oc_stub_110;
extern char ina_oc_stub_111;
extern char ina_oc_stub_112;
extern char ina_oc_stub_113;
extern char ina_oc_stub_114;
extern char ina_oc_stub_115;
extern char ina_oc_stub_116;
extern char ina_oc_stub_117;
extern char ina_oc_stub_118;
extern char ina_oc_stub_119;
extern char ina_oc_stub_120;
extern char ina_oc_stub_121;
extern char ina_oc_stub_122;
extern char ina_oc_stub_123;
extern char ina_oc_stub_124;
extern char ina_oc_stub_125;
extern char ina_oc_stub_126;
extern char ina_oc_stub_127;
extern char ina_oc_stub_128;
extern char ina_oc_stub_129;
extern char ina_oc_stub_130;
extern char ina_oc_stub_131;
extern char ina_oc_stub_132;
extern char ina_oc_stub_133;
extern char ina_oc_stub_134;
extern char ina_oc_stub_135;
extern char ina_oc_stub_136;
extern char ina_oc_stub_137;
extern char ina_oc_stub_138;
extern char ina_oc_stub_139;
extern char ina_oc_stub_140;
extern char ina_oc_stub_141;
extern char ina_oc_stub_142;
extern char ina_oc_stub_143;
extern char ina_oc_stub_144;
extern char ina_oc_stub_145;
extern char ina_oc_stub_146;
extern char ina_oc_stub_147;
extern char ina_oc_stub_148;
extern char ina_oc_stub_149;
extern char ina_oc_stub_150;
extern char ina_oc_stub_151;
extern char ina_oc_stub_152;
extern char ina_oc_stub_153;
extern char ina_oc_stub_154;
extern char ina_oc_stub_155;
extern char ina_oc_stub_156;
extern char ina_oc_stub_157;
extern char ina_oc_stub_158;
extern char ina_oc_stub_159;
extern char ina_oc_stub_160;
extern char ina_oc_stub_161;
extern char ina_oc_stub_162;
extern char ina_oc_stub_163;
extern char ina_oc_stub_164;
extern char ina_oc_stub_165;
extern char ina_oc_stub_166;
extern char ina_oc_stub_167;
extern char ina_oc_stub_168;
extern char ina_oc_stub_169;
extern char ina_oc_stub_170;
extern char ina_oc_stub_171;
extern char ina_oc_stub_172;
extern char ina_oc_stub_173;
extern char ina_oc_stub_174;
extern char ina_oc_stub_175;
extern char ina_oc_stub_176;
extern char ina_oc_stub_177;
extern char ina_oc_stub_178;
extern char ina_oc_stub_179;
extern char ina_oc_stub_180;
extern char ina_oc_stub_181;
extern char ina_oc_stub_182;
extern char ina_oc_stub_183;
extern char ina_oc_stub_184;
extern char ina_oc_stub_185;
extern char ina_oc_stub_186;
extern char ina_oc_stub_187;
extern char ina_oc_stub_188;
extern char ina_oc_stub_189;
extern char ina_oc_stub_190;
extern char ina_oc_stub_191;
extern char ina_oc_stub_192;
extern char ina_oc_stub_193;
extern char ina_oc_stub_194;
extern char ina_oc_stub_195;
extern char ina_oc_stub_196;
extern char ina_oc_stub_197;
extern char ina_oc_stub_198;
extern char ina_oc_stub_199;
extern char ina_oc_stub_200;
extern char ina_oc_stub_201;
extern char ina_oc_stub_202;
extern char ina_oc_stub_203;
extern char ina_oc_stub_204;
extern char ina_oc_stub_205;
extern char ina_oc_stub_206;
extern char ina_oc_stub_207;
extern char ina_oc_stub_208;
extern char ina_oc_stub_209;
extern char ina_oc_stub_210;
extern char ina_oc_stub_211;
extern char ina_oc_stub_212;
extern char ina_oc_stub_213;
extern char ina_oc_stub_214;
extern char ina_oc_stub_215;
extern char ina_oc_stub_216;
extern char ina_oc_stub_217;
extern char ina_oc_stub_218;
extern char ina_oc_stub_219;
extern char ina_oc_stub_220;
extern char ina_oc_stub_221;
extern char ina_oc_stub_222;
extern char ina_oc_stub_223;
extern char ina_oc_stub_224;
extern char ina_oc_stub_225;
extern char ina_oc_stub_226;
extern char ina_oc_stub_227;
extern char ina_oc_stub_228;
extern char ina_oc_stub_229;
extern char ina_oc_stub_230;
extern char ina_oc_stub_231;
extern char ina_oc_stub_232;
extern char ina_oc_stub_233;
extern char ina_oc_stub_234;
extern char ina_oc_stub_235;
extern char ina_oc_stub_236;
extern char ina_oc_stub_237;
extern char ina_oc_stub_238;
extern char ina_oc_stub_239;
extern char ina_oc_stub_240;
extern char ina_oc_stub_241;
extern char ina_oc_stub_242;
extern char ina_oc_stub_243;
extern char ina_oc_stub_244;
extern char ina_oc_stub_245;
extern char ina_oc_stub_246;
extern char ina_oc_stub_247;
extern char ina_oc_stub_248;
extern char ina_oc_stub_249;
extern char ina_oc_stub_250;
extern char ina_oc_stub_251;
extern char ina_oc_stub_252;
extern char ina_oc_stub_253;
extern char ina_oc_stub_254;
extern char ina_oc_stub_255;
extern char ina_oc_stub_256;
extern char ina_oc_stub_257;
extern char ina_oc_stub_258;
extern char ina_oc_stub_259;
extern char ina_oc_stub_260;
extern char ina_oc_stub_261;
extern char ina_oc_stub_262;
extern char ina_oc_stub_263;
extern char ina_oc_stub_264;
extern char ina_oc_stub_265;
extern char ina_oc_stub_266;
extern char ina_oc_stub_267;
extern char ina_oc_stub_268;
extern char ina_oc_stub_269;
extern char ina_oc_stub_270;
extern char ina_oc_stub_271;
extern char ina_oc_stub_272;
extern char ina_oc_stub_273;
extern char ina_oc_stub_274;
extern char ina_oc_stub_275;
extern char ina_oc_stub_276;
extern char ina_oc_stub_277;
extern char ina_oc_stub_278;
extern char ina_oc_stub_279;
extern char ina_oc_stub_280;
extern char ina_oc_stub_281;
extern char ina_oc_stub_282;
extern char ina_oc_stub_283;
extern char ina_oc_stub_284;
extern char ina_oc_stub_285;
extern char ina_oc_stub_286;
extern char ina_oc_stub_287;
extern char ina_oc_stub_288;
extern char ina_oc_stub_289;
extern char ina_oc_stub_290;
extern char ina_oc_stub_291;
extern char ina_oc_stub_292;
extern char ina_oc_stub_293;
extern char ina_oc_stub_294;
extern char ina_oc_stub_295;
extern char ina_oc_stub_296;
extern char ina_oc_stub_297;
extern char ina_oc_stub_298;
extern char ina_oc_stub_299;
extern char ina_oc_stub_300;
extern char ina_oc_stub_301;
extern char ina_oc_stub_302;
extern char ina_oc_stub_303;
extern char ina_oc_stub_304;
extern char ina_oc_stub_305;
extern char ina_oc_stub_306;
extern char ina_oc_stub_307;
extern char ina_oc_stub_308;
extern char ina_oc_stub_309;
extern char ina_oc_stub_310;
extern char ina_oc_stub_311;
extern char ina_oc_stub_312;
extern char ina_oc_stub_313;
extern char ina_oc_stub_314;
extern char ina_oc_stub_315;
extern char ina_oc_stub_316;
extern char ina_oc_stub_317;
extern char ina_oc_stub_318;
extern char ina_oc_stub_319;
extern char ina_oc_stub_320;
extern char ina_oc_stub_321;
extern char ina_oc_stub_322;
extern char ina_oc_stub_323;
extern char ina_oc_stub_324;
extern char ina_oc_stub_325;
extern char ina_oc_stub_326;
extern char ina_oc_stub_327;
extern char ina_oc_stub_328;
extern char ina_oc_stub_329;
extern char ina_oc_stub_330;
extern char ina_oc_stub_331;
extern char ina_oc_stub_332;
extern char ina_oc_stub_333;
extern char ina_oc_stub_334;
extern char ina_oc_stub_335;
extern char ina_oc_stub_336;
extern char ina_oc_stub_337;
extern char ina_oc_stub_338;
extern char ina_oc_stub_339;
extern char ina_oc_stub_340;
extern char ina_oc_stub_341;
extern char ina_oc_stub_342;
extern char ina_oc_stub_343;
extern char ina_oc_stub_344;
extern char ina_oc_stub_345;
extern char ina_oc_stub_346;
extern char ina_oc_stub_347;
extern char ina_oc_stub_348;
extern char ina_oc_stub_349;
extern char ina_oc_stub_350;
extern char ina_oc_stub_351;
extern char ina_oc_stub_352;
extern char ina_oc_stub_353;
extern char ina_oc_stub_354;
extern char ina_oc_stub_355;
extern char ina_oc_stub_356;
extern char ina_oc_stub_357;
extern char ina_oc_stub_358;
extern char ina_oc_stub_359;
extern char ina_oc_stub_360;
extern char ina_oc_stub_361;
extern char ina_oc_stub_362;
extern char ina_oc_stub_363;
extern char ina_oc_stub_364;
extern char ina_oc_stub_365;
extern char ina_oc_stub_366;
extern char ina_oc_stub_367;
extern char ina_oc_stub_368;
extern char ina_oc_stub_369;
extern char ina_oc_stub_370;
extern char ina_oc_stub_371;
extern char ina_oc_stub_372;
extern char ina_oc_stub_373;
extern char ina_oc_stub_374;
extern char ina_oc_stub_375;
extern char ina_oc_stub_376;
extern char ina_oc_stub_377;
extern char ina_oc_stub_378;
extern char ina_oc_stub_379;
extern char ina_oc_stub_380;
extern char ina_oc_stub_381;
extern char ina_oc_stub_382;
extern char ina_oc_stub_383;
extern char ina_oc_stub_384;
extern char ina_oc_stub_385;
extern char ina_oc_stub_386;
extern char ina_oc_stub_387;
extern char ina_oc_stub_388;
extern char ina_oc_stub_389;
extern char ina_oc_stub_390;
extern char ina_oc_stub_391;
extern char ina_oc_stub_392;
extern char ina_oc_stub_393;
extern char ina_oc_stub_394;
extern char ina_oc_stub_395;
extern char ina_oc_stub_396;
extern char ina_oc_stub_397;
extern char ina_oc_stub_398;
extern char ina_oc_stub_399;
extern char ina_oc_stub_400;
extern char ina_oc_stub_401;
extern char ina_oc_stub_402;
extern char ina_oc_stub_403;
extern char ina_oc_stub_404;
extern char ina_oc_stub_405;
extern char ina_oc_stub_406;
extern char ina_oc_stub_407;
extern char ina_oc_stub_408;
extern char ina_oc_stub_409;
extern char ina_oc_stub_410;
extern char ina_oc_stub_411;
extern char ina_oc_stub_412;
extern char ina_oc_stub_413;
extern char ina_oc_stub_414;
extern char ina_oc_stub_415;
extern char ina_oc_stub_416;
extern char ina_oc_stub_417;
extern char ina_oc_stub_418;
extern char ina_oc_stub_419;
extern char ina_oc_stub_420;
extern char ina_oc_stub_421;
extern char ina_oc_stub_422;
extern char ina_oc_stub_423;
extern char ina_oc_stub_424;
extern char ina_oc_stub_425;
extern char ina_oc_stub_426;
extern char ina_oc_stub_427;
extern char ina_oc_stub_428;
extern char ina_oc_stub_429;
extern char ina_oc_stub_430;
extern char ina_oc_stub_431;
extern char ina_oc_stub_432;
extern char ina_oc_stub_433;
extern char ina_oc_stub_434;
extern char ina_oc_stub_435;
extern char ina_oc_stub_436;
extern char ina_oc_stub_437;
extern char ina_oc_stub_438;
extern char ina_oc_stub_439;
extern char ina_oc_stub_440;
extern char ina_oc_stub_441;
extern char ina_oc_stub_442;
extern char ina_oc_stub_443;
extern char ina_oc_stub_444;
extern char ina_oc_stub_445;
extern char ina_oc_stub_446;
extern char ina_oc_stub_447;
extern char ina_oc_stub_448;
extern char ina_oc_stub_449;
extern char ina_oc_stub_450;
extern char ina_oc_stub_451;
extern char ina_oc_stub_452;
extern char ina_oc_stub_453;
extern char ina_oc_stub_454;
extern char ina_oc_stub_455;
extern char ina_oc_stub_456;
extern char ina_oc_stub_457;
extern char ina_oc_stub_458;
extern char ina_oc_stub_459;
extern char ina_oc_stub_460;
extern char ina_oc_stub_461;
extern char ina_oc_stub_462;
extern char ina_oc_stub_463;
extern char ina_oc_stub_464;
extern char ina_oc_stub_465;
extern char ina_oc_stub_466;
extern char ina_oc_stub_467;
extern char ina_oc_stub_468;
extern char ina_oc_stub_469;
extern char ina_oc_stub_470;
extern char ina_oc_stub_471;
extern char ina_oc_stub_472;
extern char ina_oc_stub_473;
extern char ina_oc_stub_474;
extern char ina_oc_stub_475;
extern char ina_oc_stub_476;
extern char ina_oc_stub_477;
extern char ina_oc_stub_478;
extern char ina_oc_stub_479;
extern char ina_oc_stub_480;
extern char ina_oc_stub_481;
extern char ina_oc_stub_482;
extern char ina_oc_stub_483;
extern char ina_oc_stub_484;
extern char ina_oc_stub_485;
extern char ina_oc_stub_486;
extern char ina_oc_stub_487;
extern char ina_oc_stub_488;
extern char ina_oc_stub_489;
extern char ina_oc_stub_490;
extern char ina_oc_stub_491;
extern char ina_oc_stub_492;
extern char ina_oc_stub_493;
extern char ina_oc_stub_494;
extern char ina_oc_stub_495;
extern char ina_oc_stub_496;
extern char ina_oc_stub_497;
extern char ina_oc_stub_498;
extern char ina_oc_stub_499;
extern char ina_oc_stub_500;
extern char ina_oc_stub_501;
extern char ina_oc_stub_502;
extern char ina_oc_stub_503;
extern char ina_oc_stub_504;
extern char ina_oc_stub_505;
extern char ina_oc_stub_506;
extern char ina_oc_stub_507;
extern char ina_oc_stub_508;
extern char ina_oc_stub_509;
extern char ina_oc_stub_510;
extern char ina_oc_stub_511;
extern char ina_oc_stub_512;
extern char ina_oc_stub_513;
extern char ina_oc_stub_514;
extern char ina_oc_stub_515;
extern char ina_oc_stub_516;
extern char ina_oc_stub_517;
extern char ina_oc_stub_518;
extern char ina_oc_stub_519;
extern char ina_oc_stub_520;
extern char ina_oc_stub_521;
extern char ina_oc_stub_522;
extern char ina_oc_stub_523;
extern char ina_oc_stub_524;
extern char ina_oc_stub_525;
extern char ina_oc_stub_526;
extern char ina_oc_stub_527;
extern char ina_oc_stub_528;
extern char ina_oc_stub_529;
extern char ina_oc_stub_530;
extern char ina_oc_stub_531;
extern char ina_oc_stub_532;
extern char ina_oc_stub_533;
extern char ina_oc_stub_534;
extern char ina_oc_stub_535;
extern char ina_oc_stub_536;
extern char ina_oc_stub_537;
extern char ina_oc_stub_538;
extern char ina_oc_stub_539;
extern char ina_oc_stub_540;
extern char ina_oc_stub_541;
extern char ina_oc_stub_542;
extern char ina_oc_stub_543;
extern char ina_oc_stub_544;
extern char ina_oc_stub_545;
extern char ina_oc_stub_546;
extern char ina_oc_stub_547;
extern char ina_oc_stub_548;
extern char ina_oc_stub_549;
extern char ina_oc_stub_550;
extern char ina_oc_stub_551;
extern char ina_oc_stub_552;
extern char ina_oc_stub_553;
extern char ina_oc_stub_554;
extern char ina_oc_stub_555;
extern char ina_oc_stub_556;
extern char ina_oc_stub_557;
extern char ina_oc_stub_558;
extern char ina_oc_stub_559;
extern char ina_oc_stub_560;
extern char ina_oc_stub_561;
extern char ina_oc_stub_562;
extern char ina_oc_stub_563;
extern char ina_oc_stub_564;
extern char ina_oc_stub_565;
extern char ina_oc_stub_566;
extern char ina_oc_stub_567;
extern char ina_oc_stub_568;
extern char ina_oc_stub_569;
extern char ina_oc_stub_570;
extern char ina_oc_stub_571;
extern char ina_oc_stub_572;
extern char ina_oc_stub_573;
extern char ina_oc_stub_574;
extern char ina_oc_stub_575;
extern char ina_oc_stub_576;
extern char ina_oc_stub_577;

__attribute__((constructor)) static void ina_oc_register(void) {
    ina_oc_main_thread = pthread_self();

    ina_register_host_class(&ina_def_NSPropertyListSerialization);
    ina_register_host_class(&ina_def_NSBundle);
    ina_register_host_class(&ina_def_NSCharacterSet);
    ina_register_host_class(&ina_def_NSScanner);
    ina_register_host_class(&ina_def_OS_dispatch_queue);
    ina_register_host_class(&ina_def_UINotificationFeedbackGenerator);
    ina_register_host_class(&ina_def_NSURLSessionDownloadTask);
    ina_register_host_class(&ina_def_UIGraphicsImageRenderer);
    ina_register_host_class(&ina_def_NSProcessInfo);
    ina_register_host_class(&ina_def_NSPersistentStoreDescription);
    ina_register_host_class(&ina_def_NSBatchDeleteRequest);
    ina_register_host_class(&ina_def_UIImpactFeedbackGenerator);
    ina_register_host_class(&ina_def_NSDate);
    ina_register_host_class(&ina_def_NSRegularExpression);
    ina_register_host_class(&ina_def_AVAudioEngine);
    ina_register_host_class(&ina_def_AVAudioSourceNode);
    ina_register_host_class(&ina_def_BGContinuedProcessingTaskRequest);
    ina_register_host_class(&ina_def_BGContinuedProcessingTask);
    ina_register_host_class(&ina_def_UIAlertAction);
    ina_register_host_class(&ina_def_UIAlertController);
    ina_register_host_class(&ina_def_NSCache);
    ina_register_host_class(&ina_def_UIActivityViewController);
    ina_register_host_class(&ina_def_NSNotificationCenter);
    ina_register_host_class(&ina_def_UIDevice);
    ina_register_host_class(&ina_def_NSURLCache);
    ina_register_host_class(&ina_def_NSHTTPCookieStorage);
    ina_register_host_class(&ina_def_NSByteCountFormatter);
    ina_register_host_class(&ina_def_UIPasteboard);
    ina_register_host_class(&ina_def_NSDateFormatter);
    ina_register_host_class(&ina_def_UIContextMenuConfiguration);
    ina_register_host_class(&ina_def_UIMenuElement);
    ina_register_host_class(&ina_def_UIMenu);
    ina_register_host_class(&ina_def_UIAction);
    ina_register_host_class(&ina_def_UITableView);
    ina_register_host_class(&ina_def_UITableViewCell);
    ina_register_host_class(&ina_def_UITableViewHeaderFooterView);
    ina_register_host_class(&ina_def_UIDocumentPickerViewController);
    ina_register_host_class(&ina_def_SFSafariViewController);
    ina_register_host_class(&ina_def_NSDateComponentsFormatter);
    ina_register_host_class(&ina_def_UIActivity);
    ina_register_host_class(&ina_def_UITabBarController);
    ina_register_host_class(&ina_def_NSProgress);
    ina_register_host_class(&ina_def_UIGraphicsImageRendererFormat);
    ina_register_host_class(&ina_def_NSDateComponents);
    ina_register_host_class(&ina_def_NSCalendar);
    ina_register_host_class(&ina_def_NSTimeZone);
    ina_register_host_class(&ina_def_NSLock);
    ina_register_host_class(&ina_def_NSThread);
    ina_register_host_class(&ina_def_NSISO8601DateFormatter);
    ina_register_host_class(&ina_def_OS_dispatch_source);
    ina_register_host_class(&ina_def_NSRunLoop);
    ina_register_host_class(&ina_def_UIActivityIndicatorView);
    ina_register_host_class(&ina_def_NSOperationQueue);
    ina_register_host_class(&ina_def_UITraitCollection);
    ina_register_host_class(&ina_def_OS_os_log);
    ina_register_host_class(&ina_def_CIFilter);
    ina_register_host_class(&ina_def_CIContext);
    ina_register_host_class(&ina_def_CIImage);
    ina_register_host_class(&ina_def_NSBlockOperation);
    ina_register_host_class(&ina_def_NSOperation);
    ina_register_host_class(&ina_def__TtCs12_SwiftObject);
    void *str_cls = &ina_def_NSConstantString
                        ? (void *)&ina_def_NSConstantString.cls
                        : (&ina_def_NSString ? (void *)&ina_def_NSString.cls : NULL);
    ina_oc_const__NSFileCreationDate.isa = str_cls;
    ina_oc_const__NSFileModificationDate.isa = str_cls;
    ina_oc_const__NSFilePosixPermissions.isa = str_cls;
    ina_oc_const__NSFileSize.isa = str_cls;
    ina_oc_const__NSFileType.isa = str_cls;
    ina_oc_const__NSFileTypeSymbolicLink.isa = str_cls;
    ina_oc_const__NSProgressKindFile.isa = str_cls;
    ina_oc_const__NSMergeByPropertyObjectTrumpMergePolicy.isa = str_cls;
    ina_oc_const__NSCalendarIdentifierGregorian.isa = str_cls;
    ina_oc_const__NSURLContentAccessDateKey.isa = str_cls;
    ina_oc_const__NSURLFileResourceIdentifierKey.isa = str_cls;
    ina_oc_const__NSURLFileSizeKey.isa = str_cls;
    ina_oc_const__NSURLIsDirectoryKey.isa = str_cls;
    ina_oc_const__NSURLIsUbiquitousItemKey.isa = str_cls;
    ina_oc_const__NSURLTotalFileAllocatedSizeKey.isa = str_cls;
    ina_oc_const__kCFPreferencesCurrentApplication.isa = str_cls;
    ina_oc_const__kCIContextPriorityRequestLow.isa = str_cls;
    ina_oc_const__kCIInputImageKey.isa = str_cls;
    ina_oc_const__kCGImageDestinationLossyCompressionQuality.isa = str_cls;
    ina_oc_const__kCGImageSourceCreateThumbnailFromImageAlways.isa = str_cls;
    ina_oc_const__kCGImageSourceCreateThumbnailFromImageIfAbsent.isa = str_cls;
    ina_oc_const__kCGImageSourceCreateThumbnailWithTransform.isa = str_cls;
    ina_oc_const__kCGImageSourceShouldCache.isa = str_cls;
    ina_oc_const__kCGImageSourceShouldCacheImmediately.isa = str_cls;
    ina_oc_const__kCGImageSourceThumbnailMaxPixelSize.isa = str_cls;
    ina_oc_const__UIApplicationDidEnterBackgroundNotification.isa = str_cls;
    ina_oc_const__UIApplicationWillEnterForegroundNotification.isa = str_cls;
    ina_oc_const__UIFontTextStyleBody.isa = str_cls;
    ina_oc_slot____stderrp = stderr;
    ina_oc_slot____stdoutp = stdout;
    void *guard = ina_oc_host_sym("__stack_chk_guard");
    if (guard) ina_oc_slot____stack_chk_guard = *(uintptr_t *)guard;
    { void *p = ina_oc_host_sym("_ZTISt20bad_array_new_length"); if (p) memcpy(ina_oc_data___ZTISt20bad_array_new_length, p, sizeof(ina_oc_data___ZTISt20bad_array_new_length)); }
    { void *p = ina_oc_host_sym("_ZTVSt12length_error"); if (p) memcpy(ina_oc_data___ZTVSt12length_error, p, sizeof(ina_oc_data___ZTVSt12length_error)); }
    { void *p = ina_oc_host_sym("_ZTVSt12out_of_range"); if (p) memcpy(ina_oc_data___ZTVSt12out_of_range, p, sizeof(ina_oc_data___ZTVSt12out_of_range)); }
    { void *p = ina_oc_host_sym("_ZTISt12length_error"); if (p) memcpy(ina_oc_data___ZTISt12length_error, p, sizeof(ina_oc_data___ZTISt12length_error)); }
    { void *p = ina_oc_host_sym("_ZTISt12out_of_range"); if (p) memcpy(ina_oc_data___ZTISt12out_of_range, p, sizeof(ina_oc_data___ZTISt12out_of_range)); }
    { void *p = ina_oc_host_sym("_ZTVN10__cxxabiv117__class_type_infoE"); if (p) memcpy(ina_oc_data___ZTVN10__cxxabiv117__class_type_infoE, p, sizeof(ina_oc_data___ZTVN10__cxxabiv117__class_type_infoE)); }
    { void *p = ina_oc_host_sym("_ZTVN10__cxxabiv120__si_class_type_infoE"); if (p) memcpy(ina_oc_data___ZTVN10__cxxabiv120__si_class_type_infoE, p, sizeof(ina_oc_data___ZTVN10__cxxabiv120__si_class_type_infoE)); }
    { void *p = ina_oc_host_sym("_ZTISt9exception"); if (p) memcpy(ina_oc_data___ZTISt9exception, p, sizeof(ina_oc_data___ZTISt9exception)); }
    { void *p = ina_oc_host_sym("_ZTVN10__cxxabiv120__function_type_infoE"); if (p) memcpy(ina_oc_data___ZTVN10__cxxabiv120__function_type_infoE, p, sizeof(ina_oc_data___ZTVN10__cxxabiv120__function_type_infoE)); }
    { void *p = ina_oc_host_sym("_ZTVN10__cxxabiv119__pointer_type_infoE"); if (p) memcpy(ina_oc_data___ZTVN10__cxxabiv119__pointer_type_infoE, p, sizeof(ina_oc_data___ZTVN10__cxxabiv119__pointer_type_infoE)); }
    ina_oc_const__NSBackgroundColorAttributeName.isa = str_cls;
    ina_oc_const__NSDebugDescriptionErrorKey.isa = str_cls;
    ina_oc_const__NSDefaultRunLoopMode.isa = str_cls;
    ina_oc_const__NSFilePathErrorKey.isa = str_cls;
    ina_oc_const__NSFontAttributeName.isa = str_cls;
    ina_oc_const__NSForegroundColorAttributeName.isa = str_cls;
    ina_oc_const__NSKeyValueChangeNewKey.isa = str_cls;
    ina_oc_const__NSLinkAttributeName.isa = str_cls;
    ina_oc_const__NSLocalizedFailureErrorKey.isa = str_cls;
    ina_oc_const__NSLocalizedFailureReasonErrorKey.isa = str_cls;
    ina_oc_const__NSLocalizedRecoverySuggestionErrorKey.isa = str_cls;
    ina_oc_const__NSManagedObjectContextObjectsDidChangeNotification.isa = str_cls;
    ina_oc_const__NSManagedObjectContextWillSaveNotification.isa = str_cls;
    ina_oc_const__NSMultipleUnderlyingErrorsKey.isa = str_cls;
    ina_oc_const__NSNetServicesErrorCode.isa = str_cls;
    ina_oc_const__NSOSStatusErrorDomain.isa = str_cls;
    ina_oc_const__NSOverwriteMergePolicy.isa = str_cls;
    ina_oc_const__NSParagraphStyleAttributeName.isa = str_cls;
    ina_oc_const__NSRefreshedObjectsKey.isa = str_cls;
    ina_oc_const__NSRunLoopCommonModes.isa = str_cls;
    ina_oc_const__NSSQLitePragmasOption.isa = str_cls;
    ina_oc_const__NSStrikethroughStyleAttributeName.isa = str_cls;
    ina_oc_const__NSURLContentModificationDateKey.isa = str_cls;
    ina_oc_const__NSURLErrorKey.isa = str_cls;
    ina_oc_const__NSURLIsRegularFileKey.isa = str_cls;
    ina_oc_const__NSURLIsSymbolicLinkKey.isa = str_cls;
    ina_oc_const__NSURLNameKey.isa = str_cls;
    ina_oc_const__NSURLVolumeAvailableCapacityForImportantUsageKey.isa = str_cls;
    ina_oc_const__NSURLVolumeAvailableCapacityKey.isa = str_cls;
    ina_oc_const__NSURLVolumeTotalCapacityKey.isa = str_cls;
    ina_oc_const__NSUnderlyingErrorKey.isa = str_cls;
    ina_oc_const__NSUpdatedObjectsKey.isa = str_cls;
    ina_oc_const__UIAccessibilityAnnouncementNotification.isa = str_cls;
    ina_oc_const__UIAccessibilitySpeechAttributePunctuation.isa = str_cls;
    ina_oc_const__UIAccessibilitySpeechAttributeSpellOut.isa = str_cls;
    ina_oc_const__UIApplicationDidBecomeActiveNotification.isa = str_cls;
    ina_oc_const__UICollectionElementKindSectionFooter.isa = str_cls;
    ina_oc_const__UICollectionElementKindSectionHeader.isa = str_cls;
    ina_oc_const__UIFontTextStyleCallout.isa = str_cls;
    ina_oc_const__UIFontTextStyleFootnote.isa = str_cls;
    ina_oc_const__UIFontTextStyleHeadline.isa = str_cls;
    ina_oc_const__UIFontTextStyleLargeTitle.isa = str_cls;
    ina_oc_const__UIFontTextStyleSubheadline.isa = str_cls;
    ina_oc_const__UIFontTextStyleTitle1.isa = str_cls;
    ina_oc_const__UIFontTextStyleTitle2.isa = str_cls;
    ina_oc_const__UIFontTextStyleTitle3.isa = str_cls;
    ina_oc_const__UIImagePickerControllerEditedImage.isa = str_cls;
    ina_oc_const__UISheetPresentationControllerDetentIdentifierLarge.isa = str_cls;
    ina_oc_const__UISheetPresentationControllerDetentIdentifierMedium.isa = str_cls;
    ina_oc_const__UITextContentTypePassword.isa = str_cls;
    ina_oc_const__UITextContentTypeURL.isa = str_cls;
    ina_oc_const__UITextContentTypeUsername.isa = str_cls;
    ina_oc_const__UITextFieldTextDidChangeNotification.isa = str_cls;
    ina_oc_const__kCACornerCurveContinuous.isa = str_cls;
    ina_oc_const__kCAMediaTimingFunctionEaseInEaseOut.isa = str_cls;
    ina_oc_const__kCFBundleIdentifierKey.isa = str_cls;
    ina_oc_const__kCFBundleVersionKey.isa = str_cls;
    ina_oc_const__kCFHTTPVersion1_1.isa = str_cls;
    ina_oc_const__kCFStreamPropertySSLContext.isa = str_cls;
    ina_oc_const__kCFStreamPropertySSLPeerTrust.isa = str_cls;
    ina_oc_const__kCFStreamPropertySocketSecurityLevel.isa = str_cls;
    ina_oc_const__kCFStreamSSLPeerName.isa = str_cls;
    ina_oc_const__kCFStreamSocketSecurityLevelNegotiatedSSL.isa = str_cls;
    ina_oc_const__kCGImagePropertyJFIFDictionary.isa = str_cls;
    ina_oc_const__kCGImagePropertyJFIFIsProgressive.isa = str_cls;
    { void *p = ina_oc_host_sym("_ZNSt3__14coutE"); if (p) memcpy(ina_oc_data___ZNSt3__14coutE, p, 256); }
    { void *p = ina_oc_host_sym("_ZNSt3__15ctypeIcE2idE"); if (p) memcpy(ina_oc_data___ZNSt3__15ctypeIcE2idE, p, 256); }
    { void *p = ina_oc_host_sym("_ZTINSt3__113basic_istreamIcNS_11char_traitsIcEEEE"); if (p) memcpy(ina_oc_data___ZTINSt3__113basic_istreamIcNS_11char_traitsIcEEEE, p, 256); }
    { void *p = ina_oc_host_sym("_ZTINSt3__113basic_ostreamIcNS_11char_traitsIcEEEE"); if (p) memcpy(ina_oc_data___ZTINSt3__113basic_ostreamIcNS_11char_traitsIcEEEE, p, 256); }
    { void *p = ina_oc_host_sym("_ZTINSt3__114basic_iostreamIcNS_11char_traitsIcEEEE"); if (p) memcpy(ina_oc_data___ZTINSt3__114basic_iostreamIcNS_11char_traitsIcEEEE, p, 256); }
    { void *p = ina_oc_host_sym("_ZTINSt3__115basic_streambufIcNS_11char_traitsIcEEEE"); if (p) memcpy(ina_oc_data___ZTINSt3__115basic_streambufIcNS_11char_traitsIcEEEE, p, 256); }
    { void *p = ina_oc_host_sym("_ZTVNSt3__115basic_streambufIcNS_11char_traitsIcEEEE"); if (p) memcpy(ina_oc_data___ZTVNSt3__115basic_streambufIcNS_11char_traitsIcEEEE, p, 256); }
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_objc_c_symbols[] = {
    {"__ZNKSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE4findEcm", &ina_oc_stub_0},
    {"__ZNSt11logic_errorC2EPKc", &ina_oc_stub_1},
    {"__ZNSt12length_errorD1Ev", &ina_oc_stub_2},
    {"__ZNSt12out_of_rangeD1Ev", &ina_oc_stub_3},
    {"__ZNSt20bad_array_new_lengthC1Ev", &ina_oc_stub_4},
    {"__ZNSt20bad_array_new_lengthD1Ev", &ina_oc_stub_5},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE2atEm", &ina_oc_stub_6},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKc", &ina_oc_stub_7},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEPKcm", &ina_oc_stub_8},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6appendEmc", &ina_oc_stub_9},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKc", &ina_oc_stub_10},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6insertEmPKc", &ina_oc_stub_11},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6resizeEmc", &ina_oc_stub_12},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKcm", &ina_oc_stub_13},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7reserveEm", &ina_oc_stub_14},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE9push_backEc", &ina_oc_stub_15},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEC2ERKS5_mmRKS4_", &ina_oc_stub_16},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev", &ina_oc_stub_17},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEaSERKS5_", &ina_oc_stub_18},
    {"__ZNSt3__119__shared_weak_count14__release_weakEv", &ina_oc_stub_19},
    {"__ZNSt3__119__shared_weak_countD2Ev", &ina_oc_stub_20},
    {"__ZNSt3__19to_stringEm", &ina_oc_stub_21},
    {"__ZNSt3__1plIcNS_11char_traitsIcEENS_9allocatorIcEEEENS_12basic_stringIT_T0_T1_EEPKS6_RKS9_", &ina_oc_stub_22},
    {"__ZNSt9exceptionD2Ev", &ina_oc_stub_23},
    {"__ZSt9terminatev", &ina_oc_stub_24},
    {"__ZTISt20bad_array_new_length", ina_oc_data___ZTISt20bad_array_new_length},
    {"__ZTVSt12length_error", ina_oc_data___ZTVSt12length_error},
    {"__ZTVSt12out_of_range", ina_oc_data___ZTVSt12out_of_range},
    {"___cxa_allocate_exception", &ina_oc_stub_25},
    {"___cxa_begin_catch", &ina_oc_stub_26},
    {"___cxa_end_catch", &ina_oc_stub_27},
    {"___cxa_free_exception", &ina_oc_stub_28},
    {"___cxa_guard_acquire", &ina_oc_stub_29},
    {"___cxa_guard_release", &ina_oc_stub_30},
    {"___cxa_rethrow", &ina_oc_stub_31},
    {"___cxa_throw", &ina_oc_stub_32},
    {"___gxx_personality_v0", &ina_oc_stub_33},
    {"_crc32", &ina_oc_stub_34},
    {"_deflate", &ina_oc_stub_35},
    {"_deflateBound", &ina_oc_stub_36},
    {"_deflateEnd", &ina_oc_stub_37},
    {"_deflateInit2_", &ina_oc_stub_38},
    {"_get_crc_table", &ina_oc_stub_39},
    {"_inflate", &ina_oc_stub_40},
    {"_inflateEnd", &ina_oc_stub_41},
    {"_inflateInit2_", &ina_oc_stub_42},
    {"_ACCESS_DESCRIPTION_free", &ina_oc_stub_43},
    {"_ASN1_TIME_to_tm", &ina_oc_stub_44},
    {"_ASN1_TYPE_free", &ina_oc_stub_45},
    {"_ASN1_generate_nconf", &ina_oc_stub_46},
    {"_BIO_ctrl", &ina_oc_stub_47},
    {"_BIO_free", &ina_oc_stub_48},
    {"_BIO_new", &ina_oc_stub_49},
    {"_BIO_new_file", &ina_oc_stub_50},
    {"_BIO_new_mem_buf", &ina_oc_stub_51},
    {"_BIO_puts", &ina_oc_stub_52},
    {"_BIO_s_mem", &ina_oc_stub_53},
    {"_BIO_write", &ina_oc_stub_54},
    {"_CMS_ContentInfo_free", &ina_oc_stub_55},
    {"_CMS_add1_signer", &ina_oc_stub_56},
    {"_CMS_final", &ina_oc_stub_57},
    {"_CMS_get0_content", &ina_oc_stub_58},
    {"_CMS_sign", &ina_oc_stub_59},
    {"_CMS_signed_add1_attr", &ina_oc_stub_60},
    {"_CMS_signed_add1_attr_by_OBJ", &ina_oc_stub_61},
    {"_CRYPTO_free", &ina_oc_stub_62},
    {"_ERR_print_errors_fp", &ina_oc_stub_63},
    {"_EVP_sha256", &ina_oc_stub_64},
    {"_NCONF_free", &ina_oc_stub_65},
    {"_NCONF_get_string", &ina_oc_stub_66},
    {"_NCONF_load_bio", &ina_oc_stub_67},
    {"_NCONF_new", &ina_oc_stub_68},
    {"_OBJ_obj2nid", &ina_oc_stub_69},
    {"_OBJ_txt2obj", &ina_oc_stub_70},
    {"_OCSP_BASICRESP_free", &ina_oc_stub_71},
    {"_OCSP_CERTID_free", &ina_oc_stub_72},
    {"_OCSP_REQUEST_free", &ina_oc_stub_73},
    {"_OCSP_REQUEST_new", &ina_oc_stub_74},
    {"_OCSP_RESPONSE_free", &ina_oc_stub_75},
    {"_OCSP_cert_to_id", &ina_oc_stub_76},
    {"_OCSP_request_add0_id", &ina_oc_stub_77},
    {"_OCSP_resp_find_status", &ina_oc_stub_78},
    {"_OCSP_response_get1_basic", &ina_oc_stub_79},
    {"_OCSP_response_status", &ina_oc_stub_80},
    {"_OPENSSL_die", &ina_oc_stub_81},
    {"_OPENSSL_sk_new_null", &ina_oc_stub_82},
    {"_OPENSSL_sk_num", &ina_oc_stub_83},
    {"_OPENSSL_sk_pop_free", &ina_oc_stub_84},
    {"_OPENSSL_sk_push", &ina_oc_stub_85},
    {"_OPENSSL_sk_value", &ina_oc_stub_86},
    {"_OSSL_PROVIDER_load", &ina_oc_stub_87},
    {"_PEM_read_bio_PrivateKey", &ina_oc_stub_88},
    {"_PEM_read_bio_X509", &ina_oc_stub_89},
    {"_PKCS12_free", &ina_oc_stub_90},
    {"_PKCS12_parse", &ina_oc_stub_91},
    {"_PKCS12_verify_mac", &ina_oc_stub_92},
    {"_SHA1", &ina_oc_stub_93},
    {"_SHA256", &ina_oc_stub_94},
    {"_X509_ATTRIBUTE_new", &ina_oc_stub_95},
    {"_X509_ATTRIBUTE_set1_data", &ina_oc_stub_96},
    {"_X509_ATTRIBUTE_set1_object", &ina_oc_stub_97},
    {"_X509_NAME_ENTRY_get_data", &ina_oc_stub_98},
    {"_X509_NAME_get_entry", &ina_oc_stub_99},
    {"_X509_NAME_get_index_by_NID", &ina_oc_stub_100},
    {"_X509_check_private_key", &ina_oc_stub_101},
    {"_X509_free", &ina_oc_stub_102},
    {"_X509_get0_notAfter", &ina_oc_stub_103},
    {"_X509_get_ext_d2i", &ina_oc_stub_104},
    {"_X509_get_subject_name", &ina_oc_stub_105},
    {"_X509_issuer_name_hash", &ina_oc_stub_106},
    {"_d2i_CMS_bio", &ina_oc_stub_107},
    {"_d2i_OCSP_RESPONSE", &ina_oc_stub_108},
    {"_d2i_PKCS12_bio", &ina_oc_stub_109},
    {"_d2i_PrivateKey_bio", &ina_oc_stub_110},
    {"_d2i_X509_bio", &ina_oc_stub_111},
    {"_i2d_CMS_bio", &ina_oc_stub_112},
    {"_i2d_OCSP_REQUEST", &ina_oc_stub_113},
    {"_NSFileCreationDate", &ina_oc_slot__NSFileCreationDate},
    {"_NSFileModificationDate", &ina_oc_slot__NSFileModificationDate},
    {"_NSFilePosixPermissions", &ina_oc_slot__NSFilePosixPermissions},
    {"_NSFileSize", &ina_oc_slot__NSFileSize},
    {"_NSFileType", &ina_oc_slot__NSFileType},
    {"_NSFileTypeSymbolicLink", &ina_oc_slot__NSFileTypeSymbolicLink},
    {"_NSLog", (void *)ina_oc_nslog},
    {"_NSProgressKindFile", &ina_oc_slot__NSProgressKindFile},
    {"_NSSelectorFromString", (void *)ina_oc_sel_from_string},
    {"__objc_autoreleasePoolPop", (void *)ina_oc_pool_pop},
    {"__objc_autoreleasePoolPush", (void *)ina_oc_pool_push},
    {"_class_getInstanceMethod", (void *)ina_oc_class_get_instance_method},
    {"_method_exchangeImplementations", (void *)ina_oc_noop2},
    {"_objc_allocWithZone", (void *)ina_oc_alloc_with_zone},
    {"_objc_autoreleasePoolPop", (void *)ina_oc_pool_pop},
    {"_objc_autoreleasePoolPush", (void *)ina_oc_pool_push},
    {"_objc_autoreleaseReturnValue", (void *)ina_oc_identity},
    {"_objc_claimAutoreleasedReturnValue", (void *)ina_oc_retain_fn},
    {"_objc_enumerationMutation", (void *)ina_oc_noop1},
    {"_objc_getAssociatedObject", (void *)ina_oc_get_assoc},
    {"_objc_getProperty", (void *)ina_oc_get_property},
    {"_objc_opt_class", (void *)ina_oc_identity},
    {"_objc_opt_self", (void *)ina_oc_identity},
    {"_objc_release_x1", (void *)ina_oc_release_x1},
    {"_objc_release_x10", (void *)ina_oc_release_x10},
    {"_objc_release_x11", (void *)ina_oc_release_x11},
    {"_objc_release_x19", (void *)ina_oc_release_x19},
    {"_objc_release_x20", (void *)ina_oc_release_x20},
    {"_objc_release_x21", (void *)ina_oc_release_x21},
    {"_objc_release_x22", (void *)ina_oc_release_x22},
    {"_objc_release_x23", (void *)ina_oc_release_x23},
    {"_objc_release_x24", (void *)ina_oc_release_x24},
    {"_objc_release_x25", (void *)ina_oc_release_x25},
    {"_objc_release_x26", (void *)ina_oc_release_x26},
    {"_objc_release_x27", (void *)ina_oc_release_x27},
    {"_objc_release_x28", (void *)ina_oc_release_x28},
    {"_objc_release_x8", (void *)ina_oc_release_x8},
    {"_objc_release_x9", (void *)ina_oc_release_x9},
    {"_objc_retainAutorelease", (void *)ina_oc_retain_fn},
    {"_objc_retainAutoreleasedReturnValue", (void *)ina_oc_retain_fn},
    {"_objc_retain_x1", (void *)ina_oc_retain_x1},
    {"_objc_retain_x19", (void *)ina_oc_retain_x19},
    {"_objc_retain_x2", (void *)ina_oc_retain_x2},
    {"_objc_retain_x20", (void *)ina_oc_retain_x20},
    {"_objc_retain_x21", (void *)ina_oc_retain_x21},
    {"_objc_retain_x22", (void *)ina_oc_retain_x22},
    {"_objc_retain_x23", (void *)ina_oc_retain_x23},
    {"_objc_retain_x24", (void *)ina_oc_retain_x24},
    {"_objc_retain_x25", (void *)ina_oc_retain_x25},
    {"_objc_retain_x26", (void *)ina_oc_retain_x26},
    {"_objc_retain_x27", (void *)ina_oc_retain_x27},
    {"_objc_retain_x28", (void *)ina_oc_retain_x28},
    {"_objc_retain_x3", (void *)ina_oc_retain_x3},
    {"_objc_retain_x4", (void *)ina_oc_retain_x4},
    {"_objc_retain_x8", (void *)ina_oc_retain_x8},
    {"_objc_retain_x9", (void *)ina_oc_retain_x9},
    {"_objc_setAssociatedObject", (void *)ina_oc_set_assoc},
    {"_objc_setHook_getClass", &ina_oc_stub_114},
    {"_objc_setProperty_atomic", (void *)ina_oc_set_property},
    {"_objc_sync_enter", (void *)ina_oc_zero1},
    {"_objc_sync_exit", (void *)ina_oc_zero1},
    {"_CCRandomGenerateBytes", (void *)ina_oc_cc_random},
    {"__DefaultRuneLocale", ina_oc_data___DefaultRuneLocale},
    {"__Unwind_Backtrace", &ina_oc_stub_115},
    {"__Unwind_GetDataRelBase", &ina_oc_stub_116},
    {"__Unwind_GetIP", &ina_oc_stub_117},
    {"__Unwind_GetIPInfo", &ina_oc_stub_118},
    {"__Unwind_GetLanguageSpecificData", &ina_oc_stub_119},
    {"__Unwind_GetRegionStart", &ina_oc_stub_120},
    {"__Unwind_GetTextRelBase", &ina_oc_stub_121},
    {"__Unwind_SetGR", &ina_oc_stub_122},
    {"__Unwind_SetIP", &ina_oc_stub_123},
    {"___assert_rtn", (void *)ina_oc_assert_rtn},
    {"___chkstk_darwin", (void *)ina_oc_chkstk},
    {"___cxa_atexit", &ina_oc_stub_124},
    {"___darwin_check_fd_set_overflow", (void *)ina_oc_zero3},
    {"___error", (void *)ina_oc_error},
    {"___exp10", (void *)ina_oc_exp10},
    {"___exp10f", (void *)ina_oc_exp10f},
    {"___memcpy_chk", &ina_oc_stub_125},
    {"___memset_chk", &ina_oc_stub_126},
    {"___stack_chk_fail", &ina_oc_stub_127},
    {"___stack_chk_guard", &ina_oc_slot____stack_chk_guard},
    {"___stderrp", &ina_oc_slot____stderrp},
    {"___stdoutp", &ina_oc_slot____stdoutp},
    {"__dyld_get_image_header", (void *)ina_oc_null1},
    {"__dyld_get_image_name", (void *)ina_oc_null1},
    {"__dyld_get_image_vmaddr_slide", (void *)ina_oc_zero1},
    {"__dyld_image_count", (void *)ina_oc_zero0},
    {"__dyld_register_func_for_add_image", (void *)ina_oc_noop1},
    {"__os_log_impl", (void *)ina_oc_noop_variadic},
    {"__tlv_atexit", (void *)ina_oc_noop2},
    {"_accept", &ina_oc_stub_128},
    {"_access", &ina_oc_stub_129},
    {"_acos", &ina_oc_stub_130},
    {"_acosf", &ina_oc_stub_131},
    {"_acosh", &ina_oc_stub_132},
    {"_acoshf", &ina_oc_stub_133},
    {"_arc4random", &ina_oc_stub_134},
    {"_asin", &ina_oc_stub_135},
    {"_asinf", &ina_oc_stub_136},
    {"_asinh", &ina_oc_stub_137},
    {"_asinhf", &ina_oc_stub_138},
    {"_atan", &ina_oc_stub_139},
    {"_atan2", &ina_oc_stub_140},
    {"_atan2f", &ina_oc_stub_141},
    {"_atanf", &ina_oc_stub_142},
    {"_atanh", &ina_oc_stub_143},
    {"_atanhf", &ina_oc_stub_144},
    {"_basename", &ina_oc_stub_145},
    {"_bind", &ina_oc_stub_146},
    {"_bsearch", &ina_oc_stub_147},
    {"_bzero", &ina_oc_stub_148},
    {"_cbrt", &ina_oc_stub_149},
    {"_cbrtf", &ina_oc_stub_150},
    {"_chmod", &ina_oc_stub_151},
    {"_clock_gettime", &ina_oc_stub_152},
    {"_clock_gettime_nsec_np", (void *)ina_oc_clock_nsec},
    {"_close", &ina_oc_stub_153},
    {"_closedir", &ina_oc_stub_154},
    {"_confstr", &ina_oc_stub_155},
    {"_connect", &ina_oc_stub_156},
    {"_copyfile", &ina_oc_stub_157},
    {"_cosf", &ina_oc_stub_158},
    {"_cosh", &ina_oc_stub_159},
    {"_coshf", &ina_oc_stub_160},
    {"_dirfd", &ina_oc_stub_161},
    {"_dispatch_activate", (void *)ina_oc_noop1},
    {"_dlclose", &ina_oc_stub_162},
    {"_dlerror", &ina_oc_stub_163},
    {"_dlopen", &ina_oc_stub_164},
    {"_dlsym", &ina_oc_stub_165},
    {"_dup", &ina_oc_stub_166},
    {"_dup2", &ina_oc_stub_167},
    {"_erf", &ina_oc_stub_168},
    {"_erfc", &ina_oc_stub_169},
    {"_erfcf", &ina_oc_stub_170},
    {"_erff", &ina_oc_stub_171},
    {"_errx", &ina_oc_stub_172},
    {"_exp2", &ina_oc_stub_173},
    {"_exp2f", &ina_oc_stub_174},
    {"_expf", &ina_oc_stub_175},
    {"_expm1", &ina_oc_stub_176},
    {"_expm1f", &ina_oc_stub_177},
    {"_fchmod", &ina_oc_stub_178},
    {"_fclose", &ina_oc_stub_179},
    {"_fcntl", &ina_oc_stub_180},
    {"_fcopyfile", &ina_oc_stub_181},
    {"_fdopen", &ina_oc_stub_182},
    {"_fdopendir", &ina_oc_stub_183},
    {"_feof", &ina_oc_stub_184},
    {"_ferror", &ina_oc_stub_185},
    {"_fflush", &ina_oc_stub_186},
    {"_fgets", &ina_oc_stub_187},
    {"_fgetxattr", &ina_oc_stub_188},
    {"_flistxattr", &ina_oc_stub_189},
    {"_flockfile", &ina_oc_stub_190},
    {"_fopen", &ina_oc_stub_191},
    {"_fopen$DARWIN_EXTSN", &ina_oc_stub_192},
    {"_fputc", &ina_oc_stub_193},
    {"_fputs", &ina_oc_stub_194},
    {"_fread", &ina_oc_stub_195},
    {"_freeaddrinfo", &ina_oc_stub_196},
    {"_freeifaddrs", &ina_oc_stub_197},
    {"_fremovexattr", &ina_oc_stub_198},
    {"_fseek", &ina_oc_stub_199},
    {"_fseeko", &ina_oc_stub_200},
    {"_fsetxattr", &ina_oc_stub_201},
    {"_fstat", &ina_oc_stub_202},
    {"_fsync", &ina_oc_stub_203},
    {"_ftell", &ina_oc_stub_204},
    {"_ftello", &ina_oc_stub_205},
    {"_ftruncate", &ina_oc_stub_206},
    {"_fts_close", &ina_oc_stub_207},
    {"_fts_open", &ina_oc_stub_208},
    {"_fts_read", &ina_oc_stub_209},
    {"_funlockfile", &ina_oc_stub_210},
    {"_futimens", &ina_oc_stub_211},
    {"_fwrite", &ina_oc_stub_212},
    {"_gai_strerror", &ina_oc_stub_213},
    {"_getaddrinfo", &ina_oc_stub_214},
    {"_getcwd", &ina_oc_stub_215},
    {"_getenv", &ina_oc_stub_216},
    {"_getifaddrs", &ina_oc_stub_217},
    {"_getnameinfo", &ina_oc_stub_218},
    {"_getpeername", &ina_oc_stub_219},
    {"_getsectiondata", &ina_oc_stub_220},
    {"_getsockname", &ina_oc_stub_221},
    {"_getsockopt", &ina_oc_stub_222},
    {"_gettimeofday", &ina_oc_stub_223},
    {"_gmtime_r", &ina_oc_stub_224},
    {"_hypot", &ina_oc_stub_225},
    {"_hypotf", &ina_oc_stub_226},
    {"_if_nametoindex", &ina_oc_stub_227},
    {"_inet_ntop", &ina_oc_stub_228},
    {"_inet_pton", &ina_oc_stub_229},
    {"_kevent", (void *)ina_oc_kevent},
    {"_kqueue", (void *)ina_oc_kqueue},
    {"_lgamma_r", &ina_oc_stub_230},
    {"_lgammaf_r", &ina_oc_stub_231},
    {"_link", &ina_oc_stub_232},
    {"_listen", &ina_oc_stub_233},
    {"_localtime", &ina_oc_stub_234},
    {"_localtime_r", &ina_oc_stub_235},
    {"_log10", &ina_oc_stub_236},
    {"_log10f", &ina_oc_stub_237},
    {"_log1p", &ina_oc_stub_238},
    {"_log1pf", &ina_oc_stub_239},
    {"_log2", &ina_oc_stub_240},
    {"_log2f", &ina_oc_stub_241},
    {"_logf", &ina_oc_stub_242},
    {"_lroundf", &ina_oc_stub_243},
    {"_lseek", &ina_oc_stub_244},
    {"_lstat", &ina_oc_stub_245},
    {"_mach_port_allocate", (void *)ina_oc_mach_allocate},
    {"_mach_port_deallocate", (void *)ina_oc_zero3},
    {"_mach_port_destruct", (void *)ina_oc_zero4},
    {"_mach_port_extract_right", (void *)ina_oc_mach_extract},
    {"_mach_port_get_attributes", (void *)ina_oc_mach_get_attr},
    {"_mach_port_guard", (void *)ina_oc_zero4},
    {"_mach_port_insert_right", (void *)ina_oc_zero4},
    {"_mach_port_set_mscount", (void *)ina_oc_zero4},
    {"_mach_port_unguard", (void *)ina_oc_zero3},
    {"_mach_task_self_", &ina_oc_slot__mach_task_self_},
    {"_malloc_size", (void *)ina_oc_malloc_size},
    {"_memchr", &ina_oc_stub_246},
    {"_memset_pattern16", (void *)ina_oc_memset_pattern16},
    {"_mkdir", &ina_oc_stub_247},
    {"_mkpath_np", (void *)ina_oc_mkpath},
    {"_mktime", &ina_oc_stub_248},
    {"_mlock", &ina_oc_stub_249},
    {"_mmap", &ina_oc_stub_250},
    {"_msync", &ina_oc_stub_251},
    {"_munlock", &ina_oc_stub_252},
    {"_munmap", &ina_oc_stub_253},
    {"_newlocale", &ina_oc_stub_254},
    {"_nftw", &ina_oc_stub_255},
    {"_open", &ina_oc_stub_256},
    {"_opendir", &ina_oc_stub_257},
    {"_os_log_type_enabled", (void *)ina_oc_zero1},
    {"_os_release", (void *)ina_oc_noop1},
    {"_os_unfair_lock_lock", (void *)ina_oc_unfair_lock},
    {"_os_unfair_lock_unlock", (void *)ina_oc_unfair_unlock},
    {"_perror", &ina_oc_stub_258},
    {"_pipe", &ina_oc_stub_259},
    {"_poll", &ina_oc_stub_260},
    {"_posix_memalign", &ina_oc_stub_261},
    {"_powf", &ina_oc_stub_262},
    {"_pread", &ina_oc_stub_263},
    {"_pthread_atfork", (void *)ina_oc_zero3},
    {"_pthread_attr_destroy", &ina_oc_stub_264},
    {"_pthread_attr_init", &ina_oc_stub_265},
    {"_pthread_attr_set_qos_class_np", (void *)ina_oc_zero3},
    {"_pthread_attr_setstacksize", &ina_oc_stub_266},
    {"_pthread_cond_broadcast", &ina_oc_stub_267},
    {"_pthread_cond_destroy", &ina_oc_stub_268},
    {"_pthread_cond_init", &ina_oc_stub_269},
    {"_pthread_cond_signal", &ina_oc_stub_270},
    {"_pthread_cond_timedwait", &ina_oc_stub_271},
    {"_pthread_cond_wait", &ina_oc_stub_272},
    {"_pthread_create", &ina_oc_stub_273},
    {"_pthread_detach", &ina_oc_stub_274},
    {"_pthread_equal", &ina_oc_stub_275},
    {"_pthread_getname_np", &ina_oc_stub_276},
    {"_pthread_getspecific", &ina_oc_stub_277},
    {"_pthread_join", &ina_oc_stub_278},
    {"_pthread_key_create", &ina_oc_stub_279},
    {"_pthread_key_delete", &ina_oc_stub_280},
    {"_pthread_main_np", (void *)ina_oc_pthread_main},
    {"_pthread_mutex_destroy", &ina_oc_stub_281},
    {"_pthread_mutex_init", &ina_oc_stub_282},
    {"_pthread_mutex_lock", &ina_oc_stub_283},
    {"_pthread_mutex_trylock", &ina_oc_stub_284},
    {"_pthread_mutex_unlock", &ina_oc_stub_285},
    {"_pthread_mutexattr_destroy", &ina_oc_stub_286},
    {"_pthread_mutexattr_init", &ina_oc_stub_287},
    {"_pthread_mutexattr_settype", &ina_oc_stub_288},
    {"_pthread_once", &ina_oc_stub_289},
    {"_pthread_rwlock_destroy", &ina_oc_stub_290},
    {"_pthread_rwlock_init", &ina_oc_stub_291},
    {"_pthread_rwlock_rdlock", &ina_oc_stub_292},
    {"_pthread_rwlock_unlock", &ina_oc_stub_293},
    {"_pthread_rwlock_wrlock", &ina_oc_stub_294},
    {"_pthread_self", &ina_oc_stub_295},
    {"_pthread_setname_np", &ina_oc_stub_296},
    {"_pthread_setspecific", &ina_oc_stub_297},
    {"_pthread_threadid_np", (void *)ina_oc_pthread_threadid},
    {"_pthread_yield_np", (void *)ina_oc_pthread_yield},
    {"_putc_unlocked", &ina_oc_stub_298},
    {"_pwrite", &ina_oc_stub_299},
    {"_qos_class_main", (void *)ina_oc_qos_main},
    {"_qsort", &ina_oc_stub_300},
    {"_rand", &ina_oc_stub_301},
    {"_readdir", &ina_oc_stub_302},
    {"_readdir_r", &ina_oc_stub_303},
    {"_readlink", &ina_oc_stub_304},
    {"_readpassphrase", &ina_oc_stub_305},
    {"_realpath$DARWIN_EXTSN", &ina_oc_stub_306},
    {"_recv", &ina_oc_stub_307},
    {"_recvmsg", &ina_oc_stub_308},
    {"_remove", &ina_oc_stub_309},
    {"_rename", &ina_oc_stub_310},
    {"_renamex_np", (void *)ina_oc_renamex},
    {"_sched_yield", &ina_oc_stub_311},
    {"_select", &ina_oc_stub_312},
    {"_send", &ina_oc_stub_313},
    {"_sendfile", &ina_oc_stub_314},
    {"_sendmsg", &ina_oc_stub_315},
    {"_setenv", &ina_oc_stub_316},
    {"_setsockopt", &ina_oc_stub_317},
    {"_shutdown", &ina_oc_stub_318},
    {"_sigaction", &ina_oc_stub_319},
    {"_signal", &ina_oc_stub_320},
    {"_sinf", &ina_oc_stub_321},
    {"_sinh", &ina_oc_stub_322},
    {"_sinhf", &ina_oc_stub_323},
    {"_socket", &ina_oc_stub_324},
    {"_socketpair", &ina_oc_stub_325},
    {"_srand", &ina_oc_stub_326},
    {"_sscanf", &ina_oc_stub_327},
    {"_stat", &ina_oc_stub_328},
    {"_strerror", &ina_oc_stub_329},
    {"_strerror_r", &ina_oc_stub_330},
    {"_strftime", &ina_oc_stub_331},
    {"_strnlen", &ina_oc_stub_332},
    {"_strpbrk", &ina_oc_stub_333},
    {"_strptime_l", &ina_oc_stub_334},
    {"_strtol", &ina_oc_stub_335},
    {"_strtoll", &ina_oc_stub_336},
    {"_symlink", &ina_oc_stub_337},
    {"_sysconf", &ina_oc_stub_338},
    {"_sysctlbyname", (void *)ina_oc_sysctlbyname},
    {"_tanf", &ina_oc_stub_339},
    {"_tanh", &ina_oc_stub_340},
    {"_tanhf", &ina_oc_stub_341},
    {"_tgamma", &ina_oc_stub_342},
    {"_tgammaf", &ina_oc_stub_343},
    {"_timegm", &ina_oc_stub_344},
    {"_unlink", &ina_oc_stub_345},
    {"_unsetenv", &ina_oc_stub_346},
    {"_voucher_adopt", (void *)ina_oc_null1},
    {"_vsnprintf", &ina_oc_stub_347},
    {"_waitpid", &ina_oc_stub_348},
    {"_writev", &ina_oc_stub_349},
    {"_AVMakeRectWithAspectRatioInsideRect", (void *)ina_oc_av_make_rect},
    {"_NSMergeByPropertyObjectTrumpMergePolicy", &ina_oc_slot__NSMergeByPropertyObjectTrumpMergePolicy},
    {"_CFAbsoluteTimeGetCurrent", (void *)ina_oc_cf_abs_time},
    {"_CFDataCreateMutable", &ina_oc_stub_350},
    {"_CFPreferencesAppSynchronize", (void *)ina_oc_one1},
    {"_NSCalendarIdentifierGregorian", &ina_oc_slot__NSCalendarIdentifierGregorian},
    {"_NSURLContentAccessDateKey", &ina_oc_slot__NSURLContentAccessDateKey},
    {"_NSURLFileResourceIdentifierKey", &ina_oc_slot__NSURLFileResourceIdentifierKey},
    {"_NSURLFileSizeKey", &ina_oc_slot__NSURLFileSizeKey},
    {"_NSURLIsDirectoryKey", &ina_oc_slot__NSURLIsDirectoryKey},
    {"_NSURLIsUbiquitousItemKey", &ina_oc_slot__NSURLIsUbiquitousItemKey},
    {"_NSURLTotalFileAllocatedSizeKey", &ina_oc_slot__NSURLTotalFileAllocatedSizeKey},
    {"_kCFPreferencesCurrentApplication", &ina_oc_slot__kCFPreferencesCurrentApplication},
    {"_CGBitmapContextCreateImage", &ina_oc_stub_351},
    {"_CGColorSpaceCreateDeviceRGB", &ina_oc_stub_352},
    {"_CGColorSpaceGetNumberOfComponents", &ina_oc_stub_353},
    {"_CGContextAddPath", &ina_oc_stub_354},
    {"_CGContextSetLineWidth", &ina_oc_stub_355},
    {"_CGContextSetStrokeColorWithColor", &ina_oc_stub_356},
    {"_CGContextStrokePath", &ina_oc_stub_357},
    {"_CGPathCreateWithRoundedRect", &ina_oc_stub_358},
    {"_kCIContextPriorityRequestLow", &ina_oc_slot__kCIContextPriorityRequestLow},
    {"_kCIInputImageKey", &ina_oc_slot__kCIInputImageKey},
    {"_CGImageSourceCreateThumbnailAtIndex", &ina_oc_stub_359},
    {"_kCGImageDestinationLossyCompressionQuality", &ina_oc_slot__kCGImageDestinationLossyCompressionQuality},
    {"_kCGImageSourceCreateThumbnailFromImageAlways", &ina_oc_slot__kCGImageSourceCreateThumbnailFromImageAlways},
    {"_kCGImageSourceCreateThumbnailFromImageIfAbsent", &ina_oc_slot__kCGImageSourceCreateThumbnailFromImageIfAbsent},
    {"_kCGImageSourceCreateThumbnailWithTransform", &ina_oc_slot__kCGImageSourceCreateThumbnailWithTransform},
    {"_kCGImageSourceShouldCache", &ina_oc_slot__kCGImageSourceShouldCache},
    {"_kCGImageSourceShouldCacheImmediately", &ina_oc_slot__kCGImageSourceShouldCacheImmediately},
    {"_kCGImageSourceThumbnailMaxPixelSize", &ina_oc_slot__kCGImageSourceThumbnailMaxPixelSize},
    {"_SecCertificateCreateWithData", &ina_oc_stub_360},
    {"_SecPolicyCreateSSL", &ina_oc_stub_361},
    {"_SecTrustCreateWithCertificates", &ina_oc_stub_362},
    {"_SecTrustEvaluateAsync", &ina_oc_stub_363},
    {"_SecTrustEvaluateAsyncWithError", &ina_oc_stub_364},
    {"_SecTrustSetAnchorCertificates", &ina_oc_stub_365},
    {"_SecTrustSetAnchorCertificatesOnly", &ina_oc_stub_366},
    {"_sec_protocol_metadata_get_negotiated_protocol", &ina_oc_stub_367},
    {"_sec_protocol_options_add_tls_application_protocol", &ina_oc_stub_368},
    {"_sec_protocol_options_set_max_tls_protocol_version", &ina_oc_stub_369},
    {"_sec_protocol_options_set_min_tls_protocol_version", &ina_oc_stub_370},
    {"_sec_protocol_options_set_tls_max_version", &ina_oc_stub_371},
    {"_sec_protocol_options_set_tls_min_version", &ina_oc_stub_372},
    {"_sec_protocol_options_set_tls_server_name", &ina_oc_stub_373},
    {"_sec_protocol_options_set_verify_block", &ina_oc_stub_374},
    {"_sec_trust_copy_ref", &ina_oc_stub_375},
    {"_UIApplicationDidEnterBackgroundNotification", &ina_oc_slot__UIApplicationDidEnterBackgroundNotification},
    {"_UIApplicationWillEnterForegroundNotification", &ina_oc_slot__UIApplicationWillEnterForegroundNotification},
    {"_UIFontTextStyleBody", &ina_oc_slot__UIFontTextStyleBody},
    {"_UIGraphicsBeginImageContextWithOptions", (void *)ina_oc_noop3},
    {"_UIGraphicsEndImageContext", (void *)ina_oc_noop0},
    {"_UIGraphicsGetImageFromCurrentImageContext", (void *)ina_oc_null0},
    {"__swiftEmptyArrayStorage", ina_oc_data___swiftEmptyArrayStorage},
    {"__swiftEmptyDictionarySingleton", ina_oc_data___swiftEmptyDictionarySingleton},
    {"__swiftEmptySetSingleton", ina_oc_data___swiftEmptySetSingleton},
    {"__swift_stdlib_bridgeErrorToNSError", (void *)ina_oc_identity},
    {"__swift_stdlib_operatingSystemVersion", (void *)ina_oc_os_version},
    {"__swift_stdlib_reportUnimplementedInitializer", (void *)ina_oc_noop3},
    {"__swift_stdlib_strtod_clocale", (void *)ina_oc_strtod_clocale},
    {"__swift_stdlib_strtof_clocale", (void *)ina_oc_strtof_clocale},
    {"__ZTISt12length_error", ina_oc_data___ZTISt12length_error},
    {"__ZTISt12out_of_range", ina_oc_data___ZTISt12out_of_range},
    {"__ZdaPv", &ina_oc_stub_376},
    {"__ZdlPv", &ina_oc_stub_377},
    {"__Znam", &ina_oc_stub_378},
    {"__Znwm", &ina_oc_stub_379},
    {"___isPlatformVersionAtLeast", (void *)ina_oc_one4},
    {"__ZTVN10__cxxabiv117__class_type_infoE", ina_oc_data___ZTVN10__cxxabiv117__class_type_infoE},
    {"__ZTVN10__cxxabiv120__si_class_type_infoE", ina_oc_data___ZTVN10__cxxabiv120__si_class_type_infoE},
    {"__ZTISt9exception", ina_oc_data___ZTISt9exception},
    {"__ZNKSt9exception4whatEv", &ina_oc_stub_380},
    {"__ZTINSt3__119__shared_weak_countE", ina_oc_data___ZTINSt3__119__shared_weak_countE},
    {"__ZTVN10__cxxabiv120__function_type_infoE", ina_oc_data___ZTVN10__cxxabiv120__function_type_infoE},
    {"__ZTVN10__cxxabiv119__pointer_type_infoE", ina_oc_data___ZTVN10__cxxabiv119__pointer_type_infoE},
    {"_OBJC_METACLASS_$__TtCs12_SwiftObject", &ina_def__TtCs12_SwiftObject.meta},
    {"_OBJC_CLASS_$_NSPropertyListSerialization", &ina_def_NSPropertyListSerialization.cls},
    {"_OBJC_CLASS_$_NSBundle", &ina_def_NSBundle.cls},
    {"_OBJC_CLASS_$_NSCharacterSet", &ina_def_NSCharacterSet.cls},
    {"_OBJC_CLASS_$_NSScanner", &ina_def_NSScanner.cls},
    {"_OBJC_CLASS_$_OS_dispatch_queue", &ina_def_OS_dispatch_queue.cls},
    {"_OBJC_CLASS_$_UINotificationFeedbackGenerator", &ina_def_UINotificationFeedbackGenerator.cls},
    {"_OBJC_CLASS_$_NSURLSessionDownloadTask", &ina_def_NSURLSessionDownloadTask.cls},
    {"_OBJC_CLASS_$_UIGraphicsImageRenderer", &ina_def_UIGraphicsImageRenderer.cls},
    {"_OBJC_CLASS_$_NSProcessInfo", &ina_def_NSProcessInfo.cls},
    {"_OBJC_CLASS_$_NSPersistentStoreDescription", &ina_def_NSPersistentStoreDescription.cls},
    {"_OBJC_CLASS_$_NSBatchDeleteRequest", &ina_def_NSBatchDeleteRequest.cls},
    {"_OBJC_CLASS_$_UIImpactFeedbackGenerator", &ina_def_UIImpactFeedbackGenerator.cls},
    {"_OBJC_CLASS_$_NSDate", &ina_def_NSDate.cls},
    {"_OBJC_CLASS_$_NSRegularExpression", &ina_def_NSRegularExpression.cls},
    {"_OBJC_CLASS_$_AVAudioEngine", &ina_def_AVAudioEngine.cls},
    {"_OBJC_CLASS_$_AVAudioSourceNode", &ina_def_AVAudioSourceNode.cls},
    {"_OBJC_CLASS_$_BGContinuedProcessingTaskRequest", &ina_def_BGContinuedProcessingTaskRequest.cls},
    {"_OBJC_CLASS_$_BGContinuedProcessingTask", &ina_def_BGContinuedProcessingTask.cls},
    {"_OBJC_CLASS_$_UIAlertAction", &ina_def_UIAlertAction.cls},
    {"_OBJC_CLASS_$_UIAlertController", &ina_def_UIAlertController.cls},
    {"_OBJC_CLASS_$_NSCache", &ina_def_NSCache.cls},
    {"_OBJC_CLASS_$_UIActivityViewController", &ina_def_UIActivityViewController.cls},
    {"_OBJC_CLASS_$_NSNotificationCenter", &ina_def_NSNotificationCenter.cls},
    {"_OBJC_CLASS_$_UIDevice", &ina_def_UIDevice.cls},
    {"_OBJC_CLASS_$_NSURLCache", &ina_def_NSURLCache.cls},
    {"_OBJC_CLASS_$_NSHTTPCookieStorage", &ina_def_NSHTTPCookieStorage.cls},
    {"_OBJC_CLASS_$_NSByteCountFormatter", &ina_def_NSByteCountFormatter.cls},
    {"_OBJC_CLASS_$_UIPasteboard", &ina_def_UIPasteboard.cls},
    {"_OBJC_CLASS_$_NSDateFormatter", &ina_def_NSDateFormatter.cls},
    {"_OBJC_CLASS_$_UIContextMenuConfiguration", &ina_def_UIContextMenuConfiguration.cls},
    {"_OBJC_CLASS_$_UIMenuElement", &ina_def_UIMenuElement.cls},
    {"_OBJC_CLASS_$_UIMenu", &ina_def_UIMenu.cls},
    {"_OBJC_CLASS_$_UIAction", &ina_def_UIAction.cls},
    {"_OBJC_CLASS_$_UITableView", &ina_def_UITableView.cls},
    {"_OBJC_CLASS_$_UITableViewCell", &ina_def_UITableViewCell.cls},
    {"_OBJC_CLASS_$_UITableViewHeaderFooterView", &ina_def_UITableViewHeaderFooterView.cls},
    {"_OBJC_CLASS_$_UIDocumentPickerViewController", &ina_def_UIDocumentPickerViewController.cls},
    {"_OBJC_CLASS_$_SFSafariViewController", &ina_def_SFSafariViewController.cls},
    {"_OBJC_CLASS_$_NSDateComponentsFormatter", &ina_def_NSDateComponentsFormatter.cls},
    {"_OBJC_CLASS_$_UIActivity", &ina_def_UIActivity.cls},
    {"_OBJC_CLASS_$_UITabBarController", &ina_def_UITabBarController.cls},
    {"_OBJC_CLASS_$_NSProgress", &ina_def_NSProgress.cls},
    {"_OBJC_CLASS_$_UIGraphicsImageRendererFormat", &ina_def_UIGraphicsImageRendererFormat.cls},
    {"_OBJC_CLASS_$_NSDateComponents", &ina_def_NSDateComponents.cls},
    {"_OBJC_CLASS_$_NSCalendar", &ina_def_NSCalendar.cls},
    {"_OBJC_CLASS_$_NSTimeZone", &ina_def_NSTimeZone.cls},
    {"_OBJC_CLASS_$_NSLock", &ina_def_NSLock.cls},
    {"_OBJC_CLASS_$_NSThread", &ina_def_NSThread.cls},
    {"_OBJC_CLASS_$_NSISO8601DateFormatter", &ina_def_NSISO8601DateFormatter.cls},
    {"_OBJC_CLASS_$_OS_dispatch_source", &ina_def_OS_dispatch_source.cls},
    {"_OBJC_CLASS_$_NSRunLoop", &ina_def_NSRunLoop.cls},
    {"_OBJC_CLASS_$_UIActivityIndicatorView", &ina_def_UIActivityIndicatorView.cls},
    {"_OBJC_CLASS_$_NSOperationQueue", &ina_def_NSOperationQueue.cls},
    {"_OBJC_CLASS_$_UITraitCollection", &ina_def_UITraitCollection.cls},
    {"_OBJC_CLASS_$_OS_os_log", &ina_def_OS_os_log.cls},
    {"_OBJC_CLASS_$_CIFilter", &ina_def_CIFilter.cls},
    {"_OBJC_CLASS_$_CIContext", &ina_def_CIContext.cls},
    {"_OBJC_CLASS_$_CIImage", &ina_def_CIImage.cls},
    {"_OBJC_CLASS_$_NSBlockOperation", &ina_def_NSBlockOperation.cls},
    {"_OBJC_CLASS_$_NSOperation", &ina_def_NSOperation.cls},
    {"_OBJC_CLASS_$__TtCs12_SwiftObject", &ina_def__TtCs12_SwiftObject.cls},
    {"_OBJC_METACLASS_$_NSOperation", &ina_def_NSOperation.meta},
    {"_ASN1_INTEGER_free", &ina_oc_stub_381},
    {"_ASN1_INTEGER_new", &ina_oc_stub_382},
    {"_ASN1_INTEGER_set", &ina_oc_stub_383},
    {"_ASN1_TIME_free", &ina_oc_stub_384},
    {"_ASN1_TIME_new", &ina_oc_stub_385},
    {"_ASN1_TIME_set", &ina_oc_stub_386},
    {"_BIO_f_base64", &ina_oc_stub_387},
    {"_BIO_free_all", &ina_oc_stub_388},
    {"_BIO_get_callback_arg", &ina_oc_stub_389},
    {"_BIO_push", &ina_oc_stub_390},
    {"_BIO_read", &ina_oc_stub_391},
    {"_BIO_s_null", &ina_oc_stub_392},
    {"_BIO_set_callback_arg", &ina_oc_stub_393},
    {"_BIO_set_callback_ex", &ina_oc_stub_394},
    {"_BIO_set_flags", &ina_oc_stub_395},
    {"_CC_SHA1", &ina_oc_stub_396},
    {"_CC_SHA256", &ina_oc_stub_397},
    {"_ERR_error_string", &ina_oc_stub_398},
    {"_ERR_error_string_n", &ina_oc_stub_399},
    {"_ERR_get_error", &ina_oc_stub_400},
    {"_EVP_CIPHER_CTX_ctrl", &ina_oc_stub_401},
    {"_EVP_CIPHER_CTX_free", &ina_oc_stub_402},
    {"_EVP_CIPHER_CTX_new", &ina_oc_stub_403},
    {"_EVP_DecryptFinal_ex", &ina_oc_stub_404},
    {"_EVP_DecryptInit_ex", &ina_oc_stub_405},
    {"_EVP_DecryptUpdate", &ina_oc_stub_406},
    {"_EVP_DigestSign", &ina_oc_stub_407},
    {"_EVP_DigestSignInit", &ina_oc_stub_408},
    {"_EVP_EncryptFinal_ex", &ina_oc_stub_409},
    {"_EVP_EncryptInit_ex", &ina_oc_stub_410},
    {"_EVP_EncryptUpdate", &ina_oc_stub_411},
    {"_EVP_KDF_CTX_free", &ina_oc_stub_412},
    {"_EVP_KDF_CTX_new", &ina_oc_stub_413},
    {"_EVP_KDF_derive", &ina_oc_stub_414},
    {"_EVP_KDF_fetch", &ina_oc_stub_415},
    {"_EVP_KDF_free", &ina_oc_stub_416},
    {"_EVP_MD_CTX_free", &ina_oc_stub_417},
    {"_EVP_MD_CTX_new", &ina_oc_stub_418},
    {"_EVP_PKEY_CTX_free", &ina_oc_stub_419},
    {"_EVP_PKEY_CTX_new", &ina_oc_stub_420},
    {"_EVP_PKEY_CTX_new_id", &ina_oc_stub_421},
    {"_EVP_PKEY_Q_keygen", &ina_oc_stub_422},
    {"_EVP_PKEY_derive", &ina_oc_stub_423},
    {"_EVP_PKEY_derive_init", &ina_oc_stub_424},
    {"_EVP_PKEY_derive_set_peer", &ina_oc_stub_425},
    {"_EVP_PKEY_free", &ina_oc_stub_426},
    {"_EVP_PKEY_get_raw_private_key", &ina_oc_stub_427},
    {"_EVP_PKEY_get_raw_public_key", &ina_oc_stub_428},
    {"_EVP_PKEY_keygen", &ina_oc_stub_429},
    {"_EVP_PKEY_keygen_init", &ina_oc_stub_430},
    {"_EVP_PKEY_new_raw_private_key", &ina_oc_stub_431},
    {"_EVP_PKEY_new_raw_public_key", &ina_oc_stub_432},
    {"_EVP_chacha20_poly1305", &ina_oc_stub_433},
    {"_EVP_sha1", &ina_oc_stub_434},
    {"_OPENSSL_init_crypto", &ina_oc_stub_435},
    {"_OPENSSL_init_ssl", &ina_oc_stub_436},
    {"_OSSL_PARAM_construct_end", &ina_oc_stub_437},
    {"_OSSL_PARAM_construct_octet_string", &ina_oc_stub_438},
    {"_OSSL_PARAM_construct_utf8_string", &ina_oc_stub_439},
    {"_PEM_read_bio_PUBKEY", &ina_oc_stub_440},
    {"_PEM_write_bio_PrivateKey", &ina_oc_stub_441},
    {"_PEM_write_bio_X509", &ina_oc_stub_442},
    {"_SSL_CIPHER_get_name", &ina_oc_stub_443},
    {"_SSL_CTX_ctrl", &ina_oc_stub_444},
    {"_SSL_CTX_free", &ina_oc_stub_445},
    {"_SSL_CTX_new", &ina_oc_stub_446},
    {"_SSL_CTX_set_cipher_list", &ina_oc_stub_447},
    {"_SSL_CTX_set_options", &ina_oc_stub_448},
    {"_SSL_CTX_set_psk_client_callback", &ina_oc_stub_449},
    {"_SSL_CTX_set_security_level", &ina_oc_stub_450},
    {"_SSL_CTX_use_PrivateKey", &ina_oc_stub_451},
    {"_SSL_CTX_use_certificate", &ina_oc_stub_452},
    {"_SSL_connect", &ina_oc_stub_453},
    {"_SSL_do_handshake", &ina_oc_stub_454},
    {"_SSL_free", &ina_oc_stub_455},
    {"_SSL_get_current_cipher", &ina_oc_stub_456},
    {"_SSL_get_error", &ina_oc_stub_457},
    {"_SSL_get_ex_data", &ina_oc_stub_458},
    {"_SSL_get_version", &ina_oc_stub_459},
    {"_SSL_new", &ina_oc_stub_460},
    {"_SSL_pending", &ina_oc_stub_461},
    {"_SSL_read", &ina_oc_stub_462},
    {"_SSL_set_bio", &ina_oc_stub_463},
    {"_SSL_set_connect_state", &ina_oc_stub_464},
    {"_SSL_set_ex_data", &ina_oc_stub_465},
    {"_SSL_set_fd", &ina_oc_stub_466},
    {"_SSL_set_shutdown", &ina_oc_stub_467},
    {"_SSL_set_verify", &ina_oc_stub_468},
    {"_SSL_shutdown", &ina_oc_stub_469},
    {"_SSL_write", &ina_oc_stub_470},
    {"_TLS_client_method", &ina_oc_stub_471},
    {"_TLS_method", &ina_oc_stub_472},
    {"_X509V3_EXT_conf_nid", &ina_oc_stub_473},
    {"_X509V3_set_ctx", &ina_oc_stub_474},
    {"_X509_EXTENSION_free", &ina_oc_stub_475},
    {"_X509_add_ext", &ina_oc_stub_476},
    {"_X509_new", &ina_oc_stub_477},
    {"_X509_set1_notAfter", &ina_oc_stub_478},
    {"_X509_set1_notBefore", &ina_oc_stub_479},
    {"_X509_set_pubkey", &ina_oc_stub_480},
    {"_X509_set_serialNumber", &ina_oc_stub_481},
    {"_X509_set_version", &ina_oc_stub_482},
    {"_X509_sign", &ina_oc_stub_483},
    {"__Unwind_DeleteException", &ina_oc_stub_484},
    {"__Unwind_RaiseException", &ina_oc_stub_485},
    {"__ZNKSt3__16locale9use_facetERNS0_2idE", &ina_oc_stub_486},
    {"__ZNKSt3__18ios_base6getlocEv", &ina_oc_stub_487},
    {"__ZNSt3__112__next_primeEm", &ina_oc_stub_488},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE6assignEPKcm", &ina_oc_stub_489},
    {"__ZNSt3__112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEE7replaceEmmPKc", &ina_oc_stub_490},
    {"__ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_491},
    {"__ZNSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_492},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE3putEc", &ina_oc_stub_493},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE5flushEv", &ina_oc_stub_494},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryC1ERS3_", &ina_oc_stub_495},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEE6sentryD1Ev", &ina_oc_stub_496},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_497},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_498},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEED2Ev", &ina_oc_stub_499},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEi", &ina_oc_stub_500},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEj", &ina_oc_stub_501},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEm", &ina_oc_stub_502},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEt", &ina_oc_stub_503},
    {"__ZNSt3__113basic_ostreamIcNS_11char_traitsIcEEElsEy", &ina_oc_stub_504},
    {"__ZNSt3__113random_deviceC1ERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEE", &ina_oc_stub_505},
    {"__ZNSt3__113random_deviceD1Ev", &ina_oc_stub_506},
    {"__ZNSt3__113random_deviceclEv", &ina_oc_stub_507},
    {"__ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_508},
    {"__ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_509},
    {"__ZNSt3__114basic_iostreamIcNS_11char_traitsIcEEED2Ev", &ina_oc_stub_510},
    {"__ZNSt3__115__thread_structC1Ev", &ina_oc_stub_511},
    {"__ZNSt3__115__thread_structD1Ev", &ina_oc_stub_512},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE4syncEv", &ina_oc_stub_513},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5imbueERKNS_6localeE", &ina_oc_stub_514},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE5uflowEv", &ina_oc_stub_515},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6setbufEPcl", &ina_oc_stub_516},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsgetnEPcl", &ina_oc_stub_517},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE6xsputnEPKcl", &ina_oc_stub_518},
    {"__ZNSt3__115basic_streambufIcNS_11char_traitsIcEEE9showmanycEv", &ina_oc_stub_519},
    {"__ZNSt3__118condition_variable10notify_allEv", &ina_oc_stub_520},
    {"__ZNSt3__118condition_variable15__do_timed_waitERNS_11unique_lockINS_5mutexEEENS_6chrono10time_pointINS5_12system_clockENS5_8durationIxNS_5ratioILl1ELl1000000000EEEEEEE", &ina_oc_stub_521},
    {"__ZNSt3__118condition_variableD1Ev", &ina_oc_stub_522},
    {"__ZNSt3__119__thread_local_dataEv", &ina_oc_stub_523},
    {"__ZNSt3__120__throw_system_errorEiPKc", &ina_oc_stub_524},
    {"__ZNSt3__15mutex4lockEv", &ina_oc_stub_525},
    {"__ZNSt3__15mutex6unlockEv", &ina_oc_stub_526},
    {"__ZNSt3__15mutexD1Ev", &ina_oc_stub_527},
    {"__ZNSt3__15stoulERKNS_12basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEEEPmi", &ina_oc_stub_528},
    {"__ZNSt3__16chrono12steady_clock3nowEv", &ina_oc_stub_529},
    {"__ZNSt3__16chrono12system_clock3nowEv", &ina_oc_stub_530},
    {"__ZNSt3__16localeC1Ev", &ina_oc_stub_531},
    {"__ZNSt3__16localeD1Ev", &ina_oc_stub_532},
    {"__ZNSt3__16thread4joinEv", &ina_oc_stub_533},
    {"__ZNSt3__16threadD1Ev", &ina_oc_stub_534},
    {"__ZNSt3__18ios_base33__set_badbit_and_consider_rethrowEv", &ina_oc_stub_535},
    {"__ZNSt3__18ios_base4initEPv", &ina_oc_stub_536},
    {"__ZNSt3__18ios_base5clearEj", &ina_oc_stub_537},
    {"__ZNSt3__19basic_iosIcNS_11char_traitsIcEEED2Ev", &ina_oc_stub_538},
    {"__ZNSt3__19to_stringEi", &ina_oc_stub_539},
    {"__ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_540},
    {"__ZThn16_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_541},
    {"__ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_542},
    {"__ZTv0_n24_NSt3__113basic_istreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_543},
    {"__ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_544},
    {"__ZTv0_n24_NSt3__113basic_ostreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_545},
    {"__ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED0Ev", &ina_oc_stub_546},
    {"__ZTv0_n24_NSt3__114basic_iostreamIcNS_11char_traitsIcEEED1Ev", &ina_oc_stub_547},
    {"___memmove_chk", &ina_oc_stub_548},
    {"___sprintf_chk", &ina_oc_stub_549},
    {"_fileno", &ina_oc_stub_550},
    {"_flock", &ina_oc_stub_551},
    {"_getpagesize", &ina_oc_stub_552},
    {"_getppid", &ina_oc_stub_553},
    {"_gmtime", &ina_oc_stub_554},
    {"_ioctl", &ina_oc_stub_555},
    {"_lchmod", &ina_oc_stub_556},
    {"_lutimes", &ina_oc_stub_557},
    {"_madvise", &ina_oc_stub_558},
    {"_mprotect", &ina_oc_stub_559},
    {"_nanosleep", &ina_oc_stub_560},
    {"_pthread_attr_setdetachstate", &ina_oc_stub_561},
    {"_pthread_sigmask", &ina_oc_stub_562},
    {"_raise", &ina_oc_stub_563},
    {"_recvfrom", &ina_oc_stub_564},
    {"_rmdir", &ina_oc_stub_565},
    {"_sendto", &ina_oc_stub_566},
    {"_setvbuf", &ina_oc_stub_567},
    {"_siglongjmp", &ina_oc_stub_568},
    {"_sigsetjmp", &ina_oc_stub_569},
    {"_stpncpy", &ina_oc_stub_570},
    {"_strcasecmp", &ina_oc_stub_571},
    {"_strrchr", &ina_oc_stub_572},
    {"_strtod", &ina_oc_stub_573},
    {"_umask", &ina_oc_stub_574},
    {"_usleep", &ina_oc_stub_575},
    {"_vasprintf", &ina_oc_stub_576},
    {"_vprintf", &ina_oc_stub_577},
    {"_NSBackgroundColorAttributeName", &ina_oc_slot__NSBackgroundColorAttributeName},
    {"_NSDebugDescriptionErrorKey", &ina_oc_slot__NSDebugDescriptionErrorKey},
    {"_NSDefaultRunLoopMode", &ina_oc_slot__NSDefaultRunLoopMode},
    {"_NSFilePathErrorKey", &ina_oc_slot__NSFilePathErrorKey},
    {"_NSFontAttributeName", &ina_oc_slot__NSFontAttributeName},
    {"_NSForegroundColorAttributeName", &ina_oc_slot__NSForegroundColorAttributeName},
    {"_NSKeyValueChangeNewKey", &ina_oc_slot__NSKeyValueChangeNewKey},
    {"_NSLinkAttributeName", &ina_oc_slot__NSLinkAttributeName},
    {"_NSLocalizedFailureErrorKey", &ina_oc_slot__NSLocalizedFailureErrorKey},
    {"_NSLocalizedFailureReasonErrorKey", &ina_oc_slot__NSLocalizedFailureReasonErrorKey},
    {"_NSLocalizedRecoverySuggestionErrorKey", &ina_oc_slot__NSLocalizedRecoverySuggestionErrorKey},
    {"_NSManagedObjectContextObjectsDidChangeNotification", &ina_oc_slot__NSManagedObjectContextObjectsDidChangeNotification},
    {"_NSManagedObjectContextWillSaveNotification", &ina_oc_slot__NSManagedObjectContextWillSaveNotification},
    {"_NSMultipleUnderlyingErrorsKey", &ina_oc_slot__NSMultipleUnderlyingErrorsKey},
    {"_NSNetServicesErrorCode", &ina_oc_slot__NSNetServicesErrorCode},
    {"_NSOSStatusErrorDomain", &ina_oc_slot__NSOSStatusErrorDomain},
    {"_NSOverwriteMergePolicy", &ina_oc_slot__NSOverwriteMergePolicy},
    {"_NSParagraphStyleAttributeName", &ina_oc_slot__NSParagraphStyleAttributeName},
    {"_NSRefreshedObjectsKey", &ina_oc_slot__NSRefreshedObjectsKey},
    {"_NSRunLoopCommonModes", &ina_oc_slot__NSRunLoopCommonModes},
    {"_NSSQLitePragmasOption", &ina_oc_slot__NSSQLitePragmasOption},
    {"_NSStrikethroughStyleAttributeName", &ina_oc_slot__NSStrikethroughStyleAttributeName},
    {"_NSURLContentModificationDateKey", &ina_oc_slot__NSURLContentModificationDateKey},
    {"_NSURLErrorKey", &ina_oc_slot__NSURLErrorKey},
    {"_NSURLIsRegularFileKey", &ina_oc_slot__NSURLIsRegularFileKey},
    {"_NSURLIsSymbolicLinkKey", &ina_oc_slot__NSURLIsSymbolicLinkKey},
    {"_NSURLNameKey", &ina_oc_slot__NSURLNameKey},
    {"_NSURLVolumeAvailableCapacityForImportantUsageKey", &ina_oc_slot__NSURLVolumeAvailableCapacityForImportantUsageKey},
    {"_NSURLVolumeAvailableCapacityKey", &ina_oc_slot__NSURLVolumeAvailableCapacityKey},
    {"_NSURLVolumeTotalCapacityKey", &ina_oc_slot__NSURLVolumeTotalCapacityKey},
    {"_NSUnderlyingErrorKey", &ina_oc_slot__NSUnderlyingErrorKey},
    {"_NSUpdatedObjectsKey", &ina_oc_slot__NSUpdatedObjectsKey},
    {"_UIAccessibilityAnnouncementNotification", &ina_oc_slot__UIAccessibilityAnnouncementNotification},
    {"_UIAccessibilitySpeechAttributePunctuation", &ina_oc_slot__UIAccessibilitySpeechAttributePunctuation},
    {"_UIAccessibilitySpeechAttributeSpellOut", &ina_oc_slot__UIAccessibilitySpeechAttributeSpellOut},
    {"_UIApplicationDidBecomeActiveNotification", &ina_oc_slot__UIApplicationDidBecomeActiveNotification},
    {"_UICollectionElementKindSectionFooter", &ina_oc_slot__UICollectionElementKindSectionFooter},
    {"_UICollectionElementKindSectionHeader", &ina_oc_slot__UICollectionElementKindSectionHeader},
    {"_UIFontTextStyleCallout", &ina_oc_slot__UIFontTextStyleCallout},
    {"_UIFontTextStyleFootnote", &ina_oc_slot__UIFontTextStyleFootnote},
    {"_UIFontTextStyleHeadline", &ina_oc_slot__UIFontTextStyleHeadline},
    {"_UIFontTextStyleLargeTitle", &ina_oc_slot__UIFontTextStyleLargeTitle},
    {"_UIFontTextStyleSubheadline", &ina_oc_slot__UIFontTextStyleSubheadline},
    {"_UIFontTextStyleTitle1", &ina_oc_slot__UIFontTextStyleTitle1},
    {"_UIFontTextStyleTitle2", &ina_oc_slot__UIFontTextStyleTitle2},
    {"_UIFontTextStyleTitle3", &ina_oc_slot__UIFontTextStyleTitle3},
    {"_UIImagePickerControllerEditedImage", &ina_oc_slot__UIImagePickerControllerEditedImage},
    {"_UISheetPresentationControllerDetentIdentifierLarge", &ina_oc_slot__UISheetPresentationControllerDetentIdentifierLarge},
    {"_UISheetPresentationControllerDetentIdentifierMedium", &ina_oc_slot__UISheetPresentationControllerDetentIdentifierMedium},
    {"_UITextContentTypePassword", &ina_oc_slot__UITextContentTypePassword},
    {"_UITextContentTypeURL", &ina_oc_slot__UITextContentTypeURL},
    {"_UITextContentTypeUsername", &ina_oc_slot__UITextContentTypeUsername},
    {"_UITextFieldTextDidChangeNotification", &ina_oc_slot__UITextFieldTextDidChangeNotification},
    {"_kCACornerCurveContinuous", &ina_oc_slot__kCACornerCurveContinuous},
    {"_kCAMediaTimingFunctionEaseInEaseOut", &ina_oc_slot__kCAMediaTimingFunctionEaseInEaseOut},
    {"_kCFBundleIdentifierKey", &ina_oc_slot__kCFBundleIdentifierKey},
    {"_kCFBundleVersionKey", &ina_oc_slot__kCFBundleVersionKey},
    {"_kCFHTTPVersion1_1", &ina_oc_slot__kCFHTTPVersion1_1},
    {"_kCFStreamPropertySSLContext", &ina_oc_slot__kCFStreamPropertySSLContext},
    {"_kCFStreamPropertySSLPeerTrust", &ina_oc_slot__kCFStreamPropertySSLPeerTrust},
    {"_kCFStreamPropertySocketSecurityLevel", &ina_oc_slot__kCFStreamPropertySocketSecurityLevel},
    {"_kCFStreamSSLPeerName", &ina_oc_slot__kCFStreamSSLPeerName},
    {"_kCFStreamSocketSecurityLevelNegotiatedSSL", &ina_oc_slot__kCFStreamSocketSecurityLevelNegotiatedSSL},
    {"_kCGImagePropertyJFIFDictionary", &ina_oc_slot__kCGImagePropertyJFIFDictionary},
    {"_kCGImagePropertyJFIFIsProgressive", &ina_oc_slot__kCGImagePropertyJFIFIsProgressive},
    {"_NSFoundationVersionNumber", &ina_oc_num__NSFoundationVersionNumber},
    {"_UIAccessibilityTraitButton", &ina_oc_num__UIAccessibilityTraitButton},
    {"_UIAccessibilityTraitHeader", &ina_oc_num__UIAccessibilityTraitHeader},
    {"_UIAccessibilityTraitNotEnabled", &ina_oc_num__UIAccessibilityTraitNotEnabled},
    {"_UIAccessibilityTraitUpdatesFrequently", &ina_oc_num__UIAccessibilityTraitUpdatesFrequently},
    {"_UIBackgroundTaskInvalid", &ina_oc_num__UIBackgroundTaskInvalid},
    {"_UIFontWeightBold", &ina_oc_num__UIFontWeightBold},
    {"_UIFontWeightMedium", &ina_oc_num__UIFontWeightMedium},
    {"_UIFontWeightRegular", &ina_oc_num__UIFontWeightRegular},
    {"_UIFontWeightSemibold", &ina_oc_num__UIFontWeightSemibold},
    {"_UITableViewAutomaticDimension", &ina_oc_num__UITableViewAutomaticDimension},
    {"_UIViewNoIntrinsicMetric", &ina_oc_num__UIViewNoIntrinsicMetric},
    {"_kCFAbsoluteTimeIntervalSince1970", &ina_oc_num__kCFAbsoluteTimeIntervalSince1970},
    {"_swift_isaMask", &ina_oc_num__swift_isaMask},
    {"_NSDirectionalEdgeInsetsZero", ina_oc_zero__NSDirectionalEdgeInsetsZero},
    {"_UIEdgeInsetsZero", ina_oc_zero__UIEdgeInsetsZero},
    {"_UILayoutFittingCompressedSize", ina_oc_zero__UILayoutFittingCompressedSize},
    {"__ZNSt3__14coutE", ina_oc_data___ZNSt3__14coutE},
    {"__ZNSt3__15ctypeIcE2idE", ina_oc_data___ZNSt3__15ctypeIcE2idE},
    {"__ZTINSt3__113basic_istreamIcNS_11char_traitsIcEEEE", ina_oc_data___ZTINSt3__113basic_istreamIcNS_11char_traitsIcEEEE},
    {"__ZTINSt3__113basic_ostreamIcNS_11char_traitsIcEEEE", ina_oc_data___ZTINSt3__113basic_ostreamIcNS_11char_traitsIcEEEE},
    {"__ZTINSt3__114basic_iostreamIcNS_11char_traitsIcEEEE", ina_oc_data___ZTINSt3__114basic_iostreamIcNS_11char_traitsIcEEEE},
    {"__ZTINSt3__115basic_streambufIcNS_11char_traitsIcEEEE", ina_oc_data___ZTINSt3__115basic_streambufIcNS_11char_traitsIcEEEE},
    {"__ZTVNSt3__115basic_streambufIcNS_11char_traitsIcEEEE", ina_oc_data___ZTVNSt3__115basic_streambufIcNS_11char_traitsIcEEEE},
    {"_CACurrentMediaTime", (void *)ina_ss_media_time},
    {"_CCKeyDerivationPBKDF", (void *)ina_ss_cc_pbkdf},
    {"_CFErrorCopyUserInfo", (void *)ina_ss_cf_error_userinfo},
    {"_CFErrorGetCode", (void *)ina_ss_cf_error_code},
    {"_CFErrorGetDomain", (void *)ina_ss_cf_error_domain},
    {"_CFHTTPMessageAppendBytes", (void *)ina_ss_http_append},
    {"_CFHTTPMessageCopyAllHeaderFields", (void *)ina_ss_http_copy_headers},
    {"_CFHTTPMessageCopyRequestMethod", (void *)ina_ss_http_copy_method},
    {"_CFHTTPMessageCopySerializedMessage", (void *)ina_ss_http_serialize},
    {"_CFHTTPMessageCreateEmpty", (void *)ina_ss_http_create_empty},
    {"_CFHTTPMessageCreateRequest", (void *)ina_ss_http_create_request},
    {"_CFHTTPMessageCreateResponse", (void *)ina_ss_http_create_response},
    {"_CFHTTPMessageGetResponseStatusCode", (void *)ina_ss_http_status},
    {"_CFHTTPMessageIsHeaderComplete", (void *)ina_ss_http_header_complete},
    {"_CFHTTPMessageSetBody", (void *)ina_ss_http_set_body},
    {"_CFHTTPMessageSetHeaderFieldValue", (void *)ina_ss_http_set_header},
    {"_CFNotificationCenterAddObserver", (void *)ina_ss_notif_noop},
    {"_CFNotificationCenterGetDarwinNotifyCenter", (void *)ina_ss_darwin_center},
    {"_CFNotificationCenterPostNotification", (void *)ina_ss_notif_noop},
    {"_CFNotificationCenterRemoveObserver", (void *)ina_ss_notif_noop},
    {"_CFReadStreamSetDispatchQueue", (void *)ina_oc_noop2},
    {"_CFReadStreamSetProperty", (void *)ina_ss_stream_set_property},
    {"_CFStreamCreatePairWithSocketToHost", (void *)ina_ss_stream_pair_null},
    {"_CFStringConvertEncodingToNSStringEncoding", (void *)ina_ss_cf_encoding},
    {"_CFWriteStreamCopyProperty", (void *)ina_ss_null2},
    {"_CFWriteStreamSetDispatchQueue", (void *)ina_oc_noop2},
    {"_CFWriteStreamSetProperty", (void *)ina_ss_stream_set_property},
    {"_CGAffineTransformMakeScale", (void *)ina_ss_affine_make_scale},
    {"_CGAffineTransformRotate", (void *)ina_ss_affine_rotate},
    {"_CGAffineTransformScale", (void *)ina_ss_affine_scale},
    {"_CGAffineTransformTranslate", (void *)ina_ss_affine_translate},
    {"_CGBitmapContextGetBytesPerRow", (void *)ina_oc_zero1},
    {"_CGBitmapContextGetData", (void *)ina_oc_null1},
    {"_CGBitmapContextGetHeight", (void *)ina_oc_zero1},
    {"_CGBitmapContextGetWidth", (void *)ina_oc_zero1},
    {"_CGContextConcatCTM", (void *)ina_oc_noop2},
    {"_CGContextSetShadowWithColor", (void *)ina_ss_noop4},
    {"_CGImageSourceCreateIncremental", (void *)ina_ss_dummy_create},
    {"_CGImageSourceUpdateData", (void *)ina_oc_noop3},
    {"_NSHomeDirectory", (void *)ina_ss_home_dir},
    {"_NSSetUncaughtExceptionHandler", (void *)ina_ss_set_uncaught},
    {"_NSTemporaryDirectory", (void *)ina_ss_tmp_dir},
    {"_SSLGetPeerDomainName", (void *)ina_ss_ssl_peer_name},
    {"_SSLGetPeerDomainNameLength", (void *)ina_oc_zero1},
    {"_UIAccessibilityPostNotification", (void *)ina_oc_noop2},
    {"__NSGetExecutablePath", (void *)ina_ss_get_executable_path},
    {"___maskrune", (void *)ina_ss_maskrune},
    {"_compression_stream_destroy", (void *)ina_oc_zero1},
    {"_compression_stream_init", (void *)ina_ss_compression_error},
    {"_compression_stream_process", (void *)ina_ss_compression_error},
    {"_funopen", (void *)ina_ss_funopen_null},
    {"_getprogname", (void *)ina_ss_getprogname},
    {"_protocol_getMethodDescription", (void *)ina_ss_protocol_method_desc},
    {"_swift_asyncLet_begin", (void *)ina_ss_identity_variadic},
    {"_swift_asyncLet_finish", (void *)ina_oc_noop1},
    {"_swift_asyncLet_get", (void *)ina_ss_identity_variadic},
    {"_swift_asyncLet_get_throwing", (void *)ina_ss_identity_variadic},
    {"_swift_continuation_resume", (void *)ina_ss_continuation_resume},
    {"_swift_dynamicCastUnknownClass", (void *)ina_oc_identity},
    {"_swift_dynamicCastUnknownClassUnconditional", (void *)ina_oc_identity},
    {"_swift_readAtKeyPath", (void *)ina_oc_noop3},
    {"_swift_task_isCancelled", (void *)ina_oc_zero0},
    {"_sysctl", (void *)ina_ss_sysctl_enosys},
    {"_vImageBoxConvolve_ARGB8888", (void *)ina_ss_vimage_noop},
    {"_CFErrorCreate", (void *)ina_ss_cf_error_create},
    {NULL, NULL},
};
const int ina_objc_c_symbol_count =
    (int)(sizeof(ina_objc_c_symbols) / sizeof(ina_objc_c_symbols[0])) - 1;

