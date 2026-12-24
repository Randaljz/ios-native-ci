/* Clean-room CoreData + WebKit subsets. Written from the public API
   surface; behaviour is ours. No Apple code, headers, or binaries.
 *
 * CoreData (schemaless): entities are names, attributes are whatever
 * key/value pairs are set on NSManagedObject (NSString, NSNumber,
 * NSNull, NSData, NSURL, and NSArray/NSDictionary of those).
 * NSSQLiteStoreType persists to a real SQLite database through the
 * host libsqlite3, dlopen'ed at first use (minimal ABI declared
 * below, no sqlite headers, no -lsqlite3 at link time), in one table:
 *   ina_managed_objects(entity TEXT, object_id TEXT,
 *                       attributes TEXT, PRIMARY KEY(entity,object_id))
 * where attributes is type-tagged JSON written by this file. When
 * libsqlite3 cannot be loaded, the store falls back to a JSON file
 * at "<store path>.json" and says so on stderr; the backend is also
 * observable via ina_coredata_sqlite_available() and
 * -[NSPersistentStore ina_backendName]. NSInMemoryStoreType keeps
 * records in RAM. Binary/XML stores fail with an NSError. There are
 * no migrations, relationships, faulting, validation, undo, or change
 * notifications; predicate/sort/limit are applied in memory after the
 * SQL entity selection. Saves write to the first persistent store;
 * fetches merge all stores (de-duplicated by object ID) plus unsaved
 * inserted objects, and uniquing reuses the registered instance for
 * an object ID within a context. Unknown entity names are created on
 * the fly instead of raising, so the subset is usable without a
 * compiled model. NSPredicate/NSSortDescriptor/NSSet subsets live
 * here because Foundation does not provide them yet.
 *
 * WebKit (no rendering): WKWebView records the current URL and the
 * <title> parsed from the HTML, keeps a back/forward history, and
 * reports through the navigation delegate. loadHTMLString:/loadData:/
 * loadFileURL: parse locally; loadRequest: with http(s) fetches the
 * body synchronously through NSURLSession (src/network.c, reached by
 * class lookup so this file has no link dependency on it) and parses
 * the title from the response. evaluateJavaScript: implements a
 * small expression subset (document.title, document.URL,
 * location.href and friends, literals, arithmetic, comparisons,
 * string concatenation and a few string methods); anything else
 * completes with a WKErrorJavaScriptExceptionOccurred NSError instead
 * of a guessed result. Loads and JS completion handlers run
 * synchronously on the calling thread. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include "ina_ui.h"
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSNumber, ina_def_NSArray,
    ina_def_NSDictionary, ina_def_NSMutableDictionary, ina_def_NSData,
    ina_def_NSURL, ina_def_NSError, ina_def_NSNull, ina_def_UIView,
    ina_def_UIScrollView;
extern InaHostClassDef ina_def_NSSet, ina_def_NSMutableSet,
    ina_def_NSPredicate, ina_def_NSSortDescriptor,
    ina_def_NSEntityDescription, ina_def_NSManagedObjectModel,
    ina_def_NSPersistentStore, ina_def_NSPersistentStoreCoordinator,
    ina_def_NSManagedObjectID, ina_def_NSManagedObject,
    ina_def_NSFetchRequest, ina_def_NSManagedObjectContext,
    ina_def_NSPersistentContainer, ina_def_WKPreferences,
    ina_def_WKWebsiteDataStore, ina_def_WKWebViewConfiguration,
    ina_def_WKNavigation, ina_def_WKWebView;

/* foundation.c NSNumber layout (must stay in sync): kind 0 ll, 1
   double, 2 bool. */
typedef struct { void *isa; double d; long long ll; int kind; } InaNumberLayout;

/* ---------------- constants ---------------- */
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
#define DW_CONST(name, value)                                               \
    static struct InaConstString const_##name = {                           \
        &ina_def_NSString.cls, 1, value, (long)sizeof(value) - 1, 0 };      \
    void *name = &const_##name
DW_CONST(NSSQLiteStoreType, "SQLite");
DW_CONST(NSInMemoryStoreType, "InMemory");
DW_CONST(NSBinaryStoreType, "Binary");
DW_CONST(NSXMLStoreType, "XML");
DW_CONST(NSCocoaErrorDomain, "NSCocoaErrorDomain");
DW_CONST(WKErrorDomain, "WKErrorDomain");
static struct InaConstString const_localized_key = {
    &ina_def_NSString.cls, 1, "NSLocalizedDescriptionKey", 25, 0 };
static void *dw_localized_key = &const_localized_key;

/* ---------------- retain/release (header-magic aware) ----------------
   Same pattern as src/network.c: guest constant strings and our
   static constants have no refcount header and are immortal; every
   string we store is copied into a heap NSString first. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
static int obj_has_header(void *obj) {
    if (!obj) return 0;
    if (obj == &const_NSSQLiteStoreType || obj == &const_NSInMemoryStoreType ||
        obj == &const_NSBinaryStoreType || obj == &const_NSXMLStoreType ||
        obj == &const_NSCocoaErrorDomain || obj == &const_WKErrorDomain ||
        obj == &const_localized_key)
        return 0;
    return !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 && (uintptr_t)obj < ((uintptr_t)1 << 48) && ((long *)obj)[-1] == INA_OBJ_MAGIC;
}
static void *retain_obj(void *obj) {
    if (obj_has_header(obj)) ina_set_refcount(obj, ina_refcount(obj) + 1);
    return obj;
}
static void release_obj(void *obj) {
    if (!obj_has_header(obj)) return;
    long n = ina_refcount(obj) - 1;
    ina_set_refcount(obj, n);
    if (n <= 0) {
        InaIMP dealloc = (InaIMP)ina_lookup_imp(*(void **)obj, "dealloc");
        if (dealloc) dealloc(obj, (void *)"dealloc");
        free(((char *)obj) - 16);
    }
}
static void set_obj(void **slot, void *obj) {
    retain_obj(obj);
    release_obj(*slot);
    *slot = obj;
}

/* ---------------- message / construction helpers ---------------- */
static void *msg0(void *obj, const char *sel) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel) : NULL;
}
static void *msg1(void *obj, const char *sel, void *arg) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    return imp ? imp(obj, (void *)sel, arg) : NULL;
}
static unsigned long imp_ulong(void *obj, const char *sel) {
    if (!obj) return 0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return 0;
    unsigned long (*fn)(void *, void *) = (void *)imp;
    return fn(obj, (void *)sel);
}
static void *imp_at_index(void *obj, unsigned long index) {
    if (!obj) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, "objectAtIndex:");
    return imp ? imp(obj, (void *)"objectAtIndex:", index) : NULL;
}
static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static void *copy_str_obj(void *str) {
    return is_string_obj(str) ? new_str(ina_nsstring_utf8(str)) : NULL;
}
static void *make_url(const char *utf8) {
    InaClass *cls = ina_class_named("NSURL");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa, "URLWithString:");
    return imp ? imp(cls, (void *)"URLWithString:", new_str(utf8)) : NULL;
}
static const char *url_cstring(void *url) {
    if (!url) return "";
    void *absolute = msg0(url, "absoluteString");
    return absolute ? ina_nsstring_utf8(absolute) : "";
}
static void *make_error(void *domain, long code, const char *description) {
    void *keys[1] = {dw_localized_key};
    void *vals[1] = {new_str(description ? description : "error")};
    void *info = ina_nsdictionary_new(keys, vals, 1);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    return ((void *(*)(void *, void *, void *, long, void *))imp)(
        cls, (void *)"errorWithDomain:code:userInfo:", domain, code, info);
}
static void set_error(void **error_out, void *domain, long code,
                      const char *description) {
    if (error_out) *error_out = make_error(domain, code, description);
}
/* Deep-copy a storable value into heap objects we own (guest constant
   strings become heap NSStrings). Returns NULL for unsupported types
   when strict, else the retained original. */
static void *copy_value(void *value, int *supported);
static void *copy_value_inner(void *value, int *supported, int depth) {
    if (!value || depth > 16) { *supported = 0; return NULL; }
    if (is_string_obj(value)) return copy_str_obj(value);
    if (ina_is_kind_of(value, &ina_def_NSNumber.cls) ||
        ina_is_kind_of(value, &ina_def_NSNull.cls))
        return retain_obj(value);
    if (ina_is_kind_of(value, &ina_def_NSData.cls)) {
        const void *bytes = msg0(value, "bytes");
        unsigned long len = imp_ulong(value, "length");
        return ina_nsdata_new(bytes, (long)len);
    }
    if (ina_is_kind_of(value, &ina_def_NSURL.cls))
        return make_url(url_cstring(value));
    if (ina_is_kind_of(value, &ina_def_NSArray.cls)) {
        unsigned long count = imp_ulong(value, "count");
        void **items = malloc((count ? count : 1) * sizeof(void *));
        for (unsigned long i = 0; i < count; i++) {
            items[i] = copy_value_inner(imp_at_index(value, i),
                                        supported, depth + 1);
            if (!*supported) {
                for (unsigned long j = 0; j < i; j++) release_obj(items[j]);
                free(items);
                return NULL;
            }
        }
        void *array = ina_nsarray_new(items, (long)count);
        for (unsigned long i = 0; i < count; i++) release_obj(items[i]);
        free(items);
        return array;
    }
    if (ina_is_kind_of(value, &ina_def_NSDictionary.cls)) {
        void *keys = msg0(value, "allKeys");
        unsigned long count = imp_ulong(keys, "count");
        void **keys_out = malloc((count ? count : 1) * sizeof(void *));
        void **vals_out = malloc((count ? count : 1) * sizeof(void *));
        unsigned long done = 0;
        for (unsigned long i = 0; i < count; i++) {
            void *key = imp_at_index(keys, i);
            if (!is_string_obj(key)) { *supported = 0; break; }
            keys_out[done] = copy_str_obj(key);
            vals_out[done] = copy_value_inner(
                msg1(value, "objectForKey:", key), supported, depth + 1);
            if (!*supported) { release_obj(keys_out[done]); break; }
            done++;
        }
        void *dict = NULL;
        if (*supported) dict = ina_nsdictionary_new(keys_out, vals_out,
                                                    (long)done);
        for (unsigned long i = 0; i < done; i++) {
            release_obj(keys_out[i]);
            release_obj(vals_out[i]);
        }
        free(keys_out);
        free(vals_out);
        return dict;
    }
    *supported = 0;
    return NULL;
}
static void *copy_value(void *value, int *supported) {
    *supported = 1;
    return copy_value_inner(value, supported, 0);
}

/* ---------------- dynamic string buffer ---------------- */
typedef struct { char *data; size_t len, cap; int failed; } StrBuf;
static void sb_append(StrBuf *b, const char *s, size_t len) {
    if (b->failed) return;
    if (b->len + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->len + len + 1) cap *= 2;
        char *grown = realloc(b->data, cap);
        if (!grown) { b->failed = 1; return; }
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, len);
    b->len += len;
    b->data[b->len] = 0;
}
static void sb_puts(StrBuf *b, const char *s) { sb_append(b, s, strlen(s)); }
static void sb_printf(StrBuf *b, const char *fmt, ...) {
    char tmp[128];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, ap);
    va_end(ap);
    sb_puts(b, tmp);
}
static void sb_json_string(StrBuf *b, const char *s) {
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '"' || *p == '\\') sb_printf(b, "\\%c", *p);
        else if (*p < 0x20) sb_printf(b, "\\u%04x", *p);
        else sb_append(b, (const char *)p, 1);
    }
    sb_puts(b, "\"");
}

/* ---------------- base64 (NSData in JSON) ---------------- */
static const char b64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
static char *b64_encode(const unsigned char *in, long len) {
    char *out = malloc((size_t)((len + 2) / 3) * 4 + 1);
    if (!out) return NULL;
    long o = 0;
    for (long i = 0; i < len; i += 3) {
        int rem = (int)(len - i > 3 ? 3 : len - i);
        uint32_t v = (uint32_t)in[i] << 16;
        if (rem > 1) v |= (uint32_t)in[i + 1] << 8;
        if (rem > 2) v |= in[i + 2];
        out[o++] = b64_alphabet[(v >> 18) & 63];
        out[o++] = b64_alphabet[(v >> 12) & 63];
        out[o++] = rem > 1 ? b64_alphabet[(v >> 6) & 63] : '=';
        out[o++] = rem > 2 ? b64_alphabet[v & 63] : '=';
    }
    out[o] = 0;
    return out;
}
static int b64_val(int c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}
static unsigned char *b64_decode(const char *in, long *len_out) {
    size_t n = strlen(in);
    unsigned char *out = malloc(n * 3 / 4 + 3);
    if (!out) return NULL;
    long o = 0;
    int acc = 0, acc_bits = 0;
    for (size_t i = 0; i < n; i++) {
        if (in[i] == '=' || isspace((unsigned char)in[i])) continue;
        int v = b64_val((unsigned char)in[i]);
        if (v < 0) { free(out); return NULL; }
        acc = (acc << 6) | v;
        acc_bits += 6;
        if (acc_bits >= 8) {
            acc_bits -= 8;
            out[o++] = (unsigned char)(acc >> acc_bits);
        }
    }
    *len_out = o;
    return out;
}

/* ---------------- tagged-value JSON codec ----------------
   {"t":"s","v":"..."} string, "i" int64, "d" double, "b" bool,
   "n" null, "data" base64, "url" string, "a" [tagged...],
   "dict" {key: tagged...}. Attributes JSON is {key: tagged...}. */
static int encode_value(StrBuf *b, void *value, int depth) {
    if (!value || depth > 16) return 0;
    if (is_string_obj(value)) {
        sb_puts(b, "{\"t\":\"s\",\"v\":");
        sb_json_string(b, ina_nsstring_utf8(value));
        sb_puts(b, "}");
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSNumber.cls)) {
        InaNumberLayout *n = value;
        if (n->kind == 2) sb_printf(b, "{\"t\":\"b\",\"v\":%s}",
                                    n->ll ? "true" : "false");
        else if (n->kind == 1) sb_printf(b, "{\"t\":\"d\",\"v\":%.17g}", n->d);
        else sb_printf(b, "{\"t\":\"i\",\"v\":%lld}", n->ll);
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSNull.cls)) {
        sb_puts(b, "{\"t\":\"n\",\"v\":null}");
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSData.cls)) {
        const unsigned char *bytes = msg0(value, "bytes");
        unsigned long len = imp_ulong(value, "length");
        char *encoded = b64_encode(bytes ? bytes : (const unsigned char *)"",
                                   (long)len);
        if (!encoded) return 0;
        sb_puts(b, "{\"t\":\"data\",\"v\":");
        sb_json_string(b, encoded);
        sb_puts(b, "}");
        free(encoded);
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSURL.cls)) {
        sb_puts(b, "{\"t\":\"url\",\"v\":");
        sb_json_string(b, url_cstring(value));
        sb_puts(b, "}");
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSArray.cls)) {
        sb_puts(b, "{\"t\":\"a\",\"v\":[");
        unsigned long count = imp_ulong(value, "count");
        for (unsigned long i = 0; i < count; i++) {
            if (i) sb_puts(b, ",");
            if (!encode_value(b, imp_at_index(value, i), depth + 1))
                return 0;
        }
        sb_puts(b, "]}");
        return 1;
    }
    if (ina_is_kind_of(value, &ina_def_NSDictionary.cls)) {
        sb_puts(b, "{\"t\":\"dict\",\"v\":{");
        void *keys = msg0(value, "allKeys");
        unsigned long count = imp_ulong(keys, "count");
        for (unsigned long i = 0; i < count; i++) {
            void *key = imp_at_index(keys, i);
            if (!is_string_obj(key)) return 0;
            if (i) sb_puts(b, ",");
            sb_json_string(b, ina_nsstring_utf8(key));
            sb_puts(b, ":");
            if (!encode_value(b, msg1(value, "objectForKey:", key),
                              depth + 1))
                return 0;
        }
        sb_puts(b, "}}");
        return 1;
    }
    return 0;
}

