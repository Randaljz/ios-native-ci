/* Clean-room HealthKit + StoreKit subsets:
   HKHealthStore / HKObjectType (+quantity/category) / HKUnit /
   HKQuantity / HKSample / HKQuantitySample / HKSampleQuery /
   HKStatistics(+Query), and SKProduct / SKRequest /
   SKProductsRequest(+Response) / SKPayment(+Mutable) /
   SKPaymentTransaction / SKPaymentQueue.
   Written from the public API surface; behaviour is ours. No Apple
   code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - HealthKit authorization is local in-process bookkeeping. No
 *   system prompt is shown and no OS permission exists; requested
 *   share types are recorded as authorized so app logic that
 *   branches on the result keeps flowing. Read-only types keep
 *   reporting NotDetermined, like the real read-privacy rule.
 * - Samples live in a process-wide in-memory list only (shared by
 *   every HKHealthStore instance, like the real system store).
 *   Nothing persists across runs, there is no sensor/system data,
 *   and step count is only what the guest itself saved.
 * - StoreKit has NO store: no App Store, account, receipt or
 *   payment backend. canMakePayments is NO and every payment is
 *   rejected as a failed transaction (SKErrorPaymentNotAllowed);
 *   nothing is charged and no product is ever granted. Restore
 *   likewise fails honestly. Products come only from the local
 *   INA_STORE_PRODUCTS_JSON env var (JSON array of objects with
 *   productIdentifier/localizedTitle/localizedDescription/price;
 *   INA_STOREKIT_PRODUCTS_JSON accepted as an alias). Unset means
 *   an empty catalog: every requested identifier is invalid.
 * - NSDate/NSSet/NSPredicate/NSDecimalNumber/NSLocale/NSUUID do
 *   not exist in this runtime yet, so dates/predicates are opaque
 *   stored values (predicates never evaluated; fetch filters by
 *   sample type + limit only), type/identifier collections are
 *   NSArray, SKProduct price is NSNumber, HKSample UUID is an
 *   NSString, and priceLocale is nil.
 * - Units compare by unitString only; there is no conversion
 *   table, so doubleValueForUnit: of a different unit returns 0.
 * - All completion handlers and delegate callbacks run
 *   synchronously, on the calling thread, before the method that
 *   took them returns. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSArray;
extern InaHostClassDef ina_def_HKHealthStore, ina_def_HKObjectType,
    ina_def_HKQuantityType, ina_def_HKCategoryType, ina_def_HKUnit,
    ina_def_HKQuantity, ina_def_HKSample, ina_def_HKQuantitySample,
    ina_def_HKQuery, ina_def_HKSampleQuery, ina_def_HKStatistics,
    ina_def_HKStatisticsQuery, ina_def_SKProduct, ina_def_SKRequest,
    ina_def_SKProductsRequest, ina_def_SKProductsResponse,
    ina_def_SKPayment, ina_def_SKMutablePayment,
    ina_def_SKPaymentTransaction, ina_def_SKPaymentQueue;

/* HKAuthorizationStatus / HKAuthorizationRequestStatus / HKError /
   HKStatisticsOptions public values. */
enum { HK_AUTH_NOT_DETERMINED = 0, HK_AUTH_SHARING_AUTHORIZED = 2 };
enum { HK_REQ_UNKNOWN = 0, HK_REQ_SHOULD_REQUEST = 1,
       HK_REQ_UNNECESSARY = 2 };
enum { HK_ERR_INVALID_ARGUMENT = 3, HK_ERR_AUTH_NOT_DETERMINED = 5,
       HK_ERR_DATABASE_INACCESSIBLE = 6 };
enum { HK_STAT_AVERAGE = 1 << 0, HK_STAT_MIN = 1 << 1,
       HK_STAT_MAX = 1 << 2, HK_STAT_SUM = 1 << 3,
       HK_STAT_MOST_RECENT = 1 << 4 };
/* SKError / SKPaymentTransactionState public values. */
enum { SK_ERR_UNKNOWN = 0, SK_ERR_PAYMENT_NOT_ALLOWED = 4 };
enum { SK_TXN_FAILED = 2 };

#define INA_HK_MAX_SAMPLES 8192
#define INA_SK_MAX_PRODUCTS 256
#define INA_SK_MAX_OBSERVERS 32

/* ---------------- object layouts ---------------- */
typedef struct { void *isa; void *identifier; } InaHKType;
typedef struct { void *isa; void *unit_string; } InaHKUnit;
typedef struct { void *isa; void *unit; double value; } InaHKQuantity;
typedef struct {
    void *isa;
    void *type;       /* HKQuantityType, retained */
    void *quantity;   /* HKQuantity, retained */
    void *start, *end; /* opaque retained, may be NULL */
    void *uuid;       /* NSString local identifier */
} InaHKSample;
typedef struct {
    void *isa;
    void *type;       /* HKQuantityType, retained */
    void *predicate;  /* opaque retained, never evaluated */
    void *sort;       /* retained, never evaluated */
    void *handler;    /* copied block or NULL */
    unsigned long limit;  /* sample query */
    long options;         /* statistics query */
} InaHKQuery;
typedef struct {
    void *isa;
    void *type;
    void *sum, *average, *minimum, *maximum, *most_recent;
} InaHKStatistics;
typedef struct { void *isa; } InaHKStore;

typedef struct {
    void *isa;
    void *identifier, *title, *desc; /* NSString, never NULL */
    void *price;                     /* NSNumber */
} InaSKProduct;
typedef struct {
    void *isa;
    void *delegate;    /* stored, not retained */
    void *identifiers; /* NSArray of NSString or NULL, retained */
    int cancelled;
} InaSKRequest;
typedef struct {
    void *isa;
    void *products, *invalid; /* NSArray, retained */
} InaSKResponse;
typedef struct {
    void *isa;
    void *product_id;  /* NSString or NULL */
    void *username;    /* NSString or NULL */
    long quantity;
    int simulates;
} InaSKPayment;
typedef struct {
    void *isa;
    long state;
    void *payment;     /* retained */
    void *error;       /* retained or NULL */
} InaSKTransaction;
typedef struct {
    void *isa;
    void **observers;  /* stored, not retained */
    long observer_count, observer_cap;
    void **transactions; /* retained, unfinished */
    long transaction_count, transaction_cap;
} InaSKQueue;

/* ---------------- retain/release (header-magic aware) ----------------
   Same approach as src/notify_bg.c: guest constant strings and our
   static constants have no refcount header and are immortal here;
   every string we store is copied into a heap NSString first, so
   foundation containers only ever hold heap objects from us. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
#define CONST_STR(name, text)                                            \
    static struct InaConstString name = {                                \
        &ina_def_NSString.cls, 1, text, (long)(sizeof(text) - 1), 0 }
CONST_STR(const_hk_error_domain, "HKErrorDomain");
CONST_STR(const_hk_step_count, "HKQuantityTypeIdentifierStepCount");
CONST_STR(const_hk_heart_rate, "HKQuantityTypeIdentifierHeartRate");
CONST_STR(const_hk_distance, "HKQuantityTypeIdentifierDistanceWalkingRunning");
CONST_STR(const_hk_energy, "HKQuantityTypeIdentifierActiveEnergyBurned");
CONST_STR(const_hk_body_mass, "HKQuantityTypeIdentifierBodyMass");
CONST_STR(const_hk_height, "HKQuantityTypeIdentifierHeight");
CONST_STR(const_sk_error_domain, "SKErrorDomain");
#undef CONST_STR
void *HKErrorDomain = &const_hk_error_domain;
void *HKQuantityTypeIdentifierStepCount = &const_hk_step_count;
void *HKQuantityTypeIdentifierHeartRate = &const_hk_heart_rate;
void *HKQuantityTypeIdentifierDistanceWalkingRunning = &const_hk_distance;
void *HKQuantityTypeIdentifierActiveEnergyBurned = &const_hk_energy;
void *HKQuantityTypeIdentifierBodyMass = &const_hk_body_mass;
void *HKQuantityTypeIdentifierHeight = &const_hk_height;
void *SKErrorDomain = &const_sk_error_domain;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_hk_error_domain ||
        obj == &const_hk_step_count || obj == &const_hk_heart_rate ||
        obj == &const_hk_distance || obj == &const_hk_energy ||
        obj == &const_hk_body_mass || obj == &const_hk_height ||
        obj == &const_sk_error_domain)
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
/* Singletons are immortal: bump the refcount far beyond any plausible
   guest release count so the static pointer can never dangle. */
static void make_immortal(void *obj) {
    if (obj_has_header(obj)) ina_set_refcount(obj, 1 << 20);
}

static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static void *copy_str_obj(void *str) {
    return str ? new_str(ina_nsstring_utf8(str)) : NULL;
}
static unsigned long array_count(void *array) {
    if (!array || !ina_is_kind_of(array, &ina_def_NSArray.cls)) return 0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)array, "count");
    if (!imp) return 0;
    unsigned long (*fn)(void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(array, (void *)"count");
}
static void *array_at(void *array, unsigned long index) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)array, "objectAtIndex:");
    return imp ? imp(array, (void *)"objectAtIndex:", index) : NULL;
}
static void *make_error(void *domain, long code, const char *description) {
    /* Heap key/value: foundation dictionaries release their contents
       without the header check, so no constant strings go in. */
    void *keys[1] = { new_str("NSLocalizedDescriptionKey") };
    void *vals[1] = { new_str(description ? description : "error") };
    void *info = ina_nsdictionary_new(keys, vals, 1);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    void *(*fn)(void *, void *, void *, long, void *);
    *(void **)&fn = (void *)imp;
    return fn(cls, (void *)"errorWithDomain:code:userInfo:", domain, code,
              info);
}

