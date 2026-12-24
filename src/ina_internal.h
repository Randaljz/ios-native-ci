/* Internal shared declarations for the clean-room runtime.
   Layouts here mirror the *public* Objective-C runtime ABI that guest
   binaries are compiled against (class struct, class_ro_t, relative
   method lists); all implementations are our own. No Apple code. */
#ifndef INA_INTERNAL_H
#define INA_INTERNAL_H
#include <stddef.h>
#include <stdint.h>

typedef struct InaClass InaClass;
struct InaClass {
    void *isa;         /* metaclass */
    void *superclass;
    void *cache;
    void *vtable;
    void *data;        /* InaClassRO* */
};

#define INA_RO_META 0x00000001u
#define INA_RO_HOST 0x40000000u  /* our marker: host-implemented class */

typedef struct {
    const char *name;
    const char *types;
    void *imp;
} InaHostMethod;

typedef struct {
    uint32_t count;
    const InaHostMethod *methods;
} InaHostMethodList;

typedef struct {
    uint32_t flags;
    uint32_t instance_start;
    uint32_t instance_size;
    uint32_t reserved;
    const void *ivar_layout;
    const char *name;
    const void *base_methods; /* guest: method_list_t; host: InaHostMethodList */
    const void *base_protocols;
    const void *ivars;
    const void *weak_ivar_layout;
    const void *base_properties;
} InaClassRO;

typedef void *(*InaIMP)(void *, void *, ...);

/* object allocation with a refcount header in front of isa */
void *ina_alloc_object(InaClass *cls);
long ina_refcount(void *obj);
void ina_set_refcount(void *obj, long n);

void ina_runtime_init(void);
/* Fake Swift type metadata for a mangled accessor name (swift_stdlib.c):
   VWT at metadata[-1] with size 64, kind word, field offsets. */
void *ina_fake_metadata(const char *name);
void ina_objc_register_image(void **classlist, size_t count);
void *ina_lookup_imp(void *start_class, const char *sel_name);
int ina_is_known_class(void *cls);
InaClass *ina_class_named(const char *name);
const char *ina_class_name(InaClass *cls);
uint32_t ina_instance_size(InaClass *cls);
int ina_is_kind_of(void *obj, InaClass *cls);

/* host class definition helper (implemented in objc.c) */
typedef struct {
    InaClass cls;
    InaClass meta;
    InaClassRO ro;
    InaClassRO meta_ro;
    InaHostMethodList methods;
    InaHostMethodList class_methods;
    const char *name;
    const char *super_name; /* NULL for root */
    uint32_t instance_size;
} InaHostClassDef;
void ina_register_host_class(InaHostClassDef *def);
void ina_register_host_class_late(InaHostClassDef *def);

/* Foundation constructors used across runtime files */
void *ina_nsstring_new(const char *utf8, long len);
void *ina_nsnumber_new_double(double v);
void *ina_nsnumber_new_longlong(long long v);
void *ina_nsarray_new(void **items, long count);
void *ina_nsdictionary_new(void **keys, void **vals, long count);
void *ina_nsdata_new(const void *bytes, long len);
const char *ina_nsstring_utf8(void *str);
long ina_nsstring_length(void *str);

#endif