/* Generic JSON tree, just enough for our own files/columns. */
typedef struct JVal JVal;
struct JVal {
    int type; /* 0 null 1 bool 2 num 3 str 4 array 5 object */
    int boolean;
    double num;
    char *str;
    JVal **items;
    char **keys;
    long count;
};
static void jval_free(JVal *v) {
    if (!v) return;
    free(v->str);
    for (long i = 0; i < v->count; i++) {
        jval_free(v->items ? v->items[i] : NULL);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v);
}
typedef struct { const char *p, *end; int failed; } JsonP;
static void json_skip(JsonP *j) {
    while (j->p < j->end && isspace((unsigned char)*j->p)) j->p++;
}
static char *json_parse_string(JsonP *j) {
    json_skip(j);
    if (j->p >= j->end || *j->p != '"') { j->failed = 1; return NULL; }
    j->p++;
    StrBuf b = {0};
    while (j->p < j->end && *j->p != '"') {
        unsigned char ch = (unsigned char)*j->p++;
        if (ch == '\\' && j->p < j->end) {
            char esc = *j->p++;
            char tmp[4];
            int tn = 0;
            switch (esc) {
            case 'n': tmp[tn++] = '\n'; break;
            case 't': tmp[tn++] = '\t'; break;
            case 'r': tmp[tn++] = '\r'; break;
            case 'b': tmp[tn++] = '\b'; break;
            case 'f': tmp[tn++] = '\f'; break;
            case 'u': {
                if (j->end - j->p < 4) { j->failed = 1; free(b.data); return NULL; }
                unsigned code = 0;
                for (int i = 0; i < 4; i++) {
                    char hc = *j->p++;
                    code <<= 4;
                    code += isdigit((unsigned char)hc)
                                ? (unsigned)(hc - '0')
                                : (unsigned)(tolower((unsigned char)hc) - 'a' + 10);
                }
                /* surrogate pairs: combine when a low half follows */
                if (code >= 0xd800 && code <= 0xdbff &&
                    j->end - j->p >= 6 && j->p[0] == '\\' && j->p[1] == 'u') {
                    unsigned low = 0;
                    int ok = 1;
                    for (int i = 0; i < 4; i++) {
                        char hc = j->p[2 + i];
                        if (!isxdigit((unsigned char)hc)) { ok = 0; break; }
                        low <<= 4;
                        low += isdigit((unsigned char)hc)
                                   ? (unsigned)(hc - '0')
                                   : (unsigned)(tolower((unsigned char)hc) - 'a' + 10);
                    }
                    if (ok && low >= 0xdc00 && low <= 0xdfff) {
                        j->p += 6;
                        code = 0x10000 + ((code - 0xd800) << 10) +
                               (low - 0xdc00);
                    }
                }
                if (code < 0x80) tmp[tn++] = (char)code;
                else if (code < 0x800) {
                    tmp[tn++] = (char)(0xc0 | (code >> 6));
                    tmp[tn++] = (char)(0x80 | (code & 0x3f));
                } else if (code < 0x10000) {
                    tmp[tn++] = (char)(0xe0 | (code >> 12));
                    tmp[tn++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    tmp[tn++] = (char)(0x80 | (code & 0x3f));
                } else {
                    tmp[tn++] = (char)(0xf0 | (code >> 18));
                    tmp[tn++] = (char)(0x80 | ((code >> 12) & 0x3f));
                    tmp[tn++] = (char)(0x80 | ((code >> 6) & 0x3f));
                    tmp[tn++] = (char)(0x80 | (code & 0x3f));
                }
                break;
            }
            default: tmp[tn++] = esc; break;
            }
            sb_append(&b, tmp, (size_t)tn);
        } else {
            sb_append(&b, (const char *)&ch, 1);
        }
    }
    if (j->p >= j->end) { j->failed = 1; free(b.data); return NULL; }
    j->p++;
    if (!b.data) b.data = strdup("");
    return b.data;
}
static JVal *json_parse_value(JsonP *j, int depth) {
    if (depth > 64) { j->failed = 1; return NULL; }
    json_skip(j);
    if (j->p >= j->end) { j->failed = 1; return NULL; }
    JVal *v = calloc(1, sizeof(*v));
    if (!v) { j->failed = 1; return NULL; }
    char c = *j->p;
    if (c == '"') {
        v->type = 3;
        v->str = json_parse_string(j);
        if (j->failed) { jval_free(v); return NULL; }
    } else if (c == '[' || c == '{') {
        int is_object = c == '{';
        v->type = is_object ? 5 : 4;
        j->p++;
        json_skip(j);
        if (j->p < j->end && *j->p == (is_object ? '}' : ']')) {
            j->p++;
            return v;
        }
        for (;;) {
            char *key = NULL;
            if (is_object) {
                key = json_parse_string(j);
                json_skip(j);
                if (j->failed || j->p >= j->end || *j->p != ':') {
                    free(key); jval_free(v); j->failed = 1; return NULL;
                }
                j->p++;
            }
            JVal *item = json_parse_value(j, depth + 1);
            if (j->failed) { free(key); jval_free(v); return NULL; }
            v->items = realloc(v->items,
                               (size_t)(v->count + 1) * sizeof(JVal *));
            if (is_object)
                v->keys = realloc(v->keys,
                                  (size_t)(v->count + 1) * sizeof(char *));
            v->items[v->count] = item;
            if (is_object) v->keys[v->count] = key;
            v->count++;
            json_skip(j);
            if (j->p < j->end && *j->p == ',') { j->p++; continue; }
            if (j->p < j->end && *j->p == (is_object ? '}' : ']')) {
                j->p++;
                return v;
            }
            jval_free(v);
            j->failed = 1;
            return NULL;
        }
    } else if (!strncmp(j->p, "true", 4)) {
        v->type = 1; v->boolean = 1; j->p += 4;
    } else if (!strncmp(j->p, "false", 5)) {
        v->type = 1; v->boolean = 0; j->p += 5;
    } else if (!strncmp(j->p, "null", 4)) {
        v->type = 0; j->p += 4;
    } else {
        char *end = NULL;
        v->num = strtod(j->p, &end);
        if (end == j->p) { jval_free(v); j->failed = 1; return NULL; }
        v->type = 2;
        j->p = end;
    }
    return v;
}
static JVal *json_parse(const char *text) {
    if (!text) return NULL;
    JsonP j = {text, text + strlen(text), 0};
    JVal *v = json_parse_value(&j, 0);
    if (j.failed) { jval_free(v); return NULL; }
    return v;
}
static JVal *jval_get(JVal *object, const char *key) {
    if (!object || object->type != 5) return NULL;
    for (long i = 0; i < object->count; i++)
        if (!strcmp(object->keys[i], key)) return object->items[i];
    return NULL;
}
static void *decode_value(JVal *tagged) {
    JVal *t = jval_get(tagged, "t");
    JVal *v = jval_get(tagged, "v");
    if (!t || t->type != 3 || !v) return NULL;
    if (!strcmp(t->str, "s") && v->type == 3) return new_str(v->str);
    if (!strcmp(t->str, "url") && v->type == 3) return make_url(v->str);
    if (!strcmp(t->str, "i") && v->type == 2)
        return ina_nsnumber_new_longlong((long long)v->num);
    if (!strcmp(t->str, "d") && v->type == 2)
        return ina_nsnumber_new_double(v->num);
    if (!strcmp(t->str, "b")) {
        void *n = ina_nsnumber_new_longlong(v->boolean ? 1 : 0);
        ((InaNumberLayout *)n)->kind = 2;
        return n;
    }
    if (!strcmp(t->str, "n")) {
        InaClass *cls = ina_class_named("NSNull");
        return cls ? msg0(cls, "null") : NULL;
    }
    if (!strcmp(t->str, "data") && v->type == 3) {
        long len = 0;
        unsigned char *bytes = b64_decode(v->str, &len);
        if (!bytes) return NULL;
        void *data = ina_nsdata_new(bytes, len);
        free(bytes);
        return data;
    }
    if (!strcmp(t->str, "a") && v->type == 4) {
        void **items = malloc((size_t)(v->count ? v->count : 1) *
                              sizeof(void *));
        for (long i = 0; i < v->count; i++) items[i] = decode_value(v->items[i]);
        void *array = ina_nsarray_new(items, v->count);
        for (long i = 0; i < v->count; i++) release_obj(items[i]);
        free(items);
        return array;
    }
    if (!strcmp(t->str, "dict") && v->type == 5) {
        void **keys = malloc((size_t)(v->count ? v->count : 1) *
                             sizeof(void *));
        void **vals = malloc((size_t)(v->count ? v->count : 1) *
                             sizeof(void *));
        for (long i = 0; i < v->count; i++) {
            keys[i] = new_str(v->keys[i]);
            vals[i] = decode_value(v->items[i]);
        }
        void *dict = ina_nsdictionary_new(keys, vals, v->count);
        for (long i = 0; i < v->count; i++) {
            release_obj(keys[i]);
            release_obj(vals[i]);
        }
        free(keys);
        free(vals);
        return dict;
    }
    return NULL;
}

/* ---------------- host libsqlite3 via dlopen (minimal ABI) ----------------
   Only the entry points used below are resolved; SQLITE_TRANSIENT is
   (void*)-1 in the public ABI. */
#define INA_SQLITE_OK 0
#define INA_SQLITE_ROW 100
#define INA_SQLITE_DONE 101
static struct {
    int (*open)(const char *, void **);
    int (*close)(void *);
    int (*exec)(void *, const char *, void *, void *, char **);
    int (*prepare_v2)(void *, const char *, int, void **, const char **);
    int (*bind_text)(void *, int, const char *, int, void *);
    int (*step)(void *);
    const unsigned char *(*column_text)(void *, int);
    int (*finalize)(void *);
    const char *(*errmsg)(void *);
    const char *(*libversion)(void);
    int available;
    char load_error[256];
} sqlite_api;
static pthread_once_t sqlite_once = PTHREAD_ONCE_INIT;
static void sqlite_load(void) {
    if (getenv("INA_COREDATA_NO_SQLITE")) {
        snprintf(sqlite_api.load_error, sizeof(sqlite_api.load_error),
                 "libsqlite3 disabled by INA_COREDATA_NO_SQLITE");
        return;
    }
    static const char *names[] = {
        "libsqlite3.so.0", "libsqlite3.so", "libsqlite.so",
        "libsqlite3.dylib",
        "/usr/lib/libsqlite3.dylib", NULL
    };
    void *handle = NULL;
    const char *last_error = NULL;
    for (int i = 0; names[i] && !handle; i++) {
        handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (!handle) last_error = dlerror();
    }
    if (!handle) {
        snprintf(sqlite_api.load_error, sizeof(sqlite_api.load_error),
                 "host libsqlite3 not found via dlopen: %s",
                 last_error ? last_error : "unknown error");
        return;
    }
#define INA_SQLITE_SYM(field, name)                                       \
    do {                                                                  \
        *(void **)&sqlite_api.field = dlsym(handle, name);                \
        if (!sqlite_api.field) {                                          \
            snprintf(sqlite_api.load_error,                               \
                     sizeof(sqlite_api.load_error),                       \
                     "host libsqlite3 is missing %s", name);              \
            return;                                                       \
        }                                                                 \
    } while (0)
    INA_SQLITE_SYM(open, "sqlite3_open");
    INA_SQLITE_SYM(close, "sqlite3_close");
    INA_SQLITE_SYM(exec, "sqlite3_exec");
    INA_SQLITE_SYM(prepare_v2, "sqlite3_prepare_v2");
    INA_SQLITE_SYM(bind_text, "sqlite3_bind_text");
    INA_SQLITE_SYM(step, "sqlite3_step");
    INA_SQLITE_SYM(column_text, "sqlite3_column_text");
    INA_SQLITE_SYM(finalize, "sqlite3_finalize");
    INA_SQLITE_SYM(errmsg, "sqlite3_errmsg");
    INA_SQLITE_SYM(libversion, "sqlite3_libversion");
#undef INA_SQLITE_SYM
    sqlite_api.available = 1;
}
int ina_coredata_sqlite_available(void) {
    pthread_once(&sqlite_once, sqlite_load);
    return sqlite_api.available;
}
const char *ina_coredata_sqlite_version(void) {
    pthread_once(&sqlite_once, sqlite_load);
    return sqlite_api.available ? sqlite_api.libversion() : NULL;
}

/* ---------------- store backend ---------------- */
typedef struct {
    char *entity;
    char *oid;
    char *attributes; /* tagged-JSON object text */
} InaRecord;
enum { BACKEND_MEMORY = 0, BACKEND_SQLITE = 1, BACKEND_JSON = 2 };
typedef struct {
    int kind;
    char *path;      /* sqlite file, or JSON file for the fallback */
    void *db;        /* sqlite3* when kind == BACKEND_SQLITE */
    InaRecord *records; /* MEMORY/JSON: all records, loaded at open */
    long record_count, record_cap;
    pthread_mutex_t mutex;
} InaBackend;

static void record_clear(InaRecord *r) {
    free(r->entity);
    free(r->oid);
    free(r->attributes);
    memset(r, 0, sizeof(*r));
}
static int records_push(InaRecord **list, long *count, long *cap,
                        const char *entity, const char *oid,
                        const char *attributes) {
    if (*count == *cap) {
        long grown = *cap ? *cap * 2 : 16;
        InaRecord *next = realloc(*list, (size_t)grown * sizeof(InaRecord));
        if (!next) return 0;
        *list = next;
        *cap = grown;
    }
    (*list)[*count].entity = strdup(entity);
    (*list)[*count].oid = strdup(oid);
    (*list)[*count].attributes = strdup(attributes);
    (*count)++;
    return 1;
}
static void records_free(InaRecord *list, long count) {
    for (long i = 0; i < count; i++) record_clear(&list[i]);
    free(list);
}
static int mkdir_parents(const char *path) {
    char *copy = strdup(path);
    if (!copy) return 0;
    for (char *p = copy + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(copy, 0755);
            *p = '/';
        }
    }
    free(copy);
    return 1;
}
static void jval_write(StrBuf *b, JVal *v) {
    if (!v || v->type == 0) { sb_puts(b, "null"); return; }
    if (v->type == 1) { sb_puts(b, v->boolean ? "true" : "false"); return; }
    if (v->type == 2) { sb_printf(b, "%.17g", v->num); return; }
    if (v->type == 3) { sb_json_string(b, v->str); return; }
    if (v->type == 4) {
        sb_puts(b, "[");
        for (long i = 0; i < v->count; i++) {
            if (i) sb_puts(b, ",");
            jval_write(b, v->items[i]);
        }
        sb_puts(b, "]");
        return;
    }
    sb_puts(b, "{");
    for (long i = 0; i < v->count; i++) {
        if (i) sb_puts(b, ",");
        sb_json_string(b, v->keys[i]);
        sb_puts(b, ":");
        jval_write(b, v->items[i]);
    }
    sb_puts(b, "}");
}
/* JSON fallback file: [{"entity":..,"id":..,"attributes":{...}}, ...]
   attributes is embedded as a JSON object, not a string. */
static int backend_json_load(InaBackend *backend, char *err, size_t err_size) {
    FILE *f = fopen(backend->path, "rb");
    if (!f) return errno == ENOENT; /* no file yet: empty store */
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 256 * 1024 * 1024) {
        fclose(f);
        snprintf(err, err_size, "JSON store %s is unreadable", backend->path);
        return 0;
    }
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        snprintf(err, err_size, "JSON store %s is unreadable", backend->path);
        return 0;
    }
    fclose(f);
    buf[n] = 0;
    if (n == 0) { free(buf); return 1; }
    JVal *root = json_parse(buf);
    free(buf);
    if (!root || root->type != 4) {
        jval_free(root);
        snprintf(err, err_size, "JSON store %s is corrupt", backend->path);
        return 0;
    }
    for (long i = 0; i < root->count; i++) {
        JVal *row = root->items[i];
        JVal *entity = jval_get(row, "entity");
        JVal *oid = jval_get(row, "id");
        JVal *attrs = jval_get(row, "attributes");
        if (!entity || entity->type != 3 || !oid || oid->type != 3 ||
            !attrs || attrs->type != 5)
            continue;
        StrBuf b = {0};
        jval_write(&b, attrs);
        records_push(&backend->records, &backend->record_count,
                     &backend->record_cap, entity->str, oid->str,
                     b.data ? b.data : "{}");
        free(b.data);
    }
    jval_free(root);
    return 1;
}
static int backend_json_save(InaBackend *backend, char *err, size_t err_size) {
    mkdir_parents(backend->path);
    char *tmp = malloc(strlen(backend->path) + 16);
    if (!tmp) return 0;
    sprintf(tmp, "%s.tmp%ld", backend->path, (long)getpid());
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        snprintf(err, err_size, "cannot write JSON store %s: %s",
                 backend->path, strerror(errno));
        free(tmp);
        return 0;
    }
    fputs("[\n", f);
    for (long i = 0; i < backend->record_count; i++) {
        InaRecord *r = &backend->records[i];
        StrBuf b = {0};
        sb_puts(&b, "{\"entity\":");
        sb_json_string(&b, r->entity);
        sb_puts(&b, ",\"id\":");
        sb_json_string(&b, r->oid);
        sb_puts(&b, ",\"attributes\":");
        sb_puts(&b, r->attributes);
        sb_puts(&b, "}");
        fprintf(f, "%s%s\n", b.data ? b.data : "{}",
                i + 1 < backend->record_count ? "," : "");
        free(b.data);
    }
    fputs("]\n", f);
    int ok = fclose(f) == 0 && rename(tmp, backend->path) == 0;
    if (!ok) {
        snprintf(err, err_size, "cannot write JSON store %s: %s",
                 backend->path, strerror(errno));
        unlink(tmp);
    }
    free(tmp);
    return ok;
}
static int backend_sqlite_exec(InaBackend *backend, const char *sql,
                               char *err, size_t err_size) {
    char *message = NULL;
    int rc = sqlite_api.exec(backend->db, sql, NULL, NULL, &message);
    if (rc != INA_SQLITE_OK) {
        snprintf(err, err_size, "sqlite: %s",
                 message ? message : sqlite_api.errmsg(backend->db));
        return 0;
    }
    return 1;
}
static const char *coredata_default_dir(void) {
    const char *dir = getenv("INA_COREDATA_DIR");
    if (dir && *dir) return dir;
    dir = getenv("HOME");
    if (dir && *dir) return dir;
    dir = getenv("TMPDIR");
    if (dir && *dir) return dir;
    return "/tmp/ina-coredata";
}
static char *coredata_default_path(void) {
    const char *dir = coredata_default_dir();
    char *path = malloc(strlen(dir) + 32);
    if (path) sprintf(path, "%s/default.sqlite", dir);
    return path;
}
/* Open a backend. want_sqlite with no libsqlite3 -> JSON fallback at
   "<path>.json" (logged). Returns NULL + err on failure. */
static InaBackend *backend_open(int want_sqlite, const char *path,
                                char *err, size_t err_size) {
    InaBackend *backend = calloc(1, sizeof(*backend));
    if (!backend) {
        snprintf(err, err_size, "out of memory");
        return NULL;
    }
    pthread_mutex_init(&backend->mutex, NULL);
    if (!want_sqlite) {
        backend->kind = BACKEND_MEMORY;
        return backend;
    }
    char *default_path = NULL;
    if (!path || !*path) { default_path = coredata_default_path(); path = default_path; }
    if (!path) { free(backend); snprintf(err, err_size, "out of memory"); return NULL; }
    mkdir_parents(path);
    if (ina_coredata_sqlite_available()) {
        int sqlite_failed = 0;
        backend->kind = BACKEND_SQLITE;
        backend->path = strdup(path);
        int rc = sqlite_api.open(path, &backend->db);
        if (rc != INA_SQLITE_OK) {
            snprintf(err, err_size, "cannot open SQLite store %s: %s", path,
                     backend->db ? sqlite_api.errmsg(backend->db)
                                 : "out of memory");
            if (backend->db) sqlite_api.close(backend->db);
            backend->db = NULL; free(backend->path); backend->path = NULL;
            sqlite_failed = 1;
        }
        if (!sqlite_failed) sqlite_api.exec(backend->db, "PRAGMA journal_mode=WAL;", NULL, NULL,
                        NULL);
        if (!sqlite_failed && !backend_sqlite_exec(
                backend,
                "CREATE TABLE IF NOT EXISTS ina_managed_objects("
                "entity TEXT NOT NULL, object_id TEXT NOT NULL, "
                "attributes TEXT NOT NULL, "
                "PRIMARY KEY(entity, object_id));",
                err, err_size)) {
            sqlite_api.close(backend->db); backend->db = NULL;
            free(backend->path); backend->path = NULL;
            sqlite_failed = 1;
        }
        if (!sqlite_failed) { free(default_path); return backend; }
        fprintf(stderr, "[ina] CoreData: SQLite store unavailable (%s); falling back\n", err);
    }
    /* Honest fallback: no libsqlite3 on this host. */
    backend->kind = BACKEND_JSON;
    backend->path = malloc(strlen(path) + 6);
    sprintf(backend->path, "%s.json", path);
    fprintf(stderr,
            "[ina] CoreData: %s; using JSON fallback store %s\n",
            sqlite_api.load_error, backend->path);
    if (!backend_json_load(backend, err, err_size)) {
        fprintf(stderr, "[ina] CoreData: JSON store unavailable (%s); using in-memory store\n", err);
        free(backend->path); backend->path = NULL;
        backend->kind = BACKEND_MEMORY;
    }
    free(default_path);
    return backend;
}
static void backend_close(InaBackend *backend) {
    if (!backend) return;
    if (backend->db) sqlite_api.close(backend->db);
    records_free(backend->records, backend->record_count);
    free(backend->path);
    pthread_mutex_destroy(&backend->mutex);
    free(backend);
}
static const char *backend_name(InaBackend *backend) {
    if (!backend) return "in-memory";
    return backend->kind == BACKEND_SQLITE ? "sqlite"
           : backend->kind == BACKEND_JSON ? "json-fallback"
                                           : "in-memory";
}
/* Caller holds backend->mutex for put/delete/fetch/begin/commit. */
static int backend_put(InaBackend *backend, const char *entity,
                       const char *oid, const char *attributes,
                       char *err, size_t err_size) {
    if (backend->kind == BACKEND_SQLITE) {
        void *stmt = NULL;
        const char *sql =
            "INSERT OR REPLACE INTO ina_managed_objects"
            "(entity, object_id, attributes) VALUES(?1, ?2, ?3);";
        if (sqlite_api.prepare_v2(backend->db, sql, -1, &stmt, NULL) !=
            INA_SQLITE_OK) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            return 0;
        }
        sqlite_api.bind_text(stmt, 1, entity, -1, (void *)-1);
        sqlite_api.bind_text(stmt, 2, oid, -1, (void *)-1);
        sqlite_api.bind_text(stmt, 3, attributes, -1, (void *)-1);
        int rc = sqlite_api.step(stmt);
        sqlite_api.finalize(stmt);
        if (rc != INA_SQLITE_DONE) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            return 0;
        }
        return 1;
    }
    for (long i = 0; i < backend->record_count; i++) {
        InaRecord *r = &backend->records[i];
        if (!strcmp(r->entity, entity) && !strcmp(r->oid, oid)) {
            free(r->attributes);
            r->attributes = strdup(attributes);
            return backend->kind == BACKEND_JSON
                       ? backend_json_save(backend, err, err_size)
                       : 1;
        }
    }
    if (!records_push(&backend->records, &backend->record_count,
                      &backend->record_cap, entity, oid, attributes)) {
        snprintf(err, err_size, "out of memory");
        return 0;
    }
    return backend->kind == BACKEND_JSON
               ? backend_json_save(backend, err, err_size)
               : 1;
}
static int backend_delete(InaBackend *backend, const char *entity,
                          const char *oid, char *err, size_t err_size) {
    if (backend->kind == BACKEND_SQLITE) {
        void *stmt = NULL;
        const char *sql =
            "DELETE FROM ina_managed_objects "
            "WHERE entity = ?1 AND object_id = ?2;";
        if (sqlite_api.prepare_v2(backend->db, sql, -1, &stmt, NULL) !=
            INA_SQLITE_OK) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            return 0;
        }
        sqlite_api.bind_text(stmt, 1, entity, -1, (void *)-1);
        sqlite_api.bind_text(stmt, 2, oid, -1, (void *)-1);
        int rc = sqlite_api.step(stmt);
        sqlite_api.finalize(stmt);
        if (rc != INA_SQLITE_DONE) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            return 0;
        }
        return 1;
    }
    long kept = 0;
    for (long i = 0; i < backend->record_count; i++) {
        InaRecord *r = &backend->records[i];
        if (!strcmp(r->entity, entity) && !strcmp(r->oid, oid))
            record_clear(r);
        else
            backend->records[kept++] = *r;
    }
    backend->record_count = kept;
    return backend->kind == BACKEND_JSON
               ? backend_json_save(backend, err, err_size)
               : 1;
}
/* Fetch all records for one entity (entity NULL = all). Caller frees
   with records_free. Returns 0 on error. */
static int backend_fetch(InaBackend *backend, const char *entity,
                         InaRecord **out, long *out_count,
                         char *err, size_t err_size) {
    *out = NULL;
    *out_count = 0;
    long cap = 0;
    if (backend->kind == BACKEND_SQLITE) {
        void *stmt = NULL;
        const char *sql = entity
            ? "SELECT entity, object_id, attributes FROM "
              "ina_managed_objects WHERE entity = ?1 ORDER BY rowid;"
            : "SELECT entity, object_id, attributes FROM "
              "ina_managed_objects ORDER BY rowid;";
        if (sqlite_api.prepare_v2(backend->db, sql, -1, &stmt, NULL) !=
            INA_SQLITE_OK) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            return 0;
        }
        if (entity) sqlite_api.bind_text(stmt, 1, entity, -1, (void *)-1);
        int rc;
        while ((rc = sqlite_api.step(stmt)) == INA_SQLITE_ROW) {
            const unsigned char *e = sqlite_api.column_text(stmt, 0);
            const unsigned char *o = sqlite_api.column_text(stmt, 1);
            const unsigned char *a = sqlite_api.column_text(stmt, 2);
            records_push(out, out_count, &cap,
                         e ? (const char *)e : "",
                         o ? (const char *)o : "",
                         a ? (const char *)a : "{}");
        }
        sqlite_api.finalize(stmt);
        if (rc != INA_SQLITE_DONE) {
            snprintf(err, err_size, "sqlite: %s",
                     sqlite_api.errmsg(backend->db));
            records_free(*out, *out_count);
            *out = NULL;
            *out_count = 0;
            return 0;
        }
        return 1;
    }
    for (long i = 0; i < backend->record_count; i++) {
        InaRecord *r = &backend->records[i];
        if (entity && strcmp(r->entity, entity)) continue;
        records_push(out, out_count, &cap, r->entity, r->oid, r->attributes);
    }
    return 1;
}
static int backend_begin(InaBackend *backend, char *err, size_t err_size) {
    if (backend->kind != BACKEND_SQLITE) return 1;
    return backend_sqlite_exec(backend, "BEGIN IMMEDIATE;", err, err_size);
}
static int backend_commit(InaBackend *backend, char *err, size_t err_size) {
    if (backend->kind != BACKEND_SQLITE) return 1;
    return backend_sqlite_exec(backend, "COMMIT;", err, err_size);
}
static void backend_rollback(InaBackend *backend) {
    if (backend->kind != BACKEND_SQLITE) return;
    char err[128];
    backend_sqlite_exec(backend, "ROLLBACK;", err, sizeof(err));
}
/* file:// URL -> filesystem path (percent-decoded); plain paths pass
   through; other schemes return NULL. Caller frees. */
static char *path_from_url_string(const char *url) {
    if (!url || !*url) return NULL;
    const char *path = url;
    if (!strncasecmp(url, "file://", 7)) {
        path = url + 7;
        if (*path != '/') { /* file://host/path */
            const char *slash = strchr(path, '/');
            if (!slash) return NULL;
            path = slash;
        }
    } else if (strstr(url, "://")) {
        return NULL;
    }
    char *out = malloc(strlen(path) + 1);
    char *w = out;
    for (const char *p = path; *p && *p != '?' && *p != '#'; p++) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) &&
            isxdigit((unsigned char)p[2])) {
            char hex[3] = {p[1], p[2], 0};
            *w++ = (char)strtol(hex, NULL, 16);
            p += 2;
        } else {
            *w++ = *p;
        }
    }
    *w = 0;
    return out;
}
static char *new_oid(void) {
    unsigned char bytes[16];
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(bytes, 1, sizeof(bytes), f) != sizeof(bytes)) {
        static unsigned long counter;
        unsigned long seed = (unsigned long)time(NULL) * 2654435761ul ^
                             (unsigned long)getpid() << 16 ^ ++counter;
        for (size_t i = 0; i < sizeof(bytes); i++) {
            seed = seed * 6364136223846793005ul + 1442695040888963407ul;
            bytes[i] = (unsigned char)(seed >> 56);
        }
    }
    if (f) fclose(f);
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    char *out = malloc(37);
    snprintf(out, 37,
             "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-"
             "%02X%02X%02X%02X%02X%02X",
             bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5],
             bytes[6], bytes[7], bytes[8], bytes[9], bytes[10], bytes[11],
             bytes[12], bytes[13], bytes[14], bytes[15]);
    return out;
}

