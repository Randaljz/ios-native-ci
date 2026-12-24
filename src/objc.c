/* Clean-room Objective-C runtime core: class registry, selector dispatch
   (objc_msgSend), allocation and reference counting.
 *
 * Guest classes arrive as standard ObjC metadata sections in the Mach-O
 * (classlist + class_ro_t + relative method lists); host classes
 * (NSObject, Foundation, ...) are registered by our own code with the
 * same in-memory layout, so one dispatch path serves both.
 * No Apple code, headers, or binaries. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---------- allocation / refcount ---------- */
struct InaObjHeader { long refcount; long magic; };
#define INA_OBJ_MAGIC 0x696e614f626a21L

void *ina_alloc_object(InaClass *cls) {
    uint32_t size = ina_instance_size(cls);
    if (size < sizeof(void *)) size = sizeof(void *);
    struct InaObjHeader *h = calloc(1, sizeof(*h) + size);
    if (!h) return NULL;
    h->refcount = 1;
    h->magic = INA_OBJ_MAGIC;
    void **obj = (void **)(h + 1);
    obj[0] = cls;
    return obj;
}
static struct InaObjHeader *header_of(void *obj) {
    /* Guest may pass small/tagged values (enum tags, bridged ints);
       never dereference them looking for our header. */
    if (!obj || ((uintptr_t)obj & 7) || (uintptr_t)obj < 0x10000 ||
        (uintptr_t)obj >= (uintptr_t)1 << 48) return NULL;
    struct InaObjHeader *h = ((struct InaObjHeader *)obj) - 1;
    return h->magic == INA_OBJ_MAGIC ? h : NULL;
}
long ina_refcount(void *obj) {
    struct InaObjHeader *h = header_of(obj);
    return h ? h->refcount : 1;
}
void ina_set_refcount(void *obj, long n) {
    struct InaObjHeader *h = header_of(obj);
    if (h) h->refcount = n;
}

/* ---------- class registry ---------- */
#define MAX_CLASSES 4096 /* catalog lane adds ~200 host classes */
static InaClass *registry[MAX_CLASSES];
static int registry_count;
static InaHostClassDef *host_defs[MAX_CLASSES];
static int host_def_count;

static const InaClassRO *ro_of(InaClass *cls) {
    if (!cls) return NULL;
    uintptr_t data = (uintptr_t)cls->data;
    data &= ~(uintptr_t)7; /* low bits carry flags in the real ABI */
    return (const InaClassRO *)data;
}
const char *ina_class_name(InaClass *cls) {
    const InaClassRO *ro = ro_of(cls);
    return ro && ro->name ? ro->name : "(unknown)";
}
uint32_t ina_instance_size(InaClass *cls) {
    const InaClassRO *ro = ro_of(cls);
    return ro ? ro->instance_size : (uint32_t)sizeof(void *);
}
static void register_class(InaClass *cls) {
    if (!cls) return;
    for (int i = 0; i < registry_count; i++)
        if (registry[i] == cls) return;
    if (registry_count < MAX_CLASSES) registry[registry_count++] = cls;
}
InaClass *ina_class_named(const char *name) {
    for (int i = 0; i < registry_count; i++)
        if (!strcmp(ina_class_name(registry[i]), name)) return registry[i];
    return NULL;
}
void ina_objc_register_image(void **classlist, size_t count) {
    for (size_t i = 0; i < count; i++) register_class((InaClass *)classlist[i]);
}

void ina_register_host_class(InaHostClassDef *def) {
    if (host_def_count < MAX_CLASSES) host_defs[host_def_count++] = def;
}

/* NSObject is defined below; host classes are wired up in ina_runtime_init
   once every translation unit has registered its definitions. */
extern InaHostClassDef ina_def_NSObject;