/* ---------------- blocks (same ABI/pattern as src/notify_bg.c) ---- */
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

static void *hs_block_copy(const void *src) {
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
static void hs_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
/* Copy, invoke synchronously, release. Callers must not hold a lock. */
static void invoke_bool_error_block(void *block, int ok, void *error) {
    if (!block) return;
    void *copy = hs_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, int, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, ok, error);
    hs_block_release(copy);
}
static void invoke_long_error_block(void *block, long value, void *error) {
    if (!block) return;
    void *copy = hs_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, long, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, value, error);
    hs_block_release(copy);
}
static void invoke_query_block(void *block, void *query, void *result,
                               void *error) {
    if (!block) return;
    void *copy = hs_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *, void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, query, result, error);
    hs_block_release(copy);
}
/* Optional delegate/observer callback: skip when not implemented. */
static void call_delegate_2(void *target, const char *sel, void *a,
                            void *b) {
    if (!target) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)target, sel);
    if (imp) imp(target, (void *)sel, a, b);
}
static void call_delegate_1(void *target, const char *sel, void *a) {
    if (!target) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)target, sel);
    if (imp) imp(target, (void *)sel, a);
}

/* ---------------- HKObjectType ---------------- */
static void *hk_type_new(InaHostClassDef *def, void *identifier) {
    if (!is_string_obj(identifier) ||
        ina_nsstring_utf8(identifier)[0] == '\0')
        return NULL;
    InaHKType *t = ina_alloc_object(&def->cls);
    if (!t) return NULL;
    t->identifier = copy_str_obj(identifier);
    return t;
}
static void *hk_quantity_type_for(InaClass *cls, void *sel, void *id_) {
    (void)cls; (void)sel;
    return hk_type_new(&ina_def_HKQuantityType, id_);
}
static void *hk_category_type_for(InaClass *cls, void *sel, void *id_) {
    (void)cls; (void)sel;
    return hk_type_new(&ina_def_HKCategoryType, id_);
}
static void *hk_type_identifier(void *self, void *sel) {
    (void)sel; return ((InaHKType *)self)->identifier;
}
static void hk_type_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaHKType *)self)->identifier);
}
/* Identifier text of an HKObjectType or NSString, else NULL. */
static const char *hk_identifier_of(void *obj) {
    if (!obj) return NULL;
    if (ina_is_kind_of(obj, &ina_def_HKObjectType.cls)) {
        void *id_ = ((InaHKType *)obj)->identifier;
        return id_ ? ina_nsstring_utf8(id_) : NULL;
    }
    if (is_string_obj(obj)) return ina_nsstring_utf8(obj);
    return NULL;
}

/* ---------------- HKUnit / HKQuantity ---------------- */
static void *hk_unit_new(const char *unit_string) {
    InaHKUnit *u = ina_alloc_object(&ina_def_HKUnit.cls);
    if (!u) return NULL;
    u->unit_string = new_str(unit_string);
    return u;
}
static void *hk_unit_count(InaClass *cls, void *sel) {
    (void)cls; (void)sel; return hk_unit_new("count");
}
static void *hk_unit_from_string(InaClass *cls, void *sel, void *string) {
    (void)cls; (void)sel;
    if (!is_string_obj(string) || ina_nsstring_utf8(string)[0] == '\0')
        return NULL;
    return hk_unit_new(ina_nsstring_utf8(string));
}
static void *hk_unit_string(void *self, void *sel) {
    (void)sel; return ((InaHKUnit *)self)->unit_string;
}
static void hk_unit_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaHKUnit *)self)->unit_string);
}
static int hk_units_match(void *a, void *b) {
    if (!a || !b) return 0;
    if (!ina_is_kind_of(a, &ina_def_HKUnit.cls) ||
        !ina_is_kind_of(b, &ina_def_HKUnit.cls))
        return 0;
    const char *sa = ina_nsstring_utf8(((InaHKUnit *)a)->unit_string);
    const char *sb = ina_nsstring_utf8(((InaHKUnit *)b)->unit_string);
    return sa && sb && !strcmp(sa, sb);
}
static void *hk_quantity_new(void *unit, double value) {
    InaHKQuantity *q = ina_alloc_object(&ina_def_HKQuantity.cls);
    if (!q) return NULL;
    set_obj(&q->unit, unit);
    q->value = value;
    return q;
}
static void *hk_quantity_with(InaClass *cls, void *sel, void *unit,
                              double value) {
    (void)cls; (void)sel;
    return unit ? hk_quantity_new(unit, value) : NULL;
}
static void *hk_quantity_init(void *self, void *sel, void *unit,
                              double value) {
    (void)sel;
    InaHKQuantity *q = self;
    set_obj(&q->unit, unit);
    q->value = value;
    return self;
}
static double hk_quantity_double_for(void *self, void *sel, void *unit) {
    (void)sel;
    InaHKQuantity *q = self;
    /* No conversion table: a different unit reads as 0. */
    return hk_units_match(q->unit, unit) ? q->value : 0.0;
}
static int hk_quantity_compatible(void *self, void *sel, void *unit) {
    (void)sel;
    return hk_units_match(((InaHKQuantity *)self)->unit, unit);
}
static int hk_type_compatible(void *self, void *sel, void *unit) {
    (void)sel;
    const char *id_ = hk_identifier_of(self);
    if (!id_ || !unit ||
        !ina_is_kind_of(unit, &ina_def_HKUnit.cls))
        return 0;
    /* Only step count has a known unit in this subset. */
    return !strcmp(id_, "HKQuantityTypeIdentifierStepCount") &&
           !strcmp(ina_nsstring_utf8(((InaHKUnit *)unit)->unit_string),
                   "count");
}
static void hk_quantity_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaHKQuantity *)self)->unit);
}

