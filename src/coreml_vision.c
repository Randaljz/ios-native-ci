/* Clean-room CoreML + Vision subsets:
   MLModel / MLModelDescription / MLFeatureDescription /
   MLFeatureValue / MLMultiArray / MLDictionaryFeatureProvider /
   MLModelConfiguration / MLPredictionOptions, and VNRequest /
   VNImageBasedRequest / VNClassifyImageRequest / VNCoreMLModel /
   VNCoreMLRequest / VNObservation / VNClassificationObservation /
   VNImageRequestHandler. Written from the public API surface;
   behaviour is ours. No Apple code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - MLModel loads ONLY our local JSON linear-model format (see
 *   guest/ina_coreml_vision.h for the schema). A real .mlmodel /
 *   .mlmodelc is rejected with an error, never parsed. Prediction
 *   is exactly sum(weight * input) + bias per output on the CPU;
 *   computeUnits is stored and ignored, there is no ANE/GPU path.
 * - VNClassifyImageRequest is NOT a trained classifier and knows
 *   no ImageNet labels. It computes a real per-pixel colour
 *   histogram over raw RGB(A) bytes (the handler does no JPEG/PNG
 *   decoding) and reports colour-bin identifiers with
 *   confidence = fraction of pixels in the bin.
 * - VNCoreMLRequest feeds that histogram (bin fractions + mean
 *   RGB) into a wrapped JSON linear model; that feature naming is
 *   our local convention, documented in the guest header.
 * - Everything is synchronous: performRequests:error: and request
 *   completion handlers run on the calling thread before returning.
 * - NSSet/NSUUID do not exist in this runtime yet, so featureNames
 *   and knownClassifications... return NSArray and VNObservation
 *   exposes a local NSString -identifier instead of a uuid. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSNumber, ina_def_NSArray,
    ina_def_NSDictionary, ina_def_NSData, ina_def_NSURL;
extern InaHostClassDef ina_def_MLMultiArray, ina_def_MLFeatureValue,
    ina_def_MLDictionaryFeatureProvider, ina_def_MLFeatureDescription,
    ina_def_MLModelDescription, ina_def_MLModelConfiguration,
    ina_def_MLPredictionOptions, ina_def_MLModel, ina_def_VNObservation,
    ina_def_VNClassificationObservation, ina_def_VNRequest,
    ina_def_VNImageBasedRequest, ina_def_VNClassifyImageRequest,
    ina_def_VNCoreMLModel, ina_def_VNCoreMLRequest,
    ina_def_VNImageRequestHandler;

/* MLFeatureType public values. */
enum {
    FT_INVALID = 0, FT_INT64 = 1, FT_DOUBLE = 2, FT_STRING = 3,
    FT_IMAGE = 4, FT_MULTIARRAY = 5, FT_DICTIONARY = 6,
    FT_SEQUENCE = 7, FT_STATE = 8
};
/* Local error codes (see guest header). */
enum {
    ML_ERR_GENERIC = 0, ML_ERR_INVALID_MODEL = 1,
    ML_ERR_UNSUPPORTED = 2, ML_ERR_MISSING_FEATURE = 3,
    ML_ERR_FEATURE_TYPE = 4
};
enum {
    VN_ERR_GENERIC = 0, VN_ERR_INVALID_IMAGE = 1,
    VN_ERR_UNSUPPORTED_REQUEST = 2
};

#define INA_ML_MAX_MODEL_BYTES (4L * 1024 * 1024)
#define INA_ML_MAX_FEATURES 256
#define INA_ML_MAX_ARRAY_WEIGHTS 65536
#define INA_ML_MAX_MULTIARRAY_COUNT (1L << 20)
#define INA_VN_MAX_PIXELS (256L * 1024 * 1024)

/* ---------------- object layouts ---------------- */
typedef struct {
    void *isa;
    long count;
    long rank;
    long *shape;    /* rank entries */
    long data_type;
    double *data;   /* count entries, row-major */
} InaMLMultiArray;

typedef struct {
    void *isa;
    long type;      /* FT_* */
    double d;
    long long ll;
    void *obj;      /* NSString / MLMultiArray / NSDictionary, retained */
} InaMLFeatureValue;

typedef struct {
    void *isa;
    void *dict;     /* NSString -> MLFeatureValue, retained */
} InaMLProvider;

typedef struct {
    void *isa;
    void *name;     /* NSString */
    long type;
    int optional;
} InaMLFeatureDesc;

typedef struct {
    void *isa;
    void *inputs;       /* NSDictionary name -> MLFeatureDescription */
    void *outputs;
    void *pred_name;    /* NSString or NULL */
    void *pred_prob_name;
    void *metadata;     /* NSDictionary */
} InaMLModelDesc;

typedef struct {
    void *isa;
    long compute_units;
} InaMLConfig;

typedef struct {
    void *isa;
} InaMLPredictionOptions;

struct InaMLWeight {
    char *input;
    double *values; /* 1 entry for scalar, wcount for array weight */
    long wcount;
    int is_array;
};
struct InaMLoutput {
    char *name;
    double bias;
    struct InaMLWeight *weights;
    long weight_count;
};
typedef struct {
    void *isa;
    void *description;   /* MLModelDescription, retained */
    void *configuration; /* MLModelConfiguration, retained */
    char *name;          /* may be NULL */
    char **inputs;
    long *input_types;
    long input_count;
    struct InaMLoutput *outputs;
    long output_count;
    char **labels;       /* classifier labels, or NULL */
    long label_count;
    char *pred_name;     /* classifier only, else NULL */
    char *pred_prob_name;
} InaMLModel;

typedef struct {
    void *isa;
    float confidence;
    void *identifier; /* NSString */
} InaVNObservation;

typedef struct {
    void *isa;
    void *results;    /* NSArray or NULL, retained */
    void *handler;    /* copied block or NULL */
    int cancelled;
} InaVNRequest;

typedef struct {
    void *isa;
    void *results;
    void *handler;
    int cancelled;
    void *model;      /* VNCoreMLModel, retained */
} InaVNCoreMLRequest;

typedef struct {
    void *isa;
    void *model;      /* MLModel, retained */
} InaVNCoreMLModel;

typedef struct {
    void *isa;
    void *data;       /* NSData raw pixels, retained */
    void *options;    /* NSDictionary or NULL, retained */
    unsigned long width, height, bytes_per_pixel, row_bytes;
    int geometry_given;
    char *load_error; /* strdup'd, or NULL */
} InaVNHandler;

/* ---------------- retain/release (header-magic aware) ----------------
   Same approach as src/notify_bg.c: guest constant strings and our
   static constants have no refcount header and are immortal here;
   every string we store is copied into a heap NSString first, so
   foundation containers (which release contents unsafely) only ever
   hold heap objects from us. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
static struct InaConstString const_ml_error_domain = {
    &ina_def_NSString.cls, 1, "com.apple.CoreML", 16, 0 };
static struct InaConstString const_vn_error_domain = {
    &ina_def_NSString.cls, 1, "com.apple.Vision", 16, 0 };
void *MLModelErrorDomain = &const_ml_error_domain;
void *VNErrorDomain = &const_vn_error_domain;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_ml_error_domain ||
        obj == &const_vn_error_domain)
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

static void *new_str(const char *utf8) {
    return ina_nsstring_new(utf8 ? utf8 : "", -1);
}
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
static void *copy_str_obj(void *str) {
    return str ? new_str(ina_nsstring_utf8(str)) : NULL;
}

/* ---------------- messaging helpers ---------------- */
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
    unsigned long (*fn)(void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)sel);
}
static double imp_double(void *obj, const char *sel) {
    if (!obj) return 0.0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)obj, sel);
    if (!imp) return 0.0;
    double (*fn)(void *, void *);
    *(void **)&fn = (void *)imp;
    return fn(obj, (void *)sel);
}
static unsigned long array_count(void *array) {
    if (!array || !ina_is_kind_of(array, &ina_def_NSArray.cls)) return 0;
    return imp_ulong(array, "count");
}
static void *array_at(void *array, unsigned long index) {
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)array, "objectAtIndex:");
    return imp ? imp(array, (void *)"objectAtIndex:", index) : NULL;
}
/* Dictionary lookup by C string; the probe key is a heap string so
   foundation's isEqual:-based index works for any key object. */
static void *dict_get_cstr(void *dict, const char *key) {
    if (!dict || !ina_is_kind_of(dict, &ina_def_NSDictionary.cls))
        return NULL;
    void *probe = new_str(key);
    void *value = msg1(dict, "objectForKey:", probe);
    release_obj(probe);
    return value;
}
static int number_value(void *obj, double *out) {
    if (!obj || !ina_is_kind_of(obj, &ina_def_NSNumber.cls)) return 0;
    *out = imp_double(obj, "doubleValue");
    return isfinite(*out);
}

static void *make_error(void *domain, long code, const char *description) {
    /* Heap key/value: foundation dictionaries release their contents
       without the header check, so no constant strings go in. */
    void *keys[1] = { new_str("NSLocalizedDescriptionKey") };
    void *vals[1] = { new_str(description ? description : "error") };
    void *info = ina_nsdictionary_new(keys, vals, 1);
    release_obj(keys[0]);
    release_obj(vals[0]);
    InaClass *cls = ina_class_named("NSError");
    if (!cls) { release_obj(info); return NULL; }
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) { release_obj(info); return NULL; }
    /* NSError retains the domain with foundation's header-unaware
       retain, so hand it a heap copy of our constant domains. */
    void *domain_copy = NULL;
    if (domain == &const_ml_error_domain ||
        domain == &const_vn_error_domain)
        domain_copy = new_str(ina_nsstring_utf8(domain));
    void *(*fn)(void *, void *, void *, long, void *);
    *(void **)&fn = (void *)imp;
    void *error = fn(cls, (void *)"errorWithDomain:code:userInfo:",
                     domain_copy ? domain_copy : domain, code, info);
    release_obj(domain_copy);
    release_obj(info);
    return error;
}
static void set_error(void **error, void *domain, long code,
                      const char *description) {
    if (error) *error = make_error(domain, code, description);
}

/* ---------------- blocks (same ABI/pattern as src/notify_bg.c) --- */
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

static void *cv_block_copy(const void *src) {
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
static void cv_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
static void invoke_request_block(void *block, void *request, void *error) {
    if (!block) return;
    void *copy = cv_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, request, error);
    cv_block_release(copy);
}