static int runtime_ready;
void ina_runtime_init(void) {
    if (runtime_ready) return;
    runtime_ready = 1;
    /* pass 1: fill RO structs */
    for (int i = 0; i < host_def_count; i++) {
        InaHostClassDef *d = host_defs[i];
        d->ro.flags = INA_RO_HOST;
        d->ro.instance_start = (uint32_t)sizeof(void *);
        d->ro.instance_size = d->instance_size;
        d->ro.name = d->name;
        d->ro.base_methods = &d->methods;
        d->meta_ro.flags = INA_RO_HOST | INA_RO_META;
        d->meta_ro.instance_start = 40;
        d->meta_ro.instance_size = 40;
        d->meta_ro.name = d->name;
        d->meta_ro.base_methods = &d->class_methods;
        d->cls.data = &d->ro;
        d->meta.data = &d->meta_ro;
        d->cls.isa = &d->meta;
        register_class(&d->cls);
    }
    /* root metaclass first, so subclasses can copy its isa */
    ina_def_NSObject.meta.isa = &ina_def_NSObject.meta;
    ina_def_NSObject.meta.superclass = &ina_def_NSObject.cls;
    ina_def_NSObject.cls.superclass = NULL;
    /* pass 2: superclass links */
    for (int i = 0; i < host_def_count; i++) {
        InaHostClassDef *d = host_defs[i];
        if (!d->super_name) {
            d->cls.superclass = NULL;
            d->meta.isa = &d->meta;
            d->meta.superclass = &d->cls;
        } else {
            InaClass *super = ina_class_named(d->super_name);
            d->cls.superclass = super;
            d->meta.superclass = super ? super->isa : NULL;
            d->meta.isa = ina_def_NSObject.meta.isa;
        }
    }
    extern void ina_cc_runtime_ready(void) __attribute__((weak));
    if (ina_cc_runtime_ready) ina_cc_runtime_ready();
}

/* Wire + register one host class after ina_runtime_init (dynamic classes
   from objc_allocateClassPair). */
void ina_register_host_class_late(InaHostClassDef *def) {
    if (!def) return;
    def->ro.flags = INA_RO_HOST;
    def->ro.instance_start = (uint32_t)sizeof(void *);
    def->ro.instance_size = def->instance_size;
    def->ro.name = def->name;
    def->ro.base_methods = &def->methods;
    def->meta_ro.flags = INA_RO_HOST | INA_RO_META;
    def->meta_ro.instance_start = 40;
    def->meta_ro.instance_size = 40;
    def->meta_ro.name = def->name;
    def->meta_ro.base_methods = &def->class_methods;
    def->cls.data = &def->ro;
    def->meta.data = &def->meta_ro;
    def->cls.isa = &def->meta;
    InaClass *super = def->super_name ? ina_class_named(def->super_name) : NULL;
    def->cls.superclass = super;
    def->meta.superclass = super ? super->isa : NULL;
    def->meta.isa = ina_def_NSObject.meta.isa;
    if (host_def_count < MAX_CLASSES) host_defs[host_def_count++] = def;
    register_class(&def->cls);
}

/* ---------- method lookup ---------- */
static void *lookup_in_list(InaClass *cls, const char *sel) {
    const InaClassRO *ro = ro_of(cls);
    if (!ro || !ro->base_methods) return NULL;
    if (ro->flags & INA_RO_HOST) {
        const InaHostMethodList *list = ro->base_methods;
        for (uint32_t i = 0; i < list->count; i++)
            if (!strcmp(list->methods[i].name, sel))
                return list->methods[i].imp;
        return NULL;
    }
    /* guest method_list_t */
    const uint32_t *hdr = ro->base_methods;
    uint32_t entsize_and_flags = hdr[0];
    uint32_t count = hdr[1];
    if (entsize_and_flags & 0x80000000u) {
        /* relative method list: int32 offsets from each field */
        const int32_t *e = (const int32_t *)(hdr + 2);
        for (uint32_t i = 0; i < count; i++, e += 3) {
            const char *const *selref =
                (const char *const *)((const char *)&e[0] + e[0]);
            const char *name = *selref;
            if (name && !strcmp(name, sel))
                return (void *)((const char *)&e[2] + e[2]);
        }
    } else {
        struct AbsEntry { const char *name; const char *types; void *imp; };
        const struct AbsEntry *e = (const struct AbsEntry *)(hdr + 2);
        for (uint32_t i = 0; i < count; i++)
            if (e[i].name && !strcmp(e[i].name, sel)) return e[i].imp;
    }
    return NULL;
}

