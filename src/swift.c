/* Clean-room Swift runtime subset: reference counting and object
   allocation entry points Swift guests import. Full Swift metadata,
   protocol conformances and the standard library are later work;
   this subset is honest about that in docs/FRAMEWORKS.md.
   No Apple code. */
#include "ina_internal.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static void *ina_swift_retain(void *obj) {
    if (obj) ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
static int ina_swift_has_header(void *obj) {
    return obj && !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 &&
           (uintptr_t)obj < ((uintptr_t)1 << 48) &&
           ((long *)obj)[-1] == 0x696e614f626a21L;
}
static void ina_swift_release(void *obj) {
    if (!ina_swift_has_header(obj)) return;
    long n = ina_refcount(obj) - 1;
    ina_set_refcount(obj, n);
    if (n <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(((char *)obj) - 16);
    }
}
static void *ina_swift_alloc_object(void *metadata, unsigned long size,
                                    unsigned long align_mask) {
    (void)align_mask;
    if (size < sizeof(void *)) size = sizeof(void *);
    /* same refcount header convention as ObjC objects */
    long *header = calloc(1, 16 + size);
    if (!header) return NULL;
    header[0] = 1;
    header[1] = 0x696e614f626a21L;
    void **obj = (void **)(header + 2);
    obj[0] = metadata;
    return obj;
}
static void ina_swift_dealloc_object(void *obj, unsigned long size,
                                     unsigned long align_mask) {
    (void)size; (void)align_mask;
    if (ina_swift_has_header(obj)) free(((char *)obj) - 16);
}
static int ina_swift_is_uniquely_referenced(void **ref) {
    return ref && *ref && ina_refcount(*ref) == 1;
}
static void *ina_swift_bridge_object_retain(void *obj) {
    return ina_swift_retain(obj);
}
static void ina_swift_bridge_object_release(void *obj) { ina_swift_release(obj); }
static void *ina_swift_unknown_object_retain(void *obj) {
    return ina_swift_retain(obj);
}
static void ina_swift_unknown_object_release(void *obj) { ina_swift_release(obj); }
static void ina_swift_once(long *predicate, void (*fn)(void *), void *ctx) {
    if (predicate && *predicate == 0) {
        if (fn) fn(ctx);
        *predicate = ~0L;
    }
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_swift_symbols[] = {
    {"_swift_retain", (void *)ina_swift_retain},
    {"_swift_release", (void *)ina_swift_release},
    {"_swift_allocObject", (void *)ina_swift_alloc_object},
    {"_swift_deallocObject", (void *)ina_swift_dealloc_object},
    {"_swift_isUniquelyReferenced", (void *)ina_swift_is_uniquely_referenced},
    {"_swift_bridgeObjectRetain", (void *)ina_swift_bridge_object_retain},
    {"_swift_bridgeObjectRelease", (void *)ina_swift_bridge_object_release},
    {"_swift_unknownObjectRetain", (void *)ina_swift_unknown_object_retain},
    {"_swift_unknownObjectRelease", (void *)ina_swift_unknown_object_release},
    {"_swift_once", (void *)ina_swift_once},
    {NULL, NULL},
};
const int ina_swift_symbol_count =
    (int)(sizeof(ina_swift_symbols) / sizeof(ina_swift_symbols[0])) - 1;