/* ---------------- NSSet / NSMutableSet ---------------- */
typedef struct {
    void *isa;
    void **items;
    long count, cap;
} InaSet;
static void set_clear(InaSet *s) {
    for (long i = 0; i < s->count; i++) release_obj(s->items[i]);
    free(s->items);
    s->items = NULL;
    s->count = s->cap = 0;
}
static int set_contains(InaSet *s, void *object) {
    for (long i = 0; i < s->count; i++) {
        if (s->items[i] == object) return 1;
        InaIMP eq = (InaIMP)ina_lookup_imp(*(void **)s->items[i], "isEqual:");
        if (eq && eq(s->items[i], (void *)"isEqual:", object)) return 1;
    }
    return 0;
}
static void set_add(InaSet *s, void *object) {
    if (!object || set_contains(s, object)) return;
    if (s->count == s->cap) {
        s->cap = s->cap ? s->cap * 2 : 8;
        s->items = realloc(s->items, (size_t)s->cap * sizeof(void *));
    }
    s->items[s->count++] = retain_obj(object);
}
static void *set_new_with(InaClass *cls, void **items, long count) {
    InaSet *s = ina_alloc_object(cls);
    if (!s) return NULL;
    for (long i = 0; i < count; i++) set_add(s, items[i]);
    return s;
}
static void *set_class_empty(InaClass *cls, void *sel) {
    (void)sel;
    return set_new_with(cls, NULL, 0);
}
static void *set_class_with_object(InaClass *cls, void *sel, void *object) {
    (void)sel;
    return set_new_with(cls, &object, object ? 1 : 0);
}
static void *set_class_with_objects(InaClass *cls, void *sel, void **items,
                                    unsigned long count) {
    (void)sel;
    return set_new_with(cls, items, (long)count);
}
static void *set_init(void *self, void *sel) {
    (void)sel;
    set_clear(self);
    return self;
}
static unsigned long set_count(void *self, void *sel) {
    (void)sel;
    return (unsigned long)((InaSet *)self)->count;
}
static void *set_all_objects(void *self, void *sel) {
    (void)sel;
    InaSet *s = self;
    return ina_nsarray_new(s->items, s->count);
}
static int set_contains_obj(void *self, void *sel, void *object) {
    (void)sel;
    return object && set_contains(self, object);
}
static void *set_member(void *self, void *sel, void *object) {
    (void)sel;
    InaSet *s = self;
    if (!object) return NULL;
    for (long i = 0; i < s->count; i++) {
        if (s->items[i] == object) return s->items[i];
        InaIMP eq = (InaIMP)ina_lookup_imp(*(void **)s->items[i], "isEqual:");
        if (eq && eq(s->items[i], (void *)"isEqual:", object))
            return s->items[i];
    }
    return NULL;
}
static void *set_any_object(void *self, void *sel) {
    (void)sel;
    InaSet *s = self;
    return s->count ? s->items[0] : NULL;
}
static void set_dealloc(void *self, void *sel) {
    (void)sel;
    set_clear(self);
}
static void mutset_add(void *self, void *sel, void *object) {
    (void)sel;
    set_add(self, object);
}
static void mutset_remove(void *self, void *sel, void *object) {
    (void)sel;
    InaSet *s = self;
    long kept = 0;
    for (long i = 0; i < s->count; i++) {
        if (s->items[i] == object)
            release_obj(s->items[i]);
        else
            s->items[kept++] = s->items[i];
    }
    s->count = kept;
}
static void mutset_remove_all(void *self, void *sel) {
    (void)sel;
    set_clear(self);
}
static const InaHostMethod nsset_methods[] = {
    {"init", "@16@0:8", (void *)set_init},
    {"count", "Q16@0:8", (void *)set_count},
    {"allObjects", "@16@0:8", (void *)set_all_objects},
    {"containsObject:", "B24@0:8@16", (void *)set_contains_obj},
    {"member:", "@24@0:8@16", (void *)set_member},
    {"anyObject", "@16@0:8", (void *)set_any_object},
    {"dealloc", "v16@0:8", (void *)set_dealloc},
};
static const InaHostMethod nsset_class_methods[] = {
    {"set", "@16@0:8", (void *)set_class_empty},
    {"setWithObject:", "@24@0:8@16", (void *)set_class_with_object},
    {"setWithObjects:count:", "@32@0:8^@16Q24",
     (void *)set_class_with_objects},
};
InaHostClassDef ina_def_NSSet = {
    .methods = {sizeof(nsset_methods) / sizeof(nsset_methods[0]),
                nsset_methods},
    .class_methods = {sizeof(nsset_class_methods) /
                      sizeof(nsset_class_methods[0]), nsset_class_methods},
    .name = "NSSet", .super_name = "NSObject",
    .instance_size = sizeof(InaSet),
};
static const InaHostMethod nsmutableset_methods[] = {
    {"addObject:", "v24@0:8@16", (void *)mutset_add},
    {"removeObject:", "v24@0:8@16", (void *)mutset_remove},
    {"removeAllObjects", "v16@0:8", (void *)mutset_remove_all},
};
InaHostClassDef ina_def_NSMutableSet = {
    .methods = {sizeof(nsmutableset_methods) /
                sizeof(nsmutableset_methods[0]), nsmutableset_methods},
    .class_methods = {sizeof(nsset_class_methods) /
                      sizeof(nsset_class_methods[0]), nsset_class_methods},
    .name = "NSMutableSet", .super_name = "NSSet",
    .instance_size = sizeof(InaSet),
};

/* ---------------- value comparison / key-path lookup ---------------- */
/* -2 incomparable, else -1/0/1 like NSComparisonResult. */
static int compare_values(void *a, void *b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    if (ina_is_kind_of(a, &ina_def_NSNumber.cls) &&
        ina_is_kind_of(b, &ina_def_NSNumber.cls)) {
        double da = ((InaNumberLayout *)a)->d;
        double db = ((InaNumberLayout *)b)->d;
        return da < db ? -1 : da > db ? 1 : 0;
    }
    if (is_string_obj(a) && is_string_obj(b)) {
        int c = strcmp(ina_nsstring_utf8(a), ina_nsstring_utf8(b));
        return c < 0 ? -1 : c > 0 ? 1 : 0;
    }
    if (ina_is_kind_of(a, &ina_def_NSNull.cls) &&
        ina_is_kind_of(b, &ina_def_NSNull.cls))
        return 0;
    InaIMP eq = (InaIMP)ina_lookup_imp(*(void **)a, "isEqual:");
    if (eq && eq(a, (void *)"isEqual:", b)) return 0;
    return -2;
}
static void *value_for_key_path(void *object, const char *key_path) {
    void *current = object;
    char *copy = strdup(key_path);
    char *save = NULL;
    for (char *part = strtok_r(copy, ".", &save); part && current;
         part = strtok_r(NULL, ".", &save)) {
        void *key = new_str(part);
        if (ina_is_kind_of(current, &ina_def_NSDictionary.cls))
            current = msg1(current, "objectForKey:", key);
        else
            current = msg1(current, "valueForKey:", key);
        release_obj(key);
    }
    free(copy);
    return current;
}

/* ---------------- NSPredicate ---------------- */
enum {
    PRED_CLAUSE = 0, PRED_AND = 1, PRED_OR = 2, PRED_TRUE = 3,
    PRED_FALSE = 4
};
enum {
    OP_EQ, OP_NE, OP_GT, OP_LT, OP_GE, OP_LE, OP_CONTAINS, OP_BEGINS,
    OP_ENDS, OP_LIKE, OP_IN
};
typedef struct {
    void *isa;
    int kind;
    char *key;        /* clause only */
    int op;           /* clause only */
    void *value;      /* clause only, retained */
    void **children;  /* AND/OR: NSPredicate objects, retained */
    long child_count;
    void *format;     /* NSString, retained or NULL */
} InaPredicate;
static void predicate_clear(InaPredicate *p) {
    free(p->key);
    p->key = NULL;
    release_obj(p->value);
    p->value = NULL;
    for (long i = 0; i < p->child_count; i++) release_obj(p->children[i]);
    free(p->children);
    p->children = NULL;
    p->child_count = 0;
    release_obj(p->format);
    p->format = NULL;
}
static InaPredicate *predicate_new(void) {
    return ina_alloc_object(&ina_def_NSPredicate.cls);
}
static int predicate_evaluate(InaPredicate *p, void *object) {
    if (!p) return 1;
    switch (p->kind) {
    case PRED_TRUE: return 1;
    case PRED_FALSE: return 0;
    case PRED_AND:
        for (long i = 0; i < p->child_count; i++)
            if (!predicate_evaluate(p->children[i], object)) return 0;
        return 1;
    case PRED_OR:
        for (long i = 0; i < p->child_count; i++)
            if (predicate_evaluate(p->children[i], object)) return 1;
        return 0;
    default: break;
    }
    void *actual = value_for_key_path(object, p->key ? p->key : "");
    void *expected = p->value;
    if (p->op == OP_IN) {
        if (!expected || !ina_is_kind_of(expected, &ina_def_NSArray.cls))
            return 0;
        unsigned long count = imp_ulong(expected, "count");
        for (unsigned long i = 0; i < count; i++)
            if (compare_values(actual, imp_at_index(expected, i)) == 0)
                return 1;
        return 0;
    }
    if (p->op == OP_CONTAINS || p->op == OP_BEGINS || p->op == OP_ENDS ||
        p->op == OP_LIKE) {
        if (!is_string_obj(actual) || !is_string_obj(expected)) return 0;
        const char *haystack = ina_nsstring_utf8(actual);
        const char *needle = ina_nsstring_utf8(expected);
        if (p->op == OP_CONTAINS) return strstr(haystack, needle) != NULL;
        if (p->op == OP_BEGINS)
            return !strncmp(haystack, needle, strlen(needle));
        if (p->op == OP_ENDS) {
            size_t hl = strlen(haystack), nl = strlen(needle);
            return hl >= nl && !strcmp(haystack + hl - nl, needle);
        }
        /* LIKE: % at either end only */
        size_t nl = strlen(needle);
        int lead = nl && needle[0] == '%';
        int trail = nl && needle[nl - 1] == '%';
        char *core = strndup(needle + (lead ? 1 : 0),
                             nl - (lead ? 1 : 0) - (trail && nl > 1 ? 1 : 0));
        int result;
        if (lead && trail) result = strstr(haystack, core) != NULL;
        else if (lead) {
            size_t hl = strlen(haystack), cl = strlen(core);
            result = hl >= cl && !strcmp(haystack + hl - cl, core);
        } else if (trail) result = !strncmp(haystack, core, strlen(core));
        else result = !strcmp(haystack, core);
        free(core);
        return result;
    }
    int cmp = compare_values(actual, expected);
    switch (p->op) {
    case OP_EQ: return cmp == 0;
    case OP_NE: return cmp != 0;
    case OP_GT: return cmp == 1;
    case OP_LT: return cmp == -1;
    case OP_GE: return cmp == 0 || cmp == 1;
    case OP_LE: return cmp == 0 || cmp == -1;
    default: return 0;
    }
}
/* Parse one clause "key OP value"; value placeholders consume args.
   Returns NULL and sets *failed on a grammar error. */
static InaPredicate *predicate_parse_clause(const char *text, va_list *args,
                                            int *failed) {
    while (isspace((unsigned char)*text)) text++;
    const char *p = text;
    while (*p && !isspace((unsigned char)*p) && *p != '=' && *p != '!' &&
           *p != '<' && *p != '>')
        p++;
    if (p == text) { *failed = 1; return NULL; }
    char *key = strndup(text, (size_t)(p - text));
    while (isspace((unsigned char)*p)) p++;
    int op;
    if (!strncmp(p, "==", 2)) { op = OP_EQ; p += 2; }
    else if (!strncmp(p, "!=", 2) || !strncmp(p, "<>", 2)) { op = OP_NE; p += 2; }
    else if (!strncmp(p, ">=", 2)) { op = OP_GE; p += 2; }
    else if (!strncmp(p, "<=", 2)) { op = OP_LE; p += 2; }
    else if (*p == '=') { op = OP_EQ; p++; }
    else if (*p == '>') { op = OP_GT; p++; }
    else if (*p == '<') { op = OP_LT; p++; }
    else if (!strncasecmp(p, "CONTAINS", 8)) { op = OP_CONTAINS; p += 8; }
    else if (!strncasecmp(p, "BEGINSWITH", 10)) { op = OP_BEGINS; p += 10; }
    else if (!strncasecmp(p, "ENDSWITH", 8)) { op = OP_ENDS; p += 8; }
    else if (!strncasecmp(p, "LIKE", 4)) { op = OP_LIKE; p += 4; }
    else if (!strncasecmp(p, "IN", 2)) { op = OP_IN; p += 2; }
    else { free(key); *failed = 1; return NULL; }
    while (isspace((unsigned char)*p)) p++;
    void *value = NULL;
    if (!strncmp(p, "%@", 2)) {
        value = va_arg(*args, void *);
        int supported = 1;
        value = copy_value(value, &supported);
        if (!supported) value = NULL;
        p += 2;
    } else if (!strncmp(p, "%ld", 3) || !strncmp(p, "%lld", 4)) {
        long long v = va_arg(*args, long long);
        value = ina_nsnumber_new_longlong(v);
        p += p[2] == 'l' ? 4 : 3;
    } else if (!strncmp(p, "%d", 2) || !strncmp(p, "%i", 2)) {
        value = ina_nsnumber_new_longlong(va_arg(*args, int));
        p += 2;
    } else if (!strncmp(p, "%f", 2) || !strncmp(p, "%lf", 3)) {
        value = ina_nsnumber_new_double(va_arg(*args, double));
        p += p[1] == 'l' ? 3 : 2;
    } else if (*p == '\'' || *p == '"') {
        char quote = *p++;
        const char *start = p;
        while (*p && *p != quote) p++;
        char *literal = strndup(start, (size_t)(p - start));
        value = new_str(literal);
        free(literal);
        if (*p == quote) p++;
    } else if (!strncasecmp(p, "true", 4) || !strncasecmp(p, "YES", 3)) {
        value = ina_nsnumber_new_longlong(1);
        ((InaNumberLayout *)value)->kind = 2;
        p += !strncasecmp(p, "true", 4) ? 4 : 3;
    } else if (!strncasecmp(p, "false", 5) || !strncasecmp(p, "NO", 2)) {
        value = ina_nsnumber_new_longlong(0);
        ((InaNumberLayout *)value)->kind = 2;
        p += !strncasecmp(p, "false", 5) ? 5 : 2;
    } else if (!strncasecmp(p, "nil", 3) || !strncasecmp(p, "NULL", 4)) {
        value = NULL;
        p += !strncasecmp(p, "nil", 3) ? 3 : 4;
    } else {
        char *end = NULL;
        double number = strtod(p, &end);
        if (end == p) { free(key); *failed = 1; return NULL; }
        value = (number == (double)(long long)number &&
                 !strchr(p, '.') && !strchr(p, 'e') && !strchr(p, 'E'))
                    ? ina_nsnumber_new_longlong((long long)number)
                    : ina_nsnumber_new_double(number);
        p = end;
    }
    while (isspace((unsigned char)*p)) p++;
    if (*p) { free(key); release_obj(value); *failed = 1; return NULL; }
    InaPredicate *predicate = predicate_new();
    predicate->kind = PRED_CLAUSE;
    predicate->key = key;
    predicate->op = op;
    predicate->value = value;
    return predicate;
}
static void *predicate_with_format(InaClass *cls, void *sel, void *format,
                                   ...) {
    (void)cls; (void)sel;
    if (!is_string_obj(format)) return NULL;
    const char *text = ina_nsstring_utf8(format);
    va_list args;
    va_start(args, format);
    /* Split on top-level AND/OR (no parentheses in this subset).
       AND binds tighter than OR, as in NSPredicate. */
    InaPredicate *result = NULL;
    const char *cursor = text;
    int failed = 0;
    for (;;) {
        /* one AND-group */
        InaPredicate *group = NULL;
        for (;;) {
            const char *and_at = strcasestr(cursor, " AND ");
            const char *or_at = strcasestr(cursor, " OR ");
            const char *clause_end;
            int next_is_and = 0;
            if (and_at && (!or_at || and_at < or_at)) {
                clause_end = and_at;
                next_is_and = 1;
            } else if (or_at) {
                clause_end = or_at;
            } else {
                clause_end = cursor + strlen(cursor);
            }
            char *clause_text = strndup(cursor, (size_t)(clause_end - cursor));
            InaPredicate *clause =
                predicate_parse_clause(clause_text, &args, &failed);
            free(clause_text);
            if (failed || !clause) {
                release_obj(group);
                release_obj(result);
                va_end(args);
                fprintf(stderr,
                        "[ina] NSPredicate: unsupported format \"%s\" "
                        "(subset grammar in guest/ina_dataweb.h)\n", text);
                return NULL;
            }
            if (!group) {
                group = clause;
            } else if (group->kind == PRED_AND) {
                group->children = realloc(
                    group->children,
                    (size_t)(group->child_count + 1) * sizeof(void *));
                group->children[group->child_count++] = clause;
            } else {
                InaPredicate *and_predicate = predicate_new();
                and_predicate->kind = PRED_AND;
                and_predicate->children = malloc(2 * sizeof(void *));
                and_predicate->children[0] = group;
                and_predicate->children[1] = clause;
                and_predicate->child_count = 2;
                group = and_predicate;
            }
            cursor = clause_end;
            if (next_is_and) {
                cursor += 5;
                continue;
            }
            break;
        }
        if (!result) {
            result = group;
        } else if (result->kind == PRED_OR) {
            result->children = realloc(
                result->children,
                (size_t)(result->child_count + 1) * sizeof(void *));
            result->children[result->child_count++] = group;
        } else {
            InaPredicate *or_predicate = predicate_new();
            or_predicate->kind = PRED_OR;
            or_predicate->children = malloc(2 * sizeof(void *));
            or_predicate->children[0] = result;
            or_predicate->children[1] = group;
            or_predicate->child_count = 2;
            result = or_predicate;
        }
        if (!*cursor) break;
        cursor += 4; /* " OR " */
    }
    va_end(args);
    if (result) result->format = copy_str_obj(format);
    return result;
}
static void *predicate_with_value(InaClass *cls, void *sel, int value) {
    (void)cls; (void)sel;
    InaPredicate *p = predicate_new();
    p->kind = value ? PRED_TRUE : PRED_FALSE;
    return p;
}
static int predicate_evaluate_obj(void *self, void *sel, void *object) {
    (void)sel;
    return predicate_evaluate(self, object);
}
static void *predicate_format(void *self, void *sel) {
    (void)sel;
    InaPredicate *p = self;
    return p->format ? p->format : new_str("");
}
static void predicate_dealloc(void *self, void *sel) {
    (void)sel;
    predicate_clear(self);
}
static const InaHostMethod nspredicate_methods[] = {
    {"evaluateWithObject:", "B24@0:8@16", (void *)predicate_evaluate_obj},
    {"predicateFormat", "@16@0:8", (void *)predicate_format},
    {"dealloc", "v16@0:8", (void *)predicate_dealloc},
};
static const InaHostMethod nspredicate_class_methods[] = {
    {"predicateWithFormat:", "@24@0:8@16", (void *)predicate_with_format},
    {"predicateWithValue:", "@20@0:8B16", (void *)predicate_with_value},
};
InaHostClassDef ina_def_NSPredicate = {
    .methods = {sizeof(nspredicate_methods) / sizeof(nspredicate_methods[0]),
                nspredicate_methods},
    .class_methods = {sizeof(nspredicate_class_methods) /
                      sizeof(nspredicate_class_methods[0]),
                      nspredicate_class_methods},
    .name = "NSPredicate", .super_name = "NSObject",
    .instance_size = sizeof(InaPredicate),
};

/* ---------------- NSSortDescriptor ---------------- */
typedef struct {
    void *isa;
    void *key; /* NSString */
    int ascending;
} InaSortDescriptor;
static void *sort_descriptor_new(void *key, int ascending) {
    InaSortDescriptor *d = ina_alloc_object(&ina_def_NSSortDescriptor.cls);
    if (!d) return NULL;
    d->key = copy_str_obj(key);
    d->ascending = ascending;
    return d;
}
static void *sort_class_with_key(InaClass *cls, void *sel, void *key,
                                 int ascending) {
    (void)cls; (void)sel;
    return sort_descriptor_new(key, ascending);
}
static void *sort_init_with_key(void *self, void *sel, void *key,
                                int ascending) {
    (void)sel;
    InaSortDescriptor *d = self;
    void *copy = copy_str_obj(key);
    set_obj(&d->key, copy);
    release_obj(copy);
    d->ascending = ascending;
    return self;
}
static void *sort_key(void *self, void *sel) {
    (void)sel;
    return ((InaSortDescriptor *)self)->key;
}
static int sort_ascending(void *self, void *sel) {
    (void)sel;
    return ((InaSortDescriptor *)self)->ascending;
}
static void sort_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaSortDescriptor *)self)->key);
}
static const InaHostMethod nssortdescriptor_methods[] = {
    {"initWithKey:ascending:", "@28@0:8@16B24",
     (void *)sort_init_with_key},
    {"key", "@16@0:8", (void *)sort_key},
    {"ascending", "B16@0:8", (void *)sort_ascending},
    {"dealloc", "v16@0:8", (void *)sort_dealloc},
};
static const InaHostMethod nssortdescriptor_class_methods[] = {
    {"sortDescriptorWithKey:ascending:", "@28@0:8@16B24",
     (void *)sort_class_with_key},
};
InaHostClassDef ina_def_NSSortDescriptor = {
    .methods = {sizeof(nssortdescriptor_methods) /
                sizeof(nssortdescriptor_methods[0]),
                nssortdescriptor_methods},
    .class_methods = {sizeof(nssortdescriptor_class_methods) /
                      sizeof(nssortdescriptor_class_methods[0]),
                      nssortdescriptor_class_methods},
    .name = "NSSortDescriptor", .super_name = "NSObject",
    .instance_size = sizeof(InaSortDescriptor),
};

/* ---------------- CoreData object layouts ---------------- */
typedef struct {
    void *isa;
    void *name;       /* NSString */
    void *class_name; /* NSString */
} InaEntity;
typedef struct {
    void *isa;
    void **entities; /* InaEntity objects, retained */
    long entity_count, entity_cap;
    void *url;       /* NSURL or NULL */
} InaModel;
typedef struct {
    void *isa;
    void *type;          /* NSString (requested type) */
    void *url;           /* NSURL or NULL */
    void *configuration; /* NSString or NULL */
    void *coordinator;   /* assign */
    InaBackend *backend;
} InaStore;
typedef struct {
    void *isa;
    void *model; /* retained */
    void **stores;
    long store_count, store_cap;
} InaCoordinator;
typedef struct {
    void *isa;
    void *entity; /* retained */
    char *oid;
    int temporary;
} InaObjectID;
typedef struct {
    char *key;
    void *value; /* retained */
} InaKV;
/* Layout mirrored by guest/ina_dataweb.h NSManagedObject ivars. */
typedef struct {
    void *isa;
    void *entity;  /* retained */
    void *context; /* assign */
    char *oid;
    InaKV *values;
    long value_count, value_cap;
    char **changed_keys;
    long changed_count, changed_cap;
    int inserted, updated, deleted;
    void *object_id; /* InaObjectID, retained, lazy */
} InaManagedObject;
typedef struct {
    void *isa;
    void *entity_name; /* NSString or NULL */
    void *entity;      /* retained or NULL */
    void *predicate;   /* retained or NULL */
    void *sort_descriptors; /* NSArray or NULL */
    unsigned long fetch_limit, fetch_offset, fetch_batch_size;
    long result_type;
    int returns_faults;
} InaFetchRequest;
typedef struct {
    void *isa;
    void *coordinator; /* retained or NULL */
    long concurrency;
    void *name;        /* NSString or NULL */
    int auto_merge;    /* stored only */
    void **objects;    /* registered InaManagedObject, retained */
    long object_count, object_cap;
} InaContext;
typedef struct {
    void *isa;
    void *name;        /* NSString */
    void *model;       /* retained */
    void *coordinator; /* retained */
    void *view_context;/* retained, lazy */
} InaContainer;