static int ina_plausible_ptr(void *p) {
    return p && !((uintptr_t)p & 7) && (uintptr_t)p >= 0x10000 &&
           (uintptr_t)p < ((uintptr_t)1 << 48);
}
int ina_is_known_class(void *cls) {
    for (int i = 0; i < registry_count; i++)
        if (registry[i] == cls) return 1;
    for (int i = 0; i < host_def_count; i++)
        if (&host_defs[i]->cls == cls || &host_defs[i]->meta == cls)
            return 1;
    return 0;
}
extern void *ina_cc_overlay_imp(void *start_class, const char *sel_name)
    __attribute__((weak));
void *ina_lookup_imp(void *start_class, const char *sel_name) {
    if (!ina_plausible_ptr(start_class) || !sel_name) return NULL;
    if (ina_cc_overlay_imp) {
        void *overlay = ina_cc_overlay_imp(start_class, sel_name);
        if (overlay) return overlay;
    }
    int depth = 0;
    for (InaClass *cls = start_class; cls && ina_plausible_ptr(cls) &&
         ina_is_known_class(cls) && depth++ < 64; cls = cls->superclass) {
        void *imp = lookup_in_list(cls, sel_name);
        if (imp) return imp;
    }
    return NULL;
}

int ina_is_kind_of(void *obj, InaClass *target) {
    if (!ina_plausible_ptr(obj) || !target) return 0;
    int depth = 0;
    for (InaClass *cls = *(InaClass **)obj; cls && ina_plausible_ptr(cls) &&
         depth++ < 64; cls = cls->superclass)
        if (cls == target) return 1;
    return 0;
}

static void *forwarding_imp(void *self, void *sel) {
    /* self may be a fake Swift object whose isa word is metadata,
       not an ObjC class; dereferencing it as a class crashes. */
    const char *cls = "nil";
    if (self && ina_plausible_ptr(self) &&
        ina_is_known_class(*(void **)self))
        cls = ina_class_name(*(InaClass **)self);
    else if (self)
        cls = "(non-objc)";
    fprintf(stderr, "ina-objc: unrecognized selector %s sent to %s "
                    "(returning nil)\n",
            sel ? (const char *)sel : "?", cls);
    fflush(stderr);
    return NULL;
}
void *ina_imp_for(void *self, void *sel) {
    if (!self) return NULL;
    void *imp = ina_lookup_imp(*(void **)self, (const char *)sel);
    return imp ? imp : (void *)forwarding_imp;
}
void *ina_imp_for_super(void *super_class, void *sel) {
    void *imp = ina_lookup_imp(super_class, (const char *)sel);
    return imp ? imp : (void *)forwarding_imp;
}

/* ---------- objc_msgSend ----------
   Real dispatch must preserve every argument register (x0-x7, d0-d7 and
   the stack) and tail-jump to the IMP. On arm64 that is a small asm
   trampoline; on other hosts the guest cannot execute anyway. */
