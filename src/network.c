/* Clean-room CFNetwork/URLSession HTTPS subset: NSURLSession,
   NSURLSessionConfiguration, NSURLSessionTask/DataTask, NSURLRequest/
   NSMutableURLRequest, NSURLResponse/NSHTTPURLResponse. Written from
   the public API surface; behaviour is ours. No Apple code, headers,
   or binaries.
 *
 * Transport is the host libcurl, loaded with dlopen/dlsym at first use
 * (minimal ABI declared below, no curl headers, no -lcurl at link
 * time), so the loader Makefile needs no new link flags beyond what
 * it already has. TLS peer/host verification is always on.
 *
 * Execution model: -resume performs the transfer synchronously on the
 * calling thread, then invokes the completion handler before -resume
 * returns. -cancel before -resume delivers the cancelled error from
 * -cancel itself; -cancel from another thread during a transfer aborts
 * it via the curl progress callback. Delegate objects are stored but
 * never called; delegate queues are stored and ignored. There is no
 * cache, no persistent cookie storage (cookies live only across the
 * redirects of one task), no upload/download/background tasks, and no
 * CFNetwork C API (CFReadStream/CFURLRequest) or reachability here. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <ctype.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

extern InaHostClassDef ina_def_NSString;
extern InaHostClassDef ina_def_NSURLRequest, ina_def_NSMutableURLRequest,
    ina_def_NSURLResponse, ina_def_NSHTTPURLResponse,
    ina_def_NSURLSessionConfiguration, ina_def_NSURLSession,
    ina_def_NSURLSessionTask, ina_def_NSURLSessionDataTask;

/* ---------------- object layouts ---------------- */
struct InaHeader { void *name; void *value; };
typedef struct {
    void *isa;
    void *url;          /* NSURL */
    void *method;       /* NSString */
    struct InaHeader *headers;
    long header_count, header_cap;
    void *body;         /* NSData or NULL */
    double timeout;
    int timeout_explicit;
    long cache_policy;
    int should_handle_cookies;
    int allows_cellular;
} InaRequest;

typedef struct {
    void *isa;
    void *url;              /* NSURL */
    void *mime_type;        /* NSString or NULL */
    long long expected_length;
    void *text_encoding;    /* NSString or NULL */
    long status_code;       /* NSHTTPURLResponse only, else 0 */
    void *header_fields;    /* NSDictionary, NSHTTPURLResponse only */
    void *http_version;     /* NSString or NULL */
} InaResponse;

typedef struct {
    void *isa;
    void *identifier;           /* NSString or NULL */
    double timeout_for_request;
    double timeout_for_resource;
    void *additional_headers;   /* NSDictionary or NULL */
    int should_set_cookies;
    long cookie_accept_policy;
    long cache_policy;
    int allows_cellular;
    int waits_for_connectivity;
    long max_connections_per_host;
    int discretionary;
    int ephemeral;
} InaConfig;

typedef struct {
    void *isa;
    void *config;       /* NSURLSessionConfiguration (our copy) */
    void *delegate;     /* stored, not retained, never called */
    void *queue;        /* stored, ignored */
    void *description;  /* NSString or NULL */
    void **tasks;
    long task_count, task_cap;
    int invalidated;
    int finish_pending;
    int shared;
    int mutex_ready;
    pthread_mutex_t mutex;
} InaSession;

typedef struct {
    void *isa;
    void *session;          /* retained */
    void *original_request; /* NSURLRequest copy, retained */
    void *current_request;  /* NSURLRequest copy, retained */
    void *response;         /* retained or NULL */
    void *error;            /* retained or NULL */
    void *description;      /* NSString or NULL */
    void *completion;       /* copied block or NULL */
    unsigned long identifier;
    int state;              /* NSURLSessionTaskState */
    int started;
    int cancelled;
    int completion_delivered;
    int invalid_session;
    long long bytes_received;
    long long bytes_expected_receive;
    long long bytes_sent;
    long long bytes_expected_send;
    float priority;
    pthread_mutex_t mutex;
} InaTask;

/* ---------------- retain/release (header-magic aware) ----------------
   Objects from ina_alloc_object carry {refcount, magic} in front of
   isa. Guest constant strings and our static constants do not; they
   are immortal here and must never be freed (foundation.c's own
   release path is less careful, so network code copies every string
   it stores into a heap NSString instead of retaining guest strings). */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
static struct InaConstString const_url_error_domain = {
    &ina_def_NSString.cls, 1, "NSURLErrorDomain", 15, 0 };
static struct InaConstString const_localized_description_key = {
    &ina_def_NSString.cls, 1, "NSLocalizedDescriptionKey", 25, 0 };
static struct InaConstString const_failing_url_string_key = {
    &ina_def_NSString.cls, 1, "NSURLErrorFailingURLStringErrorKey", 34, 0 };
static struct InaConstString const_failing_url_key = {
    &ina_def_NSString.cls, 1, "NSURLErrorFailingURLErrorKey", 28, 0 };
void *NSURLErrorDomain = &const_url_error_domain;
void *NSLocalizedDescriptionKey = &const_localized_description_key;
void *NSURLErrorFailingURLStringErrorKey = &const_failing_url_string_key;
void *NSURLErrorFailingURLErrorKey = &const_failing_url_key;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_url_error_domain ||
        obj == &const_localized_description_key ||
        obj == &const_failing_url_string_key ||
        obj == &const_failing_url_key)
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