/* forward declarations */
static InaEntity *entity_new(const char *name);
static InaEntity *model_entity_named(InaModel *model, const char *name,
                                     int create);
static InaEntity *context_entity_named(InaContext *context, const char *name,
                                       int create);
static void context_register(InaContext *context, InaManagedObject *object);
static void context_unregister(InaContext *context, InaManagedObject *object);
static InaManagedObject *managed_object_new(InaEntity *entity,
                                            InaContext *context);
static void managed_object_set_oid(InaManagedObject *object, const char *oid);
static void managed_object_load_attributes(InaManagedObject *object,
                                           const char *attributes_json);
static char *managed_object_attributes_json(InaManagedObject *object);
static const char *entity_name_of(InaManagedObject *object);

/* ---------------- NSEntityDescription ---------------- */
static InaEntity *entity_new(const char *name) {
    InaEntity *entity = ina_alloc_object(&ina_def_NSEntityDescription.cls);
    if (!entity) return NULL;
    entity->name = new_str(name ? name : "");
    entity->class_name = new_str("NSManagedObject");
    return entity;
}
static void *entity_init_with_name(void *self, void *sel, void *name) {
    (void)sel;
    InaEntity *entity = self;
    void *copy = copy_str_obj(name);
    set_obj(&entity->name, copy ? copy : new_str(""));
    release_obj(copy);
    if (!entity->class_name) entity->class_name = new_str("NSManagedObject");
    return self;
}
static void *entity_name_get(void *self, void *sel) {
    (void)sel;
    return ((InaEntity *)self)->name;
}
static void entity_name_set(void *self, void *sel, void *name) {
    (void)sel;
    InaEntity *entity = self;
    void *copy = copy_str_obj(name);
    set_obj(&entity->name, copy);
    release_obj(copy);
}
static void *entity_class_name_get(void *self, void *sel) {
    (void)sel;
    return ((InaEntity *)self)->class_name;
}
static void entity_class_name_set(void *self, void *sel, void *name) {
    (void)sel;
    InaEntity *entity = self;
    void *copy = copy_str_obj(name);
    set_obj(&entity->class_name, copy);
    release_obj(copy);
}
static void entity_dealloc(void *self, void *sel) {
    (void)sel;
    InaEntity *entity = self;
    release_obj(entity->name);
    release_obj(entity->class_name);
}
static void *entity_for_name(InaClass *cls, void *sel, void *name,
                             void *context) {
    (void)cls; (void)sel;
    if (!is_string_obj(name) || !context) return NULL;
    return context_entity_named(context, ina_nsstring_utf8(name), 1);
}
static void *entity_insert_new(InaClass *cls, void *sel, void *name,
                               void *context) {
    (void)cls; (void)sel;
    if (!is_string_obj(name) || !context) return NULL;
    InaEntity *entity =
        context_entity_named(context, ina_nsstring_utf8(name), 1);
    if (!entity) return NULL;
    InaManagedObject *object = managed_object_new(entity, context);
    if (object) {
        object->inserted = 1;
        context_register(context, object);
    }
    return object;
}
static const InaHostMethod nsentity_methods[] = {
    {"initWithName:", "@24@0:8@16", (void *)entity_init_with_name},
    {"name", "@16@0:8", (void *)entity_name_get},
    {"setName:", "v24@0:8@16", (void *)entity_name_set},
    {"managedObjectClassName", "@16@0:8", (void *)entity_class_name_get},
    {"setManagedObjectClassName:", "v24@0:8@16",
     (void *)entity_class_name_set},
    {"dealloc", "v16@0:8", (void *)entity_dealloc},
};
static const InaHostMethod nsentity_class_methods[] = {
    {"entityForName:inManagedObjectContext:", "@32@0:8@16@24",
     (void *)entity_for_name},
    {"insertNewObjectForEntityForName:inManagedObjectContext:",
     "@32@0:8@16@24", (void *)entity_insert_new},
};
InaHostClassDef ina_def_NSEntityDescription = {
    .methods = {sizeof(nsentity_methods) / sizeof(nsentity_methods[0]),
                nsentity_methods},
    .class_methods = {sizeof(nsentity_class_methods) /
                      sizeof(nsentity_class_methods[0]),
                      nsentity_class_methods},
    .name = "NSEntityDescription", .super_name = "NSObject",
    .instance_size = sizeof(InaEntity),
};

/* ---------------- NSManagedObjectModel ---------------- */
static void model_clear(InaModel *model) {
    for (long i = 0; i < model->entity_count; i++)
        release_obj(model->entities[i]);
    free(model->entities);
    model->entities = NULL;
    model->entity_count = model->entity_cap = 0;
    release_obj(model->url);
    model->url = NULL;
}
static void model_add_entity(InaModel *model, InaEntity *entity) {
    if (!model || !entity) return;
    for (long i = 0; i < model->entity_count; i++)
        if (model->entities[i] == entity) return;
    if (model->entity_count == model->entity_cap) {
        model->entity_cap = model->entity_cap ? model->entity_cap * 2 : 8;
        model->entities = realloc(model->entities,
                                  (size_t)model->entity_cap * sizeof(void *));
    }
    model->entities[model->entity_count++] = retain_obj(entity);
}
static InaEntity *model_entity_named(InaModel *model, const char *name,
                                     int create) {
    if (!name) return NULL;
    if (model) {
        for (long i = 0; i < model->entity_count; i++) {
            InaEntity *entity = model->entities[i];
            if (entity->name &&
                !strcmp(ina_nsstring_utf8(entity->name), name))
                return entity;
        }
    }
    if (!create) return NULL;
    InaEntity *entity = entity_new(name);
    if (model && entity) {
        model_add_entity(model, entity);
        release_obj(entity); /* model holds the reference */
        return model->entities[model->entity_count - 1];
    }
    return entity;
}
static void *model_init(void *self, void *sel) {
    (void)sel;
    model_clear(self);
    return self;
}
static void *model_init_with_url(void *self, void *sel, void *url) {
    (void)sel;
    InaModel *model = self;
    model_clear(model);
    set_obj(&model->url, url);
    /* The .momd/.mom contents are not parsed in this subset; entities
       are created on demand by name (schemaless). */
    return self;
}
static void *model_class_merged(InaClass *cls, void *sel, void *bundles) {
    (void)cls; (void)sel; (void)bundles;
    return ina_alloc_object(&ina_def_NSManagedObjectModel.cls);
}
static void *model_entities(void *self, void *sel) {
    (void)sel;
    InaModel *model = self;
    return ina_nsarray_new(model->entities, model->entity_count);
}
static void model_set_entities(void *self, void *sel, void *entities) {
    (void)sel;
    InaModel *model = self;
    for (long i = 0; i < model->entity_count; i++)
        release_obj(model->entities[i]);
    free(model->entities);
    model->entities = NULL;
    model->entity_count = model->entity_cap = 0;
    unsigned long count = imp_ulong(entities, "count");
    for (unsigned long i = 0; i < count; i++) {
        void *entity = imp_at_index(entities, i);
        if (entity && ina_is_kind_of(entity,
                                     &ina_def_NSEntityDescription.cls))
            model_add_entity(model, entity);
    }
}
static void *model_entities_by_name(void *self, void *sel) {
    (void)sel;
    InaModel *model = self;
    void **keys = malloc((size_t)(model->entity_count ? model->entity_count
                                                      : 1) * sizeof(void *));
    void **vals = malloc((size_t)(model->entity_count ? model->entity_count
                                                      : 1) * sizeof(void *));
    for (long i = 0; i < model->entity_count; i++) {
        keys[i] = ((InaEntity *)model->entities[i])->name;
        vals[i] = model->entities[i];
    }
    void *dict = ina_nsdictionary_new(keys, vals, model->entity_count);
    free(keys);
    free(vals);
    return dict;
}
static void model_dealloc(void *self, void *sel) {
    (void)sel;
    model_clear(self);
}
static const InaHostMethod nsmodel_methods[] = {
    {"init", "@16@0:8", (void *)model_init},
    {"initWithContentsOfURL:", "@24@0:8@16", (void *)model_init_with_url},
    {"entities", "@16@0:8", (void *)model_entities},
    {"setEntities:", "v24@0:8@16", (void *)model_set_entities},
    {"entitiesByName", "@16@0:8", (void *)model_entities_by_name},
    {"dealloc", "v16@0:8", (void *)model_dealloc},
};
static const InaHostMethod nsmodel_class_methods[] = {
    {"mergedModelFromBundles:", "@24@0:8@16", (void *)model_class_merged},
};
InaHostClassDef ina_def_NSManagedObjectModel = {
    .methods = {sizeof(nsmodel_methods) / sizeof(nsmodel_methods[0]),
                nsmodel_methods},
    .class_methods = {sizeof(nsmodel_class_methods) /
                      sizeof(nsmodel_class_methods[0]),
                      nsmodel_class_methods},
    .name = "NSManagedObjectModel", .super_name = "NSObject",
    .instance_size = sizeof(InaModel),
};

/* ---------------- NSPersistentStore / Coordinator ---------------- */
static void store_clear(InaStore *store) {
    release_obj(store->type);
    store->type = NULL;
    release_obj(store->url);
    store->url = NULL;
    release_obj(store->configuration);
    store->configuration = NULL;
    backend_close(store->backend);
    store->backend = NULL;
}
static void *store_type(void *self, void *sel) {
    (void)sel;
    return ((InaStore *)self)->type;
}
static void *store_url(void *self, void *sel) {
    (void)sel;
    return ((InaStore *)self)->url;
}
static void *store_configuration(void *self, void *sel) {
    (void)sel;
    return ((InaStore *)self)->configuration;
}
static void *store_coordinator(void *self, void *sel) {
    (void)sel;
    return ((InaStore *)self)->coordinator;
}
static void *store_backend_name(void *self, void *sel) {
    (void)sel;
    return new_str(backend_name(((InaStore *)self)->backend));
}
static void store_dealloc(void *self, void *sel) {
    (void)sel;
    store_clear(self);
}
static const InaHostMethod nsstore_methods[] = {
    {"type", "@16@0:8", (void *)store_type},
    {"URL", "@16@0:8", (void *)store_url},
    {"configurationName", "@16@0:8", (void *)store_configuration},
    {"persistentStoreCoordinator", "@16@0:8", (void *)store_coordinator},
    {"ina_backendName", "@16@0:8", (void *)store_backend_name},
    {"dealloc", "v16@0:8", (void *)store_dealloc},
};
InaHostClassDef ina_def_NSPersistentStore = {
    .methods = {sizeof(nsstore_methods) / sizeof(nsstore_methods[0]),
                nsstore_methods},
    .class_methods = {0, NULL},
    .name = "NSPersistentStore", .super_name = "NSObject",
    .instance_size = sizeof(InaStore),
};

static void coordinator_clear(InaCoordinator *coordinator) {
    release_obj(coordinator->model);
    coordinator->model = NULL;
    for (long i = 0; i < coordinator->store_count; i++)
        release_obj(coordinator->stores[i]);
    free(coordinator->stores);
    coordinator->stores = NULL;
    coordinator->store_count = coordinator->store_cap = 0;
}
static void *coordinator_init_with_model(void *self, void *sel, void *model) {
    (void)sel;
    InaCoordinator *coordinator = self;
    coordinator_clear(coordinator);
    if (model) {
        set_obj(&coordinator->model, model);
    } else {
        coordinator->model =
            ina_alloc_object(&ina_def_NSManagedObjectModel.cls);
    }
    return self;
}
static void *coordinator_init(void *self, void *sel) {
    return coordinator_init_with_model(self, sel, NULL);
}
static void *coordinator_model(void *self, void *sel) {
    (void)sel;
    return ((InaCoordinator *)self)->model;
}
static void *coordinator_stores(void *self, void *sel) {
    (void)sel;
    InaCoordinator *coordinator = self;
    return ina_nsarray_new(coordinator->stores, coordinator->store_count);
}
static void *coordinator_add_store(void *self, void *sel, void *type,
                                   void *configuration, void *url,
                                   void *options, void **error) {
    (void)sel; (void)options;
    InaCoordinator *coordinator = self;
    const char *type_name = is_string_obj(type) ? ina_nsstring_utf8(type)
                                                : "SQLite";
    int want_sqlite;
    if (!strcmp(type_name, "SQLite")) want_sqlite = 1;
    else if (!strcmp(type_name, "InMemory")) want_sqlite = 0;
    else {
        char description[256];
        snprintf(description, sizeof(description),
                 "persistent store type \"%s\" is not implemented in this "
                 "subset (SQLite and InMemory only)", type_name);
        set_error(error, NSCocoaErrorDomain, 134060, description);
        return NULL;
    }
    char *path = NULL;
    void *store_url_obj = url;
    if (want_sqlite) {
        if (url) path = path_from_url_string(url_cstring(url));
        if (!path) {
            const char *env_path = getenv("INA_COREDATA_PATH");
            path = env_path && *env_path ? strdup(env_path)
                                         : coredata_default_path();
            char *file_url = malloc(strlen(path) + 8);
            sprintf(file_url, "file://%s", path);
            store_url_obj = make_url(file_url);
            free(file_url);
        }
    }
    char err[512] = {0};
    InaBackend *backend = backend_open(want_sqlite, path, err, sizeof(err));
    free(path);
    if (!backend) {
        set_error(error, NSCocoaErrorDomain, 134060, err);
        return NULL;
    }
    InaStore *store = ina_alloc_object(&ina_def_NSPersistentStore.cls);
    store->type = new_str(type_name);
    set_obj(&store->url, store_url_obj);
    store->configuration = copy_str_obj(configuration);
    store->coordinator = coordinator;
    store->backend = backend;
    if (coordinator->store_count == coordinator->store_cap) {
        coordinator->store_cap =
            coordinator->store_cap ? coordinator->store_cap * 2 : 4;
        coordinator->stores = realloc(
            coordinator->stores,
            (size_t)coordinator->store_cap * sizeof(void *));
    }
    coordinator->stores[coordinator->store_count++] = retain_obj(store);
    return store;
}
static void coordinator_dealloc(void *self, void *sel) {
    (void)sel;
    coordinator_clear(self);
}
static const InaHostMethod nscoordinator_methods[] = {
    {"init", "@16@0:8", (void *)coordinator_init},
    {"initWithManagedObjectModel:", "@24@0:8@16",
     (void *)coordinator_init_with_model},
    {"managedObjectModel", "@16@0:8", (void *)coordinator_model},
    {"persistentStores", "@16@0:8", (void *)coordinator_stores},
    {"addPersistentStoreWithType:configuration:URL:options:error:",
     "@56@0:8@16@24@32@40^@48", (void *)coordinator_add_store},
    {"dealloc", "v16@0:8", (void *)coordinator_dealloc},
};
InaHostClassDef ina_def_NSPersistentStoreCoordinator = {
    .methods = {sizeof(nscoordinator_methods) /
                sizeof(nscoordinator_methods[0]), nscoordinator_methods},
    .class_methods = {0, NULL},
    .name = "NSPersistentStoreCoordinator", .super_name = "NSObject",
    .instance_size = sizeof(InaCoordinator),
};

/* ---------------- NSManagedObjectID ---------------- */
static InaObjectID *object_id_new(InaEntity *entity, const char *oid,
                                  int temporary) {
    InaObjectID *object_id = ina_alloc_object(&ina_def_NSManagedObjectID.cls);
    if (!object_id) return NULL;
    set_obj(&object_id->entity, entity);
    object_id->oid = strdup(oid ? oid : "");
    object_id->temporary = temporary;
    return object_id;
}
static void *object_id_entity(void *self, void *sel) {
    (void)sel;
    return ((InaObjectID *)self)->entity;
}
static int object_id_is_temporary(void *self, void *sel) {
    (void)sel;
    return ((InaObjectID *)self)->temporary;
}
static void *object_id_uri(void *self, void *sel) {
    (void)sel;
    InaObjectID *object_id = self;
    const char *entity_name =
        object_id->entity && ((InaEntity *)object_id->entity)->name
            ? ina_nsstring_utf8(((InaEntity *)object_id->entity)->name)
            : "Entity";
    char *uri = malloc(strlen(entity_name) + strlen(object_id->oid) + 32);
    sprintf(uri, "x-coredata://ina/%s/%s", entity_name, object_id->oid);
    void *url = make_url(uri);
    free(uri);
    return url;
}
static void object_id_dealloc(void *self, void *sel) {
    (void)sel;
    InaObjectID *object_id = self;
    release_obj(object_id->entity);
    free(object_id->oid);
}
static const InaHostMethod nsobjectid_methods[] = {
    {"entity", "@16@0:8", (void *)object_id_entity},
    {"isTemporaryID", "B16@0:8", (void *)object_id_is_temporary},
    {"URIRepresentation", "@16@0:8", (void *)object_id_uri},
    {"dealloc", "v16@0:8", (void *)object_id_dealloc},
};
InaHostClassDef ina_def_NSManagedObjectID = {
    .methods = {sizeof(nsobjectid_methods) / sizeof(nsobjectid_methods[0]),
                nsobjectid_methods},
    .class_methods = {0, NULL},
    .name = "NSManagedObjectID", .super_name = "NSObject",
    .instance_size = sizeof(InaObjectID),
};

/* ---------------- NSManagedObject ---------------- */
static const char *entity_name_of(InaManagedObject *object) {
    InaEntity *entity = object ? object->entity : NULL;
    return entity && entity->name ? ina_nsstring_utf8(entity->name) : "";
}
static void managed_object_clear_values(InaManagedObject *object) {
    for (long i = 0; i < object->value_count; i++) {
        free(object->values[i].key);
        release_obj(object->values[i].value);
    }
    free(object->values);
    object->values = NULL;
    object->value_count = object->value_cap = 0;
    for (long i = 0; i < object->changed_count; i++)
        free(object->changed_keys[i]);
    free(object->changed_keys);
    object->changed_keys = NULL;
    object->changed_count = object->changed_cap = 0;
}
static long managed_object_value_index(InaManagedObject *object,
                                       const char *key) {
    for (long i = 0; i < object->value_count; i++)
        if (!strcmp(object->values[i].key, key)) return i;
    return -1;
}
static void managed_object_mark_changed(InaManagedObject *object,
                                        const char *key) {
    if (!object->inserted) object->updated = 1;
    for (long i = 0; i < object->changed_count; i++)
        if (!strcmp(object->changed_keys[i], key)) return;
    if (object->changed_count == object->changed_cap) {
        object->changed_cap = object->changed_cap ? object->changed_cap * 2 : 8;
        object->changed_keys = realloc(
            object->changed_keys,
            (size_t)object->changed_cap * sizeof(char *));
    }
    object->changed_keys[object->changed_count++] = strdup(key);
}
/* Takes ownership of value (already copied/retained by caller). */
static void managed_object_set_value_owned(InaManagedObject *object,
                                           const char *key, void *value,
                                           int track_change) {
    long index = managed_object_value_index(object, key);
    if (!value) {
        if (index >= 0) {
            free(object->values[index].key);
            release_obj(object->values[index].value);
            memmove(&object->values[index], &object->values[index + 1],
                    (size_t)(object->value_count - index - 1) *
                        sizeof(InaKV));
            object->value_count--;
        }
    } else if (index >= 0) {
        release_obj(object->values[index].value);
        object->values[index].value = value;
    } else {
        if (object->value_count == object->value_cap) {
            object->value_cap = object->value_cap ? object->value_cap * 2 : 8;
            object->values = realloc(object->values,
                                     (size_t)object->value_cap *
                                         sizeof(InaKV));
        }
        object->values[object->value_count].key = strdup(key);
        object->values[object->value_count].value = value;
        object->value_count++;
    }
    if (track_change) managed_object_mark_changed(object, key);
}
static InaManagedObject *managed_object_new(InaEntity *entity,
                                            InaContext *context) {
    InaClass *cls = &ina_def_NSManagedObject.cls;
    if (entity && entity->class_name) {
        const char *class_name = ina_nsstring_utf8(entity->class_name);
        if (strcmp(class_name, "NSManagedObject")) {
            InaClass *guest_cls = ina_class_named(class_name);
            if (guest_cls) cls = guest_cls;
        }
    }
    InaManagedObject *object = ina_alloc_object(cls);
    if (!object) return NULL;
    set_obj(&object->entity, entity);
    object->context = context;
    object->oid = new_oid();
    return object;
}
static void managed_object_set_oid(InaManagedObject *object, const char *oid) {
    free(object->oid);
    object->oid = strdup(oid ? oid : "");
    release_obj(object->object_id);
    object->object_id = NULL;
}
static void managed_object_load_attributes(InaManagedObject *object,
                                           const char *attributes_json) {
    managed_object_clear_values(object);
    JVal *root = json_parse(attributes_json ? attributes_json : "{}");
    if (!root || root->type != 5) {
        jval_free(root);
        return;
    }
    for (long i = 0; i < root->count; i++) {
        void *value = decode_value(root->items[i]);
        if (value)
            managed_object_set_value_owned(object, root->keys[i], value, 0);
    }
    jval_free(root);
    object->inserted = 0;
    object->updated = 0;
}
static char *managed_object_attributes_json(InaManagedObject *object) {
    StrBuf b = {0};
    sb_puts(&b, "{");
    for (long i = 0; i < object->value_count; i++) {
        if (i) sb_puts(&b, ",");
        sb_json_string(&b, object->values[i].key);
        sb_puts(&b, ":");
        if (!encode_value(&b, object->values[i].value, 0)) {
            free(b.data);
            return NULL;
        }
    }
    sb_puts(&b, "}");
    return b.data ? b.data : strdup("{}");
}
static void *managed_object_init(void *self, void *sel, void *entity,
                                 void *context) {
    (void)sel;
    InaManagedObject *object = self;
    set_obj(&object->entity, entity);
    object->context = context;
    if (!object->oid) object->oid = new_oid();
    if (context) {
        object->inserted = 1;
        context_register(context, object);
    }
    return self;
}
static void *managed_object_entity(void *self, void *sel) {
    (void)sel;
    return ((InaManagedObject *)self)->entity;
}
static void *managed_object_context(void *self, void *sel) {
    (void)sel;
    return ((InaManagedObject *)self)->context;
}
static void *managed_object_id(void *self, void *sel) {
    (void)sel;
    InaManagedObject *object = self;
    if (!object->object_id)
        object->object_id = object_id_new(object->entity, object->oid,
                                          object->inserted);
    return object->object_id;
}
static void *managed_object_value_for_key(void *self, void *sel, void *key) {
    (void)sel;
    InaManagedObject *object = self;
    if (!is_string_obj(key)) return NULL;
    const char *name = ina_nsstring_utf8(key);
    if (!strcmp(name, "entity")) return object->entity;
    if (!strcmp(name, "managedObjectContext")) return object->context;
    if (!strcmp(name, "objectID")) return managed_object_id(self, sel);
    long index = managed_object_value_index(object, name);
    return index >= 0 ? object->values[index].value : NULL;
}
static void managed_object_set_value(void *self, void *sel, void *value,
                                     void *key) {
    (void)sel;
    InaManagedObject *object = self;
    if (!is_string_obj(key)) return;
    const char *name = ina_nsstring_utf8(key);
    if (!value) {
        managed_object_set_value_owned(object, name, NULL, 1);
        return;
    }
    int supported = 1;
    void *copy = copy_value(value, &supported);
    if (!supported) {
        fprintf(stderr,
                "[ina] NSManagedObject setValue:forKey: unsupported value "
                "type for key \"%s\" (NSString/NSNumber/NSNull/NSData/"
                "NSURL/NSArray/NSDictionary only); value ignored\n", name);
        return;
    }
    managed_object_set_value_owned(object, name, copy, 1);
}
static int managed_object_is_inserted(void *self, void *sel) {
    (void)sel;
    return ((InaManagedObject *)self)->inserted;
}
static int managed_object_is_updated(void *self, void *sel) {
    (void)sel;
    return ((InaManagedObject *)self)->updated;
}
static int managed_object_is_deleted(void *self, void *sel) {
    (void)sel;
    return ((InaManagedObject *)self)->deleted;
}
static void *managed_object_changed_values(void *self, void *sel) {
    (void)sel;
    InaManagedObject *object = self;
    void **keys = malloc((size_t)(object->changed_count
                                      ? object->changed_count : 1) *
                         sizeof(void *));
    void **vals = malloc((size_t)(object->changed_count
                                      ? object->changed_count : 1) *
                         sizeof(void *));
    long n = 0;
    for (long i = 0; i < object->changed_count; i++) {
        long index = managed_object_value_index(object,
                                               object->changed_keys[i]);
        keys[n] = new_str(object->changed_keys[i]);
        if (index >= 0) {
            vals[n] = object->values[index].value;
        } else {
            InaClass *null_cls = ina_class_named("NSNull");
            vals[n] = null_cls ? msg0(null_cls, "null") : new_str("");
        }
        n++;
    }
    void *dict = ina_nsdictionary_new(keys, vals, n);
    for (long i = 0; i < n; i++) release_obj(keys[i]);
    free(keys);
    free(vals);
    return dict;
}
static void managed_object_dealloc(void *self, void *sel) {
    (void)sel;
    InaManagedObject *object = self;
    managed_object_clear_values(object);
    release_obj(object->entity);
    release_obj(object->object_id);
    free(object->oid);
}
static const InaHostMethod nsmanagedobject_methods[] = {
    {"initWithEntity:insertIntoManagedObjectContext:", "@32@0:8@16@24",
     (void *)managed_object_init},
    {"entity", "@16@0:8", (void *)managed_object_entity},
    {"managedObjectContext", "@16@0:8", (void *)managed_object_context},
    {"objectID", "@16@0:8", (void *)managed_object_id},
    {"valueForKey:", "@24@0:8@16", (void *)managed_object_value_for_key},
    {"setValue:forKey:", "v32@0:8@16@24", (void *)managed_object_set_value},
    {"primitiveValueForKey:", "@24@0:8@16",
     (void *)managed_object_value_for_key},
    {"setPrimitiveValue:forKey:", "v32@0:8@16@24",
     (void *)managed_object_set_value},
    {"isInserted", "B16@0:8", (void *)managed_object_is_inserted},
    {"isUpdated", "B16@0:8", (void *)managed_object_is_updated},
    {"isDeleted", "B16@0:8", (void *)managed_object_is_deleted},
    {"changedValues", "@16@0:8", (void *)managed_object_changed_values},
    {"dealloc", "v16@0:8", (void *)managed_object_dealloc},
};
InaHostClassDef ina_def_NSManagedObject = {
    .methods = {sizeof(nsmanagedobject_methods) /
                sizeof(nsmanagedobject_methods[0]), nsmanagedobject_methods},
    .class_methods = {0, NULL},
    .name = "NSManagedObject", .super_name = "NSObject",
    .instance_size = sizeof(InaManagedObject),
};

