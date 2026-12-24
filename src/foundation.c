/* Clean-room Foundation core: NSString, NSNumber, NSArray, NSDictionary,
   NSData, NSURL, NSError, NSNull, NSJSONSerialization, NSUserDefaults,
   NSFileManager (subsets). Written from the public API surface; behaviour
   is ours. Strings are stored as UTF-8; length counts UTF-8 bytes, which
   matches UTF-16 length for ASCII and differs for non-BMP text (noted in
   docs/FRAMEWORKS.md). No Apple code. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Object layouts. NSString layout intentionally matches the constant
   string layout guests emit: {isa, flags, cstr, length}. */
typedef struct { void *isa; long flags; const char *utf8; long len; long cap; } InaString;
typedef struct { void *isa; double d; long long ll; int kind; } InaNumber; /* 0 ll,1 double,2 bool */
typedef struct { void *isa; void **items; long count; long cap; } InaArray;
typedef struct { void *isa; void **keys; void **vals; long count; long cap; } InaDict;
typedef struct { void *isa; unsigned char *bytes; long len; long cap; } InaData;
typedef struct { void *isa; void *absolute; } InaURL;
typedef struct { void *isa; void *domain; long code; void *info; } InaError;

extern InaHostClassDef ina_def_NSString, ina_def_NSMutableString,
    ina_def_NSNumber, ina_def_NSArray, ina_def_NSMutableArray,
    ina_def_NSDictionary, ina_def_NSMutableDictionary, ina_def_NSData,
    ina_def_NSMutableData, ina_def_NSURL, ina_def_NSError, ina_def_NSNull,
    ina_def_NSJSONSerialization, ina_def_NSUserDefaults,
    ina_def_NSFileManager, ina_def_NSConstantString;

