/* Clean-room CoreFoundation core: CFString, CFNumber, CFArray,
   CFDictionary, CFData, CFBoolean, CFAttributedString (for CoreText),
   retain/release. Public API surface, our implementation. No Apple code. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { CF_STRING = 1, CF_NUMBER, CF_ARRAY, CF_DICT, CF_DATA, CF_BOOL, CF_ATTRSTR };
typedef struct {
    int type;
    long refcount;
    union {
        struct { char *utf8; long len; } str;
        struct { double d; long long ll; } num;
        struct { void **items; long count; } arr;
        struct { void **keys; void **vals; long count; } dict;
        struct { unsigned char *bytes; long len; } data;
        struct { int value; } boolean;
        struct { void *string; void *attrs; } attr;
    } u;
} InaCF;

void *kCFAllocatorDefault = NULL;
void *kCFAllocatorNull = NULL;
char kCFTypeArrayCallBacks[64];
char kCFTypeDictionaryKeyCallBacks[64];
char kCFTypeDictionaryValueCallBacks[64];
static InaCF cf_true = { CF_BOOL, 1000000, .u.boolean.value = 1 };
static InaCF cf_false = { CF_BOOL, 1000000, .u.boolean.value = 0 };
void *kCFBooleanTrue = &cf_true;
void *kCFBooleanFalse = &cf_false;

static InaCF *cf_new(int type) {
    InaCF *o = calloc(1, sizeof(*o));
    o->type = type;
    o->refcount = 1;
    return o;
}
int ina_cf_type(void *o) { return o ? ((InaCF *)o)->type : 0; }
const char *ina_cf_string_utf8(void *o) {
    if (!o) return "";
    InaCF *c = o;
    if (c->type == CF_STRING) return c->u.str.utf8;
    if (c->type == CF_ATTRSTR) return ina_cf_string_utf8(c->u.attr.string);
    /* toll-free-ish: NSString layout {isa,flags,utf8,len} */
    return ina_nsstring_utf8(o);
}

static void *ina_cf_retain(void *o) {
    if (o && ina_cf_type(o) >= CF_STRING && ina_cf_type(o) <= CF_ATTRSTR)
        ((InaCF *)o)->refcount++;
    return o;
}
static void ina_cf_release(void *o) {
    if (!o) return;
    InaCF *c = o;
    if (c->type < CF_STRING || c->type > CF_ATTRSTR) return;
    if (--c->refcount > 0) return;
    switch (c->type) {
    case CF_STRING: free(c->u.str.utf8); break;
    case CF_ARRAY: free(c->u.arr.items); break;
    case CF_DICT: free(c->u.dict.keys); free(c->u.dict.vals); break;
    case CF_DATA: free(c->u.data.bytes); break;
    default: break;
    }
    free(c);
}
static long ina_cf_get_retain_count(void *o) { return o ? ((InaCF *)o)->refcount : 0; }
static int ina_cf_equal(void *a, void *b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    InaCF *x = a, *y = b;
    if (x->type == CF_STRING && y->type == CF_STRING)
        return !strcmp(x->u.str.utf8, y->u.str.utf8);
    if (x->type == CF_NUMBER && y->type == CF_NUMBER)
        return x->u.num.d == y->u.num.d;
    return 0;
}
static unsigned long ina_cf_hash(void *o) {
    if (!o) return 0;
    InaCF *c = o;
    if (c->type == CF_STRING) {
        unsigned long h = 5381;
        const unsigned char *p = (const unsigned char *)c->u.str.utf8;
        while (*p) h = h * 33 + *p++;
        return h;
    }
    return (unsigned long)(uintptr_t)o >> 4;
}
static void ina_cf_show(void *o) {
    if (!o) { printf("(null)\n"); return; }
    InaCF *c = o;
    if (c->type == CF_STRING) printf("%s\n", c->u.str.utf8);
    else if (c->type == CF_NUMBER) printf("%g\n", c->u.num.d);
    else printf("<CF type %d>\n", c->type);
}