/* ---------------- NSFetchRequest ---------------- */
static void fetch_request_clear(InaFetchRequest *request) {
    release_obj(request->entity_name);
    request->entity_name = NULL;
    release_obj(request->entity);
    request->entity = NULL;
    release_obj(request->predicate);
    request->predicate = NULL;
    release_obj(request->sort_descriptors);
    request->sort_descriptors = NULL;
}
static void *fetch_request_init_with_name(void *self, void *sel, void *name) {
    (void)sel;
    InaFetchRequest *request = self;
    fetch_request_clear(request);
    request->entity_name = copy_str_obj(name);
    request->fetch_limit = 0;
    request->fetch_offset = 0;
    request->fetch_batch_size = 0;
    request->result_type = 0;
    request->returns_faults = 1;
    return self;
}
static void *fetch_request_class_with_name(InaClass *cls, void *sel,
                                           void *name) {
    (void)cls; (void)sel;
    InaFetchRequest *request = ina_alloc_object(&ina_def_NSFetchRequest.cls);
    if (request) fetch_request_init_with_name(request, sel, name);
    return request;
}
static void *fetch_request_entity_name(void *self, void *sel) {
    (void)sel;
    InaFetchRequest *request = self;
    if (request->entity_name) return request->entity_name;
    InaEntity *entity = request->entity;
    return entity ? entity->name : NULL;
}
static void fetch_request_set_entity_name(void *self, void *sel, void *name) {
    (void)sel;
    InaFetchRequest *request = self;
    void *copy = copy_str_obj(name);
    set_obj(&request->entity_name, copy);
    release_obj(copy);
}
static void *fetch_request_entity(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->entity;
}
static void fetch_request_set_entity(void *self, void *sel, void *entity) {
    (void)sel;
    InaFetchRequest *request = self;
    set_obj(&request->entity, entity);
    if (entity) {
        void *copy = copy_str_obj(((InaEntity *)entity)->name);
        set_obj(&request->entity_name, copy);
        release_obj(copy);
    }
}
static void *fetch_request_predicate(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->predicate;
}
static void fetch_request_set_predicate(void *self, void *sel,
                                        void *predicate) {
    (void)sel;
    set_obj(&((InaFetchRequest *)self)->predicate, predicate);
}
static void *fetch_request_sort_descriptors(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->sort_descriptors;
}
static void fetch_request_set_sort_descriptors(void *self, void *sel,
                                               void *descriptors) {
    (void)sel;
    set_obj(&((InaFetchRequest *)self)->sort_descriptors, descriptors);
}
static unsigned long fetch_request_limit(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->fetch_limit;
}
static void fetch_request_set_limit(void *self, void *sel,
                                    unsigned long limit) {
    (void)sel;
    ((InaFetchRequest *)self)->fetch_limit = limit;
}
static unsigned long fetch_request_offset(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->fetch_offset;
}
static void fetch_request_set_offset(void *self, void *sel,
                                     unsigned long offset) {
    (void)sel;
    ((InaFetchRequest *)self)->fetch_offset = offset;
}
static unsigned long fetch_request_batch_size(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->fetch_batch_size;
}
static void fetch_request_set_batch_size(void *self, void *sel,
                                         unsigned long size) {
    (void)sel;
    ((InaFetchRequest *)self)->fetch_batch_size = size;
}
static long fetch_request_result_type(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->result_type;
}
static void fetch_request_set_result_type(void *self, void *sel, long type) {
    (void)sel;
    ((InaFetchRequest *)self)->result_type = type;
}
static int fetch_request_returns_faults(void *self, void *sel) {
    (void)sel;
    return ((InaFetchRequest *)self)->returns_faults;
}
static void fetch_request_set_returns_faults(void *self, void *sel,
                                             int flag) {
    (void)sel;
    ((InaFetchRequest *)self)->returns_faults = flag;
}
static void fetch_request_dealloc(void *self, void *sel) {
    (void)sel;
    fetch_request_clear(self);
}
static const InaHostMethod nsfetchrequest_methods[] = {
    {"initWithEntityName:", "@24@0:8@16",
     (void *)fetch_request_init_with_name},
    {"entityName", "@16@0:8", (void *)fetch_request_entity_name},
    {"setEntityName:", "v24@0:8@16", (void *)fetch_request_set_entity_name},
    {"entity", "@16@0:8", (void *)fetch_request_entity},
    {"setEntity:", "v24@0:8@16", (void *)fetch_request_set_entity},
    {"predicate", "@16@0:8", (void *)fetch_request_predicate},
    {"setPredicate:", "v24@0:8@16", (void *)fetch_request_set_predicate},
    {"sortDescriptors", "@16@0:8", (void *)fetch_request_sort_descriptors},
    {"setSortDescriptors:", "v24@0:8@16",
     (void *)fetch_request_set_sort_descriptors},
    {"fetchLimit", "Q16@0:8", (void *)fetch_request_limit},
    {"setFetchLimit:", "v24@0:8Q16", (void *)fetch_request_set_limit},
    {"fetchOffset", "Q16@0:8", (void *)fetch_request_offset},
    {"setFetchOffset:", "v24@0:8Q16", (void *)fetch_request_set_offset},
    {"fetchBatchSize", "Q16@0:8", (void *)fetch_request_batch_size},
    {"setFetchBatchSize:", "v24@0:8Q16",
     (void *)fetch_request_set_batch_size},
    {"resultType", "q16@0:8", (void *)fetch_request_result_type},
    {"setResultType:", "v24@0:8q16", (void *)fetch_request_set_result_type},
    {"returnsObjectsAsFaults", "B16@0:8",
     (void *)fetch_request_returns_faults},
    {"setReturnsObjectsAsFaults:", "v24@0:8B16",
     (void *)fetch_request_set_returns_faults},
    {"dealloc", "v16@0:8", (void *)fetch_request_dealloc},
};
static const InaHostMethod nsfetchrequest_class_methods[] = {
    {"fetchRequestWithEntityName:", "@24@0:8@16",
     (void *)fetch_request_class_with_name},
};
InaHostClassDef ina_def_NSFetchRequest = {
    .methods = {sizeof(nsfetchrequest_methods) /
                sizeof(nsfetchrequest_methods[0]), nsfetchrequest_methods},
    .class_methods = {sizeof(nsfetchrequest_class_methods) /
                      sizeof(nsfetchrequest_class_methods[0]),
                      nsfetchrequest_class_methods},
    .name = "NSFetchRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaFetchRequest),
};

/* ---------------- NSManagedObjectContext ---------------- */
static InaEntity *context_entity_named(InaContext *context, const char *name,
                                       int create) {
    InaCoordinator *coordinator = context ? context->coordinator : NULL;
    InaModel *model = coordinator ? coordinator->model : NULL;
    return model_entity_named(model, name, create);
}
static void context_register(InaContext *context, InaManagedObject *object) {
    if (!context || !object) return;
    for (long i = 0; i < context->object_count; i++)
        if (context->objects[i] == object) return;
    if (context->object_count == context->object_cap) {
        context->object_cap = context->object_cap ? context->object_cap * 2 : 16;
        context->objects = realloc(context->objects,
                                   (size_t)context->object_cap *
                                       sizeof(void *));
    }
    context->objects[context->object_count++] = retain_obj(object);
    object->context = context;
}
static void context_unregister(InaContext *context,
                               InaManagedObject *object) {
    if (!context || !object) return;
    long kept = 0;
    for (long i = 0; i < context->object_count; i++) {
        if (context->objects[i] == object)
            release_obj(context->objects[i]);
        else
            context->objects[kept++] = context->objects[i];
    }
    context->object_count = kept;
    if (object->context == context) object->context = NULL;
}
static InaManagedObject *context_object_with_oid(InaContext *context,
                                                 const char *entity_name,
                                                 const char *oid) {
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        if (object->oid && !strcmp(object->oid, oid) &&
            !strcmp(entity_name_of(object), entity_name))
            return object;
    }
    return NULL;
}
static void context_clear(InaContext *context) {
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        if (object->context == context) object->context = NULL;
        release_obj(object);
    }
    free(context->objects);
    context->objects = NULL;
    context->object_count = context->object_cap = 0;
    release_obj(context->coordinator);
    context->coordinator = NULL;
    release_obj(context->name);
    context->name = NULL;
}
static void *context_init_with_concurrency(void *self, void *sel,
                                           long concurrency) {
    (void)sel;
    InaContext *context = self;
    context_clear(context);
    context->concurrency = concurrency;
    return self;
}
static void *context_init(void *self, void *sel) {
    return context_init_with_concurrency(self, sel, 0);
}
static long context_concurrency(void *self, void *sel) {
    (void)sel;
    return ((InaContext *)self)->concurrency;
}
static void *context_coordinator(void *self, void *sel) {
    (void)sel;
    return ((InaContext *)self)->coordinator;
}
static void context_set_coordinator(void *self, void *sel, void *coordinator) {
    (void)sel;
    set_obj(&((InaContext *)self)->coordinator, coordinator);
}
static void *context_name(void *self, void *sel) {
    (void)sel;
    return ((InaContext *)self)->name;
}
static void context_set_name(void *self, void *sel, void *name) {
    (void)sel;
    InaContext *context = self;
    void *copy = copy_str_obj(name);
    set_obj(&context->name, copy);
    release_obj(copy);
}
static int context_auto_merge(void *self, void *sel) {
    (void)sel;
    return ((InaContext *)self)->auto_merge;
}
static void context_set_auto_merge(void *self, void *sel, int flag) {
    (void)sel;
    ((InaContext *)self)->auto_merge = flag;
}
static void context_insert_object(void *self, void *sel, void *object_obj) {
    (void)sel;
    InaContext *context = self;
    InaManagedObject *object = object_obj;
    if (!object) return;
    if (!object->entity) {
        fprintf(stderr, "[ina] NSManagedObjectContext insertObject: "
                        "object has no entity; ignored\n");
        return;
    }
    if (!object->oid) object->oid = new_oid();
    object->inserted = 1;
    object->deleted = 0;
    context_register(context, object);
}
static void context_delete_object(void *self, void *sel, void *object_obj) {
    (void)sel;
    InaContext *context = self;
    InaManagedObject *object = object_obj;
    if (!object) return;
    context_register(context, object);
    object->deleted = 1;
}
static void *context_objects_set(InaContext *context, int which) {
    /* which: 0 registered 1 inserted 2 updated 3 deleted */
    InaSet *set = ina_alloc_object(&ina_def_NSSet.cls);
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        int include = which == 0 ||
                      (which == 1 && object->inserted && !object->deleted) ||
                      (which == 2 && object->updated && !object->inserted &&
                       !object->deleted) ||
                      (which == 3 && object->deleted);
        if (include) set_add(set, object);
    }
    return set;
}
static void *context_registered(void *self, void *sel) {
    (void)sel;
    return context_objects_set(self, 0);
}
static void *context_inserted(void *self, void *sel) {
    (void)sel;
    return context_objects_set(self, 1);
}
static void *context_updated(void *self, void *sel) {
    (void)sel;
    return context_objects_set(self, 2);
}
static void *context_deleted(void *self, void *sel) {
    (void)sel;
    return context_objects_set(self, 3);
}
static int context_has_changes(void *self, void *sel) {
    (void)sel;
    InaContext *context = self;
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        if (object->inserted || object->updated || object->deleted)
            return 1;
    }
    return 0;
}
static InaStore *context_first_store(InaContext *context) {
    InaCoordinator *coordinator = context->coordinator;
    if (!coordinator || coordinator->store_count == 0) return NULL;
    return coordinator->stores[0];
}
static int context_save(void *self, void *sel, void **error) {
    (void)sel;
    InaContext *context = self;
    if (!context_has_changes(self, sel)) return 1;
    InaStore *store = context_first_store(context);
    if (!store || !store->backend) {
        set_error(error, NSCocoaErrorDomain, 134060,
                  "cannot save: no persistent store has been added to the "
                  "coordinator");
        return 0;
    }
    InaBackend *backend = store->backend;
    char err[512] = {0};
    pthread_mutex_lock(&backend->mutex);
    int ok = backend_begin(backend, err, sizeof(err));
    /* Snapshot the object list: unregistering deleted objects below
       mutates it. */
    long count = context->object_count;
    void **snapshot = malloc((size_t)(count ? count : 1) * sizeof(void *));
    for (long i = 0; i < count; i++)
        snapshot[i] = retain_obj(context->objects[i]);
    for (long i = 0; ok && i < count; i++) {
        InaManagedObject *object = snapshot[i];
        if (object->deleted) {
            if (!object->inserted)
                ok = backend_delete(backend, entity_name_of(object),
                                    object->oid, err, sizeof(err));
        } else if (object->inserted || object->updated) {
            char *attributes = managed_object_attributes_json(object);
            if (!attributes) {
                snprintf(err, sizeof(err),
                         "unsupported attribute value on entity \"%s\"",
                         entity_name_of(object));
                ok = 0;
                break;
            }
            ok = backend_put(backend, entity_name_of(object), object->oid,
                             attributes, err, sizeof(err));
            free(attributes);
        }
    }
    if (ok) ok = backend_commit(backend, err, sizeof(err));
    else backend_rollback(backend);
    pthread_mutex_unlock(&backend->mutex);
    if (!ok) {
        for (long i = 0; i < count; i++) release_obj(snapshot[i]);
        free(snapshot);
        set_error(error, NSCocoaErrorDomain, 134060,
                  err[0] ? err : "persistent store save failed");
        return 0;
    }
    for (long i = 0; i < count; i++) {
        InaManagedObject *object = snapshot[i];
        if (object->deleted) {
            context_unregister(context, object);
        } else {
            object->inserted = 0;
            object->updated = 0;
            for (long k = 0; k < object->changed_count; k++)
                free(object->changed_keys[k]);
            free(object->changed_keys);
            object->changed_keys = NULL;
            object->changed_count = object->changed_cap = 0;
            if (object->object_id)
                ((InaObjectID *)object->object_id)->temporary = 0;
        }
        release_obj(snapshot[i]);
    }
    free(snapshot);
    return 1;
}
static void context_rollback(void *self, void *sel) {
    (void)sel;
    InaContext *context = self;
    long count = context->object_count;
    void **snapshot = malloc((size_t)(count ? count : 1) * sizeof(void *));
    for (long i = 0; i < count; i++)
        snapshot[i] = retain_obj(context->objects[i]);
    InaStore *store = context_first_store(context);
    for (long i = 0; i < count; i++) {
        InaManagedObject *object = snapshot[i];
        if (object->inserted) {
            context_unregister(context, object);
        } else {
            object->deleted = 0;
            if (object->updated && store && store->backend) {
                /* reload persisted attributes when a record exists */
                InaRecord *records = NULL;
                long record_count = 0;
                char err[256];
                pthread_mutex_lock(&store->backend->mutex);
                int fetched = backend_fetch(store->backend,
                                            entity_name_of(object),
                                            &records, &record_count,
                                            err, sizeof(err));
                pthread_mutex_unlock(&store->backend->mutex);
                if (fetched) {
                    for (long r = 0; r < record_count; r++) {
                        if (!strcmp(records[r].oid, object->oid)) {
                            managed_object_load_attributes(
                                object, records[r].attributes);
                            break;
                        }
                    }
                }
                records_free(records, record_count);
            }
            object->updated = 0;
        }
        release_obj(snapshot[i]);
    }
    free(snapshot);
}
static void context_reset(void *self, void *sel) {
    (void)sel;
    InaContext *context = self;
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        if (object->context == context) object->context = NULL;
        release_obj(object);
    }
    free(context->objects);
    context->objects = NULL;
    context->object_count = context->object_cap = 0;
}
/* Materialize (or reuse the registered instance for) one record. */
static InaManagedObject *context_materialize(InaContext *context,
                                             const char *entity_name,
                                             const char *oid,
                                             const char *attributes) {
    InaManagedObject *existing =
        context_object_with_oid(context, entity_name, oid);
    if (existing) {
        /* Uniquing: keep unsaved local changes, refresh clean objects. */
        if (!existing->inserted && !existing->updated && !existing->deleted)
            managed_object_load_attributes(existing, attributes);
        return existing;
    }
    InaEntity *entity = context_entity_named(context, entity_name, 1);
    InaManagedObject *object = managed_object_new(entity, context);
    if (!object) return NULL;
    managed_object_set_oid(object, oid);
    managed_object_load_attributes(object, attributes);
    context_register(context, object);
    release_obj(object); /* context holds the reference */
    return context_object_with_oid(context, entity_name, oid);
}
typedef struct {
    InaManagedObject **items;
    long count, cap;
} ObjectList;
static void object_list_push(ObjectList *list, InaManagedObject *object) {
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 16;
        list->items = realloc(list->items,
                              (size_t)list->cap * sizeof(void *));
    }
    list->items[list->count++] = retain_obj(object);
}
static int object_list_contains_oid(ObjectList *list, const char *oid) {
    for (long i = 0; i < list->count; i++)
        if (list->items[i]->oid && !strcmp(list->items[i]->oid, oid))
            return 1;
    return 0;
}
static void object_list_free(ObjectList *list) {
    for (long i = 0; i < list->count; i++) release_obj(list->items[i]);
    free(list->items);
    memset(list, 0, sizeof(*list));
}
static void sort_objects(ObjectList *list, void *descriptors) {
    unsigned long descriptor_count = imp_ulong(descriptors, "count");
    if (!descriptor_count || list->count < 2) return;
    /* insertion sort: fetch sizes in this subset are small, and it is
       stable for equal keys */
    for (long i = 1; i < list->count; i++) {
        InaManagedObject *pivot = list->items[i];
        long j = i - 1;
        while (j >= 0) {
            int cmp = 0;
            for (unsigned long d = 0; d < descriptor_count && cmp == 0;
                 d++) {
                InaSortDescriptor *descriptor =
                    imp_at_index(descriptors, d);
                if (!descriptor || !descriptor->key) continue;
                const char *key = ina_nsstring_utf8(descriptor->key);
                cmp = compare_values(
                    value_for_key_path(list->items[j], key),
                    value_for_key_path(pivot, key));
                if (cmp == -2) cmp = 0;
                if (!descriptor->ascending) cmp = -cmp;
            }
            if (cmp <= 0) break;
            list->items[j + 1] = list->items[j];
            j--;
        }
        list->items[j + 1] = pivot;
    }
}
static void *context_fetch(void *self, void *sel, void *request_obj,
                           void **error) {
    (void)sel;
    InaContext *context = self;
    InaFetchRequest *request = request_obj;
    if (!request) {
        set_error(error, NSCocoaErrorDomain, 134060, "nil fetch request");
        return NULL;
    }
    void *entity_name_obj = fetch_request_entity_name(request, sel);
    const char *entity_name = is_string_obj(entity_name_obj)
                                  ? ina_nsstring_utf8(entity_name_obj)
                                  : NULL;
    if (!entity_name || !*entity_name) {
        set_error(error, NSCocoaErrorDomain, 134060,
                  "fetch request has no entity name");
        return NULL;
    }
    InaCoordinator *coordinator = context->coordinator;
    if (!coordinator || coordinator->store_count == 0) {
        set_error(error, NSCocoaErrorDomain, 134060,
                  "cannot fetch: no persistent store has been added to "
                  "the coordinator");
        return NULL;
    }
    ObjectList results = {0};
    char err[512] = {0};
    for (long s = 0; s < coordinator->store_count; s++) {
        InaStore *store = coordinator->stores[s];
        if (!store->backend) continue;
        InaRecord *records = NULL;
        long record_count = 0;
        pthread_mutex_lock(&store->backend->mutex);
        int fetched = backend_fetch(store->backend, entity_name, &records,
                                    &record_count, err, sizeof(err));
        pthread_mutex_unlock(&store->backend->mutex);
        if (!fetched) {
            records_free(records, record_count);
            object_list_free(&results);
            set_error(error, NSCocoaErrorDomain, 134060,
                      err[0] ? err : "persistent store fetch failed");
            return NULL;
        }
        for (long i = 0; i < record_count; i++) {
            if (object_list_contains_oid(&results, records[i].oid))
                continue;
            InaManagedObject *object = context_materialize(
                context, entity_name, records[i].oid, records[i].attributes);
            if (object && !object->deleted)
                object_list_push(&results, object);
        }
        records_free(records, record_count);
    }
    /* Unsaved inserted objects of this entity are fetch-visible. */
    for (long i = 0; i < context->object_count; i++) {
        InaManagedObject *object = context->objects[i];
        if (object->inserted && !object->deleted &&
            !strcmp(entity_name_of(object), entity_name) &&
            !object_list_contains_oid(&results, object->oid))
            object_list_push(&results, object);
    }
    /* Predicate, sort, offset/limit in memory (documented subset). */
    if (request->predicate) {
        ObjectList filtered = {0};
        for (long i = 0; i < results.count; i++) {
            if (predicate_evaluate(request->predicate, results.items[i]))
                object_list_push(&filtered, results.items[i]);
        }
        object_list_free(&results);
        results = filtered;
    }
    sort_objects(&results, request->sort_descriptors);
    long start = (long)request->fetch_offset;
    if (start > results.count) start = results.count;
    long available = results.count - start;
    long take = available;
    if (request->fetch_limit && (long)request->fetch_limit < take)
        take = (long)request->fetch_limit;
    void *array;
    if (request->result_type == 1) { /* NSManagedObjectIDResultType */
        void **ids = malloc((size_t)(take ? take : 1) * sizeof(void *));
        for (long i = 0; i < take; i++)
            ids[i] = managed_object_id(results.items[start + i], sel);
        array = ina_nsarray_new(ids, take);
        free(ids);
    } else if (request->result_type == 2) { /* NSDictionaryResultType */
        void **dicts = malloc((size_t)(take ? take : 1) * sizeof(void *));
        for (long i = 0; i < take; i++) {
            InaManagedObject *object = results.items[start + i];
            void **keys = malloc((size_t)(object->value_count
                                              ? object->value_count : 1) *
                                 sizeof(void *));
            void **vals = malloc((size_t)(object->value_count
                                              ? object->value_count : 1) *
                                 sizeof(void *));
            for (long k = 0; k < object->value_count; k++) {
                keys[k] = new_str(object->values[k].key);
                vals[k] = object->values[k].value;
            }
            dicts[i] = ina_nsdictionary_new(keys, vals, object->value_count);
            for (long k = 0; k < object->value_count; k++)
                release_obj(keys[k]);
            free(keys);
            free(vals);
        }
        array = ina_nsarray_new(dicts, take);
        for (long i = 0; i < take; i++) release_obj(dicts[i]);
        free(dicts);
    } else {
        array = ina_nsarray_new((void **)(results.items + start), take);
    }
    object_list_free(&results);
    return array;
}
static unsigned long context_count_for_fetch(void *self, void *sel,
                                             void *request, void **error) {
    void *results = context_fetch(self, sel, request, error);
    if (!results) return (unsigned long)-1;
    unsigned long count = imp_ulong(results, "count");
    release_obj(results);
    return count;
}
static void *context_object_with_id(void *self, void *sel, void *object_id) {
    (void)sel;
    InaContext *context = self;
    InaObjectID *oid_obj = object_id;
    if (!oid_obj || !oid_obj->oid) return NULL;
    const char *entity_name =
        oid_obj->entity && ((InaEntity *)oid_obj->entity)->name
            ? ina_nsstring_utf8(((InaEntity *)oid_obj->entity)->name)
            : "";
    InaManagedObject *existing =
        context_object_with_oid(context, entity_name, oid_obj->oid);
    if (existing) return existing;
    /* Fault-free subset: materialize from the store when present. */
    InaCoordinator *coordinator = context->coordinator;
    if (!coordinator) return NULL;
    for (long s = 0; s < coordinator->store_count; s++) {
        InaStore *store = coordinator->stores[s];
        if (!store->backend) continue;
        InaRecord *records = NULL;
        long record_count = 0;
        char err[256];
        pthread_mutex_lock(&store->backend->mutex);
        int fetched = backend_fetch(store->backend, entity_name, &records,
                                    &record_count, err, sizeof(err));
        pthread_mutex_unlock(&store->backend->mutex);
        InaManagedObject *found = NULL;
        if (fetched) {
            for (long i = 0; i < record_count && !found; i++) {
                if (!strcmp(records[i].oid, oid_obj->oid))
                    found = context_materialize(context, entity_name,
                                                records[i].oid,
                                                records[i].attributes);
            }
        }
        records_free(records, record_count);
        if (found) return found;
    }
    return NULL;
}
static void *context_existing_object_with_id(void *self, void *sel,
                                             void *object_id, void **error) {
    void *object = context_object_with_id(self, sel, object_id);
    if (!object)
        set_error(error, NSCocoaErrorDomain, 133000,
                  "object with the given ID does not exist in the store");
    return object;
}
/* blocks (same ABI/pattern as src/network.c) */
struct InaBlockDescriptor {
    unsigned long reserved;
    unsigned long size;
    void (*copy)(void *dst, const void *src);
    void (*dispose)(const void *);
    const char *signature;
};
struct InaBlock {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct InaBlockDescriptor *descriptor;
};
#define INA_BLOCK_HAS_COPY_DISPOSE (1 << 25)
#define INA_BLOCK_IS_GLOBAL (1 << 28)
extern char _NSConcreteMallocBlock[32];
static void *dw_block_copy(const void *src) {
    if (!src) return NULL;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return (void *)src;
    unsigned long size = b->descriptor ? b->descriptor->size : sizeof(*b);
    if (size < sizeof(*b)) size = sizeof(*b);
    struct InaBlock *copy = malloc(size);
    if (!copy) return NULL;
    memcpy(copy, src, size);
    copy->isa = _NSConcreteMallocBlock;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->copy)
        b->descriptor->copy(copy, src);
    return copy;
}
static void dw_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
static void invoke_void_block(void *block) {
    if (!block) return;
    void *copy = dw_block_copy(block);
    struct InaBlock *b = copy;
    ((void (*)(void *))b->invoke)(b);
    dw_block_release(copy);
}
static void invoke_two_arg_block(void *block, void *first, void *second) {
    if (!block) return;
    void *copy = dw_block_copy(block);
    struct InaBlock *b = copy;
    ((void (*)(void *, void *, void *))b->invoke)(b, first, second);
    dw_block_release(copy);
}
static void context_perform_block(void *self, void *sel, void *block) {
    (void)self; (void)sel;
    /* No queues in this subset: run synchronously (documented). */
    invoke_void_block(block);
}
static void context_dealloc(void *self, void *sel) {
    (void)sel;
    context_clear(self);
}
static const InaHostMethod nscontext_methods[] = {
    {"init", "@16@0:8", (void *)context_init},
    {"initWithConcurrencyType:", "@24@0:8q16",
     (void *)context_init_with_concurrency},
    {"concurrencyType", "q16@0:8", (void *)context_concurrency},
    {"persistentStoreCoordinator", "@16@0:8", (void *)context_coordinator},
    {"setPersistentStoreCoordinator:", "v24@0:8@16",
     (void *)context_set_coordinator},
    {"name", "@16@0:8", (void *)context_name},
    {"setName:", "v24@0:8@16", (void *)context_set_name},
    {"automaticallyMergesChangesFromParent", "B16@0:8",
     (void *)context_auto_merge},
    {"setAutomaticallyMergesChangesFromParent:", "v24@0:8B16",
     (void *)context_set_auto_merge},
    {"insertObject:", "v24@0:8@16", (void *)context_insert_object},
    {"deleteObject:", "v24@0:8@16", (void *)context_delete_object},
    {"registeredObjects", "@16@0:8", (void *)context_registered},
    {"insertedObjects", "@16@0:8", (void *)context_inserted},
    {"updatedObjects", "@16@0:8", (void *)context_updated},
    {"deletedObjects", "@16@0:8", (void *)context_deleted},
    {"hasChanges", "B16@0:8", (void *)context_has_changes},
    {"save:", "B24@0:8^@16", (void *)context_save},
    {"rollback", "v16@0:8", (void *)context_rollback},
    {"reset", "v16@0:8", (void *)context_reset},
    {"executeFetchRequest:error:", "@32@0:8@16^@24",
     (void *)context_fetch},
    {"fetchRequest:error:", "@32@0:8@16^@24", (void *)context_fetch},
    {"countForFetchRequest:error:", "Q32@0:8@16^@24",
     (void *)context_count_for_fetch},
    {"objectWithID:", "@24@0:8@16", (void *)context_object_with_id},
    {"existingObjectWithID:error:", "@32@0:8@16^@24",
     (void *)context_existing_object_with_id},
    {"performBlock:", "v24@0:8@?16", (void *)context_perform_block},
    {"performBlockAndWait:", "v24@0:8@?16", (void *)context_perform_block},
    {"mergePolicy", "@16@0:8", (void *)context_name},
    {"setMergePolicy:", "v24@0:8@16", (void *)context_set_name},
    {"dealloc", "v16@0:8", (void *)context_dealloc},
};
InaHostClassDef ina_def_NSManagedObjectContext = {
    .methods = {sizeof(nscontext_methods) / sizeof(nscontext_methods[0]),
                nscontext_methods},
    .class_methods = {0, NULL},
    .name = "NSManagedObjectContext", .super_name = "NSObject",
    .instance_size = sizeof(InaContext),
};