static void *msg(void *obj, const char *sel) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static void *retain_obj(void *obj) {
    if (obj) ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
static void release_obj(void *obj) {
    if (!obj || ((uintptr_t)obj & 7) || (uintptr_t)obj < 0x10000 ||
        (uintptr_t)obj >= ((uintptr_t)1 << 48)) return;
    long n = ina_refcount(obj) - 1;
    ina_set_refcount(obj, n);
    if (n <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        /* header sits in front of isa */
        free(((char *)obj) - 16);
    }
}

/* ---------------- NSString ---------------- */
void *ina_nsstring_new(const char *utf8, long len) {
    if (!utf8) utf8 = "";
    if (len < 0) len = (long)strlen(utf8);
    InaString *s = ina_alloc_object(&ina_def_NSString.cls);
    s->flags = 0;
    char *buf = malloc((size_t)len + 1);
    memcpy(buf, utf8, (size_t)len); buf[len] = 0;
    s->utf8 = buf; s->len = len; s->cap = len + 1;
    return s;
}
const char *ina_nsstring_utf8(void *str) {
    if (!str) return "";
    return ((InaString *)str)->utf8 ? ((InaString *)str)->utf8 : "";
}
long ina_nsstring_length(void *str) { return str ? ((InaString *)str)->len : 0; }

static void *str_string_with_utf8(InaClass *cls, void *sel, const char *utf8) {
    (void)cls; (void)sel; return ina_nsstring_new(utf8, -1);
}
static void *str_init_with_utf8(void *self, void *sel, const char *utf8) {
    (void)sel;
    InaString *s = self;
    if (!utf8) utf8 = "";
    long len = (long)strlen(utf8);
    char *buf = malloc((size_t)len + 1);
    memcpy(buf, utf8, (size_t)len + 1);
    s->utf8 = buf; s->len = len; s->cap = len + 1; s->flags = 0;
    return self;
}
static const char *str_utf8(void *self, void *sel) {
    (void)sel; return ina_nsstring_utf8(self);
}
static unsigned long str_length(void *self, void *sel) {
    (void)sel; return (unsigned long)ina_nsstring_length(self);
}
static int str_is_equal(void *self, void *sel, void *other) {
    (void)sel;
    if (self == other) return 1;
    if (!other) return 0;
    return !strcmp(ina_nsstring_utf8(self), ina_nsstring_utf8(other));
}
static unsigned long str_hash(void *self, void *sel) {
    (void)sel;
    const unsigned char *p = (const unsigned char *)ina_nsstring_utf8(self);
    unsigned long h = 5381;
    while (*p) h = h * 33 + *p++;
    return h;
}
static void *str_appending(void *self, void *sel, void *other) {
    (void)sel;
    const char *a = ina_nsstring_utf8(self), *b = ina_nsstring_utf8(other);
    long la = (long)strlen(a), lb = (long)strlen(b);
    char *buf = malloc((size_t)(la + lb) + 1);
    memcpy(buf, a, (size_t)la); memcpy(buf + la, b, (size_t)lb + 1);
    void *r = ina_nsstring_new(buf, la + lb);
    free(buf);
    return r;
}
static int str_has_prefix(void *self, void *sel, void *prefix) {
    (void)sel;
    const char *a = ina_nsstring_utf8(self), *b = ina_nsstring_utf8(prefix);
    return !strncmp(a, b, strlen(b));
}
static int str_has_suffix(void *self, void *sel, void *suffix) {
    (void)sel;
    const char *a = ina_nsstring_utf8(self), *b = ina_nsstring_utf8(suffix);
    long la = (long)strlen(a), lb = (long)strlen(b);
    return la >= lb && !strcmp(a + la - lb, b);
}
static void *str_description(void *self, void *sel) { (void)sel; return self; }
static void str_dealloc(void *self, void *sel) {
    (void)sel;
    InaString *s = self;
    if (!(s->flags & 1) && s->cap > 0) free((void *)s->utf8);
}
static void mutstr_append(void *self, void *sel, void *other) {
    (void)sel;
    InaString *s = self;
    const char *b = ina_nsstring_utf8(other);
    long lb = (long)strlen(b);
    if (s->len + lb + 1 > s->cap) {
        s->cap = (s->len + lb + 1) * 2;
        s->utf8 = realloc((void *)s->utf8, (size_t)s->cap);
    }
    memcpy((char *)s->utf8 + s->len, b, (size_t)lb + 1);
    s->len += lb;
}
static void *mutstr_string(void *self, void *sel) {
    (void)sel; return ina_nsstring_new(ina_nsstring_utf8(self), ina_nsstring_length(self));
}

static const InaHostMethod nsstring_methods[] = {
    {"initWithUTF8String:", "@24@0:8*16", (void *)str_init_with_utf8},
    {"UTF8String", "*16@0:8", (void *)str_utf8},
    {"length", "Q16@0:8", (void *)str_length},
    {"isEqual:", "B24@0:8@16", (void *)str_is_equal},
    {"isEqualToString:", "B24@0:8@16", (void *)str_is_equal},
    {"hash", "Q16@0:8", (void *)str_hash},
    {"stringByAppendingString:", "@24@0:8@16", (void *)str_appending},
    {"hasPrefix:", "B24@0:8@16", (void *)str_has_prefix},
    {"hasSuffix:", "B24@0:8@16", (void *)str_has_suffix},
    {"description", "@16@0:8", (void *)str_description},
    {"dealloc", "v16@0:8", (void *)str_dealloc},
};
static const InaHostMethod nsstring_class_methods[] = {
    {"stringWithUTF8String:", "@24@0:8*16", (void *)str_string_with_utf8},
    {"string", "@16@0:8", (void *)str_string_with_utf8},
};
InaHostClassDef ina_def_NSString = {
    .methods = {11, nsstring_methods}, .class_methods = {2, nsstring_class_methods},
    .name = "NSString", .super_name = "NSObject", .instance_size = sizeof(InaString),
};
InaHostClassDef ina_def_NSConstantString = {
    .methods = {11, nsstring_methods}, .class_methods = {2, nsstring_class_methods},
    .name = "NSConstantString", .super_name = "NSString", .instance_size = sizeof(InaString),
};
static const InaHostMethod mutstring_methods[] = {
    {"appendString:", "v24@0:8@16", (void *)mutstr_append},
    {"initWithUTF8String:", "@24@0:8*16", (void *)str_init_with_utf8},
    {"UTF8String", "*16@0:8", (void *)str_utf8},
    {"length", "Q16@0:8", (void *)str_length},
    {"isEqual:", "B24@0:8@16", (void *)str_is_equal},
    {"isEqualToString:", "B24@0:8@16", (void *)str_is_equal},
    {"hash", "Q16@0:8", (void *)str_hash},
    {"description", "@16@0:8", (void *)mutstr_string},
    {"dealloc", "v16@0:8", (void *)str_dealloc},
};
InaHostClassDef ina_def_NSMutableString = {
    .methods = {9, mutstring_methods}, .class_methods = {2, nsstring_class_methods},
    .name = "NSMutableString", .super_name = "NSString", .instance_size = sizeof(InaString),
};

/* ---------------- NSNumber ---------------- */
void *ina_nsnumber_new_double(double v) {
    InaNumber *n = ina_alloc_object(&ina_def_NSNumber.cls);
    n->d = v; n->ll = (long long)v; n->kind = 1;
    return n;
}
void *ina_nsnumber_new_longlong(long long v) {
    InaNumber *n = ina_alloc_object(&ina_def_NSNumber.cls);
    n->ll = v; n->d = (double)v; n->kind = 0;
    return n;
}
static void *num_with_int(InaClass *c, void *s, int v) { (void)c;(void)s; return ina_nsnumber_new_longlong(v); }
static void *num_with_long(InaClass *c, void *s, long v) { (void)c;(void)s; return ina_nsnumber_new_longlong(v); }
static void *num_with_ll(InaClass *c, void *s, long long v) { (void)c;(void)s; return ina_nsnumber_new_longlong(v); }
static void *num_with_double(InaClass *c, void *s, double v) { (void)c;(void)s; return ina_nsnumber_new_double(v); }
static void *num_with_bool(InaClass *c, void *s, int v) {
    (void)c;(void)s;
    InaNumber *n = ina_nsnumber_new_longlong(v ? 1 : 0);
    n->kind = 2;
    return n;
}
static int num_int(void *self, void *s) { (void)s; return (int)((InaNumber *)self)->ll; }
static long num_long(void *self, void *s) { (void)s; return (long)((InaNumber *)self)->ll; }
static long long num_ll(void *self, void *s) { (void)s; return ((InaNumber *)self)->ll; }
static double num_double(void *self, void *s) { (void)s; return ((InaNumber *)self)->d; }
static int num_bool(void *self, void *s) { (void)s; return ((InaNumber *)self)->ll != 0; }
static void *num_string(void *self, void *s) {
    (void)s;
    InaNumber *n = self; char buf[64];
    if (n->kind == 1) snprintf(buf, sizeof(buf), "%g", n->d);
    else snprintf(buf, sizeof(buf), "%lld", n->ll);
    return ina_nsstring_new(buf, -1);
}
static const InaHostMethod nsnumber_methods[] = {
    {"intValue", "i16@0:8", (void *)num_int},
    {"longValue", "q16@0:8", (void *)num_long},
    {"longLongValue", "q16@0:8", (void *)num_ll},
    {"doubleValue", "d16@0:8", (void *)num_double},
    {"floatValue", "f16@0:8", (void *)num_double},
    {"boolValue", "B16@0:8", (void *)num_bool},
    {"stringValue", "@16@0:8", (void *)num_string},
    {"description", "@16@0:8", (void *)num_string},
};
static const InaHostMethod nsnumber_class_methods[] = {
    {"numberWithInt:", "@20@0:8i16", (void *)num_with_int},
    {"numberWithLong:", "@24@0:8q16", (void *)num_with_long},
    {"numberWithLongLong:", "@24@0:8q16", (void *)num_with_ll},
    {"numberWithDouble:", "@24@0:8d16", (void *)num_with_double},
    {"numberWithBool:", "@20@0:8B16", (void *)num_with_bool},
};
InaHostClassDef ina_def_NSNumber = {
    .methods = {8, nsnumber_methods}, .class_methods = {5, nsnumber_class_methods},
    .name = "NSNumber", .super_name = "NSObject", .instance_size = sizeof(InaNumber),
};

/* ---------------- NSArray ---------------- */
void *ina_nsarray_new(void **items, long count) {
    InaArray *a = ina_alloc_object(&ina_def_NSArray.cls);
    a->items = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    a->count = count; a->cap = count > 0 ? count : 1;
    for (long i = 0; i < count; i++) a->items[i] = retain_obj(items[i]);
    return a;
}
static void *arr_with_objects(InaClass *c, void *s, void **items, unsigned long count) {
    (void)c;(void)s; return ina_nsarray_new(items, (long)count);
}
static void *arr_empty(InaClass *c, void *s) { (void)c;(void)s; return ina_nsarray_new(NULL, 0); }
static unsigned long arr_count(void *self, void *s) { (void)s; return (unsigned long)((InaArray *)self)->count; }
static void *arr_at(void *self, void *s, unsigned long i) {
    (void)s; InaArray *a = self;
    return (long)i < a->count ? a->items[i] : NULL;
}
static void *arr_first(void *self, void *s) { (void)s; InaArray *a = self; return a->count ? a->items[0] : NULL; }
static void *arr_last(void *self, void *s) { (void)s; InaArray *a = self; return a->count ? a->items[a->count - 1] : NULL; }
static int arr_contains(void *self, void *s, void *obj) {
    (void)s; InaArray *a = self;
    for (long i = 0; i < a->count; i++) {
        InaIMP eq = (InaIMP)ina_lookup_imp(*(void **)a->items[i], "isEqual:");
        if (eq && eq(a->items[i], (void *)"isEqual:", obj)) return 1;
    }
    return 0;
}
static void arr_dealloc(void *self, void *s) {
    (void)s; InaArray *a = self;
    for (long i = 0; i < a->count; i++) release_obj(a->items[i]);
    free(a->items);
}
static void mutarr_add(void *self, void *s, void *obj) {
    (void)s; InaArray *a = self;
    if (a->count == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 4;
        a->items = realloc(a->items, (size_t)a->cap * sizeof(void *));
    }
    a->items[a->count++] = retain_obj(obj);
}
static const InaHostMethod nsarray_methods[] = {
    {"count", "Q16@0:8", (void *)arr_count},
    {"objectAtIndex:", "@24@0:8Q16", (void *)arr_at},
    {"firstObject", "@16@0:8", (void *)arr_first},
    {"lastObject", "@16@0:8", (void *)arr_last},
    {"containsObject:", "B24@0:8@16", (void *)arr_contains},
    {"dealloc", "v16@0:8", (void *)arr_dealloc},
};
static const InaHostMethod nsarray_class_methods[] = {
    {"arrayWithObjects:count:", "@32@0:8^@16Q24", (void *)arr_with_objects},
    {"array", "@16@0:8", (void *)arr_empty},
};
InaHostClassDef ina_def_NSArray = {
    .methods = {6, nsarray_methods}, .class_methods = {2, nsarray_class_methods},
    .name = "NSArray", .super_name = "NSObject", .instance_size = sizeof(InaArray),
};
static const InaHostMethod mutarray_methods[] = {
    {"addObject:", "v24@0:8@16", (void *)mutarr_add},
    {"count", "Q16@0:8", (void *)arr_count},
    {"objectAtIndex:", "@24@0:8Q16", (void *)arr_at},
    {"firstObject", "@16@0:8", (void *)arr_first},
    {"lastObject", "@16@0:8", (void *)arr_last},
    {"containsObject:", "B24@0:8@16", (void *)arr_contains},
    {"dealloc", "v16@0:8", (void *)arr_dealloc},
};
InaHostClassDef ina_def_NSMutableArray = {
    .methods = {7, mutarray_methods}, .class_methods = {2, nsarray_class_methods},
    .name = "NSMutableArray", .super_name = "NSArray", .instance_size = sizeof(InaArray),
};

/* ---------------- NSDictionary ---------------- */
void *ina_nsdictionary_new(void **keys, void **vals, long count) {
    InaDict *d = ina_alloc_object(&ina_def_NSDictionary.cls);
    d->keys = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    d->vals = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    d->count = count; d->cap = count > 0 ? count : 1;
    for (long i = 0; i < count; i++) {
        d->keys[i] = retain_obj(keys[i]);
        d->vals[i] = retain_obj(vals[i]);
    }
    return d;
}
static long dict_index(InaDict *d, void *key) {
    for (long i = 0; i < d->count; i++) {
        InaIMP eq = (InaIMP)ina_lookup_imp(*(void **)d->keys[i], "isEqual:");
        if (eq && eq(d->keys[i], (void *)"isEqual:", key)) return i;
    }
    return -1;
}
static void *dict_with(InaClass *c, void *s, void **vals, void **keys, unsigned long count) {
    (void)c;(void)s; return ina_nsdictionary_new(keys, vals, (long)count);
}
static void *dict_empty(InaClass *c, void *s) { (void)c;(void)s; return ina_nsdictionary_new(NULL, NULL, 0); }
static unsigned long dict_count(void *self, void *s) { (void)s; return (unsigned long)((InaDict *)self)->count; }
static void *dict_get(void *self, void *s, void *key) {
    (void)s; InaDict *d = self; long i = dict_index(d, key);
    return i >= 0 ? d->vals[i] : NULL;
}
static void *dict_all_keys(void *self, void *s) {
    (void)s; InaDict *d = self; return ina_nsarray_new(d->keys, d->count);
}
static void dict_dealloc(void *self, void *s) {
    (void)s; InaDict *d = self;
    for (long i = 0; i < d->count; i++) { release_obj(d->keys[i]); release_obj(d->vals[i]); }
    free(d->keys); free(d->vals);
}
static void mutdict_set(void *self, void *s, void *val, void *key) {
    (void)s; InaDict *d = self; long i = dict_index(d, key);
    if (i >= 0) { release_obj(d->vals[i]); d->vals[i] = retain_obj(val); return; }
    if (d->count == d->cap) {
        d->cap = d->cap ? d->cap * 2 : 4;
        d->keys = realloc(d->keys, (size_t)d->cap * sizeof(void *));
        d->vals = realloc(d->vals, (size_t)d->cap * sizeof(void *));
    }
    d->keys[d->count] = retain_obj(key);
    d->vals[d->count] = retain_obj(val);
    d->count++;
}
static const InaHostMethod nsdict_methods[] = {
    {"count", "Q16@0:8", (void *)dict_count},
    {"objectForKey:", "@24@0:8@16", (void *)dict_get},
    {"allKeys", "@16@0:8", (void *)dict_all_keys},
    {"dealloc", "v16@0:8", (void *)dict_dealloc},
};
static const InaHostMethod nsdict_class_methods[] = {
    {"dictionaryWithObjects:forKeys:count:", "@40@0:8^@16^@24Q32", (void *)dict_with},
    {"dictionary", "@16@0:8", (void *)dict_empty},
};
InaHostClassDef ina_def_NSDictionary = {
    .methods = {4, nsdict_methods}, .class_methods = {2, nsdict_class_methods},
    .name = "NSDictionary", .super_name = "NSObject", .instance_size = sizeof(InaDict),
};
static const InaHostMethod mutdict_methods[] = {
    {"setObject:forKey:", "v32@0:8@16@24", (void *)mutdict_set},
    {"count", "Q16@0:8", (void *)dict_count},
    {"objectForKey:", "@24@0:8@16", (void *)dict_get},
    {"allKeys", "@16@0:8", (void *)dict_all_keys},
    {"dealloc", "v16@0:8", (void *)dict_dealloc},
};
InaHostClassDef ina_def_NSMutableDictionary = {
    .methods = {5, mutdict_methods}, .class_methods = {2, nsdict_class_methods},
    .name = "NSMutableDictionary", .super_name = "NSDictionary", .instance_size = sizeof(InaDict),
};

/* ---------------- NSData ---------------- */
void *ina_nsdata_new(const void *bytes, long len) {
    InaData *d = ina_alloc_object(&ina_def_NSData.cls);
    d->bytes = malloc((size_t)(len > 0 ? len : 1));
    if (bytes && len > 0) memcpy(d->bytes, bytes, (size_t)len);
    d->len = len; d->cap = len > 0 ? len : 1;
    return d;
}
static void *data_with_bytes(InaClass *c, void *s, const void *bytes, unsigned long len) {
    (void)c;(void)s; return ina_nsdata_new(bytes, (long)len);
}
static const void *data_bytes(void *self, void *s) { (void)s; return ((InaData *)self)->bytes; }
static unsigned long data_length(void *self, void *s) { (void)s; return (unsigned long)((InaData *)self)->len; }
static void data_dealloc(void *self, void *s) { (void)s; free(((InaData *)self)->bytes); }
static void mutdata_append(void *self, void *s, const void *bytes, unsigned long len) {
    (void)s; InaData *d = self;
    if (d->len + (long)len > d->cap) {
        d->cap = (d->len + (long)len) * 2;
        d->bytes = realloc(d->bytes, (size_t)d->cap);
    }
    memcpy(d->bytes + d->len, bytes, len);
    d->len += (long)len;
}
static const InaHostMethod nsdata_methods[] = {
    {"bytes", "^v16@0:8", (void *)data_bytes},
    {"length", "Q16@0:8", (void *)data_length},
    {"dealloc", "v16@0:8", (void *)data_dealloc},
};
static const InaHostMethod nsdata_class_methods[] = {
    {"dataWithBytes:length:", "@32@0:8^v16Q24", (void *)data_with_bytes},
    {"data", "@16@0:8", (void *)data_with_bytes},
};
InaHostClassDef ina_def_NSData = {
    .methods = {3, nsdata_methods}, .class_methods = {2, nsdata_class_methods},
    .name = "NSData", .super_name = "NSObject", .instance_size = sizeof(InaData),
};
static const InaHostMethod mutdata_methods[] = {
    {"appendBytes:length:", "v32@0:8^v16Q24", (void *)mutdata_append},
    {"bytes", "^v16@0:8", (void *)data_bytes},
    {"length", "Q16@0:8", (void *)data_length},
    {"dealloc", "v16@0:8", (void *)data_dealloc},
};
InaHostClassDef ina_def_NSMutableData = {
    .methods = {4, mutdata_methods}, .class_methods = {2, nsdata_class_methods},
    .name = "NSMutableData", .super_name = "NSData", .instance_size = sizeof(InaData),
};

/* ---------------- NSURL / NSError / NSNull ---------------- */
static void *url_with_string(InaClass *c, void *s, void *str) {
    (void)c;(void)s;
    InaURL *u = ina_alloc_object(&ina_def_NSURL.cls);
    u->absolute = retain_obj(str);
    return u;
}
static void *url_absolute(void *self, void *s) { (void)s; return ((InaURL *)self)->absolute; }
static void *url_part(void *self, int which) {
    const char *a = ina_nsstring_utf8(((InaURL *)self)->absolute);
    const char *colon = strstr(a, "://");
    if (which == 0) /* scheme */
        return ina_nsstring_new(a, colon ? colon - a : 0);
    if (!colon) return ina_nsstring_new("", 0);
    const char *host = colon + 3;
    const char *slash = strchr(host, '/');
    if (which == 1) /* host */
        return ina_nsstring_new(host, slash ? slash - host : (long)strlen(host));
    return ina_nsstring_new(slash ? slash : "/", -1); /* path */
}
static void *url_scheme(void *self, void *s) { (void)s; return url_part(self, 0); }
static void *url_host(void *self, void *s) { (void)s; return url_part(self, 1); }
static void *url_path(void *self, void *s) { (void)s; return url_part(self, 2); }
static void url_dealloc(void *self, void *s) { (void)s; release_obj(((InaURL *)self)->absolute); }
static const InaHostMethod nsurl_methods[] = {
    {"absoluteString", "@16@0:8", (void *)url_absolute},
    {"scheme", "@16@0:8", (void *)url_scheme},
    {"host", "@16@0:8", (void *)url_host},
    {"path", "@16@0:8", (void *)url_path},
    {"description", "@16@0:8", (void *)url_absolute},
    {"dealloc", "v16@0:8", (void *)url_dealloc},
};
static const InaHostMethod nsurl_class_methods[] = {
    {"URLWithString:", "@24@0:8@16", (void *)url_with_string},
};
InaHostClassDef ina_def_NSURL = {
    .methods = {6, nsurl_methods}, .class_methods = {1, nsurl_class_methods},
    .name = "NSURL", .super_name = "NSObject", .instance_size = sizeof(InaURL),
};

static void *error_with(InaClass *c, void *s, void *domain, long code, void *info) {
    (void)c;(void)s;
    InaError *e = ina_alloc_object(&ina_def_NSError.cls);
    e->domain = retain_obj(domain); e->code = code; e->info = retain_obj(info);
    return e;
}
static void *error_domain(void *self, void *s) { (void)s; return ((InaError *)self)->domain; }
static long error_code(void *self, void *s) { (void)s; return ((InaError *)self)->code; }
static const InaHostMethod nserror_methods[] = {
    {"domain", "@16@0:8", (void *)error_domain},
    {"code", "q16@0:8", (void *)error_code},
};
static const InaHostMethod nserror_class_methods[] = {
    {"errorWithDomain:code:userInfo:", "@40@0:8@16q24@32", (void *)error_with},
};
InaHostClassDef ina_def_NSError = {
    .methods = {2, nserror_methods}, .class_methods = {1, nserror_class_methods},
    .name = "NSError", .super_name = "NSObject", .instance_size = sizeof(InaError),
};

static void *null_singleton;
static void *null_null(InaClass *c, void *s) {
    (void)s;
    if (!null_singleton) null_singleton = ina_alloc_object(c);
    return null_singleton;
}
static const InaHostMethod nsnull_class_methods[] = {
    {"null", "@16@0:8", (void *)null_null},
};
InaHostClassDef ina_def_NSNull = {
    .methods = {0, NULL}, .class_methods = {1, nsnull_class_methods},
    .name = "NSNull", .super_name = "NSObject", .instance_size = sizeof(void *),
};

/* ---------------- NSJSONSerialization ---------------- */
struct JsonParser { const char *p; const char *end; int failed; };
static void json_skip(struct JsonParser *j) {
    while (j->p < j->end && isspace((unsigned char)*j->p)) j->p++;
}
static void *json_parse_value(struct JsonParser *j);
static void *json_parse_string(struct JsonParser *j) {
    if (j->p >= j->end || *j->p != '"') { j->failed = 1; return NULL; }
    j->p++;
    size_t cap = 64, len = 0;
    char *buf = malloc(cap);
    while (j->p < j->end && *j->p != '"') {
        char ch = *j->p++;
        if (ch == '\\' && j->p < j->end) {
            char esc = *j->p++;
            switch (esc) {
            case 'n': ch = '\n'; break;
            case 't': ch = '\t'; break;
            case 'r': ch = '\r'; break;
            case 'b': ch = '\b'; break;
            case 'f': ch = '\f'; break;
            case 'u': {
                if (j->end - j->p < 4) { j->failed = 1; free(buf); return NULL; }
                unsigned code = 0;
                for (int i = 0; i < 4; i++) {
                    char h = *j->p++; code <<= 4;
                    code += isdigit((unsigned char)h) ? (unsigned)(h - '0')
                          : (unsigned)(tolower((unsigned char)h) - 'a' + 10);
                }
                /* encode BMP code point as UTF-8 (surrogates not paired) */
                char tmp[4]; int n = 0;
                if (code < 0x80) tmp[n++] = (char)code;
                else if (code < 0x800) {
                    tmp[n++] = (char)(0xc0 | (code >> 6));
                    tmp[n++] = (char)(0x80 | (code & 0x3f));
                } else {
                    tmp[n++] = (char)(0xe0 | (code >> 12));
                    tmp[n++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    tmp[n++] = (char)(0x80 | (code & 0x3f));
                }
                for (int i = 0; i < n; i++) {
                    if (len + 1 >= cap) { cap *= 2; buf = realloc(buf, cap); }
                    buf[len++] = tmp[i];
                }
                continue;
            }
            default: ch = esc; break;
            }
        }
        if (len + 1 >= cap) { cap *= 2; buf = realloc(buf, cap); }
        buf[len++] = ch;
    }
    if (j->p >= j->end) { j->failed = 1; free(buf); return NULL; }
    j->p++; /* closing quote */
    void *r = ina_nsstring_new(buf, (long)len);
    free(buf);
    return r;
}
static void *json_parse_value(struct JsonParser *j) {
    json_skip(j);
    if (j->p >= j->end) { j->failed = 1; return NULL; }
    char ch = *j->p;
    if (ch == '{') {
        j->p++;
        void *keys[256]; void *vals[256]; long n = 0;
        json_skip(j);
        if (j->p < j->end && *j->p == '}') { j->p++; return ina_nsdictionary_new(NULL, NULL, 0); }
        for (;;) {
            json_skip(j);
            void *key = json_parse_string(j);
            json_skip(j);
            if (j->failed || j->p >= j->end || *j->p != ':') { j->failed = 1; return NULL; }
            j->p++;
            void *val = json_parse_value(j);
            if (j->failed) return NULL;
            if (n < 256) { keys[n] = key; vals[n] = val; n++; }
            json_skip(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == '}') { j->p++; break; }
            j->failed = 1; return NULL;
        }
        return ina_nsdictionary_new(keys, vals, n);
    }
    if (ch == '[') {
        j->p++;
        void *items[1024]; long n = 0;
        json_skip(j);
        if (j->p < j->end && *j->p == ']') { j->p++; return ina_nsarray_new(NULL, 0); }
        for (;;) {
            void *val = json_parse_value(j);
            if (j->failed) return NULL;
            if (n < 1024) items[n++] = val;
            json_skip(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == ']') { j->p++; break; }
            j->failed = 1; return NULL;
        }
        return ina_nsarray_new(items, n);
    }
    if (ch == '"') return json_parse_string(j);
    if (!strncmp(j->p, "true", 4)) { j->p += 4; return ina_nsnumber_new_longlong(1); }
    if (!strncmp(j->p, "false", 5)) { j->p += 5; return ina_nsnumber_new_longlong(0); }
    if (!strncmp(j->p, "null", 4)) { j->p += 4; return null_null(&ina_def_NSNull.cls, NULL); }
    char *endp = NULL;
    double v = strtod(j->p, &endp);
    if (endp == j->p) { j->failed = 1; return NULL; }
    int is_int = 1;
    for (const char *q = j->p; q < endp; q++)
        if (*q == '.' || *q == 'e' || *q == 'E') is_int = 0;
    j->p = endp;
    return is_int ? ina_nsnumber_new_longlong((long long)v)
                  : ina_nsnumber_new_double(v);
}
static void json_write(void *obj, char **buf, size_t *len, size_t *cap);
static void json_append(char **buf, size_t *len, size_t *cap, const char *s, size_t n) {
    if (*len + n + 1 > *cap) {
        while (*len + n + 1 > *cap) *cap *= 2;
        *buf = realloc(*buf, *cap);
    }
    memcpy(*buf + *len, s, n); *len += n; (*buf)[*len] = 0;
}
static void json_write_string(const char *s, char **buf, size_t *len, size_t *cap) {
    json_append(buf, len, cap, "\"", 1);
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') { char t[2] = {'\\', (char)ch}; json_append(buf, len, cap, t, 2); }
        else if (ch == '\n') json_append(buf, len, cap, "\\n", 2);
        else if (ch == '\t') json_append(buf, len, cap, "\\t", 2);
        else if (ch == '\r') json_append(buf, len, cap, "\\r", 2);
        else if (ch < 0x20) {
            char t[8]; int n = snprintf(t, sizeof(t), "\\u%04x", ch);
            json_append(buf, len, cap, t, (size_t)n);
        } else json_append(buf, len, cap, s, 1);
    }
    json_append(buf, len, cap, "\"", 1);
}
static void json_write(void *obj, char **buf, size_t *len, size_t *cap) {
    if (!obj || obj == null_singleton) { json_append(buf, len, cap, "null", 4); return; }
    InaClass *cls = *(InaClass **)obj;
    if (ina_is_kind_of(obj, &ina_def_NSString.cls)) {
        json_write_string(ina_nsstring_utf8(obj), buf, len, cap);
    } else if (ina_is_kind_of(obj, &ina_def_NSNumber.cls)) {
        InaNumber *n = obj; char t[64];
        int m = n->kind == 1 ? snprintf(t, sizeof(t), "%g", n->d)
                             : snprintf(t, sizeof(t), "%lld", n->ll);
        json_append(buf, len, cap, t, (size_t)m);
    } else if (ina_is_kind_of(obj, &ina_def_NSArray.cls)) {
        InaArray *a = obj;
        json_append(buf, len, cap, "[", 1);
        for (long i = 0; i < a->count; i++) {
            if (i) json_append(buf, len, cap, ",", 1);
            json_write(a->items[i], buf, len, cap);
        }
        json_append(buf, len, cap, "]", 1);
    } else if (ina_is_kind_of(obj, &ina_def_NSDictionary.cls)) {
        InaDict *d = obj;
        json_append(buf, len, cap, "{", 1);
        for (long i = 0; i < d->count; i++) {
            if (i) json_append(buf, len, cap, ",", 1);
            json_write_string(ina_nsstring_utf8(d->keys[i]), buf, len, cap);
            json_append(buf, len, cap, ":", 1);
            json_write(d->vals[i], buf, len, cap);
        }
        json_append(buf, len, cap, "}", 1);
    } else {
        (void)cls;
        json_append(buf, len, cap, "null", 4);
    }
}
static void *json_object_with_data(InaClass *c, void *s, void *data,
                                   unsigned long options, void **error) {
    (void)c;(void)s;(void)options;
    InaData *d = data;
    struct JsonParser j = {(const char *)d->bytes,
                           (const char *)d->bytes + d->len, 0};
    void *r = json_parse_value(&j);
    if (j.failed) {
        if (error) *error = error_with(NULL, NULL,
                                       ina_nsstring_new("INAJSONErrorDomain", -1), 1, NULL);
        return NULL;
    }
    return r;
}
static void *json_data_with_object(InaClass *c, void *s, void *obj,
                                   unsigned long options, void **error) {
    (void)c;(void)s;(void)options;(void)error;
    size_t cap = 256, len = 0;
    char *buf = malloc(cap); buf[0] = 0;
    json_write(obj, &buf, &len, &cap);
    void *r = ina_nsdata_new(buf, (long)len);
    free(buf);
    return r;
}
static const InaHostMethod nsjson_class_methods[] = {
    {"JSONObjectWithData:options:error:", "@40@0:8@16Q24^@32", (void *)json_object_with_data},
    {"dataWithJSONObject:options:error:", "@40@0:8@16Q24^@32", (void *)json_data_with_object},
};
InaHostClassDef ina_def_NSJSONSerialization = {
    .methods = {0, NULL}, .class_methods = {2, nsjson_class_methods},
    .name = "NSJSONSerialization", .super_name = "NSObject", .instance_size = sizeof(void *),
};

/* ---------------- NSUserDefaults ---------------- */
typedef struct { void *isa; void *dict; } InaDefaults;
static void *defaults_singleton;
static const char *defaults_path(void) {
    static char path[1024];
    const char *env = getenv("INA_DEFAULTS_PATH");
    if (env) return env;
    const char *home = getenv("HOME");
    snprintf(path, sizeof(path), "%s/.ina-user-defaults.json", home ? home : ".");
    return path;
}
static void *defaults_standard(InaClass *c, void *s) {
    (void)s;
    if (defaults_singleton) return defaults_singleton;
    InaDefaults *d = ina_alloc_object(c);
    d->dict = ina_nsdictionary_new(NULL, NULL, 0);
    /* convert to mutable backing by swapping isa */
    *(InaClass **)d->dict = &ina_def_NSMutableDictionary.cls;
    FILE *f = fopen(defaults_path(), "rb");
    if (f) {
        fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
        char *buf = malloc((size_t)n + 1);
        if (fread(buf, 1, (size_t)n, f) == (size_t)n) {
            struct JsonParser j = {buf, buf + n, 0};
            void *parsed = json_parse_value(&j);
            if (!j.failed && parsed &&
                ina_is_kind_of(parsed, &ina_def_NSDictionary.cls)) {
                *(InaClass **)parsed = &ina_def_NSMutableDictionary.cls;
                d->dict = parsed;
            }
        }
        free(buf); fclose(f);
    }
    defaults_singleton = d;
    return d;
}
static void *defaults_get(void *self, void *s, void *key) {
    (void)s; return dict_get(((InaDefaults *)self)->dict, NULL, key);
}
static void defaults_set(void *self, void *s, void *val, void *key) {
    (void)s; mutdict_set(((InaDefaults *)self)->dict, NULL, val, key);
}
static int defaults_sync(void *self, void *s) {
    (void)s;
    void *data = json_data_with_object(NULL, NULL, ((InaDefaults *)self)->dict, 0, NULL);
    FILE *f = fopen(defaults_path(), "wb");
    if (!f) return 0;
    InaData *d = data;
    fwrite(d->bytes, 1, (size_t)d->len, f);
    fclose(f);
    return 1;
}
static const InaHostMethod nsdefaults_methods[] = {
    {"objectForKey:", "@24@0:8@16", (void *)defaults_get},
    {"setObject:forKey:", "v32@0:8@16@24", (void *)defaults_set},
    {"synchronize", "B16@0:8", (void *)defaults_sync},
};
static const InaHostMethod nsdefaults_class_methods[] = {
    {"standardUserDefaults", "@16@0:8", (void *)defaults_standard},
};
InaHostClassDef ina_def_NSUserDefaults = {
    .methods = {3, nsdefaults_methods}, .class_methods = {1, nsdefaults_class_methods},
    .name = "NSUserDefaults", .super_name = "NSObject", .instance_size = sizeof(InaDefaults),
};

/* ---------------- NSFileManager ---------------- */
static void *filemanager_singleton;
static void *fm_default(InaClass *c, void *s) {
    (void)s;
    if (!filemanager_singleton) filemanager_singleton = ina_alloc_object(c);
    return filemanager_singleton;
}
static int fm_exists(void *self, void *s, void *path) {
    (void)self;(void)s;
    struct stat st;
    return stat(ina_nsstring_utf8(path), &st) == 0;
}
static void *fm_contents(void *self, void *s, void *path) {
    (void)self;(void)s;
    FILE *f = fopen(ina_nsstring_utf8(path), "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    size_t got = fread(buf, 1, (size_t)n, f);
    fclose(f);
    void *r = ina_nsdata_new(buf, (long)got);
    free(buf);
    return r;
}
static int fm_create(void *self, void *s, void *path, void *contents, void *attrs) {
    (void)self;(void)s;(void)attrs;
    FILE *f = fopen(ina_nsstring_utf8(path), "wb");
    if (!f) return 0;
    if (contents) {
        InaData *d = contents;
        fwrite(d->bytes, 1, (size_t)d->len, f);
    }
    fclose(f);
    return 1;
}
static int fm_remove(void *self, void *s, void *path, void **error) {
    (void)self;(void)s;
    if (remove(ina_nsstring_utf8(path)) == 0) return 1;
    if (error) *error = error_with(NULL, NULL,
                                   ina_nsstring_new("INAFileErrorDomain", -1), 2, NULL);
    return 0;
}
static const InaHostMethod nsfm_methods[] = {
    {"fileExistsAtPath:", "B24@0:8@16", (void *)fm_exists},
    {"contentsAtPath:", "@24@0:8@16", (void *)fm_contents},
    {"createFileAtPath:contents:attributes:", "B40@0:8@16@24@32", (void *)fm_create},
    {"removeItemAtPath:error:", "B32@0:8@16^@24", (void *)fm_remove},
};
static const InaHostMethod nsfm_class_methods[] = {
    {"defaultManager", "@16@0:8", (void *)fm_default},
};
InaHostClassDef ina_def_NSFileManager = {
    .methods = {4, nsfm_methods}, .class_methods = {1, nsfm_class_methods},
    .name = "NSFileManager", .super_name = "NSObject", .instance_size = sizeof(void *),
};


/* ---------- swarm2: SideStore missing ObjC classes (clean-room) ----------
   Public API surface only; behaviour is ours and deliberately basic:
   alloc/init/description are inherited (NSObject/UIView/UIViewController),
   properties are stored in a side table keyed by object pointer (no
   instance-layout assumptions), a few factories/getters do the obvious
   thing, everything else is a safe no-op / nil / empty collection.
   This is NOT full UIKit/Foundation behaviour: no collection/table cell
   reuse pool beyond registered-class allocation, no layout/animation/
   gesture recognition, no timer/display-link firing, no storyboard/nib
   instantiation, no CoreData migration, no network services. */
typedef struct { void *isa; void *slots[15]; } InaSw2Obj;
typedef struct {
    void *obj; void *v[8]; long l[8]; double d[8];
} InaSw2Entry;
#define INA_SW2_ENTRIES 2048
static InaSw2Entry ina_sw2_table[INA_SW2_ENTRIES];
static InaSw2Entry *sw2_entry(void *obj, int create) {
    if (!obj) return NULL;
    unsigned h = (unsigned)(((uintptr_t)obj >> 4) * 2654435761u) &
                 (INA_SW2_ENTRIES - 1);
    for (int i = 0; i < INA_SW2_ENTRIES; i++) {
        InaSw2Entry *e = &ina_sw2_table[(h + i) & (INA_SW2_ENTRIES - 1)];
        if (e->obj == obj) return e;
        if (!e->obj) {
            if (!create) return NULL;
            e->obj = obj;
            return e;
        }
    }
    return NULL; /* table full: property storage degrades to no-op */
}
static void sw2_store(void *obj, int idx, void *val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->v[idx] = val;
}
static void *sw2_load(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->v[idx] : NULL;
}
static void sw2_store_l(void *obj, int idx, long val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->l[idx] = val;
}
static long sw2_load_l(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->l[idx] : 0;
}
static void sw2_store_d(void *obj, int idx, double val) {
    InaSw2Entry *e = sw2_entry(obj, 1);
    if (e) e->d[idx] = val;
}
static double sw2_load_d(void *obj, int idx) {
    InaSw2Entry *e = sw2_entry(obj, 0);
    return e ? e->d[idx] : 0;
}
static void *sw2_msg1(void *obj, const char *sel, void *arg) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? ((void *(*)(void *, void *, void *))imp)(obj, (void *)sel, arg)
               : NULL;
}
static void *sw2_new_of(InaClass *cls) {
    void *obj = ina_alloc_object(cls);
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls, "init");
    if (imp) imp(obj, (void *)"init");
    return obj;
}
static void *sw2_mut_array(void *obj, int idx) {
    void *arr = sw2_load(obj, idx);
    if (!arr) {
        InaClass *cls = ina_class_named("NSMutableArray");
        arr = cls ? sw2_new_of(cls) : NULL;
        sw2_store(obj, idx, arr);
    }
    return arr;
}
static void *sw2_mut_dict(void *obj, int idx) {
    void *dict = sw2_load(obj, idx);
    if (!dict) {
        InaClass *cls = ina_class_named("NSMutableDictionary");
        dict = cls ? sw2_new_of(cls) : NULL;
        sw2_store(obj, idx, dict);
    }
    return dict;
}
static void sw2_append(void *obj, int idx, void *val) {
    if (val) sw2_msg1(sw2_mut_array(obj, idx), "addObject:", val);
}
/* generic IMPs */
static void sw2_noop(void *s, void *sel) { (void)s; (void)sel; }
static void sw2_noop1(void *s, void *sel, void *a) { (void)s; (void)sel; (void)a; }
static void sw2_noop2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b;
}
static void sw2_noop3(void *s, void *sel, void *a, void *b, void *c) {
    (void)s; (void)sel; (void)a; (void)b; (void)c;
}
static void *sw2_ret_self(void *s, void *sel) { (void)sel; return s; }
static void *sw2_ret_nil(void *s, void *sel) { (void)s; (void)sel; return NULL; }
static void *sw2_ret_nil1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return NULL;
}
static void *sw2_ret_nil2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b; return NULL;
}
static void *sw2_ret_nil3(void *s, void *sel, void *a, void *b, void *c) {
    (void)s; (void)sel; (void)a; (void)b; (void)c; return NULL;
}
static int sw2_ret_true(void *s, void *sel) { (void)s; (void)sel; return 1; }
static int sw2_ret_false(void *s, void *sel) { (void)s; (void)sel; return 0; }
static int sw2_ret_false1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return 0;
}
static int sw2_ret_true_err1(void *s, void *sel, void **err) {
    (void)s; (void)sel; if (err) *err = NULL; return 1;
}
static int sw2_ret_false_err1(void *s, void *sel, void **err) {
    (void)s; (void)sel; if (err) *err = NULL; return 0;
}
static int sw2_ret_true_err2(void *s, void *sel, void *a, void **err) {
    (void)s; (void)sel; (void)a; if (err) *err = NULL; return 1;
}
static long sw2_ret_zero(void *s, void *sel) { (void)s; (void)sel; return 0; }
static long sw2_ret_one(void *s, void *sel) { (void)s; (void)sel; return 1; }
static long sw2_ret_zero1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return 0;
}
static void *sw2_empty_array(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_array1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_array2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b; return ina_nsarray_new(NULL, 0);
}
static void *sw2_empty_dict(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsdictionary_new(NULL, NULL, 0);
}
static void *sw2_empty_dict2(void *s, void *sel, void *a, void *b) {
    (void)s; (void)sel; (void)a; (void)b;
    return ina_nsdictionary_new(NULL, NULL, 0);
}
static void *sw2_empty_string(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsstring_new("", 0);
}
static void *sw2_empty_string1(void *s, void *sel, void *a) {
    (void)s; (void)sel; (void)a; return ina_nsstring_new("", 0);
}
static void *sw2_copy(void *s, void *sel, void *zone) {
    (void)sel; (void)zone;
    if (s) ina_set_refcount(s, ina_refcount(s) + 1);
    return s;
}
static void *sw2_init_self(void *s, void *sel) { (void)sel; return s; }
static void *sw2_init1(void *s, void *sel, void *a) {
    (void)sel; sw2_store(s, 0, a); return s;
}
static void *sw2_init2(void *s, void *sel, void *a, void *b) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); return s;
}
static void *sw2_init3(void *s, void *sel, void *a, void *b, void *c) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); sw2_store(s, 2, c);
    return s;
}
static void *sw2_init4(void *s, void *sel, void *a, void *b, void *c,
                       void *d) {
    (void)sel; sw2_store(s, 0, a); sw2_store(s, 1, b); sw2_store(s, 2, c);
    sw2_store(s, 3, d); return s;
}
static void *sw2_init_l0(void *s, void *sel, long a) {
    (void)sel; sw2_store_l(s, 0, a); return s;
}
static void *sw2_init_d0(void *s, void *sel, double a) {
    (void)sel; sw2_store_d(s, 0, a); return s;
}
static void *sw2_factory(InaClass *cls, void *sel) {
    (void)sel; return sw2_new_of(cls);
}
static void *sw2_factory1(InaClass *cls, void *sel, void *a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store(o, 0, a); return o;
}
static void *sw2_factory2(InaClass *cls, void *sel, void *a, void *b) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); return o;
}
static void *sw2_factory3(InaClass *cls, void *sel, void *a, void *b,
                          void *c) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); sw2_store(o, 2, c); return o;
}
static void *sw2_factory4(InaClass *cls, void *sel, void *a, void *b,
                          void *c, void *d) {
    (void)sel; void *o = sw2_new_of(cls);
    sw2_store(o, 0, a); sw2_store(o, 1, b); sw2_store(o, 2, c);
    sw2_store(o, 3, d); return o;
}
static void *sw2_factory_l0(InaClass *cls, void *sel, long a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store_l(o, 0, a); return o;
}
static void *sw2_factory_d0(InaClass *cls, void *sel, double a) {
    (void)sel; void *o = sw2_new_of(cls); sw2_store_d(o, 0, a); return o;
}
static void *sw2_arg1(void *s, void *sel, void *a) {
    (void)s; (void)sel; return a;
}
struct InaSw2Block { void *isa; int flags; int reserved;
                     void (*invoke)(void *, ...); };