/* ---------------- MLMultiArray ---------------- */
static void multiarray_clear(InaMLMultiArray *a) {
    free(a->shape); a->shape = NULL;
    free(a->data); a->data = NULL;
    a->count = 0; a->rank = 0;
}
static void *multiarray_init_shape(void *self, void *sel, void *shape,
                                   long data_type, void **error) {
    (void)sel;
    if (error) *error = NULL;
    InaMLMultiArray *a = self;
    multiarray_clear(a);
    unsigned long rank = array_count(shape);
    if (rank == 0 || rank > 8) {
        set_error(error, MLModelErrorDomain, ML_ERR_FEATURE_TYPE,
                  "MLMultiArray shape must be an NSArray of 1..8 "
                  "positive NSNumbers.");
        return NULL;
    }
    long *dims = calloc(rank, sizeof(long));
    long count = 1;
    for (unsigned long i = 0; i < rank; i++) {
        double v;
        if (!number_value(array_at(shape, i), &v) || v < 1.0 ||
            v != (double)(long)v || count > INA_ML_MAX_MULTIARRAY_COUNT / (long)v) {
            free(dims);
            set_error(error, MLModelErrorDomain, ML_ERR_FEATURE_TYPE,
                      "MLMultiArray shape entries must be positive "
                      "integers within the local element cap.");
            return NULL;
        }
        dims[i] = (long)v;
        count *= (long)v;
    }
    a->shape = dims;
    a->rank = (long)rank;
    a->count = count;
    a->data_type = data_type;
    a->data = calloc((size_t)count, sizeof(double));
    if (!a->data) {
        multiarray_clear(a);
        set_error(error, MLModelErrorDomain, ML_ERR_GENERIC,
                  "MLMultiArray allocation failed.");
        return NULL;
    }
    return self;
}
static unsigned long multiarray_count(void *self, void *sel) {
    (void)sel; return (unsigned long)((InaMLMultiArray *)self)->count;
}
static void *multiarray_shape(void *self, void *sel) {
    (void)sel;
    InaMLMultiArray *a = self;
    void **items = calloc((size_t)(a->rank > 0 ? a->rank : 1), sizeof(void *));
    for (long i = 0; i < a->rank; i++)
        items[i] = ina_nsnumber_new_longlong(a->shape[i]);
    void *array = ina_nsarray_new(items, a->rank);
    for (long i = 0; i < a->rank; i++) release_obj(items[i]);
    free(items);
    return array;
}
static void *multiarray_strides(void *self, void *sel) {
    (void)sel;
    InaMLMultiArray *a = self;
    void **items = calloc((size_t)(a->rank > 0 ? a->rank : 1), sizeof(void *));
    long stride = 1;
    for (long i = a->rank - 1; i >= 0; i--) {
        items[i] = ina_nsnumber_new_longlong(stride);
        stride *= a->shape[i];
    }
    void *array = ina_nsarray_new(items, a->rank);
    for (long i = 0; i < a->rank; i++) release_obj(items[i]);
    free(items);
    return array;
}
static long multiarray_data_type(void *self, void *sel) {
    (void)sel; return ((InaMLMultiArray *)self)->data_type;
}
static void *multiarray_at(void *self, void *sel, unsigned long index) {
    (void)sel;
    InaMLMultiArray *a = self;
    if (!a->data || (long)index >= a->count) return NULL;
    return ina_nsnumber_new_double(a->data[index]);
}
static void multiarray_set_at(void *self, void *sel, void *value,
                              unsigned long index) {
    (void)sel;
    InaMLMultiArray *a = self;
    double v;
    if (!a->data || (long)index >= a->count) return;
    if (number_value(value, &v)) a->data[index] = v;
}
static void multiarray_dealloc(void *self, void *sel) {
    (void)sel; multiarray_clear(self);
}

/* ---------------- MLFeatureValue ---------------- */
static void *feature_value_new(long type, double d, long long ll, void *obj) {
    InaMLFeatureValue *v = ina_alloc_object(&ina_def_MLFeatureValue.cls);
    if (!v) return NULL;
    v->type = type;
    v->d = d;
    v->ll = ll;
    set_obj(&v->obj, obj);
    return v;
}
static void *fv_with_double(InaClass *cls, void *sel, double value) {
    (void)cls; (void)sel;
    return feature_value_new(FT_DOUBLE, value, (long long)value, NULL);
}
static void *fv_with_int64(InaClass *cls, void *sel, long long value) {
    (void)cls; (void)sel;
    return feature_value_new(FT_INT64, (double)value, value, NULL);
}
static void *fv_with_string(InaClass *cls, void *sel, void *value) {
    (void)cls; (void)sel;
    if (!is_string_obj(value)) return NULL;
    void *copy = copy_str_obj(value);
    void *v = feature_value_new(FT_STRING, 0, 0, copy);
    release_obj(copy);
    return v;
}
static void *fv_with_multiarray(InaClass *cls, void *sel, void *value) {
    (void)cls; (void)sel;
    if (!value || !ina_is_kind_of(value, &ina_def_MLMultiArray.cls))
        return NULL;
    return feature_value_new(FT_MULTIARRAY, 0, 0, value);
}
static void *fv_with_dictionary(InaClass *cls, void *sel, void *value) {
    (void)cls; (void)sel;
    if (!value || !ina_is_kind_of(value, &ina_def_NSDictionary.cls))
        return NULL;
    return feature_value_new(FT_DICTIONARY, 0, 0, value);
}
static long fv_type(void *self, void *sel) {
    (void)sel; return ((InaMLFeatureValue *)self)->type;
}
static double fv_double(void *self, void *sel) {
    (void)sel;
    InaMLFeatureValue *v = self;
    return (v->type == FT_DOUBLE || v->type == FT_INT64) ? v->d : 0.0;
}
static long long fv_int64(void *self, void *sel) {
    (void)sel;
    InaMLFeatureValue *v = self;
    return (v->type == FT_DOUBLE || v->type == FT_INT64) ? v->ll : 0;
}
static void *fv_string(void *self, void *sel) {
    (void)sel;
    InaMLFeatureValue *v = self;
    return v->type == FT_STRING ? v->obj : NULL;
}
static void *fv_multiarray(void *self, void *sel) {
    (void)sel;
    InaMLFeatureValue *v = self;
    return v->type == FT_MULTIARRAY ? v->obj : NULL;
}
static void *fv_dictionary(void *self, void *sel) {
    (void)sel;
    InaMLFeatureValue *v = self;
    return v->type == FT_DICTIONARY ? v->obj : NULL;
}
static void fv_dealloc(void *self, void *sel) {
    (void)sel; release_obj(((InaMLFeatureValue *)self)->obj);
}

/* ---------------- MLDictionaryFeatureProvider ---------------- */
/* Wrap an NSNumber as a double feature; pass MLFeatureValue
   through; anything else is rejected (returns NULL). The result
   is a new reference the caller releases. */
static void *wrap_feature(void *value) {
    if (!value) return NULL;
    if (ina_is_kind_of(value, &ina_def_MLFeatureValue.cls))
        return retain_obj(value);
    double d;
    if (number_value(value, &d))
        return feature_value_new(FT_DOUBLE, d, (long long)d, NULL);
    if (ina_is_kind_of(value, &ina_def_MLMultiArray.cls))
        return feature_value_new(FT_MULTIARRAY, 0, 0, value);
    if (is_string_obj(value)) {
        void *copy = copy_str_obj(value);
        void *v = feature_value_new(FT_STRING, 0, 0, copy);
        release_obj(copy);
        return v;
    }
    return NULL;
}
static void *provider_init_dict(void *self, void *sel, void *dict,
                                void **error) {
    (void)sel;
    if (error) *error = NULL;
    InaMLProvider *p = self;
    if (!dict || !ina_is_kind_of(dict, &ina_def_NSDictionary.cls)) {
        set_error(error, MLModelErrorDomain, ML_ERR_FEATURE_TYPE,
                  "MLDictionaryFeatureProvider needs an NSDictionary "
                  "of NSString -> MLFeatureValue.");
        return NULL;
    }
    void *keys = msg0(dict, "allKeys");
    unsigned long n = array_count(keys);
    void **new_keys = calloc(n ? n : 1, sizeof(void *));
    void **new_vals = calloc(n ? n : 1, sizeof(void *));
    for (unsigned long i = 0; i < n; i++) {
        void *key = array_at(keys, i);
        void *wrapped = wrap_feature(msg1(dict, "objectForKey:", key));
        if (!is_string_obj(key) || !wrapped) {
            for (unsigned long j = 0; j < i; j++) {
                release_obj(new_keys[j]);
                release_obj(new_vals[j]);
            }
            free(new_keys); free(new_vals);
            release_obj(keys);
            set_error(error, MLModelErrorDomain, ML_ERR_FEATURE_TYPE,
                      "Feature values must be MLFeatureValue or "
                      "NSNumber, keyed by NSString.");
            return NULL;
        }
        new_keys[i] = copy_str_obj(key);
        new_vals[i] = wrapped;
    }
    void *copy = ina_nsdictionary_new(new_keys, new_vals, (long)n);
    for (unsigned long i = 0; i < n; i++) {
        release_obj(new_keys[i]);
        release_obj(new_vals[i]);
    }
    free(new_keys); free(new_vals);
    release_obj(keys);
    set_obj(&p->dict, copy);
    release_obj(copy);
    return self;
}
static void *provider_feature(void *self, void *sel, void *name) {
    (void)sel;
    InaMLProvider *p = self;
    if (!p->dict || !is_string_obj(name)) return NULL;
    return msg1(p->dict, "objectForKey:", name);
}
static void *provider_names(void *self, void *sel) {
    (void)sel;
    InaMLProvider *p = self;
    if (!p->dict) return ina_nsarray_new(NULL, 0);
    return msg0(p->dict, "allKeys");
}
static void provider_dealloc(void *self, void *sel) {
    (void)sel; release_obj(((InaMLProvider *)self)->dict);
}
/* Build a provider directly from parallel C arrays of names and
   MLFeatureValue objects (new reference). */
static void *provider_from_pairs(char **names, void **values, long count) {
    void **keys = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    for (long i = 0; i < count; i++) keys[i] = new_str(names[i]);
    void *dict = ina_nsdictionary_new(keys, values, count);
    for (long i = 0; i < count; i++) release_obj(keys[i]);
    free(keys);
    InaMLProvider *p =
        ina_alloc_object(&ina_def_MLDictionaryFeatureProvider.cls);
    if (!p) { release_obj(dict); return NULL; }
    p->dict = dict; /* adopt */
    return p;
}

/* ---------------- descriptions / configuration ---------------- */
static void *feature_desc_new(const char *name, long type, int optional) {
    InaMLFeatureDesc *d =
        ina_alloc_object(&ina_def_MLFeatureDescription.cls);
    if (!d) return NULL;
    d->name = new_str(name);
    d->type = type;
    d->optional = optional;
    return d;
}
static void *fdesc_name(void *self, void *sel) {
    (void)sel; return ((InaMLFeatureDesc *)self)->name;
}
static long fdesc_type(void *self, void *sel) {
    (void)sel; return ((InaMLFeatureDesc *)self)->type;
}
static int fdesc_optional(void *self, void *sel) {
    (void)sel; return ((InaMLFeatureDesc *)self)->optional;
}
static void fdesc_dealloc(void *self, void *sel) {
    (void)sel; release_obj(((InaMLFeatureDesc *)self)->name);
}
static void *mdesc_inputs(void *self, void *sel) {
    (void)sel; return ((InaMLModelDesc *)self)->inputs;
}
static void *mdesc_outputs(void *self, void *sel) {
    (void)sel; return ((InaMLModelDesc *)self)->outputs;
}
static void *mdesc_pred(void *self, void *sel) {
    (void)sel; return ((InaMLModelDesc *)self)->pred_name;
}
static void *mdesc_pred_prob(void *self, void *sel) {
    (void)sel; return ((InaMLModelDesc *)self)->pred_prob_name;
}
static void *mdesc_metadata(void *self, void *sel) {
    (void)sel; return ((InaMLModelDesc *)self)->metadata;
}
static void mdesc_dealloc(void *self, void *sel) {
    (void)sel;
    InaMLModelDesc *d = self;
    release_obj(d->inputs);
    release_obj(d->outputs);
    release_obj(d->pred_name);
    release_obj(d->pred_prob_name);
    release_obj(d->metadata);
}
static long config_units(void *self, void *sel) {
    (void)sel; return ((InaMLConfig *)self)->compute_units;
}
static void config_set_units(void *self, void *sel, long units) {
    (void)sel; ((InaMLConfig *)self)->compute_units = units;
}

/* ---------------- minimal JSON parser (our own) ----------------
   Only what the model format needs, with hard caps so a hostile or
   truncated file fails cleanly instead of exhausting memory. */
enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ };
typedef struct JVal {
    int type;
    double num;
    char *str;
    struct JVal **items;
    char **keys; /* object only, parallel to items */
    long count;
} JVal;
struct JParser {
    const char *p;
    const char *end;
    long nodes;
    int failed;
};
static void jval_free(JVal *v) {
    if (!v) return;
    free(v->str);
    for (long i = 0; i < v->count; i++) {
        jval_free(v->items[i]);
        if (v->keys) free(v->keys[i]);
    }
    free(v->items);
    free(v->keys);
    free(v);
}
static JVal *jval_new(struct JParser *ps, int type) {
    if (++ps->nodes > 65536) { ps->failed = 1; return NULL; }
    JVal *v = calloc(1, sizeof(JVal));
    if (!v) { ps->failed = 1; return NULL; }
    v->type = type;
    return v;
}
static void json_skip_ws(struct JParser *ps) {
    while (ps->p < ps->end && (*ps->p == ' ' || *ps->p == '\t' ||
                               *ps->p == '\n' || *ps->p == '\r'))
        ps->p++;
}
static int json_hex4(struct JParser *ps, unsigned *out) {
    if (ps->end - ps->p < 4) return 0;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = ps->p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
        else return 0;
    }
    ps->p += 4;
    *out = v;
    return 1;
}
static char *json_parse_string_raw(struct JParser *ps) {
    if (ps->p >= ps->end || *ps->p != '"') { ps->failed = 1; return NULL; }
    ps->p++;
    size_t cap = 32, len = 0;
    char *buf = malloc(cap);
    if (!buf) { ps->failed = 1; return NULL; }
    while (ps->p < ps->end && *ps->p != '"') {
        unsigned cp;
        unsigned char c = (unsigned char)*ps->p;
        if (c < 0x20) { free(buf); ps->failed = 1; return NULL; }
        if (c == '\\') {
            ps->p++;
            if (ps->p >= ps->end) { free(buf); ps->failed = 1; return NULL; }
            char e = *ps->p++;
            switch (e) {
            case '"': cp = '"'; break;
            case '\\': cp = '\\'; break;
            case '/': cp = '/'; break;
            case 'b': cp = '\b'; break;
            case 'f': cp = '\f'; break;
            case 'n': cp = '\n'; break;
            case 'r': cp = '\r'; break;
            case 't': cp = '\t'; break;
            case 'u': {
                unsigned u;
                if (!json_hex4(ps, &u)) { free(buf); ps->failed = 1; return NULL; }
                if (u >= 0xD800 && u <= 0xDBFF && ps->end - ps->p >= 6 &&
                    ps->p[0] == '\\' && ps->p[1] == 'u') {
                    const char *save = ps->p;
                    ps->p += 2;
                    unsigned lo;
                    if (json_hex4(ps, &lo) && lo >= 0xDC00 && lo <= 0xDFFF)
                        u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
                    else
                        ps->p = save;
                }
                cp = u ? u : 0xFFFD;
                break;
            }
            default: free(buf); ps->failed = 1; return NULL;
            }
        } else {
            cp = c;
            ps->p++;
            /* Pass UTF-8 continuation bytes through unchanged. */
            if (len + 2 > cap) { cap *= 2; buf = realloc(buf, cap); }
            buf[len++] = (char)cp;
            continue;
        }
        char enc[4];
        int n;
        if (cp < 0x80) { enc[0] = (char)cp; n = 1; }
        else if (cp < 0x800) {
            enc[0] = (char)(0xC0 | (cp >> 6));
            enc[1] = (char)(0x80 | (cp & 0x3F)); n = 2;
        } else if (cp < 0x10000) {
            enc[0] = (char)(0xE0 | (cp >> 12));
            enc[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
            enc[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
        } else {
            enc[0] = (char)(0xF0 | (cp >> 18));
            enc[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
            enc[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
            enc[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
        }
        if (len + (size_t)n + 1 > cap) {
            while (len + (size_t)n + 1 > cap) cap *= 2;
            buf = realloc(buf, cap);
        }
        memcpy(buf + len, enc, (size_t)n);
        len += (size_t)n;
    }
    if (ps->p >= ps->end) { free(buf); ps->failed = 1; return NULL; }
    ps->p++; /* closing quote */
    if (len + 1 > cap) buf = realloc(buf, len + 1);
    buf[len] = '\0';
    return buf;
}
static JVal *json_parse_value(struct JParser *ps, int depth) {
    if (depth > 32) { ps->failed = 1; return NULL; }
    json_skip_ws(ps);
    if (ps->p >= ps->end) { ps->failed = 1; return NULL; }
    char c = *ps->p;
    if (c == '{' || c == '[') {
        int is_obj = c == '{';
        ps->p++;
        JVal *v = jval_new(ps, is_obj ? J_OBJ : J_ARR);
        if (!v) return NULL;
        json_skip_ws(ps);
        if (ps->p < ps->end && *ps->p == (is_obj ? '}' : ']')) {
            ps->p++;
            return v;
        }
        for (;;) {
            char *key = NULL;
            if (is_obj) {
                json_skip_ws(ps);
                key = json_parse_string_raw(ps);
                if (!key) { jval_free(v); return NULL; }
                json_skip_ws(ps);
                if (ps->p >= ps->end || *ps->p != ':') {
                    free(key); jval_free(v); ps->failed = 1; return NULL;
                }
                ps->p++;
            }
            JVal *item = json_parse_value(ps, depth + 1);
            if (!item) { free(key); jval_free(v); return NULL; }
            v->items = realloc(v->items,
                               (size_t)(v->count + 1) * sizeof(JVal *));
            v->items[v->count] = item;
            if (is_obj) {
                v->keys = realloc(v->keys,
                                  (size_t)(v->count + 1) * sizeof(char *));
                v->keys[v->count] = key;
            }
            v->count++;
            json_skip_ws(ps);
            if (ps->p < ps->end && *ps->p == ',') { ps->p++; continue; }
            if (ps->p < ps->end && *ps->p == (is_obj ? '}' : ']')) {
                ps->p++;
                return v;
            }
            jval_free(v);
            ps->failed = 1;
            return NULL;
        }
    }
    if (c == '"') {
        char *s = json_parse_string_raw(ps);
        if (!s) return NULL;
        JVal *v = jval_new(ps, J_STR);
        if (!v) { free(s); return NULL; }
        v->str = s;
        return v;
    }
    if (!strncmp(ps->p, "true", 4) && ps->end - ps->p >= 4) {
        ps->p += 4;
        JVal *v = jval_new(ps, J_BOOL);
        if (v) v->num = 1;
        return v;
    }
    if (!strncmp(ps->p, "false", 5) && ps->end - ps->p >= 5) {
        ps->p += 5;
        return jval_new(ps, J_BOOL);
    }
    if (!strncmp(ps->p, "null", 4) && ps->end - ps->p >= 4) {
        ps->p += 4;
        return jval_new(ps, J_NULL);
    }
    char *endp = NULL;
    double num = strtod(ps->p, &endp);
    if (endp == ps->p || endp > ps->end || !isfinite(num)) {
        ps->failed = 1;
        return NULL;
    }
    ps->p = endp;
    JVal *v = jval_new(ps, J_NUM);
    if (v) v->num = num;
    return v;
}
static JVal *json_parse(const char *text, long len) {
    struct JParser ps = { text, text + len, 0, 0 };
    JVal *v = json_parse_value(&ps, 0);
    if (!v || ps.failed) { jval_free(v); return NULL; }
    json_skip_ws(&ps);
    if (ps.p != ps.end) { jval_free(v); return NULL; }
    return v;
}
static JVal *jobj_get(JVal *obj, const char *key) {
    if (!obj || obj->type != J_OBJ) return NULL;
    for (long i = 0; i < obj->count; i++)
        if (!strcmp(obj->keys[i], key)) return obj->items[i];
    return NULL;
}

/* ---------------- MLModel: load ---------------- */
static void model_clear_contents(InaMLModel *m) {
    release_obj(m->description); m->description = NULL;
    release_obj(m->configuration); m->configuration = NULL;
    free(m->name); m->name = NULL;
    for (long i = 0; i < m->input_count; i++) free(m->inputs[i]);
    free(m->inputs); m->inputs = NULL;
    free(m->input_types); m->input_types = NULL;
    m->input_count = 0;
    for (long i = 0; i < m->output_count; i++) {
        free(m->outputs[i].name);
        for (long j = 0; j < m->outputs[i].weight_count; j++) {
            free(m->outputs[i].weights[j].input);
            free(m->outputs[i].weights[j].values);
        }
        free(m->outputs[i].weights);
    }
    free(m->outputs); m->outputs = NULL;
    m->output_count = 0;
    for (long i = 0; i < m->label_count; i++) free(m->labels[i]);
    free(m->labels); m->labels = NULL;
    m->label_count = 0;
    free(m->pred_name); m->pred_name = NULL;
    free(m->pred_prob_name); m->pred_prob_name = NULL;
}
static int name_in_list(char **names, long count, const char *name) {
    for (long i = 0; i < count; i++)
        if (!strcmp(names[i], name)) return 1;
    return 0;
}
static long feature_type_from_name(const char *name) {
    if (!name) return FT_DOUBLE;
    if (!strcmp(name, "double")) return FT_DOUBLE;
    if (!strcmp(name, "int64")) return FT_INT64;
    if (!strcmp(name, "string")) return FT_STRING;
    if (!strcmp(name, "multiArray")) return FT_MULTIARRAY;
    if (!strcmp(name, "dictionary")) return FT_DICTIONARY;
    return -1;
}
/* Parse one output's weight object {"input": w|[w,...]} into out.
   Returns 1 on success; on failure frees partial state in out. */
static int parse_weights(JVal *weights_obj, struct InaMLoutput *out,
                         const char **why) {
    if (!weights_obj || weights_obj->type != J_OBJ ||
        weights_obj->count == 0 ||
        weights_obj->count > INA_ML_MAX_FEATURES) {
        *why = "Each output needs a non-empty weights object.";
        return 0;
    }
    out->weights = calloc((size_t)weights_obj->count,
                          sizeof(struct InaMLWeight));
    for (long i = 0; i < weights_obj->count; i++) {
        const char *input = weights_obj->keys[i];
        JVal *w = weights_obj->items[i];
        if (!input[0]) {
            *why = "Weight input names must not be empty.";
            return 0;
        }
        for (long j = 0; j < out->weight_count; j++) {
            if (!strcmp(out->weights[j].input, input)) {
                *why = "Duplicate input name in weights.";
                return 0;
            }
        }
        struct InaMLWeight *weight = &out->weights[out->weight_count];
        weight->input = strdup(input);
        if (w->type == J_NUM) {
            weight->values = malloc(sizeof(double));
            weight->values[0] = w->num;
            weight->wcount = 1;
            weight->is_array = 0;
        } else if (w->type == J_ARR && w->count > 0 &&
                   w->count <= INA_ML_MAX_ARRAY_WEIGHTS) {
            weight->values = malloc((size_t)w->count * sizeof(double));
            weight->wcount = w->count;
            weight->is_array = 1;
            for (long k = 0; k < w->count; k++) {
                if (w->items[k]->type != J_NUM) {
                    *why = "Array weights must all be numbers.";
                    out->weight_count++;
                    return 0;
                }
                weight->values[k] = w->items[k]->num;
            }
        } else {
            *why = "Weights must be numbers or arrays of numbers.";
            out->weight_count++;
            return 0;
        }
        out->weight_count++;
    }
    return 1;
}

/* Fill m from a parsed JSON root. Returns NULL on success or a
   static explanation string on failure (m left cleared). */
static const char *model_fill_from_json(InaMLModel *m, JVal *root) {
    if (!root || root->type != J_OBJ)
        return "Model JSON root must be an object.";
    JVal *weights = jobj_get(root, "weights");
    if (!weights || weights->type != J_OBJ || weights->count == 0 ||
        weights->count > INA_ML_MAX_FEATURES)
        return "Model JSON needs a non-empty \"weights\" object.";
    JVal *name = jobj_get(root, "name");
    if (name && name->type == J_STR && name->str[0])
        m->name = strdup(name->str);

    /* Labels (classifier form). */
    JVal *labels = jobj_get(root, "labels");
    if (labels) {
        if (labels->type != J_ARR || labels->count == 0 ||
            labels->count > INA_ML_MAX_FEATURES)
            return "\"labels\" must be a non-empty array of strings.";
        m->labels = calloc((size_t)labels->count, sizeof(char *));
        for (long i = 0; i < labels->count; i++) {
            JVal *label = labels->items[i];
            if (label->type != J_STR || !label->str[0] ||
                name_in_list(m->labels, m->label_count, label->str))
                return "\"labels\" entries must be unique strings.";
            m->labels[m->label_count++] = strdup(label->str);
        }
    }

    /* Decide shorthand (weights keyed by input) vs per-output
       (weights keyed by output/label, values are objects). */
    int per_output = 1;
    for (long i = 0; i < weights->count; i++)
        if (weights->items[i]->type != J_OBJ) per_output = 0;
    if (m->label_count > 0 && !per_output)
        return "Classifier models need weights keyed by label.";

    /* Output names, in order. */
    char **out_names = NULL;
    long out_count = 0;
    if (m->label_count > 0) {
        out_names = m->labels;
        out_count = m->label_count;
    } else if (per_output) {
        JVal *outputs = jobj_get(root, "outputs");
        if (outputs) {
            if (outputs->type != J_ARR || outputs->count == 0 ||
                outputs->count > INA_ML_MAX_FEATURES)
                return "\"outputs\" must be a non-empty array.";
            out_names = calloc((size_t)outputs->count, sizeof(char *));
            for (long i = 0; i < outputs->count; i++) {
                JVal *o = outputs->items[i];
                const char *oname = NULL;
                if (o->type == J_STR) oname = o->str;
                else if (o->type == J_OBJ) {
                    JVal *n = jobj_get(o, "name");
                    if (n && n->type == J_STR) oname = n->str;
                }
                if (!oname || !oname[0] ||
                    name_in_list(out_names, out_count, oname)) {
                    for (long j = 0; j < out_count; j++) free(out_names[j]);
                    free(out_names);
                    return "\"outputs\" entries must be unique names.";
                }
                out_names[out_count++] = strdup(oname);
            }
        } else {
            if (weights->count > INA_ML_MAX_FEATURES)
                return "Too many outputs in model JSON.";
            out_names = calloc((size_t)(weights->count > 0 ?
                                        weights->count : 1),
                               sizeof(char *));
            for (long i = 0; i < weights->count; i++)
                out_names[out_count++] = strdup(weights->keys[i]);
        }
    } else {
        JVal *output = jobj_get(root, "output");
        JVal *outputs = jobj_get(root, "outputs");
        const char *oname = "output";
        if (output && output->type == J_STR && output->str[0])
            oname = output->str;
        else if (outputs && outputs->type == J_ARR && outputs->count > 0 &&
                 outputs->items[0]->type == J_STR &&
                 outputs->items[0]->str[0])
            oname = outputs->items[0]->str;
        out_names = calloc(1, sizeof(char *));
        out_names[0] = strdup(oname);
        out_count = 1;
    }

    /* Bias: number (shorthand / single output) or object per output. */
    JVal *bias = jobj_get(root, "bias");

    m->outputs = calloc((size_t)out_count, sizeof(struct InaMLoutput));
    m->output_count = out_count;
    for (long i = 0; i < out_count; i++) {
        struct InaMLoutput *out = &m->outputs[i];
        out->name = strdup(out_names[i]);
        JVal *wobj = per_output ? jobj_get(weights, out_names[i]) : weights;
        const char *why = NULL;
        if (!parse_weights(wobj, out, &why)) {
            if (out_names != m->labels) {
                for (long j = 0; j < out_count; j++) free(out_names[j]);
                free(out_names);
            }
            return why ? why : "Invalid weights in model JSON.";
        }
        if (bias && bias->type == J_NUM) {
            if (out_count > 1) {
                if (out_names != m->labels) {
                    for (long j = 0; j < out_count; j++) free(out_names[j]);
                    free(out_names);
                }
                return "Multi-output models need \"bias\" as an object "
                       "keyed by output.";
            }
            out->bias = bias->num;
        } else if (bias && bias->type == J_OBJ) {
            JVal *b = jobj_get(bias, out_names[i]);
            if (b) {
                if (b->type != J_NUM) {
                    if (out_names != m->labels) {
                        for (long j = 0; j < out_count; j++) free(out_names[j]);
                        free(out_names);
                    }
                    return "\"bias\" values must be numbers.";
                }
                out->bias = b->num;
            }
        } else if (bias) {
            if (out_names != m->labels) {
                for (long j = 0; j < out_count; j++) free(out_names[j]);
                free(out_names);
            }
            return "\"bias\" must be a number or an object.";
        }
    }
    if (out_names != m->labels) {
        for (long j = 0; j < out_count; j++) free(out_names[j]);
        free(out_names);
    }

    /* Inputs: declared list wins; otherwise the union of weighted
       inputs in first-seen order. Declared inputs that no output
       weights are kept in the description but not required at
       prediction time. */
    JVal *inputs = jobj_get(root, "inputs");
    long cap = 0;
    if (inputs) {
        if (inputs->type != J_ARR || inputs->count == 0 ||
            inputs->count > INA_ML_MAX_FEATURES)
            return "\"inputs\" must be a non-empty array.";
        cap = inputs->count;
        m->inputs = calloc((size_t)cap, sizeof(char *));
        m->input_types = calloc((size_t)cap, sizeof(long));
        for (long i = 0; i < inputs->count; i++) {
            JVal *in = inputs->items[i];
            const char *iname = NULL;
            long itype = FT_DOUBLE;
            if (in->type == J_STR) {
                iname = in->str;
            } else if (in->type == J_OBJ) {
                JVal *n = jobj_get(in, "name");
                JVal *t = jobj_get(in, "type");
                if (n && n->type == J_STR) iname = n->str;
                if (t) {
                    if (t->type != J_STR ||
                        (itype = feature_type_from_name(t->str)) < 0)
                        return "Unknown input \"type\" in model JSON.";
                }
            }
            if (!iname || !iname[0] ||
                name_in_list(m->inputs, m->input_count, iname))
                return "\"inputs\" entries must be unique names.";
            m->inputs[m->input_count] = strdup(iname);
            m->input_types[m->input_count] = itype;
            m->input_count++;
        }
    }
    /* Add any weighted input that was not declared, and mark
       array-weighted inputs as multi-array typed. */
    for (long i = 0; i < m->output_count; i++) {
        for (long j = 0; j < m->outputs[i].weight_count; j++) {
            struct InaMLWeight *w = &m->outputs[i].weights[j];
            long index = -1;
            for (long k = 0; k < m->input_count; k++)
                if (!strcmp(m->inputs[k], w->input)) index = k;
            if (index < 0) {
                if (m->input_count >= INA_ML_MAX_FEATURES)
                    return "Too many inputs in model JSON.";
                if (m->input_count == cap) {
                    cap = cap ? cap * 2 : 8;
                    m->inputs = realloc(m->inputs,
                                        (size_t)cap * sizeof(char *));
                    m->input_types = realloc(m->input_types,
                                             (size_t)cap * sizeof(long));
                }
                index = m->input_count++;
                m->inputs[index] = strdup(w->input);
                m->input_types[index] = FT_DOUBLE;
            }
            if (w->is_array) m->input_types[index] = FT_MULTIARRAY;
        }
    }

    if (m->label_count > 0) {
        JVal *pred = jobj_get(root, "predictedFeatureName");
        JVal *prob = jobj_get(root, "predictedProbabilitiesName");
        m->pred_name = strdup(pred && pred->type == J_STR && pred->str[0]
                                  ? pred->str : "label");
        m->pred_prob_name =
            strdup(prob && prob->type == J_STR && prob->str[0]
                       ? prob->str : "probabilities");
    }
    return NULL;
}

/* Build the MLModelDescription snapshot for a filled model. */
static void *desc_dict_for(char **names, long *types, long count,
                           long default_type) {
    void **keys = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    void **vals = calloc((size_t)(count > 0 ? count : 1), sizeof(void *));
    for (long i = 0; i < count; i++) {
        keys[i] = new_str(names[i]);
        vals[i] = feature_desc_new(names[i],
                                   types ? types[i] : default_type, 0);
    }
    void *dict = ina_nsdictionary_new(keys, vals, count);
    for (long i = 0; i < count; i++) {
        release_obj(keys[i]);
        release_obj(vals[i]);
    }
    free(keys); free(vals);
    return dict;
}
static void model_build_description(InaMLModel *m) {
    InaMLModelDesc *d = ina_alloc_object(&ina_def_MLModelDescription.cls);
    if (!d) return;
    d->inputs = desc_dict_for(m->inputs, m->input_types, m->input_count,
                              FT_DOUBLE);
    if (m->label_count > 0) {
        /* Classifier outputs: label + probabilities + label scores. */
        long n = m->label_count + 2;
        char **names = calloc((size_t)n, sizeof(char *));
        long *types = calloc((size_t)n, sizeof(long));
        names[0] = m->pred_name; types[0] = FT_STRING;
        names[1] = m->pred_prob_name; types[1] = FT_DICTIONARY;
        for (long i = 0; i < m->label_count; i++) {
            names[i + 2] = m->labels[i];
            types[i + 2] = FT_DOUBLE;
        }
        d->outputs = desc_dict_for(names, types, n, FT_DOUBLE);
        free(names); free(types);
        d->pred_name = new_str(m->pred_name);
        d->pred_prob_name = new_str(m->pred_prob_name);
    } else {
        char **names = calloc((size_t)m->output_count, sizeof(char *));
        for (long i = 0; i < m->output_count; i++)
            names[i] = m->outputs[i].name;
        d->outputs = desc_dict_for(names, NULL, m->output_count, FT_DOUBLE);
        free(names);
    }
    void *mkeys[2] = { new_str("inaModelFormat"), new_str("name") };
    void *mvals[2] = { new_str("ina-json-linear/1"),
                        new_str(m->name ? m->name : "") };
    d->metadata = ina_nsdictionary_new(mkeys, mvals, 2);
    release_obj(mkeys[0]); release_obj(mkeys[1]);
    release_obj(mvals[0]); release_obj(mvals[1]);
    set_obj(&m->description, d);
    release_obj(d);
}

/* NSURL -> local path. Accepts file:// URLs, plain paths, and
   percent-escapes; anything with another scheme is rejected. */
static char *url_to_path(void *url) {
    if (!url || !ina_is_kind_of(url, &ina_def_NSURL.cls)) return NULL;
    void *absolute = msg0(url, "absoluteString");
    if (!is_string_obj(absolute)) return NULL;
    const char *s = ina_nsstring_utf8(absolute);
    const char *path = s;
    if (!strncmp(s, "file://", 7)) {
        path = s + 7;
        if (path[0] != '/') { /* file://host/path: drop the host */
            const char *slash = strchr(path, '/');
            if (!slash) return NULL;
            path = slash;
        }
    } else if (strstr(s, "://")) {
        return NULL;
    }
    char *out = malloc(strlen(path) + 1);
    size_t o = 0;
    for (size_t i = 0; path[i]; i++) {
        if (path[i] == '%' && isxdigit((unsigned char)path[i + 1]) &&
            isxdigit((unsigned char)path[i + 2])) {
            char hex[3] = { path[i + 1], path[i + 2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else {
            out[o++] = path[i];
        }
    }
    out[o] = '\0';
    return out;
}
static int has_suffix(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcmp(s + a - b, suffix);
}
/* Read a whole file with a size cap. NULL on failure. */
static char *read_file_capped(const char *path, long cap, long *len_out) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *buf = malloc((size_t)cap + 1);
    long len = (long)fread(buf, 1, (size_t)cap + 1, f);
    fclose(f);
    if (len < 0 || len > cap) { free(buf); return NULL; }
    buf[len] = '\0';
    *len_out = len;
    return buf;
}

static void *model_load(void *self, void *url, void *configuration,
                        void **error) {
    if (error) *error = NULL;
    InaMLModel *m = self;
    model_clear_contents(m);
    char *path = url_to_path(url);
    if (!path || !path[0]) {
        free(path);
        set_error(error, MLModelErrorDomain, ML_ERR_INVALID_MODEL,
                  "MLModel needs a local file URL for a JSON linear "
                  "model in this runtime.");
        return NULL;
    }
    struct stat st;
    char *file_path = path;
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
        size_t need = strlen(path) + strlen("/model.json") + 1;
        file_path = malloc(need);
        snprintf(file_path, need, "%s/model.json", path);
        struct stat inner;
        if (stat(file_path, &inner) != 0) {
            free(file_path);
            free(path);
            set_error(error, MLModelErrorDomain, ML_ERR_UNSUPPORTED,
                      "Model directory has no model.json; real "
                      ".mlmodel/.mlmodelc bundles are not supported "
                      "in this runtime.");
            return NULL;
        }
    } else if (has_suffix(path, ".mlmodel") ||
               has_suffix(path, ".mlmodelc")) {
        free(path);
        set_error(error, MLModelErrorDomain, ML_ERR_UNSUPPORTED,
                  "Real .mlmodel/.mlmodelc files are not supported; "
                  "this runtime loads its local JSON linear-model "
                  "format only.");
        return NULL;
    }
    long len = 0;
    char *text = read_file_capped(file_path, INA_ML_MAX_MODEL_BYTES, &len);
    if (file_path != path) free(file_path);
    free(path);
    if (!text) {
        set_error(error, MLModelErrorDomain, ML_ERR_INVALID_MODEL,
                  "Could not read the model file (missing, unreadable, "
                  "or over the 4 MiB local cap).");
        return NULL;
    }
    JVal *root = json_parse(text, len);
    free(text);
    if (!root) {
        set_error(error, MLModelErrorDomain, ML_ERR_INVALID_MODEL,
                  "Model file is not valid JSON for the local linear "
                  "model format.");
        return NULL;
    }
    const char *why = model_fill_from_json(m, root);
    jval_free(root);
    if (why) {
        model_clear_contents(m);
        set_error(error, MLModelErrorDomain, ML_ERR_INVALID_MODEL, why);
        return NULL;
    }
    if (configuration &&
        ina_is_kind_of(configuration, &ina_def_MLModelConfiguration.cls)) {
        set_obj(&m->configuration, configuration);
    } else {
        void *config = ina_alloc_object(&ina_def_MLModelConfiguration.cls);
        set_obj(&m->configuration, config);
        release_obj(config);
    }
    model_build_description(m);
    return self;
}
static void *model_with_url(InaClass *cls, void *sel, void *url,
                            void **error) {
    (void)cls; (void)sel;
    void *m = ina_alloc_object(&ina_def_MLModel.cls);
    if (!m) return NULL;
    if (!model_load(m, url, NULL, error)) { release_obj(m); return NULL; }
    return m;
}
static void *model_with_url_config(InaClass *cls, void *sel, void *url,
                                   void *configuration, void **error) {
    (void)cls; (void)sel;
    void *m = ina_alloc_object(&ina_def_MLModel.cls);
    if (!m) return NULL;
    if (!model_load(m, url, configuration, error)) {
        release_obj(m);
        return NULL;
    }
    return m;
}
static void *model_init_url(void *self, void *sel, void *url, void **error) {
    (void)sel;
    return model_load(self, url, NULL, error);
}
static void *model_init_url_config(void *self, void *sel, void *url,
                                   void *configuration, void **error) {
    (void)sel;
    return model_load(self, url, configuration, error);
}
static void *model_description(void *self, void *sel) {
    (void)sel; return ((InaMLModel *)self)->description;
}
static void *model_configuration(void *self, void *sel) {
    (void)sel; return ((InaMLModel *)self)->configuration;
}
static void model_dealloc(void *self, void *sel) {
    (void)sel; model_clear_contents(self);
}

/* ---------------- MLModel: prediction ---------------- */
/* Fetch one input feature from a provider/dictionary by name.
   Returns a borrowed MLFeatureValue/NSNumber/MLMultiArray/NSArray
   or NULL. */
static void *input_feature(void *input, const char *name) {
    if (!input) return NULL;
    if (ina_is_kind_of(input, &ina_def_MLDictionaryFeatureProvider.cls))
        return dict_get_cstr(((InaMLProvider *)input)->dict, name);
    if (ina_is_kind_of(input, &ina_def_NSDictionary.cls))
        return dict_get_cstr(input, name);
    /* Any other object answering featureValueForName:. */
    void *probe = new_str(name);
    void *value = msg1(input, "featureValueForName:", probe);
    release_obj(probe);
    return value;
}
/* Dot one weight with its input feature. Returns 1 and sets *out,
   or 0 with code/why set. */
static int weight_dot(struct InaMLWeight *w, void *feature, double *out,
                      long *code, const char **why) {
    if (!feature) {
        *code = ML_ERR_MISSING_FEATURE;
        *why = "A weighted input feature is missing.";
        return 0;
    }
    if (w->is_array) {
        const double *values = NULL;
        double *scratch = NULL;
        long count = 0;
        void *array = NULL;
        if (ina_is_kind_of(feature, &ina_def_MLFeatureValue.cls) &&
            ((InaMLFeatureValue *)feature)->type == FT_MULTIARRAY)
            array = ((InaMLFeatureValue *)feature)->obj;
        else if (ina_is_kind_of(feature, &ina_def_MLMultiArray.cls))
            array = feature;
        if (array) {
            InaMLMultiArray *a = array;
            values = a->data;
            count = a->count;
        } else if (ina_is_kind_of(feature, &ina_def_NSArray.cls)) {
            count = (long)array_count(feature);
            scratch = calloc((size_t)(count > 0 ? count : 1),
                             sizeof(double));
            for (long i = 0; i < count; i++) {
                if (!number_value(array_at(feature, (unsigned long)i),
                                  &scratch[i])) {
                    free(scratch);
                    *code = ML_ERR_FEATURE_TYPE;
                    *why = "Array input features must be NSNumbers.";
                    return 0;
                }
            }
            values = scratch;
        } else {
            *code = ML_ERR_FEATURE_TYPE;
            *why = "An array weight needs a multi-array input feature.";
            return 0;
        }
        if (count != w->wcount) {
            free(scratch);
            *code = ML_ERR_FEATURE_TYPE;
            *why = "Multi-array input length does not match the "
                   "array weight length.";
            return 0;
        }
        double sum = 0.0;
        for (long i = 0; i < count; i++) sum += w->values[i] * values[i];
        free(scratch);
        *out = sum;
        return isfinite(sum);
    }
    double scalar;
    if (ina_is_kind_of(feature, &ina_def_MLFeatureValue.cls)) {
        InaMLFeatureValue *v = feature;
        if (v->type != FT_DOUBLE && v->type != FT_INT64) {
            *code = ML_ERR_FEATURE_TYPE;
            *why = "A scalar weight needs a numeric input feature.";
            return 0;
        }
        scalar = v->d;
    } else if (!number_value(feature, &scalar)) {
        *code = ML_ERR_FEATURE_TYPE;
        *why = "A scalar weight needs a numeric input feature.";
        return 0;
    }
    *out = w->values[0] * scalar;
    return isfinite(*out);
}
static void *model_predict(void *self, void *sel, void *input,
                           void *options, void **error) {
    (void)sel; (void)options;
    if (error) *error = NULL;
    InaMLModel *m = self;
    if (m->output_count == 0) {
        set_error(error, MLModelErrorDomain, ML_ERR_INVALID_MODEL,
                  "This MLModel was not loaded from a model file.");
        return NULL;
    }
    if (!input) {
        set_error(error, MLModelErrorDomain, ML_ERR_MISSING_FEATURE,
                  "predictionFromFeatures: needs a feature provider.");
        return NULL;
    }
    double *scores = calloc((size_t)m->output_count, sizeof(double));
    for (long i = 0; i < m->output_count; i++) {
        struct InaMLoutput *out = &m->outputs[i];
        double sum = out->bias;
        for (long j = 0; j < out->weight_count; j++) {
            struct InaMLWeight *w = &out->weights[j];
            double term = 0.0;
            long code = ML_ERR_GENERIC;
            const char *why = "Prediction failed.";
            if (!weight_dot(w, input_feature(input, w->input), &term,
                            &code, &why)) {
                free(scores);
                char message[256];
                snprintf(message, sizeof(message), "%s (input \"%s\", "
                         "output \"%s\")", why, w->input, out->name);
                set_error(error, MLModelErrorDomain, code, message);
                return NULL;
            }
            sum += term;
        }
        if (!isfinite(sum)) {
            free(scores);
            set_error(error, MLModelErrorDomain, ML_ERR_GENERIC,
                      "Prediction produced a non-finite score.");
            return NULL;
        }
        scores[i] = sum;
    }

    long extra = m->label_count > 0 ? 2 : 0;
    long total = m->output_count + extra;
    char **names = calloc((size_t)total, sizeof(char *));
    void **values = calloc((size_t)total, sizeof(void *));
    long at = 0;
    if (m->label_count > 0) {
        /* Softmax probabilities + argmax label. */
        double max = scores[0];
        long best = 0;
        for (long i = 1; i < m->output_count; i++) {
            if (scores[i] > max) { max = scores[i]; best = i; }
        }
        double denom = 0.0;
        for (long i = 0; i < m->output_count; i++)
            denom += exp(scores[i] - max);
        void **pkeys = calloc((size_t)m->output_count, sizeof(void *));
        void **pvals = calloc((size_t)m->output_count, sizeof(void *));
        for (long i = 0; i < m->output_count; i++) {
            pkeys[i] = new_str(m->labels[i]);
            pvals[i] = ina_nsnumber_new_double(
                exp(scores[i] - max) / denom);
        }
        void *prob_dict =
            ina_nsdictionary_new(pkeys, pvals, m->output_count);
        for (long i = 0; i < m->output_count; i++) {
            release_obj(pkeys[i]);
            release_obj(pvals[i]);
        }
        free(pkeys); free(pvals);
        names[at] = m->pred_name;
        void *label_copy = new_str(m->labels[best]);
        values[at] = feature_value_new(FT_STRING, 0, 0, label_copy);
        release_obj(label_copy);
        at++;
        names[at] = m->pred_prob_name;
        values[at] = feature_value_new(FT_DICTIONARY, 0, 0, prob_dict);
        release_obj(prob_dict);
        at++;
    }
    for (long i = 0; i < m->output_count; i++) {
        names[at] = m->outputs[i].name;
        values[at] = feature_value_new(FT_DOUBLE, scores[i],
                                       (long long)scores[i], NULL);
        at++;
    }
    free(scores);
    void *provider = provider_from_pairs(names, values, total);
    for (long i = 0; i < total; i++) release_obj(values[i]);
    free(names); free(values);
    return provider;
}
static void *model_predict_plain(void *self, void *sel, void *input,
                                 void **error) {
    return model_predict(self, sel, input, NULL, error);
}

/* ---------------- Vision: colour histogram ---------------- */
static const char *const ina_color_bins[] = {
    "black", "white", "gray", "red", "orange", "yellow",
    "green", "cyan", "blue", "purple", "pink", "brown"
};
#define INA_COLOR_BIN_COUNT \
    ((long)(sizeof(ina_color_bins) / sizeof(ina_color_bins[0])))
enum {
    BIN_BLACK, BIN_WHITE, BIN_GRAY, BIN_RED, BIN_ORANGE, BIN_YELLOW,
    BIN_GREEN, BIN_CYAN, BIN_BLUE, BIN_PURPLE, BIN_PINK, BIN_BROWN
};
/* Classify one RGB pixel into a colour bin. Thresholds are ours:
   near-black/near-white first, low chroma is gray, otherwise the
   hue sector decides (dark orange is brown). */
static int color_bin_for_pixel(int r, int g, int b) {
    int max = r > g ? (r > b ? r : b) : (g > b ? g : b);
    int min = r < g ? (r < b ? r : b) : (g < b ? g : b);
    int chroma = max - min;
    if (max < 32) return BIN_BLACK;
    if (min > 223 && chroma < 40) return BIN_WHITE;
    if (chroma < 24) return BIN_GRAY;
    double hue;
    if (max == r) hue = 60.0 * ((double)(g - b) / chroma);
    else if (max == g) hue = 60.0 * (2.0 + (double)(b - r) / chroma);
    else hue = 60.0 * (4.0 + (double)(r - g) / chroma);
    if (hue < 0.0) hue += 360.0;
    if (hue >= 15.0 && hue < 45.0 && max < 160) return BIN_BROWN;
    if (hue >= 345.0 || hue < 15.0) return BIN_RED;
    if (hue < 45.0) return BIN_ORANGE;
    if (hue < 75.0) return BIN_YELLOW;
    if (hue < 165.0) return BIN_GREEN;
    if (hue < 195.0) return BIN_CYAN;
    if (hue < 255.0) return BIN_BLUE;
    if (hue < 300.0) return BIN_PURPLE;
    return BIN_PINK;
}
struct InaHistogram {
    long counts[16];
    double mean_r, mean_g, mean_b; /* 0..1 */
    long pixels;
};
/* Resolve handler geometry and compute the histogram. Returns 1 on
   success; on failure sets *why. Width/height are written back to
   the handler so -pixelWidth/-pixelHeight reflect what was used. */
static int handler_histogram(InaVNHandler *h, struct InaHistogram *hist,
                             const char **why) {
    memset(hist, 0, sizeof(*hist));
    if (h->load_error) { *why = h->load_error; return 0; }
    if (!h->data || !ina_is_kind_of(h->data, &ina_def_NSData.cls)) {
        *why = "VNImageRequestHandler has no pixel data.";
        return 0;
    }
    const unsigned char *bytes = msg0(h->data, "bytes");
    unsigned long len = imp_ulong(h->data, "length");
    unsigned long bpp = h->bytes_per_pixel ? h->bytes_per_pixel : 3;
    if (bpp != 1 && bpp != 3 && bpp != 4) {
        *why = "Raw pixels must be 1 (gray), 3 (RGB) or 4 (RGBA) "
               "bytes per pixel in this runtime.";
        return 0;
    }
    if (!bytes || len < bpp) {
        *why = "Pixel data is empty or shorter than one pixel.";
        return 0;
    }
    unsigned long width = h->width, height = h->height;
    unsigned long row_bytes = h->row_bytes;
    if (width && !height) {
        if (!row_bytes) row_bytes = width * bpp;
        if (row_bytes < width * bpp || len < width * bpp) {
            *why = "Pixel data is too short for the given width.";
            return 0;
        }
        height = 1 + (len - width * bpp) / row_bytes;
    } else if (!width && height) {
        if (len % (height * bpp) != 0) {
            *why = "Pixel data does not divide into the given height.";
            return 0;
        }
        width = len / (height * bpp);
    } else if (!width && !height) {
        unsigned long pixels = len / bpp;
        unsigned long root = (unsigned long)sqrt((double)pixels);
        while ((root + 1) * (root + 1) <= pixels) root++;
        while (root * root > pixels) root--;
        if (root > 0 && root * root == pixels) {
            width = height = root;
        } else {
            width = pixels;
            height = 1;
        }
    }
    if (!row_bytes) row_bytes = width * bpp;
    if (width == 0 || height == 0 || row_bytes < width * bpp ||
        (long)(width * height) > INA_VN_MAX_PIXELS ||
        len < row_bytes * (height - 1) + width * bpp) {
        *why = "Pixel data is too short for the given geometry "
               "(width/height/bytesPerPixel/rowBytes).";
        return 0;
    }
    h->width = width;
    h->height = height;
    h->bytes_per_pixel = bpp;
    h->row_bytes = row_bytes;
    double sum_r = 0, sum_g = 0, sum_b = 0;
    for (unsigned long y = 0; y < height; y++) {
        const unsigned char *row = bytes + y * row_bytes;
        for (unsigned long x = 0; x < width; x++) {
            const unsigned char *px = row + x * bpp;
            int r, g, b;
            if (bpp == 1) {
                r = g = b = px[0];
            } else {
                r = px[0]; g = px[1]; b = px[2];
            }
            hist->counts[color_bin_for_pixel(r, g, b)]++;
            sum_r += r; sum_g += g; sum_b += b;
        }
    }
    hist->pixels = (long)(width * height);
    hist->mean_r = sum_r / (255.0 * (double)hist->pixels);
    hist->mean_g = sum_g / (255.0 * (double)hist->pixels);
    hist->mean_b = sum_b / (255.0 * (double)hist->pixels);
    return 1;
}

/* ---------------- observations ---------------- */
static unsigned long ina_observation_counter;
static void *observation_new(InaClass *cls, const char *identifier,
                             double confidence) {
    InaVNObservation *o = ina_alloc_object(cls);
    if (!o) return NULL;
    if (confidence < 0.0) confidence = 0.0;
    if (confidence > 1.0) confidence = 1.0;
    o->confidence = (float)confidence;
    if (cls == &ina_def_VNClassificationObservation.cls) {
        o->identifier = new_str(identifier ? identifier : "");
    } else {
        char buf[64];
        snprintf(buf, sizeof(buf), "ina-observation-%lu",
                 ++ina_observation_counter);
        o->identifier = new_str(buf);
    }
    return o;
}
static float observation_confidence(void *self, void *sel) {
    (void)sel; return ((InaVNObservation *)self)->confidence;
}
static void *observation_identifier(void *self, void *sel) {
    (void)sel; return ((InaVNObservation *)self)->identifier;
}
static void observation_dealloc(void *self, void *sel) {
    (void)sel; release_obj(((InaVNObservation *)self)->identifier);
}
/* Sorted classification observations from parallel name/confidence
   arrays; zero-confidence entries are dropped. New NSArray. */
static void *observations_sorted(const char **names, const double *conf,
                                 long count) {
    long *order = calloc((size_t)(count > 0 ? count : 1), sizeof(long));
    long kept = 0;
    for (long i = 0; i < count; i++)
        if (conf[i] > 0.0) order[kept++] = i;
    for (long i = 1; i < kept; i++) { /* stable insertion sort, desc */
        long key = order[i];
        long j = i - 1;
        while (j >= 0 && conf[order[j]] < conf[key]) {
            order[j + 1] = order[j];
            j--;
        }
        order[j + 1] = key;
    }
    void **items = calloc((size_t)(kept > 0 ? kept : 1), sizeof(void *));
    for (long i = 0; i < kept; i++)
        items[i] = observation_new(
            &ina_def_VNClassificationObservation.cls,
            names[order[i]], conf[order[i]]);
    void *array = ina_nsarray_new(items, kept);
    for (long i = 0; i < kept; i++) release_obj(items[i]);
    free(items);
    free(order);
    return array;
}

/* ---------------- VNRequest ---------------- */
static void request_clear(InaVNRequest *r) {
    release_obj(r->results); r->results = NULL;
    if (r->handler) { cv_block_release(r->handler); r->handler = NULL; }
    r->cancelled = 0;
}
static void *request_init(void *self, void *sel) {
    (void)sel;
    request_clear(self);
    return self;
}
static void *request_init_handler(void *self, void *sel, void *handler) {
    (void)sel;
    InaVNRequest *r = self;
    request_clear(r);
    r->handler = cv_block_copy(handler);
    return self;
}
static void *request_results(void *self, void *sel) {
    (void)sel; return ((InaVNRequest *)self)->results;
}
static void *request_handler(void *self, void *sel) {
    (void)sel; return ((InaVNRequest *)self)->handler;
}
static void request_set_handler(void *self, void *sel, void *handler) {
    (void)sel;
    InaVNRequest *r = self;
    void *copy = cv_block_copy(handler);
    if (r->handler) cv_block_release(r->handler);
    r->handler = copy;
}
static void request_cancel(void *self, void *sel) {
    (void)sel; ((InaVNRequest *)self)->cancelled = 1;
}
static void request_dealloc(void *self, void *sel) {
    (void)sel; request_clear(self);
}
static void *classify_known(InaClass *cls, void *sel,
                            unsigned long revision, void **error) {
    (void)cls; (void)sel; (void)revision;
    if (error) *error = NULL;
    void **items = calloc((size_t)INA_COLOR_BIN_COUNT, sizeof(void *));
    for (long i = 0; i < INA_COLOR_BIN_COUNT; i++)
        items[i] = new_str(ina_color_bins[i]);
    void *array = ina_nsarray_new(items, INA_COLOR_BIN_COUNT);
    for (long i = 0; i < INA_COLOR_BIN_COUNT; i++) release_obj(items[i]);
    free(items);
    return array;
}

/* ---------------- VNCoreMLModel / VNCoreMLRequest ---------------- */
static void *vncoreml_model_for(InaClass *cls, void *sel, void *model,
                                void **error) {
    (void)cls; (void)sel;
    if (error) *error = NULL;
    if (!model || !ina_is_kind_of(model, &ina_def_MLModel.cls)) {
        set_error(error, VNErrorDomain, VN_ERR_GENERIC,
                  "VNCoreMLModel needs an MLModel loaded in this "
                  "runtime.");
        return NULL;
    }
    InaVNCoreMLModel *m = ina_alloc_object(&ina_def_VNCoreMLModel.cls);
    if (!m) return NULL;
    set_obj(&m->model, model);
    return m;
}
static void *vncoreml_model_model(void *self, void *sel) {
    (void)sel; return ((InaVNCoreMLModel *)self)->model;
}
static void vncoreml_model_dealloc(void *self, void *sel) {
    (void)sel; release_obj(((InaVNCoreMLModel *)self)->model);
}
static void *vncoreml_request_init(void *self, void *sel, void *model,
                                   void *handler) {
    (void)sel;
    InaVNCoreMLRequest *r = self;
    request_clear((InaVNRequest *)r);
    release_obj(r->model);
    r->model = NULL;
    set_obj(&r->model, model);
    r->handler = cv_block_copy(handler);
    return self;
}
static void *vncoreml_request_model(void *self, void *sel) {
    (void)sel; return ((InaVNCoreMLRequest *)self)->model;
}
static void vncoreml_request_dealloc(void *self, void *sel) {
    (void)sel;
    InaVNCoreMLRequest *r = self;
    request_clear((InaVNRequest *)r);
    release_obj(r->model);
    r->model = NULL;
}

/* ---------------- VNImageRequestHandler ---------------- */
static void handler_clear(InaVNHandler *h) {
    release_obj(h->data); h->data = NULL;
    release_obj(h->options); h->options = NULL;
    h->width = h->height = h->bytes_per_pixel = h->row_bytes = 0;
    h->geometry_given = 0;
    free(h->load_error); h->load_error = NULL;
}
static unsigned long option_ulong(void *options, const char *key) {
    double v;
    void *value = dict_get_cstr(options, key);
    if (!number_value(value, &v) || v < 0.0) return 0;
    return (unsigned long)v;
}
static void handler_apply_options(InaVNHandler *h, void *options) {
    if (!options) return;
    unsigned long w = option_ulong(options, "inaPixelWidth");
    unsigned long ht = option_ulong(options, "inaPixelHeight");
    unsigned long bpp = option_ulong(options, "inaBytesPerPixel");
    unsigned long row = option_ulong(options, "inaRowBytes");
    if (w) h->width = w;
    if (ht) h->height = ht;
    if (bpp) h->bytes_per_pixel = bpp;
    if (row) h->row_bytes = row;
}
static void *handler_init_data(void *self, void *sel, void *data,
                               void *options) {
    (void)sel;
    InaVNHandler *h = self;
    handler_clear(h);
    set_obj(&h->data, data);
    set_obj(&h->options, options);
    handler_apply_options(h, options);
    return self;
}
static void *handler_init_url(void *self, void *sel, void *url,
                              void *options) {
    (void)sel;
    InaVNHandler *h = self;
    handler_clear(h);
    set_obj(&h->options, options);
    handler_apply_options(h, options);
    char *path = url_to_path(url);
    long len = 0;
    char *bytes = path ? read_file_capped(
                             path, INA_VN_MAX_PIXELS * 4, &len)
                       : NULL;
    free(path);
    if (!bytes) {
        h->load_error = strdup(
            "VNImageRequestHandler could not read raw pixel bytes "
            "from the given URL.");
        return self;
    }
    void *data = ina_nsdata_new(bytes, len);
    free(bytes);
    set_obj(&h->data, data);
    release_obj(data);
    return self;
}
static void *handler_init_geometry(void *self, void *sel, void *data,
                                   unsigned long width,
                                   unsigned long height,
                                   unsigned long bytes_per_pixel,
                                   unsigned long row_bytes, void *options) {
    (void)sel;
    InaVNHandler *h = self;
    handler_clear(h);
    set_obj(&h->data, data);
    set_obj(&h->options, options);
    h->width = width;
    h->height = height;
    h->bytes_per_pixel = bytes_per_pixel;
    h->row_bytes = row_bytes;
    h->geometry_given = 1;
    return self;
}
static unsigned long handler_width(void *self, void *sel) {
    (void)sel; return ((InaVNHandler *)self)->width;
}
static unsigned long handler_height(void *self, void *sel) {
    (void)sel; return ((InaVNHandler *)self)->height;
}
static void handler_dealloc(void *self, void *sel) {
    (void)sel; handler_clear(self);
}

/* Run one request against a computed histogram. Returns NULL on
   success (results set) or an NSError. */
static void *perform_one(void *request, struct InaHistogram *hist) {
    InaVNRequest *r = request;
    if (r->cancelled)
        return make_error(VNErrorDomain, VN_ERR_GENERIC,
                          "This VNRequest was cancelled.");
    double fractions[16];
    for (long i = 0; i < INA_COLOR_BIN_COUNT; i++)
        fractions[i] = hist->pixels
                           ? (double)hist->counts[i] / (double)hist->pixels
                           : 0.0;
    if (ina_is_kind_of(request, &ina_def_VNClassifyImageRequest.cls)) {
        void *results = observations_sorted((const char **)ina_color_bins, fractions,
                                            INA_COLOR_BIN_COUNT);
        set_obj(&r->results, results);
        release_obj(results);
        return NULL;
    }
    if (ina_is_kind_of(request, &ina_def_VNCoreMLRequest.cls)) {
        InaVNCoreMLRequest *cr = request;
        void *vn_model = cr->model;
        void *model = vn_model &&
                              ina_is_kind_of(vn_model,
                                             &ina_def_VNCoreMLModel.cls)
                          ? ((InaVNCoreMLModel *)vn_model)->model
                          : NULL;
        if (!model)
            return make_error(VNErrorDomain, VN_ERR_GENERIC,
                              "VNCoreMLRequest has no VNCoreMLModel.");
        /* Histogram features: bin fractions + mean RGB. */
        long feature_count = INA_COLOR_BIN_COUNT + 3;
        char **names = calloc((size_t)feature_count, sizeof(char *));
        void **values = calloc((size_t)feature_count, sizeof(void *));
        for (long i = 0; i < INA_COLOR_BIN_COUNT; i++) {
            names[i] = (char *)ina_color_bins[i];
            values[i] = feature_value_new(FT_DOUBLE, fractions[i],
                                          (long long)fractions[i], NULL);
        }
        names[INA_COLOR_BIN_COUNT] = "meanRed";
        values[INA_COLOR_BIN_COUNT] =
            feature_value_new(FT_DOUBLE, hist->mean_r, 0, NULL);
        names[INA_COLOR_BIN_COUNT + 1] = "meanGreen";
        values[INA_COLOR_BIN_COUNT + 1] =
            feature_value_new(FT_DOUBLE, hist->mean_g, 0, NULL);
        names[INA_COLOR_BIN_COUNT + 2] = "meanBlue";
        values[INA_COLOR_BIN_COUNT + 2] =
            feature_value_new(FT_DOUBLE, hist->mean_b, 0, NULL);
        void *provider = provider_from_pairs(names, values, feature_count);
        for (long i = 0; i < feature_count; i++) release_obj(values[i]);
        free(names); free(values);
        void *error = NULL;
        void *prediction = model_predict(model, NULL, provider, NULL,
                                         &error);
        release_obj(provider);
        if (!prediction) return error;
        InaMLModel *m = model;
        const char **out_names = NULL;
        double *conf = NULL;
        long out_count = 0;
        char **owned_names = NULL;
        void *prob_feature = m->pred_prob_name
                                 ? input_feature(prediction,
                                                 m->pred_prob_name)
                                 : NULL;
        void *prob_dict = prob_feature &&
                                  ina_is_kind_of(
                                      prob_feature,
                                      &ina_def_MLFeatureValue.cls)
                              ? ((InaMLFeatureValue *)prob_feature)->obj
                              : NULL;
        if (prob_dict &&
            ina_is_kind_of(prob_dict, &ina_def_NSDictionary.cls)) {
            void *keys = msg0(prob_dict, "allKeys");
            out_count = (long)array_count(keys);
            owned_names = calloc((size_t)(out_count ? out_count : 1),
                                 sizeof(char *));
            conf = calloc((size_t)(out_count ? out_count : 1),
                          sizeof(double));
            for (long i = 0; i < out_count; i++) {
                void *key = array_at(keys, (unsigned long)i);
                owned_names[i] =
                    strdup(is_string_obj(key) ? ina_nsstring_utf8(key)
                                              : "");
                double v;
                conf[i] = number_value(msg1(prob_dict, "objectForKey:",
                                            key),
                                       &v)
                              ? v
                              : 0.0;
            }
            release_obj(keys);
            out_names = (const char **)owned_names;
        } else {
            out_count = m->output_count;
            out_names = calloc((size_t)out_count, sizeof(char *));
            conf = calloc((size_t)out_count, sizeof(double));
            for (long i = 0; i < out_count; i++) {
                ((const char **)out_names)[i] = m->outputs[i].name;
                void *feature =
                    input_feature(prediction, m->outputs[i].name);
                conf[i] = feature &&
                                  ina_is_kind_of(
                                      feature,
                                      &ina_def_MLFeatureValue.cls)
                              ? ((InaMLFeatureValue *)feature)->d
                              : 0.0;
                if (conf[i] < 0.0) conf[i] = 0.0;
                if (conf[i] > 1.0) conf[i] = 1.0;
            }
        }
        void *results = observations_sorted(out_names, conf, out_count);
        set_obj(&r->results, results);
        release_obj(results);
        if (owned_names) {
            for (long i = 0; i < out_count; i++) free(owned_names[i]);
            free(owned_names);
        }
        free((void *)out_names == (void *)owned_names ? NULL
                                                      : (void *)out_names);
        free(conf);
        release_obj(prediction);
        return NULL;
    }
    return make_error(VNErrorDomain, VN_ERR_UNSUPPORTED_REQUEST,
                      "This VNRequest subclass is not implemented in "
                      "this runtime (only VNClassifyImageRequest and "
                      "VNCoreMLRequest are).");
}
static int handler_perform(void *self, void *sel, void *requests,
                           void **error) {
    (void)sel;
    if (error) *error = NULL;
    InaVNHandler *h = self;
    unsigned long n = array_count(requests);
    if (!requests ||
        !ina_is_kind_of(requests, &ina_def_NSArray.cls)) {
        set_error(error, VNErrorDomain, VN_ERR_GENERIC,
                  "performRequests:error: needs an NSArray of "
                  "VNRequest.");
        return 0;
    }
    struct InaHistogram hist;
    const char *why = NULL;
    if (!handler_histogram(h, &hist, &why)) {
        void *err = make_error(VNErrorDomain, VN_ERR_INVALID_IMAGE,
                               why ? why : "Invalid image data.");
        for (unsigned long i = 0; i < n; i++) {
            void *request = array_at(requests, i);
            if (request &&
                ina_is_kind_of(request, &ina_def_VNRequest.cls))
                invoke_request_block(((InaVNRequest *)request)->handler,
                                     request, err);
        }
        if (error) *error = err;
        return 0;
    }
    for (unsigned long i = 0; i < n; i++) {
        void *request = array_at(requests, i);
        if (!request ||
            !ina_is_kind_of(request, &ina_def_VNRequest.cls)) {
            void *err = make_error(VNErrorDomain,
                                   VN_ERR_UNSUPPORTED_REQUEST,
                                   "performRequests:error: entries "
                                   "must be VNRequest objects.");
            if (error) *error = err;
            return 0;
        }
        InaVNRequest *r = request;
        set_obj(&r->results, NULL);
        void *err = perform_one(request, &hist);
        invoke_request_block(r->handler, request, err);
        if (err) {
            if (error) *error = err;
            return 0;
        }
    }
    return 1;
}

/* ---------------- host probes ---------------- */
int ina_coreml_vision_supported(void) { return 1; }
long ina_vision_color_bin_count(void) { return INA_COLOR_BIN_COUNT; }

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}

static const InaHostMethod multiarray_methods[] = {
    {"initWithShape:dataType:error:", "@40@0:8@16q24^@32",
     (void *)multiarray_init_shape},
    {"count", "Q16@0:8", (void *)multiarray_count},
    {"shape", "@16@0:8", (void *)multiarray_shape},
    {"strides", "@16@0:8", (void *)multiarray_strides},
    {"dataType", "q16@0:8", (void *)multiarray_data_type},
    {"objectAtIndexedSubscript:", "@24@0:8Q16", (void *)multiarray_at},
    {"setObject:atIndexedSubscript:", "v32@0:8@16Q24",
     (void *)multiarray_set_at},
    {"dealloc", "v16@0:8", (void *)multiarray_dealloc},
};
InaHostClassDef ina_def_MLMultiArray = {
    .methods = METHODS(multiarray_methods), .class_methods = NO_METHODS,
    .name = "MLMultiArray", .super_name = "NSObject",
    .instance_size = sizeof(InaMLMultiArray),
};

static const InaHostMethod featurevalue_methods[] = {
    {"type", "q16@0:8", (void *)fv_type},
    {"doubleValue", "d16@0:8", (void *)fv_double},
    {"int64Value", "q16@0:8", (void *)fv_int64},
    {"stringValue", "@16@0:8", (void *)fv_string},
    {"multiArrayValue", "@16@0:8", (void *)fv_multiarray},
    {"dictionaryValue", "@16@0:8", (void *)fv_dictionary},
    {"dealloc", "v16@0:8", (void *)fv_dealloc},
};
static const InaHostMethod featurevalue_class_methods[] = {
    {"featureValueWithDouble:", "@24@0:8d16", (void *)fv_with_double},
    {"featureValueWithInt64:", "@24@0:8q16", (void *)fv_with_int64},
    {"featureValueWithString:", "@24@0:8@16", (void *)fv_with_string},
    {"featureValueWithMultiArray:", "@24@0:8@16",
     (void *)fv_with_multiarray},
    {"featureValueWithDictionary:", "@24@0:8@16",
     (void *)fv_with_dictionary},
};
InaHostClassDef ina_def_MLFeatureValue = {
    .methods = METHODS(featurevalue_methods),
    .class_methods = METHODS(featurevalue_class_methods),
    .name = "MLFeatureValue", .super_name = "NSObject",
    .instance_size = sizeof(InaMLFeatureValue),
};

static const InaHostMethod provider_methods[] = {
    {"initWithDictionary:error:", "@32@0:8@16^@24",
     (void *)provider_init_dict},
    {"featureValueForName:", "@24@0:8@16", (void *)provider_feature},
    {"featureNames", "@16@0:8", (void *)provider_names},
    {"dealloc", "v16@0:8", (void *)provider_dealloc},
};
InaHostClassDef ina_def_MLDictionaryFeatureProvider = {
    .methods = METHODS(provider_methods), .class_methods = NO_METHODS,
    .name = "MLDictionaryFeatureProvider", .super_name = "NSObject",
    .instance_size = sizeof(InaMLProvider),
};

static const InaHostMethod fdesc_methods[] = {
    {"name", "@16@0:8", (void *)fdesc_name},
    {"type", "q16@0:8", (void *)fdesc_type},
    {"isOptional", "B16@0:8", (void *)fdesc_optional},
    {"dealloc", "v16@0:8", (void *)fdesc_dealloc},
};
InaHostClassDef ina_def_MLFeatureDescription = {
    .methods = METHODS(fdesc_methods), .class_methods = NO_METHODS,
    .name = "MLFeatureDescription", .super_name = "NSObject",
    .instance_size = sizeof(InaMLFeatureDesc),
};

static const InaHostMethod mdesc_methods[] = {
    {"inputDescriptionsByName", "@16@0:8", (void *)mdesc_inputs},
    {"outputDescriptionsByName", "@16@0:8", (void *)mdesc_outputs},
    {"predictedFeatureName", "@16@0:8", (void *)mdesc_pred},
    {"predictedProbabilitiesName", "@16@0:8", (void *)mdesc_pred_prob},
    {"metadata", "@16@0:8", (void *)mdesc_metadata},
    {"dealloc", "v16@0:8", (void *)mdesc_dealloc},
};
InaHostClassDef ina_def_MLModelDescription = {
    .methods = METHODS(mdesc_methods), .class_methods = NO_METHODS,
    .name = "MLModelDescription", .super_name = "NSObject",
    .instance_size = sizeof(InaMLModelDesc),
};

static const InaHostMethod config_methods[] = {
    {"computeUnits", "q16@0:8", (void *)config_units},
    {"setComputeUnits:", "v24@0:8q16", (void *)config_set_units},
};
InaHostClassDef ina_def_MLModelConfiguration = {
    .methods = METHODS(config_methods), .class_methods = NO_METHODS,
    .name = "MLModelConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaMLConfig),
};

InaHostClassDef ina_def_MLPredictionOptions = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "MLPredictionOptions", .super_name = "NSObject",
    .instance_size = sizeof(InaMLPredictionOptions),
};

static const InaHostMethod model_methods[] = {
    {"initWithContentsOfURL:error:", "@32@0:8@16^@24",
     (void *)model_init_url},
    {"initWithContentsOfURL:configuration:error:", "@40@0:8@16@24^@32",
     (void *)model_init_url_config},
    {"modelDescription", "@16@0:8", (void *)model_description},
    {"configuration", "@16@0:8", (void *)model_configuration},
    {"predictionFromFeatures:error:", "@32@0:8@16^@24",
     (void *)model_predict_plain},
    {"predictionFromFeatures:options:error:", "@40@0:8@16@24^@32",
     (void *)model_predict},
    {"dealloc", "v16@0:8", (void *)model_dealloc},
};
static const InaHostMethod model_class_methods[] = {
    {"modelWithContentsOfURL:error:", "@32@0:8@16^@24",
     (void *)model_with_url},
    {"modelWithContentsOfURL:configuration:error:", "@40@0:8@16@24^@32",
     (void *)model_with_url_config},
};
InaHostClassDef ina_def_MLModel = {
    .methods = METHODS(model_methods),
    .class_methods = METHODS(model_class_methods),
    .name = "MLModel", .super_name = "NSObject",
    .instance_size = sizeof(InaMLModel),
};

static const InaHostMethod observation_methods[] = {
    {"confidence", "f16@0:8", (void *)observation_confidence},
    {"identifier", "@16@0:8", (void *)observation_identifier},
    {"dealloc", "v16@0:8", (void *)observation_dealloc},
};
InaHostClassDef ina_def_VNObservation = {
    .methods = METHODS(observation_methods), .class_methods = NO_METHODS,
    .name = "VNObservation", .super_name = "NSObject",
    .instance_size = sizeof(InaVNObservation),
};
InaHostClassDef ina_def_VNClassificationObservation = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "VNClassificationObservation", .super_name = "VNObservation",
    .instance_size = sizeof(InaVNObservation),
};

static const InaHostMethod request_methods[] = {
    {"init", "@16@0:8", (void *)request_init},
    {"initWithCompletionHandler:", "@24@0:8@?16",
     (void *)request_init_handler},
    {"results", "@16@0:8", (void *)request_results},
    {"completionHandler", "@16@0:8", (void *)request_handler},
    {"setCompletionHandler:", "v24@0:8@?16",
     (void *)request_set_handler},
    {"cancel", "v16@0:8", (void *)request_cancel},
    {"dealloc", "v16@0:8", (void *)request_dealloc},
};
InaHostClassDef ina_def_VNRequest = {
    .methods = METHODS(request_methods), .class_methods = NO_METHODS,
    .name = "VNRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaVNRequest),
};
InaHostClassDef ina_def_VNImageBasedRequest = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "VNImageBasedRequest", .super_name = "VNRequest",
    .instance_size = sizeof(InaVNRequest),
};

static const InaHostMethod classify_methods[] = {
    {"knownClassificationsForRevision:error:", "@32@0:8Q16^@24",
     (void *)classify_known},
};
InaHostClassDef ina_def_VNClassifyImageRequest = {
    .methods = METHODS(classify_methods), .class_methods = NO_METHODS,
    .name = "VNClassifyImageRequest",
    .super_name = "VNImageBasedRequest",
    .instance_size = sizeof(InaVNRequest),
};

static const InaHostMethod vncoreml_model_methods[] = {
    {"model", "@16@0:8", (void *)vncoreml_model_model},
    {"dealloc", "v16@0:8", (void *)vncoreml_model_dealloc},
};
static const InaHostMethod vncoreml_model_class_methods[] = {
    {"modelForMLModel:error:", "@32@0:8@16^@24",
     (void *)vncoreml_model_for},
};
InaHostClassDef ina_def_VNCoreMLModel = {
    .methods = METHODS(vncoreml_model_methods),
    .class_methods = METHODS(vncoreml_model_class_methods),
    .name = "VNCoreMLModel", .super_name = "NSObject",
    .instance_size = sizeof(InaVNCoreMLModel),
};

static const InaHostMethod vncoreml_request_methods[] = {
    {"initWithModel:completionHandler:", "@32@0:8@16@?24",
     (void *)vncoreml_request_init},
    {"model", "@16@0:8", (void *)vncoreml_request_model},
    {"dealloc", "v16@0:8", (void *)vncoreml_request_dealloc},
};
InaHostClassDef ina_def_VNCoreMLRequest = {
    .methods = METHODS(vncoreml_request_methods),
    .class_methods = NO_METHODS,
    .name = "VNCoreMLRequest", .super_name = "VNImageBasedRequest",
    .instance_size = sizeof(InaVNCoreMLRequest),
};

static const InaHostMethod handler_methods[] = {
    {"initWithData:options:", "@32@0:8@16@24", (void *)handler_init_data},
    {"initWithURL:options:", "@32@0:8@16@24", (void *)handler_init_url},
    {"initWithData:pixelWidth:pixelHeight:bytesPerPixel:rowBytes:options:",
     "@64@0:8@16Q24Q32Q40Q48@56", (void *)handler_init_geometry},
    {"pixelWidth", "Q16@0:8", (void *)handler_width},
    {"pixelHeight", "Q16@0:8", (void *)handler_height},
    {"performRequests:error:", "B32@0:8@16^@24",
     (void *)handler_perform},
    {"dealloc", "v16@0:8", (void *)handler_dealloc},
};
InaHostClassDef ina_def_VNImageRequestHandler = {
    .methods = METHODS(handler_methods), .class_methods = NO_METHODS,
    .name = "VNImageRequestHandler", .super_name = "NSObject",
    .instance_size = sizeof(InaVNHandler),
};
#undef METHODS
#undef NO_METHODS

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_coreml_vision(void) {
    ina_register_host_class(&ina_def_MLMultiArray);
    ina_register_host_class(&ina_def_MLFeatureValue);
    ina_register_host_class(&ina_def_MLDictionaryFeatureProvider);
    ina_register_host_class(&ina_def_MLFeatureDescription);
    ina_register_host_class(&ina_def_MLModelDescription);
    ina_register_host_class(&ina_def_MLModelConfiguration);
    ina_register_host_class(&ina_def_MLPredictionOptions);
    ina_register_host_class(&ina_def_MLModel);
    ina_register_host_class(&ina_def_VNObservation);
    ina_register_host_class(&ina_def_VNClassificationObservation);
    ina_register_host_class(&ina_def_VNRequest);
    ina_register_host_class(&ina_def_VNImageBasedRequest);
    ina_register_host_class(&ina_def_VNClassifyImageRequest);
    ina_register_host_class(&ina_def_VNCoreMLModel);
    ina_register_host_class(&ina_def_VNCoreMLRequest);
    ina_register_host_class(&ina_def_VNImageRequestHandler);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_coreml_vision_symbols[] = {
    CLS_SYM(MLMultiArray), CLS_SYM(MLFeatureValue),
    CLS_SYM(MLDictionaryFeatureProvider), CLS_SYM(MLFeatureDescription),
    CLS_SYM(MLModelDescription), CLS_SYM(MLModelConfiguration),
    CLS_SYM(MLPredictionOptions), CLS_SYM(MLModel),
    CLS_SYM(VNObservation), CLS_SYM(VNClassificationObservation),
    CLS_SYM(VNRequest), CLS_SYM(VNImageBasedRequest),
    CLS_SYM(VNClassifyImageRequest), CLS_SYM(VNCoreMLModel),
    CLS_SYM(VNCoreMLRequest), CLS_SYM(VNImageRequestHandler),
    {"_MLModelErrorDomain", &MLModelErrorDomain},
    {"_VNErrorDomain", &VNErrorDomain},
    {"_ina_coreml_vision_supported",
     (void *)ina_coreml_vision_supported},
    {"_ina_vision_color_bin_count", (void *)ina_vision_color_bin_count},
    {NULL, NULL},
};
const int ina_coreml_vision_symbol_count =
    (int)(sizeof(ina_coreml_vision_symbols) /
          sizeof(ina_coreml_vision_symbols[0])) - 1;
const int ina_coreml_vision_count =
    (int)(sizeof(ina_coreml_vision_symbols) /
          sizeof(ina_coreml_vision_symbols[0])) - 1;