/* ---------------- small message / construction helpers ---------------- */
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
static void *copy_str_obj(void *str) {
    return str ? new_str(ina_nsstring_utf8(str)) : NULL;
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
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
static void data_bytes_len(void *data, const void **bytes,
                           unsigned long *len) {
    *bytes = NULL; *len = 0;
    if (!data) return;
    *bytes = msg0(data, "bytes");
    *len = imp_ulong(data, "length");
}
/* Case-insensitive NSDictionary lookup with NSString keys. The allKeys
   array is intentionally leaked: releasing foundation containers whose
   contents may be guest constant strings is unsafe in this runtime. */
static void *dict_value_ci(void *dict, const char *name) {
    if (!dict) return NULL;
    void *keys = msg0(dict, "allKeys");
    if (!keys) return NULL;
    unsigned long count = imp_ulong(keys, "count");
    for (unsigned long i = 0; i < count; i++) {
        void *key = imp_at_index(keys, i);
        if (is_string_obj(key) &&
            !strcasecmp(ina_nsstring_utf8(key), name))
            return msg1(dict, "objectForKey:", key);
    }
    return NULL;
}
/* Copy a header dictionary into one whose keys/values are heap
   NSStrings we own, dropping non-string entries. */
static void *copy_header_dict(void *dict) {
    void *keys_out[512];
    void *vals_out[512];
    long n = 0;
    if (dict) {
        void *keys = msg0(dict, "allKeys");
        if (keys) {
            unsigned long count = imp_ulong(keys, "count");
            for (unsigned long i = 0; i < count && n < 512; i++) {
                void *key = imp_at_index(keys, i);
                void *val = msg1(dict, "objectForKey:", key);
                if (!is_string_obj(key) || !is_string_obj(val)) continue;
                keys_out[n] = copy_str_obj(key);
                vals_out[n] = copy_str_obj(val);
                n++;
            }
        }
    }
    return ina_nsdictionary_new(keys_out, vals_out, n);
}

static void *make_error(long code, const char *description,
                        const char *failing_url) {
    void *keys[3];
    void *vals[3];
    long n = 0;
    keys[n] = NSLocalizedDescriptionKey;
    vals[n] = new_str(description ? description : "network error");
    n++;
    if (failing_url && *failing_url) {
        keys[n] = NSURLErrorFailingURLStringErrorKey;
        vals[n] = new_str(failing_url);
        n++;
        void *url = make_url(failing_url);
        if (url) {
            keys[n] = NSURLErrorFailingURLErrorKey;
            vals[n] = url;
            n++;
        }
    }
    void *info = ina_nsdictionary_new(keys, vals, n);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    return ((void *(*)(void *, void *, void *, long, void *))imp)(
        cls, (void *)"errorWithDomain:code:userInfo:",
        NSURLErrorDomain, code, info);
}

/* ---------------- blocks (same ABI/pattern as src/dispatch.c) ---------------- */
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

static void *net_block_copy(const void *src) {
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
static void net_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
typedef void (*InaCompletionInvoke)(void *, void *, void *, void *);
typedef void (*InaVoidInvoke)(void *);
static void invoke_completion(void *block, void *data, void *response,
                              void *error) {
    if (!block) return;
    struct InaBlock *b = block;
    ((InaCompletionInvoke)b->invoke)(b, data, response, error);
}
static void invoke_void_block(void *block) {
    if (!block) return;
    void *copy = net_block_copy(block);
    struct InaBlock *b = copy;
    ((InaVoidInvoke)b->invoke)(b);
    net_block_release(copy);
}

/* ---------------- NSURLRequest / NSMutableURLRequest ---------------- */
static long request_header_index(InaRequest *r, const char *name) {
    for (long i = 0; i < r->header_count; i++)
        if (!strcasecmp(ina_nsstring_utf8(r->headers[i].name), name))
            return i;
    return -1;
}
static void request_header_remove(InaRequest *r, long index) {
    release_obj(r->headers[index].name);
    release_obj(r->headers[index].value);
    memmove(&r->headers[index], &r->headers[index + 1],
            (size_t)(r->header_count - index - 1) * sizeof(struct InaHeader));
    r->header_count--;
}
/* value NULL removes (setValue: semantics); append joins with ", ". */
static void request_header_set(InaRequest *r, void *name_obj,
                               void *value_obj, int append) {
    if (!is_string_obj(name_obj)) return;
    const char *name = ina_nsstring_utf8(name_obj);
    long index = request_header_index(r, name);
    if (!value_obj) {
        if (index >= 0 && !append) request_header_remove(r, index);
        return;
    }
    if (!is_string_obj(value_obj)) return;
    if (index >= 0) {
        if (append) {
            const char *old = ina_nsstring_utf8(r->headers[index].value);
            const char *add = ina_nsstring_utf8(value_obj);
            size_t size = strlen(old) + strlen(add) + 3;
            char *joined = malloc(size);
            snprintf(joined, size, "%s, %s", old, add);
            void *joined_obj = new_str(joined);
            free(joined);
            set_obj(&r->headers[index].value, joined_obj);
            release_obj(joined_obj);
        } else {
            void *copy = copy_str_obj(value_obj);
            set_obj(&r->headers[index].value, copy);
            release_obj(copy);
        }
        return;
    }
    if (r->header_count == r->header_cap) {
        r->header_cap = r->header_cap ? r->header_cap * 2 : 8;
        r->headers = realloc(r->headers,
                             (size_t)r->header_cap * sizeof(struct InaHeader));
    }
    r->headers[r->header_count].name = copy_str_obj(name_obj);
    r->headers[r->header_count].value = copy_str_obj(value_obj);
    r->header_count++;
}
static void request_clear(InaRequest *r) {
    release_obj(r->url); r->url = NULL;
    release_obj(r->method); r->method = NULL;
    for (long i = 0; i < r->header_count; i++) {
        release_obj(r->headers[i].name);
        release_obj(r->headers[i].value);
    }
    free(r->headers); r->headers = NULL;
    r->header_count = r->header_cap = 0;
    release_obj(r->body); r->body = NULL;
}
static void request_defaults(InaRequest *r) {
    r->method = new_str("GET");
    r->timeout = 60.0;
    r->timeout_explicit = 0;
    r->cache_policy = 0;
    r->should_handle_cookies = 1;
    r->allows_cellular = 1;
}
static void *request_new(InaClass *cls, void *url) {
    InaRequest *r = ina_alloc_object(cls);
    if (!r) return NULL;
    request_defaults(r);
    set_obj(&r->url, url);
    return r;
}
static void *request_copy_internal(void *obj, int mutable) {
    InaRequest *src = obj;
    InaRequest *r = ina_alloc_object(mutable
        ? &ina_def_NSMutableURLRequest.cls : &ina_def_NSURLRequest.cls);
    if (!r) return NULL;
    request_defaults(r);
    set_obj(&r->url, src->url);
    void *method = copy_str_obj(src->method);
    set_obj(&r->method, method);
    release_obj(method);
    for (long i = 0; i < src->header_count; i++)
        request_header_set(r, src->headers[i].name,
                           src->headers[i].value, 0);
    set_obj(&r->body, src->body);
    r->timeout = src->timeout;
    r->timeout_explicit = src->timeout_explicit;
    r->cache_policy = src->cache_policy;
    r->should_handle_cookies = src->should_handle_cookies;
    r->allows_cellular = src->allows_cellular;
    return r;
}
static void *req_class_with_url(InaClass *cls, void *sel, void *url) {
    (void)sel;
    return request_new(cls, url);
}
static void *req_class_with_url_cache_timeout(InaClass *cls, void *sel,
                                              void *url, long cache_policy,
                                              double timeout) {
    (void)sel;
    InaRequest *r = request_new(cls, url);
    if (r) {
        r->cache_policy = cache_policy;
        r->timeout = timeout;
        r->timeout_explicit = 1;
    }
    return r;
}
static void *req_init(void *self, void *sel) {
    (void)sel;
    InaRequest *r = self;
    request_clear(r);
    request_defaults(r);
    return self;
}
static void *req_init_with_url(void *self, void *sel, void *url) {
    (void)sel;
    InaRequest *r = self;
    request_clear(r);
    request_defaults(r);
    set_obj(&r->url, url);
    return self;
}
static void *req_init_with_url_cache_timeout(void *self, void *sel, void *url,
                                             long cache_policy,
                                             double timeout) {
    req_init_with_url(self, sel, url);
    InaRequest *r = self;
    r->cache_policy = cache_policy;
    r->timeout = timeout;
    r->timeout_explicit = 1;
    return self;
}
static void *req_url(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->url;
}
static void *req_method(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->method;
}
static void *req_all_headers(void *self, void *sel) {
    (void)sel;
    InaRequest *r = self;
    if (r->header_count == 0) return NULL;
    void **keys = malloc((size_t)r->header_count * sizeof(void *));
    void **vals = malloc((size_t)r->header_count * sizeof(void *));
    for (long i = 0; i < r->header_count; i++) {
        keys[i] = r->headers[i].name;
        vals[i] = r->headers[i].value;
    }
    void *dict = ina_nsdictionary_new(keys, vals, r->header_count);
    free(keys); free(vals);
    return dict;
}
static void *req_value_for_header(void *self, void *sel, void *field) {
    (void)sel;
    if (!is_string_obj(field)) return NULL;
    InaRequest *r = self;
    long index = request_header_index(r, ina_nsstring_utf8(field));
    return index >= 0 ? r->headers[index].value : NULL;
}
static void *req_body(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->body;
}
static void *req_body_stream(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static double req_timeout(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->timeout;
}
static long req_cache_policy(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->cache_policy;
}
static int req_should_handle_cookies(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->should_handle_cookies;
}
static int req_allows_cellular(void *self, void *sel) {
    (void)sel; return ((InaRequest *)self)->allows_cellular;
}
static void *req_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone;
    return request_copy_internal(self, 0);
}
static void *req_mutable_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone;
    return request_copy_internal(self, 1);
}
static void req_dealloc(void *self, void *sel) {
    (void)sel;
    request_clear(self);
}
/* NSMutableURLRequest setters */
static void mutreq_set_url(void *self, void *sel, void *url) {
    (void)sel; set_obj(&((InaRequest *)self)->url, url);
}
static void mutreq_set_method(void *self, void *sel, void *method) {
    (void)sel;
    InaRequest *r = self;
    void *copy = is_string_obj(method) ? copy_str_obj(method)
                                       : new_str("GET");
    set_obj(&r->method, copy);
    release_obj(copy);
}
static void mutreq_set_value(void *self, void *sel, void *value, void *field) {
    (void)sel; request_header_set(self, field, value, 0);
}
static void mutreq_add_value(void *self, void *sel, void *value, void *field) {
    (void)sel; request_header_set(self, field, value, 1);
}
static void mutreq_set_all_headers(void *self, void *sel, void *fields) {
    (void)sel;
    InaRequest *r = self;
    for (long i = 0; i < r->header_count; i++) {
        release_obj(r->headers[i].name);
        release_obj(r->headers[i].value);
    }
    free(r->headers); r->headers = NULL;
    r->header_count = r->header_cap = 0;
    if (!fields) return;
    void *keys = msg0(fields, "allKeys");
    if (!keys) return;
    unsigned long count = imp_ulong(keys, "count");
    for (unsigned long i = 0; i < count; i++) {
        void *key = imp_at_index(keys, i);
        request_header_set(r, key, msg1(fields, "objectForKey:", key), 0);
    }
}
static void mutreq_set_body(void *self, void *sel, void *body) {
    (void)sel; set_obj(&((InaRequest *)self)->body, body);
}
static void mutreq_set_timeout(void *self, void *sel, double timeout) {
    (void)sel;
    InaRequest *r = self;
    r->timeout = timeout;
    r->timeout_explicit = 1;
}
static void mutreq_set_cache_policy(void *self, void *sel, long policy) {
    (void)sel; ((InaRequest *)self)->cache_policy = policy;
}
static void mutreq_set_cookies(void *self, void *sel, int handle) {
    (void)sel; ((InaRequest *)self)->should_handle_cookies = handle;
}
static void mutreq_set_cellular(void *self, void *sel, int allows) {
    (void)sel; ((InaRequest *)self)->allows_cellular = allows;
}

/* ---------------- NSURLResponse / NSHTTPURLResponse ---------------- */
static void response_clear(InaResponse *r) {
    release_obj(r->url); r->url = NULL;
    release_obj(r->mime_type); r->mime_type = NULL;
    release_obj(r->text_encoding); r->text_encoding = NULL;
    release_obj(r->header_fields); r->header_fields = NULL;
    release_obj(r->http_version); r->http_version = NULL;
    r->expected_length = -1;
    r->status_code = 0;
}
static char *trim_dup(const char *s, size_t len) {
    while (len && isspace((unsigned char)*s)) { s++; len--; }
    while (len && isspace((unsigned char)s[len - 1])) len--;
    char *out = malloc(len + 1);
    memcpy(out, s, len);
    out[len] = 0;
    return out;
}
/* Derive MIMEType / textEncodingName / expectedContentLength from the
   Content-Type and Content-Length header fields. */
static void response_derive_from_headers(InaResponse *r) {
    void *content_type = dict_value_ci(r->header_fields, "Content-Type");
    if (is_string_obj(content_type)) {
        const char *ct = ina_nsstring_utf8(content_type);
        const char *semi = strchr(ct, ';');
        char *mime = trim_dup(ct, semi ? (size_t)(semi - ct) : strlen(ct));
        if (*mime) {
            void *mime_obj = new_str(mime);
            set_obj(&r->mime_type, mime_obj);
            release_obj(mime_obj);
        }
        free(mime);
        const char *charset = semi ? strcasestr(semi, "charset=") : NULL;
        if (charset) {
            charset += strlen("charset=");
            while (*charset == ' ' || *charset == '"') charset++;
            size_t len = strcspn(charset, ";\" \t\r\n");
            char *enc = trim_dup(charset, len);
            if (*enc) {
                void *enc_obj = new_str(enc);
                set_obj(&r->text_encoding, enc_obj);
                release_obj(enc_obj);
            }
            free(enc);
        }
    }
    void *content_length = dict_value_ci(r->header_fields, "Content-Length");
    if (is_string_obj(content_length)) {
        char *end = NULL;
        long long value = strtoll(ina_nsstring_utf8(content_length),
                                  &end, 10);
        if (end != ina_nsstring_utf8(content_length) && value >= 0)
            r->expected_length = value;
    }
}
static void *response_new_http(void *url, long status, const char *version,
                               void *header_fields) {
    InaResponse *r = ina_alloc_object(&ina_def_NSHTTPURLResponse.cls);
    if (!r) return NULL;
    r->expected_length = -1;
    set_obj(&r->url, url);
    r->status_code = status;
    if (version) r->http_version = new_str(version);
    r->header_fields = copy_header_dict(header_fields);
    response_derive_from_headers(r);
    return r;
}
static void *resp_init(void *self, void *sel) {
    (void)sel;
    InaResponse *r = self;
    response_clear(r);
    return self;
}
static void *resp_init_with_url(void *self, void *sel, void *url,
                                void *mime, long long length, void *encoding) {
    (void)sel;
    InaResponse *r = self;
    response_clear(r);
    set_obj(&r->url, url);
    if (is_string_obj(mime)) {
        void *copy = copy_str_obj(mime);
        set_obj(&r->mime_type, copy);
        release_obj(copy);
    }
    r->expected_length = length;
    if (is_string_obj(encoding)) {
        void *copy = copy_str_obj(encoding);
        set_obj(&r->text_encoding, copy);
        release_obj(copy);
    }
    return self;
}
static void *http_resp_init(void *self, void *sel, void *url, long status,
                            void *version, void *fields) {
    (void)sel;
    InaResponse *r = self;
    response_clear(r);
    set_obj(&r->url, url);
    r->status_code = status;
    if (is_string_obj(version)) {
        void *copy = copy_str_obj(version);
        set_obj(&r->http_version, copy);
        release_obj(copy);
    }
    r->header_fields = copy_header_dict(fields);
    response_derive_from_headers(r);
    return self;
}
static void *resp_url(void *self, void *sel) {
    (void)sel; return ((InaResponse *)self)->url;
}
static void *resp_mime(void *self, void *sel) {
    (void)sel; return ((InaResponse *)self)->mime_type;
}
static long long resp_expected_length(void *self, void *sel) {
    (void)sel; return ((InaResponse *)self)->expected_length;
}
static void *resp_encoding(void *self, void *sel) {
    (void)sel; return ((InaResponse *)self)->text_encoding;
}
static void *resp_suggested_filename(void *self, void *sel) {
    (void)sel;
    const char *url = url_cstring(((InaResponse *)self)->url);
    const char *end = url + strcspn(url, "?#");
    const char *slash = NULL;
    for (const char *p = url; p < end; p++)
        if (*p == '/') slash = p;
    if (!slash || slash + 1 >= end) return new_str("unknown");
    char *name = trim_dup(slash + 1, (size_t)(end - slash - 1));
    void *result = new_str(*name ? name : "unknown");
    free(name);
    return result;
}
static void *resp_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone;
    InaResponse *src = self;
    InaResponse *r = ina_alloc_object(*(InaClass **)self);
    if (!r) return NULL;
    r->expected_length = src->expected_length;
    r->status_code = src->status_code;
    set_obj(&r->url, src->url);
    set_obj(&r->mime_type, src->mime_type);
    set_obj(&r->text_encoding, src->text_encoding);
    set_obj(&r->header_fields, src->header_fields);
    set_obj(&r->http_version, src->http_version);
    return r;
}
static void resp_dealloc(void *self, void *sel) {
    (void)sel;
    response_clear(self);
}
static long http_resp_status(void *self, void *sel) {
    (void)sel; return ((InaResponse *)self)->status_code;
}
static void *http_resp_all_headers(void *self, void *sel) {
    (void)sel;
    InaResponse *r = self;
    return r->header_fields ? r->header_fields
                            : ina_nsdictionary_new(NULL, NULL, 0);
}
static void *http_resp_value_for_header(void *self, void *sel, void *field) {
    (void)sel;
    if (!is_string_obj(field)) return NULL;
    return dict_value_ci(((InaResponse *)self)->header_fields,
                         ina_nsstring_utf8(field));
}
static void *http_resp_localized_status(InaClass *cls, void *sel, long status) {
    (void)cls; (void)sel;
    static const struct { long code; const char *text; } table[] = {
        {100, "Continue"}, {101, "Switching Protocols"},
        {200, "OK"}, {201, "Created"}, {202, "Accepted"},
        {203, "Non-Authoritative Information"}, {204, "No Content"},
        {205, "Reset Content"}, {206, "Partial Content"},
        {300, "Multiple Choices"}, {301, "Moved Permanently"},
        {302, "Found"}, {303, "See Other"}, {304, "Not Modified"},
        {307, "Temporary Redirect"}, {308, "Permanent Redirect"},
        {400, "Bad Request"}, {401, "Unauthorized"},
        {403, "Forbidden"}, {404, "Not Found"},
        {405, "Method Not Allowed"}, {406, "Not Acceptable"},
        {408, "Request Timeout"}, {409, "Conflict"}, {410, "Gone"},
        {411, "Length Required"}, {413, "Payload Too Large"},
        {414, "URI Too Long"}, {415, "Unsupported Media Type"},
        {418, "I'm a teapot"}, {422, "Unprocessable Entity"},
        {425, "Too Early"}, {426, "Upgrade Required"},
        {428, "Precondition Required"}, {429, "Too Many Requests"},
        {431, "Request Header Fields Too Large"},
        {451, "Unavailable For Legal Reasons"},
        {500, "Internal Server Error"}, {501, "Not Implemented"},
        {502, "Bad Gateway"}, {503, "Service Unavailable"},
        {504, "Gateway Timeout"}, {505, "HTTP Version Not Supported"},
    };
    for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
        if (table[i].code == status) return new_str(table[i].text);
    return new_str("Unknown");
}