static void sw2_invoke_void(void *block) {
    struct InaSw2Block *b = block;
    if (b && b->invoke) b->invoke(b);
}
static void sw2_invoke1(void *block, void *a) {
    struct InaSw2Block *b = block;
    if (b && b->invoke) ((void (*)(void *, void *))b->invoke)(b, a);
}

static void *sw2_get0(void *s, void *sel) { (void)sel; return sw2_load(s, 0); }
static __attribute__((unused)) void sw2_set0(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 0, a); }
static __attribute__((unused)) long sw2_lget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0); }
static __attribute__((unused)) void sw2_lset0(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 0, a); }
static __attribute__((unused)) int sw2_bget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0) != 0; }
static __attribute__((unused)) void sw2_bset0(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 0, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget0(void *s, void *sel) { (void)sel; return sw2_load_l(s, 0) == 0; }
static __attribute__((unused)) void sw2_invset0(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 0, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget0(void *s, void *sel) { (void)sel; return sw2_load_d(s, 0); }
static __attribute__((unused)) void sw2_dset0(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 0, a); }
static __attribute__((unused)) void sw2_append0(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 0, a); }
static void *sw2_array_get0(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 0); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count0(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 0); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get1(void *s, void *sel) { (void)sel; return sw2_load(s, 1); }
static __attribute__((unused)) void sw2_set1(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 1, a); }
static __attribute__((unused)) long sw2_lget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1); }
static __attribute__((unused)) void sw2_lset1(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 1, a); }
static __attribute__((unused)) int sw2_bget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1) != 0; }
static __attribute__((unused)) void sw2_bset1(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 1, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget1(void *s, void *sel) { (void)sel; return sw2_load_l(s, 1) == 0; }
static __attribute__((unused)) void sw2_invset1(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 1, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget1(void *s, void *sel) { (void)sel; return sw2_load_d(s, 1); }
static __attribute__((unused)) void sw2_dset1(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 1, a); }
static __attribute__((unused)) void sw2_append1(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 1, a); }
static void *sw2_array_get1(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 1); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count1(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 1); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get2(void *s, void *sel) { (void)sel; return sw2_load(s, 2); }
static __attribute__((unused)) void sw2_set2(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 2, a); }
static __attribute__((unused)) long sw2_lget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2); }
static __attribute__((unused)) void sw2_lset2(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 2, a); }
static __attribute__((unused)) int sw2_bget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2) != 0; }
static __attribute__((unused)) void sw2_bset2(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 2, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget2(void *s, void *sel) { (void)sel; return sw2_load_l(s, 2) == 0; }
static __attribute__((unused)) void sw2_invset2(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 2, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget2(void *s, void *sel) { (void)sel; return sw2_load_d(s, 2); }
static __attribute__((unused)) void sw2_dset2(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 2, a); }
static __attribute__((unused)) void sw2_append2(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 2, a); }
static void *sw2_array_get2(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 2); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count2(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 2); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get3(void *s, void *sel) { (void)sel; return sw2_load(s, 3); }
static __attribute__((unused)) void sw2_set3(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 3, a); }
static __attribute__((unused)) long sw2_lget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3); }
static __attribute__((unused)) void sw2_lset3(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 3, a); }
static __attribute__((unused)) int sw2_bget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3) != 0; }
static __attribute__((unused)) void sw2_bset3(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 3, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget3(void *s, void *sel) { (void)sel; return sw2_load_l(s, 3) == 0; }
static __attribute__((unused)) void sw2_invset3(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 3, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget3(void *s, void *sel) { (void)sel; return sw2_load_d(s, 3); }
static __attribute__((unused)) void sw2_dset3(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 3, a); }
static __attribute__((unused)) void sw2_append3(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 3, a); }
static void *sw2_array_get3(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 3); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count3(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 3); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get4(void *s, void *sel) { (void)sel; return sw2_load(s, 4); }
static __attribute__((unused)) void sw2_set4(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 4, a); }
static __attribute__((unused)) long sw2_lget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4); }
static __attribute__((unused)) void sw2_lset4(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 4, a); }
static __attribute__((unused)) int sw2_bget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4) != 0; }
static __attribute__((unused)) void sw2_bset4(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 4, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget4(void *s, void *sel) { (void)sel; return sw2_load_l(s, 4) == 0; }
static __attribute__((unused)) void sw2_invset4(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 4, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget4(void *s, void *sel) { (void)sel; return sw2_load_d(s, 4); }
static __attribute__((unused)) void sw2_dset4(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 4, a); }
static __attribute__((unused)) void sw2_append4(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 4, a); }
static void *sw2_array_get4(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 4); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count4(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 4); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get5(void *s, void *sel) { (void)sel; return sw2_load(s, 5); }
static __attribute__((unused)) void sw2_set5(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 5, a); }
static __attribute__((unused)) long sw2_lget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5); }
static __attribute__((unused)) void sw2_lset5(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 5, a); }
static __attribute__((unused)) int sw2_bget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5) != 0; }
static __attribute__((unused)) void sw2_bset5(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 5, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget5(void *s, void *sel) { (void)sel; return sw2_load_l(s, 5) == 0; }
static __attribute__((unused)) void sw2_invset5(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 5, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget5(void *s, void *sel) { (void)sel; return sw2_load_d(s, 5); }
static __attribute__((unused)) void sw2_dset5(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 5, a); }
static __attribute__((unused)) void sw2_append5(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 5, a); }
static void *sw2_array_get5(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 5); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count5(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 5); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get6(void *s, void *sel) { (void)sel; return sw2_load(s, 6); }
static __attribute__((unused)) void sw2_set6(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 6, a); }
static __attribute__((unused)) long sw2_lget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6); }
static __attribute__((unused)) void sw2_lset6(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 6, a); }
static __attribute__((unused)) int sw2_bget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6) != 0; }
static __attribute__((unused)) void sw2_bset6(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 6, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget6(void *s, void *sel) { (void)sel; return sw2_load_l(s, 6) == 0; }
static __attribute__((unused)) void sw2_invset6(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 6, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget6(void *s, void *sel) { (void)sel; return sw2_load_d(s, 6); }
static __attribute__((unused)) void sw2_dset6(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 6, a); }
static __attribute__((unused)) void sw2_append6(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 6, a); }
static void *sw2_array_get6(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 6); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count6(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 6); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }
static void *sw2_get7(void *s, void *sel) { (void)sel; return sw2_load(s, 7); }
static __attribute__((unused)) void sw2_set7(void *s, void *sel, void *a) { (void)sel; sw2_store(s, 7, a); }
static __attribute__((unused)) long sw2_lget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7); }
static __attribute__((unused)) void sw2_lset7(void *s, void *sel, long a) { (void)sel; sw2_store_l(s, 7, a); }
static __attribute__((unused)) int sw2_bget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7) != 0; }
static __attribute__((unused)) void sw2_bset7(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 7, a ? 1 : 0); }
static __attribute__((unused)) int sw2_invget7(void *s, void *sel) { (void)sel; return sw2_load_l(s, 7) == 0; }
static __attribute__((unused)) void sw2_invset7(void *s, void *sel, int a) { (void)sel; sw2_store_l(s, 7, a ? 0 : 1); }
static __attribute__((unused)) double sw2_dget7(void *s, void *sel) { (void)sel; return sw2_load_d(s, 7); }
static __attribute__((unused)) void sw2_dset7(void *s, void *sel, double a) { (void)sel; sw2_store_d(s, 7, a); }
static __attribute__((unused)) void sw2_append7(void *s, void *sel, void *a) { (void)sel; sw2_append(s, 7, a); }
static void *sw2_array_get7(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 7); return a ? a : ina_nsarray_new(NULL, 0); }
static __attribute__((unused)) unsigned long sw2_count7(void *s, void *sel) { (void)sel; void *a = sw2_load(s, 7); return a ? (unsigned long)(uintptr_t)sw2_msg1(a, "count", NULL) : 0; }

extern InaHostClassDef ina_def_AVAudioFile, ina_def_AVAudioPlayerNode, ina_def_CABasicAnimation, ina_def_CADisplayLink, ina_def_CAMediaTimingFunction, ina_def_INIntent, ina_def_INIntentResponse, ina_def_INInteraction, ina_def_INObject, ina_def_INObjectCollection, ina_def_INObjectResolutionResult, ina_def_INUIAddVoiceShortcutViewController, ina_def_LAContext, ina_def_MFMailComposeViewController, ina_def_NSPropertyDescription, ina_def_NSAttributeDescription, ina_def_NSAttributedString, ina_def_NSMutableAttributedString, ina_def_NSCollectionLayoutDimension, ina_def_NSCollectionLayoutEdgeSpacing, ina_def_NSCollectionLayoutItem, ina_def_NSCollectionLayoutBoundarySupplementaryItem, ina_def_NSCollectionLayoutGroup, ina_def_NSCollectionLayoutSection, ina_def_NSCollectionLayoutSize, ina_def_NSCollectionLayoutSpacing, ina_def_NSComparisonPredicate, ina_def_NSCompoundPredicate, ina_def_NSConstraintConflict, ina_def_NSTextCheckingResult, ina_def_NSDataDetector, ina_def_NSEntityMapping, ina_def_NSEntityMigrationPolicy, ina_def_NSException, ina_def_NSExpression, ina_def_NSFetchedPropertyDescription, ina_def_NSFetchedResultsController, ina_def_NSFileAccessIntent, ina_def_NSFileCoordinator, ina_def_NSFileHandle, ina_def_NSHTTPCookie, ina_def_NSHashTable, ina_def_NSIndexPath, ina_def_NSMapTable, ina_def_NSMappingModel, ina_def_NSMergePolicy, ina_def_NSMigrationManager, ina_def_NSOrderedSet, ina_def_NSMutableOrderedSet, ina_def_NSMutableParagraphStyle, ina_def_NSNetService, ina_def_NSNetServiceBrowser, ina_def_NSPersonNameComponentsFormatter, ina_def_NSPipe, ina_def_NSRelationshipDescription, ina_def_NSValueTransformer, ina_def_NSSecureUnarchiveFromDataTransformer, ina_def_NSStream, ina_def_NSTimer, ina_def_QLPreviewController;