/* ---------------- HKSample / HKQuantitySample ---------------- */
static long hk_uuid_counter;
static void hk_sample_clear(InaHKSample *s) {
    release_obj(s->type); s->type = NULL;
    release_obj(s->quantity); s->quantity = NULL;
    release_obj(s->start); s->start = NULL;
    release_obj(s->end); s->end = NULL;
    release_obj(s->uuid); s->uuid = NULL;
}
static void hk_sample_fill(InaHKSample *s, void *type, void *quantity,
                           void *start, void *end) {
    hk_sample_clear(s);
    set_obj(&s->type, type);
    set_obj(&s->quantity, quantity);
    set_obj(&s->start, start);
    set_obj(&s->end, end);
    char buf[48];
    snprintf(buf, sizeof(buf), "ina-hk-%ld", ++hk_uuid_counter);
    s->uuid = new_str(buf);
}
static void *hk_sample_with(InaClass *cls, void *sel, void *type,
                            void *quantity, void *start, void *end) {
    (void)cls; (void)sel;
    if (!type || !quantity) return NULL;
    InaHKSample *s = ina_alloc_object(&ina_def_HKQuantitySample.cls);
    if (!s) return NULL;
    hk_sample_fill(s, type, quantity, start, end);
    return s;
}
static void *hk_sample_init(void *self, void *sel, void *type,
                            void *quantity, void *start, void *end) {
    (void)sel;
    hk_sample_fill(self, type, quantity, start, end);
    return self;
}
static void *hk_sample_type(void *self, void *sel) {
    (void)sel; return ((InaHKSample *)self)->type;
}
static void *hk_sample_quantity(void *self, void *sel) {
    (void)sel; return ((InaHKSample *)self)->quantity;
}
static void *hk_sample_start(void *self, void *sel) {
    (void)sel; return ((InaHKSample *)self)->start;
}
static void *hk_sample_end(void *self, void *sel) {
    (void)sel; return ((InaHKSample *)self)->end;
}
static void *hk_sample_uuid(void *self, void *sel) {
    (void)sel; return ((InaHKSample *)self)->uuid;
}
static void *hk_sample_nil(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static void hk_sample_dealloc(void *self, void *sel) {
    (void)sel;
    hk_sample_clear(self);
}

/* ---------------- HKHealthStore state ----------------
   Process-wide, like the real system store. */
static pthread_mutex_t hk_lock = PTHREAD_MUTEX_INITIALIZER;
static char **hk_share_ids, **hk_read_ids;
static long hk_share_count, hk_share_cap, hk_read_count, hk_read_cap;
static void **hk_samples; /* HKQuantitySample, retained */
static long hk_sample_count, hk_sample_cap;
static int hk_warned_local;

/* Caller holds hk_lock. */
static int hk_id_list_contains(char **list, long count, const char *id_) {
    for (long i = 0; i < count; i++)
        if (!strcmp(list[i], id_)) return 1;
    return 0;
}
static void hk_id_list_add(char ***list, long *count, long *cap,
                           const char *id_) {
    if (hk_id_list_contains(*list, *count, id_)) return;
    if (*count == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *list = realloc(*list, (size_t)*cap * sizeof(char *));
    }
    (*list)[(*count)++] = strdup(id_);
}
/* Collect identifier strings from an NSArray of types/strings (or a
   single type/string). Returns a malloc'd list the caller frees. */
static char **hk_collect_ids(void *collection, long *out_count) {
    *out_count = 0;
    if (!collection) return NULL;
    long cap = 0;
    char **ids = NULL;
    unsigned long n = array_count(collection);
    unsigned long total = n ? n : 1;
    for (unsigned long i = 0; i < total; i++) {
        void *item = n ? array_at(collection, i) : collection;
        const char *id_ = hk_identifier_of(item);
        if (!id_ || id_[0] == '\0') continue;
        if (*out_count == cap) {
            cap = cap ? cap * 2 : 8;
            ids = realloc(ids, (size_t)cap * sizeof(char *));
        }
        ids[(*out_count)++] = strdup(id_);
    }
    return ids;
}
static void hk_free_ids(char **ids, long count) {
    for (long i = 0; i < count; i++) free(ids[i]);
    free(ids);
}

static int hk_is_available(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return 1; /* the local in-memory store exists; no sensor data */
}
static void *hk_store_init(void *self, void *sel) {
    (void)sel;
    return self; /* state is process-wide, nothing per-instance */
}
static void hk_request_authorization(void *self, void *sel, void *share,
                                     void *read, void *handler) {
    (void)self; (void)sel;
    long share_n = 0, read_n = 0;
    char **share_ids = hk_collect_ids(share, &share_n);
    char **read_ids = hk_collect_ids(read, &read_n);
    if (share_n == 0 && read_n == 0) {
        hk_free_ids(share_ids, share_n);
        hk_free_ids(read_ids, read_n);
        void *error = make_error(HKErrorDomain, HK_ERR_INVALID_ARGUMENT,
                                 "No types to share or read.");
        invoke_bool_error_block(handler, 0, error);
        release_obj(error);
        return;
    }
    int warn = 0;
    pthread_mutex_lock(&hk_lock);
    for (long i = 0; i < share_n; i++)
        hk_id_list_add(&hk_share_ids, &hk_share_count, &hk_share_cap,
                       share_ids[i]);
    for (long i = 0; i < read_n; i++)
        hk_id_list_add(&hk_read_ids, &hk_read_count, &hk_read_cap,
                       read_ids[i]);
    if (!hk_warned_local) { hk_warned_local = 1; warn = 1; }
    pthread_mutex_unlock(&hk_lock);
    hk_free_ids(share_ids, share_n);
    hk_free_ids(read_ids, read_n);
    if (warn)
        fprintf(stderr, "[ina] HKHealthStore: authorization is local "
                        "bookkeeping only; samples are in-memory and "
                        "no sensor/system health data exists\n");
    invoke_bool_error_block(handler, 1, NULL);
}
static long hk_authorization_status(void *self, void *sel, void *type) {
    (void)self; (void)sel;
    const char *id_ = hk_identifier_of(type);
    if (!id_) return HK_AUTH_NOT_DETERMINED;
    pthread_mutex_lock(&hk_lock);
    /* Read-only types stay NotDetermined, like the real API. */
    long status = hk_id_list_contains(hk_share_ids, hk_share_count, id_)
                      ? HK_AUTH_SHARING_AUTHORIZED
                      : HK_AUTH_NOT_DETERMINED;
    pthread_mutex_unlock(&hk_lock);
    return status;
}
static void hk_get_request_status(void *self, void *sel, void *share,
                                  void *read, void *handler) {
    (void)self; (void)sel;
    long share_n = 0, read_n = 0;
    char **share_ids = hk_collect_ids(share, &share_n);
    char **read_ids = hk_collect_ids(read, &read_n);
    pthread_mutex_lock(&hk_lock);
    int all_known = share_n + read_n > 0;
    for (long i = 0; i < share_n && all_known; i++)
        all_known = hk_id_list_contains(hk_share_ids, hk_share_count,
                                        share_ids[i]);
    for (long i = 0; i < read_n && all_known; i++)
        all_known = hk_id_list_contains(hk_read_ids, hk_read_count,
                                        read_ids[i]) ||
                    hk_id_list_contains(hk_share_ids, hk_share_count,
                                        read_ids[i]);
    pthread_mutex_unlock(&hk_lock);
    hk_free_ids(share_ids, share_n);
    hk_free_ids(read_ids, read_n);
    invoke_long_error_block(handler,
                            all_known ? HK_REQ_UNNECESSARY
                                      : HK_REQ_SHOULD_REQUEST,
                            NULL);
}
/* NULL when savable, else an error. Caller holds hk_lock. */
static void *hk_save_error_locked(void *object) {
    if (!object ||
        !ina_is_kind_of(object, &ina_def_HKQuantitySample.cls) ||
        !((InaHKSample *)object)->type ||
        !((InaHKSample *)object)->quantity)
        return make_error(HKErrorDomain, HK_ERR_INVALID_ARGUMENT,
                          "Only HKQuantitySample objects can be saved "
                          "in this subset.");
    const char *id_ =
        hk_identifier_of(((InaHKSample *)object)->type);
    if (!id_ || !hk_id_list_contains(hk_share_ids, hk_share_count, id_))
        return make_error(HKErrorDomain, HK_ERR_AUTH_NOT_DETERMINED,
                          "Sharing was never requested for this type "
                          "(local authorization only; no system prompt "
                          "exists in this runtime).");
    return NULL;
}
static void hk_append_sample_locked(void *object) {
    if (hk_sample_count == hk_sample_cap) {
        hk_sample_cap = hk_sample_cap ? hk_sample_cap * 2 : 16;
        hk_samples = realloc(hk_samples,
                             (size_t)hk_sample_cap * sizeof(void *));
    }
    hk_samples[hk_sample_count++] = retain_obj(object);
}
static void hk_save_objects(void *self, void *sel, void *objects,
                            void *handler) {
    (void)self; (void)sel;
    unsigned long n = array_count(objects);
    unsigned long total = n ? n : (objects ? 1 : 0);
    void *error = NULL;
    pthread_mutex_lock(&hk_lock);
    if (total == 0) {
        error = make_error(HKErrorDomain, HK_ERR_INVALID_ARGUMENT,
                           "Nothing to save.");
    } else if (hk_sample_count + (long)total > INA_HK_MAX_SAMPLES) {
        error = make_error(HKErrorDomain, HK_ERR_DATABASE_INACCESSIBLE,
                           "In-memory health store is full.");
    } else {
        for (unsigned long i = 0; i < total && !error; i++) {
            void *object = n ? array_at(objects, i) : objects;
            error = hk_save_error_locked(object);
        }
        if (!error)
            for (unsigned long i = 0; i < total; i++)
                hk_append_sample_locked(n ? array_at(objects, i)
                                          : objects);
    }
    pthread_mutex_unlock(&hk_lock);
    invoke_bool_error_block(handler, error == NULL, error);
    release_obj(error);
}
static void hk_delete_object(void *self, void *sel, void *object,
                             void *handler) {
    (void)self; (void)sel;
    void *error = NULL;
    const char *uuid = NULL;
    if (object && ina_is_kind_of(object, &ina_def_HKSample.cls) &&
        ((InaHKSample *)object)->uuid)
        uuid = ina_nsstring_utf8(((InaHKSample *)object)->uuid);
    pthread_mutex_lock(&hk_lock);
    long index = -1;
    for (long i = 0; i < hk_sample_count; i++) {
        InaHKSample *s = hk_samples[i];
        if (hk_samples[i] == object ||
            (uuid && s->uuid &&
             !strcmp(ina_nsstring_utf8(s->uuid), uuid))) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        error = make_error(HKErrorDomain, HK_ERR_INVALID_ARGUMENT,
                           "Sample was never saved in this store.");
    } else {
        release_obj(hk_samples[index]);
        memmove(&hk_samples[index], &hk_samples[index + 1],
                (size_t)(hk_sample_count - index - 1) * sizeof(void *));
        hk_sample_count--;
    }
    pthread_mutex_unlock(&hk_lock);
    invoke_bool_error_block(handler, error == NULL, error);
    release_obj(error);
}

/* ---------------- queries ---------------- */
static void hk_query_clear(InaHKQuery *q) {
    release_obj(q->type); q->type = NULL;
    release_obj(q->predicate); q->predicate = NULL;
    release_obj(q->sort); q->sort = NULL;
    hs_block_release(q->handler); q->handler = NULL;
    q->limit = 0;
    q->options = 0;
}
static void *hk_sample_query_init(void *self, void *sel, void *type,
                                  void *predicate,
                                  unsigned long limit, void *sort,
                                  void *handler) {
    (void)sel;
    InaHKQuery *q = self;
    hk_query_clear(q);
    set_obj(&q->type, type);
    set_obj(&q->predicate, predicate);
    set_obj(&q->sort, sort);
    q->handler = hs_block_copy(handler);
    q->limit = limit;
    return self;
}
static void *hk_statistics_query_init(void *self, void *sel, void *type,
                                      void *predicate, long options,
                                      void *handler) {
    (void)sel;
    InaHKQuery *q = self;
    hk_query_clear(q);
    set_obj(&q->type, type);
    set_obj(&q->predicate, predicate);
    q->handler = hs_block_copy(handler);
    q->options = options;
    return self;
}
static void *hk_query_type(void *self, void *sel) {
    (void)sel; return ((InaHKQuery *)self)->type;
}
static void *hk_query_predicate(void *self, void *sel) {
    (void)sel; return ((InaHKQuery *)self)->predicate;
}
static unsigned long hk_query_limit(void *self, void *sel) {
    (void)sel; return ((InaHKQuery *)self)->limit;
}
static long hk_query_options(void *self, void *sel) {
    (void)sel; return ((InaHKQuery *)self)->options;
}
static void hk_query_dealloc(void *self, void *sel) {
    (void)sel;
    hk_query_clear(self);
}

/* Matching samples retained into a fresh NSArray (save order). */
static void *hk_fetch_samples(const char *type_id, unsigned long limit) {
    pthread_mutex_lock(&hk_lock);
    long cap = 0, count = 0;
    void **items = NULL;
    for (long i = 0; i < hk_sample_count; i++) {
        InaHKSample *s = hk_samples[i];
        const char *id_ = hk_identifier_of(s->type);
        if (!id_ || strcmp(id_, type_id)) continue;
        if (limit != 0 && (unsigned long)count >= limit) break;
        if (count == cap) {
            cap = cap ? cap * 2 : 16;
            items = realloc(items, (size_t)cap * sizeof(void *));
        }
        items[count++] = hk_samples[i];
    }
    void *array = ina_nsarray_new(items, count);
    free(items);
    pthread_mutex_unlock(&hk_lock);
    return array;
}

static void hk_statistics_clear(InaHKStatistics *s) {
    release_obj(s->type); s->type = NULL;
    release_obj(s->sum); s->sum = NULL;
    release_obj(s->average); s->average = NULL;
    release_obj(s->minimum); s->minimum = NULL;
    release_obj(s->maximum); s->maximum = NULL;
    release_obj(s->most_recent); s->most_recent = NULL;
}
static void *hk_statistics_build(void *type, long options) {
    const char *type_id = hk_identifier_of(type);
    InaHKStatistics *stats =
        ina_alloc_object(&ina_def_HKStatistics.cls);
    if (!stats) return NULL;
    set_obj(&stats->type, type);
    if (!type_id) return stats;
    void *samples = hk_fetch_samples(type_id, 0);
    unsigned long n = array_count(samples);
    if (n == 0) {
        release_obj(samples);
        return stats; /* aggregates stay nil, as on the real API */
    }
    double sum = 0, min = 0, max = 0, recent = 0;
    void *unit = NULL;
    for (unsigned long i = 0; i < n; i++) {
        InaHKSample *s = array_at(samples, i);
        InaHKQuantity *q = s->quantity;
        double v = q ? q->value : 0;
        if (i == 0) { min = max = v; unit = q ? q->unit : NULL; }
        if (v < min) min = v;
        if (v > max) max = v;
        sum += v;
        recent = v;
    }
    if (!unit) unit = hk_unit_new("count");
    else retain_obj(unit);
    if (options & HK_STAT_SUM)
        stats->sum = hk_quantity_new(unit, sum);
    if (options & HK_STAT_AVERAGE)
        stats->average = hk_quantity_new(unit, sum / (double)n);
    if (options & HK_STAT_MIN)
        stats->minimum = hk_quantity_new(unit, min);
    if (options & HK_STAT_MAX)
        stats->maximum = hk_quantity_new(unit, max);
    if (options & HK_STAT_MOST_RECENT)
        stats->most_recent = hk_quantity_new(unit, recent);
    release_obj(unit);
    release_obj(samples);
    return stats;
}
#define HK_STATS_GETTER(name, field)                                     \
    static void *name(void *self, void *sel) {                           \
        (void)sel; return ((InaHKStatistics *)self)->field;              \
    }
HK_STATS_GETTER(hk_stats_type, type)
HK_STATS_GETTER(hk_stats_sum, sum)
HK_STATS_GETTER(hk_stats_average, average)
HK_STATS_GETTER(hk_stats_minimum, minimum)
HK_STATS_GETTER(hk_stats_maximum, maximum)
HK_STATS_GETTER(hk_stats_recent, most_recent)
#undef HK_STATS_GETTER
static void *hk_stats_sources(void *self, void *sel) {
    (void)self; (void)sel;
    return ina_nsarray_new(NULL, 0);
}
static void hk_statistics_dealloc(void *self, void *sel) {
    (void)sel;
    hk_statistics_clear(self);
}

static void hk_execute_query(void *self, void *sel, void *query) {
    (void)self; (void)sel;
    if (!query || !ina_is_kind_of(query, &ina_def_HKQuery.cls)) return;
    InaHKQuery *q = query;
    const char *type_id = hk_identifier_of(q->type);
    if (ina_is_kind_of(query, &ina_def_HKSampleQuery.cls)) {
        if (!type_id) {
            void *error = make_error(HKErrorDomain,
                                     HK_ERR_INVALID_ARGUMENT,
                                     "Sample query has no sample type.");
            invoke_query_block(q->handler, query, NULL, error);
            release_obj(error);
            return;
        }
        void *results = hk_fetch_samples(type_id, q->limit);
        invoke_query_block(q->handler, query, results, NULL);
        release_obj(results);
    } else if (ina_is_kind_of(query, &ina_def_HKStatisticsQuery.cls)) {
        if (!type_id) {
            void *error = make_error(HKErrorDomain,
                                     HK_ERR_INVALID_ARGUMENT,
                                     "Statistics query has no type.");
            invoke_query_block(q->handler, query, NULL, error);
            release_obj(error);
            return;
        }
        void *stats = hk_statistics_build(q->type, q->options);
        invoke_query_block(q->handler, query, stats, NULL);
        release_obj(stats);
    }
    /* Unknown HKQuery subclass: no handler shape we know; inert. */
}
static void hk_stop_query(void *self, void *sel, void *query) {
    (void)self; (void)sel; (void)query; /* already ran synchronously */
}

/* ---------------- SKProduct ---------------- */
static void *sk_product_new(const char *identifier, const char *title,
                            const char *desc, double price) {
    InaSKProduct *p = ina_alloc_object(&ina_def_SKProduct.cls);
    if (!p) return NULL;
    p->identifier = new_str(identifier);
    p->title = new_str(title);
    p->desc = new_str(desc);
    p->price = ina_nsnumber_new_double(price);
    return p;
}
#define SK_PRODUCT_GETTER(name, field)                                   \
    static void *name(void *self, void *sel) {                           \
        (void)sel; return ((InaSKProduct *)self)->field;                 \
    }
SK_PRODUCT_GETTER(sk_product_identifier, identifier)
SK_PRODUCT_GETTER(sk_product_title, title)
SK_PRODUCT_GETTER(sk_product_desc, desc)
SK_PRODUCT_GETTER(sk_product_price, price)
#undef SK_PRODUCT_GETTER
static void *sk_product_nil(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static void *sk_product_empty(void *self, void *sel) {
    (void)self; (void)sel; return ina_nsarray_new(NULL, 0);
}
static int sk_product_downloadable(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static void sk_product_dealloc(void *self, void *sel) {
    (void)sel;
    InaSKProduct *p = self;
    release_obj(p->identifier);
    release_obj(p->title);
    release_obj(p->desc);
    release_obj(p->price);
}

/* ---------------- local catalog JSON ----------------
   INA_STORE_PRODUCTS_JSON: a JSON array of objects, or an object
   with a "products" array. Each object: productIdentifier
   (required string), localizedTitle, localizedDescription,
   price (number or numeric string). This is a small purpose-built
   parser, not a general JSON engine: unknown fields are skipped. */
struct InaCatalogEntry {
    char *identifier, *title, *desc;
    double price;
};
static long sk_last_product_count;

static void sk_skip_ws(const char **p) {
    while (**p == ' ' || **p == '\t' || **p == '\n' || **p == '\r')
        (*p)++;
}
/* Parse a JSON string into a malloc'd UTF-8 string, NULL on error. */
static char *sk_parse_json_string(const char **p) {
    if (**p != '"') return NULL;
    (*p)++;
    size_t cap = 32, len = 0;
    char *out = malloc(cap);
    while (**p && **p != '"') {
        unsigned long cp;
        if (**p == '\\') {
            (*p)++;
            switch (**p) {
            case '"': cp = '"'; break;
            case '\\': cp = '\\'; break;
            case '/': cp = '/'; break;
            case 'b': cp = '\b'; break;
            case 'f': cp = '\f'; break;
            case 'n': cp = '\n'; break;
            case 'r': cp = '\r'; break;
            case 't': cp = '\t'; break;
            case 'u': {
                cp = 0;
                for (int i = 0; i < 4; i++) {
                    (*p)++;
                    char c = **p;
                    cp <<= 4;
                    if (c >= '0' && c <= '9') cp |= (unsigned long)(c - '0');
                    else if (c >= 'a' && c <= 'f')
                        cp |= (unsigned long)(c - 'a' + 10);
                    else if (c >= 'A' && c <= 'F')
                        cp |= (unsigned long)(c - 'A' + 10);
                    else { free(out); return NULL; }
                }
                break;
            }
            default: free(out); return NULL;
            }
            (*p)++;
        } else {
            cp = (unsigned char)**p;
            (*p)++;
            /* Copy raw UTF-8 bytes through unchanged. */
            if (len + 2 > cap) { cap *= 2; out = realloc(out, cap); }
            out[len++] = (char)cp;
            continue;
        }
        char utf8[4];
        int n;
        if (cp < 0x80) { utf8[0] = (char)cp; n = 1; }
        else if (cp < 0x800) {
            utf8[0] = (char)(0xC0 | (cp >> 6));
            utf8[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
        } else {
            utf8[0] = (char)(0xE0 | (cp >> 12));
            utf8[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
            utf8[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
        }
        if (len + (size_t)n + 1 > cap) {
            while (len + (size_t)n + 1 > cap) cap *= 2;
            out = realloc(out, cap);
        }
        memcpy(out + len, utf8, (size_t)n);
        len += (size_t)n;
    }
    if (**p != '"') { free(out); return NULL; }
    (*p)++;
    if (len + 1 > cap) out = realloc(out, len + 1);
    out[len] = '\0';
    return out;
}
/* Skip any JSON value. Returns 0 on malformed input. */
static int sk_skip_json_value(const char **p) {
    sk_skip_ws(p);
    if (**p == '"') {
        char *s = sk_parse_json_string(p);
        if (!s) return 0;
        free(s);
        return 1;
    }
    if (**p == '{' || **p == '[') {
        char open = **p, close = open == '{' ? '}' : ']';
        (*p)++;
        sk_skip_ws(p);
        if (**p == close) { (*p)++; return 1; }
        for (;;) {
            if (open == '{') {
                sk_skip_ws(p);
                char *key = sk_parse_json_string(p);
                if (!key) return 0;
                free(key);
                sk_skip_ws(p);
                if (**p != ':') return 0;
                (*p)++;
            }
            if (!sk_skip_json_value(p)) return 0;
            sk_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == close) { (*p)++; return 1; }
            return 0;
        }
    }
    /* number / true / false / null: consume to a delimiter */
    const char *start = *p;
    while (**p && !strchr(",}] \t\n\r", **p)) (*p)++;
    return *p > start;
}
static void sk_free_catalog(struct InaCatalogEntry *entries, long count) {
    for (long i = 0; i < count; i++) {
        free(entries[i].identifier);
        free(entries[i].title);
        free(entries[i].desc);
    }
    free(entries);
}
/* Parse one product object at *p. Returns 1 and fills entry (which
   may have identifier NULL for a skipped object), 0 on malformed. */
static int sk_parse_product_object(const char **p,
                                   struct InaCatalogEntry *entry) {
    memset(entry, 0, sizeof(*entry));
    sk_skip_ws(p);
    if (**p != '{') return sk_skip_json_value(p);
    (*p)++;
    sk_skip_ws(p);
    if (**p == '}') { (*p)++; return 1; }
    for (;;) {
        sk_skip_ws(p);
        char *key = sk_parse_json_string(p);
        if (!key) return 0;
        sk_skip_ws(p);
        if (**p != ':') { free(key); return 0; }
        (*p)++;
        sk_skip_ws(p);
        int is_id = !strcmp(key, "productIdentifier") ||
                    !strcmp(key, "id");
        int is_title = !strcmp(key, "localizedTitle") ||
                       !strcmp(key, "title");
        int is_desc = !strcmp(key, "localizedDescription") ||
                      !strcmp(key, "description");
        int is_price = !strcmp(key, "price");
        free(key);
        if ((is_id || is_title || is_desc) && **p == '"') {
            char *value = sk_parse_json_string(p);
            if (!value) return 0;
            char **slot = is_id ? &entry->identifier
                          : is_title ? &entry->title : &entry->desc;
            free(*slot);
            *slot = value;
        } else if (is_price && **p == '"') {
            char *value = sk_parse_json_string(p);
            if (!value) return 0;
            entry->price = strtod(value, NULL);
            free(value);
        } else if (is_price) {
            char *end = NULL;
            entry->price = strtod(*p, &end);
            if (end == *p) return 0;
            *p = end;
        } else if (!sk_skip_json_value(p)) {
            return 0;
        }
        sk_skip_ws(p);
        if (**p == ',') { (*p)++; continue; }
        if (**p == '}') { (*p)++; return 1; }
        return 0;
    }
}
/* Returns entry count >= 0, or -1 on malformed JSON. Unset/empty
   env is a valid empty catalog (count 0). */
static long sk_load_catalog(struct InaCatalogEntry **out) {
    *out = NULL;
    const char *json = getenv("INA_STORE_PRODUCTS_JSON");
    if (!json || !json[0]) json = getenv("INA_STOREKIT_PRODUCTS_JSON");
    if (!json || !json[0]) return 0;
    const char *p = json;
    sk_skip_ws(&p);
    if (*p == '{') {
        /* {"products": [...]} wrapper: find the array, skip the rest
           of the wrapper by scanning for the products key. */
        const char *scan = p;
        int found = 0;
        while (*scan) {
            if (*scan == '"') {
                const char *s = scan;
                char *key = sk_parse_json_string(&s);
                if (!key) return -1;
                int is_products = !strcmp(key, "products");
                free(key);
                scan = s;
                if (is_products) {
                    sk_skip_ws(&scan);
                    if (*scan == ':') {
                        scan++;
                        sk_skip_ws(&scan);
                        if (*scan == '[') { p = scan; found = 1; }
                    }
                    break;
                }
            } else {
                scan++;
            }
        }
        if (!found) return -1;
    }
    if (*p != '[') return -1;
    p++;
    long count = 0, cap = 0;
    struct InaCatalogEntry *entries = NULL;
    sk_skip_ws(&p);
    if (*p == ']') { p++; *out = NULL; return 0; }
    for (;;) {
        struct InaCatalogEntry entry;
        if (!sk_parse_product_object(&p, &entry)) {
            sk_free_catalog(entries, count);
            return -1;
        }
        if (entry.identifier && entry.identifier[0] &&
            count < INA_SK_MAX_PRODUCTS) {
            if (count == cap) {
                cap = cap ? cap * 2 : 8;
                entries = realloc(entries,
                                  (size_t)cap * sizeof(*entries));
            }
            entries[count++] = entry;
        } else {
            free(entry.identifier);
            free(entry.title);
            free(entry.desc);
        }
        sk_skip_ws(&p);
        if (*p == ',') { p++; continue; }
        if (*p == ']') { p++; break; }
        sk_free_catalog(entries, count);
        return -1;
    }
    *out = entries;
    return count;
}

/* ---------------- SKRequest / SKProductsRequest ---------------- */
static void sk_request_clear(InaSKRequest *r) {
    r->delegate = NULL;
    release_obj(r->identifiers); r->identifiers = NULL;
    r->cancelled = 0;
}
static void *sk_request_init(void *self, void *sel) {
    (void)sel;
    sk_request_clear(self);
    return self;
}
static void *sk_products_request_init(void *self, void *sel,
                                      void *identifiers) {
    (void)sel;
    InaSKRequest *r = self;
    sk_request_clear(r);
    if (identifiers &&
        ina_is_kind_of(identifiers, &ina_def_NSArray.cls)) {
        set_obj(&r->identifiers, identifiers);
    } else if (is_string_obj(identifiers)) {
        void *items[1] = { copy_str_obj(identifiers) };
        r->identifiers = ina_nsarray_new(items, 1);
        release_obj(items[0]);
    } else {
        r->identifiers = ina_nsarray_new(NULL, 0);
    }
    return self;
}
static void *sk_request_delegate(void *self, void *sel) {
    (void)sel; return ((InaSKRequest *)self)->delegate;
}
static void sk_request_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaSKRequest *)self)->delegate = delegate; /* assign */
}
static void sk_request_cancel(void *self, void *sel) {
    (void)sel;
    ((InaSKRequest *)self)->cancelled = 1;
}
static void sk_request_start(void *self, void *sel) {
    (void)self; (void)sel; /* plain SKRequest: nothing to do */
}
static void sk_products_request_start(void *self, void *sel) {
    (void)sel;
    InaSKRequest *r = self;
    if (r->cancelled) return;
    struct InaCatalogEntry *catalog = NULL;
    long catalog_count = sk_load_catalog(&catalog);
    if (catalog_count < 0) {
        void *error = make_error(SKErrorDomain, SK_ERR_UNKNOWN,
                                 "INA_STORE_PRODUCTS_JSON is not a "
                                 "valid local product catalog.");
        call_delegate_2(r->delegate, "request:didFailWithError:",
                        self, error);
        release_obj(error);
        return;
    }
    sk_last_product_count = catalog_count;
    unsigned long requested = array_count(r->identifiers);
    void **products = calloc(requested ? requested : 1, sizeof(void *));
    void **invalid = calloc(requested ? requested : 1, sizeof(void *));
    long product_count = 0, invalid_count = 0;
    for (unsigned long i = 0; i < requested; i++) {
        void *item = array_at(r->identifiers, i);
        const char *id_ = is_string_obj(item) ? ina_nsstring_utf8(item)
                                              : NULL;
        struct InaCatalogEntry *found = NULL;
        if (id_)
            for (long j = 0; j < catalog_count; j++)
                if (!strcmp(catalog[j].identifier, id_)) {
                    found = &catalog[j];
                    break;
                }
        if (found) {
            products[product_count++] = sk_product_new(
                found->identifier,
                found->title ? found->title : found->identifier,
                found->desc ? found->desc : "", found->price);
        } else {
            invalid[invalid_count++] =
                new_str(id_ ? id_ : "");
        }
    }
    sk_free_catalog(catalog, catalog_count);
    InaSKResponse *response =
        ina_alloc_object(&ina_def_SKProductsResponse.cls);
    if (response) {
        response->products = ina_nsarray_new(products, product_count);
        response->invalid = ina_nsarray_new(invalid, invalid_count);
    }
    for (long i = 0; i < product_count; i++) release_obj(products[i]);
    for (long i = 0; i < invalid_count; i++) release_obj(invalid[i]);
    free(products);
    free(invalid);
    if (!r->cancelled && response) {
        call_delegate_2(r->delegate,
                        "productsRequest:didReceiveResponse:", self,
                        response);
        call_delegate_1(r->delegate, "requestDidFinish:", self);
    }
    release_obj(response);
}
static void sk_request_dealloc(void *self, void *sel) {
    (void)sel;
    sk_request_clear(self);
}
static void *sk_response_products(void *self, void *sel) {
    (void)sel; return ((InaSKResponse *)self)->products;
}
static void *sk_response_invalid(void *self, void *sel) {
    (void)sel; return ((InaSKResponse *)self)->invalid;
}
static void sk_response_dealloc(void *self, void *sel) {
    (void)sel;
    InaSKResponse *r = self;
    release_obj(r->products);
    release_obj(r->invalid);
}

/* ---------------- SKPayment ---------------- */
static void sk_payment_clear(InaSKPayment *p) {
    release_obj(p->product_id); p->product_id = NULL;
    release_obj(p->username); p->username = NULL;
    p->quantity = 1;
    p->simulates = 0;
}
static void sk_payment_fill(InaSKPayment *p, void *product) {
    sk_payment_clear(p);
    if (product && ina_is_kind_of(product, &ina_def_SKProduct.cls))
        p->product_id =
            copy_str_obj(((InaSKProduct *)product)->identifier);
    else if (is_string_obj(product))
        p->product_id = copy_str_obj(product);
}
static void *sk_payment_with(InaClass *cls, void *sel, void *product) {
    (void)cls; (void)sel;
    if (!product) return NULL;
    InaSKPayment *p = ina_alloc_object(&ina_def_SKPayment.cls);
    if (!p) return NULL;
    sk_payment_fill(p, product);
    return p;
}
static void *sk_payment_init(void *self, void *sel, void *product) {
    (void)sel;
    sk_payment_fill(self, product);
    return self;
}
static void *sk_payment_product_id(void *self, void *sel) {
    (void)sel; return ((InaSKPayment *)self)->product_id;
}
static long sk_payment_quantity(void *self, void *sel) {
    (void)sel; return ((InaSKPayment *)self)->quantity;
}
static void sk_payment_set_quantity(void *self, void *sel, long quantity) {
    (void)sel;
    ((InaSKPayment *)self)->quantity = quantity < 1 ? 1 : quantity;
}
static void *sk_payment_username(void *self, void *sel) {
    (void)sel; return ((InaSKPayment *)self)->username;
}
static void sk_payment_set_username(void *self, void *sel, void *username) {
    (void)sel;
    InaSKPayment *p = self;
    release_obj(p->username);
    p->username = is_string_obj(username) ? copy_str_obj(username) : NULL;
}
static void *sk_payment_request_data(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static int sk_payment_simulates(void *self, void *sel) {
    (void)sel; return ((InaSKPayment *)self)->simulates;
}
static void sk_payment_set_simulates(void *self, void *sel, int simulates) {
    (void)sel;
    ((InaSKPayment *)self)->simulates = simulates;
}
static void sk_payment_dealloc(void *self, void *sel) {
    (void)sel;
    sk_payment_clear(self);
}

/* ---------------- SKPaymentTransaction ---------------- */
static long sk_txn_state(void *self, void *sel) {
    (void)sel; return ((InaSKTransaction *)self)->state;
}
static void *sk_txn_payment(void *self, void *sel) {
    (void)sel; return ((InaSKTransaction *)self)->payment;
}
static void *sk_txn_error(void *self, void *sel) {
    (void)sel; return ((InaSKTransaction *)self)->error;
}
static void *sk_txn_nil(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static void *sk_txn_empty(void *self, void *sel) {
    (void)self; (void)sel; return ina_nsarray_new(NULL, 0);
}
static void sk_txn_dealloc(void *self, void *sel) {
    (void)sel;
    InaSKTransaction *t = self;
    release_obj(t->payment);
    release_obj(t->error);
}

/* ---------------- SKPaymentQueue ---------------- */
static pthread_mutex_t sk_lock = PTHREAD_MUTEX_INITIALIZER;
static InaSKQueue *sk_singleton;
static int sk_warned_no_store;

static void *sk_queue_default(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    pthread_mutex_lock(&sk_lock);
    if (!sk_singleton) {
        sk_singleton = ina_alloc_object(&ina_def_SKPaymentQueue.cls);
        if (sk_singleton) make_immortal(sk_singleton);
    }
    void *result = sk_singleton;
    pthread_mutex_unlock(&sk_lock);
    return result;
}
static int sk_can_make_payments(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return 0; /* no App Store / payment backend in this runtime */
}
static void sk_queue_add_observer(void *self, void *sel, void *observer) {
    (void)sel;
    if (!observer) return;
    InaSKQueue *q = self;
    pthread_mutex_lock(&sk_lock);
    int present = 0;
    for (long i = 0; i < q->observer_count; i++)
        if (q->observers[i] == observer) present = 1;
    if (!present && q->observer_count < INA_SK_MAX_OBSERVERS) {
        if (q->observer_count == q->observer_cap) {
            q->observer_cap = q->observer_cap ? q->observer_cap * 2 : 4;
            q->observers = realloc(q->observers,
                                   (size_t)q->observer_cap *
                                       sizeof(void *));
        }
        q->observers[q->observer_count++] = observer; /* not retained */
    }
    pthread_mutex_unlock(&sk_lock);
}
static void sk_queue_remove_observer(void *self, void *sel, void *observer) {
    (void)sel;
    InaSKQueue *q = self;
    pthread_mutex_lock(&sk_lock);
    for (long i = 0; i < q->observer_count; i++) {
        if (q->observers[i] == observer) {
            memmove(&q->observers[i], &q->observers[i + 1],
                    (size_t)(q->observer_count - i - 1) * sizeof(void *));
            q->observer_count--;
            break;
        }
    }
    pthread_mutex_unlock(&sk_lock);
}
/* Snapshot observers under the lock; call them without it. */
static void **sk_observer_snapshot(InaSKQueue *q, long *out_count) {
    pthread_mutex_lock(&sk_lock);
    *out_count = q->observer_count;
    void **copy = malloc((size_t)(*out_count ? *out_count : 1) *
                         sizeof(void *));
    memcpy(copy, q->observers, (size_t)*out_count * sizeof(void *));
    pthread_mutex_unlock(&sk_lock);
    return copy;
}
static void sk_queue_add_payment(void *self, void *sel, void *payment) {
    (void)sel;
    InaSKQueue *q = self;
    InaSKTransaction *txn =
        ina_alloc_object(&ina_def_SKPaymentTransaction.cls);
    if (!txn) return;
    txn->state = SK_TXN_FAILED;
    set_obj(&txn->payment, payment);
    txn->error = make_error(
        SKErrorDomain, SK_ERR_PAYMENT_NOT_ALLOWED,
        "Payments are not available: this runtime has no App Store "
        "or payment backend, so the payment was rejected and "
        "nothing was charged.");
    int warn = 0;
    pthread_mutex_lock(&sk_lock);
    if (q->transaction_count == q->transaction_cap) {
        q->transaction_cap = q->transaction_cap ? q->transaction_cap * 2
                                                : 4;
        q->transactions = realloc(q->transactions,
                                  (size_t)q->transaction_cap *
                                      sizeof(void *));
    }
    q->transactions[q->transaction_count++] = retain_obj(txn);
    if (!sk_warned_no_store) { sk_warned_no_store = 1; warn = 1; }
    pthread_mutex_unlock(&sk_lock);
    if (warn)
        fprintf(stderr, "[ina] SKPaymentQueue: payment rejected; no "
                        "App Store/payment backend in this runtime\n");
    void *items[1] = { txn };
    void *array = ina_nsarray_new(items, 1);
    long observer_count = 0;
    void **observers = sk_observer_snapshot(q, &observer_count);
    for (long i = 0; i < observer_count; i++)
        call_delegate_2(observers[i], "paymentQueue:updatedTransactions:",
                        self, array);
    free(observers);
    release_obj(array);
    release_obj(txn);
}
static void *sk_queue_transactions(void *self, void *sel) {
    (void)sel;
    InaSKQueue *q = self;
    pthread_mutex_lock(&sk_lock);
    void *array = ina_nsarray_new(q->transactions, q->transaction_count);
    pthread_mutex_unlock(&sk_lock);
    return array;
}
static void sk_queue_finish(void *self, void *sel, void *transaction) {
    (void)sel;
    InaSKQueue *q = self;
    pthread_mutex_lock(&sk_lock);
    for (long i = 0; i < q->transaction_count; i++) {
        if (q->transactions[i] == transaction) {
            release_obj(q->transactions[i]);
            memmove(&q->transactions[i], &q->transactions[i + 1],
                    (size_t)(q->transaction_count - i - 1) *
                        sizeof(void *));
            q->transaction_count--;
            break;
        }
    }
    pthread_mutex_unlock(&sk_lock);
}
static void sk_queue_restore(void *self, void *sel) {
    (void)sel;
    InaSKQueue *q = self;
    void *error = make_error(
        SKErrorDomain, SK_ERR_PAYMENT_NOT_ALLOWED,
        "Restore is not available: this runtime has no App Store "
        "account and no purchases exist to restore.");
    long observer_count = 0;
    void **observers = sk_observer_snapshot(q, &observer_count);
    for (long i = 0; i < observer_count; i++)
        call_delegate_2(
            observers[i],
            "paymentQueue:restoreCompletedTransactionsFailedWithError:",
            self, error);
    free(observers);
    release_obj(error);
}
static void sk_queue_restore_username(void *self, void *sel,
                                      void *username) {
    (void)username;
    sk_queue_restore(self, sel);
}
static void sk_queue_dealloc(void *self, void *sel) {
    (void)sel;
    InaSKQueue *q = self;
    pthread_mutex_lock(&sk_lock);
    free(q->observers); q->observers = NULL;
    q->observer_count = q->observer_cap = 0;
    for (long i = 0; i < q->transaction_count; i++)
        release_obj(q->transactions[i]);
    free(q->transactions); q->transactions = NULL;
    q->transaction_count = q->transaction_cap = 0;
    pthread_mutex_unlock(&sk_lock);
}

/* ---------------- host probes ---------------- */
int ina_store_can_make_payments(void) { return 0; }
long ina_store_product_count(void) { return sk_last_product_count; }
long ina_health_sample_count(void) {
    pthread_mutex_lock(&hk_lock);
    long count = hk_sample_count;
    pthread_mutex_unlock(&hk_lock);
    return count;
}
double ina_health_step_count_total(void) {
    pthread_mutex_lock(&hk_lock);
    double total = 0;
    for (long i = 0; i < hk_sample_count; i++) {
        InaHKSample *s = hk_samples[i];
        const char *id_ = hk_identifier_of(s->type);
        if (id_ && !strcmp(id_, "HKQuantityTypeIdentifierStepCount") &&
            s->quantity)
            total += ((InaHKQuantity *)s->quantity)->value;
    }
    pthread_mutex_unlock(&hk_lock);
    return total;
}

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}

static const InaHostMethod hktype_methods[] = {
    {"identifier", "@16@0:8", (void *)hk_type_identifier},
    {"dealloc", "v16@0:8", (void *)hk_type_dealloc},
};
static const InaHostMethod hktype_class_methods[] = {
    {"quantityTypeForIdentifier:", "@24@0:8@16",
     (void *)hk_quantity_type_for},
    {"categoryTypeForIdentifier:", "@24@0:8@16",
     (void *)hk_category_type_for},
};
InaHostClassDef ina_def_HKObjectType = {
    .methods = METHODS(hktype_methods),
    .class_methods = METHODS(hktype_class_methods),
    .name = "HKObjectType", .super_name = "NSObject",
    .instance_size = sizeof(InaHKType),
};
static const InaHostMethod hkquantitytype_methods[] = {
    {"isCompatibleWithUnit:", "B24@0:8@16", (void *)hk_type_compatible},
};
InaHostClassDef ina_def_HKQuantityType = {
    .methods = METHODS(hkquantitytype_methods),
    .class_methods = NO_METHODS,
    .name = "HKQuantityType", .super_name = "HKObjectType",
    .instance_size = sizeof(InaHKType),
};
InaHostClassDef ina_def_HKCategoryType = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "HKCategoryType", .super_name = "HKObjectType",
    .instance_size = sizeof(InaHKType),
};

static const InaHostMethod hkunit_methods[] = {
    {"unitString", "@16@0:8", (void *)hk_unit_string},
    {"dealloc", "v16@0:8", (void *)hk_unit_dealloc},
};
static const InaHostMethod hkunit_class_methods[] = {
    {"countUnit", "@16@0:8", (void *)hk_unit_count},
    {"unitFromString:", "@24@0:8@16", (void *)hk_unit_from_string},
};
InaHostClassDef ina_def_HKUnit = {
    .methods = METHODS(hkunit_methods),
    .class_methods = METHODS(hkunit_class_methods),
    .name = "HKUnit", .super_name = "NSObject",
    .instance_size = sizeof(InaHKUnit),
};

static const InaHostMethod hkquantity_methods[] = {
    {"initWithUnit:doubleValue:", "@32@0:8@16d24",
     (void *)hk_quantity_init},
    {"doubleValueForUnit:", "d24@0:8@16",
     (void *)hk_quantity_double_for},
    {"isCompatibleWithUnit:", "B24@0:8@16",
     (void *)hk_quantity_compatible},
    {"dealloc", "v16@0:8", (void *)hk_quantity_dealloc},
};
static const InaHostMethod hkquantity_class_methods[] = {
    {"quantityWithUnit:doubleValue:", "@32@0:8@16d24",
     (void *)hk_quantity_with},
};
InaHostClassDef ina_def_HKQuantity = {
    .methods = METHODS(hkquantity_methods),
    .class_methods = METHODS(hkquantity_class_methods),
    .name = "HKQuantity", .super_name = "NSObject",
    .instance_size = sizeof(InaHKQuantity),
};

static const InaHostMethod hksample_methods[] = {
    {"sampleType", "@16@0:8", (void *)hk_sample_type},
    {"startDate", "@16@0:8", (void *)hk_sample_start},
    {"endDate", "@16@0:8", (void *)hk_sample_end},
    {"UUID", "@16@0:8", (void *)hk_sample_uuid},
    {"metadata", "@16@0:8", (void *)hk_sample_nil},
    {"sourceRevision", "@16@0:8", (void *)hk_sample_nil},
    {"device", "@16@0:8", (void *)hk_sample_nil},
    {"dealloc", "v16@0:8", (void *)hk_sample_dealloc},
};
InaHostClassDef ina_def_HKSample = {
    .methods = METHODS(hksample_methods), .class_methods = NO_METHODS,
    .name = "HKSample", .super_name = "NSObject",
    .instance_size = sizeof(InaHKSample),
};
static const InaHostMethod hkquantitysample_methods[] = {
    {"initWithType:quantity:startDate:endDate:",
     "@48@0:8@16@24@32@40", (void *)hk_sample_init},
    {"quantityType", "@16@0:8", (void *)hk_sample_type},
    {"quantity", "@16@0:8", (void *)hk_sample_quantity},
};
static const InaHostMethod hkquantitysample_class_methods[] = {
    {"quantitySampleWithType:quantity:startDate:endDate:",
     "@48@0:8@16@24@32@40", (void *)hk_sample_with},
};
InaHostClassDef ina_def_HKQuantitySample = {
    .methods = METHODS(hkquantitysample_methods),
    .class_methods = METHODS(hkquantitysample_class_methods),
    .name = "HKQuantitySample", .super_name = "HKSample",
    .instance_size = sizeof(InaHKSample),
};

static const InaHostMethod hkquery_methods[] = {
    {"predicate", "@16@0:8", (void *)hk_query_predicate},
    {"dealloc", "v16@0:8", (void *)hk_query_dealloc},
};
InaHostClassDef ina_def_HKQuery = {
    .methods = METHODS(hkquery_methods), .class_methods = NO_METHODS,
    .name = "HKQuery", .super_name = "NSObject",
    .instance_size = sizeof(InaHKQuery),
};
static const InaHostMethod hksamplequery_methods[] = {
    {"initWithSampleType:predicate:limit:sortDescriptors:"
     "resultsHandler:",
     "@56@0:8@16@24Q32@40@?48", (void *)hk_sample_query_init},
    {"sampleType", "@16@0:8", (void *)hk_query_type},
    {"limit", "Q16@0:8", (void *)hk_query_limit},
};
InaHostClassDef ina_def_HKSampleQuery = {
    .methods = METHODS(hksamplequery_methods),
    .class_methods = NO_METHODS,
    .name = "HKSampleQuery", .super_name = "HKQuery",
    .instance_size = sizeof(InaHKQuery),
};
static const InaHostMethod hkstatisticsquery_methods[] = {
    {"initWithQuantityType:quantitySamplePredicate:options:"
     "completionHandler:",
     "@48@0:8@16@24q32@?40", (void *)hk_statistics_query_init},
    {"quantityType", "@16@0:8", (void *)hk_query_type},
    {"options", "q16@0:8", (void *)hk_query_options},
};
InaHostClassDef ina_def_HKStatisticsQuery = {
    .methods = METHODS(hkstatisticsquery_methods),
    .class_methods = NO_METHODS,
    .name = "HKStatisticsQuery", .super_name = "HKQuery",
    .instance_size = sizeof(InaHKQuery),
};

static const InaHostMethod hkstatistics_methods[] = {
    {"quantityType", "@16@0:8", (void *)hk_stats_type},
    {"sumQuantity", "@16@0:8", (void *)hk_stats_sum},
    {"averageQuantity", "@16@0:8", (void *)hk_stats_average},
    {"minimumQuantity", "@16@0:8", (void *)hk_stats_minimum},
    {"maximumQuantity", "@16@0:8", (void *)hk_stats_maximum},
    {"mostRecentQuantity", "@16@0:8", (void *)hk_stats_recent},
    {"startDate", "@16@0:8", (void *)hk_sample_nil},
    {"endDate", "@16@0:8", (void *)hk_sample_nil},
    {"sources", "@16@0:8", (void *)hk_stats_sources},
    {"dealloc", "v16@0:8", (void *)hk_statistics_dealloc},
};
InaHostClassDef ina_def_HKStatistics = {
    .methods = METHODS(hkstatistics_methods),
    .class_methods = NO_METHODS,
    .name = "HKStatistics", .super_name = "NSObject",
    .instance_size = sizeof(InaHKStatistics),
};

static const InaHostMethod hkstore_methods[] = {
    {"init", "@16@0:8", (void *)hk_store_init},
    {"requestAuthorizationToShareTypes:readTypes:completion:",
     "v40@0:8@16@24@?32", (void *)hk_request_authorization},
    {"authorizationStatusForType:", "q24@0:8@16",
     (void *)hk_authorization_status},
    {"getRequestStatusForAuthorizationToShareTypes:readTypes:"
     "completion:",
     "v40@0:8@16@24@?32", (void *)hk_get_request_status},
    {"saveObject:withCompletion:", "v32@0:8@16@?24",
     (void *)hk_save_objects},
    {"saveObjects:withCompletion:", "v32@0:8@16@?24",
     (void *)hk_save_objects},
    {"deleteObject:withCompletion:", "v32@0:8@16@?24",
     (void *)hk_delete_object},
    {"executeQuery:", "v24@0:8@16", (void *)hk_execute_query},
    {"stopQuery:", "v24@0:8@16", (void *)hk_stop_query},
};
static const InaHostMethod hkstore_class_methods[] = {
    {"isHealthDataAvailable", "B16@0:8", (void *)hk_is_available},
};
InaHostClassDef ina_def_HKHealthStore = {
    .methods = METHODS(hkstore_methods),
    .class_methods = METHODS(hkstore_class_methods),
    .name = "HKHealthStore", .super_name = "NSObject",
    .instance_size = sizeof(InaHKStore),
};

static const InaHostMethod skproduct_methods[] = {
    {"productIdentifier", "@16@0:8", (void *)sk_product_identifier},
    {"localizedTitle", "@16@0:8", (void *)sk_product_title},
    {"localizedDescription", "@16@0:8", (void *)sk_product_desc},
    {"price", "@16@0:8", (void *)sk_product_price},
    {"priceLocale", "@16@0:8", (void *)sk_product_nil},
    {"isDownloadable", "B16@0:8", (void *)sk_product_downloadable},
    {"downloadContentLengths", "@16@0:8", (void *)sk_product_empty},
    {"subscriptionGroupIdentifier", "@16@0:8",
     (void *)sk_product_nil},
    {"introductoryPrice", "@16@0:8", (void *)sk_product_nil},
    {"discounts", "@16@0:8", (void *)sk_product_empty},
    {"dealloc", "v16@0:8", (void *)sk_product_dealloc},
};
InaHostClassDef ina_def_SKProduct = {
    .methods = METHODS(skproduct_methods), .class_methods = NO_METHODS,
    .name = "SKProduct", .super_name = "NSObject",
    .instance_size = sizeof(InaSKProduct),
};

static const InaHostMethod skrequest_methods[] = {
    {"init", "@16@0:8", (void *)sk_request_init},
    {"delegate", "@16@0:8", (void *)sk_request_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)sk_request_set_delegate},
    {"start", "v16@0:8", (void *)sk_request_start},
    {"cancel", "v16@0:8", (void *)sk_request_cancel},
    {"dealloc", "v16@0:8", (void *)sk_request_dealloc},
};
InaHostClassDef ina_def_SKRequest = {
    .methods = METHODS(skrequest_methods), .class_methods = NO_METHODS,
    .name = "SKRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaSKRequest),
};
static const InaHostMethod skproductsrequest_methods[] = {
    {"initWithProductIdentifiers:", "@24@0:8@16",
     (void *)sk_products_request_init},
    {"start", "v16@0:8", (void *)sk_products_request_start},
};
InaHostClassDef ina_def_SKProductsRequest = {
    .methods = METHODS(skproductsrequest_methods),
    .class_methods = NO_METHODS,
    .name = "SKProductsRequest", .super_name = "SKRequest",
    .instance_size = sizeof(InaSKRequest),
};
static const InaHostMethod skresponse_methods[] = {
    {"products", "@16@0:8", (void *)sk_response_products},
    {"invalidProductIdentifiers", "@16@0:8",
     (void *)sk_response_invalid},
    {"dealloc", "v16@0:8", (void *)sk_response_dealloc},
};
InaHostClassDef ina_def_SKProductsResponse = {
    .methods = METHODS(skresponse_methods), .class_methods = NO_METHODS,
    .name = "SKProductsResponse", .super_name = "NSObject",
    .instance_size = sizeof(InaSKResponse),
};

static const InaHostMethod skpayment_methods[] = {
    {"initWithProduct:", "@24@0:8@16", (void *)sk_payment_init},
    {"productIdentifier", "@16@0:8", (void *)sk_payment_product_id},
    {"quantity", "q16@0:8", (void *)sk_payment_quantity},
    {"applicationUsername", "@16@0:8", (void *)sk_payment_username},
    {"requestData", "@16@0:8", (void *)sk_payment_request_data},
    {"simulatesAskToBuyInSandbox", "B16@0:8",
     (void *)sk_payment_simulates},
    {"dealloc", "v16@0:8", (void *)sk_payment_dealloc},
};
static const InaHostMethod skpayment_class_methods[] = {
    {"paymentWithProduct:", "@24@0:8@16", (void *)sk_payment_with},
};
InaHostClassDef ina_def_SKPayment = {
    .methods = METHODS(skpayment_methods),
    .class_methods = METHODS(skpayment_class_methods),
    .name = "SKPayment", .super_name = "NSObject",
    .instance_size = sizeof(InaSKPayment),
};
static const InaHostMethod skmutablepayment_methods[] = {
    {"setQuantity:", "v24@0:8q16", (void *)sk_payment_set_quantity},
    {"setApplicationUsername:", "v24@0:8@16",
     (void *)sk_payment_set_username},
    {"setSimulatesAskToBuyInSandbox:", "v24@0:8B16",
     (void *)sk_payment_set_simulates},
};
InaHostClassDef ina_def_SKMutablePayment = {
    .methods = METHODS(skmutablepayment_methods),
    .class_methods = NO_METHODS,
    .name = "SKMutablePayment", .super_name = "SKPayment",
    .instance_size = sizeof(InaSKPayment),
};

static const InaHostMethod sktxn_methods[] = {
    {"transactionState", "q16@0:8", (void *)sk_txn_state},
    {"payment", "@16@0:8", (void *)sk_txn_payment},
    {"error", "@16@0:8", (void *)sk_txn_error},
    {"transactionIdentifier", "@16@0:8", (void *)sk_txn_nil},
    {"transactionDate", "@16@0:8", (void *)sk_txn_nil},
    {"originalTransaction", "@16@0:8", (void *)sk_txn_nil},
    {"downloads", "@16@0:8", (void *)sk_txn_empty},
    {"dealloc", "v16@0:8", (void *)sk_txn_dealloc},
};
InaHostClassDef ina_def_SKPaymentTransaction = {
    .methods = METHODS(sktxn_methods), .class_methods = NO_METHODS,
    .name = "SKPaymentTransaction", .super_name = "NSObject",
    .instance_size = sizeof(InaSKTransaction),
};

static const InaHostMethod skqueue_methods[] = {
    {"addTransactionObserver:", "v24@0:8@16",
     (void *)sk_queue_add_observer},
    {"removeTransactionObserver:", "v24@0:8@16",
     (void *)sk_queue_remove_observer},
    {"addPayment:", "v24@0:8@16", (void *)sk_queue_add_payment},
    {"transactions", "@16@0:8", (void *)sk_queue_transactions},
    {"finishTransaction:", "v24@0:8@16", (void *)sk_queue_finish},
    {"restoreCompletedTransactions", "v16@0:8",
     (void *)sk_queue_restore},
    {"restoreCompletedTransactionsWithApplicationUsername:",
     "v24@0:8@16", (void *)sk_queue_restore_username},
    {"dealloc", "v16@0:8", (void *)sk_queue_dealloc},
};
static const InaHostMethod skqueue_class_methods[] = {
    {"defaultQueue", "@16@0:8", (void *)sk_queue_default},
    {"canMakePayments", "B16@0:8", (void *)sk_can_make_payments},
};
InaHostClassDef ina_def_SKPaymentQueue = {
    .methods = METHODS(skqueue_methods),
    .class_methods = METHODS(skqueue_class_methods),
    .name = "SKPaymentQueue", .super_name = "NSObject",
    .instance_size = sizeof(InaSKQueue),
};
#undef METHODS
#undef NO_METHODS

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_health_store(void) {
    ina_register_host_class(&ina_def_HKHealthStore);
    ina_register_host_class(&ina_def_HKObjectType);
    ina_register_host_class(&ina_def_HKQuantityType);
    ina_register_host_class(&ina_def_HKCategoryType);
    ina_register_host_class(&ina_def_HKUnit);
    ina_register_host_class(&ina_def_HKQuantity);
    ina_register_host_class(&ina_def_HKSample);
    ina_register_host_class(&ina_def_HKQuantitySample);
    ina_register_host_class(&ina_def_HKQuery);
    ina_register_host_class(&ina_def_HKSampleQuery);
    ina_register_host_class(&ina_def_HKStatistics);
    ina_register_host_class(&ina_def_HKStatisticsQuery);
    ina_register_host_class(&ina_def_SKProduct);
    ina_register_host_class(&ina_def_SKRequest);
    ina_register_host_class(&ina_def_SKProductsRequest);
    ina_register_host_class(&ina_def_SKProductsResponse);
    ina_register_host_class(&ina_def_SKPayment);
    ina_register_host_class(&ina_def_SKMutablePayment);
    ina_register_host_class(&ina_def_SKPaymentTransaction);
    ina_register_host_class(&ina_def_SKPaymentQueue);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_health_store_symbols[] = {
    CLS_SYM(HKHealthStore), CLS_SYM(HKObjectType),
    CLS_SYM(HKQuantityType), CLS_SYM(HKCategoryType), CLS_SYM(HKUnit),
    CLS_SYM(HKQuantity), CLS_SYM(HKSample), CLS_SYM(HKQuantitySample),
    CLS_SYM(HKQuery), CLS_SYM(HKSampleQuery), CLS_SYM(HKStatistics),
    CLS_SYM(HKStatisticsQuery), CLS_SYM(SKProduct), CLS_SYM(SKRequest),
    CLS_SYM(SKProductsRequest), CLS_SYM(SKProductsResponse),
    CLS_SYM(SKPayment), CLS_SYM(SKMutablePayment),
    CLS_SYM(SKPaymentTransaction), CLS_SYM(SKPaymentQueue),
    {"_HKErrorDomain", &HKErrorDomain},
    {"_HKQuantityTypeIdentifierStepCount",
     &HKQuantityTypeIdentifierStepCount},
    {"_HKQuantityTypeIdentifierHeartRate",
     &HKQuantityTypeIdentifierHeartRate},
    {"_HKQuantityTypeIdentifierDistanceWalkingRunning",
     &HKQuantityTypeIdentifierDistanceWalkingRunning},
    {"_HKQuantityTypeIdentifierActiveEnergyBurned",
     &HKQuantityTypeIdentifierActiveEnergyBurned},
    {"_HKQuantityTypeIdentifierBodyMass",
     &HKQuantityTypeIdentifierBodyMass},
    {"_HKQuantityTypeIdentifierHeight",
     &HKQuantityTypeIdentifierHeight},
    {"_SKErrorDomain", &SKErrorDomain},
    {"_ina_store_can_make_payments",
     (void *)ina_store_can_make_payments},
    {"_ina_store_product_count", (void *)ina_store_product_count},
    {"_ina_health_sample_count", (void *)ina_health_sample_count},
    {"_ina_health_step_count_total",
     (void *)ina_health_step_count_total},
    {NULL, NULL},
};
const int ina_health_store_symbol_count =
    (int)(sizeof(ina_health_store_symbols) /
          sizeof(ina_health_store_symbols[0])) - 1;
const int ina_health_store_count =
    (int)(sizeof(ina_health_store_symbols) /
          sizeof(ina_health_store_symbols[0])) - 1;