/* ---------------- NSPersistentContainer ---------------- */
static void container_clear(InaContainer *container) {
    release_obj(container->name);
    container->name = NULL;
    release_obj(container->model);
    container->model = NULL;
    release_obj(container->coordinator);
    container->coordinator = NULL;
    release_obj(container->view_context);
    container->view_context = NULL;
}
static void *container_init_with_name_model(void *self, void *sel, void *name,
                                            void *model) {
    (void)sel;
    InaContainer *container = self;
    container_clear(container);
    container->name = copy_str_obj(name);
    if (!container->name) container->name = new_str("Default");
    if (model) {
        set_obj(&container->model, model);
    } else {
        container->model =
            ina_alloc_object(&ina_def_NSManagedObjectModel.cls);
    }
    InaCoordinator *coordinator =
        ina_alloc_object(&ina_def_NSPersistentStoreCoordinator.cls);
    coordinator_init_with_model(coordinator, sel, container->model);
    container->coordinator = coordinator;
    return self;
}
static void *container_init_with_name(void *self, void *sel, void *name) {
    return container_init_with_name_model(self, sel, name, NULL);
}
static void *container_name(void *self, void *sel) {
    (void)sel;
    return ((InaContainer *)self)->name;
}
static void *container_model(void *self, void *sel) {
    (void)sel;
    return ((InaContainer *)self)->model;
}
static void *container_coordinator(void *self, void *sel) {
    (void)sel;
    return ((InaContainer *)self)->coordinator;
}
static InaContext *container_new_context(InaContainer *container,
                                         long concurrency) {
    InaContext *context =
        ina_alloc_object(&ina_def_NSManagedObjectContext.cls);
    if (!context) return NULL;
    context->concurrency = concurrency;
    set_obj(&context->coordinator, container->coordinator);
    return context;
}
static void *container_view_context(void *self, void *sel) {
    (void)sel;
    InaContainer *container = self;
    if (!container->view_context)
        container->view_context = container_new_context(container, 2);
    return container->view_context;
}
static void *container_new_background_context(void *self, void *sel) {
    (void)sel;
    return container_new_context(self, 1);
}
static void container_load_stores(void *self, void *sel, void *handler) {
    (void)sel;
    InaContainer *container = self;
    InaCoordinator *coordinator = container->coordinator;
    if (coordinator->store_count == 0) {
        const char *dir = coredata_default_dir();
        const char *name = container->name
                               ? ina_nsstring_utf8(container->name)
                               : "Default";
        if (!name || !*name) name = "Default";
        char *path = malloc(strlen(dir) + strlen(name) + 16);
        sprintf(path, "%s/%s.sqlite", dir, name);
        char *file_url = malloc(strlen(path) + 8);
        sprintf(file_url, "file://%s", path);
        void *url = make_url(file_url);
        free(file_url);
        free(path);
        void *error = NULL;
        void *store = coordinator_add_store(coordinator, sel,
                                            NSSQLiteStoreType, NULL, url,
                                            NULL, &error);
        release_obj(url);
        if (!store) {
            invoke_two_arg_block(handler, NULL, error);
            return;
        }
    }
    for (long i = 0; i < coordinator->store_count; i++)
        invoke_two_arg_block(handler, coordinator->stores[i], NULL);
}
static void container_dealloc(void *self, void *sel) {
    (void)sel;
    container_clear(self);
}

static void *container_store_descriptions(void *self, void *sel) {
    (void)self; (void)sel;
    /* Empty array: Feather does descriptions.first?.url = ... then
       loadPersistentStores, which creates its own store. */
    return ina_nsarray_new(NULL, 0);
}
static void container_set_store_descriptions(void *self, void *sel,
                                             void *descs) {
    (void)self; (void)sel; (void)descs;
}
static const InaHostMethod nscontainer_methods[] = {
    {"initWithName:", "@24@0:8@16", (void *)container_init_with_name},
    {"initWithName:managedObjectModel:", "@32@0:8@16@24",
     (void *)container_init_with_name_model},
    {"name", "@16@0:8", (void *)container_name},
    {"managedObjectModel", "@16@0:8", (void *)container_model},
    {"persistentStoreCoordinator", "@16@0:8",
     (void *)container_coordinator},
    {"persistentStoreDescriptions", "@16@0:8",
     (void *)container_store_descriptions},
    {"setPersistentStoreDescriptions:", "v24@0:8@16",
     (void *)container_set_store_descriptions},
    {"viewContext", "@16@0:8", (void *)container_view_context},
    {"newBackgroundContext", "@16@0:8",
     (void *)container_new_background_context},
    {"loadPersistentStoresWithCompletionHandler:", "v24@0:8@?16",
     (void *)container_load_stores},
    {"dealloc", "v16@0:8", (void *)container_dealloc},
};
InaHostClassDef ina_def_NSPersistentContainer = {
    .methods = {sizeof(nscontainer_methods) / sizeof(nscontainer_methods[0]),
                nscontainer_methods},
    .class_methods = {0, NULL},
    .name = "NSPersistentContainer", .super_name = "NSObject",
    .instance_size = sizeof(InaContainer),
};

/* ---------------- WebKit: preferences / data store / configuration ---- */
typedef struct {
    void *isa;
    int java_script_enabled;
    int java_script_can_open_windows;
} InaWKPreferences;
static void *wk_preferences_init(void *self, void *sel) {
    (void)sel;
    InaWKPreferences *preferences = self;
    preferences->java_script_enabled = 1;
    preferences->java_script_can_open_windows = 0;
    return self;
}
static int wk_preferences_js_enabled(void *self, void *sel) {
    (void)sel;
    return ((InaWKPreferences *)self)->java_script_enabled;
}
static void wk_preferences_set_js_enabled(void *self, void *sel, int flag) {
    (void)sel;
    ((InaWKPreferences *)self)->java_script_enabled = flag;
}
static int wk_preferences_js_windows(void *self, void *sel) {
    (void)sel;
    return ((InaWKPreferences *)self)->java_script_can_open_windows;
}
static void wk_preferences_set_js_windows(void *self, void *sel, int flag) {
    (void)sel;
    ((InaWKPreferences *)self)->java_script_can_open_windows = flag;
}
static const InaHostMethod wkpreferences_methods[] = {
    {"init", "@16@0:8", (void *)wk_preferences_init},
    {"javaScriptEnabled", "B16@0:8", (void *)wk_preferences_js_enabled},
    {"setJavaScriptEnabled:", "v24@0:8B16",
     (void *)wk_preferences_set_js_enabled},
    {"javaScriptCanOpenWindowsAutomatically", "B16@0:8",
     (void *)wk_preferences_js_windows},
    {"setJavaScriptCanOpenWindowsAutomatically:", "v24@0:8B16",
     (void *)wk_preferences_set_js_windows},
};
InaHostClassDef ina_def_WKPreferences = {
    .methods = {sizeof(wkpreferences_methods) /
                sizeof(wkpreferences_methods[0]), wkpreferences_methods},
    .class_methods = {0, NULL},
    .name = "WKPreferences", .super_name = "NSObject",
    .instance_size = sizeof(InaWKPreferences),
};

typedef struct {
    void *isa;
    int persistent;
} InaWKDataStore;
static void *wk_data_store_default(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    static InaWKDataStore *shared;
    if (!shared) {
        shared = ina_alloc_object(&ina_def_WKWebsiteDataStore.cls);
        shared->persistent = 1;
    }
    return shared;
}
static void *wk_data_store_non_persistent(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    InaWKDataStore *store =
        ina_alloc_object(&ina_def_WKWebsiteDataStore.cls);
    if (store) store->persistent = 0;
    return store;
}
static int wk_data_store_is_persistent(void *self, void *sel) {
    (void)sel;
    return ((InaWKDataStore *)self)->persistent;
}
static const InaHostMethod wkdatastore_methods[] = {
    {"isPersistent", "B16@0:8", (void *)wk_data_store_is_persistent},
};
static const InaHostMethod wkdatastore_class_methods[] = {
    {"defaultDataStore", "@16@0:8", (void *)wk_data_store_default},
    {"nonPersistentDataStore", "@16@0:8",
     (void *)wk_data_store_non_persistent},
};
InaHostClassDef ina_def_WKWebsiteDataStore = {
    .methods = {sizeof(wkdatastore_methods) / sizeof(wkdatastore_methods[0]),
                wkdatastore_methods},
    .class_methods = {sizeof(wkdatastore_class_methods) /
                      sizeof(wkdatastore_class_methods[0]),
                      wkdatastore_class_methods},
    .name = "WKWebsiteDataStore", .super_name = "NSObject",
    .instance_size = sizeof(InaWKDataStore),
};

typedef struct {
    void *isa;
    void *preferences; /* retained */
    void *data_store;  /* retained */
} InaWKConfiguration;
static void wk_configuration_clear(InaWKConfiguration *configuration) {
    release_obj(configuration->preferences);
    configuration->preferences = NULL;
    release_obj(configuration->data_store);
    configuration->data_store = NULL;
}
static void *wk_configuration_init(void *self, void *sel) {
    (void)sel;
    InaWKConfiguration *configuration = self;
    wk_configuration_clear(configuration);
    InaWKPreferences *preferences =
        ina_alloc_object(&ina_def_WKPreferences.cls);
    wk_preferences_init(preferences, sel);
    configuration->preferences = preferences;
    configuration->data_store = retain_obj(wk_data_store_default(NULL, sel));
    return self;
}
static void *wk_configuration_preferences(void *self, void *sel) {
    (void)sel;
    return ((InaWKConfiguration *)self)->preferences;
}
static void wk_configuration_set_preferences(void *self, void *sel,
                                             void *preferences) {
    (void)sel;
    set_obj(&((InaWKConfiguration *)self)->preferences, preferences);
}
static void *wk_configuration_data_store(void *self, void *sel) {
    (void)sel;
    return ((InaWKConfiguration *)self)->data_store;
}
static void wk_configuration_set_data_store(void *self, void *sel,
                                            void *store) {
    (void)sel;
    set_obj(&((InaWKConfiguration *)self)->data_store, store);
}
static void wk_configuration_dealloc(void *self, void *sel) {
    (void)sel;
    wk_configuration_clear(self);
}
static const InaHostMethod wkconfiguration_methods[] = {
    {"init", "@16@0:8", (void *)wk_configuration_init},
    {"preferences", "@16@0:8", (void *)wk_configuration_preferences},
    {"setPreferences:", "v24@0:8@16",
     (void *)wk_configuration_set_preferences},
    {"websiteDataStore", "@16@0:8", (void *)wk_configuration_data_store},
    {"setWebsiteDataStore:", "v24@0:8@16",
     (void *)wk_configuration_set_data_store},
    {"dealloc", "v16@0:8", (void *)wk_configuration_dealloc},
};
InaHostClassDef ina_def_WKWebViewConfiguration = {
    .methods = {sizeof(wkconfiguration_methods) /
                sizeof(wkconfiguration_methods[0]), wkconfiguration_methods},
    .class_methods = {0, NULL},
    .name = "WKWebViewConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaWKConfiguration),
};

typedef struct {
    void *isa;
    void *url; /* retained or NULL */
} InaWKNavigation;
static void wk_navigation_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaWKNavigation *)self)->url);
}
static const InaHostMethod wknavigation_methods[] = {
    {"dealloc", "v16@0:8", (void *)wk_navigation_dealloc},
};
InaHostClassDef ina_def_WKNavigation = {
    .methods = {sizeof(wknavigation_methods) /
                sizeof(wknavigation_methods[0]), wknavigation_methods},
    .class_methods = {0, NULL},
    .name = "WKNavigation", .super_name = "NSObject",
    .instance_size = sizeof(InaWKNavigation),
};