#if defined(__aarch64__)
__asm__(
    ".text\n"
    ".globl _objc_msgSend\n"
    ".type _objc_msgSend, %function\n"
    "_objc_msgSend:\n"
    "  cbz x0, 1f\n"
    "  stp x29, x30, [sp, #-0xa0]!\n"
    "  mov x29, sp\n"
    "  stp x0, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  stp x4, x5, [sp, #0x30]\n"
    "  stp x6, x7, [sp, #0x40]\n"
    "  stp d0, d1, [sp, #0x50]\n"
    "  stp d2, d3, [sp, #0x60]\n"
    "  stp d4, d5, [sp, #0x70]\n"
    "  stp d6, d7, [sp, #0x80]\n"
    "  str x8, [sp, #0x90]\n"  /* indirect struct-result ptr */
    "  bl ina_imp_for\n"          /* x0=self, x1=sel already */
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
    "  ldp x29, x30, [sp], #0xa0\n"
    "  br x16\n"
    "1: ret\n"                     /* nil receiver: return 0 */
    ".globl _objc_msgSendSuper\n"
    ".type _objc_msgSendSuper, %function\n"
    "_objc_msgSendSuper:\n"        /* x0 = {receiver, super_class} */
    "  stp x29, x30, [sp, #-0xb0]!\n"
    "  mov x29, sp\n"
    "  ldr x9, [x0]\n"            /* receiver */
    "  ldr x10, [x0, #8]\n"       /* super_class */
    "  stp x9, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  stp x4, x5, [sp, #0x30]\n"
    "  stp x6, x7, [sp, #0x40]\n"
    "  stp d0, d1, [sp, #0x50]\n"
    "  stp d2, d3, [sp, #0x60]\n"
    "  stp d4, d5, [sp, #0x70]\n"
    "  stp d6, d7, [sp, #0x80]\n"
    "  str x8, [sp, #0x90]\n"
    "  mov x0, x10\n"
    "  bl ina_imp_for_super\n"    /* x0=super_class, x1=sel */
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
    ".globl _objc_msgSendSuper2\n"
    ".type _objc_msgSendSuper2, %function\n"
    "_objc_msgSendSuper2:\n"       /* x0 = {receiver, current_class} */
    "  stp x29, x30, [sp, #-0xb0]!\n"
    "  mov x29, sp\n"
    "  ldr x9, [x0]\n"            /* receiver */
    "  ldr x10, [x0, #8]\n"       /* current_class */
    "  ldr x10, [x10, #8]\n"      /* superclass */
    "  stp x9, x1, [sp, #0x10]\n"
    "  stp x2, x3, [sp, #0x20]\n"
    "  stp x4, x5, [sp, #0x30]\n"
    "  stp x6, x7, [sp, #0x40]\n"
    "  stp d0, d1, [sp, #0x50]\n"
    "  stp d2, d3, [sp, #0x60]\n"
    "  stp d4, d5, [sp, #0x70]\n"
    "  stp d6, d7, [sp, #0x80]\n"
    "  str x8, [sp, #0x90]\n"
    "  mov x0, x10\n"
    "  bl ina_imp_for_super\n"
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
);
/* Host-side names (no leading underscore) for the registry table. */
extern void _objc_msgSend(void);
extern void _objc_msgSendSuper(void);
extern void _objc_msgSendSuper2(void);
void *ina_sym_objc_msgSend = (void *)_objc_msgSend;
void *ina_sym_objc_msgSendSuper = (void *)_objc_msgSendSuper;
void *ina_sym_objc_msgSendSuper2 = (void *)_objc_msgSendSuper2;
#else
static void msg_send_unavailable(void) { _exit(72); }
void *ina_sym_objc_msgSend = (void *)msg_send_unavailable;
void *ina_sym_objc_msgSendSuper = (void *)msg_send_unavailable;
void *ina_sym_objc_msgSendSuper2 = (void *)msg_send_unavailable;
#endif