/* CFString */
static void *cf_string_create_with_cstring(void *alloc, const char *s, unsigned enc) {
    (void)alloc; (void)enc;
    if (!s) s = "";
    InaCF *c = cf_new(CF_STRING);
    c->u.str.len = (long)strlen(s);
    c->u.str.utf8 = strdup(s);
    return c;
}
static void *cf_string_create_with_bytes(void *alloc, const unsigned char *bytes,
                                         long len, unsigned enc, int external) {
    (void)alloc; (void)enc; (void)external;
    InaCF *c = cf_new(CF_STRING);
    c->u.str.len = len;
    c->u.str.utf8 = malloc((size_t)len + 1);
    memcpy(c->u.str.utf8, bytes, (size_t)len);
    c->u.str.utf8[len] = 0;
    return c;
}
static long cf_string_get_length(void *o) {
    return o && ((InaCF *)o)->type == CF_STRING ? ((InaCF *)o)->u.str.len
                                                : ina_nsstring_length(o);
}
static const char *cf_string_get_cstring_ptr(void *o, unsigned enc) {
    (void)enc;
    return ina_cf_string_utf8(o);
}
static int cf_string_get_cstring(void *o, char *buf, long size, unsigned enc) {
    (void)enc;
    const char *s = ina_cf_string_utf8(o);
    long len = (long)strlen(s);
    if (size <= len) return 0;
    memcpy(buf, s, (size_t)len + 1);
    return 1;
}
static int cf_string_compare(void *a, void *b, unsigned opts) {
    (void)opts;
    int r = strcmp(ina_cf_string_utf8(a), ina_cf_string_utf8(b));
    return r < 0 ? -1 : r > 0 ? 1 : 0;
}

/* CFNumber: public CFNumberType values */
static void *cf_number_create(void *alloc, int type, const void *value) {
    (void)alloc;
    InaCF *c = cf_new(CF_NUMBER);
    switch (type) {
    case 1: c->u.num.ll = *(const signed char *)value; break;
    case 2: c->u.num.ll = *(const short *)value; break;
    case 3: case 9: c->u.num.ll = *(const int *)value; break;
    case 5: case 12: c->u.num.d = *(const float *)value; c->u.num.ll = (long long)c->u.num.d; return c;
    case 6: case 13: case 16: c->u.num.d = *(const double *)value; c->u.num.ll = (long long)c->u.num.d; return c;
    default: c->u.num.ll = *(const long long *)value; break;
    }
    c->u.num.d = (double)c->u.num.ll;
    return c;
}
static int cf_number_get_value(void *o, int type, void *value) {
    if (!o) return 0;
    InaCF *c = o;
    double d = c->type == CF_NUMBER ? c->u.num.d : 0;
    long long ll = c->type == CF_NUMBER ? c->u.num.ll : 0;
    switch (type) {
    case 1: *(signed char *)value = (signed char)ll; break;
    case 2: *(short *)value = (short)ll; break;
    case 3: case 9: *(int *)value = (int)ll; break;
    case 5: case 12: *(float *)value = (float)d; break;
    case 6: case 13: case 16: *(double *)value = d; break;
    default: *(long long *)value = ll; break;
    }
    return 1;
}