typedef struct { void *isa; void *slots[19]; } InaSw2VC;
typedef struct { unsigned long location, length; } InaSw2Range;
typedef struct { double x, y, width, height; } InaSw2Rect;
static InaSw2Range sw2_zero_range(void *s, void *sel) {
    (void)s; (void)sel; return (InaSw2Range){0, 0};
}
static InaSw2Rect sw2_zero_rect(void *s, void *sel) {
    (void)s; (void)sel; return (InaSw2Rect){0, 0, 0, 0};
}
static void sw2_noop_rect(void *s, void *sel, InaSw2Rect r) {
    (void)s; (void)sel; (void)r;
}
static long sw2_ret_two(void *s, void *sel) { (void)s; (void)sel; return 2; }
static void sw2_avnode_play(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 0, 1);
}
static void sw2_avnode_pause(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 0, 0);
}
static void sw2_displaylink_invalidate(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 0, 1); /* isPaused */
}
static void *sw2_timing_factory(InaClass *cls, void *sel, double a, double b,
                                double c, double d) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store_d(o, 0, a); sw2_store_d(o, 1, b);
    sw2_store_d(o, 2, c); sw2_store_d(o, 3, d);
    return o;
}
static void *sw2_intent_response_init(void *s, void *sel, long code,
                                      void *activity) {
    (void)sel; sw2_store_l(s, 0, code); sw2_store(s, 1, activity); return s;
}
static int sw2_la_can_evaluate(void *s, void *sel, long policy, void **err) {
    (void)s; (void)sel; (void)policy; if (err) *err = NULL; return 0;
}
static void sw2_la_evaluate(void *s, void *sel, long policy, void *reason,
                            void *reply) {
    (void)s; (void)sel; (void)policy; (void)reason;
    struct InaSw2Block *b = reply;
    if (b && b->invoke)
        ((void (*)(void *, int, void *))b->invoke)(b, 0, NULL);
}
static void sw2_mail_body(void *s, void *sel, void *body, int is_html) {
    (void)sel; (void)is_html; sw2_store(s, 5, body);
}
static void *sw2_attr_string(void *s, void *sel) {
    (void)sel;
    void *str = sw2_load(s, 0);
    return str ? str : ina_nsstring_new("", 0);
}
static unsigned long sw2_attr_length(void *s, void *sel) {
    (void)sel;
    void *str = sw2_load(s, 0);
    return str ? (unsigned long)ina_nsstring_length(str) : 0;
}
static void sw2_mutattr_append(void *s, void *sel, void *other) {
    (void)sel;
    void *mine = sw2_load(s, 0);
    void *theirs = other ? sw2_msg1(other, "string", NULL) : NULL;
    const char *a = mine ? ina_nsstring_utf8(mine) : "";
    const char *b = theirs ? ina_nsstring_utf8(theirs) : "";
    size_t la = strlen(a), lb = strlen(b);
    char *buf = malloc(la + lb + 1);
    memcpy(buf, a, la); memcpy(buf + la, b, lb + 1);
    sw2_store(s, 0, ina_nsstring_new(buf, (long)(la + lb)));
    free(buf);
}
static void *sw2_mutattr_mutable_string(void *s, void *sel) {
    (void)sel;
    InaClass *cls = ina_class_named("NSMutableString");
    void *str = cls ? ina_alloc_object(cls) : NULL;
    if (str) sw2_msg1(str, "initWithUTF8String:",
                      (void *)ina_nsstring_utf8(sw2_load(s, 0)));
    return str;
}
static void *sw2_compound_init(void *s, void *sel, long type, void *subs) {
    (void)sel; sw2_store_l(s, 0, type); sw2_store(s, 1, subs); return s;
}
static void *sw2_detector_factory(InaClass *cls, void *sel, long types,
                                  void **err) {
    (void)sel; if (err) *err = NULL;
    void *o = sw2_new_of(cls);
    sw2_store_l(o, 1, types);
    return o;
}
static int sw2_migration_true4(void *s, void *sel, void *a, void *b, void *c,
                               void **err) {
    (void)s; (void)sel; (void)a; (void)b; (void)c;
    if (err) *err = NULL;
    return 1;
}
static int sw2_migration_migrate(void *s, void *sel, void *a, void *b,
                                 void *c, void *d, void *e, void *f, void *g,
                                 void **err) {
    (void)s; (void)sel; (void)a; (void)b; (void)c; (void)d; (void)e;
    (void)f; (void)g;
    if (err) *err = NULL;
    return 0; /* no CoreData migration in this subset */
}
__attribute__((noreturn)) static void ina_sw2_exception_throw(void *exc) {
    const char *name = "NSException", *reason = "";
    if (exc) {
        void *n = sw2_msg1(exc, "name", NULL);
        void *r = sw2_msg1(exc, "reason", NULL);
        if (n) name = ina_nsstring_utf8(n);
        if (r) reason = ina_nsstring_utf8(r);
    }
    /* No ObjC unwind/@catch in this runtime yet (personality is a stub):
       an uncaught throw ends the process, like _Unwind_Resume's _exit(73),
       instead of returning into code that assumes it never returns. */
    fprintf(stderr, "[ina] uncaught ObjC exception %s: %s\n", name, reason);
    _exit(73);
}
static void sw2_exception_raise(void *s, void *sel) {
    (void)sel; ina_sw2_exception_throw(s);
}
static void sw2_exception_raise_format(InaClass *cls, void *sel, void *name,
                                       void *format) {
    (void)sel; (void)format;
    void *exc = sw2_new_of(cls);
    sw2_store(exc, 0, name);
    ina_sw2_exception_throw(exc);
}
struct InaSw2Protocol { void *isa; const char *name; char pad[64]; };
static struct InaSw2Protocol ina_sw2_protocols[256];
static int ina_sw2_protocol_count;
static void *ina_sw2_get_protocol(const char *name) {
    if (!name) return NULL;
    for (int i = 0; i < ina_sw2_protocol_count; i++)
        if (!strcmp(ina_sw2_protocols[i].name, name))
            return &ina_sw2_protocols[i];
    if (ina_sw2_protocol_count >= 256) return NULL;
    struct InaSw2Protocol *p = &ina_sw2_protocols[ina_sw2_protocol_count++];
    p->isa = NULL;
    p->name = strdup(name);
    return p;
}
static void *sw2_expression_value(void *s, void *sel, void *obj, void *ctx) {
    (void)sel; (void)obj; (void)ctx; return sw2_load(s, 0);
}
static void sw2_coord_accessor(void *s, void *sel, void *url, long options,
                               void **err, void *accessor) {
    (void)s; (void)sel; (void)options;
    if (err) *err = NULL;
    sw2_invoke1(accessor, url); /* no file coordination; run accessor now */
}
static void sw2_coord_prepare(void *s, void *sel, void *a, long b, void *c,
                              long d, void **err, void *accessor) {
    (void)s; (void)sel; (void)a; (void)b; (void)c; (void)d;
    if (err) *err = NULL;
    sw2_invoke_void(accessor);
}
static void *sw2_filehandle_std(InaClass *cls, long fd) {
    void *o = sw2_new_of(cls);
    sw2_store_l(o, 0, fd);
    return o;
}
static void *sw2_filehandle_stdout(InaClass *cls, void *sel) {
    (void)sel; return sw2_filehandle_std(cls, 1);
}
static void *sw2_filehandle_stderr(InaClass *cls, void *sel) {
    (void)sel; return sw2_filehandle_std(cls, 2);
}
static void *sw2_filehandle_stdin(InaClass *cls, void *sel) {
    (void)sel; return sw2_filehandle_std(cls, 0);
}
static void sw2_filehandle_write(void *s, void *sel, void *data) {
    (void)sel;
    if (!data) return;
    long fd = sw2_load_l(s, 0);
    if (fd != 1 && fd != 2) return; /* file writes not implemented */
    const void *bytes = sw2_msg1(data, "bytes", NULL);
    long len = (long)(uintptr_t)sw2_msg1(data, "length", NULL);
    if (bytes && len > 0) {
        ssize_t done = write((int)fd, bytes, (size_t)len);
        (void)done;
    }
}
static int sw2_filehandle_write_err(void *s, void *sel, void *data,
                                    void **err) {
    if (err) *err = NULL;
    sw2_filehandle_write(s, sel, data);
    return 1;
}
static void *sw2_empty_data(void *s, void *sel) {
    (void)s; (void)sel; return ina_nsdata_new(NULL, 0);
}
static void *sw2_empty_data1(void *s, void *sel, unsigned long n) {
    (void)s; (void)sel; (void)n; return ina_nsdata_new(NULL, 0);
}
static void *sw2_cookie_field(void *s, const char *key) {
    void *props = sw2_load(s, 0);
    if (!props) return NULL;
    return sw2_msg1(props, "objectForKey:", ina_nsstring_new(key, -1));
}
static void *sw2_cookie_name(void *s, void *sel) {
    (void)sel; return sw2_cookie_field(s, "Name");
}
static void *sw2_cookie_value(void *s, void *sel) {
    (void)sel; return sw2_cookie_field(s, "Value");
}
static void *sw2_cookie_domain(void *s, void *sel) {
    (void)sel; return sw2_cookie_field(s, "Domain");
}
static void *sw2_cookie_path(void *s, void *sel) {
    (void)sel; return sw2_cookie_field(s, "Path");
}
static void *sw2_collection_any(void *s, void *sel) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    return arr ? sw2_msg1(arr, "firstObject", NULL) : NULL;
}
static int sw2_collection_contains(void *s, void *sel, void *obj) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    return arr && obj &&
           (int)(uintptr_t)sw2_msg1(arr, "containsObject:", obj);
}
static void sw2_collection_remove(void *s, void *sel, void *obj) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    if (!arr || !obj) return;
    void *kept = sw2_mut_array(s, 7);
    long n = (long)(uintptr_t)sw2_msg1(arr, "count", NULL);
    for (long i = 0; i < n; i++) {
        void *v = sw2_msg1(arr, "objectAtIndex:", (void *)(uintptr_t)i);
        if (v != obj) sw2_msg1(kept, "addObject:", v);
    }
    sw2_store(s, 0, kept);
    sw2_store(s, 7, NULL);
}
static void sw2_collection_clear(void *s, void *sel) {
    (void)sel; sw2_store(s, 0, NULL);
}
static void *sw2_collection_at(void *s, void *sel, unsigned long i) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    return arr ? sw2_msg1(arr, "objectAtIndex:", (void *)(uintptr_t)i) : NULL;
}
static void *sw2_collection_first(void *s, void *sel) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    return arr ? sw2_msg1(arr, "firstObject", NULL) : NULL;
}
static void *sw2_collection_last(void *s, void *sel) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    return arr ? sw2_msg1(arr, "lastObject", NULL) : NULL;
}
static long sw2_collection_index(void *s, void *sel, void *obj) {
    (void)sel;
    void *arr = sw2_load(s, 0);
    if (arr && obj) {
        long n = (long)(uintptr_t)sw2_msg1(arr, "count", NULL);
        for (long i = 0; i < n; i++)
            if (sw2_msg1(arr, "objectAtIndex:", (void *)(uintptr_t)i) == obj)
                return i;
    }
    return (long)0x7fffffffffffffffL; /* NSNotFound */
}
static void *sw2_indexpath_factory(InaClass *cls, void *sel, long item,
                                   long section) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store_l(o, 0, item); sw2_store_l(o, 1, section);
    return o;
}
static long sw2_indexpath_at(void *s, void *sel, unsigned long pos) {
    (void)sel;
    return pos == 0 ? sw2_load_l(s, 1) : sw2_load_l(s, 0);
}
static unsigned long sw2_maptable_count(void *s, void *sel) {
    (void)sel;
    void *dict = sw2_load(s, 0);
    return dict ? (unsigned long)(uintptr_t)sw2_msg1(dict, "count", NULL) : 0;
}
static void *sw2_maptable_get(void *s, void *sel, void *key) {
    (void)sel;
    void *dict = sw2_load(s, 0);
    return dict && key ? sw2_msg1(dict, "objectForKey:", key) : NULL;
}
static void sw2_maptable_set(void *s, void *sel, void *val, void *key) {
    (void)sel;
    if (!val || !key) return;
    void *dict = sw2_mut_dict(s, 0);
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)dict, "setObject:forKey:");
    if (imp)
        ((void (*)(void *, void *, void *, void *))imp)(
            dict, (void *)"setObject:forKey:", val, key);
}
static void *sw2_ordered_init(void *s, void *sel, void *array) {
    (void)sel;
    if (array) {
        long n = (long)(uintptr_t)sw2_msg1(array, "count", NULL);
        for (long i = 0; i < n; i++)
            sw2_append(s, 0,
                       sw2_msg1(array, "objectAtIndex:", (void *)(uintptr_t)i));
    }
    return s;
}
static void *sw2_ordered_init_object(void *s, void *sel, void *obj) {
    (void)sel; sw2_append(s, 0, obj); return s;
}
static void *sw2_ordered_factory(InaClass *cls, void *sel, void *array) {
    void *o = sw2_new_of(cls);
    return sw2_ordered_init(o, sel, array);
}
static void *sw2_ordered_factory_object(InaClass *cls, void *sel, void *obj) {
    void *o = sw2_new_of(cls);
    return sw2_ordered_init_object(o, sel, obj);
}
static void sw2_ordered_insert(void *s, void *sel, void *obj, unsigned long i) {
    (void)sel; (void)i; sw2_append(s, 0, obj); /* appended; order not kept */
}
static void *sw2_netservice_init(void *s, void *sel, void *domain, void *type,
                                 void *name, long port) {
    (void)sel;
    sw2_store(s, 0, domain); sw2_store(s, 1, type); sw2_store(s, 2, name);
    sw2_store_l(s, 0, port);
    return s;
}
static void *sw2_pipe_handle(void *s, int idx) {
    void *h = sw2_load(s, idx);
    if (!h) {
        h = sw2_new_of(&ina_def_NSFileHandle.cls);
        sw2_store(s, idx, h);
    }
    return h;
}
static void *sw2_pipe_reading(void *s, void *sel) {
    (void)sel; return sw2_pipe_handle(s, 0);
}
static void *sw2_pipe_writing(void *s, void *sel) {
    (void)sel; return sw2_pipe_handle(s, 1);
}
static void *sw2_transformer_class(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return ina_class_named("NSObject");
}
static void *sw2_timer_factory(InaClass *cls, void *sel, double interval,
                               void *target, void *selector, void *info,
                               int repeats) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store_d(o, 0, interval); sw2_store(o, 3, target);
    sw2_store(o, 4, selector); sw2_store(o, 2, info);
    sw2_store_l(o, 2, repeats ? 1 : 0);
    return o;
}
static void *sw2_timer_block_factory(InaClass *cls, void *sel, double interval,
                                     int repeats, void *block) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store_d(o, 0, interval); sw2_store_l(o, 2, repeats ? 1 : 0);
    sw2_store(o, 5, block);
    return o;
}
static void *sw2_timer_init(void *s, void *sel, void *fire_date,
                            double interval, void *target, void *selector,
                            void *info, int repeats) {
    (void)sel;
    sw2_store(s, 1, fire_date); sw2_store_d(s, 0, interval);
    sw2_store(s, 3, target); sw2_store(s, 4, selector);
    sw2_store(s, 2, info); sw2_store_l(s, 2, repeats ? 1 : 0);
    return s;
}
static void sw2_timer_fire(void *s, void *sel) {
    (void)sel;
    if (sw2_load_l(s, 1)) return; /* invalidated */
    void *block = sw2_load(s, 5);
    if (block) { sw2_invoke1(block, s); return; }
    void *target = sw2_load(s, 3);
    const char *action = sw2_load(s, 4);
    if (target && action) sw2_msg1(target, action, s);
}
static void sw2_timer_invalidate(void *s, void *sel) {
    (void)sel; sw2_store_l(s, 1, 1);
}


static void *sw2_compound_factory(InaClass *cls, void *sel, void *subs) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store(o, 1, subs);
    return o;
}
static void *sw2_comparison_factory(InaClass *cls, void *sel, void *left,
                                    void *right, long modifier, long type,
                                    long options) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store(o, 0, left); sw2_store(o, 1, right);
    sw2_store_l(o, 1, modifier); sw2_store_l(o, 0, type);
    sw2_store_l(o, 2, options);
    return o;
}
static void *sw2_file_intent_factory(InaClass *cls, void *sel, void *url,
                                     long options) {
    (void)sel;
    void *o = sw2_new_of(cls);
    sw2_store(o, 0, url); sw2_store_l(o, 0, options);
    return o;
}
static void *sw2_boundary_item_init(void *s, void *sel, void *size,
                                    void *kind, long alignment) {
    (void)sel;
    sw2_store(s, 0, size); sw2_store(s, 2, kind);
    sw2_store_l(s, 0, alignment);
    return s;
}