/* ---------- runtime entry points guests import ---------- */
static void *ina_objc_alloc(InaClass *cls) { return ina_alloc_object(cls); }
static void *ina_objc_alloc_init(InaClass *cls) {
    void *obj = ina_alloc_object(cls);
    if (!obj) return NULL;
    InaIMP init = (InaIMP)ina_lookup_imp(cls, "init");
    return init ? init(obj, (void *)"init") : obj;
}
static void *ina_objc_retain(void *obj) {
    struct InaObjHeader *h = header_of(obj);
    if (h) h->refcount++;
    return obj;
}
static void ina_objc_release(void *obj) {
    struct InaObjHeader *h = header_of(obj);
    if (!h) return;
    if (--h->refcount <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(h);
    }
}
static void *ina_objc_autorelease(void *obj) { return obj; /* pool is a no-op for now */ }
static void *ina_objc_store_strong(void **slot, void *obj) {
    ina_objc_retain(obj);
    ina_objc_release(*slot);
    *slot = obj;
    return obj;
}
static InaClass *ina_objc_get_class(const char *name) {
    InaClass *cls = ina_class_named(name);
    if (!cls) fprintf(stderr, "ina-objc: class %s not found\n", name);
    return cls;
}
static const char *ina_sel_register(const char *name) { return name; }
static const char *ina_sel_get_name(const char *sel) { return sel; }
static InaClass *ina_object_get_class(void *obj) {
    return obj ? *(InaClass **)obj : NULL;
}
static const char *ina_class_get_name(InaClass *cls) { return ina_class_name(cls); }

/* ---------- NSObject ---------- */
static void *nsobject_alloc(InaClass *cls, void *sel) {
    (void)sel; return ina_alloc_object(cls);
}
static void *nsobject_new(InaClass *cls, void *sel) {
    (void)sel; return ina_objc_alloc_init(cls);
}
static void *nsobject_init(void *self, void *sel) { (void)sel; return self; }
static void *nsobject_retain(void *self, void *sel) { (void)sel; return ina_objc_retain(self); }
static void nsobject_release(void *self, void *sel) { (void)sel; ina_objc_release(self); }
static void *nsobject_autorelease(void *self, void *sel) { (void)sel; return self; }
static void nsobject_dealloc(void *self, void *sel) { (void)self; (void)sel; }
static unsigned long nsobject_retain_count(void *self, void *sel) {
    (void)sel; return (unsigned long)ina_refcount(self);
}
static void *nsobject_class(void *self, void *sel) {
    (void)sel; return self ? *(void **)self : NULL;
}
static void *nsobject_superclass(void *self, void *sel) {
    (void)sel;
    InaClass *cls = self ? *(InaClass **)self : NULL;
    return cls ? cls->superclass : NULL;
}
static int nsobject_is_kind(void *self, void *sel, InaClass *cls) {
    (void)sel; return ina_is_kind_of(self, cls);
}
static int nsobject_is_subclass(InaClass *cls, void *sel, InaClass *target) {
    (void)sel;
    for (InaClass *c = cls; c; c = c->superclass)
        if (c == target) return 1;
    return 0;
}
static int nsobject_is_member(void *self, void *sel, InaClass *cls) {
    (void)sel; return self && *(InaClass **)self == cls;
}
static int nsobject_responds(void *self, void *sel, const char *name) {
    (void)sel;
    return self && ina_lookup_imp(*(void **)self, name) != NULL;
}
static int nsobject_is_equal(void *self, void *sel, void *other) {
    (void)sel; return self == other;
}
static unsigned long nsobject_hash(void *self, void *sel) {
    (void)sel; return (unsigned long)(uintptr_t)self >> 4;
}
static void *nsobject_description(void *self, void *sel) {
    (void)sel;
    char buf[128];
    snprintf(buf, sizeof(buf), "<%s: %p>",
             self ? ina_class_name(*(InaClass **)self) : "nil", self);
    return ina_nsstring_new(buf, -1);
}
static void *nsobject_self(void *self, void *sel) { (void)sel; return self; }

