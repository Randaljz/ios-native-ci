/* Clean-room stub runtime: our own implementations of a libSystem subset
   plus the symbol registry that binds guest imports to host code
   (ObjC runtime, Foundation, CoreGraphics). No Apple code. */
#define _GNU_SOURCE
#include "runtime.h"
#include "ina_internal.h"
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <dlfcn.h>

static long ina_write(int fd, const void *buf, size_t n) { return (long)write(fd, buf, n); }
static long ina_read(int fd, void *buf, size_t n) { return (long)read(fd, buf, n); }
static void ina_exit(int code) { _exit(code); }
static const char *ina_model(void) { return "iPhone19,7"; }
static const char *ina_device_name(void) { return "iPhone 18 Pro Max"; }
static const char *ina_os_version(void) { return "27.2.1"; }
static const char *ina_foundation_version(void) { return "INA-Foundation 0.2 (clean-room)"; }
static void ina_log(const char *s) {
    if (!s) s = "(null)";
    write(2, "[ina] ", 6); write(2, s, strlen(s)); write(2, "\n", 1);
}
static int ina_puts(const char *s) {
    if (!s) s = "(null)";
    write(1, s, strlen(s)); write(1, "\n", 1); return 0;
}
static void ina_stub_binder(void) { _exit(70); }
static void ina_abort(void) { _exit(134); }
static long ina_time(long *t) { long v = (long)time(NULL); if (t) *t = v; return v; }
static unsigned ina_sleep(unsigned s) { return sleep(s); }
static int ina_getpid(void) { return (int)getpid(); }

/* Thread-local storage: guest __thread variables use Mach-O TLV
   descriptors {thunk, key, offset}; thunk binds to __tlv_bootstrap.
   Loader registers the __thread_data template; each host thread gets
   its own copy on first touch. */
static const void *tls_template;
static size_t tls_template_size;
static __thread char *tls_block;

void ina_tls_register(const void *template_data, size_t size) {
    tls_template = template_data;
    tls_template_size = size;
}
struct InaTlvDescriptor { void *thunk; unsigned long key; unsigned long offset; };
static void *ina_tlv_bootstrap(struct InaTlvDescriptor *desc) {
    if (!tls_block) {
        size_t size = tls_template_size ? tls_template_size : 4096;
        tls_block = calloc(1, size + 4096);
        if (tls_template && tls_template_size)
            memcpy(tls_block, tls_template, tls_template_size);
    }
    return tls_block + desc->offset;
}


/* Allocator guard: Android Scudo aborts the whole process on free()
   of an invalid/double-freed chunk (phone + emulator rc134 in
   Feather App init), while glibc CI tolerates it. Interpose the
   allocator for this loader process: track every chunk handed out
   (guest _malloc binds here too) and only pass tracked pointers to
   the real free(); anything else (runtime-owned, fake-metadata,
   offset, double free) is logged and leaked instead of aborting. */