static const InaHostMethod ina_sw2_AVAudioFile_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initForReading:error:", "@32@0:8@16@24", (void *)sw2_init2},
    {"initForWriting:settings:error:", "@40@0:8@16@24@32", (void *)sw2_init3},
    {"fileFormat", "@16@0:8", (void *)sw2_ret_nil},
    {"processingFormat", "@16@0:8", (void *)sw2_ret_nil},
    {"url", "@16@0:8", (void *)sw2_get0},
    {"setUrl:", "v24@0:8@16", (void *)sw2_set0},
    {"length", "q16@0:8", (void *)sw2_lget0},
    {"setLength:", "v24@0:8q16", (void *)sw2_lset0},
    {"fileFormatSettings", "q16@0:8", (void *)sw2_lget1},
    {"setFileFormatSettings:", "v24@0:8q16", (void *)sw2_lset1},
};
InaHostClassDef ina_def_AVAudioFile = {
    .methods = {sizeof(ina_sw2_AVAudioFile_methods) /
                 sizeof(ina_sw2_AVAudioFile_methods[0]), ina_sw2_AVAudioFile_methods},
    .class_methods = {0, NULL},
    .name = "AVAudioFile", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_AVAudioPlayerNode_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"play", "@16@0:8", (void *)sw2_avnode_play},
    {"pause", "@16@0:8", (void *)sw2_avnode_pause},
    {"stop", "@16@0:8", (void *)sw2_avnode_pause},
    {"isPlaying", "B16@0:8", (void *)sw2_bget0},
    {"scheduleFile:atTime:completionHandler:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"scheduleBuffer:completionHandler:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"volume", "d16@0:8", (void *)sw2_dget0},
    {"setVolume:", "v24@0:8d16", (void *)sw2_dset0},
    {"pan", "d16@0:8", (void *)sw2_dget1},
    {"setPan:", "v24@0:8d16", (void *)sw2_dset1},
    {"rate", "d16@0:8", (void *)sw2_dget2},
    {"setRate:", "v24@0:8d16", (void *)sw2_dset2},
};
InaHostClassDef ina_def_AVAudioPlayerNode = {
    .methods = {sizeof(ina_sw2_AVAudioPlayerNode_methods) /
                 sizeof(ina_sw2_AVAudioPlayerNode_methods[0]), ina_sw2_AVAudioPlayerNode_methods},
    .class_methods = {0, NULL},
    .name = "AVAudioPlayerNode", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_CABasicAnimation_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"keyPath", "@16@0:8", (void *)sw2_get0},
    {"setKeyPath:", "v24@0:8@16", (void *)sw2_set0},
    {"fromValue", "@16@0:8", (void *)sw2_get1},
    {"setFromValue:", "v24@0:8@16", (void *)sw2_set1},
    {"toValue", "@16@0:8", (void *)sw2_get2},
    {"setToValue:", "v24@0:8@16", (void *)sw2_set2},
    {"byValue", "@16@0:8", (void *)sw2_get3},
    {"setByValue:", "v24@0:8@16", (void *)sw2_set3},
    {"fillMode", "@16@0:8", (void *)sw2_get4},
    {"setFillMode:", "v24@0:8@16", (void *)sw2_set4},
    {"timingFunction", "@16@0:8", (void *)sw2_get5},
    {"setTimingFunction:", "v24@0:8@16", (void *)sw2_set5},
    {"delegate", "@16@0:8", (void *)sw2_get6},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set6},
    {"duration", "d16@0:8", (void *)sw2_dget0},
    {"setDuration:", "v24@0:8d16", (void *)sw2_dset0},
    {"repeatCount", "d16@0:8", (void *)sw2_dget1},
    {"setRepeatCount:", "v24@0:8d16", (void *)sw2_dset1},
    {"beginTime", "d16@0:8", (void *)sw2_dget2},
    {"setBeginTime:", "v24@0:8d16", (void *)sw2_dset2},
    {"speed", "d16@0:8", (void *)sw2_dget3},
    {"setSpeed:", "v24@0:8d16", (void *)sw2_dset3},
    {"autoreverses", "B16@0:8", (void *)sw2_bget0},
    {"setautoreverses:", "v20@0:8B16", (void *)sw2_bset0},
    {"removedOnCompletion", "B16@0:8", (void *)sw2_invget1},
    {"setremovedOnCompletion:", "v20@0:8B16", (void *)sw2_invset1},
};
static const InaHostMethod ina_sw2_CABasicAnimation_class_methods[] = {
    {"animationWithKeyPath:", "@24@0:8@16", (void *)sw2_factory1},
    {"animation", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_CABasicAnimation = {
    .methods = {sizeof(ina_sw2_CABasicAnimation_methods) /
                 sizeof(ina_sw2_CABasicAnimation_methods[0]), ina_sw2_CABasicAnimation_methods},
    .class_methods = {sizeof(ina_sw2_CABasicAnimation_class_methods) / sizeof(ina_sw2_CABasicAnimation_class_methods[0]), ina_sw2_CABasicAnimation_class_methods},
    .name = "CABasicAnimation", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_CADisplayLink_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"addToRunLoop:forMode:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"removeFromRunLoop:forMode:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"invalidate", "@16@0:8", (void *)sw2_displaylink_invalidate},
    {"isPaused", "B16@0:8", (void *)sw2_bget0},
    {"setPaused:", "v20@0:8B16", (void *)sw2_bset0},
    {"timestamp", "d16@0:8", (void *)sw2_dget0},
    {"setTimestamp:", "v24@0:8d16", (void *)sw2_dset0},
    {"duration", "d16@0:8", (void *)sw2_dget1},
    {"setDuration:", "v24@0:8d16", (void *)sw2_dset1},
    {"preferredFramesPerSecond", "q16@0:8", (void *)sw2_lget0},
    {"setPreferredFramesPerSecond:", "v24@0:8q16", (void *)sw2_lset0},
    {"target", "@16@0:8", (void *)sw2_get0},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_CADisplayLink_class_methods[] = {
    {"displayLinkWithTarget:selector:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_CADisplayLink = {
    .methods = {sizeof(ina_sw2_CADisplayLink_methods) /
                 sizeof(ina_sw2_CADisplayLink_methods[0]), ina_sw2_CADisplayLink_methods},
    .class_methods = {sizeof(ina_sw2_CADisplayLink_class_methods) / sizeof(ina_sw2_CADisplayLink_class_methods[0]), ina_sw2_CADisplayLink_class_methods},
    .name = "CADisplayLink", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_CAMediaTimingFunction_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"name", "@16@0:8", (void *)sw2_get0},
    {"setName:", "v24@0:8@16", (void *)sw2_set0},
    {"getControlPointAtIndex:values:", "v32@0:8@16@24", (void *)sw2_noop2},
};
static const InaHostMethod ina_sw2_CAMediaTimingFunction_class_methods[] = {
    {"functionWithName:", "@24@0:8@16", (void *)sw2_factory1},
    {"functionWithControlPoints::::", "@16@0:8", (void *)sw2_timing_factory},
};
InaHostClassDef ina_def_CAMediaTimingFunction = {
    .methods = {sizeof(ina_sw2_CAMediaTimingFunction_methods) /
                 sizeof(ina_sw2_CAMediaTimingFunction_methods[0]), ina_sw2_CAMediaTimingFunction_methods},
    .class_methods = {sizeof(ina_sw2_CAMediaTimingFunction_class_methods) / sizeof(ina_sw2_CAMediaTimingFunction_class_methods[0]), ina_sw2_CAMediaTimingFunction_class_methods},
    .name = "CAMediaTimingFunction", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INIntent_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"intentDescription", "@16@0:8", (void *)sw2_get0},
    {"setIntentDescription:", "v24@0:8@16", (void *)sw2_set0},
    {"identifier", "@16@0:8", (void *)sw2_get1},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set1},
    {"donateInteractionWithCompletion:", "v24@0:8@16", (void *)sw2_noop1},
};
InaHostClassDef ina_def_INIntent = {
    .methods = {sizeof(ina_sw2_INIntent_methods) /
                 sizeof(ina_sw2_INIntent_methods[0]), ina_sw2_INIntent_methods},
    .class_methods = {0, NULL},
    .name = "INIntent", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INIntentResponse_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithCode:userActivity:", "@16@0:8", (void *)sw2_intent_response_init},
    {"code", "q16@0:8", (void *)sw2_lget0},
    {"setCode:", "v24@0:8q16", (void *)sw2_lset0},
    {"userActivity", "@16@0:8", (void *)sw2_get1},
    {"setUserActivity:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_INIntentResponse = {
    .methods = {sizeof(ina_sw2_INIntentResponse_methods) /
                 sizeof(ina_sw2_INIntentResponse_methods[0]), ina_sw2_INIntentResponse_methods},
    .class_methods = {0, NULL},
    .name = "INIntentResponse", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INInteraction_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithIntent:response:", "@32@0:8@16@24", (void *)sw2_init2},
    {"donateWithCompletion:", "v24@0:8@16", (void *)sw2_noop1},
    {"intent", "@16@0:8", (void *)sw2_get0},
    {"setIntent:", "v24@0:8@16", (void *)sw2_set0},
    {"response", "@16@0:8", (void *)sw2_get1},
    {"setResponse:", "v24@0:8@16", (void *)sw2_set1},
    {"identifier", "@16@0:8", (void *)sw2_get2},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set2},
};
InaHostClassDef ina_def_INInteraction = {
    .methods = {sizeof(ina_sw2_INInteraction_methods) /
                 sizeof(ina_sw2_INInteraction_methods[0]), ina_sw2_INInteraction_methods},
    .class_methods = {0, NULL},
    .name = "INInteraction", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INObject_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithIdentifier:displayString:", "@32@0:8@16@24", (void *)sw2_init2},
    {"identifier", "@16@0:8", (void *)sw2_get0},
    {"setIdentifier:", "v24@0:8@16", (void *)sw2_set0},
    {"displayString", "@16@0:8", (void *)sw2_get1},
    {"setDisplayString:", "v24@0:8@16", (void *)sw2_set1},
    {"pronunciationHint", "@16@0:8", (void *)sw2_get2},
    {"setPronunciationHint:", "v24@0:8@16", (void *)sw2_set2},
    {"alternativeSpeakableMatches", "@16@0:8", (void *)sw2_get3},
    {"setAlternativeSpeakableMatches:", "v24@0:8@16", (void *)sw2_set3},
};
InaHostClassDef ina_def_INObject = {
    .methods = {sizeof(ina_sw2_INObject_methods) /
                 sizeof(ina_sw2_INObject_methods[0]), ina_sw2_INObject_methods},
    .class_methods = {0, NULL},
    .name = "INObject", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INObjectCollection_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithSections:", "@24@0:8@16", (void *)sw2_init1},
    {"initWithItems:", "@24@0:8@16", (void *)sw2_init1},
    {"sections", "@16@0:8", (void *)sw2_get0},
    {"setSections:", "v24@0:8@16", (void *)sw2_set0},
    {"allItems", "@16@0:8", (void *)sw2_array_get0},
};
InaHostClassDef ina_def_INObjectCollection = {
    .methods = {sizeof(ina_sw2_INObjectCollection_methods) /
                 sizeof(ina_sw2_INObjectCollection_methods[0]), ina_sw2_INObjectCollection_methods},
    .class_methods = {0, NULL},
    .name = "INObjectCollection", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INObjectResolutionResult_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"resolvedObject", "@16@0:8", (void *)sw2_get0},
    {"setResolvedObject:", "v24@0:8@16", (void *)sw2_set0},
    {"resolutionResultCode", "q16@0:8", (void *)sw2_lget0},
    {"setResolutionResultCode:", "v24@0:8q16", (void *)sw2_lset0},
};
static const InaHostMethod ina_sw2_INObjectResolutionResult_class_methods[] = {
    {"successWithResolvedObject:", "@24@0:8@16", (void *)sw2_factory1},
    {"needsValue", "@16@0:8", (void *)sw2_factory},
    {"unsupported", "@16@0:8", (void *)sw2_factory},
    {"confirmationRequiredWithResolvedObject:", "@24@0:8@16", (void *)sw2_factory1},
};
InaHostClassDef ina_def_INObjectResolutionResult = {
    .methods = {sizeof(ina_sw2_INObjectResolutionResult_methods) /
                 sizeof(ina_sw2_INObjectResolutionResult_methods[0]), ina_sw2_INObjectResolutionResult_methods},
    .class_methods = {sizeof(ina_sw2_INObjectResolutionResult_class_methods) / sizeof(ina_sw2_INObjectResolutionResult_class_methods[0]), ina_sw2_INObjectResolutionResult_class_methods},
    .name = "INObjectResolutionResult", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_INUIAddVoiceShortcutViewController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithShortcut:", "@24@0:8@16", (void *)sw2_init1},
    {"shortcut", "@16@0:8", (void *)sw2_get0},
    {"setShortcut:", "v24@0:8@16", (void *)sw2_set0},
    {"delegate", "@16@0:8", (void *)sw2_get1},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_INUIAddVoiceShortcutViewController = {
    .methods = {sizeof(ina_sw2_INUIAddVoiceShortcutViewController_methods) /
                 sizeof(ina_sw2_INUIAddVoiceShortcutViewController_methods[0]), ina_sw2_INUIAddVoiceShortcutViewController_methods},
    .class_methods = {0, NULL},
    .name = "INUIAddVoiceShortcutViewController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_LAContext_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"canEvaluatePolicy:error:", "@16@0:8", (void *)sw2_la_can_evaluate},
    {"evaluatePolicy:localizedReason:reply:", "@16@0:8", (void *)sw2_la_evaluate},
    {"invalidate", "v16@0:8", (void *)sw2_noop},
    {"biometryType", "q16@0:8", (void *)sw2_lget0},
    {"setBiometryType:", "v24@0:8q16", (void *)sw2_lset0},
    {"localizedFallbackTitle", "@16@0:8", (void *)sw2_get1},
    {"setLocalizedFallbackTitle:", "v24@0:8@16", (void *)sw2_set1},
    {"localizedCancelTitle", "@16@0:8", (void *)sw2_get2},
    {"setLocalizedCancelTitle:", "v24@0:8@16", (void *)sw2_set2},
    {"touchIDAuthenticationAllowableReuseDuration", "d16@0:8", (void *)sw2_dget0},
    {"setTouchIDAuthenticationAllowableReuseDuration:", "v24@0:8d16", (void *)sw2_dset0},
};
InaHostClassDef ina_def_LAContext = {
    .methods = {sizeof(ina_sw2_LAContext_methods) /
                 sizeof(ina_sw2_LAContext_methods[0]), ina_sw2_LAContext_methods},
    .class_methods = {0, NULL},
    .name = "LAContext", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_MFMailComposeViewController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mailComposeDelegate", "@16@0:8", (void *)sw2_get0},
    {"setMailComposeDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"setToRecipients:", "v24@0:8@16", (void *)sw2_set1},
    {"setCcRecipients:", "v24@0:8@16", (void *)sw2_set2},
    {"setBccRecipients:", "v24@0:8@16", (void *)sw2_set3},
    {"setSubject:", "v24@0:8@16", (void *)sw2_set4},
    {"setMessageBody:isHTML:", "@16@0:8", (void *)sw2_mail_body},
    {"addAttachmentData:mimeType:fileName:", "v40@0:8@16@24@32", (void *)sw2_noop3},
};
static const InaHostMethod ina_sw2_MFMailComposeViewController_class_methods[] = {
    {"canSendMail", "B16@0:8", (void *)sw2_ret_false},
};
InaHostClassDef ina_def_MFMailComposeViewController = {
    .methods = {sizeof(ina_sw2_MFMailComposeViewController_methods) /
                 sizeof(ina_sw2_MFMailComposeViewController_methods[0]), ina_sw2_MFMailComposeViewController_methods},
    .class_methods = {sizeof(ina_sw2_MFMailComposeViewController_class_methods) / sizeof(ina_sw2_MFMailComposeViewController_class_methods[0]), ina_sw2_MFMailComposeViewController_class_methods},
    .name = "MFMailComposeViewController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};
static const InaHostMethod ina_sw2_NSPropertyDescription_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"name", "@16@0:8", (void *)sw2_get0},
    {"setName:", "v24@0:8@16", (void *)sw2_set0},
    {"userInfo", "@16@0:8", (void *)sw2_get1},
    {"setUserInfo:", "v24@0:8@16", (void *)sw2_set1},
    {"entity", "@16@0:8", (void *)sw2_get2},
    {"setEntity:", "v24@0:8@16", (void *)sw2_set2},
    {"validationPredicates", "@16@0:8", (void *)sw2_get3},
    {"setValidationPredicates:", "v24@0:8@16", (void *)sw2_set3},
    {"validationWarnings", "@16@0:8", (void *)sw2_get4},
    {"setValidationWarnings:", "v24@0:8@16", (void *)sw2_set4},
    {"isOptional", "B16@0:8", (void *)sw2_bget0},
    {"setOptional:", "v20@0:8B16", (void *)sw2_bset0},
    {"isTransient", "B16@0:8", (void *)sw2_bget1},
    {"setTransient:", "v20@0:8B16", (void *)sw2_bset1},
};
InaHostClassDef ina_def_NSPropertyDescription = {
    .methods = {sizeof(ina_sw2_NSPropertyDescription_methods) /
                 sizeof(ina_sw2_NSPropertyDescription_methods[0]), ina_sw2_NSPropertyDescription_methods},
    .class_methods = {0, NULL},
    .name = "NSPropertyDescription", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSAttributeDescription_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"attributeType", "q16@0:8", (void *)sw2_lget2},
    {"setAttributeType:", "v24@0:8q16", (void *)sw2_lset2},
    {"defaultValue", "@16@0:8", (void *)sw2_get5},
    {"setDefaultValue:", "v24@0:8@16", (void *)sw2_set5},
    {"valueTransformerName", "@16@0:8", (void *)sw2_get6},
    {"setValueTransformerName:", "v24@0:8@16", (void *)sw2_set6},
};
InaHostClassDef ina_def_NSAttributeDescription = {
    .methods = {sizeof(ina_sw2_NSAttributeDescription_methods) /
                 sizeof(ina_sw2_NSAttributeDescription_methods[0]), ina_sw2_NSAttributeDescription_methods},
    .class_methods = {0, NULL},
    .name = "NSAttributeDescription", .super_name = "NSPropertyDescription",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSAttributedString_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithString:", "@24@0:8@16", (void *)sw2_init1},
    {"initWithString:attributes:", "@32@0:8@16@24", (void *)sw2_init2},
    {"string", "@16@0:8", (void *)sw2_attr_string},
    {"length", "@16@0:8", (void *)sw2_attr_length},
    {"attributesAtIndex:effectiveRange:", "@16@0:8", (void *)sw2_empty_dict2},
    {"attribute:atIndex:effectiveRange:", "@40@0:8@16@24@32", (void *)sw2_ret_nil3},
    {"attributedSubstringFromRange:", "@16@0:8", (void *)sw2_ret_self},
    {"attributes", "@16@0:8", (void *)sw2_get1},
    {"setAttributes:", "v24@0:8@16", (void *)sw2_set1},
};
InaHostClassDef ina_def_NSAttributedString = {
    .methods = {sizeof(ina_sw2_NSAttributedString_methods) /
                 sizeof(ina_sw2_NSAttributedString_methods[0]), ina_sw2_NSAttributedString_methods},
    .class_methods = {0, NULL},
    .name = "NSAttributedString", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMutableAttributedString_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"appendAttributedString:", "@16@0:8", (void *)sw2_mutattr_append},
    {"insertAttributedString:atIndex:", "@16@0:8", (void *)sw2_mutattr_append},
    {"addAttribute:value:range:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"addAttributes:range:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"setAttributes:range:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"removeAttribute:range:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"replaceCharactersInRange:withString:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"mutableString", "@16@0:8", (void *)sw2_mutattr_mutable_string},
};
InaHostClassDef ina_def_NSMutableAttributedString = {
    .methods = {sizeof(ina_sw2_NSMutableAttributedString_methods) /
                 sizeof(ina_sw2_NSMutableAttributedString_methods[0]), ina_sw2_NSMutableAttributedString_methods},
    .class_methods = {0, NULL},
    .name = "NSMutableAttributedString", .super_name = "NSAttributedString",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutDimension_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"dimension", "d16@0:8", (void *)sw2_dget0},
    {"setDimension:", "v24@0:8d16", (void *)sw2_dset0},
    {"isFractional", "B16@0:8", (void *)sw2_bget0},
    {"setFractional:", "v20@0:8B16", (void *)sw2_bset0},
    {"isEstimated", "B16@0:8", (void *)sw2_bget1},
    {"setEstimated:", "v20@0:8B16", (void *)sw2_bset1},
    {"isAbsolute", "B16@0:8", (void *)sw2_bget2},
    {"setAbsolute:", "v20@0:8B16", (void *)sw2_bset2},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutDimension_class_methods[] = {
    {"fractionalWidthDimension:", "@24@0:8d16", (void *)sw2_factory_d0},
    {"fractionalHeightDimension:", "@24@0:8d16", (void *)sw2_factory_d0},
    {"absoluteDimension:", "@24@0:8d16", (void *)sw2_factory_d0},
    {"estimatedDimension:", "@24@0:8d16", (void *)sw2_factory_d0},
};
InaHostClassDef ina_def_NSCollectionLayoutDimension = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutDimension_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutDimension_methods[0]), ina_sw2_NSCollectionLayoutDimension_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutDimension_class_methods) / sizeof(ina_sw2_NSCollectionLayoutDimension_class_methods[0]), ina_sw2_NSCollectionLayoutDimension_class_methods},
    .name = "NSCollectionLayoutDimension", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutEdgeSpacing_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"leading", "@16@0:8", (void *)sw2_get0},
    {"setLeading:", "v24@0:8@16", (void *)sw2_set0},
    {"top", "@16@0:8", (void *)sw2_get1},
    {"setTop:", "v24@0:8@16", (void *)sw2_set1},
    {"trailing", "@16@0:8", (void *)sw2_get2},
    {"setTrailing:", "v24@0:8@16", (void *)sw2_set2},
    {"bottom", "@16@0:8", (void *)sw2_get3},
    {"setBottom:", "v24@0:8@16", (void *)sw2_set3},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutEdgeSpacing_class_methods[] = {
    {"spacingWithLeading:top:trailing:bottom:", "@48@0:8@16@24@32@40", (void *)sw2_factory4},
};
InaHostClassDef ina_def_NSCollectionLayoutEdgeSpacing = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutEdgeSpacing_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutEdgeSpacing_methods[0]), ina_sw2_NSCollectionLayoutEdgeSpacing_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutEdgeSpacing_class_methods) / sizeof(ina_sw2_NSCollectionLayoutEdgeSpacing_class_methods[0]), ina_sw2_NSCollectionLayoutEdgeSpacing_class_methods},
    .name = "NSCollectionLayoutEdgeSpacing", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutItem_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"layoutSize", "@16@0:8", (void *)sw2_get0},
    {"setLayoutSize:", "v24@0:8@16", (void *)sw2_set0},
    {"edgeSpacing", "@16@0:8", (void *)sw2_get1},
    {"setEdgeSpacing:", "v24@0:8@16", (void *)sw2_set1},
    {"contentInsets", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)sw2_zero_rect},
    {"setContentInsets:", "@16@0:8", (void *)sw2_noop_rect},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutItem_class_methods[] = {
    {"itemWithLayoutSize:", "@24@0:8@16", (void *)sw2_factory1},
    {"itemWithLayoutSize:supplementaryItems:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_NSCollectionLayoutItem = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutItem_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutItem_methods[0]), ina_sw2_NSCollectionLayoutItem_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutItem_class_methods) / sizeof(ina_sw2_NSCollectionLayoutItem_class_methods[0]), ina_sw2_NSCollectionLayoutItem_class_methods},
    .name = "NSCollectionLayoutItem", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutBoundarySupplementaryItem_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithLayoutSize:elementKind:alignment:", "@40@0:8@16@24q32", (void *)sw2_boundary_item_init},
    {"elementKind", "@16@0:8", (void *)sw2_get2},
    {"setElementKind:", "v24@0:8@16", (void *)sw2_set2},
    {"alignment", "q16@0:8", (void *)sw2_lget0},
    {"setAlignment:", "v24@0:8q16", (void *)sw2_lset0},
    {"pinToVisibleBounds", "B16@0:8", (void *)sw2_bget1},
    {"setpinToVisibleBounds:", "v20@0:8B16", (void *)sw2_bset1},
};
InaHostClassDef ina_def_NSCollectionLayoutBoundarySupplementaryItem = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutBoundarySupplementaryItem_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutBoundarySupplementaryItem_methods[0]), ina_sw2_NSCollectionLayoutBoundarySupplementaryItem_methods},
    .class_methods = {0, NULL},
    .name = "NSCollectionLayoutBoundarySupplementaryItem", .super_name = "NSCollectionLayoutItem",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutGroup_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"subitems", "@16@0:8", (void *)sw2_get1},
    {"setSubitems:", "v24@0:8@16", (void *)sw2_set1},
    {"interItemSpacing", "@16@0:8", (void *)sw2_get3},
    {"setInterItemSpacing:", "v24@0:8@16", (void *)sw2_set3},
    {"count", "q16@0:8", (void *)sw2_lget1},
    {"setCount:", "v24@0:8q16", (void *)sw2_lset1},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutGroup_class_methods[] = {
    {"horizontalGroupWithLayoutSize:subitems:", "@32@0:8@16@24", (void *)sw2_factory2},
    {"verticalGroupWithLayoutSize:subitems:", "@32@0:8@16@24", (void *)sw2_factory2},
    {"horizontalGroupWithLayoutSize:repeatingSubitem:count:", "@40@0:8@16@24@32", (void *)sw2_factory3},
    {"verticalGroupWithLayoutSize:repeatingSubitem:count:", "@40@0:8@16@24@32", (void *)sw2_factory3},
};
InaHostClassDef ina_def_NSCollectionLayoutGroup = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutGroup_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutGroup_methods[0]), ina_sw2_NSCollectionLayoutGroup_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutGroup_class_methods) / sizeof(ina_sw2_NSCollectionLayoutGroup_class_methods[0]), ina_sw2_NSCollectionLayoutGroup_class_methods},
    .name = "NSCollectionLayoutGroup", .super_name = "NSCollectionLayoutItem",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSection_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"group", "@16@0:8", (void *)sw2_get0},
    {"setGroup:", "v24@0:8@16", (void *)sw2_set0},
    {"boundarySupplementaryItems", "@16@0:8", (void *)sw2_get1},
    {"setBoundarySupplementaryItems:", "v24@0:8@16", (void *)sw2_set1},
    {"decorationItems", "@16@0:8", (void *)sw2_get2},
    {"setDecorationItems:", "v24@0:8@16", (void *)sw2_set2},
    {"interGroupSpacing", "d16@0:8", (void *)sw2_dget0},
    {"setInterGroupSpacing:", "v24@0:8d16", (void *)sw2_dset0},
    {"orthogonalScrollingBehavior", "q16@0:8", (void *)sw2_lget0},
    {"setOrthogonalScrollingBehavior:", "v24@0:8q16", (void *)sw2_lset0},
    {"supplementariesFollowContentInsets", "B16@0:8", (void *)sw2_bget1},
    {"setsupplementariesFollowContentInsets:", "v20@0:8B16", (void *)sw2_bset1},
    {"contentInsets", "{CGRect={CGPoint=dd}{CGSize=dd}}16@0:8", (void *)sw2_zero_rect},
    {"setContentInsets:", "@16@0:8", (void *)sw2_noop_rect},
    {"visibleItemsInvalidationHandler", "@16@0:8", (void *)sw2_get3},
    {"setVisibleItemsInvalidationHandler:", "v24@0:8@16", (void *)sw2_set3},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSection_class_methods[] = {
    {"sectionWithGroup:", "@24@0:8@16", (void *)sw2_factory1},
};
InaHostClassDef ina_def_NSCollectionLayoutSection = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutSection_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutSection_methods[0]), ina_sw2_NSCollectionLayoutSection_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutSection_class_methods) / sizeof(ina_sw2_NSCollectionLayoutSection_class_methods[0]), ina_sw2_NSCollectionLayoutSection_class_methods},
    .name = "NSCollectionLayoutSection", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSize_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"widthDimension", "@16@0:8", (void *)sw2_get0},
    {"setWidthDimension:", "v24@0:8@16", (void *)sw2_set0},
    {"heightDimension", "@16@0:8", (void *)sw2_get1},
    {"setHeightDimension:", "v24@0:8@16", (void *)sw2_set1},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSize_class_methods[] = {
    {"sizeWithWidthDimension:heightDimension:", "@32@0:8@16@24", (void *)sw2_factory2},
};
InaHostClassDef ina_def_NSCollectionLayoutSize = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutSize_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutSize_methods[0]), ina_sw2_NSCollectionLayoutSize_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutSize_class_methods) / sizeof(ina_sw2_NSCollectionLayoutSize_class_methods[0]), ina_sw2_NSCollectionLayoutSize_class_methods},
    .name = "NSCollectionLayoutSize", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSpacing_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"spacing", "d16@0:8", (void *)sw2_dget0},
    {"setSpacing:", "v24@0:8d16", (void *)sw2_dset0},
    {"isFlexible", "B16@0:8", (void *)sw2_bget0},
    {"setFlexible:", "v20@0:8B16", (void *)sw2_bset0},
    {"isFixed", "B16@0:8", (void *)sw2_bget1},
    {"setFixed:", "v20@0:8B16", (void *)sw2_bset1},
};
static const InaHostMethod ina_sw2_NSCollectionLayoutSpacing_class_methods[] = {
    {"flexibleSpacing:", "@24@0:8d16", (void *)sw2_factory_d0},
    {"fixedSpacing:", "@24@0:8d16", (void *)sw2_factory_d0},
};
InaHostClassDef ina_def_NSCollectionLayoutSpacing = {
    .methods = {sizeof(ina_sw2_NSCollectionLayoutSpacing_methods) /
                 sizeof(ina_sw2_NSCollectionLayoutSpacing_methods[0]), ina_sw2_NSCollectionLayoutSpacing_methods},
    .class_methods = {sizeof(ina_sw2_NSCollectionLayoutSpacing_class_methods) / sizeof(ina_sw2_NSCollectionLayoutSpacing_class_methods[0]), ina_sw2_NSCollectionLayoutSpacing_class_methods},
    .name = "NSCollectionLayoutSpacing", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSComparisonPredicate_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"leftExpression", "@16@0:8", (void *)sw2_get0},
    {"setLeftExpression:", "v24@0:8@16", (void *)sw2_set0},
    {"rightExpression", "@16@0:8", (void *)sw2_get1},
    {"setRightExpression:", "v24@0:8@16", (void *)sw2_set1},
    {"predicateOperatorType", "q16@0:8", (void *)sw2_lget0},
    {"setPredicateOperatorType:", "v24@0:8q16", (void *)sw2_lset0},
    {"comparisonPredicateModifier", "q16@0:8", (void *)sw2_lget1},
    {"setComparisonPredicateModifier:", "v24@0:8q16", (void *)sw2_lset1},
    {"options", "q16@0:8", (void *)sw2_lget2},
    {"setOptions:", "v24@0:8q16", (void *)sw2_lset2},
};
static const InaHostMethod ina_sw2_NSComparisonPredicate_class_methods[] = {
    {"predicateWithLeftExpression:rightExpression:modifier:type:options:", "@48@0:8@16@24@32@40", (void *)sw2_comparison_factory},
};
InaHostClassDef ina_def_NSComparisonPredicate = {
    .methods = {sizeof(ina_sw2_NSComparisonPredicate_methods) /
                 sizeof(ina_sw2_NSComparisonPredicate_methods[0]), ina_sw2_NSComparisonPredicate_methods},
    .class_methods = {sizeof(ina_sw2_NSComparisonPredicate_class_methods) / sizeof(ina_sw2_NSComparisonPredicate_class_methods[0]), ina_sw2_NSComparisonPredicate_class_methods},
    .name = "NSComparisonPredicate", .super_name = "NSPredicate",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSCompoundPredicate_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithType:subpredicates:", "@16@0:8", (void *)sw2_compound_init},
    {"compoundPredicateType", "q16@0:8", (void *)sw2_lget0},
    {"setCompoundPredicateType:", "v24@0:8q16", (void *)sw2_lset0},
    {"subpredicates", "@16@0:8", (void *)sw2_array_get1},
    {"setSubpredicates:", "v24@0:8@16", (void *)sw2_set1},
};
static const InaHostMethod ina_sw2_NSCompoundPredicate_class_methods[] = {
    {"andPredicateWithSubpredicates:", "@24@0:8@16", (void *)sw2_compound_factory},
    {"orPredicateWithSubpredicates:", "@24@0:8@16", (void *)sw2_compound_factory},
    {"notPredicateWithSubpredicate:", "@24@0:8@16", (void *)sw2_compound_factory},
};
InaHostClassDef ina_def_NSCompoundPredicate = {
    .methods = {sizeof(ina_sw2_NSCompoundPredicate_methods) /
                 sizeof(ina_sw2_NSCompoundPredicate_methods[0]), ina_sw2_NSCompoundPredicate_methods},
    .class_methods = {sizeof(ina_sw2_NSCompoundPredicate_class_methods) / sizeof(ina_sw2_NSCompoundPredicate_class_methods[0]), ina_sw2_NSCompoundPredicate_class_methods},
    .name = "NSCompoundPredicate", .super_name = "NSPredicate",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSConstraintConflict_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithDatabaseIdentifier:conflictingObjects:", "@32@0:8@16@24", (void *)sw2_init2},
    {"databaseIdentifier", "@16@0:8", (void *)sw2_get0},
    {"setDatabaseIdentifier:", "v24@0:8@16", (void *)sw2_set0},
    {"conflictingObjects", "@16@0:8", (void *)sw2_get1},
    {"setConflictingObjects:", "v24@0:8@16", (void *)sw2_set1},
    {"constraint", "@16@0:8", (void *)sw2_get2},
    {"setConstraint:", "v24@0:8@16", (void *)sw2_set2},
};
InaHostClassDef ina_def_NSConstraintConflict = {
    .methods = {sizeof(ina_sw2_NSConstraintConflict_methods) /
                 sizeof(ina_sw2_NSConstraintConflict_methods[0]), ina_sw2_NSConstraintConflict_methods},
    .class_methods = {0, NULL},
    .name = "NSConstraintConflict", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSTextCheckingResult_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"resultType", "q16@0:8", (void *)sw2_lget0},
    {"setResultType:", "v24@0:8q16", (void *)sw2_lset0},
    {"URL", "@16@0:8", (void *)sw2_get1},
    {"setURL:", "v24@0:8@16", (void *)sw2_set1},
    {"phoneNumber", "@16@0:8", (void *)sw2_get2},
    {"setPhoneNumber:", "v24@0:8@16", (void *)sw2_set2},
    {"date", "@16@0:8", (void *)sw2_get3},
    {"setDate:", "v24@0:8@16", (void *)sw2_set3},
    {"regularExpression", "@16@0:8", (void *)sw2_get4},
    {"setRegularExpression:", "v24@0:8@16", (void *)sw2_set4},
    {"duration", "d16@0:8", (void *)sw2_dget0},
    {"setDuration:", "v24@0:8d16", (void *)sw2_dset0},
    {"range", "{NSRange=QQ}16@0:8", (void *)sw2_zero_range},
};
InaHostClassDef ina_def_NSTextCheckingResult = {
    .methods = {sizeof(ina_sw2_NSTextCheckingResult_methods) /
                 sizeof(ina_sw2_NSTextCheckingResult_methods[0]), ina_sw2_NSTextCheckingResult_methods},
    .class_methods = {0, NULL},
    .name = "NSTextCheckingResult", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSDataDetector_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"checkingTypes", "q16@0:8", (void *)sw2_lget1},
    {"setCheckingTypes:", "v24@0:8q16", (void *)sw2_lset1},
    {"enumerateMatchesInString:options:range:usingBlock:", "v40@0:8@16@24@32", (void *)sw2_noop3},
    {"matchesInString:options:range:", "@16@0:8", (void *)sw2_empty_array},
};
static const InaHostMethod ina_sw2_NSDataDetector_class_methods[] = {
    {"dataDetectorWithTypes:error:", "@16@0:8", (void *)sw2_detector_factory},
};
InaHostClassDef ina_def_NSDataDetector = {
    .methods = {sizeof(ina_sw2_NSDataDetector_methods) /
                 sizeof(ina_sw2_NSDataDetector_methods[0]), ina_sw2_NSDataDetector_methods},
    .class_methods = {sizeof(ina_sw2_NSDataDetector_class_methods) / sizeof(ina_sw2_NSDataDetector_class_methods[0]), ina_sw2_NSDataDetector_class_methods},
    .name = "NSDataDetector", .super_name = "NSTextCheckingResult",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSEntityMapping_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"name", "@16@0:8", (void *)sw2_get0},
    {"setName:", "v24@0:8@16", (void *)sw2_set0},
    {"sourceEntityName", "@16@0:8", (void *)sw2_get1},
    {"setSourceEntityName:", "v24@0:8@16", (void *)sw2_set1},
    {"destinationEntityName", "@16@0:8", (void *)sw2_get2},
    {"setDestinationEntityName:", "v24@0:8@16", (void *)sw2_set2},
    {"attributeMappings", "@16@0:8", (void *)sw2_get3},
    {"setAttributeMappings:", "v24@0:8@16", (void *)sw2_set3},
    {"relationshipMappings", "@16@0:8", (void *)sw2_get4},
    {"setRelationshipMappings:", "v24@0:8@16", (void *)sw2_set4},
    {"sourceExpression", "@16@0:8", (void *)sw2_get5},
    {"setSourceExpression:", "v24@0:8@16", (void *)sw2_set5},
    {"mappingType", "q16@0:8", (void *)sw2_lget0},
    {"setMappingType:", "v24@0:8q16", (void *)sw2_lset0},
};
InaHostClassDef ina_def_NSEntityMapping = {
    .methods = {sizeof(ina_sw2_NSEntityMapping_methods) /
                 sizeof(ina_sw2_NSEntityMapping_methods[0]), ina_sw2_NSEntityMapping_methods},
    .class_methods = {0, NULL},
    .name = "NSEntityMapping", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSEntityMigrationPolicy_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"beginEntityMapping:manager:error:", "B32@0:8@16^@24", (void *)sw2_ret_true_err2},
    {"createDestinationInstancesForSourceInstance:entityMapping:manager:error:", "@16@0:8", (void *)sw2_migration_true4},
    {"endEntityMapping:manager:error:", "B32@0:8@16^@24", (void *)sw2_ret_true_err2},
    {"createRelationshipsForDestinationInstance:entityMapping:manager:error:", "@16@0:8", (void *)sw2_migration_true4},
    {"endInstanceCreationForEntityMapping:manager:error:", "B32@0:8@16^@24", (void *)sw2_ret_true_err2},
};
InaHostClassDef ina_def_NSEntityMigrationPolicy = {
    .methods = {sizeof(ina_sw2_NSEntityMigrationPolicy_methods) /
                 sizeof(ina_sw2_NSEntityMigrationPolicy_methods[0]), ina_sw2_NSEntityMigrationPolicy_methods},
    .class_methods = {0, NULL},
    .name = "NSEntityMigrationPolicy", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSException_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithName:reason:userInfo:", "@40@0:8@16@24@32", (void *)sw2_init3},
    {"raise", "@16@0:8", (void *)sw2_exception_raise},
    {"callStackSymbols", "@16@0:8", (void *)sw2_empty_array},
    {"callStackReturnAddresses", "@16@0:8", (void *)sw2_empty_array},
    {"name", "@16@0:8", (void *)sw2_get0},
    {"setName:", "v24@0:8@16", (void *)sw2_set0},
    {"reason", "@16@0:8", (void *)sw2_get1},
    {"setReason:", "v24@0:8@16", (void *)sw2_set1},
    {"userInfo", "@16@0:8", (void *)sw2_get2},
    {"setUserInfo:", "v24@0:8@16", (void *)sw2_set2},
};
static const InaHostMethod ina_sw2_NSException_class_methods[] = {
    {"exceptionWithName:reason:userInfo:", "@40@0:8@16@24@32", (void *)sw2_factory3},
    {"raise:format:", "@16@0:8", (void *)sw2_exception_raise_format},
};
InaHostClassDef ina_def_NSException = {
    .methods = {sizeof(ina_sw2_NSException_methods) /
                 sizeof(ina_sw2_NSException_methods[0]), ina_sw2_NSException_methods},
    .class_methods = {sizeof(ina_sw2_NSException_class_methods) / sizeof(ina_sw2_NSException_class_methods[0]), ina_sw2_NSException_class_methods},
    .name = "NSException", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSExpression_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"constantValue", "@16@0:8", (void *)sw2_get0},
    {"setConstantValue:", "v24@0:8@16", (void *)sw2_set0},
    {"keyPath", "@16@0:8", (void *)sw2_get1},
    {"setKeyPath:", "v24@0:8@16", (void *)sw2_set1},
    {"expressionType", "q16@0:8", (void *)sw2_lget0},
    {"setExpressionType:", "v24@0:8q16", (void *)sw2_lset0},
    {"expressionValueWithObject:context:", "@16@0:8", (void *)sw2_expression_value},
};
static const InaHostMethod ina_sw2_NSExpression_class_methods[] = {
    {"expressionForConstantValue:", "@24@0:8@16", (void *)sw2_factory1},
    {"expressionForKeyPath:", "@24@0:8@16", (void *)sw2_factory1},
    {"expressionForVariable:", "@24@0:8@16", (void *)sw2_factory1},
    {"expressionForEvaluatedObject", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_NSExpression = {
    .methods = {sizeof(ina_sw2_NSExpression_methods) /
                 sizeof(ina_sw2_NSExpression_methods[0]), ina_sw2_NSExpression_methods},
    .class_methods = {sizeof(ina_sw2_NSExpression_class_methods) / sizeof(ina_sw2_NSExpression_class_methods[0]), ina_sw2_NSExpression_class_methods},
    .name = "NSExpression", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSFetchedPropertyDescription_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"fetchRequest", "@16@0:8", (void *)sw2_get5},
    {"setFetchRequest:", "v24@0:8@16", (void *)sw2_set5},
};
InaHostClassDef ina_def_NSFetchedPropertyDescription = {
    .methods = {sizeof(ina_sw2_NSFetchedPropertyDescription_methods) /
                 sizeof(ina_sw2_NSFetchedPropertyDescription_methods[0]), ina_sw2_NSFetchedPropertyDescription_methods},
    .class_methods = {0, NULL},
    .name = "NSFetchedPropertyDescription", .super_name = "NSPropertyDescription",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSFetchedResultsController_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithFetchRequest:managedObjectContext:sectionNameKeyPath:cacheName:", "@48@0:8@16@24@32@40", (void *)sw2_init4},
    {"performFetch:", "B24@0:8^@16", (void *)sw2_ret_true_err1},
    {"fetchedObjects", "@16@0:8", (void *)sw2_empty_array},
    {"sections", "@16@0:8", (void *)sw2_empty_array},
    {"objectAtIndexPath:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"indexPathForObject:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"fetchRequest", "@16@0:8", (void *)sw2_get0},
    {"setFetchRequest:", "v24@0:8@16", (void *)sw2_set0},
    {"managedObjectContext", "@16@0:8", (void *)sw2_get1},
    {"setManagedObjectContext:", "v24@0:8@16", (void *)sw2_set1},
    {"sectionNameKeyPath", "@16@0:8", (void *)sw2_get2},
    {"setSectionNameKeyPath:", "v24@0:8@16", (void *)sw2_set2},
    {"cacheName", "@16@0:8", (void *)sw2_get3},
    {"setCacheName:", "v24@0:8@16", (void *)sw2_set3},
    {"delegate", "@16@0:8", (void *)sw2_get4},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set4},
};
InaHostClassDef ina_def_NSFetchedResultsController = {
    .methods = {sizeof(ina_sw2_NSFetchedResultsController_methods) /
                 sizeof(ina_sw2_NSFetchedResultsController_methods[0]), ina_sw2_NSFetchedResultsController_methods},
    .class_methods = {0, NULL},
    .name = "NSFetchedResultsController", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSFileAccessIntent_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"URL", "@16@0:8", (void *)sw2_get0},
    {"setURL:", "v24@0:8@16", (void *)sw2_set0},
    {"options", "q16@0:8", (void *)sw2_lget0},
    {"setOptions:", "v24@0:8q16", (void *)sw2_lset0},
};
static const InaHostMethod ina_sw2_NSFileAccessIntent_class_methods[] = {
    {"readingIntentWithURL:options:", "@32@0:8@16q24", (void *)sw2_file_intent_factory},
    {"writingIntentWithURL:options:", "@32@0:8@16q24", (void *)sw2_file_intent_factory},
};
InaHostClassDef ina_def_NSFileAccessIntent = {
    .methods = {sizeof(ina_sw2_NSFileAccessIntent_methods) /
                 sizeof(ina_sw2_NSFileAccessIntent_methods[0]), ina_sw2_NSFileAccessIntent_methods},
    .class_methods = {sizeof(ina_sw2_NSFileAccessIntent_class_methods) / sizeof(ina_sw2_NSFileAccessIntent_class_methods[0]), ina_sw2_NSFileAccessIntent_class_methods},
    .name = "NSFileAccessIntent", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSFileCoordinator_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithFilePresenter:", "@24@0:8@16", (void *)sw2_init1},
    {"coordinateReadingItemAtURL:options:error:byAccessor:", "@16@0:8", (void *)sw2_coord_accessor},
    {"coordinateWritingItemAtURL:options:error:byAccessor:", "@16@0:8", (void *)sw2_coord_accessor},
    {"prepareForReadingItemsAtURLs:options:writingItemsAtURLs:options:error:byAccessor:", "@16@0:8", (void *)sw2_coord_prepare},
    {"cancel", "v16@0:8", (void *)sw2_noop},
    {"purposeIdentifier", "@16@0:8", (void *)sw2_get1},
    {"setPurposeIdentifier:", "v24@0:8@16", (void *)sw2_set1},
};
static const InaHostMethod ina_sw2_NSFileCoordinator_class_methods[] = {
    {"addFilePresenter:", "v24@0:8@16", (void *)sw2_noop1},
    {"removeFilePresenter:", "v24@0:8@16", (void *)sw2_noop1},
    {"filePresenters", "@16@0:8", (void *)sw2_empty_array},
};
InaHostClassDef ina_def_NSFileCoordinator = {
    .methods = {sizeof(ina_sw2_NSFileCoordinator_methods) /
                 sizeof(ina_sw2_NSFileCoordinator_methods[0]), ina_sw2_NSFileCoordinator_methods},
    .class_methods = {sizeof(ina_sw2_NSFileCoordinator_class_methods) / sizeof(ina_sw2_NSFileCoordinator_class_methods[0]), ina_sw2_NSFileCoordinator_class_methods},
    .name = "NSFileCoordinator", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSFileHandle_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"writeData:", "@16@0:8", (void *)sw2_filehandle_write},
    {"writeData:error:", "@16@0:8", (void *)sw2_filehandle_write_err},
    {"readDataToEndOfFile", "@16@0:8", (void *)sw2_empty_data},
    {"readDataOfLength:", "@16@0:8", (void *)sw2_empty_data1},
    {"availableData", "@16@0:8", (void *)sw2_empty_data},
    {"closeFile", "v16@0:8", (void *)sw2_noop},
    {"synchronizeFile", "v16@0:8", (void *)sw2_noop},
    {"seekToEndOfFile", "q16@0:8", (void *)sw2_ret_zero},
    {"offsetInFile", "q16@0:8", (void *)sw2_ret_zero},
    {"seekToFileOffset:", "v24@0:8@16", (void *)sw2_noop1},
    {"truncateFileAtOffset:", "v24@0:8@16", (void *)sw2_noop1},
    {"fileDescriptor", "q16@0:8", (void *)sw2_lget0},
    {"path", "@16@0:8", (void *)sw2_get1},
    {"setPath:", "v24@0:8@16", (void *)sw2_set1},
};
static const InaHostMethod ina_sw2_NSFileHandle_class_methods[] = {
    {"fileHandleWithStandardOutput", "@16@0:8", (void *)sw2_filehandle_stdout},
    {"fileHandleWithStandardError", "@16@0:8", (void *)sw2_filehandle_stderr},
    {"fileHandleWithStandardInput", "@16@0:8", (void *)sw2_filehandle_stdin},
    {"fileHandleForReadingAtPath:", "@24@0:8@16", (void *)sw2_factory1},
    {"fileHandleForWritingAtPath:", "@24@0:8@16", (void *)sw2_factory1},
    {"fileHandleForUpdatingAtPath:", "@24@0:8@16", (void *)sw2_factory1},
    {"fileHandleWithNullDevice", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_NSFileHandle = {
    .methods = {sizeof(ina_sw2_NSFileHandle_methods) /
                 sizeof(ina_sw2_NSFileHandle_methods[0]), ina_sw2_NSFileHandle_methods},
    .class_methods = {sizeof(ina_sw2_NSFileHandle_class_methods) / sizeof(ina_sw2_NSFileHandle_class_methods[0]), ina_sw2_NSFileHandle_class_methods},
    .name = "NSFileHandle", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSHTTPCookie_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithProperties:", "@24@0:8@16", (void *)sw2_init1},
    {"name", "@16@0:8", (void *)sw2_cookie_name},
    {"value", "@16@0:8", (void *)sw2_cookie_value},
    {"domain", "@16@0:8", (void *)sw2_cookie_domain},
    {"path", "@16@0:8", (void *)sw2_cookie_path},
    {"expiresDate", "@16@0:8", (void *)sw2_ret_nil},
    {"properties", "@16@0:8", (void *)sw2_get0},
    {"setProperties:", "v24@0:8@16", (void *)sw2_set0},
    {"isSecure", "B16@0:8", (void *)sw2_bget0},
    {"setSecure:", "v20@0:8B16", (void *)sw2_bset0},
    {"isHTTPOnly", "B16@0:8", (void *)sw2_bget1},
    {"setHTTPOnly:", "v20@0:8B16", (void *)sw2_bset1},
    {"isSessionOnly", "B16@0:8", (void *)sw2_bget2},
    {"setSessionOnly:", "v20@0:8B16", (void *)sw2_bset2},
};
static const InaHostMethod ina_sw2_NSHTTPCookie_class_methods[] = {
    {"cookieWithProperties:", "@24@0:8@16", (void *)sw2_factory1},
    {"cookiesWithResponseHeaderFields:forURL:", "@16@0:8", (void *)sw2_empty_array2},
    {"requestHeaderFieldsWithCookies:", "@16@0:8", (void *)sw2_empty_dict},
};
InaHostClassDef ina_def_NSHTTPCookie = {
    .methods = {sizeof(ina_sw2_NSHTTPCookie_methods) /
                 sizeof(ina_sw2_NSHTTPCookie_methods[0]), ina_sw2_NSHTTPCookie_methods},
    .class_methods = {sizeof(ina_sw2_NSHTTPCookie_class_methods) / sizeof(ina_sw2_NSHTTPCookie_class_methods[0]), ina_sw2_NSHTTPCookie_class_methods},
    .name = "NSHTTPCookie", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSHashTable_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"count", "Q16@0:8", (void *)sw2_count0},
    {"allObjects", "@16@0:8", (void *)sw2_array_get0},
    {"anyObject", "@16@0:8", (void *)sw2_collection_any},
    {"containsObject:", "@16@0:8", (void *)sw2_collection_contains},
    {"objectEnumerator", "@16@0:8", (void *)sw2_ret_nil},
    {"addObject:", "v24@0:8@16", (void *)sw2_append0},
    {"removeObject:", "@16@0:8", (void *)sw2_collection_remove},
    {"removeAllObjects", "@16@0:8", (void *)sw2_collection_clear},
    {"initWithOptions:capacity:", "@32@0:8@16@24", (void *)sw2_init2},
};
static const InaHostMethod ina_sw2_NSHashTable_class_methods[] = {
    {"weakObjectsHashTable", "@16@0:8", (void *)sw2_factory},
    {"strongObjectsHashTable", "@16@0:8", (void *)sw2_factory},
    {"hashTableWithOptions:", "@24@0:8q16", (void *)sw2_factory_l0},
};
InaHostClassDef ina_def_NSHashTable = {
    .methods = {sizeof(ina_sw2_NSHashTable_methods) /
                 sizeof(ina_sw2_NSHashTable_methods[0]), ina_sw2_NSHashTable_methods},
    .class_methods = {sizeof(ina_sw2_NSHashTable_class_methods) / sizeof(ina_sw2_NSHashTable_class_methods[0]), ina_sw2_NSHashTable_class_methods},
    .name = "NSHashTable", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSIndexPath_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"item", "q16@0:8", (void *)sw2_lget0},
    {"row", "q16@0:8", (void *)sw2_lget0},
    {"section", "q16@0:8", (void *)sw2_lget1},
    {"length", "@16@0:8", (void *)sw2_ret_two},
    {"indexAtPosition:", "@16@0:8", (void *)sw2_indexpath_at},
    {"compare:", "q24@0:8@16", (void *)sw2_ret_zero1},
};
static const InaHostMethod ina_sw2_NSIndexPath_class_methods[] = {
    {"indexPathForItem:inSection:", "@16@0:8", (void *)sw2_indexpath_factory},
    {"indexPathForRow:inSection:", "@16@0:8", (void *)sw2_indexpath_factory},
    {"indexPathWithIndex:", "@24@0:8q16", (void *)sw2_factory_l0},
    {"indexPathWithIndexes:length:", "@32@0:8@16@24", (void *)sw2_ret_nil2},
};
InaHostClassDef ina_def_NSIndexPath = {
    .methods = {sizeof(ina_sw2_NSIndexPath_methods) /
                 sizeof(ina_sw2_NSIndexPath_methods[0]), ina_sw2_NSIndexPath_methods},
    .class_methods = {sizeof(ina_sw2_NSIndexPath_class_methods) / sizeof(ina_sw2_NSIndexPath_class_methods[0]), ina_sw2_NSIndexPath_class_methods},
    .name = "NSIndexPath", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMapTable_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"count", "@16@0:8", (void *)sw2_maptable_count},
    {"objectForKey:", "@16@0:8", (void *)sw2_maptable_get},
    {"setObject:forKey:", "@16@0:8", (void *)sw2_maptable_set},
    {"removeObjectForKey:", "v24@0:8@16", (void *)sw2_noop1},
    {"keyEnumerator", "@16@0:8", (void *)sw2_ret_nil},
    {"initWithKeyOptions:valueOptions:capacity:", "@40@0:8@16@24@32", (void *)sw2_init3},
};
static const InaHostMethod ina_sw2_NSMapTable_class_methods[] = {
    {"strongToStrongObjectsMapTable", "@16@0:8", (void *)sw2_factory},
    {"weakToStrongObjectsMapTable", "@16@0:8", (void *)sw2_factory},
    {"strongToWeakObjectsMapTable", "@16@0:8", (void *)sw2_factory},
    {"weakToWeakObjectsMapTable", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_NSMapTable = {
    .methods = {sizeof(ina_sw2_NSMapTable_methods) /
                 sizeof(ina_sw2_NSMapTable_methods[0]), ina_sw2_NSMapTable_methods},
    .class_methods = {sizeof(ina_sw2_NSMapTable_class_methods) / sizeof(ina_sw2_NSMapTable_class_methods[0]), ina_sw2_NSMapTable_class_methods},
    .name = "NSMapTable", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMappingModel_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithContentsOfURL:", "@24@0:8@16", (void *)sw2_init1},
    {"entityMappings", "@16@0:8", (void *)sw2_empty_array},
    {"entityMappingsByName", "@16@0:8", (void *)sw2_empty_dict},
};
static const InaHostMethod ina_sw2_NSMappingModel_class_methods[] = {
    {"mappingModelFromBundles:forSourceModel:destinationModel:", "@40@0:8@16@24@32", (void *)sw2_ret_nil3},
    {"inferredMappingModelForSourceModel:destinationModel:error:", "@40@0:8@16@24@32", (void *)sw2_ret_nil3},
};
InaHostClassDef ina_def_NSMappingModel = {
    .methods = {sizeof(ina_sw2_NSMappingModel_methods) /
                 sizeof(ina_sw2_NSMappingModel_methods[0]), ina_sw2_NSMappingModel_methods},
    .class_methods = {sizeof(ina_sw2_NSMappingModel_class_methods) / sizeof(ina_sw2_NSMappingModel_class_methods[0]), ina_sw2_NSMappingModel_class_methods},
    .name = "NSMappingModel", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMergePolicy_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithMergeType:", "@24@0:8q16", (void *)sw2_init_l0},
    {"resolveConflicts:error:", "B32@0:8@16^@24", (void *)sw2_ret_true_err2},
    {"mergeType", "q16@0:8", (void *)sw2_lget0},
    {"setMergeType:", "v24@0:8q16", (void *)sw2_lset0},
};
InaHostClassDef ina_def_NSMergePolicy = {
    .methods = {sizeof(ina_sw2_NSMergePolicy_methods) /
                 sizeof(ina_sw2_NSMergePolicy_methods[0]), ina_sw2_NSMergePolicy_methods},
    .class_methods = {0, NULL},
    .name = "NSMergePolicy", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMigrationManager_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithSourceModel:destinationModel:", "@32@0:8@16@24", (void *)sw2_init2},
    {"migrateStoreFromURL:type:options:withMappingModel:toDestinationURL:destinationType:destinationOptions:error:", "@16@0:8", (void *)sw2_migration_migrate},
    {"cancelMigration", "v16@0:8", (void *)sw2_noop},
    {"sourceModel", "@16@0:8", (void *)sw2_get0},
    {"setSourceModel:", "v24@0:8@16", (void *)sw2_set0},
    {"destinationModel", "@16@0:8", (void *)sw2_get1},
    {"setDestinationModel:", "v24@0:8@16", (void *)sw2_set1},
    {"delegate", "@16@0:8", (void *)sw2_get2},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set2},
    {"migrationProgress", "d16@0:8", (void *)sw2_dget0},
    {"setMigrationProgress:", "v24@0:8d16", (void *)sw2_dset0},
};
InaHostClassDef ina_def_NSMigrationManager = {
    .methods = {sizeof(ina_sw2_NSMigrationManager_methods) /
                 sizeof(ina_sw2_NSMigrationManager_methods[0]), ina_sw2_NSMigrationManager_methods},
    .class_methods = {0, NULL},
    .name = "NSMigrationManager", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSOrderedSet_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithArray:", "@16@0:8", (void *)sw2_ordered_init},
    {"initWithObject:", "@16@0:8", (void *)sw2_ordered_init_object},
    {"count", "Q16@0:8", (void *)sw2_count0},
    {"array", "@16@0:8", (void *)sw2_array_get0},
    {"objectAtIndex:", "@16@0:8", (void *)sw2_collection_at},
    {"firstObject", "@16@0:8", (void *)sw2_collection_first},
    {"lastObject", "@16@0:8", (void *)sw2_collection_last},
    {"containsObject:", "@16@0:8", (void *)sw2_collection_contains},
    {"indexOfObject:", "@16@0:8", (void *)sw2_collection_index},
    {"objectEnumerator", "@16@0:8", (void *)sw2_ret_nil},
};
static const InaHostMethod ina_sw2_NSOrderedSet_class_methods[] = {
    {"orderedSet", "@16@0:8", (void *)sw2_factory},
    {"orderedSetWithArray:", "@16@0:8", (void *)sw2_ordered_factory},
    {"orderedSetWithObject:", "@16@0:8", (void *)sw2_ordered_factory_object},
};
InaHostClassDef ina_def_NSOrderedSet = {
    .methods = {sizeof(ina_sw2_NSOrderedSet_methods) /
                 sizeof(ina_sw2_NSOrderedSet_methods[0]), ina_sw2_NSOrderedSet_methods},
    .class_methods = {sizeof(ina_sw2_NSOrderedSet_class_methods) / sizeof(ina_sw2_NSOrderedSet_class_methods[0]), ina_sw2_NSOrderedSet_class_methods},
    .name = "NSOrderedSet", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMutableOrderedSet_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"addObject:", "v24@0:8@16", (void *)sw2_append0},
    {"insertObject:atIndex:", "@16@0:8", (void *)sw2_ordered_insert},
    {"removeObject:", "@16@0:8", (void *)sw2_collection_remove},
    {"removeAllObjects", "@16@0:8", (void *)sw2_collection_clear},
    {"removeObjectAtIndex:", "v24@0:8@16", (void *)sw2_noop1},
};
InaHostClassDef ina_def_NSMutableOrderedSet = {
    .methods = {sizeof(ina_sw2_NSMutableOrderedSet_methods) /
                 sizeof(ina_sw2_NSMutableOrderedSet_methods[0]), ina_sw2_NSMutableOrderedSet_methods},
    .class_methods = {0, NULL},
    .name = "NSMutableOrderedSet", .super_name = "NSOrderedSet",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSMutableParagraphStyle_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"alignment", "q16@0:8", (void *)sw2_lget0},
    {"setAlignment:", "v24@0:8q16", (void *)sw2_lset0},
    {"lineBreakMode", "q16@0:8", (void *)sw2_lget1},
    {"setLineBreakMode:", "v24@0:8q16", (void *)sw2_lset1},
    {"baseWritingDirection", "q16@0:8", (void *)sw2_lget2},
    {"setBaseWritingDirection:", "v24@0:8q16", (void *)sw2_lset2},
    {"lineSpacing", "d16@0:8", (void *)sw2_dget0},
    {"setLineSpacing:", "v24@0:8d16", (void *)sw2_dset0},
    {"paragraphSpacing", "d16@0:8", (void *)sw2_dget1},
    {"setParagraphSpacing:", "v24@0:8d16", (void *)sw2_dset1},
    {"firstLineHeadIndent", "d16@0:8", (void *)sw2_dget2},
    {"setFirstLineHeadIndent:", "v24@0:8d16", (void *)sw2_dset2},
    {"headIndent", "d16@0:8", (void *)sw2_dget3},
    {"setHeadIndent:", "v24@0:8d16", (void *)sw2_dset3},
    {"tailIndent", "d16@0:8", (void *)sw2_dget4},
    {"setTailIndent:", "v24@0:8d16", (void *)sw2_dset4},
    {"minimumLineHeight", "d16@0:8", (void *)sw2_dget5},
    {"setMinimumLineHeight:", "v24@0:8d16", (void *)sw2_dset5},
    {"maximumLineHeight", "d16@0:8", (void *)sw2_dget6},
    {"setMaximumLineHeight:", "v24@0:8d16", (void *)sw2_dset6},
    {"paragraphSpacingBefore", "d16@0:8", (void *)sw2_dget7},
    {"setParagraphSpacingBefore:", "v24@0:8d16", (void *)sw2_dset7},
};
static const InaHostMethod ina_sw2_NSMutableParagraphStyle_class_methods[] = {
    {"defaultParagraphStyle", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_NSMutableParagraphStyle = {
    .methods = {sizeof(ina_sw2_NSMutableParagraphStyle_methods) /
                 sizeof(ina_sw2_NSMutableParagraphStyle_methods[0]), ina_sw2_NSMutableParagraphStyle_methods},
    .class_methods = {sizeof(ina_sw2_NSMutableParagraphStyle_class_methods) / sizeof(ina_sw2_NSMutableParagraphStyle_class_methods[0]), ina_sw2_NSMutableParagraphStyle_class_methods},
    .name = "NSMutableParagraphStyle", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSNetService_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithDomain:type:name:", "@40@0:8@16@24@32", (void *)sw2_init3},
    {"initWithDomain:type:name:port:", "@16@0:8", (void *)sw2_netservice_init},
    {"publish", "v16@0:8", (void *)sw2_noop},
    {"publishWithOptions:", "v24@0:8@16", (void *)sw2_noop1},
    {"stop", "v16@0:8", (void *)sw2_noop},
    {"resolveWithTimeout:", "v24@0:8@16", (void *)sw2_noop1},
    {"addresses", "@16@0:8", (void *)sw2_empty_array},
    {"hostName", "@16@0:8", (void *)sw2_ret_nil},
    {"domain", "@16@0:8", (void *)sw2_get0},
    {"setDomain:", "v24@0:8@16", (void *)sw2_set0},
    {"type", "@16@0:8", (void *)sw2_get1},
    {"setType:", "v24@0:8@16", (void *)sw2_set1},
    {"name", "@16@0:8", (void *)sw2_get2},
    {"setName:", "v24@0:8@16", (void *)sw2_set2},
    {"delegate", "@16@0:8", (void *)sw2_get3},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set3},
    {"port", "q16@0:8", (void *)sw2_lget0},
    {"setPort:", "v24@0:8q16", (void *)sw2_lset0},
};
InaHostClassDef ina_def_NSNetService = {
    .methods = {sizeof(ina_sw2_NSNetService_methods) /
                 sizeof(ina_sw2_NSNetService_methods[0]), ina_sw2_NSNetService_methods},
    .class_methods = {0, NULL},
    .name = "NSNetService", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSNetServiceBrowser_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"searchForServicesOfType:inDomain:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"searchForBrowsableDomains", "v16@0:8", (void *)sw2_noop},
    {"searchForRegistrationDomains", "v16@0:8", (void *)sw2_noop},
    {"stop", "v16@0:8", (void *)sw2_noop},
};
InaHostClassDef ina_def_NSNetServiceBrowser = {
    .methods = {sizeof(ina_sw2_NSNetServiceBrowser_methods) /
                 sizeof(ina_sw2_NSNetServiceBrowser_methods[0]), ina_sw2_NSNetServiceBrowser_methods},
    .class_methods = {0, NULL},
    .name = "NSNetServiceBrowser", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSPersonNameComponentsFormatter_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"stringFromPersonNameComponents:", "@16@0:8", (void *)sw2_empty_string1},
    {"style", "q16@0:8", (void *)sw2_lget0},
    {"setStyle:", "v24@0:8q16", (void *)sw2_lset0},
    {"isPhonetic", "B16@0:8", (void *)sw2_bget1},
    {"setPhonetic:", "v20@0:8B16", (void *)sw2_bset1},
};
static const InaHostMethod ina_sw2_NSPersonNameComponentsFormatter_class_methods[] = {
    {"localizedStringFromPersonNameComponents:style:options:", "@16@0:8", (void *)sw2_empty_string1},
};
InaHostClassDef ina_def_NSPersonNameComponentsFormatter = {
    .methods = {sizeof(ina_sw2_NSPersonNameComponentsFormatter_methods) /
                 sizeof(ina_sw2_NSPersonNameComponentsFormatter_methods[0]), ina_sw2_NSPersonNameComponentsFormatter_methods},
    .class_methods = {sizeof(ina_sw2_NSPersonNameComponentsFormatter_class_methods) / sizeof(ina_sw2_NSPersonNameComponentsFormatter_class_methods[0]), ina_sw2_NSPersonNameComponentsFormatter_class_methods},
    .name = "NSPersonNameComponentsFormatter", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSPipe_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"fileHandleForReading", "@16@0:8", (void *)sw2_pipe_reading},
    {"fileHandleForWriting", "@16@0:8", (void *)sw2_pipe_writing},
};
static const InaHostMethod ina_sw2_NSPipe_class_methods[] = {
    {"pipe", "@16@0:8", (void *)sw2_factory},
};
InaHostClassDef ina_def_NSPipe = {
    .methods = {sizeof(ina_sw2_NSPipe_methods) /
                 sizeof(ina_sw2_NSPipe_methods[0]), ina_sw2_NSPipe_methods},
    .class_methods = {sizeof(ina_sw2_NSPipe_class_methods) / sizeof(ina_sw2_NSPipe_class_methods[0]), ina_sw2_NSPipe_class_methods},
    .name = "NSPipe", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSRelationshipDescription_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"destinationEntity", "@16@0:8", (void *)sw2_get5},
    {"setDestinationEntity:", "v24@0:8@16", (void *)sw2_set5},
    {"inverseRelationship", "@16@0:8", (void *)sw2_get6},
    {"setInverseRelationship:", "v24@0:8@16", (void *)sw2_set6},
    {"minCount", "q16@0:8", (void *)sw2_lget2},
    {"setMinCount:", "v24@0:8q16", (void *)sw2_lset2},
    {"maxCount", "q16@0:8", (void *)sw2_lget3},
    {"setMaxCount:", "v24@0:8q16", (void *)sw2_lset3},
    {"deleteRule", "q16@0:8", (void *)sw2_lget4},
    {"setDeleteRule:", "v24@0:8q16", (void *)sw2_lset4},
    {"isToMany", "B16@0:8", (void *)sw2_bget2},
    {"setToMany:", "v20@0:8B16", (void *)sw2_bset2},
};
InaHostClassDef ina_def_NSRelationshipDescription = {
    .methods = {sizeof(ina_sw2_NSRelationshipDescription_methods) /
                 sizeof(ina_sw2_NSRelationshipDescription_methods[0]), ina_sw2_NSRelationshipDescription_methods},
    .class_methods = {0, NULL},
    .name = "NSRelationshipDescription", .super_name = "NSPropertyDescription",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSValueTransformer_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"transformedValue:", "@24@0:8@16", (void *)sw2_arg1},
    {"reverseTransformedValue:", "@24@0:8@16", (void *)sw2_arg1},
};
static const InaHostMethod ina_sw2_NSValueTransformer_class_methods[] = {
    {"valueTransformerForName:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"setValueTransformer:forName:", "v32@0:8@16@24", (void *)sw2_noop2},
    {"transformedValueClass", "@16@0:8", (void *)sw2_ret_nil},
    {"allowsReverseTransformation", "B16@0:8", (void *)sw2_ret_false},
};
InaHostClassDef ina_def_NSValueTransformer = {
    .methods = {sizeof(ina_sw2_NSValueTransformer_methods) /
                 sizeof(ina_sw2_NSValueTransformer_methods[0]), ina_sw2_NSValueTransformer_methods},
    .class_methods = {sizeof(ina_sw2_NSValueTransformer_class_methods) / sizeof(ina_sw2_NSValueTransformer_class_methods[0]), ina_sw2_NSValueTransformer_class_methods},
    .name = "NSValueTransformer", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSSecureUnarchiveFromDataTransformer_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithAllowedClasses:", "@24@0:8@16", (void *)sw2_init1},
    {"allowedClasses", "@16@0:8", (void *)sw2_get0},
    {"setAllowedClasses:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_NSSecureUnarchiveFromDataTransformer_class_methods[] = {
    {"transformedValueClass", "@16@0:8", (void *)sw2_transformer_class},
    {"allowsReverseTransformation", "B16@0:8", (void *)sw2_ret_true},
};
InaHostClassDef ina_def_NSSecureUnarchiveFromDataTransformer = {
    .methods = {sizeof(ina_sw2_NSSecureUnarchiveFromDataTransformer_methods) /
                 sizeof(ina_sw2_NSSecureUnarchiveFromDataTransformer_methods[0]), ina_sw2_NSSecureUnarchiveFromDataTransformer_methods},
    .class_methods = {sizeof(ina_sw2_NSSecureUnarchiveFromDataTransformer_class_methods) / sizeof(ina_sw2_NSSecureUnarchiveFromDataTransformer_class_methods[0]), ina_sw2_NSSecureUnarchiveFromDataTransformer_class_methods},
    .name = "NSSecureUnarchiveFromDataTransformer", .super_name = "NSValueTransformer",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSStream_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"open", "v16@0:8", (void *)sw2_noop},
    {"close", "v16@0:8", (void *)sw2_noop},
    {"streamError", "@16@0:8", (void *)sw2_ret_nil},
    {"hasBytesAvailable", "B16@0:8", (void *)sw2_ret_false},
    {"hasSpaceAvailable", "B16@0:8", (void *)sw2_ret_false},
    {"propertyForKey:", "@24@0:8@16", (void *)sw2_ret_nil1},
    {"setProperty:forKey:", "B16@0:8", (void *)sw2_ret_false},
    {"streamStatus", "q16@0:8", (void *)sw2_lget0},
    {"setStreamStatus:", "v24@0:8q16", (void *)sw2_lset0},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
};
static const InaHostMethod ina_sw2_NSStream_class_methods[] = {
    {"getStreamsToHostWithName:port:inputStream:outputStream:", "v40@0:8@16@24@32", (void *)sw2_noop3},
};
InaHostClassDef ina_def_NSStream = {
    .methods = {sizeof(ina_sw2_NSStream_methods) /
                 sizeof(ina_sw2_NSStream_methods[0]), ina_sw2_NSStream_methods},
    .class_methods = {sizeof(ina_sw2_NSStream_class_methods) / sizeof(ina_sw2_NSStream_class_methods[0]), ina_sw2_NSStream_class_methods},
    .name = "NSStream", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_NSTimer_methods[] = {
    {"init", "@16@0:8", (void *)sw2_init_self},
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"initWithFireDate:interval:target:selector:userInfo:repeats:", "@16@0:8", (void *)sw2_timer_init},
    {"fire", "@16@0:8", (void *)sw2_timer_fire},
    {"invalidate", "@16@0:8", (void *)sw2_timer_invalidate},
    {"isValid", "B16@0:8", (void *)sw2_invget1},
    {"timeInterval", "d16@0:8", (void *)sw2_dget0},
    {"setTimeInterval:", "v24@0:8d16", (void *)sw2_dset0},
    {"fireDate", "@16@0:8", (void *)sw2_get1},
    {"setFireDate:", "v24@0:8@16", (void *)sw2_set1},
    {"userInfo", "@16@0:8", (void *)sw2_get2},
    {"setUserInfo:", "v24@0:8@16", (void *)sw2_set2},
    {"target", "@16@0:8", (void *)sw2_get3},
    {"setTarget:", "v24@0:8@16", (void *)sw2_set3},
    {"repeats", "B16@0:8", (void *)sw2_bget2},
    {"setrepeats:", "v20@0:8B16", (void *)sw2_bset2},
};
static const InaHostMethod ina_sw2_NSTimer_class_methods[] = {
    {"scheduledTimerWithTimeInterval:target:selector:userInfo:repeats:", "@16@0:8", (void *)sw2_timer_factory},
    {"timerWithTimeInterval:target:selector:userInfo:repeats:", "@16@0:8", (void *)sw2_timer_factory},
    {"scheduledTimerWithTimeInterval:repeats:block:", "@16@0:8", (void *)sw2_timer_block_factory},
    {"timerWithTimeInterval:repeats:block:", "@16@0:8", (void *)sw2_timer_block_factory},
};
InaHostClassDef ina_def_NSTimer = {
    .methods = {sizeof(ina_sw2_NSTimer_methods) /
                 sizeof(ina_sw2_NSTimer_methods[0]), ina_sw2_NSTimer_methods},
    .class_methods = {sizeof(ina_sw2_NSTimer_class_methods) / sizeof(ina_sw2_NSTimer_class_methods[0]), ina_sw2_NSTimer_class_methods},
    .name = "NSTimer", .super_name = "NSObject",
    .instance_size = sizeof(InaSw2Obj),
};
static const InaHostMethod ina_sw2_QLPreviewController_methods[] = {
    {"copyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)sw2_copy},
    {"delegate", "@16@0:8", (void *)sw2_get0},
    {"setDelegate:", "v24@0:8@16", (void *)sw2_set0},
    {"dataSource", "@16@0:8", (void *)sw2_get1},
    {"setDataSource:", "v24@0:8@16", (void *)sw2_set1},
    {"currentPreviewItemIndex", "q16@0:8", (void *)sw2_lget0},
    {"setCurrentPreviewItemIndex:", "v24@0:8q16", (void *)sw2_lset0},
    {"reloadData", "v16@0:8", (void *)sw2_noop},
    {"refreshCurrentPreviewItem", "v16@0:8", (void *)sw2_noop},
};
static const InaHostMethod ina_sw2_QLPreviewController_class_methods[] = {
    {"canPreviewItem:", "B24@0:8@16", (void *)sw2_ret_false1},
};
InaHostClassDef ina_def_QLPreviewController = {
    .methods = {sizeof(ina_sw2_QLPreviewController_methods) /
                 sizeof(ina_sw2_QLPreviewController_methods[0]), ina_sw2_QLPreviewController_methods},
    .class_methods = {sizeof(ina_sw2_QLPreviewController_class_methods) / sizeof(ina_sw2_QLPreviewController_class_methods[0]), ina_sw2_QLPreviewController_class_methods},
    .name = "QLPreviewController", .super_name = "UIViewController",
    .instance_size = sizeof(InaSw2VC),
};

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_foundation(void) {
    ina_register_host_class(&ina_def_NSString);
    ina_register_host_class(&ina_def_NSConstantString);
    ina_register_host_class(&ina_def_NSMutableString);
    ina_register_host_class(&ina_def_NSNumber);
    ina_register_host_class(&ina_def_NSArray);
    ina_register_host_class(&ina_def_NSMutableArray);
    ina_register_host_class(&ina_def_NSDictionary);
    ina_register_host_class(&ina_def_NSMutableDictionary);
    ina_register_host_class(&ina_def_NSData);
    ina_register_host_class(&ina_def_NSMutableData);
    ina_register_host_class(&ina_def_NSURL);
    ina_register_host_class(&ina_def_NSError);
    ina_register_host_class(&ina_def_NSNull);
    ina_register_host_class(&ina_def_NSJSONSerialization);
    ina_register_host_class(&ina_def_NSUserDefaults);
    ina_register_host_class(&ina_def_AVAudioFile);
    ina_register_host_class(&ina_def_AVAudioPlayerNode);
    ina_register_host_class(&ina_def_CABasicAnimation);
    ina_register_host_class(&ina_def_CADisplayLink);
    ina_register_host_class(&ina_def_CAMediaTimingFunction);
    ina_register_host_class(&ina_def_INIntent);
    ina_register_host_class(&ina_def_INIntentResponse);
    ina_register_host_class(&ina_def_INInteraction);
    ina_register_host_class(&ina_def_INObject);
    ina_register_host_class(&ina_def_INObjectCollection);
    ina_register_host_class(&ina_def_INObjectResolutionResult);
    ina_register_host_class(&ina_def_INUIAddVoiceShortcutViewController);
    ina_register_host_class(&ina_def_LAContext);
    ina_register_host_class(&ina_def_MFMailComposeViewController);
    ina_register_host_class(&ina_def_NSPropertyDescription);
    ina_register_host_class(&ina_def_NSAttributeDescription);
    ina_register_host_class(&ina_def_NSAttributedString);
    ina_register_host_class(&ina_def_NSMutableAttributedString);
    ina_register_host_class(&ina_def_NSCollectionLayoutDimension);
    ina_register_host_class(&ina_def_NSCollectionLayoutEdgeSpacing);
    ina_register_host_class(&ina_def_NSCollectionLayoutItem);
    ina_register_host_class(&ina_def_NSCollectionLayoutBoundarySupplementaryItem);
    ina_register_host_class(&ina_def_NSCollectionLayoutGroup);
    ina_register_host_class(&ina_def_NSCollectionLayoutSection);
    ina_register_host_class(&ina_def_NSCollectionLayoutSize);
    ina_register_host_class(&ina_def_NSCollectionLayoutSpacing);
    ina_register_host_class(&ina_def_NSComparisonPredicate);
    ina_register_host_class(&ina_def_NSCompoundPredicate);
    ina_register_host_class(&ina_def_NSConstraintConflict);
    ina_register_host_class(&ina_def_NSTextCheckingResult);
    ina_register_host_class(&ina_def_NSDataDetector);
    ina_register_host_class(&ina_def_NSEntityMapping);
    ina_register_host_class(&ina_def_NSEntityMigrationPolicy);
    ina_register_host_class(&ina_def_NSException);
    ina_register_host_class(&ina_def_NSExpression);
    ina_register_host_class(&ina_def_NSFetchedPropertyDescription);
    ina_register_host_class(&ina_def_NSFetchedResultsController);
    ina_register_host_class(&ina_def_NSFileAccessIntent);
    ina_register_host_class(&ina_def_NSFileCoordinator);
    ina_register_host_class(&ina_def_NSFileHandle);
    ina_register_host_class(&ina_def_NSHTTPCookie);
    ina_register_host_class(&ina_def_NSHashTable);
    ina_register_host_class(&ina_def_NSIndexPath);
    ina_register_host_class(&ina_def_NSMapTable);
    ina_register_host_class(&ina_def_NSMappingModel);
    ina_register_host_class(&ina_def_NSMergePolicy);
    ina_register_host_class(&ina_def_NSMigrationManager);
    ina_register_host_class(&ina_def_NSOrderedSet);
    ina_register_host_class(&ina_def_NSMutableOrderedSet);
    ina_register_host_class(&ina_def_NSMutableParagraphStyle);
    ina_register_host_class(&ina_def_NSNetService);
    ina_register_host_class(&ina_def_NSNetServiceBrowser);
    ina_register_host_class(&ina_def_NSPersonNameComponentsFormatter);
    ina_register_host_class(&ina_def_NSPipe);
    ina_register_host_class(&ina_def_NSRelationshipDescription);
    ina_register_host_class(&ina_def_NSValueTransformer);
    ina_register_host_class(&ina_def_NSSecureUnarchiveFromDataTransformer);
    ina_register_host_class(&ina_def_NSStream);
    ina_register_host_class(&ina_def_NSTimer);
    ina_register_host_class(&ina_def_QLPreviewController);
    ina_register_host_class(&ina_def_NSFileManager);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_foundation_symbols[] = {
    CLS_SYM(NSString), CLS_SYM(NSConstantString), CLS_SYM(NSMutableString),
    CLS_SYM(NSNumber), CLS_SYM(NSArray), CLS_SYM(NSMutableArray),
    CLS_SYM(NSDictionary), CLS_SYM(NSMutableDictionary), CLS_SYM(NSData),
    CLS_SYM(NSMutableData), CLS_SYM(NSURL), CLS_SYM(NSError), CLS_SYM(NSNull),
    CLS_SYM(NSJSONSerialization), CLS_SYM(NSUserDefaults), CLS_SYM(NSFileManager),
    CLS_SYM(AVAudioFile),
    CLS_SYM(AVAudioPlayerNode),
    CLS_SYM(CABasicAnimation),
    CLS_SYM(CADisplayLink),
    CLS_SYM(CAMediaTimingFunction),
    CLS_SYM(INIntent),
    CLS_SYM(INIntentResponse),
    CLS_SYM(INInteraction),
    CLS_SYM(INObject),
    CLS_SYM(INObjectCollection),
    CLS_SYM(INObjectResolutionResult),
    CLS_SYM(INUIAddVoiceShortcutViewController),
    CLS_SYM(LAContext),
    CLS_SYM(MFMailComposeViewController),
    CLS_SYM(NSPropertyDescription),
    CLS_SYM(NSAttributeDescription),
    CLS_SYM(NSAttributedString),
    CLS_SYM(NSMutableAttributedString),
    CLS_SYM(NSCollectionLayoutDimension),
    CLS_SYM(NSCollectionLayoutEdgeSpacing),
    CLS_SYM(NSCollectionLayoutItem),
    CLS_SYM(NSCollectionLayoutBoundarySupplementaryItem),
    CLS_SYM(NSCollectionLayoutGroup),
    CLS_SYM(NSCollectionLayoutSection),
    CLS_SYM(NSCollectionLayoutSize),
    CLS_SYM(NSCollectionLayoutSpacing),
    CLS_SYM(NSComparisonPredicate),
    CLS_SYM(NSCompoundPredicate),
    CLS_SYM(NSConstraintConflict),
    CLS_SYM(NSTextCheckingResult),
    CLS_SYM(NSDataDetector),
    CLS_SYM(NSEntityMapping),
    CLS_SYM(NSEntityMigrationPolicy),
    CLS_SYM(NSException),
    CLS_SYM(NSExpression),
    CLS_SYM(NSFetchedPropertyDescription),
    CLS_SYM(NSFetchedResultsController),
    CLS_SYM(NSFileAccessIntent),
    CLS_SYM(NSFileCoordinator),
    CLS_SYM(NSFileHandle),
    CLS_SYM(NSHTTPCookie),
    CLS_SYM(NSHashTable),
    CLS_SYM(NSIndexPath),
    CLS_SYM(NSMapTable),
    CLS_SYM(NSMappingModel),
    CLS_SYM(NSMergePolicy),
    CLS_SYM(NSMigrationManager),
    CLS_SYM(NSOrderedSet),
    CLS_SYM(NSMutableOrderedSet),
    CLS_SYM(NSMutableParagraphStyle),
    CLS_SYM(NSNetService),
    CLS_SYM(NSNetServiceBrowser),
    CLS_SYM(NSPersonNameComponentsFormatter),
    CLS_SYM(NSPipe),
    CLS_SYM(NSRelationshipDescription),
    CLS_SYM(NSValueTransformer),
    CLS_SYM(NSSecureUnarchiveFromDataTransformer),
    CLS_SYM(NSStream),
    CLS_SYM(NSTimer),
    CLS_SYM(QLPreviewController),
    {"_objc_exception_throw", (void *)ina_sw2_exception_throw},
    {"_objc_getProtocol", (void *)ina_sw2_get_protocol},
    {"___CFConstantStringClassReference", &ina_def_NSConstantString.cls},
    {NULL, NULL},
};
const int ina_foundation_symbol_count =
    (int)(sizeof(ina_foundation_symbols) / sizeof(ina_foundation_symbols[0])) - 1;