/* ---------------- HTML title / text extraction ---------------- */
static void append_utf8(StrBuf *b, unsigned code) {
    char tmp[4];
    int tn = 0;
    if (code < 0x80) tmp[tn++] = (char)code;
    else if (code < 0x800) {
        tmp[tn++] = (char)(0xc0 | (code >> 6));
        tmp[tn++] = (char)(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
        tmp[tn++] = (char)(0xe0 | (code >> 12));
        tmp[tn++] = (char)(0x80 | ((code >> 6) & 0x3f));
        tmp[tn++] = (char)(0x80 | (code & 0x3f));
    } else {
        tmp[tn++] = (char)(0xf0 | (code >> 18));
        tmp[tn++] = (char)(0x80 | ((code >> 12) & 0x3f));
        tmp[tn++] = (char)(0x80 | ((code >> 6) & 0x3f));
        tmp[tn++] = (char)(0x80 | (code & 0x3f));
    }
    sb_append(b, tmp, (size_t)tn);
}
/* Decode the common named entities and numeric character references;
   unknown entities pass through literally. */
static void append_html_decoded(StrBuf *b, const char *start, const char *end) {
    static const struct { const char *name; const char *value; } entities[] = {
        {"amp;", "&"}, {"lt;", "<"}, {"gt;", ">"}, {"quot;", "\""},
        {"apos;", "'"}, {"nbsp;", " "}, {"copy;", "\xc2\xa9"},
        {"reg;", "\xc2\xae"}, {"hellip;", "\xe2\x80\xa6"},
        {"mdash;", "\xe2\x80\x94"}, {"ndash;", "\xe2\x80\x93"},
        {"lsquo;", "\xe2\x80\x98"}, {"rsquo;", "\xe2\x80\x99"},
        {"ldquo;", "\xe2\x80\x9c"}, {"rdquo;", "\xe2\x80\x9d"},
    };
    const char *p = start;
    while (p < end) {
        if (*p == '&') {
            const char *semi = memchr(p, ';', (size_t)(end - p));
            if (semi && semi - p <= 10) {
                if (p[1] == '#') {
                    char *num_end = NULL;
                    long code = strtol(p + 2, &num_end,
                                       (p[2] == 'x' || p[2] == 'X') ? 16 : 10);
                    if (num_end == semi && code > 0 && code < 0x110000) {
                        append_utf8(b, (unsigned)code);
                        p = semi + 1;
                        continue;
                    }
                }
                int matched = 0;
                for (size_t i = 0;
                     i < sizeof(entities) / sizeof(entities[0]); i++) {
                    size_t len = strlen(entities[i].name);
                    if ((size_t)(semi - p) == len &&
                        !strncmp(p + 1, entities[i].name, len)) {
                        sb_puts(b, entities[i].value);
                        p = semi + 1;
                        matched = 1;
                        break;
                    }
                }
                if (matched) continue;
            }
        }
        sb_append(b, p, 1);
        p++;
    }
}
static char *collapse_whitespace(const char *text) {
    StrBuf b = {0};
    int pending_space = 0;
    for (const char *p = text; *p; p++) {
        if (isspace((unsigned char)*p)) {
            pending_space = b.len > 0;
        } else {
            if (pending_space) sb_puts(&b, " ");
            pending_space = 0;
            sb_append(&b, p, 1);
        }
    }
    return b.data ? b.data : strdup("");
}
/* Case-insensitive search for "<tag" with a word boundary after it. */
static const char *find_tag(const char *html, const char *tag) {
    size_t tag_len = strlen(tag);
    for (const char *p = html; *p; p++) {
        if (*p == '<' && !strncasecmp(p + 1, tag, tag_len)) {
            char after = p[1 + tag_len];
            if (after == '>' || after == '/' ||
                isspace((unsigned char)after))
                return p;
        }
    }
    return NULL;
}
static const char *find_close_tag(const char *html, const char *tag) {
    size_t tag_len = strlen(tag);
    for (const char *p = html; *p; p++) {
        if (p[0] == '<' && p[1] == '/' &&
            !strncasecmp(p + 2, tag, tag_len))
            return p;
    }
    return NULL;
}
/* Inner HTML of <tag>...</tag>, or NULL. Caller frees. */
static char *tag_inner_html(const char *html, const char *tag) {
    if (!html) return NULL;
    const char *open = find_tag(html, tag);
    if (!open) return NULL;
    const char *content = strchr(open, '>');
    if (!content) return NULL;
    content++;
    const char *close = find_close_tag(content, tag);
    if (!close) close = content + strlen(content);
    return strndup(content, (size_t)(close - content));
}
static char *strip_tags(const char *html) {
    StrBuf b = {0};
    const char *p = html;
    while (*p) {
        if (*p == '<') {
            const char *close = strchr(p, '>');
            if (!close) break;
            sb_puts(&b, " ");
            p = close + 1;
        } else {
            const char *next = strchr(p, '<');
            if (!next) next = p + strlen(p);
            append_html_decoded(&b, p, next);
            p = next;
        }
    }
    char *collapsed = collapse_whitespace(b.data ? b.data : "");
    free(b.data);
    return collapsed;
}
/* Parsed <title> text, or NULL when absent/empty. Caller frees. */
static char *html_title(const char *html) {
    char *inner = tag_inner_html(html, "title");
    if (!inner) return NULL;
    char *text = strip_tags(inner);
    free(inner);
    if (!*text) {
        free(text);
        return NULL;
    }
    return text;
}

/* ---------------- WKWebView ---------------- */
typedef struct {
    void *url;   /* retained or NULL */
    void *title; /* retained NSString or NULL */
    void *html;  /* retained NSString or NULL */
} InaHistoryEntry;
/* Layout mirrored by guest/ina_dataweb.h WKWebView ivars. */
typedef struct {
    InaUIView view;
    void *configuration; /* retained */
    void *url;           /* retained or NULL */
    void *title;         /* retained or NULL */
    void *html;          /* retained or NULL */
    void *navigation_delegate; /* assign (weak in real WebKit) */
    void *ui_delegate;         /* assign */
    void *scroll_view;         /* retained, lazy */
    void *custom_user_agent;   /* retained or NULL */
    InaHistoryEntry *history;
    long history_count, history_cap, history_index;
    double progress;
    int loading;
    int allows_gestures;
} InaWKWebView;

static void wk_webview_clear_page(InaWKWebView *web_view) {
    release_obj(web_view->url);
    web_view->url = NULL;
    release_obj(web_view->title);
    web_view->title = NULL;
    release_obj(web_view->html);
    web_view->html = NULL;
}
static void wk_history_clear(InaWKWebView *web_view) {
    for (long i = 0; i < web_view->history_count; i++) {
        release_obj(web_view->history[i].url);
        release_obj(web_view->history[i].title);
        release_obj(web_view->history[i].html);
    }
    free(web_view->history);
    web_view->history = NULL;
    web_view->history_count = web_view->history_cap = 0;
    web_view->history_index = -1;
}
static void wk_history_push(InaWKWebView *web_view) {
    /* drop forward entries, as a real navigation does */
    for (long i = web_view->history_index + 1;
         i < web_view->history_count; i++) {
        release_obj(web_view->history[i].url);
        release_obj(web_view->history[i].title);
        release_obj(web_view->history[i].html);
    }
    web_view->history_count = web_view->history_index + 1;
    if (web_view->history_count == web_view->history_cap) {
        web_view->history_cap = web_view->history_cap
                                    ? web_view->history_cap * 2 : 8;
        web_view->history = realloc(web_view->history,
                                    (size_t)web_view->history_cap *
                                        sizeof(InaHistoryEntry));
    }
    InaHistoryEntry *entry = &web_view->history[web_view->history_count++];
    entry->url = retain_obj(web_view->url);
    entry->title = retain_obj(web_view->title);
    entry->html = retain_obj(web_view->html);
    web_view->history_index = web_view->history_count - 1;
}
static void wk_history_apply(InaWKWebView *web_view, long index) {
    InaHistoryEntry *entry = &web_view->history[index];
    set_obj(&web_view->url, entry->url);
    set_obj(&web_view->title, entry->title);
    set_obj(&web_view->html, entry->html);
    web_view->history_index = index;
    web_view->progress = 1.0;
    web_view->loading = 0;
}
static void wk_delegate_call(InaWKWebView *web_view, const char *sel,
                             void *navigation, void *error) {
    void *delegate = web_view->navigation_delegate;
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate, sel);
    if (!imp) return;
    if (error) {
        void (*fn)(void *, void *, void *, void *, void *) = (void *)imp;
        fn(delegate, (void *)sel, web_view, navigation, error);
    } else {
        void (*fn)(void *, void *, void *, void *) = (void *)imp;
        fn(delegate, (void *)sel, web_view, navigation);
    }
}
static InaWKNavigation *wk_navigation_new(void *url) {
    InaWKNavigation *navigation =
        ina_alloc_object(&ina_def_WKNavigation.cls);
    if (navigation) set_obj(&navigation->url, url);
    return navigation;
}
/* Record a finished (or failed) load: URL, title from HTML, history,
   delegate callbacks. html may be NULL on failure. */
static void *wk_commit_load(InaWKWebView *web_view, void *url,
                            const char *html, void *error, int push) {
    InaWKNavigation *navigation = wk_navigation_new(url);
    wk_delegate_call(web_view, "webView:didStartProvisionalNavigation:",
                     navigation, NULL);
    set_obj(&web_view->url, url);
    void *html_obj = html ? new_str(html) : NULL;
    set_obj(&web_view->html, html_obj);
    release_obj(html_obj);
    char *title = html ? html_title(html) : NULL;
    void *title_obj = title ? new_str(title) : NULL;
    free(title);
    set_obj(&web_view->title, title_obj);
    release_obj(title_obj);
    web_view->loading = 0;
    web_view->progress = error ? 0.0 : 1.0;
    if (push) wk_history_push(web_view);
    if (error)
        wk_delegate_call(
            web_view, "webView:didFailProvisionalNavigation:withError:",
            navigation, error);
    else
        wk_delegate_call(web_view, "webView:didFinishNavigation:",
                         navigation, NULL);
    return navigation;
}
static void *wk_webview_init_with_frame_configuration(void *self, void *sel,
                                                      InaRect frame,
                                                      void *configuration) {
    InaWKWebView *web_view = self;
    InaIMP super_init = (InaIMP)ina_lookup_imp(&ina_def_UIView.cls,
                                               "initWithFrame:");
    if (super_init)
        ((void *(*)(void *, void *, InaRect))super_init)(self, sel, frame);
    wk_webview_clear_page(web_view);
    wk_history_clear(web_view);
    release_obj(web_view->scroll_view);
    web_view->scroll_view = NULL;
    release_obj(web_view->custom_user_agent);
    web_view->custom_user_agent = NULL;
    web_view->navigation_delegate = NULL;
    web_view->ui_delegate = NULL;
    web_view->progress = 0.0;
    web_view->loading = 0;
    web_view->allows_gestures = 0;
    if (configuration) {
        set_obj(&web_view->configuration, configuration);
    } else {
        InaWKConfiguration *fresh =
            ina_alloc_object(&ina_def_WKWebViewConfiguration.cls);
        wk_configuration_init(fresh, sel);
        set_obj(&web_view->configuration, fresh);
        release_obj(fresh);
    }
    return self;
}
static void *wk_webview_init_with_frame(void *self, void *sel, InaRect frame) {
    return wk_webview_init_with_frame_configuration(self, sel, frame, NULL);
}
static void *wk_webview_init(void *self, void *sel) {
    return wk_webview_init_with_frame_configuration(
        self, sel, (InaRect){{0, 0}, {0, 0}}, NULL);
}
static void *wk_webview_configuration(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->configuration;
}
static void *wk_webview_url(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->url;
}
static void *wk_webview_title(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->title;
}
static int wk_webview_is_loading(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->loading;
}
static double wk_webview_progress(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->progress;
}
static int wk_webview_can_go_back(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->history_index > 0;
}
static int wk_webview_can_go_forward(void *self, void *sel) {
    (void)sel;
    InaWKWebView *web_view = self;
    return web_view->history_index >= 0 &&
           web_view->history_index + 1 < web_view->history_count;
}
static void *wk_webview_navigation_delegate(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->navigation_delegate;
}
static void wk_webview_set_navigation_delegate(void *self, void *sel,
                                               void *delegate) {
    (void)sel;
    ((InaWKWebView *)self)->navigation_delegate = delegate;
}
static void *wk_webview_ui_delegate(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->ui_delegate;
}
static void wk_webview_set_ui_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaWKWebView *)self)->ui_delegate = delegate;
}
static void *wk_webview_scroll_view(void *self, void *sel) {
    InaWKWebView *web_view = self;
    if (!web_view->scroll_view) {
        void *scroll_view = ina_alloc_object(&ina_def_UIScrollView.cls);
        InaIMP init = (InaIMP)ina_lookup_imp(&ina_def_UIScrollView.cls,
                                             "initWithFrame:");
        if (init)
            ((void *(*)(void *, void *, InaRect))init)(
                scroll_view, sel, web_view->view.frame);
        web_view->scroll_view = scroll_view;
    }
    return web_view->scroll_view;
}
static void *wk_webview_custom_user_agent(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->custom_user_agent;
}
static void wk_webview_set_custom_user_agent(void *self, void *sel,
                                             void *user_agent) {
    (void)sel;
    InaWKWebView *web_view = self;
    void *copy = copy_str_obj(user_agent);
    set_obj(&web_view->custom_user_agent, copy);
    release_obj(copy);
}
static int wk_webview_allows_gestures(void *self, void *sel) {
    (void)sel;
    return ((InaWKWebView *)self)->allows_gestures;
}
static void wk_webview_set_allows_gestures(void *self, void *sel, int flag) {
    (void)sel;
    ((InaWKWebView *)self)->allows_gestures = flag;
}
static void wk_webview_stop_loading(void *self, void *sel) {
    (void)sel;
    ((InaWKWebView *)self)->loading = 0;
}
static void *wk_webview_load_html(void *self, void *sel, void *string,
                                  void *base_url) {
    (void)sel;
    InaWKWebView *web_view = self;
    const char *html = is_string_obj(string) ? ina_nsstring_utf8(string) : "";
    web_view->loading = 1;
    return wk_commit_load(web_view, base_url, html, NULL, 1);
}
static void *wk_webview_load_data(void *self, void *sel, void *data,
                                  void *mime_type, void *encoding,
                                  void *base_url) {
    (void)sel; (void)mime_type; (void)encoding;
    InaWKWebView *web_view = self;
    const char *bytes = data ? msg0(data, "bytes") : NULL;
    unsigned long length = data ? imp_ulong(data, "length") : 0;
    char *html = strndup(bytes ? bytes : "", length);
    web_view->loading = 1;
    void *navigation = wk_commit_load(web_view, base_url, html, NULL, 1);
    free(html);
    return navigation;
}
static char *read_whole_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 64 * 1024 * 1024) { fclose(f); return NULL; }
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        fclose(f);
        return NULL;
    }
    fclose(f);
    buf[n] = 0;
    return buf;
}
static void *wk_webview_load_file_url(void *self, void *sel, void *url,
                                      void *read_access_url) {
    (void)sel; (void)read_access_url;
    InaWKWebView *web_view = self;
    char *path = path_from_url_string(url_cstring(url));
    char *html = path ? read_whole_file(path) : NULL;
    web_view->loading = 1;
    void *navigation;
    if (html) {
        navigation = wk_commit_load(web_view, url, html, NULL, 1);
    } else {
        char description[512];
        snprintf(description, sizeof(description),
                 "cannot read file URL %s", url_cstring(url));
        void *error = make_error(WKErrorDomain, 1, description);
        navigation = wk_commit_load(web_view, url, NULL, error, 1);
        release_obj(error);
    }
    free(html);
    free(path);
    return navigation;
}
/* Synchronous http(s) fetch through NSURLSession (src/network.c),
   reached by class lookup: no link dependency, and a missing network
   layer becomes an honest load error. The completion block below is
   a stack block with extra capture fields; network.c copies it by
   descriptor size and invokes it before -resume returns. */
struct InaFetchBlock {
    void *isa;
    int flags;
    int reserved;
    void (*invoke)(void *, ...);
    struct InaBlockDescriptor *descriptor;
    void **out_data;
    void **out_error;
};
static void fetch_block_invoke(void *block, void *data, void *response,
                               void *error) {
    (void)response;
    struct InaFetchBlock *fetch = block;
    *fetch->out_data = retain_obj(data);
    *fetch->out_error = retain_obj(error);
}
static int wk_fetch_http(InaWKWebView *web_view, void *request,
                         char **html_out, void **error_out) {
    *html_out = NULL;
    *error_out = NULL;
    InaClass *session_cls = ina_class_named("NSURLSession");
    if (!session_cls) {
        *error_out = make_error(WKErrorDomain, 1,
                                "NSURLSession is not available in this "
                                "runtime build; http(s) loads cannot run");
        return 0;
    }
    InaIMP shared = (InaIMP)ina_lookup_imp(session_cls->isa, "sharedSession");
    void *session = shared ? shared(session_cls, (void *)"sharedSession")
                           : NULL;
    if (!session) {
        *error_out = make_error(WKErrorDomain, 1,
                                "NSURLSession sharedSession unavailable");
        return 0;
    }
    /* Honour customUserAgent by copying the request when set. */
    void *effective_request = request;
    if (web_view->custom_user_agent) {
        void *copy = msg0(request, "mutableCopy");
        if (copy) {
            InaIMP set_value = (InaIMP)ina_lookup_imp(
                *(void **)copy, "setValue:forHTTPHeaderField:");
            if (set_value) {
                void (*fn)(void *, void *, void *, void *) =
                    (void *)set_value;
                fn(copy, (void *)"setValue:forHTTPHeaderField:",
                   web_view->custom_user_agent, new_str("User-Agent"));
            }
            effective_request = copy;
        }
    }
    void *data = NULL;
    void *error = NULL;
    static struct InaBlockDescriptor descriptor = {
        0, sizeof(struct InaFetchBlock), NULL, NULL, NULL
    };
    struct InaFetchBlock block = {
        NULL, 0, 0, (void (*)(void *, ...))fetch_block_invoke,
        &descriptor, &data, &error
    };
    InaIMP make_task = (InaIMP)ina_lookup_imp(
        *(void **)session, "dataTaskWithRequest:completionHandler:");
    void *task = make_task
                     ? ((void *(*)(void *, void *, void *, void *))make_task)(
                           session,
                           (void *)"dataTaskWithRequest:completionHandler:",
                           effective_request, &block)
                     : NULL;
    if (effective_request != request) release_obj(effective_request);
    if (!task) {
        *error_out = make_error(WKErrorDomain, 1,
                                "could not create NSURLSession data task");
        return 0;
    }
    retain_obj(task);
    msg0(task, "resume"); /* synchronous in src/network.c */
    release_obj(task);
    if (error) {
        *error_out = error;
        release_obj(data);
        return 0;
    }
    const char *bytes = data ? msg0(data, "bytes") : NULL;
    unsigned long length = data ? imp_ulong(data, "length") : 0;
    *html_out = strndup(bytes ? bytes : "", length);
    release_obj(data);
    return 1;
}
static void *wk_webview_load_request(void *self, void *sel, void *request) {
    (void)sel;
    InaWKWebView *web_view = self;
    void *url = request ? msg0(request, "URL") : NULL;
    const char *url_text = url_cstring(url);
    web_view->loading = 1;
    if (!*url_text || !strcmp(url_text, "about:blank")) {
        return wk_commit_load(web_view, url, "", NULL, 1);
    }
    if (!strncasecmp(url_text, "file:", 5)) {
        return wk_webview_load_file_url(self, sel, url, NULL);
    }
    if (!strncasecmp(url_text, "data:", 5)) {
        const char *comma = strchr(url_text, ',');
        const char *payload = comma ? comma + 1 : "";
        char *html;
        if (comma && strcasestr(url_text, ";base64,") == comma - 7) {
            long length = 0;
            unsigned char *decoded = b64_decode(payload, &length);
            html = decoded ? strndup((const char *)decoded, (size_t)length)
                           : strdup("");
            free(decoded);
        } else {
            html = path_from_url_string(payload);
            if (!html) html = strdup(payload);
        }
        void *navigation = wk_commit_load(web_view, url, html, NULL, 1);
        free(html);
        return navigation;
    }
    if (!strncasecmp(url_text, "http://", 7) ||
        !strncasecmp(url_text, "https://", 8)) {
        char *html = NULL;
        void *error = NULL;
        if (wk_fetch_http(web_view, request, &html, &error)) {
            void *navigation = wk_commit_load(web_view, url, html, NULL, 1);
            free(html);
            return navigation;
        }
        void *navigation = wk_commit_load(web_view, url, NULL, error, 1);
        release_obj(error);
        return navigation;
    }
    char description[512];
    snprintf(description, sizeof(description),
             "URL scheme is not supported by this WebKit subset: %s",
             url_text);
    void *error = make_error(WKErrorDomain, 1, description);
    void *navigation = wk_commit_load(web_view, url, NULL, error, 1);
    release_obj(error);
    return navigation;
}
static void *wk_webview_reload(void *self, void *sel) {
    (void)sel;
    InaWKWebView *web_view = self;
    if (web_view->history_index < 0) return NULL;
    InaHistoryEntry *entry = &web_view->history[web_view->history_index];
    const char *html = entry->html ? ina_nsstring_utf8(entry->html) : NULL;
    return wk_commit_load(web_view, entry->url, html, NULL, 0);
}
static void *wk_webview_go_back(void *self, void *sel) {
    (void)sel;
    InaWKWebView *web_view = self;
    if (web_view->history_index <= 0) return NULL;
    wk_history_apply(web_view, web_view->history_index - 1);
    InaWKNavigation *navigation = wk_navigation_new(web_view->url);
    wk_delegate_call(web_view, "webView:didFinishNavigation:",
                     navigation, NULL);
    return navigation;
}
static void *wk_webview_go_forward(void *self, void *sel) {
    (void)sel;
    InaWKWebView *web_view = self;
    if (web_view->history_index < 0 ||
        web_view->history_index + 1 >= web_view->history_count)
        return NULL;
    wk_history_apply(web_view, web_view->history_index + 1);
    InaWKNavigation *navigation = wk_navigation_new(web_view->url);
    wk_delegate_call(web_view, "webView:didFinishNavigation:",
                     navigation, NULL);
    return navigation;
}
static void wk_webview_dealloc(void *self, void *sel) {
    (void)sel;
    InaWKWebView *web_view = self;
    wk_webview_clear_page(web_view);
    wk_history_clear(web_view);
    release_obj(web_view->configuration);
    release_obj(web_view->scroll_view);
    release_obj(web_view->custom_user_agent);
    /* UIView fields (layer, subviews, anchors) are owned by uikit.c's
       dealloc path; chain to it when present. */
    InaIMP super_dealloc = (InaIMP)ina_lookup_imp(&ina_def_UIView.cls,
                                                  "dealloc");
    if (super_dealloc) super_dealloc(self, sel);
}

/* ---------------- evaluateJavaScript subset ----------------
   Grammar: expr (';' expr)* where expr is built from literals
   (string/number/true/false/null/undefined), the document/location/
   navigator/window properties listed in js_primary, parentheses,
   unary ! and -, * / %, + - (string concatenation when either side
   is a string), comparisons, ==/===/!=/!==, &&, ||, and the string
   postfixes .length, .toUpperCase(), .toLowerCase(), .trim().
   Anything else is an error, never a guess. */