static const InaHostMethod nsobject_methods[] = {
    {"init", "@16@0:8", (void *)nsobject_init},
    {"retain", "@16@0:8", (void *)nsobject_retain},
    {"release", "v16@0:8", (void *)nsobject_release},
    {"autorelease", "@16@0:8", (void *)nsobject_autorelease},
    {"dealloc", "v16@0:8", (void *)nsobject_dealloc},
    {"retainCount", "Q16@0:8", (void *)nsobject_retain_count},
    {"class", "#16@0:8", (void *)nsobject_class},
    {"superclass", "#16@0:8", (void *)nsobject_superclass},
    {"isKindOfClass:", "B24@0:8#16", (void *)nsobject_is_kind},
    {"isMemberOfClass:", "B24@0:8#16", (void *)nsobject_is_member},
    {"respondsToSelector:", "B24@0:8:16", (void *)nsobject_responds},
    {"isEqual:", "B24@0:8@16", (void *)nsobject_is_equal},
    {"hash", "Q16@0:8", (void *)nsobject_hash},
    {"description", "@16@0:8", (void *)nsobject_description},
    {"self", "@16@0:8", (void *)nsobject_self},
};
static const InaHostMethod nsobject_class_methods[] = {
    {"alloc", "@16@0:8", (void *)nsobject_alloc},
    {"new", "@16@0:8", (void *)nsobject_new},
    {"class", "#16@0:8", (void *)nsobject_self},
    {"superclass", "#16@0:8", (void *)nsobject_superclass},
    {"respondsToSelector:", "B24@0:8:16", (void *)nsobject_responds},
    {"isSubclassOfClass:", "B24@0:8#16", (void *)nsobject_is_subclass},
};
InaHostClassDef ina_def_NSObject = {
    .methods = {sizeof(nsobject_methods) / sizeof(nsobject_methods[0]), nsobject_methods},
    .class_methods = {sizeof(nsobject_class_methods) / sizeof(nsobject_class_methods[0]),
                      nsobject_class_methods},
    .name = "NSObject", .super_name = NULL, .instance_size = sizeof(void *),
};

static void ina_unwind_resume(void *exc) { (void)exc; _exit(73); }
static int ina_objc_personality(void) { return 0; }

/* empty cache object guests reference as __objc_empty_cache */
static char ina_empty_cache[64];

/* symbol table entries exported to the registry in runtime.c */
struct InaSym { const char *name; void *addr; };
extern void *ina_sym_objc_msgSend;
extern void *ina_sym_objc_msgSendSuper;
const struct InaSym ina_objc_symbols[] = {
    {"_objc_msgSend", NULL}, /* filled from ina_sym_* in runtime.c */
    {"_objc_msgSendSuper", NULL},
    {"_objc_alloc", (void *)ina_objc_alloc},
    {"_objc_alloc_init", (void *)ina_objc_alloc_init},
    {"_objc_retain", (void *)ina_objc_retain},
    {"_objc_release", (void *)ina_objc_release},
    {"_objc_autorelease", (void *)ina_objc_autorelease},
    {"_objc_storeStrong", (void *)ina_objc_store_strong},
    {"_objc_getClass", (void *)ina_objc_get_class},
    {"_objc_lookUpClass", (void *)ina_objc_get_class},
    {"_sel_registerName", (void *)ina_sel_register},
    {"_sel_getName", (void *)ina_sel_get_name},
    {"_object_getClass", (void *)ina_object_get_class},
    {"_class_getName", (void *)ina_class_get_name},
    {"__objc_empty_cache", ina_empty_cache},
    {"__Unwind_Resume", (void *)ina_unwind_resume},
    {"___objc_personality_v0", (void *)ina_objc_personality},
    {"_OBJC_CLASS_$_NSObject", &ina_def_NSObject.cls},
    {"_OBJC_METACLASS_$_NSObject", &ina_def_NSObject.meta},
    {NULL, NULL},
};
const int ina_objc_symbol_count =
    (int)(sizeof(ina_objc_symbols) / sizeof(ina_objc_symbols[0])) - 1;

__attribute__((constructor)) static void register_nsobject(void) {
    ina_register_host_class(&ina_def_NSObject);
}