/* CFArray / CFDictionary / CFData / CFBoolean */
static void *cf_array_create(void *alloc, const void **values, long count, const void *cb) {
    (void)alloc; (void)cb;
    InaCF *c = cf_new(CF_ARRAY);
    c->u.arr.count = count;
    c->u.arr.items = malloc(sizeof(void *) * (size_t)(count ? count : 1));
    for (long i = 0; i < count; i++) c->u.arr.items[i] = (void *)values[i];
    return c;
}
static long cf_array_get_count(void *o) {
    return o && ((InaCF *)o)->type == CF_ARRAY ? ((InaCF *)o)->u.arr.count : 0;
}
static void *cf_array_get_value_at_index(void *o, long i) {
    InaCF *c = o;
    if (!c || c->type != CF_ARRAY || i < 0 || i >= c->u.arr.count) return NULL;
    return c->u.arr.items[i];
}
static void *cf_dict_create(void *alloc, const void **keys, const void **vals,
                            long count, const void *kcb, const void *vcb) {
    (void)alloc; (void)kcb; (void)vcb;
    InaCF *c = cf_new(CF_DICT);
    c->u.dict.count = count;
    c->u.dict.keys = malloc(sizeof(void *) * (size_t)(count ? count : 1));
    c->u.dict.vals = malloc(sizeof(void *) * (size_t)(count ? count : 1));
    for (long i = 0; i < count; i++) {
        c->u.dict.keys[i] = (void *)keys[i];
        c->u.dict.vals[i] = (void *)vals[i];
    }
    return c;
}
static long cf_dict_get_count(void *o) {
    return o && ((InaCF *)o)->type == CF_DICT ? ((InaCF *)o)->u.dict.count : 0;
}
static void *cf_dict_get_value(void *o, const void *key) {
    InaCF *c = o;
    if (!c || c->type != CF_DICT) return NULL;
    for (long i = 0; i < c->u.dict.count; i++)
        if (ina_cf_equal(c->u.dict.keys[i], (void *)key)) return c->u.dict.vals[i];
    return NULL;
}
static void *cf_data_create(void *alloc, const unsigned char *bytes, long len) {
    (void)alloc;
    InaCF *c = cf_new(CF_DATA);
    c->u.data.len = len;
    c->u.data.bytes = malloc((size_t)(len ? len : 1));
    memcpy(c->u.data.bytes, bytes, (size_t)len);
    return c;
}
static long cf_data_get_length(void *o) {
    return o && ((InaCF *)o)->type == CF_DATA ? ((InaCF *)o)->u.data.len : 0;
}
static const unsigned char *cf_data_get_byte_ptr(void *o) {
    return o && ((InaCF *)o)->type == CF_DATA ? ((InaCF *)o)->u.data.bytes : NULL;
}
static int cf_boolean_get_value(void *o) {
    return o && ((InaCF *)o)->type == CF_BOOL ? ((InaCF *)o)->u.boolean.value : 0;
}
static void *cf_attr_string_create(void *alloc, void *string, void *attrs) {
    (void)alloc;
    InaCF *c = cf_new(CF_ATTRSTR);
    c->u.attr.string = string;
    c->u.attr.attrs = attrs;
    return c;
}
static long cf_attr_string_get_length(void *o) {
    return (long)strlen(ina_cf_string_utf8(o));
}

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_cf_symbols[] = {
    {"_CFRetain", (void *)ina_cf_retain},
    {"_CFRelease", (void *)ina_cf_release},
    {"_CFGetRetainCount", (void *)ina_cf_get_retain_count},
    {"_CFEqual", (void *)ina_cf_equal},
    {"_CFHash", (void *)ina_cf_hash},
    {"_CFShow", (void *)ina_cf_show},
    {"_CFStringCreateWithCString", (void *)cf_string_create_with_cstring},
    {"_CFStringCreateWithBytes", (void *)cf_string_create_with_bytes},
    {"_CFStringGetLength", (void *)cf_string_get_length},
    {"_CFStringGetCStringPtr", (void *)cf_string_get_cstring_ptr},
    {"_CFStringGetCString", (void *)cf_string_get_cstring},
    {"_CFStringCompare", (void *)cf_string_compare},
    {"_CFNumberCreate", (void *)cf_number_create},
    {"_CFNumberGetValue", (void *)cf_number_get_value},
    {"_CFArrayCreate", (void *)cf_array_create},
    {"_CFArrayGetCount", (void *)cf_array_get_count},
    {"_CFArrayGetValueAtIndex", (void *)cf_array_get_value_at_index},
    {"_CFDictionaryCreate", (void *)cf_dict_create},
    {"_CFDictionaryGetCount", (void *)cf_dict_get_count},
    {"_CFDictionaryGetValue", (void *)cf_dict_get_value},
    {"_CFDataCreate", (void *)cf_data_create},
    {"_CFDataGetLength", (void *)cf_data_get_length},
    {"_CFDataGetBytePtr", (void *)cf_data_get_byte_ptr},
    {"_CFBooleanGetValue", (void *)cf_boolean_get_value},
    {"_CFAttributedStringCreate", (void *)cf_attr_string_create},
    {"_CFAttributedStringGetLength", (void *)cf_attr_string_get_length},
    {"_kCFAllocatorDefault", &kCFAllocatorDefault},
    {"_kCFAllocatorNull", &kCFAllocatorNull},
    {"_kCFBooleanTrue", &kCFBooleanTrue},
    {"_kCFBooleanFalse", &kCFBooleanFalse},
    {"_kCFTypeArrayCallBacks", kCFTypeArrayCallBacks},
    {"_kCFTypeDictionaryKeyCallBacks", kCFTypeDictionaryKeyCallBacks},
    {"_kCFTypeDictionaryValueCallBacks", kCFTypeDictionaryValueCallBacks},
    {NULL, NULL},
};
const int ina_cf_symbol_count =
    (int)(sizeof(ina_cf_symbols) / sizeof(ina_cf_symbols[0])) - 1;