/* ---------------- NSURLSessionConfiguration ---------------- */
static void config_defaults(InaConfig *c) {
    c->timeout_for_request = 60.0;
    c->timeout_for_resource = 604800.0; /* 7 days */
    c->should_set_cookies = 1;
    c->cookie_accept_policy = 0; /* Always */
    c->cache_policy = 0;
    c->allows_cellular = 1;
    c->waits_for_connectivity = 0;
    c->max_connections_per_host = -1; /* system default */
    c->discretionary = 0;
    c->ephemeral = 0;
}
static void config_clear(InaConfig *c) {
    release_obj(c->identifier); c->identifier = NULL;
    release_obj(c->additional_headers); c->additional_headers = NULL;
}
static void *config_new(void) {
    InaConfig *c = ina_alloc_object(&ina_def_NSURLSessionConfiguration.cls);
    if (c) config_defaults(c);
    return c;
}
static void *config_copy_internal(void *obj) {
    InaConfig *src = obj;
    InaConfig *c = config_new();
    if (!c) return NULL;
    *c = *src; /* scalar fields; object fields re-owned below */
    c->isa = src->isa;
    c->identifier = copy_str_obj(src->identifier);
    c->additional_headers = src->additional_headers
        ? copy_header_dict(src->additional_headers) : NULL;
    return c;
}
static void *cfg_class_default(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return config_new();
}
static void *cfg_class_ephemeral(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    InaConfig *c = config_new();
    if (c) c->ephemeral = 1;
    return c;
}
static void *cfg_class_background(InaClass *cls, void *sel, void *identifier) {
    (void)cls; (void)sel;
    InaConfig *c = config_new();
    if (c && is_string_obj(identifier))
        c->identifier = copy_str_obj(identifier);
    return c;
}
static void *cfg_init(void *self, void *sel) {
    (void)sel;
    InaConfig *c = self;
    config_clear(c);
    config_defaults(c);
    return self;
}
static void *cfg_identifier(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->identifier;
}
static double cfg_timeout_request(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->timeout_for_request;
}
static void cfg_set_timeout_request(void *self, void *sel, double v) {
    (void)sel; ((InaConfig *)self)->timeout_for_request = v;
}
static double cfg_timeout_resource(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->timeout_for_resource;
}
static void cfg_set_timeout_resource(void *self, void *sel, double v) {
    (void)sel; ((InaConfig *)self)->timeout_for_resource = v;
}
static void *cfg_additional_headers(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->additional_headers;
}
static void cfg_set_additional_headers(void *self, void *sel, void *headers) {
    (void)sel;
    InaConfig *c = self;
    void *copy = headers ? copy_header_dict(headers) : NULL;
    set_obj(&c->additional_headers, copy);
    release_obj(copy);
}
static int cfg_should_set_cookies(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->should_set_cookies;
}
static void cfg_set_should_set_cookies(void *self, void *sel, int v) {
    (void)sel; ((InaConfig *)self)->should_set_cookies = v;
}
static long cfg_cookie_policy(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->cookie_accept_policy;
}
static void cfg_set_cookie_policy(void *self, void *sel, long v) {
    (void)sel; ((InaConfig *)self)->cookie_accept_policy = v;
}
static long cfg_cache_policy(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->cache_policy;
}
static void cfg_set_cache_policy(void *self, void *sel, long v) {
    (void)sel; ((InaConfig *)self)->cache_policy = v;
}
static int cfg_allows_cellular(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->allows_cellular;
}
static void cfg_set_allows_cellular(void *self, void *sel, int v) {
    (void)sel; ((InaConfig *)self)->allows_cellular = v;
}
static int cfg_waits(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->waits_for_connectivity;
}
static void cfg_set_waits(void *self, void *sel, int v) {
    (void)sel; ((InaConfig *)self)->waits_for_connectivity = v;
}
static long cfg_max_connections(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->max_connections_per_host;
}
static void cfg_set_max_connections(void *self, void *sel, long v) {
    (void)sel; ((InaConfig *)self)->max_connections_per_host = v;
}
static int cfg_discretionary(void *self, void *sel) {
    (void)sel; return ((InaConfig *)self)->discretionary;
}
static void cfg_set_discretionary(void *self, void *sel, int v) {
    (void)sel; ((InaConfig *)self)->discretionary = v;
}
static void *cfg_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone;
    return config_copy_internal(self);
}
static void cfg_dealloc(void *self, void *sel) {
    (void)sel;
    config_clear(self);
}

/* ---------------- host libcurl via dlopen (minimal ABI) ----------------
   Option/info numbers are libcurl's stable public ABI values,
   declared here so no curl header is included and nothing links
   against libcurl. Only the entry points used below are resolved. */
#define INA_CURLOPT_WRITEDATA        10001
#define INA_CURLOPT_URL              10002
#define INA_CURLOPT_ERRORBUFFER      10010
#define INA_CURLOPT_WRITEFUNCTION    20011
#define INA_CURLOPT_TIMEOUT_MS       155
#define INA_CURLOPT_CONNECTTIMEOUT_MS 156
#define INA_CURLOPT_POSTFIELDS       10015
#define INA_CURLOPT_USERAGENT        10018
#define INA_CURLOPT_HTTPHEADER       10023
#define INA_CURLOPT_HEADERDATA       10029
#define INA_CURLOPT_COOKIEFILE       10031
#define INA_CURLOPT_CUSTOMREQUEST    10036
#define INA_CURLOPT_NOPROGRESS       43
#define INA_CURLOPT_NOBODY           44
#define INA_CURLOPT_HTTPGET          80
#define INA_CURLOPT_POST             47
#define INA_CURLOPT_FOLLOWLOCATION   52
#define INA_CURLOPT_POSTFIELDSIZE    60
#define INA_CURLOPT_SSL_VERIFYPEER   64
#define INA_CURLOPT_CAINFO           10065
#define INA_CURLOPT_MAXREDIRS        68
#define INA_CURLOPT_SSL_VERIFYHOST   81
#define INA_CURLOPT_CAPATH           10097
#define INA_CURLOPT_ACCEPT_ENCODING  10102
#define INA_CURLOPT_NOSIGNAL         172
#define INA_CURLOPT_PROTOCOLS        181
#define INA_CURLOPT_REDIR_PROTOCOLS  182
#define INA_CURLOPT_XFERINFODATA     10057
#define INA_CURLOPT_XFERINFOFUNCTION 20219
#define INA_CURLOPT_HEADERFUNCTION   20079
#define INA_CURLINFO_EFFECTIVE_URL   (0x100000 + 1)
#define INA_CURLINFO_RESPONSE_CODE   (0x200000 + 2)
#define INA_CURLPROTO_HTTP           (1L << 0)
#define INA_CURLPROTO_HTTPS          (1L << 1)
#define INA_CURL_GLOBAL_DEFAULT      3L
#define INA_CURLE_OK                 0
#define INA_CURLE_ABORTED_BY_CALLBACK 42