#define INA_ALLOC_SLOTS 262144
static void *ina_alloc_set[INA_ALLOC_SLOTS];
static volatile int ina_alloc_lock;
static int ina_invalid_frees;
static void ina_alloc_lock_acquire(void) {
    while (__sync_lock_test_and_set(&ina_alloc_lock, 1)) { }
}
static void ina_alloc_lock_release(void) { __sync_lock_release(&ina_alloc_lock); }
static size_t ina_alloc_hash(void *ptr) {
    uintptr_t x = (uintptr_t)ptr >> 4;
    x ^= x >> 16; x *= 0x9e3779b97f4a7c15ULL; x ^= x >> 29;
    return (size_t)(x & (INA_ALLOC_SLOTS - 1));
}
static void ina_alloc_track(void *ptr) {
    if (!ptr) return;
    ina_alloc_lock_acquire();
    size_t i = ina_alloc_hash(ptr);
    for (size_t n = 0; n < INA_ALLOC_SLOTS; n++) {
        size_t j = (i + n) & (INA_ALLOC_SLOTS - 1);
        if (!ina_alloc_set[j] || ina_alloc_set[j] == (void *)(uintptr_t)1 ||
            ina_alloc_set[j] == ptr) { ina_alloc_set[j] = ptr; break; }
    }
    ina_alloc_lock_release();
}
static int ina_alloc_untrack(void *ptr) {
    int found = 0;
    ina_alloc_lock_acquire();
    size_t i = ina_alloc_hash(ptr);
    for (size_t n = 0; n < INA_ALLOC_SLOTS; n++) {
        size_t j = (i + n) & (INA_ALLOC_SLOTS - 1);
        if (ina_alloc_set[j] == ptr) { ina_alloc_set[j] = (void *)(uintptr_t)1; found = 1; break; }
        if (!ina_alloc_set[j]) break;
    }
    ina_alloc_lock_release();
    return found;
}
typedef void *(*ina_malloc_fn)(size_t);
typedef void *(*ina_calloc_fn)(size_t, size_t);
typedef void *(*ina_realloc_fn)(void *, size_t);
typedef void (*ina_free_fn)(void *);
static ina_malloc_fn ina_real_malloc;
static ina_calloc_fn ina_real_calloc;
static ina_realloc_fn ina_real_realloc;
static ina_free_fn ina_real_free;
static volatile int ina_resolving;
static char ina_bootstrap[65536];
static size_t ina_bootstrap_used;
static void *ina_bootstrap_alloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (ina_bootstrap_used + n > sizeof ina_bootstrap) return NULL;
    void *p = ina_bootstrap + ina_bootstrap_used;
    ina_bootstrap_used += n;
    return p;
}
static void ina_resolve_allocator(void) {
    if (ina_real_malloc || ina_resolving) return;
    ina_resolving = 1;
    ina_real_malloc = (ina_malloc_fn)dlsym(RTLD_NEXT, "malloc");
    ina_real_calloc = (ina_calloc_fn)dlsym(RTLD_NEXT, "calloc");
    ina_real_realloc = (ina_realloc_fn)dlsym(RTLD_NEXT, "realloc");
    ina_real_free = (ina_free_fn)dlsym(RTLD_NEXT, "free");
    ina_resolving = 0;
}
void *malloc(size_t n) {
    ina_resolve_allocator();
    if (!ina_real_malloc) return ina_bootstrap_alloc(n);
    void *p = ina_real_malloc(n);
    ina_alloc_track(p);
    return p;
}
void *calloc(size_t a, size_t b) {
    ina_resolve_allocator();
    if (!ina_real_calloc) {
        void *p = ina_bootstrap_alloc(a * b);
        if (p) memset(p, 0, a * b);
        return p;
    }
    void *p = ina_real_calloc(a, b);
    ina_alloc_track(p);
    return p;
}
void free(void *ptr) {
    if (!ptr) return;
    if ((char *)ptr >= ina_bootstrap &&
        (char *)ptr < ina_bootstrap + sizeof ina_bootstrap) return;
    ina_resolve_allocator();
    if (!ina_real_free) return;
    if (ina_alloc_untrack(ptr)) { ina_real_free(ptr); return; }
    if (ina_invalid_frees < 20) {
        ina_invalid_frees++;
        fprintf(stderr, "[ina] free of untracked %p from %p ignored (Scudo guard)\n",
                ptr, __builtin_return_address(0));
    }
}
void *realloc(void *ptr, size_t n) {
    if (!ptr) return malloc(n);
    if (n == 0) { free(ptr); return NULL; }
    ina_resolve_allocator();
    if (!ina_real_realloc) return NULL;
    if (ina_alloc_untrack(ptr)) {
        void *p = ina_real_realloc(ptr, n);
        ina_alloc_track(p ? p : ptr);
        return p;
    }
    if (ina_invalid_frees < 20) {
        ina_invalid_frees++;
        fprintf(stderr, "[ina] realloc of untracked %p size %zu from %p (Scudo guard)\n",
                ptr, n, __builtin_return_address(0));
    }
    void *p = malloc(n);
    if (p) memcpy(p, ptr, n);
    return p;
}
char *strdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}
char *strndup(const char *s, size_t n) {
    size_t len = 0;
    while (len < n && s[len]) len++;
    char *p = malloc(len + 1);
    if (p) { memcpy(p, s, len); p[len] = 0; }
    return p;
}
int posix_memalign(void **out, size_t align, size_t n) {
    (void)align;
    *out = malloc(n);
    return *out ? 0 : 12;
}
void *aligned_alloc(size_t align, size_t n) { (void)align; return malloc(n); }
void *memalign(size_t align, size_t n) { (void)align; return malloc(n); }
void *valloc(size_t n) { return malloc(n); }