enum { JS_NULL, JS_BOOL, JS_NUM, JS_STR };
typedef struct {
    int type;
    int boolean;
    double num;
    char *str; /* owned when JS_STR */
} JSValue;
typedef struct {
    const char *p;
    InaWKWebView *web_view;
    int failed;
    char message[256];
} JSParser;
static JSValue js_null(void) {
    JSValue v = {JS_NULL, 0, 0, NULL};
    return v;
}
static JSValue js_bool(int boolean) {
    JSValue v = {JS_BOOL, boolean, 0, NULL};
    return v;
}
static JSValue js_num(double num) {
    JSValue v = {JS_NUM, 0, num, NULL};
    return v;
}
static JSValue js_str_owned(char *str) {
    JSValue v = {JS_STR, 0, 0, str ? str : strdup("")};
    return v;
}
static JSValue js_str(const char *str) { return js_str_owned(strdup(str)); }
static void js_value_free(JSValue *v) {
    free(v->str);
    v->str = NULL;
}
static void js_fail(JSParser *parser, const char *what) {
    if (!parser->failed) {
        parser->failed = 1;
        snprintf(parser->message, sizeof(parser->message),
                 "unsupported JavaScript in this WebKit subset: %s "
                 "(near \"%.40s\")", what, parser->p);
    }
}
static void js_skip(JSParser *parser) {
    while (isspace((unsigned char)*parser->p)) parser->p++;
}
static int js_truthy(JSValue *v) {
    switch (v->type) {
    case JS_BOOL: return v->boolean;
    case JS_NUM: return v->num != 0 && !isnan(v->num);
    case JS_STR: return v->str && *v->str;
    default: return 0;
    }
}
static double js_to_number(JSValue *v) {
    switch (v->type) {
    case JS_BOOL: return v->boolean ? 1 : 0;
    case JS_NUM: return v->num;
    case JS_STR: return strtod(v->str, NULL);
    default: return 0;
    }
}
static char *js_to_string(JSValue *v) {
    char tmp[64];
    switch (v->type) {
    case JS_STR: return strdup(v->str);
    case JS_BOOL: return strdup(v->boolean ? "true" : "false");
    case JS_NUM:
        if (v->num == (double)(long long)v->num &&
            fabs(v->num) < 9007199254740992.0)
            snprintf(tmp, sizeof(tmp), "%lld", (long long)v->num);
        else
            snprintf(tmp, sizeof(tmp), "%g", v->num);
        return strdup(tmp);
    default: return strdup("null");
    }
}
static JSValue js_parse_expr(JSParser *parser);
static const char *js_url_part(InaWKWebView *web_view, const char *part,
                               char *buf, size_t buf_size) {
    const char *url = web_view->url ? url_cstring(web_view->url) : "";
    if (!strcmp(part, "href")) return url;
    const char *scheme_end = strstr(url, "://");
    if (!strcmp(part, "protocol")) {
        if (!scheme_end) return "";
        snprintf(buf, buf_size, "%.*s:", (int)(scheme_end - url), url);
        return buf;
    }
    const char *host_start = scheme_end ? scheme_end + 3 : url;
    const char *path_start = strchr(host_start, '/');
    if (!strcmp(part, "host") || !strcmp(part, "hostname")) {
        size_t len = path_start ? (size_t)(path_start - host_start)
                                : strlen(host_start);
        if (!strcmp(part, "hostname")) {
            const char *colon = memchr(host_start, ':', len);
            if (colon) len = (size_t)(colon - host_start);
        }
        snprintf(buf, buf_size, "%.*s", (int)len, host_start);
        return buf;
    }
    if (!strcmp(part, "pathname")) {
        const char *path = path_start ? path_start : "/";
        size_t len = strcspn(path, "?#");
        snprintf(buf, buf_size, "%.*s", (int)len, path);
        return buf;
    }
    if (!strcmp(part, "search")) {
        const char *query = strchr(url, '?');
        if (!query) return "";
        snprintf(buf, buf_size, "%.*s", (int)strcspn(query, "#"), query);
        return buf;
    }
    if (!strcmp(part, "hash")) {
        const char *hash = strchr(url, '#');
        return hash ? hash : "";
    }
    return "";
}
static JSValue js_primary(JSParser *parser) {
    js_skip(parser);
    const char *p = parser->p;
    if (*p == '(') {
        parser->p++;
        JSValue value = js_parse_expr(parser);
        js_skip(parser);
        if (*parser->p != ')') {
            js_fail(parser, "missing closing parenthesis");
            js_value_free(&value);
            return js_null();
        }
        parser->p++;
        return value;
    }
    if (*p == '\'' || *p == '"') {
        char quote = *p++;
        StrBuf b = {0};
        while (*p && *p != quote) {
            if (*p == '\\' && p[1]) {
                p++;
                switch (*p) {
                case 'n': sb_puts(&b, "\n"); break;
                case 't': sb_puts(&b, "\t"); break;
                case 'r': sb_puts(&b, "\r"); break;
                default: sb_append(&b, p, 1); break;
                }
                p++;
            } else {
                sb_append(&b, p, 1);
                p++;
            }
        }
        if (*p != quote) {
            free(b.data);
            js_fail(parser, "unterminated string literal");
            return js_null();
        }
        parser->p = p + 1;
        return js_str_owned(b.data);
    }
    if (isdigit((unsigned char)*p) ||
        (*p == '.' && isdigit((unsigned char)p[1]))) {
        char *end = NULL;
        double number = strtod(p, &end);
        parser->p = end;
        return js_num(number);
    }
    if (isalpha((unsigned char)*p) || *p == '_' || *p == '$') {
        /* dotted identifier path */
        const char *start = p;
        while (isalnum((unsigned char)*p) || *p == '_' || *p == '$' ||
               *p == '.')
            p++;
        char *path = strndup(start, (size_t)(p - start));
        parser->p = p;
        /* String postfix on a dotted property: document.title.length,
           document.title.toUpperCase() -- strip and apply below. */
        int postfix = 0; /* 1 length 2 upper 3 lower 4 trim */
        size_t path_len = strlen(path);
        struct { const char *suffix; int code; int needs_parens; } posts[] = {
            {".length", 1, 0}, {".toUpperCase", 2, 1},
            {".toLowerCase", 3, 1}, {".trim", 4, 1},
        };
        for (size_t i = 0; i < sizeof(posts) / sizeof(posts[0]); i++) {
            size_t suffix_len = strlen(posts[i].suffix);
            if (path_len > suffix_len &&
                !strcmp(path + path_len - suffix_len, posts[i].suffix) &&
                (!posts[i].needs_parens ||
                 !strncmp(parser->p, "()", 2))) {
                path[path_len - suffix_len] = 0;
                postfix = posts[i].code;
                if (posts[i].needs_parens) parser->p += 2;
                break;
            }
        }
        InaWKWebView *web_view = parser->web_view;
        const char *html = web_view->html
                               ? ina_nsstring_utf8(web_view->html) : "";
        JSValue result;
        int known = 1;
        if (!strcmp(path, "true")) result = js_bool(1);
        else if (!strcmp(path, "false")) result = js_bool(0);
        else if (!strcmp(path, "null") || !strcmp(path, "undefined"))
            result = js_null();
        else if (!strcmp(path, "document.title"))
            result = js_str(web_view->title
                                ? ina_nsstring_utf8(web_view->title) : "");
        else if (!strcmp(path, "document.URL") ||
                 !strcmp(path, "document.documentURI") ||
                 !strcmp(path, "location.href") ||
                 !strcmp(path, "window.location.href") ||
                 !strcmp(path, "document.location.href"))
            result = js_str(web_view->url ? url_cstring(web_view->url) : "");
        else if (!strncmp(path, "location.", 9) ||
                 !strncmp(path, "window.location.", 16)) {
            const char *part = strrchr(path, '.') + 1;
            char buf[1024];
            result = js_str(js_url_part(web_view, part, buf, sizeof(buf)));
        } else if (!strcmp(path, "document.readyState"))
            result = js_str(web_view->history_index >= 0 ? "complete"
                                                         : "loading");
        else if (!strcmp(path, "document.body.innerHTML")) {
            char *inner = tag_inner_html(html, "body");
            result = js_str_owned(inner ? inner : strdup(html));
        } else if (!strcmp(path, "document.documentElement.outerHTML") ||
                 !strcmp(path, "document.body.outerHTML"))
            result = js_str(html);
        else if (!strcmp(path, "document.body.innerText") ||
                 !strcmp(path, "document.body.textContent")) {
            char *inner = tag_inner_html(html, "body");
            char *text = strip_tags(inner ? inner : html);
            free(inner);
            result = js_str_owned(text);
        } else if (!strcmp(path, "navigator.userAgent"))
            result = js_str(web_view->custom_user_agent
                                ? ina_nsstring_utf8(
                                      web_view->custom_user_agent)
                                : "Mozilla/5.0 (ina; clean-room WebKit "
                                  "subset) AppleWebKit/605.1.15");
        else if (!strcmp(path, "window.innerWidth"))
            result = js_num(web_view->view.frame.size.width);
        else if (!strcmp(path, "window.innerHeight"))
            result = js_num(web_view->view.frame.size.height);
        else if (!strcmp(path, "window.devicePixelRatio"))
            result = js_num(1.0);
        else {
            known = 0;
            result = js_null();
        }
        if (known && postfix) {
            char *text = js_to_string(&result);
            js_value_free(&result);
            if (postfix == 1) {
                result = js_num((double)strlen(text));
                free(text);
            } else if (postfix == 4) {
                char *trimmed = collapse_whitespace(text);
                free(text);
                result = js_str_owned(trimmed);
            } else {
                for (char *c = text; *c; c++)
                    *c = (char)(postfix == 2
                                    ? toupper((unsigned char)*c)
                                    : tolower((unsigned char)*c));
                result = js_str_owned(text);
            }
        }
        if (!known) {
            char what[128];
            snprintf(what, sizeof(what), "identifier \"%s\"", path);
            js_fail(parser, what);
        }
        free(path);
        return result;
    }
    js_fail(parser, "unexpected token");
    return js_null();
}
static JSValue js_postfix(JSParser *parser) {
    JSValue value = js_primary(parser);
    for (;;) {
        if (parser->failed) return value;
        const char *saved = parser->p;
        js_skip(parser);
        if (*parser->p != '.') {
            parser->p = saved;
            return value;
        }
        /* Only string postfixes are supported, and only when the
           primary was not already a dotted path (those are consumed
           whole by js_primary, so a '.' here follows a literal or a
           parenthesised expression). */
        const char *p = parser->p + 1;
        if (!strncmp(p, "length", 6) &&
            !isalnum((unsigned char)p[6]) && p[6] != '_') {
            char *text = js_to_string(&value);
            js_value_free(&value);
            value = js_num((double)strlen(text));
            free(text);
            parser->p = p + 6;
            continue;
        }
        int which = 0; /* 1 upper 2 lower 3 trim */
        size_t name_len = 0;
        if (!strncmp(p, "toUpperCase()", 13)) { which = 1; name_len = 13; }
        else if (!strncmp(p, "toLowerCase()", 13)) { which = 2; name_len = 13; }
        else if (!strncmp(p, "trim()", 6)) { which = 3; name_len = 6; }
        if (!which) {
            parser->p = saved;
            return value;
        }
        char *text = js_to_string(&value);
        js_value_free(&value);
        if (which == 3) {
            char *trimmed = collapse_whitespace(text);
            free(text);
            text = trimmed;
        } else {
            for (char *c = text; *c; c++)
                *c = (char)(which == 1 ? toupper((unsigned char)*c)
                                       : tolower((unsigned char)*c));
        }
        value = js_str_owned(text);
        parser->p = p + name_len;
    }
}
static JSValue js_unary(JSParser *parser) {
    js_skip(parser);
    if (*parser->p == '!') {
        parser->p++;
        JSValue value = js_unary(parser);
        int truthy = js_truthy(&value);
        js_value_free(&value);
        return js_bool(!truthy);
    }
    if (*parser->p == '-') {
        parser->p++;
        JSValue value = js_unary(parser);
        double number = js_to_number(&value);
        js_value_free(&value);
        return js_num(-number);
    }
    if (*parser->p == '+') {
        parser->p++;
        return js_unary(parser);
    }
    return js_postfix(parser);
}
static JSValue js_multiplicative(JSParser *parser) {
    JSValue left = js_unary(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        char op = *parser->p;
        if (op != '*' && op != '/' && op != '%') return left;
        parser->p++;
        JSValue right = js_unary(parser);
        double a = js_to_number(&left), b = js_to_number(&right);
        js_value_free(&left);
        js_value_free(&right);
        left = js_num(op == '*' ? a * b
                      : op == '/' ? (b == 0 ? NAN : a / b)
                                  : fmod(a, b));
    }
}
static JSValue js_additive(JSParser *parser) {
    JSValue left = js_multiplicative(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        char op = *parser->p;
        if (op != '+' && op != '-') return left;
        parser->p++;
        JSValue right = js_multiplicative(parser);
        if (op == '+' && (left.type == JS_STR || right.type == JS_STR)) {
            char *a = js_to_string(&left);
            char *b = js_to_string(&right);
            StrBuf joined = {0};
            sb_puts(&joined, a);
            sb_puts(&joined, b);
            free(a);
            free(b);
            js_value_free(&left);
            js_value_free(&right);
            left = js_str_owned(joined.data);
        } else {
            double a = js_to_number(&left), b = js_to_number(&right);
            js_value_free(&left);
            js_value_free(&right);
            left = js_num(op == '+' ? a + b : a - b);
        }
    }
}
static JSValue js_comparison(JSParser *parser) {
    JSValue left = js_additive(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        const char *p = parser->p;
        int op = 0; /* 1 < 2 > 3 <= 4 >= */
        if (!strncmp(p, "<=", 2)) { op = 3; parser->p += 2; }
        else if (!strncmp(p, ">=", 2)) { op = 4; parser->p += 2; }
        else if (*p == '<') { op = 1; parser->p++; }
        else if (*p == '>') { op = 2; parser->p++; }
        else return left;
        JSValue right = js_additive(parser);
        int result;
        if (left.type == JS_STR && right.type == JS_STR) {
            int cmp = strcmp(left.str, right.str);
            result = op == 1 ? cmp < 0 : op == 2 ? cmp > 0
                     : op == 3 ? cmp <= 0 : cmp >= 0;
        } else {
            double a = js_to_number(&left), b = js_to_number(&right);
            result = op == 1 ? a < b : op == 2 ? a > b
                     : op == 3 ? a <= b : a >= b;
        }
        js_value_free(&left);
        js_value_free(&right);
        left = js_bool(result);
    }
}
static JSValue js_equality(JSParser *parser) {
    JSValue left = js_comparison(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        const char *p = parser->p;
        int negate;
        if (!strncmp(p, "===", 3)) { negate = 0; parser->p += 3; }
        else if (!strncmp(p, "!==", 3)) { negate = 1; parser->p += 3; }
        else if (!strncmp(p, "==", 2)) { negate = 0; parser->p += 2; }
        else if (!strncmp(p, "!=", 2)) { negate = 1; parser->p += 2; }
        else return left;
        JSValue right = js_comparison(parser);
        int equal;
        if (left.type == JS_STR || right.type == JS_STR) {
            char *a = js_to_string(&left);
            char *b = js_to_string(&right);
            equal = !strcmp(a, b);
            free(a);
            free(b);
        } else if (left.type == JS_NULL || right.type == JS_NULL) {
            equal = left.type == right.type;
        } else {
            equal = js_to_number(&left) == js_to_number(&right);
        }
        js_value_free(&left);
        js_value_free(&right);
        left = js_bool(negate ? !equal : equal);
    }
}
static JSValue js_and(JSParser *parser) {
    JSValue left = js_equality(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        if (strncmp(parser->p, "&&", 2)) return left;
        parser->p += 2;
        JSValue right = js_equality(parser);
        int result = js_truthy(&left) && js_truthy(&right);
        js_value_free(&left);
        js_value_free(&right);
        left = js_bool(result);
    }
}
static JSValue js_parse_expr(JSParser *parser) {
    JSValue left = js_and(parser);
    for (;;) {
        if (parser->failed) return left;
        js_skip(parser);
        if (strncmp(parser->p, "||", 2)) return left;
        parser->p += 2;
        JSValue right = js_and(parser);
        int result = js_truthy(&left) || js_truthy(&right);
        js_value_free(&left);
        js_value_free(&right);
        left = js_bool(result);
    }
}
static void wk_webview_evaluate_js(void *self, void *sel, void *script,
                                   void *handler) {
    (void)sel;
    InaWKWebView *web_view = self;
    InaWKConfiguration *configuration = web_view->configuration;
    InaWKPreferences *preferences =
        configuration ? configuration->preferences : NULL;
    if (preferences && !preferences->java_script_enabled) {
        void *error = make_error(WKErrorDomain, 4,
                                 "JavaScript is disabled in this "
                                 "WKWebView's preferences");
        invoke_two_arg_block(handler, NULL, error);
        release_obj(error);
        return;
    }
    const char *text = is_string_obj(script) ? ina_nsstring_utf8(script) : "";
    JSParser parser = {text, web_view, 0, {0}};
    JSValue value = js_null();
    js_skip(&parser);
    if (*parser.p) {
        value = js_parse_expr(&parser);
        while (!parser.failed) {
            js_skip(&parser);
            if (*parser.p != ';') break;
            parser.p++;
            js_skip(&parser);
            if (!*parser.p) break;
            js_value_free(&value);
            value = js_parse_expr(&parser);
        }
        js_skip(&parser);
        if (!parser.failed && *parser.p)
            js_fail(&parser, "trailing tokens after expression");
    }
    if (parser.failed) {
        js_value_free(&value);
        void *error = make_error(WKErrorDomain, 4, parser.message);
        invoke_two_arg_block(handler, NULL, error);
        release_obj(error);
        return;
    }
    void *result = NULL;
    switch (value.type) {
    case JS_BOOL:
        result = ina_nsnumber_new_longlong(value.boolean ? 1 : 0);
        ((InaNumberLayout *)result)->kind = 2;
        break;
    case JS_NUM:
        result = (value.num == (double)(long long)value.num &&
                  fabs(value.num) < 9007199254740992.0)
                     ? ina_nsnumber_new_longlong((long long)value.num)
                     : ina_nsnumber_new_double(value.num);
        break;
    case JS_STR:
        result = new_str(value.str);
        break;
    default:
        result = NULL; /* null/undefined complete with nil, as WebKit */
        break;
    }
    js_value_free(&value);
    invoke_two_arg_block(handler, result, NULL);
    release_obj(result);
}
static const InaHostMethod wkwebview_methods[] = {
    {"init", "@16@0:8", (void *)wk_webview_init},
    {"initWithFrame:", "@48@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16",
     (void *)wk_webview_init_with_frame},
    {"initWithFrame:configuration:",
     "@56@0:8{CGRect={CGPoint=dd}{CGSize=dd}}16@48",
     (void *)wk_webview_init_with_frame_configuration},
    {"configuration", "@16@0:8", (void *)wk_webview_configuration},
    {"URL", "@16@0:8", (void *)wk_webview_url},
    {"title", "@16@0:8", (void *)wk_webview_title},
    {"isLoading", "B16@0:8", (void *)wk_webview_is_loading},
    {"estimatedProgress", "d16@0:8", (void *)wk_webview_progress},
    {"canGoBack", "B16@0:8", (void *)wk_webview_can_go_back},
    {"canGoForward", "B16@0:8", (void *)wk_webview_can_go_forward},
    {"navigationDelegate", "@16@0:8",
     (void *)wk_webview_navigation_delegate},
    {"setNavigationDelegate:", "v24@0:8@16",
     (void *)wk_webview_set_navigation_delegate},
    {"UIDelegate", "@16@0:8", (void *)wk_webview_ui_delegate},
    {"setUIDelegate:", "v24@0:8@16", (void *)wk_webview_set_ui_delegate},
    {"scrollView", "@16@0:8", (void *)wk_webview_scroll_view},
    {"customUserAgent", "@16@0:8", (void *)wk_webview_custom_user_agent},
    {"setCustomUserAgent:", "v24@0:8@16",
     (void *)wk_webview_set_custom_user_agent},
    {"allowsBackForwardNavigationGestures", "B16@0:8",
     (void *)wk_webview_allows_gestures},
    {"setAllowsBackForwardNavigationGestures:", "v24@0:8B16",
     (void *)wk_webview_set_allows_gestures},
    {"loadRequest:", "@24@0:8@16", (void *)wk_webview_load_request},
    {"loadHTMLString:baseURL:", "@32@0:8@16@24",
     (void *)wk_webview_load_html},
    {"loadData:MIMEType:characterEncodingName:baseURL:",
     "@48@0:8@16@24@32@40", (void *)wk_webview_load_data},
    {"loadFileURL:allowingReadAccessToURL:", "@32@0:8@16@24",
     (void *)wk_webview_load_file_url},
    {"reload", "@16@0:8", (void *)wk_webview_reload},
    {"goBack", "@16@0:8", (void *)wk_webview_go_back},
    {"goForward", "@16@0:8", (void *)wk_webview_go_forward},
    {"stopLoading", "v16@0:8", (void *)wk_webview_stop_loading},
    {"evaluateJavaScript:completionHandler:", "v32@0:8@16@?24",
     (void *)wk_webview_evaluate_js},
    {"dealloc", "v16@0:8", (void *)wk_webview_dealloc},
};
InaHostClassDef ina_def_WKWebView = {
    .methods = {sizeof(wkwebview_methods) / sizeof(wkwebview_methods[0]),
                wkwebview_methods},
    .class_methods = {0, NULL},
    .name = "WKWebView", .super_name = "UIView",
    .instance_size = sizeof(InaWKWebView),
};

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_dataweb(void) {
    ina_register_host_class(&ina_def_NSSet);
    ina_register_host_class(&ina_def_NSMutableSet);
    ina_register_host_class(&ina_def_NSPredicate);
    ina_register_host_class(&ina_def_NSSortDescriptor);
    ina_register_host_class(&ina_def_NSEntityDescription);
    ina_register_host_class(&ina_def_NSManagedObjectModel);
    ina_register_host_class(&ina_def_NSPersistentStore);
    ina_register_host_class(&ina_def_NSPersistentStoreCoordinator);
    ina_register_host_class(&ina_def_NSManagedObjectID);
    ina_register_host_class(&ina_def_NSManagedObject);
    ina_register_host_class(&ina_def_NSFetchRequest);
    ina_register_host_class(&ina_def_NSManagedObjectContext);
    ina_register_host_class(&ina_def_NSPersistentContainer);
    ina_register_host_class(&ina_def_WKPreferences);
    ina_register_host_class(&ina_def_WKWebsiteDataStore);
    ina_register_host_class(&ina_def_WKWebViewConfiguration);
    ina_register_host_class(&ina_def_WKNavigation);
    ina_register_host_class(&ina_def_WKWebView);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_dataweb_symbols[] = {
    CLS_SYM(NSSet), CLS_SYM(NSMutableSet), CLS_SYM(NSPredicate),
    CLS_SYM(NSSortDescriptor), CLS_SYM(NSEntityDescription),
    CLS_SYM(NSManagedObjectModel), CLS_SYM(NSPersistentStore),
    CLS_SYM(NSPersistentStoreCoordinator), CLS_SYM(NSManagedObjectID),
    CLS_SYM(NSManagedObject), CLS_SYM(NSFetchRequest),
    CLS_SYM(NSManagedObjectContext), CLS_SYM(NSPersistentContainer),
    CLS_SYM(WKPreferences), CLS_SYM(WKWebsiteDataStore),
    CLS_SYM(WKWebViewConfiguration), CLS_SYM(WKNavigation),
    CLS_SYM(WKWebView),
    {"_NSSQLiteStoreType", &NSSQLiteStoreType},
    {"_NSInMemoryStoreType", &NSInMemoryStoreType},
    {"_NSBinaryStoreType", &NSBinaryStoreType},
    {"_NSXMLStoreType", &NSXMLStoreType},
    {"_NSCocoaErrorDomain", &NSCocoaErrorDomain},
    {"_WKErrorDomain", &WKErrorDomain},
    {"_ina_coredata_sqlite_available",
     (void *)ina_coredata_sqlite_available},
    {"_ina_coredata_sqlite_version", (void *)ina_coredata_sqlite_version},
    {NULL, NULL},
};
const int ina_dataweb_symbol_count =
    (int)(sizeof(ina_dataweb_symbols) / sizeof(ina_dataweb_symbols[0])) - 1;