struct InaCurlSlist { char *data; struct InaCurlSlist *next; };
typedef size_t (*InaCurlWriteFn)(void *, size_t, size_t, void *);
typedef int (*InaCurlProgressFn)(void *, long long, long long,
                                 long long, long long);
static struct {
    int (*global_init)(long);
    void *(*easy_init)(void);
    int (*easy_setopt)(void *, int, ...);
    int (*easy_perform)(void *);
    int (*easy_getinfo)(void *, int, ...);
    void (*easy_cleanup)(void *);
    struct InaCurlSlist *(*slist_append)(struct InaCurlSlist *,
                                         const char *);
    void (*slist_free_all)(struct InaCurlSlist *);
    const char *(*easy_strerror)(int);
    const char *(*version)(void);
    int available;
    char load_error[256];
} curl_api;
static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void curl_load(void) {
    static const char *names[] = {
        "libcurl.so.4", "libcurl.so", "libcurl-gnutls.so.4",
        "libcurl.4.dylib", NULL
    };
    void *handle = NULL;
    const char *last_error = NULL;
    for (int i = 0; names[i] && !handle; i++) {
        handle = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (!handle) last_error = dlerror();
    }
    if (!handle) {
        snprintf(curl_api.load_error, sizeof(curl_api.load_error),
                 "host libcurl not found via dlopen: %s",
                 last_error ? last_error : "unknown error");
        return;
    }
#define INA_CURL_SYM(field, name)                                     \
    do {                                                              \
        *(void **)&curl_api.field = dlsym(handle, name);              \
        if (!curl_api.field) {                                        \
            snprintf(curl_api.load_error, sizeof(curl_api.load_error),\
                     "host libcurl is missing %s", name);             \
            return;                                                   \
        }                                                             \
    } while (0)
    INA_CURL_SYM(global_init, "curl_global_init");
    INA_CURL_SYM(easy_init, "curl_easy_init");
    INA_CURL_SYM(easy_setopt, "curl_easy_setopt");
    INA_CURL_SYM(easy_perform, "curl_easy_perform");
    INA_CURL_SYM(easy_getinfo, "curl_easy_getinfo");
    INA_CURL_SYM(easy_cleanup, "curl_easy_cleanup");
    INA_CURL_SYM(slist_append, "curl_slist_append");
    INA_CURL_SYM(slist_free_all, "curl_slist_free_all");
    INA_CURL_SYM(easy_strerror, "curl_easy_strerror");
    INA_CURL_SYM(version, "curl_version");
#undef INA_CURL_SYM
    int rc = curl_api.global_init(INA_CURL_GLOBAL_DEFAULT);
    if (rc != INA_CURLE_OK) {
        snprintf(curl_api.load_error, sizeof(curl_api.load_error),
                 "curl_global_init failed (%d)", rc);
        return;
    }
    curl_api.available = 1;
}
int ina_network_curl_available(void) {
    pthread_once(&curl_once, curl_load);
    return curl_api.available;
}
const char *ina_network_curl_version(void) {
    pthread_once(&curl_once, curl_load);
    return curl_api.available ? curl_api.version() : NULL;
}