struct sym { const char *name; void *fn; };
static const struct sym table[] = {
    {"_write", (void *)ina_write}, {"_read", (void *)ina_read},
    {"_exit", (void *)ina_exit}, {"__exit", (void *)ina_exit},
    {"_abort", (void *)ina_abort},
    {"_malloc", (void *)malloc}, {"_calloc", (void *)calloc},
    {"_realloc", (void *)realloc}, {"_free", (void *)free},
    {"_memcpy", (void *)memcpy}, {"_memmove", (void *)memmove},
    {"_memset", (void *)memset}, {"_memcmp", (void *)memcmp},
    {"_strlen", (void *)strlen}, {"_strcmp", (void *)strcmp},
    {"_strncmp", (void *)strncmp}, {"_strcpy", (void *)strcpy},
    {"_strncpy", (void *)strncpy}, {"_strcat", (void *)strcat},
    {"_strchr", (void *)strchr}, {"_strstr", (void *)strstr},
    {"_strdup", (void *)strdup}, {"_atoi", (void *)atoi},
    {"_atol", (void *)atol}, {"_atof", (void *)atof},
    {"_abs", (void *)abs}, {"_labs", (void *)labs},
    {"_puts", (void *)ina_puts},
    {"_printf", (void *)printf}, {"_snprintf", (void *)snprintf},
    {"_sprintf", (void *)sprintf}, {"_fprintf", (void *)fprintf},
    {"_time", (void *)ina_time}, {"_sleep", (void *)ina_sleep},
    {"_getpid", (void *)ina_getpid},
    {"_sin", (void *)sin}, {"_cos", (void *)cos}, {"_tan", (void *)tan},
    {"_sqrt", (void *)sqrt}, {"_pow", (void *)pow}, {"_exp", (void *)exp},
    {"_log", (void *)log}, {"_floor", (void *)floor}, {"_ceil", (void *)ceil},
    {"_fabs", (void *)fabs}, {"_fmod", (void *)fmod},
    {"_ina_model", (void *)ina_model},
    {"_ina_device_name", (void *)ina_device_name},
    {"_ina_os_version", (void *)ina_os_version},
    {"_ina_foundation_version", (void *)ina_foundation_version},
    {"_ina_log", (void *)ina_log},
    {"dyld_stub_binder", (void *)ina_stub_binder},
    {"__tlv_bootstrap", (void *)ina_tlv_bootstrap},
    {NULL, NULL},
};