/* ---------------- transfer ---------------- */
#define INA_MAX_BODY_BYTES (256LL * 1024 * 1024)
#define INA_MAX_HEADER_BYTES (1024 * 1024)
struct InaBuffer { char *data; size_t len, cap; int overflow; };
static int buffer_append(struct InaBuffer *b, const void *data, size_t len,
                         size_t limit) {
    if (b->len + len > limit) { b->overflow = 1; return 0; }
    if (b->len + len + 1 > b->cap) {
        size_t cap = b->cap ? b->cap : 8192;
        while (cap < b->len + len + 1) cap *= 2;
        char *grown = realloc(b->data, cap);
        if (!grown) { b->overflow = 1; return 0; }
        b->data = grown;
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = 0;
    return 1;
}
struct InaTransfer {
    InaTask *task;
    struct InaBuffer body;
    struct InaBuffer headers;
};
static size_t transfer_write(void *ptr, size_t size, size_t nmemb,
                             void *userdata) {
    struct InaTransfer *t = userdata;
    size_t len = size * nmemb;
    if (!buffer_append(&t->body, ptr, len, (size_t)INA_MAX_BODY_BYTES))
        return 0;
    __atomic_store_n(&t->task->bytes_received, (long long)t->body.len,
                     __ATOMIC_SEQ_CST);
    return len;
}
static size_t transfer_header(void *ptr, size_t size, size_t nmemb,
                              void *userdata) {
    struct InaTransfer *t = userdata;
    size_t len = size * nmemb;
    /* A new status line (redirect hop, 100-continue, CONNECT) starts a
       fresh header block; only the final block is reported. */
    if (len >= 5 && !memcmp(ptr, "HTTP/", 5)) {
        t->headers.len = 0;
        if (t->headers.data) t->headers.data[0] = 0;
        t->headers.overflow = 0;
    }
    if (!buffer_append(&t->headers, ptr, len, INA_MAX_HEADER_BYTES))
        return 0;
    return len;
}
static int transfer_progress(void *userdata, long long dl_total,
                             long long dl_now, long long ul_total,
                             long long ul_now) {
    (void)dl_total; (void)dl_now; (void)ul_total; (void)ul_now;
    struct InaTransfer *t = userdata;
    return __atomic_load_n(&t->task->cancelled, __ATOMIC_SEQ_CST) ? 1 : 0;
}
/* Parse the final header block into status/version/header dictionary.
   Duplicate fields are combined with ", " (including Set-Cookie). */
static void parse_headers(const char *raw, long *status_out,
                          char *version_out, size_t version_size,
                          void **dict_out) {
    *status_out = 0;
    if (version_size) version_out[0] = 0;
    void *keys[256];
    void *vals[256];
    char *names[256];
    char *values[256];
    long n = 0;
    const char *line = raw ? raw : "";
    int first = 1;
    while (*line) {
        const char *eol = strchr(line, '\n');
        size_t len = eol ? (size_t)(eol - line) : strlen(line);
        while (len && (line[len - 1] == '\r' || line[len - 1] == '\n'))
            len--;
        if (first) {
            first = 0;
            if (len >= 5 && !memcmp(line, "HTTP/", 5)) {
                const char *space = memchr(line, ' ', len);
                if (space) {
                    size_t vlen = (size_t)(space - line);
                    if (vlen >= version_size) vlen = version_size - 1;
                    memcpy(version_out, line, vlen);
                    version_out[vlen] = 0;
                    *status_out = strtol(space + 1, NULL, 10);
                }
            }
        } else if (len > 0) {
            const char *colon = memchr(line, ':', len);
            if (colon && colon != line) {
                char *name = trim_dup(line, (size_t)(colon - line));
                char *value = trim_dup(colon + 1,
                                       len - (size_t)(colon - line) - 1);
                long found = -1;
                for (long i = 0; i < n; i++)
                    if (!strcasecmp(names[i], name)) { found = i; break; }
                if (found >= 0) {
                    size_t size = strlen(values[found]) + strlen(value) + 3;
                    char *joined = malloc(size);
                    snprintf(joined, size, "%s, %s", values[found], value);
                    free(values[found]);
                    values[found] = joined;
                    free(name);
                    free(value);
                } else if (n < 256) {
                    names[n] = name;
                    values[n] = value;
                    n++;
                } else {
                    free(name);
                    free(value);
                }
            }
        }
        if (!eol) break;
        line = eol + 1;
    }
    for (long i = 0; i < n; i++) {
        keys[i] = new_str(names[i]);
        vals[i] = new_str(values[i]);
        free(names[i]);
        free(values[i]);
    }
    *dict_out = ina_nsdictionary_new(keys, vals, n);
}
static long ns_error_for_curl(int curl_code) {
    switch (curl_code) {
    case 1: return -1002;  /* unsupported protocol */
    case 3: return -1000;  /* malformed URL */
    case 5: case 6: return -1003; /* cannot find host / proxy */
    case 7: return -1004;  /* cannot connect */
    case 9: return -1013;  /* access denied */
    case 28: return -1001; /* timed out */
    case 35: case 58: case 59: return -1200; /* secure connection */
    case 47: return -1007; /* too many redirects */
    case 60: case 77: case 83: return -1202; /* certificate untrusted */
    default: return -1005; /* network connection lost / transport */
    }
}
static struct InaCurlSlist *append_header(struct InaCurlSlist *list,
                                          const char *name,
                                          const char *value) {
    size_t size = strlen(name) + strlen(value) + 4;
    char *line = malloc(size);
    /* "Name;" sends an empty value; "Name:" would delete the header. */
    if (*value) snprintf(line, size, "%s: %s", name, value);
    else snprintf(line, size, "%s;", name);
    struct InaCurlSlist *grown = curl_api.slist_append(list, line);
    free(line);
    return grown ? grown : list;
}
static void perform_fetch(InaTask *task, void **out_data,
                          void **out_response, void **out_error) {
    *out_data = NULL;
    *out_response = NULL;
    *out_error = NULL;
    InaRequest *request = task->original_request;
    InaSession *session = task->session;
    InaConfig *config = session ? session->config : NULL;
    const char *url = request ? url_cstring(request->url) : "";
    char *url_copy = strdup(url);

    const char *scheme_end = strstr(url_copy, "://");
    int is_http = scheme_end &&
        ((size_t)(scheme_end - url_copy) == 4 &&
         !strncasecmp(url_copy, "http", 4));
    int is_https = scheme_end &&
        ((size_t)(scheme_end - url_copy) == 5 &&
         !strncasecmp(url_copy, "https", 5));
    if (!*url_copy || !scheme_end || !scheme_end[3] ||
        scheme_end[3] == '/' || scheme_end[3] == '?' ||
        scheme_end[3] == '#') {
        *out_error = make_error(-1000, "The URL is invalid.", url_copy);
        free(url_copy);
        return;
    }
    if (!is_http && !is_https) {
        *out_error = make_error(-1002, "The URL scheme is not supported.",
                                url_copy);
        free(url_copy);
        return;
    }
    if (!ina_network_curl_available()) {
        char description[512];
        snprintf(description, sizeof(description),
                 "The network transport is unavailable: %s",
                 curl_api.load_error);
        *out_error = make_error(-1005, description, url_copy);
        free(url_copy);
        return;
    }
    void *curl = curl_api.easy_init();
    if (!curl) {
        *out_error = make_error(-1005,
                                "The network transport could not start.",
                                url_copy);
        free(url_copy);
        return;
    }

    struct InaTransfer transfer = { .task = task };
    char error_buffer[256] = {0};
    const char *method = request->method
        ? ina_nsstring_utf8(request->method) : "GET";
    const void *body_bytes = NULL;
    unsigned long body_len = 0;
    data_bytes_len(request->body, &body_bytes, &body_len);
    int is_head = !strcasecmp(method, "HEAD");
    int is_get = !strcasecmp(method, "GET");

    curl_api.easy_setopt(curl, INA_CURLOPT_URL, url_copy);
    curl_api.easy_setopt(curl, INA_CURLOPT_WRITEFUNCTION, transfer_write);
    curl_api.easy_setopt(curl, INA_CURLOPT_WRITEDATA, &transfer);
    curl_api.easy_setopt(curl, INA_CURLOPT_HEADERFUNCTION, transfer_header);
    curl_api.easy_setopt(curl, INA_CURLOPT_HEADERDATA, &transfer);
    curl_api.easy_setopt(curl, INA_CURLOPT_ERRORBUFFER, error_buffer);
    curl_api.easy_setopt(curl, INA_CURLOPT_NOSIGNAL, 1L);
    curl_api.easy_setopt(curl, INA_CURLOPT_NOPROGRESS, 0L);
    curl_api.easy_setopt(curl, INA_CURLOPT_XFERINFOFUNCTION,
                         transfer_progress);
    curl_api.easy_setopt(curl, INA_CURLOPT_XFERINFODATA, &transfer);
    curl_api.easy_setopt(curl, INA_CURLOPT_FOLLOWLOCATION, 1L);
    curl_api.easy_setopt(curl, INA_CURLOPT_MAXREDIRS, 20L);
    /* Optional on newer libcurl; scheme is also validated above. */
    curl_api.easy_setopt(curl, INA_CURLOPT_PROTOCOLS,
                         INA_CURLPROTO_HTTP | INA_CURLPROTO_HTTPS);
    curl_api.easy_setopt(curl, INA_CURLOPT_REDIR_PROTOCOLS,
                         INA_CURLPROTO_HTTP | INA_CURLPROTO_HTTPS);
    curl_api.easy_setopt(curl, INA_CURLOPT_SSL_VERIFYPEER, 1L);
    curl_api.easy_setopt(curl, INA_CURLOPT_SSL_VERIFYHOST, 2L);
    const char *ca_bundle = getenv("INA_CA_BUNDLE");
    if (ca_bundle && *ca_bundle) {
        curl_api.easy_setopt(curl, INA_CURLOPT_CAINFO, ca_bundle);
    } else if (access("/etc/ssl/certs/ca-certificates.crt", F_OK) == 0) {
        curl_api.easy_setopt(curl, INA_CURLOPT_CAINFO,
                             "/etc/ssl/certs/ca-certificates.crt");
    } else if (access("/system/etc/security/cacerts", F_OK) == 0) {
        curl_api.easy_setopt(curl, INA_CURLOPT_CAPATH,
                             "/system/etc/security/cacerts");
    }

    /* Timeout: an explicit request timeout wins, else the
       configuration's request timeout; the resource timeout caps the
       total. Applied as a total transfer timeout (libcurl has no
       idle-timeout equivalent at sub-second granularity). */
    double timeout = (request->timeout_explicit && request->timeout > 0)
        ? request->timeout
        : (config ? config->timeout_for_request : 60.0);
    double resource = config ? config->timeout_for_resource : 0;
    if (resource > 0 && (timeout <= 0 || resource < timeout))
        timeout = resource;
    if (timeout > 0) {
        long timeout_ms = (long)(timeout * 1000.0);
        if (timeout_ms < 1) timeout_ms = 1;
        curl_api.easy_setopt(curl, INA_CURLOPT_TIMEOUT_MS, timeout_ms);
        long connect_ms = timeout_ms < 60000 ? timeout_ms : 60000;
        curl_api.easy_setopt(curl, INA_CURLOPT_CONNECTTIMEOUT_MS,
                             connect_ms);
    }

    int cookies = request->should_handle_cookies &&
        (!config || (config->should_set_cookies &&
                     config->cookie_accept_policy != 1));
    if (cookies)
        curl_api.easy_setopt(curl, INA_CURLOPT_COOKIEFILE, "");

    /* Headers: configuration additional headers first (request wins),
       then request headers. */
    struct InaCurlSlist *header_list = NULL;
    int has_user_agent = 0, has_accept_encoding = 0, has_expect = 0;
    if (config && config->additional_headers) {
        void *keys = msg0(config->additional_headers, "allKeys");
        if (keys) {
            unsigned long count = imp_ulong(keys, "count");
            for (unsigned long i = 0; i < count; i++) {
                void *key = imp_at_index(keys, i);
                void *value = msg1(config->additional_headers,
                                   "objectForKey:", key);
                if (!is_string_obj(key) || !is_string_obj(value)) continue;
                const char *name = ina_nsstring_utf8(key);
                if (request_header_index(request, name) >= 0) continue;
                header_list = append_header(header_list, name,
                                            ina_nsstring_utf8(value));
                if (!strcasecmp(name, "User-Agent")) has_user_agent = 1;
                if (!strcasecmp(name, "Accept-Encoding"))
                    has_accept_encoding = 1;
                if (!strcasecmp(name, "Expect")) has_expect = 1;
            }
        }
    }
    for (long i = 0; i < request->header_count; i++) {
        const char *name = ina_nsstring_utf8(request->headers[i].name);
        header_list = append_header(
            header_list, name,
            ina_nsstring_utf8(request->headers[i].value));
        if (!strcasecmp(name, "User-Agent")) has_user_agent = 1;
        if (!strcasecmp(name, "Accept-Encoding")) has_accept_encoding = 1;
        if (!strcasecmp(name, "Expect")) has_expect = 1;
    }
    if (!has_expect) {
        /* "Expect:" is curl's deletion form: suppress the automatic
           Expect: 100-continue libcurl adds for large bodies, which
           NSURLSession does not send by default. */
        struct InaCurlSlist *grown =
            curl_api.slist_append(header_list, "Expect:");
        if (grown) header_list = grown;
    }
    if (header_list)
        curl_api.easy_setopt(curl, INA_CURLOPT_HTTPHEADER, header_list);
    if (!has_user_agent)
        curl_api.easy_setopt(curl, INA_CURLOPT_USERAGENT,
                             "ina-network/1.0");
    if (!has_accept_encoding)
        curl_api.easy_setopt(curl, INA_CURLOPT_ACCEPT_ENCODING, "");

    if (is_head) {
        curl_api.easy_setopt(curl, INA_CURLOPT_NOBODY, 1L);
    } else if (is_get && !request->body) {
        curl_api.easy_setopt(curl, INA_CURLOPT_HTTPGET, 1L);
    } else {
        curl_api.easy_setopt(curl, INA_CURLOPT_CUSTOMREQUEST, method);
        int sends_body = request->body || !strcasecmp(method, "POST") ||
            !strcasecmp(method, "PUT") || !strcasecmp(method, "PATCH");
        if (sends_body) {
            curl_api.easy_setopt(curl, INA_CURLOPT_POSTFIELDS,
                                 body_bytes ? body_bytes : (const void *)"");
            curl_api.easy_setopt(curl, INA_CURLOPT_POSTFIELDSIZE,
                                 (long)body_len);
        }
    }
    __atomic_store_n(&task->bytes_expected_send, (long long)body_len,
                     __ATOMIC_SEQ_CST);

    int curl_code = curl_api.easy_perform(curl);
    long status = 0;
    char *effective_url = NULL;
    curl_api.easy_getinfo(curl, INA_CURLINFO_RESPONSE_CODE, &status);
    curl_api.easy_getinfo(curl, INA_CURLINFO_EFFECTIVE_URL, &effective_url);
    char *effective_copy = effective_url ? strdup(effective_url) : NULL;
    if (header_list) curl_api.slist_free_all(header_list);
    curl_api.easy_cleanup(curl);

    long parsed_status = 0;
    char version[32];
    void *header_dict = NULL;
    parse_headers(transfer.headers.data, &parsed_status, version,
                  sizeof(version), &header_dict);
    if (parsed_status > 0) status = parsed_status;
    const char *final_url = effective_copy && *effective_copy
        ? effective_copy : url_copy;
    void *response = NULL;
    if (status > 0) {
        response = response_new_http(make_url(final_url), status,
                                     version[0] ? version : NULL,
                                     header_dict);
        __atomic_store_n(&task->bytes_expected_receive,
                         ((InaResponse *)response)->expected_length,
                         __ATOMIC_SEQ_CST);
    }
    if (effective_copy && strcmp(effective_copy, url_copy)) {
        void *current = request_copy_internal(request, 1);
        set_obj(&((InaRequest *)current)->url, make_url(effective_copy));
        /* currentRequest is reported as an immutable copy by its
           getter, so storing the mutable copy here is fine. */
        pthread_mutex_lock(&task->mutex);
        set_obj(&task->current_request, current);
        pthread_mutex_unlock(&task->mutex);
        release_obj(current);
    }
    __atomic_store_n(&task->bytes_received, (long long)transfer.body.len,
                     __ATOMIC_SEQ_CST);
    if (curl_code == INA_CURLE_OK || status > 0)
        __atomic_store_n(&task->bytes_sent, (long long)body_len,
                         __ATOMIC_SEQ_CST);

    int cancelled = __atomic_load_n(&task->cancelled, __ATOMIC_SEQ_CST);
    if (cancelled || curl_code == INA_CURLE_ABORTED_BY_CALLBACK) {
        if (transfer.body.overflow) {
            *out_error = make_error(
                -1103, "The response data exceeded the maximum size.",
                url_copy);
        } else if (transfer.headers.overflow) {
            *out_error = make_error(-1011,
                                    "The response headers were too large.",
                                    url_copy);
        } else {
            *out_error = make_error(-999, "The request was cancelled.",
                                    url_copy);
        }
        *out_response = response;
    } else if (curl_code != INA_CURLE_OK) {
        const char *detail = error_buffer[0] ? error_buffer
                                             : curl_api.easy_strerror(curl_code);
        char description[640];
        if (curl_code == 28)
            snprintf(description, sizeof(description),
                     "The request timed out. (%s)", detail);
        else
            snprintf(description, sizeof(description), "%s (curl %d)",
                     detail, curl_code);
        *out_error = make_error(ns_error_for_curl(curl_code), description,
                                url_copy);
        *out_response = response; /* may be NULL; partial data dropped */
    } else if (status <= 0) {
        *out_error = make_error(-1011,
                                "The server returned an invalid response.",
                                url_copy);
    } else {
        /* Any HTTP status, including 4xx/5xx, is a successful
           transfer: data and response are delivered, error is nil. */
        *out_data = ina_nsdata_new(transfer.body.data,
                                   (long)transfer.body.len);
        *out_response = response;
    }
    free(transfer.body.data);
    free(transfer.headers.data);
    free(effective_copy);
    free(url_copy);
}

/* ---------------- NSURLSession / NSURLSessionTask ---------------- */
static unsigned long next_task_identifier;

static void session_lock(InaSession *s) {
    if (s && s->mutex_ready) pthread_mutex_lock(&s->mutex);
}
static void session_unlock(InaSession *s) {
    if (s && s->mutex_ready) pthread_mutex_unlock(&s->mutex);
}
static void session_add_task(InaSession *s, InaTask *task) {
    session_lock(s);
    if (s->task_count == s->task_cap) {
        s->task_cap = s->task_cap ? s->task_cap * 2 : 8;
        s->tasks = realloc(s->tasks, (size_t)s->task_cap * sizeof(void *));
    }
    s->tasks[s->task_count++] = retain_obj(task);
    session_unlock(s);
}
static void session_remove_task(InaSession *s, InaTask *task) {
    if (!s) return;
    int found = 0;
    session_lock(s);
    for (long i = 0; i < s->task_count; i++) {
        if (s->tasks[i] == task) {
            memmove(&s->tasks[i], &s->tasks[i + 1],
                    (size_t)(s->task_count - i - 1) * sizeof(void *));
            s->task_count--;
            found = 1;
            break;
        }
    }
    if (s->finish_pending && s->task_count == 0) s->invalidated = 1;
    session_unlock(s);
    if (found) release_obj(task);
}
static void *session_new(void *config, void *delegate, void *queue,
                         int shared) {
    InaSession *s = ina_alloc_object(&ina_def_NSURLSession.cls);
    if (!s) return NULL;
    pthread_mutex_init(&s->mutex, NULL);
    s->mutex_ready = 1;
    s->config = config ? config_copy_internal(config) : config_new();
    s->delegate = delegate; /* not retained: avoids delegate cycles */
    set_obj(&s->queue, queue);
    s->shared = shared;
    return s;
}
static void *session_shared_singleton;
static pthread_mutex_t session_shared_mutex = PTHREAD_MUTEX_INITIALIZER;
static void *sess_class_shared(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    pthread_mutex_lock(&session_shared_mutex);
    if (!session_shared_singleton)
        session_shared_singleton = session_new(NULL, NULL, NULL, 1);
    void *result = session_shared_singleton;
    pthread_mutex_unlock(&session_shared_mutex);
    return result;
}
static void *sess_class_with_config(InaClass *cls, void *sel, void *config) {
    (void)cls; (void)sel;
    return session_new(config, NULL, NULL, 0);
}
static void *sess_class_with_config_delegate_queue(InaClass *cls, void *sel,
                                                   void *config,
                                                   void *delegate,
                                                   void *queue) {
    (void)cls; (void)sel;
    return session_new(config, delegate, queue, 0);
}
static void *sess_init(void *self, void *sel) {
    (void)sel;
    InaSession *s = self;
    if (!s->mutex_ready) {
        pthread_mutex_init(&s->mutex, NULL);
        s->mutex_ready = 1;
        if (!s->config) s->config = config_new();
    }
    return self;
}
static void *sess_init_with_config(void *self, void *sel, void *config,
                                   void *delegate, void *queue) {
    (void)sel;
    InaSession *s = self;
    sess_init(self, sel);
    void *copy = config ? config_copy_internal(config) : config_new();
    set_obj(&s->config, copy);
    release_obj(copy);
    s->delegate = delegate;
    set_obj(&s->queue, queue);
    return self;
}
static void *sess_configuration(void *self, void *sel) {
    (void)sel;
    InaSession *s = self;
    return s->config ? config_copy_internal(s->config) : config_new();
}
static void *sess_delegate(void *self, void *sel) {
    (void)sel; return ((InaSession *)self)->delegate;
}
static void *sess_delegate_queue(void *self, void *sel) {
    (void)sel; return ((InaSession *)self)->queue;
}
static void *sess_description(void *self, void *sel) {
    (void)sel; return ((InaSession *)self)->description;
}
static void sess_set_description(void *self, void *sel, void *description) {
    (void)sel;
    InaSession *s = self;
    void *copy = copy_str_obj(description);
    set_obj(&s->description, copy);
    release_obj(copy);
}
static void *task_new(InaSession *session, void *request_copy,
                      void *completion) {
    InaTask *task = ina_alloc_object(&ina_def_NSURLSessionDataTask.cls);
    if (!task) {
        release_obj(request_copy);
        return NULL;
    }
    pthread_mutex_init(&task->mutex, NULL);
    task->identifier =
        __atomic_add_fetch(&next_task_identifier, 1, __ATOMIC_SEQ_CST);
    task->state = 1; /* suspended until -resume */
    task->bytes_expected_receive = -1;
    task->priority = 0.5f;
    set_obj(&task->session, session);
    task->original_request = request_copy; /* takes ownership */
    task->current_request = request_copy_internal(request_copy, 0);
    const void *body_bytes = NULL;
    unsigned long body_len = 0;
    data_bytes_len(((InaRequest *)request_copy)->body,
                   &body_bytes, &body_len);
    task->bytes_expected_send = (long long)body_len;
    task->completion = net_block_copy(completion);
    session_lock(session);
    if (session->invalidated || session->finish_pending)
        task->invalid_session = 1;
    session_unlock(session);
    if (!task->invalid_session) session_add_task(session, task);
    return task;
}
static void *sess_data_task_with_request(void *self, void *sel,
                                         void *request, void *completion) {
    (void)sel;
    void *copy = request ? request_copy_internal(request, 0)
                         : request_new(&ina_def_NSURLRequest.cls, NULL);
    return task_new(self, copy, completion);
}
static void *sess_data_task_with_url(void *self, void *sel, void *url,
                                     void *completion) {
    (void)sel;
    void *request = request_new(&ina_def_NSURLRequest.cls, url);
    return task_new(self, request, completion);
}
static void *sess_data_task_request_no_handler(void *self, void *sel,
                                               void *request) {
    return sess_data_task_with_request(self, sel, request, NULL);
}
static void *sess_data_task_url_no_handler(void *self, void *sel, void *url) {
    return sess_data_task_with_url(self, sel, url, NULL);
}
static void sess_get_all_tasks(void *self, void *sel, void *block) {
    (void)sel;
    if (!block) return;
    InaSession *s = self;
    session_lock(s);
    long count = s->task_count;
    void **items = malloc((size_t)(count ? count : 1) * sizeof(void *));
    for (long i = 0; i < count; i++) items[i] = s->tasks[i];
    session_unlock(s);
    void *array = ina_nsarray_new(items, count);
    free(items);
    void *copy = net_block_copy(block);
    struct InaBlock *b = copy;
    ((void (*)(void *, void *))b->invoke)(b, array);
    net_block_release(copy);
}
static void sess_finish_tasks_and_invalidate(void *self, void *sel) {
    (void)sel;
    InaSession *s = self;
    if (s->shared) return;
    session_lock(s);
    s->finish_pending = 1;
    if (s->task_count == 0) s->invalidated = 1;
    session_unlock(s);
}
static void task_cancel_internal(InaTask *task);
static void sess_invalidate_and_cancel(void *self, void *sel) {
    (void)sel;
    InaSession *s = self;
    if (s->shared) return;
    session_lock(s);
    s->invalidated = 1;
    long count = s->task_count;
    void **items = malloc((size_t)(count ? count : 1) * sizeof(void *));
    for (long i = 0; i < count; i++) items[i] = retain_obj(s->tasks[i]);
    session_unlock(s);
    for (long i = 0; i < count; i++) {
        task_cancel_internal(items[i]);
        release_obj(items[i]);
    }
    free(items);
}
static void sess_reset(void *self, void *sel, void *block) {
    (void)self; (void)sel;
    /* No cache or persistent cookie storage to clear in this subset. */
    invoke_void_block(block);
}
static void sess_flush(void *self, void *sel, void *block) {
    (void)self; (void)sel;
    invoke_void_block(block);
}
static void sess_dealloc(void *self, void *sel) {
    (void)sel;
    InaSession *s = self;
    release_obj(s->config);
    release_obj(s->queue);
    release_obj(s->description);
    for (long i = 0; i < s->task_count; i++) release_obj(s->tasks[i]);
    free(s->tasks);
    if (s->mutex_ready) pthread_mutex_destroy(&s->mutex);
}

/* Task state transitions are serialized by task->mutex; the transfer
   itself runs outside the lock so -cancel from another thread can set
   the flag the curl progress callback polls. */
static void task_deliver_completion(InaTask *task, void *data,
                                    void *response, void *error) {
    pthread_mutex_lock(&task->mutex);
    if (task->completion_delivered) {
        pthread_mutex_unlock(&task->mutex);
        return;
    }
    task->completion_delivered = 1;
    void *block = task->completion;
    task->completion = NULL;
    pthread_mutex_unlock(&task->mutex);
    invoke_completion(block, data, response, error);
    net_block_release(block);
}
static void task_resume_internal(InaTask *task) {
    retain_obj(task);
    pthread_mutex_lock(&task->mutex);
    if (task->completion_delivered || task->state == 3) {
        pthread_mutex_unlock(&task->mutex);
        release_obj(task);
        return;
    }
    if (task->started) {
        if (task->state == 1) task->state = 0; /* un-suspend */
        pthread_mutex_unlock(&task->mutex);
        release_obj(task);
        return;
    }
    task->started = 1;
    task->state = 0; /* running */
    int invalid = task->invalid_session;
    pthread_mutex_unlock(&task->mutex);

    void *data = NULL, *response = NULL, *error = NULL;
    if (invalid) {
        error = make_error(-999,
                           "The session has been invalidated.",
                           url_cstring(((InaRequest *)
                               task->original_request)->url));
    } else {
        perform_fetch(task, &data, &response, &error);
    }
    pthread_mutex_lock(&task->mutex);
    set_obj(&task->response, response);
    set_obj(&task->error, error);
    task->state = 3; /* completed */
    pthread_mutex_unlock(&task->mutex);
    session_remove_task(task->session, task);
    task_deliver_completion(task, data, response, error);
    release_obj(task);
}
static void task_cancel_internal(InaTask *task) {
    retain_obj(task);
    pthread_mutex_lock(&task->mutex);
    if (task->completion_delivered || task->state == 3) {
        pthread_mutex_unlock(&task->mutex);
        release_obj(task);
        return;
    }
    __atomic_store_n(&task->cancelled, 1, __ATOMIC_SEQ_CST);
    int was_started = task->started;
    if (!was_started) {
        /* Never resumed: complete now and deliver the cancelled error
           from -cancel; a later -resume is a no-op. */
        task->started = 1;
        task->state = 3;
    } else {
        task->state = 2; /* canceling; -resume thread completes it */
    }
    pthread_mutex_unlock(&task->mutex);
    if (!was_started) {
        void *error = make_error(
            -999, "The request was cancelled.",
            url_cstring(((InaRequest *)task->original_request)->url));
        pthread_mutex_lock(&task->mutex);
        set_obj(&task->error, error);
        pthread_mutex_unlock(&task->mutex);
        session_remove_task(task->session, task);
        task_deliver_completion(task, NULL, NULL, error);
    }
    release_obj(task);
}
static unsigned long task_identifier(void *self, void *sel) {
    (void)sel; return ((InaTask *)self)->identifier;
}
static long task_state(void *self, void *sel) {
    (void)sel;
    return __atomic_load_n(&((InaTask *)self)->state, __ATOMIC_SEQ_CST);
}
static void *task_original_request(void *self, void *sel) {
    (void)sel;
    return request_copy_internal(((InaTask *)self)->original_request, 0);
}
static void *task_current_request(void *self, void *sel) {
    (void)sel;
    InaTask *task = self;
    pthread_mutex_lock(&task->mutex);
    void *copy = request_copy_internal(task->current_request, 0);
    pthread_mutex_unlock(&task->mutex);
    return copy;
}
static void *task_response(void *self, void *sel) {
    (void)sel; return ((InaTask *)self)->response;
}
static void *task_error(void *self, void *sel) {
    (void)sel; return ((InaTask *)self)->error;
}
static long long task_bytes_received(void *self, void *sel) {
    (void)sel;
    return __atomic_load_n(&((InaTask *)self)->bytes_received,
                           __ATOMIC_SEQ_CST);
}
static long long task_bytes_expected_receive(void *self, void *sel) {
    (void)sel;
    return __atomic_load_n(&((InaTask *)self)->bytes_expected_receive,
                           __ATOMIC_SEQ_CST);
}
static long long task_bytes_sent(void *self, void *sel) {
    (void)sel;
    return __atomic_load_n(&((InaTask *)self)->bytes_sent,
                           __ATOMIC_SEQ_CST);
}
static long long task_bytes_expected_send(void *self, void *sel) {
    (void)sel;
    return __atomic_load_n(&((InaTask *)self)->bytes_expected_send,
                           __ATOMIC_SEQ_CST);
}
static void *task_description(void *self, void *sel) {
    (void)sel; return ((InaTask *)self)->description;
}
static void task_set_description(void *self, void *sel, void *description) {
    (void)sel;
    InaTask *task = self;
    void *copy = copy_str_obj(description);
    pthread_mutex_lock(&task->mutex);
    set_obj(&task->description, copy);
    pthread_mutex_unlock(&task->mutex);
    release_obj(copy);
}
static float task_priority(void *self, void *sel) {
    (void)sel; return ((InaTask *)self)->priority;
}
static void task_set_priority(void *self, void *sel, float priority) {
    (void)sel;
    if (priority < 0.0f) priority = 0.0f;
    if (priority > 1.0f) priority = 1.0f;
    ((InaTask *)self)->priority = priority;
}
static void task_resume(void *self, void *sel) {
    (void)sel;
    task_resume_internal(self);
}
static void task_suspend(void *self, void *sel) {
    (void)sel;
    InaTask *task = self;
    pthread_mutex_lock(&task->mutex);
    /* Before -resume this simply keeps the task suspended. During a
       transfer it only flips the reported state: the synchronous
       transfer is not paused (documented subset limit). */
    if (task->state == 0 || !task->started) task->state = 1;
    pthread_mutex_unlock(&task->mutex);
}
static void task_cancel(void *self, void *sel) {
    (void)sel;
    task_cancel_internal(self);
}
static void task_dealloc(void *self, void *sel) {
    (void)sel;
    InaTask *task = self;
    net_block_release(task->completion);
    release_obj(task->session);
    release_obj(task->original_request);
    release_obj(task->current_request);
    release_obj(task->response);
    release_obj(task->error);
    release_obj(task->description);
    pthread_mutex_destroy(&task->mutex);
}

/* ---------------- class definitions ---------------- */
static const InaHostMethod nsurlrequest_methods[] = {
    {"init", "@16@0:8", (void *)req_init},
    {"initWithURL:", "@24@0:8@16", (void *)req_init_with_url},
    {"initWithURL:cachePolicy:timeoutInterval:", "@40@0:8@16q24d32",
     (void *)req_init_with_url_cache_timeout},
    {"URL", "@16@0:8", (void *)req_url},
    {"HTTPMethod", "@16@0:8", (void *)req_method},
    {"allHTTPHeaderFields", "@16@0:8", (void *)req_all_headers},
    {"valueForHTTPHeaderField:", "@24@0:8@16",
     (void *)req_value_for_header},
    {"HTTPBody", "@16@0:8", (void *)req_body},
    {"HTTPBodyStream", "@16@0:8", (void *)req_body_stream},
    {"timeoutInterval", "d16@0:8", (void *)req_timeout},
    {"cachePolicy", "q16@0:8", (void *)req_cache_policy},
    {"HTTPShouldHandleCookies", "B16@0:8",
     (void *)req_should_handle_cookies},
    {"allowsCellularAccess", "B16@0:8", (void *)req_allows_cellular},
    {"copyWithZone:", "@24@0:8^v16", (void *)req_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)req_mutable_copy},
    {"copy", "@16@0:8", (void *)req_copy},
    {"mutableCopy", "@16@0:8", (void *)req_mutable_copy},
    {"dealloc", "v16@0:8", (void *)req_dealloc},
};
static const InaHostMethod nsurlrequest_class_methods[] = {
    {"requestWithURL:", "@24@0:8@16", (void *)req_class_with_url},
    {"requestWithURL:cachePolicy:timeoutInterval:", "@40@0:8@16q24d32",
     (void *)req_class_with_url_cache_timeout},
};
InaHostClassDef ina_def_NSURLRequest = {
    .methods = {sizeof(nsurlrequest_methods) /
                sizeof(nsurlrequest_methods[0]), nsurlrequest_methods},
    .class_methods = {sizeof(nsurlrequest_class_methods) /
                      sizeof(nsurlrequest_class_methods[0]),
                      nsurlrequest_class_methods},
    .name = "NSURLRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaRequest),
};
static const InaHostMethod nsmutableurlrequest_methods[] = {
    {"setURL:", "v24@0:8@16", (void *)mutreq_set_url},
    {"setHTTPMethod:", "v24@0:8@16", (void *)mutreq_set_method},
    {"setValue:forHTTPHeaderField:", "v32@0:8@16@24",
     (void *)mutreq_set_value},
    {"addValue:forHTTPHeaderField:", "v32@0:8@16@24",
     (void *)mutreq_add_value},
    {"setAllHTTPHeaderFields:", "v24@0:8@16",
     (void *)mutreq_set_all_headers},
    {"setHTTPBody:", "v24@0:8@16", (void *)mutreq_set_body},
    {"setTimeoutInterval:", "v24@0:8d16", (void *)mutreq_set_timeout},
    {"setCachePolicy:", "v24@0:8q16", (void *)mutreq_set_cache_policy},
    {"setHTTPShouldHandleCookies:", "v24@0:8B16",
     (void *)mutreq_set_cookies},
    {"setAllowsCellularAccess:", "v24@0:8B16",
     (void *)mutreq_set_cellular},
};
InaHostClassDef ina_def_NSMutableURLRequest = {
    .methods = {sizeof(nsmutableurlrequest_methods) /
                sizeof(nsmutableurlrequest_methods[0]),
                nsmutableurlrequest_methods},
    .class_methods = {0, NULL},
    .name = "NSMutableURLRequest", .super_name = "NSURLRequest",
    .instance_size = sizeof(InaRequest),
};

static const InaHostMethod nsurlresponse_methods[] = {
    {"init", "@16@0:8", (void *)resp_init},
    {"initWithURL:MIMEType:expectedContentLength:textEncodingName:",
     "@48@0:8@16@24q32@40", (void *)resp_init_with_url},
    {"URL", "@16@0:8", (void *)resp_url},
    {"MIMEType", "@16@0:8", (void *)resp_mime},
    {"expectedContentLength", "q16@0:8", (void *)resp_expected_length},
    {"textEncodingName", "@16@0:8", (void *)resp_encoding},
    {"suggestedFilename", "@16@0:8", (void *)resp_suggested_filename},
    {"copyWithZone:", "@24@0:8^v16", (void *)resp_copy},
    {"copy", "@16@0:8", (void *)resp_copy},
    {"dealloc", "v16@0:8", (void *)resp_dealloc},
};
InaHostClassDef ina_def_NSURLResponse = {
    .methods = {sizeof(nsurlresponse_methods) /
                sizeof(nsurlresponse_methods[0]), nsurlresponse_methods},
    .class_methods = {0, NULL},
    .name = "NSURLResponse", .super_name = "NSObject",
    .instance_size = sizeof(InaResponse),
};
static const InaHostMethod nshttpresponse_methods[] = {
    {"initWithURL:statusCode:HTTPVersion:headerFields:",
     "@48@0:8@16q24@32@40", (void *)http_resp_init},
    {"statusCode", "q16@0:8", (void *)http_resp_status},
    {"allHeaderFields", "@16@0:8", (void *)http_resp_all_headers},
    {"valueForHTTPHeaderField:", "@24@0:8@16",
     (void *)http_resp_value_for_header},
};
static const InaHostMethod nshttpresponse_class_methods[] = {
    {"localizedStringForStatusCode:", "@24@0:8q16",
     (void *)http_resp_localized_status},
};
InaHostClassDef ina_def_NSHTTPURLResponse = {
    .methods = {sizeof(nshttpresponse_methods) /
                sizeof(nshttpresponse_methods[0]), nshttpresponse_methods},
    .class_methods = {sizeof(nshttpresponse_class_methods) /
                      sizeof(nshttpresponse_class_methods[0]),
                      nshttpresponse_class_methods},
    .name = "NSHTTPURLResponse", .super_name = "NSURLResponse",
    .instance_size = sizeof(InaResponse),
};