struct InaSym { const char *name; void *addr; };
extern const struct InaSym ina_objc_symbols[];
extern const int ina_objc_symbol_count;
extern const struct InaSym ina_foundation_symbols[];
extern const int ina_foundation_symbol_count;
extern const struct InaSym ina_cg_symbols[];
extern const int ina_cg_symbol_count;
extern const struct InaSym ina_dispatch_symbols[];
extern const int ina_dispatch_symbol_count;
extern const struct InaSym ina_cf_symbols[];
extern const int ina_cf_symbol_count;
extern const struct InaSym ina_swift_symbols[];
extern const int ina_swift_symbol_count;
extern const struct InaSym ina_render_symbols[];
extern const int ina_render_symbol_count;
extern const struct InaSym ina_quartz_symbols[];
extern const int ina_quartz_symbol_count;
extern const struct InaSym ina_coretext_symbols[];
extern const int ina_coretext_symbol_count;
extern const struct InaSym ina_uikit_symbols[];
extern const int ina_uikit_symbol_count;
extern const struct InaSym ina_network_symbols[];
extern const int ina_network_symbol_count;
extern const struct InaSym ina_imageio_symbols[];
extern const int ina_imageio_symbol_count;
extern const struct InaSym ina_security_symbols[];
extern const int ina_security_symbol_count;
extern const struct InaSym ina_avphotos_symbols[];
extern const int ina_avphotos_symbol_count;
extern const struct InaSym ina_locmap_symbols[];
extern const int ina_locmap_symbol_count;
extern const struct InaSym ina_dataweb_symbols[];
extern const int ina_dataweb_symbol_count;
extern const struct InaSym ina_metal_motion_symbols[];
extern const int ina_metal_motion_symbol_count;
extern const struct InaSym ina_notify_bg_symbols[];
extern const int ina_notify_bg_symbol_count;
extern const struct InaSym ina_swiftui_combine_symbols[];
extern const int ina_swiftui_combine_symbol_count;
extern const struct InaSym ina_coreml_vision_symbols[];
extern const int ina_coreml_vision_symbol_count;
extern const struct InaSym ina_ar_bluetooth_symbols[];
extern const int ina_ar_bluetooth_symbol_count;
extern const struct InaSym ina_health_store_symbols[];
extern const int ina_health_store_symbol_count;
extern const struct InaSym ina_game_pencil_symbols[];
extern const int ina_game_pencil_symbol_count;
extern const struct InaSym ina_swift_stdlib_symbols[];
extern const int ina_swift_stdlib_symbol_count;
extern const struct InaSym ina_swift_foundation_symbols[];
extern const int ina_swift_foundation_symbol_count;
extern const struct InaSym ina_swift_foundation_common_symbols[];
extern const int ina_swift_foundation_common_symbol_count;
extern const struct InaSym ina_swift_swiftui_symbols[];
extern const int ina_swift_swiftui_symbol_count;
extern const struct InaSym ina_swiftui_scene_symbols[];
extern const int ina_swiftui_scene_symbol_count;
extern const struct InaSym ina_swiftui_common_symbols[];
extern const int ina_swiftui_common_symbol_count;
extern const struct InaSym ina_swift_combine_net_symbols[];
extern const int ina_swift_combine_net_symbol_count;
extern const struct InaSym ina_objc_c_symbols[];
extern const int ina_objc_c_symbol_count;
extern const struct InaSym ina_catalog_c_objc_symbols[];
extern const int ina_catalog_c_objc_symbol_count;
extern void *ina_sym_objc_msgSend;
extern void *ina_sym_objc_msgSendSuper;
extern void *ina_sym_objc_msgSendSuper2;

static void *lookup_in(const struct InaSym *syms, int count, const char *name) {
    for (int i = 0; i < count; i++)
        if (!strcmp(syms[i].name, name)) return syms[i].addr;
    return NULL;
}

void *ina_lookup_symbol(const char *name) {
    if (!strcmp(name, "_objc_msgSend")) return ina_sym_objc_msgSend;
    if (!strcmp(name, "_objc_msgSendSuper")) return ina_sym_objc_msgSendSuper;
    if (!strcmp(name, "_objc_msgSendSuper2")) return ina_sym_objc_msgSendSuper2;
    for (int i = 0; table[i].name; i++)
        if (!strcmp(table[i].name, name)) return table[i].fn;
    void *addr;
    if ((addr = lookup_in(ina_objc_symbols, ina_objc_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_foundation_symbols, ina_foundation_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_cg_symbols, ina_cg_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_dispatch_symbols, ina_dispatch_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_cf_symbols, ina_cf_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_symbols, ina_swift_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_render_symbols, ina_render_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_quartz_symbols, ina_quartz_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_coretext_symbols, ina_coretext_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_uikit_symbols, ina_uikit_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_network_symbols, ina_network_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_imageio_symbols, ina_imageio_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_security_symbols, ina_security_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_avphotos_symbols, ina_avphotos_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_locmap_symbols, ina_locmap_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_dataweb_symbols, ina_dataweb_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_metal_motion_symbols, ina_metal_motion_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_notify_bg_symbols, ina_notify_bg_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swiftui_combine_symbols, ina_swiftui_combine_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_coreml_vision_symbols, ina_coreml_vision_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_ar_bluetooth_symbols, ina_ar_bluetooth_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_health_store_symbols, ina_health_store_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_game_pencil_symbols, ina_game_pencil_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_stdlib_symbols, ina_swift_stdlib_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_foundation_symbols, ina_swift_foundation_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_foundation_common_symbols, ina_swift_foundation_common_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swiftui_scene_symbols, ina_swiftui_scene_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_swiftui_symbols, ina_swift_swiftui_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swiftui_common_symbols, ina_swiftui_common_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_swift_combine_net_symbols, ina_swift_combine_net_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_objc_c_symbols, ina_objc_c_symbol_count, name))) return addr;
    if ((addr = lookup_in(ina_catalog_c_objc_symbols, ina_catalog_c_objc_symbol_count, name))) return addr;
    return NULL;
}