static const InaHostMethod nsurlsessionconfig_methods[] = {
    {"init", "@16@0:8", (void *)cfg_init},
    {"identifier", "@16@0:8", (void *)cfg_identifier},
    {"timeoutIntervalForRequest", "d16@0:8", (void *)cfg_timeout_request},
    {"setTimeoutIntervalForRequest:", "v24@0:8d16",
     (void *)cfg_set_timeout_request},
    {"timeoutIntervalForResource", "d16@0:8", (void *)cfg_timeout_resource},
    {"setTimeoutIntervalForResource:", "v24@0:8d16",
     (void *)cfg_set_timeout_resource},
    {"HTTPAdditionalHeaders", "@16@0:8", (void *)cfg_additional_headers},
    {"setHTTPAdditionalHeaders:", "v24@0:8@16",
     (void *)cfg_set_additional_headers},
    {"HTTPShouldSetCookies", "B16@0:8", (void *)cfg_should_set_cookies},
    {"setHTTPShouldSetCookies:", "v24@0:8B16",
     (void *)cfg_set_should_set_cookies},
    {"HTTPCookieAcceptPolicy", "q16@0:8", (void *)cfg_cookie_policy},
    {"setHTTPCookieAcceptPolicy:", "v24@0:8q16",
     (void *)cfg_set_cookie_policy},
    {"requestCachePolicy", "q16@0:8", (void *)cfg_cache_policy},
    {"setRequestCachePolicy:", "v24@0:8q16", (void *)cfg_set_cache_policy},
    {"allowsCellularAccess", "B16@0:8", (void *)cfg_allows_cellular},
    {"setAllowsCellularAccess:", "v24@0:8B16",
     (void *)cfg_set_allows_cellular},
    {"waitsForConnectivity", "B16@0:8", (void *)cfg_waits},
    {"setWaitsForConnectivity:", "v24@0:8B16", (void *)cfg_set_waits},
    {"HTTPMaximumConnectionsPerHost", "q16@0:8",
     (void *)cfg_max_connections},
    {"setHTTPMaximumConnectionsPerHost:", "v24@0:8q16",
     (void *)cfg_set_max_connections},
    {"isDiscretionary", "B16@0:8", (void *)cfg_discretionary},
    {"setDiscretionary:", "v24@0:8B16", (void *)cfg_set_discretionary},
    {"copyWithZone:", "@24@0:8^v16", (void *)cfg_copy},
    {"copy", "@16@0:8", (void *)cfg_copy},
    {"dealloc", "v16@0:8", (void *)cfg_dealloc},
};
static const InaHostMethod nsurlsessionconfig_class_methods[] = {
    {"defaultSessionConfiguration", "@16@0:8", (void *)cfg_class_default},
    {"ephemeralSessionConfiguration", "@16@0:8",
     (void *)cfg_class_ephemeral},
    {"backgroundSessionConfigurationWithIdentifier:", "@24@0:8@16",
     (void *)cfg_class_background},
};
InaHostClassDef ina_def_NSURLSessionConfiguration = {
    .methods = {sizeof(nsurlsessionconfig_methods) /
                sizeof(nsurlsessionconfig_methods[0]),
                nsurlsessionconfig_methods},
    .class_methods = {sizeof(nsurlsessionconfig_class_methods) /
                      sizeof(nsurlsessionconfig_class_methods[0]),
                      nsurlsessionconfig_class_methods},
    .name = "NSURLSessionConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaConfig),
};

static const InaHostMethod nsurlsession_methods[] = {
    {"init", "@16@0:8", (void *)sess_init},
    {"initWithConfiguration:delegate:delegateQueue:", "@40@0:8@16@24@32",
     (void *)sess_init_with_config},
    {"configuration", "@16@0:8", (void *)sess_configuration},
    {"delegate", "@16@0:8", (void *)sess_delegate},
    {"delegateQueue", "@16@0:8", (void *)sess_delegate_queue},
    {"sessionDescription", "@16@0:8", (void *)sess_description},
    {"setSessionDescription:", "v24@0:8@16", (void *)sess_set_description},
    {"dataTaskWithURL:", "@24@0:8@16",
     (void *)sess_data_task_url_no_handler},
    {"dataTaskWithURL:completionHandler:", "@32@0:8@16@?24",
     (void *)sess_data_task_with_url},
    {"dataTaskWithRequest:", "@24@0:8@16",
     (void *)sess_data_task_request_no_handler},
    {"dataTaskWithRequest:completionHandler:", "@32@0:8@16@?24",
     (void *)sess_data_task_with_request},
    {"getAllTasksWithCompletionHandler:", "v24@0:8@?16",
     (void *)sess_get_all_tasks},
    {"finishTasksAndInvalidate", "v16@0:8",
     (void *)sess_finish_tasks_and_invalidate},
    {"invalidateAndCancel", "v16@0:8", (void *)sess_invalidate_and_cancel},
    {"resetWithCompletionHandler:", "v24@0:8@?16", (void *)sess_reset},
    {"flushWithCompletionHandler:", "v24@0:8@?16", (void *)sess_flush},
    {"dealloc", "v16@0:8", (void *)sess_dealloc},
};
static const InaHostMethod nsurlsession_class_methods[] = {
    {"sharedSession", "@16@0:8", (void *)sess_class_shared},
    {"sessionWithConfiguration:", "@24@0:8@16",
     (void *)sess_class_with_config},
    {"sessionWithConfiguration:delegate:delegateQueue:",
     "@40@0:8@16@24@32", (void *)sess_class_with_config_delegate_queue},
};
InaHostClassDef ina_def_NSURLSession = {
    .methods = {sizeof(nsurlsession_methods) /
                sizeof(nsurlsession_methods[0]), nsurlsession_methods},
    .class_methods = {sizeof(nsurlsession_class_methods) /
                      sizeof(nsurlsession_class_methods[0]),
                      nsurlsession_class_methods},
    .name = "NSURLSession", .super_name = "NSObject",
    .instance_size = sizeof(InaSession),
};

static const InaHostMethod nsurlsessiontask_methods[] = {
    {"taskIdentifier", "Q16@0:8", (void *)task_identifier},
    {"state", "q16@0:8", (void *)task_state},
    {"originalRequest", "@16@0:8", (void *)task_original_request},
    {"currentRequest", "@16@0:8", (void *)task_current_request},
    {"response", "@16@0:8", (void *)task_response},
    {"error", "@16@0:8", (void *)task_error},
    {"countOfBytesReceived", "q16@0:8", (void *)task_bytes_received},
    {"countOfBytesExpectedToReceive", "q16@0:8",
     (void *)task_bytes_expected_receive},
    {"countOfBytesSent", "q16@0:8", (void *)task_bytes_sent},
    {"countOfBytesExpectedToSend", "q16@0:8",
     (void *)task_bytes_expected_send},
    {"taskDescription", "@16@0:8", (void *)task_description},
    {"setTaskDescription:", "v24@0:8@16", (void *)task_set_description},
    {"priority", "f16@0:8", (void *)task_priority},
    {"setPriority:", "v20@0:8f16", (void *)task_set_priority},
    {"resume", "v16@0:8", (void *)task_resume},
    {"suspend", "v16@0:8", (void *)task_suspend},
    {"cancel", "v16@0:8", (void *)task_cancel},
    {"dealloc", "v16@0:8", (void *)task_dealloc},
};
InaHostClassDef ina_def_NSURLSessionTask = {
    .methods = {sizeof(nsurlsessiontask_methods) /
                sizeof(nsurlsessiontask_methods[0]),
                nsurlsessiontask_methods},
    .class_methods = {0, NULL},
    .name = "NSURLSessionTask", .super_name = "NSObject",
    .instance_size = sizeof(InaTask),
};
InaHostClassDef ina_def_NSURLSessionDataTask = {
    .methods = {0, NULL},
    .class_methods = {0, NULL},
    .name = "NSURLSessionDataTask", .super_name = "NSURLSessionTask",
    .instance_size = sizeof(InaTask),
};

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_network(void) {
    ina_register_host_class(&ina_def_NSURLRequest);
    ina_register_host_class(&ina_def_NSMutableURLRequest);
    ina_register_host_class(&ina_def_NSURLResponse);
    ina_register_host_class(&ina_def_NSHTTPURLResponse);
    ina_register_host_class(&ina_def_NSURLSessionConfiguration);
    ina_register_host_class(&ina_def_NSURLSession);
    ina_register_host_class(&ina_def_NSURLSessionTask);
    ina_register_host_class(&ina_def_NSURLSessionDataTask);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_network_symbols[] = {
    CLS_SYM(NSURLRequest), CLS_SYM(NSMutableURLRequest),
    CLS_SYM(NSURLResponse), CLS_SYM(NSHTTPURLResponse),
    CLS_SYM(NSURLSessionConfiguration), CLS_SYM(NSURLSession),
    CLS_SYM(NSURLSessionTask), CLS_SYM(NSURLSessionDataTask),
    {"_NSURLErrorDomain", &NSURLErrorDomain},
    {"_NSLocalizedDescriptionKey", &NSLocalizedDescriptionKey},
    {"_NSURLErrorFailingURLStringErrorKey",
     &NSURLErrorFailingURLStringErrorKey},
    {"_NSURLErrorFailingURLErrorKey", &NSURLErrorFailingURLErrorKey},
    {"_ina_network_curl_available", (void *)ina_network_curl_available},
    {"_ina_network_curl_version", (void *)ina_network_curl_version},
    {NULL, NULL},
};
const int ina_network_symbol_count =
    (int)(sizeof(ina_network_symbols) / sizeof(ina_network_symbols[0])) - 1;
