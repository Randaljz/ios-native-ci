/* Clean-room Metal (basic) + CoreMotion subset. Written from the
   public API surface; behaviour is ours. No Apple code, headers, or
   binaries.
 *
 * Metal here is an honest CPU implementation, not a GPU:
 * MTLCreateSystemDefaultDevice returns a singleton device whose name
 * says so. Command queues/buffers and render command encoders record
 * render passes; -commit executes them synchronously on the calling
 * thread by really writing each MTLLoadActionClear attachment's clear
 * color into the texture's CPU pixels (channel order and sRGB
 * encoding follow the pixel format), where -getBytes:... can read it
 * back. Load/DontCare leave pixels untouched, the store action is
 * recorded only (CPU pixels are always stored), and depth/stencil
 * attachments are stored but never rendered. There is no shader
 * compiler, pipeline state, draw call, drawable/presentation, or
 * CAMetalLayer in this subset; those selectors are absent rather
 * than faked. Textures are 2D, single-sample, single-array-slice,
 * in R8/RGBA8/BGRA8 (plain or sRGB) only, capped at 16384 px per
 * dimension and 128 MiB; buffers cap at 256 MiB. Anything outside
 * that makes the creation call return nil.
 *
 * CoreMotion samples come only from a host-provided source: the
 * file named by INA_MOTION_FILE (lines "accel x y z" in g and
 * "gyro x y z" in rad/s; the last line per sensor wins and the file
 * is re-read for every sample, so a host sensor bridge can append or
 * rewrite it live) or the INA_ACCELEROMETER / INA_GYROSCOPE
 * environment variables ("x,y,z"). File wins per sensor, env is the
 * fallback. With no parseable source a sensor reports unavailable,
 * starting it does nothing, data getters return nil, and handlers
 * are never called: no sample is ever invented. Handler delivery
 * runs on an internal thread per sensor (first sample immediately,
 * then once per update interval); the NSOperationQueue argument is
 * stored, not retained, and ignored because this runtime has no
 * NSOperationQueue yet. Magnetometer and fused device motion are
 * reported unavailable. Timestamps are monotonic-clock seconds. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

extern InaHostClassDef ina_def_NSString;
extern InaHostClassDef ina_def_InaMTLDevice, ina_def_InaMTLCommandQueue,
    ina_def_InaMTLCommandBuffer, ina_def_InaMTLRenderCommandEncoder,
    ina_def_InaMTLTexture, ina_def_InaMTLBuffer,
    ina_def_MTLTextureDescriptor,
    ina_def_MTLRenderPassAttachmentDescriptor,
    ina_def_MTLRenderPassColorAttachmentDescriptor,
    ina_def_MTLRenderPassDepthAttachmentDescriptor,
    ina_def_MTLRenderPassStencilAttachmentDescriptor,
    ina_def_MTLRenderPassColorAttachmentDescriptorArray,
    ina_def_MTLRenderPassDescriptor,
    ina_def_CMLogItem, ina_def_CMAccelerometerData, ina_def_CMGyroData,
    ina_def_CMMotionManager;

/* ---------------- value types (mirror guest/ina_metal_motion.h) ---- */
typedef struct { double red, green, blue, alpha; } InaClearColor;
typedef struct { unsigned long x, y, z; } InaOrigin;
typedef struct { unsigned long width, height, depth; } InaSize3;
typedef struct { InaOrigin origin; InaSize3 size; } InaRegion;
typedef struct { double x, y, z; } InaVec3; /* CMAcceleration/CMRotationRate */

enum {
    INA_PF_INVALID = 0, INA_PF_R8 = 10,
    INA_PF_RGBA8 = 70, INA_PF_RGBA8_SRGB = 71,
    INA_PF_BGRA8 = 80, INA_PF_BGRA8_SRGB = 81
};
enum { INA_LOAD_DONTCARE = 0, INA_LOAD_LOAD = 1, INA_LOAD_CLEAR = 2 };
enum {
    INA_CB_NOT_ENQUEUED = 0, INA_CB_ENQUEUED = 1, INA_CB_COMMITTED = 2,
    INA_CB_SCHEDULED = 3, INA_CB_COMPLETED = 4, INA_CB_ERROR = 5
};
#define INA_MAX_COLOR_ATTACHMENTS 8
#define INA_MAX_MIP_LEVELS 16
#define INA_MAX_TEXTURE_DIM 16384UL
#define INA_MAX_TEXTURE_BYTES (128UL * 1024 * 1024)
#define INA_MAX_BUFFER_BYTES (256UL * 1024 * 1024)

/* ---------------- object layouts ---------------- */
typedef struct { void *isa; void *name; } InaMTLDevice;
typedef struct {
    void *isa; void *device; void *label; unsigned long max_buffers;
} InaMTLQueue;
typedef struct {
    void *isa; void *device; void *label;
    unsigned long width, height, mip_levels;
    long pixel_format, texture_type, usage, storage_mode;
    unsigned char *levels[INA_MAX_MIP_LEVELS]; /* CPU pixels per mip */
} InaMTLTexture;
typedef struct {
    void *isa; void *device; void *label;
    unsigned long length; long options; void *bytes;
} InaMTLBuffer;
typedef struct {
    void *isa;
    unsigned long width, height, depth, mip_levels, sample_count,
        array_length;
    long pixel_format, texture_type, usage, storage_mode;
} InaTextureDesc;
typedef struct {
    void *isa; void *texture;
    unsigned long level, slice;
    long load_action, store_action;
    InaClearColor clear_color;
    double clear_depth;
    unsigned int clear_stencil;
} InaAttachmentDesc;
typedef struct {
    void *isa; void *items[INA_MAX_COLOR_ATTACHMENTS];
} InaAttachmentArray;
typedef struct {
    void *isa; void *color_array; void *depth; void *stencil;
} InaRenderPassDesc;

typedef struct {
    void *texture; /* retained InaMTLTexture or NULL */
    unsigned long level;
    long load_action;
    InaClearColor clear_color;
} InaRecordedAttachment;
typedef struct {
    void *isa; void *device; void *label;
    void *command_buffer; /* weak: the buffer retains its encoders */
    int ended;
    InaRecordedAttachment color[INA_MAX_COLOR_ATTACHMENTS];
    long color_count;
} InaMTLEncoder;
typedef struct {
    void *isa; void *queue; void *device; void *label; void *error;
    long status;
    void **encoders; long encoder_count, encoder_cap;
    void **scheduled_handlers; long scheduled_count, scheduled_cap;
    void **completed_handlers; long completed_count, completed_cap;
    int committed;
} InaMTLCommandBuffer;

typedef struct { void *isa; double timestamp; InaVec3 value; } InaCMData;
typedef struct {
    void *isa;
    double accel_interval, gyro_interval;
    int accel_active, gyro_active;
    void *accel_handler, *gyro_handler; /* copied blocks or NULL */
    void *accel_queue, *gyro_queue;     /* stored, not retained */
    pthread_t accel_thread, gyro_thread;
    int accel_thread_running, gyro_thread_running;
    volatile int accel_stop, gyro_stop;
    pthread_mutex_t mutex;
} InaMotionManager;

/* ---------------- retain/release (header-magic aware) ----------------
   Same pattern as src/network.c: objects from ina_alloc_object carry
   {refcount, magic} in front of isa; guest constant strings and our
   static constants do not and are immortal here. Strings we store
   are copied into heap NSStrings instead of retaining guest strings. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
static int obj_has_header(void *obj) {
    return obj && !((uintptr_t)obj & 7) && (uintptr_t)obj >= 0x10000 && (uintptr_t)obj < ((uintptr_t)1 << 48) && ((long *)obj)[-1] == INA_OBJ_MAGIC;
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
static int is_string_obj(void *obj) {
    return obj && ina_is_kind_of(obj, &ina_def_NSString.cls);
}
/* Store a copied label (or NULL); non-strings clear the label. */
static void set_label(void **slot, void *label) {
    void *copy = is_string_obj(label)
        ? ina_nsstring_new(ina_nsstring_utf8(label), -1) : NULL;
    set_obj(slot, copy);
    release_obj(copy);
}
static void *make_error(const char *description) {
    /* Heap strings, not static constants: foundation's dictionary and
       error constructors retain their arguments by reading the
       refcount header in front of isa, which constants do not have. */
    InaClass *cls = ina_class_named("NSError");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa,
                                        "errorWithDomain:code:userInfo:");
    if (!imp) return NULL;
    void *domain = ina_nsstring_new("INA.Metal", -1);
    void *key = ina_nsstring_new("NSLocalizedDescriptionKey", -1);
    void *value = ina_nsstring_new(description, -1);
    void *keys[1] = { key };
    void *vals[1] = { value };
    void *info = ina_nsdictionary_new(keys, vals, 1);
    void *error = ((void *(*)(void *, void *, void *, long, void *))imp)(
        cls, (void *)"errorWithDomain:code:userInfo:", domain, 1L, info);
    release_obj(domain);
    release_obj(key);
    release_obj(value);
    release_obj(info);
    return error;
}

/* ---------------- blocks (same ABI/pattern as src/network.c) ------- */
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

static void *mm_block_copy(const void *src) {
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
static void mm_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
static int handler_list_add(void ***list, long *count, long *cap,
                            void *block) {
    void *copy = mm_block_copy(block);
    if (!copy) return 0;
    if (*count == *cap) {
        long grown_cap = *cap ? *cap * 2 : 4;
        void **grown = realloc(*list, (size_t)grown_cap * sizeof(void *));
        if (!grown) { mm_block_release(copy); return 0; }
        *list = grown;
        *cap = grown_cap;
    }
    (*list)[(*count)++] = copy;
    return 1;
}
static void handler_list_clear(void ***list, long *count, long *cap) {
    for (long i = 0; i < *count; i++) mm_block_release((*list)[i]);
    free(*list);
    *list = NULL;
    *count = *cap = 0;
}

/* ---------------- textures ---------------- */
static unsigned long pixel_format_bpp(long format) {
    switch (format) {
    case INA_PF_R8: return 1;
    case INA_PF_RGBA8: case INA_PF_RGBA8_SRGB:
    case INA_PF_BGRA8: case INA_PF_BGRA8_SRGB: return 4;
    default: return 0;
    }
}
static int pixel_format_is_srgb(long format) {
    return format == INA_PF_RGBA8_SRGB || format == INA_PF_BGRA8_SRGB;
}
static unsigned long mip_dim(unsigned long base, unsigned long level) {
    unsigned long dim = level >= 31 ? 0 : base >> level;
    return dim ? dim : 1;
}
static double clamp01(double v) {
    if (!(v >= 0.0)) return 0.0; /* also catches NaN */
    return v > 1.0 ? 1.0 : v;
}
static unsigned char channel_byte(double v, int srgb) {
    v = clamp01(v);
    if (srgb)
        v = v <= 0.0031308 ? v * 12.92
                           : 1.055 * pow(v, 1.0 / 2.4) - 0.055;
    return (unsigned char)(v * 255.0 + 0.5);
}
/* Really write the clear color into the texture's CPU pixels. */
static void texture_clear(InaMTLTexture *t, unsigned long level,
                          InaClearColor color) {
    if (level >= t->mip_levels || !t->levels[level]) return;
    unsigned long w = mip_dim(t->width, level);
    unsigned long h = mip_dim(t->height, level);
    unsigned long bpp = pixel_format_bpp(t->pixel_format);
    int srgb = pixel_format_is_srgb(t->pixel_format);
    unsigned char px[4] = {0, 0, 0, 0};
    if (t->pixel_format == INA_PF_R8) {
        px[0] = channel_byte(color.red, 0);
    } else if (t->pixel_format == INA_PF_BGRA8 ||
               t->pixel_format == INA_PF_BGRA8_SRGB) {
        px[0] = channel_byte(color.blue, srgb);
        px[1] = channel_byte(color.green, srgb);
        px[2] = channel_byte(color.red, srgb);
        px[3] = channel_byte(color.alpha, 0);
    } else { /* RGBA8 */
        px[0] = channel_byte(color.red, srgb);
        px[1] = channel_byte(color.green, srgb);
        px[2] = channel_byte(color.blue, srgb);
        px[3] = channel_byte(color.alpha, 0);
    }
    unsigned char *pixels = t->levels[level];
    for (unsigned long i = 0; i < w * h; i++)
        memcpy(pixels + i * bpp, px, bpp);
}
static void texture_dealloc(void *self, void *sel) {
    (void)sel;
    InaMTLTexture *t = self;
    for (unsigned long i = 0; i < INA_MAX_MIP_LEVELS; i++)
        free(t->levels[i]);
    release_obj(t->device);
    release_obj(t->label);
}
static void *tex_device(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->device;
}
static void *tex_label(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->label;
}
static void tex_set_label(void *self, void *sel, void *label) {
    (void)sel; set_label(&((InaMTLTexture *)self)->label, label);
}
static long tex_pixel_format(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->pixel_format;
}
static long tex_texture_type(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->texture_type;
}
static unsigned long tex_width(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->width;
}
static unsigned long tex_height(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->height;
}
static unsigned long tex_one(void *self, void *sel) {
    (void)self; (void)sel; return 1;
}
static unsigned long tex_mip_levels(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->mip_levels;
}
static long tex_usage(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->usage;
}
static long tex_storage(void *self, void *sel) {
    (void)sel; return ((InaMTLTexture *)self)->storage_mode;
}
/* Shared bounds check for getBytes/replaceRegion. */
static unsigned char *texture_region_ptr(InaMTLTexture *t, InaRegion region,
                                         unsigned long level,
                                         unsigned long bytes_per_row,
                                         unsigned long *row_bytes) {
    if (level >= t->mip_levels || !t->levels[level]) return NULL;
    unsigned long w = mip_dim(t->width, level);
    unsigned long h = mip_dim(t->height, level);
    if (region.origin.z != 0 || region.size.depth != 1 ||
        region.size.width == 0 || region.size.height == 0 ||
        region.origin.x > w || region.size.width > w - region.origin.x ||
        region.origin.y > h || region.size.height > h - region.origin.y)
        return NULL;
    *row_bytes = region.size.width * pixel_format_bpp(t->pixel_format);
    if (bytes_per_row < *row_bytes) return NULL;
    return t->levels[level] +
        (region.origin.y * w + region.origin.x) *
            pixel_format_bpp(t->pixel_format);
}
static void tex_get_bytes(void *self, void *sel, void *bytes,
                          unsigned long bytes_per_row, InaRegion region,
                          unsigned long level) {
    (void)sel;
    InaMTLTexture *t = self;
    unsigned long row_bytes = 0;
    unsigned char *src = bytes ? texture_region_ptr(
        t, region, level, bytes_per_row, &row_bytes) : NULL;
    if (!src) return;
    unsigned long src_stride =
        mip_dim(t->width, level) * pixel_format_bpp(t->pixel_format);
    for (unsigned long y = 0; y < region.size.height; y++)
        memcpy((unsigned char *)bytes + y * bytes_per_row,
               src + y * src_stride, row_bytes);
}
static void tex_replace_region(void *self, void *sel, InaRegion region,
                               unsigned long level, const void *bytes,
                               unsigned long bytes_per_row) {
    (void)sel;
    InaMTLTexture *t = self;
    unsigned long row_bytes = 0;
    unsigned char *dst = bytes ? texture_region_ptr(
        t, region, level, bytes_per_row, &row_bytes) : NULL;
    if (!dst) return;
    unsigned long dst_stride =
        mip_dim(t->width, level) * pixel_format_bpp(t->pixel_format);
    for (unsigned long y = 0; y < region.size.height; y++)
        memcpy(dst + y * dst_stride,
               (const unsigned char *)bytes + y * bytes_per_row, row_bytes);
}

/* ---------------- buffers ---------------- */
static void buffer_dealloc(void *self, void *sel) {
    (void)sel;
    InaMTLBuffer *b = self;
    free(b->bytes);
    release_obj(b->device);
    release_obj(b->label);
}
static void *buf_device(void *self, void *sel) {
    (void)sel; return ((InaMTLBuffer *)self)->device;
}
static void *buf_label(void *self, void *sel) {
    (void)sel; return ((InaMTLBuffer *)self)->label;
}
static void buf_set_label(void *self, void *sel, void *label) {
    (void)sel; set_label(&((InaMTLBuffer *)self)->label, label);
}
static unsigned long buf_length(void *self, void *sel) {
    (void)sel; return ((InaMTLBuffer *)self)->length;
}
static void *buf_contents(void *self, void *sel) {
    (void)sel; return ((InaMTLBuffer *)self)->bytes;
}

/* ---------------- device / queue ---------------- */
static InaMTLDevice *shared_device(void) {
    static InaMTLDevice *device;
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    /* pthread_once needs a plain function; do it with a static lock
       via __atomic instead to keep the singleton simple. */
    (void)once;
    InaMTLDevice *d = __atomic_load_n(&device, __ATOMIC_ACQUIRE);
    if (d) return d;
    d = ina_alloc_object(&ina_def_InaMTLDevice.cls);
    if (!d) return NULL;
    d->name = ina_nsstring_new("INA CPU Metal (clean-room, no GPU)", -1);
    InaMTLDevice *expected = NULL;
    if (!__atomic_compare_exchange_n(&device, &expected, d, 0,
                                     __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        release_obj(d->name);
        /* free the losing allocation without dealloc (name handled) */
        ina_set_refcount(d, 0);
        free(((char *)d) - 16);
        return expected;
    }
    return d;
}
void *MTLCreateSystemDefaultDevice(void) {
    return retain_obj(shared_device());
}
void *MTLCopyAllDevices(void) {
    void *device = shared_device();
    void *items[1] = { device };
    return ina_nsarray_new(items, device ? 1 : 0);
}
static void *dev_name(void *self, void *sel) {
    (void)sel; return ((InaMTLDevice *)self)->name;
}
static void *queue_new(void *device, unsigned long max_buffers) {
    InaMTLQueue *q = ina_alloc_object(&ina_def_InaMTLCommandQueue.cls);
    if (!q) return NULL;
    set_obj(&q->device, device);
    q->max_buffers = max_buffers;
    return q;
}
static void *dev_new_queue(void *self, void *sel) {
    (void)sel; return queue_new(self, 0);
}
static void *dev_new_queue_max(void *self, void *sel,
                               unsigned long max_count) {
    (void)sel; return queue_new(self, max_count);
}
static void *dev_new_texture(void *self, void *sel, void *descriptor) {
    (void)sel;
    if (!descriptor ||
        !ina_is_kind_of(descriptor, &ina_def_MTLTextureDescriptor.cls))
        return NULL;
    InaTextureDesc *desc = descriptor;
    unsigned long bpp = pixel_format_bpp(desc->pixel_format);
    if (!bpp || desc->texture_type != 2 /* MTLTextureType2D */ ||
        desc->width == 0 || desc->height == 0 || desc->depth != 1 ||
        desc->sample_count != 1 || desc->array_length != 1 ||
        desc->width > INA_MAX_TEXTURE_DIM ||
        desc->height > INA_MAX_TEXTURE_DIM)
        return NULL;
    unsigned long mip_levels = desc->mip_levels;
    if (mip_levels == 0) mip_levels = 1;
    if (mip_levels > INA_MAX_MIP_LEVELS) return NULL;
    unsigned long total = 0;
    for (unsigned long i = 0; i < mip_levels; i++) {
        total += mip_dim(desc->width, i) * mip_dim(desc->height, i) * bpp;
        if (total > INA_MAX_TEXTURE_BYTES) return NULL;
    }
    InaMTLTexture *t = ina_alloc_object(&ina_def_InaMTLTexture.cls);
    if (!t) return NULL;
    set_obj(&t->device, self);
    t->width = desc->width;
    t->height = desc->height;
    t->mip_levels = mip_levels;
    t->pixel_format = desc->pixel_format;
    t->texture_type = desc->texture_type;
    t->usage = desc->usage;
    t->storage_mode = desc->storage_mode;
    for (unsigned long i = 0; i < mip_levels; i++) {
        size_t bytes = (size_t)mip_dim(t->width, i) *
                       mip_dim(t->height, i) * bpp;
        t->levels[i] = calloc(1, bytes);
        if (!t->levels[i]) { release_obj(t); return NULL; }
    }
    return t;
}
static void *dev_new_buffer(void *self, void *sel, unsigned long length,
                            long options) {
    (void)sel;
    if (length == 0 || length > INA_MAX_BUFFER_BYTES) return NULL;
    InaMTLBuffer *b = ina_alloc_object(&ina_def_InaMTLBuffer.cls);
    if (!b) return NULL;
    set_obj(&b->device, self);
    b->length = length;
    b->options = options;
    b->bytes = calloc(1, length);
    if (!b->bytes) { release_obj(b); return NULL; }
    return b;
}
static int dev_supports_family(void *self, void *sel, long family) {
    (void)self; (void)sel; (void)family;
    return 0; /* no GPU family is claimed */
}
static int dev_supports_sample_count(void *self, void *sel,
                                     unsigned long sample_count) {
    (void)self; (void)sel;
    return sample_count == 1;
}
static unsigned long dev_max_buffer_length(void *self, void *sel) {
    (void)self; (void)sel;
    return INA_MAX_BUFFER_BYTES;
}
static void queue_dealloc(void *self, void *sel) {
    (void)sel;
    InaMTLQueue *q = self;
    release_obj(q->device);
    release_obj(q->label);
}
static void *queue_device(void *self, void *sel) {
    (void)sel; return ((InaMTLQueue *)self)->device;
}
static void *queue_label(void *self, void *sel) {
    (void)sel; return ((InaMTLQueue *)self)->label;
}
static void queue_set_label(void *self, void *sel, void *label) {
    (void)sel; set_label(&((InaMTLQueue *)self)->label, label);
}

/* ---------------- texture descriptor ---------------- */
static void texture_desc_defaults(InaTextureDesc *d) {
    d->width = d->height = d->depth = 1;
    d->mip_levels = 1;
    d->sample_count = 1;
    d->array_length = 1;
    d->pixel_format = INA_PF_INVALID;
    d->texture_type = 2; /* MTLTextureType2D */
    d->usage = 1;        /* MTLTextureUsageShaderRead */
    d->storage_mode = 0; /* MTLStorageModeShared */
}
static void *texdesc_init(void *self, void *sel) {
    (void)sel;
    texture_desc_defaults(self);
    return self;
}
static void *texdesc_class_2d(InaClass *cls, void *sel, long format,
                              unsigned long width, unsigned long height,
                              int mipmapped) {
    (void)sel;
    InaTextureDesc *d = ina_alloc_object(cls);
    if (!d) return NULL;
    texture_desc_defaults(d);
    d->pixel_format = format;
    d->width = width;
    d->height = height;
    if (mipmapped) {
        unsigned long levels = 1, dim = width > height ? width : height;
        while (dim > 1) { dim >>= 1; levels++; }
        d->mip_levels = levels;
    }
    return d;
}
#define TEXDESC_ULONG(getter, setter, field)                          \
    static unsigned long getter(void *self, void *sel) {              \
        (void)sel; return ((InaTextureDesc *)self)->field;            \
    }                                                                 \
    static void setter(void *self, void *sel, unsigned long v) {      \
        (void)sel; ((InaTextureDesc *)self)->field = v;               \
    }
#define TEXDESC_LONG(getter, setter, field)                           \
    static long getter(void *self, void *sel) {                       \
        (void)sel; return ((InaTextureDesc *)self)->field;            \
    }                                                                 \
    static void setter(void *self, void *sel, long v) {               \
        (void)sel; ((InaTextureDesc *)self)->field = v;               \
    }
TEXDESC_LONG(texdesc_pixel_format, texdesc_set_pixel_format, pixel_format)
TEXDESC_ULONG(texdesc_width, texdesc_set_width, width)
TEXDESC_ULONG(texdesc_height, texdesc_set_height, height)
TEXDESC_ULONG(texdesc_depth, texdesc_set_depth, depth)
TEXDESC_ULONG(texdesc_mip_levels, texdesc_set_mip_levels, mip_levels)
TEXDESC_ULONG(texdesc_sample_count, texdesc_set_sample_count, sample_count)
TEXDESC_ULONG(texdesc_array_length, texdesc_set_array_length, array_length)
TEXDESC_LONG(texdesc_texture_type, texdesc_set_texture_type, texture_type)
TEXDESC_LONG(texdesc_usage, texdesc_set_usage, usage)
TEXDESC_LONG(texdesc_storage, texdesc_set_storage, storage_mode)
#undef TEXDESC_ULONG
#undef TEXDESC_LONG

/* ---------------- render pass descriptors ---------------- */
static void attachment_defaults(InaAttachmentDesc *a) {
    a->level = a->slice = 0;
    a->load_action = INA_LOAD_DONTCARE;
    a->store_action = 0; /* MTLStoreActionDontCare */
    a->clear_color = (InaClearColor){0, 0, 0, 0};
    a->clear_depth = 1.0;
    a->clear_stencil = 0;
}
static void *attachment_init(void *self, void *sel) {
    (void)sel;
    InaAttachmentDesc *a = self;
    release_obj(a->texture);
    a->texture = NULL;
    attachment_defaults(a);
    return self;
}
static void attachment_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaAttachmentDesc *)self)->texture);
}
static void *attachment_texture(void *self, void *sel) {
    (void)sel; return ((InaAttachmentDesc *)self)->texture;
}
static void attachment_set_texture(void *self, void *sel, void *texture) {
    (void)sel;
    /* Only our CPU textures can be rendered into; a foreign object
       (e.g. a drawable texture from a layer we do not implement)
       becomes nil instead of being retained and silently skipped. */
    if (texture && !ina_is_kind_of(texture, &ina_def_InaMTLTexture.cls))
        texture = NULL;
    set_obj(&((InaAttachmentDesc *)self)->texture, texture);
}
#define ATTACH_ULONG(getter, setter, field)                           \
    static unsigned long getter(void *self, void *sel) {              \
        (void)sel; return ((InaAttachmentDesc *)self)->field;         \
    }                                                                 \
    static void setter(void *self, void *sel, unsigned long v) {      \
        (void)sel; ((InaAttachmentDesc *)self)->field = v;            \
    }
#define ATTACH_LONG(getter, setter, field)                            \
    static long getter(void *self, void *sel) {                       \
        (void)sel; return ((InaAttachmentDesc *)self)->field;         \
    }                                                                 \
    static void setter(void *self, void *sel, long v) {               \
        (void)sel; ((InaAttachmentDesc *)self)->field = v;            \
    }
ATTACH_ULONG(attachment_level, attachment_set_level, level)
ATTACH_ULONG(attachment_slice, attachment_set_slice, slice)
ATTACH_LONG(attachment_load, attachment_set_load, load_action)
ATTACH_LONG(attachment_store, attachment_set_store, store_action)
#undef ATTACH_ULONG
#undef ATTACH_LONG
static InaClearColor attachment_clear_color(void *self, void *sel) {
    (void)sel; return ((InaAttachmentDesc *)self)->clear_color;
}
static void attachment_set_clear_color(void *self, void *sel,
                                       InaClearColor color) {
    (void)sel; ((InaAttachmentDesc *)self)->clear_color = color;
}
static double attachment_clear_depth(void *self, void *sel) {
    (void)sel; return ((InaAttachmentDesc *)self)->clear_depth;
}
static void attachment_set_clear_depth(void *self, void *sel, double v) {
    (void)sel; ((InaAttachmentDesc *)self)->clear_depth = v;
}
static unsigned int attachment_clear_stencil(void *self, void *sel) {
    (void)sel; return ((InaAttachmentDesc *)self)->clear_stencil;
}
static void attachment_set_clear_stencil(void *self, void *sel,
                                         unsigned int v) {
    (void)sel; ((InaAttachmentDesc *)self)->clear_stencil = v;
}
static void *attachment_array_at(void *self, void *sel,
                                 unsigned long index) {
    (void)sel;
    if (index >= INA_MAX_COLOR_ATTACHMENTS) return NULL;
    InaAttachmentArray *array = self;
    if (!array->items[index]) {
        InaAttachmentDesc *a = ina_alloc_object(
            &ina_def_MTLRenderPassColorAttachmentDescriptor.cls);
        if (!a) return NULL;
        attachment_defaults(a);
        array->items[index] = a;
    }
    return array->items[index];
}
static void attachment_array_set(void *self, void *sel, void *descriptor,
                                 unsigned long index) {
    (void)sel;
    if (index >= INA_MAX_COLOR_ATTACHMENTS) return;
    if (descriptor &&
        !ina_is_kind_of(descriptor,
                        &ina_def_MTLRenderPassColorAttachmentDescriptor.cls))
        return;
    set_obj(&((InaAttachmentArray *)self)->items[index], descriptor);
}
static void attachment_array_dealloc(void *self, void *sel) {
    (void)sel;
    InaAttachmentArray *array = self;
    for (int i = 0; i < INA_MAX_COLOR_ATTACHMENTS; i++)
        release_obj(array->items[i]);
}
static void render_pass_clear(InaRenderPassDesc *d) {
    release_obj(d->color_array); d->color_array = NULL;
    release_obj(d->depth); d->depth = NULL;
    release_obj(d->stencil); d->stencil = NULL;
}
static void *render_pass_init(void *self, void *sel) {
    (void)sel;
    render_pass_clear(self);
    return self;
}
static void *render_pass_class_new(InaClass *cls, void *sel) {
    (void)sel;
    return ina_alloc_object(cls);
}
static void render_pass_dealloc(void *self, void *sel) {
    (void)sel;
    render_pass_clear(self);
}
static void *render_pass_color_attachments(void *self, void *sel) {
    (void)sel;
    InaRenderPassDesc *d = self;
    if (!d->color_array)
        d->color_array = ina_alloc_object(
            &ina_def_MTLRenderPassColorAttachmentDescriptorArray.cls);
    return d->color_array;
}
static void *render_pass_depth(void *self, void *sel) {
    (void)sel;
    InaRenderPassDesc *d = self;
    if (!d->depth) {
        d->depth = ina_alloc_object(
            &ina_def_MTLRenderPassDepthAttachmentDescriptor.cls);
        if (d->depth) attachment_defaults(d->depth);
    }
    return d->depth;
}
static void *render_pass_stencil(void *self, void *sel) {
    (void)sel;
    InaRenderPassDesc *d = self;
    if (!d->stencil) {
        d->stencil = ina_alloc_object(
            &ina_def_MTLRenderPassStencilAttachmentDescriptor.cls);
        if (d->stencil) attachment_defaults(d->stencil);
    }
    return d->stencil;
}

/* ---------------- render command encoder ---------------- */
static void encoder_dealloc(void *self, void *sel) {
    (void)sel;
    InaMTLEncoder *e = self;
    for (long i = 0; i < e->color_count; i++)
        release_obj(e->color[i].texture);
    release_obj(e->device);
    release_obj(e->label);
}
static void *encoder_device(void *self, void *sel) {
    (void)sel; return ((InaMTLEncoder *)self)->device;
}
static void *encoder_label(void *self, void *sel) {
    (void)sel; return ((InaMTLEncoder *)self)->label;
}
static void encoder_set_label(void *self, void *sel, void *label) {
    (void)sel; set_label(&((InaMTLEncoder *)self)->label, label);
}
static void encoder_end(void *self, void *sel) {
    (void)sel; ((InaMTLEncoder *)self)->ended = 1;
}

/* ---------------- command buffer ---------------- */
static void *command_buffer_new(void *queue) {
    InaMTLCommandBuffer *cb =
        ina_alloc_object(&ina_def_InaMTLCommandBuffer.cls);
    if (!cb) return NULL;
    set_obj(&cb->queue, queue);
    set_obj(&cb->device, ((InaMTLQueue *)queue)->device);
    cb->status = INA_CB_NOT_ENQUEUED;
    return cb;
}
static void *queue_command_buffer(void *self, void *sel) {
    (void)sel; return command_buffer_new(self);
}
static void command_buffer_dealloc(void *self, void *sel) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    for (long i = 0; i < cb->encoder_count; i++)
        release_obj(cb->encoders[i]);
    free(cb->encoders);
    handler_list_clear(&cb->scheduled_handlers, &cb->scheduled_count,
                       &cb->scheduled_cap);
    handler_list_clear(&cb->completed_handlers, &cb->completed_count,
                       &cb->completed_cap);
    release_obj(cb->queue);
    release_obj(cb->device);
    release_obj(cb->label);
    release_obj(cb->error);
}
static void *cb_device(void *self, void *sel) {
    (void)sel; return ((InaMTLCommandBuffer *)self)->device;
}
static void *cb_label(void *self, void *sel) {
    (void)sel; return ((InaMTLCommandBuffer *)self)->label;
}
static void cb_set_label(void *self, void *sel, void *label) {
    (void)sel; set_label(&((InaMTLCommandBuffer *)self)->label, label);
}
static long cb_status(void *self, void *sel) {
    (void)sel; return ((InaMTLCommandBuffer *)self)->status;
}
static void *cb_error(void *self, void *sel) {
    (void)sel; return ((InaMTLCommandBuffer *)self)->error;
}
/* Snapshot the descriptor's color attachments into a new encoder.
   Attachments without a texture record nothing. */
static void *cb_render_encoder(void *self, void *sel, void *descriptor) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    if (cb->committed) return NULL;
    if (!descriptor ||
        !ina_is_kind_of(descriptor, &ina_def_MTLRenderPassDescriptor.cls))
        return NULL;
    InaMTLEncoder *e =
        ina_alloc_object(&ina_def_InaMTLRenderCommandEncoder.cls);
    if (!e) return NULL;
    set_obj(&e->device, cb->device);
    e->command_buffer = cb;
    InaRenderPassDesc *desc = descriptor;
    InaAttachmentArray *array = desc->color_array;
    if (array) {
        for (int i = 0; i < INA_MAX_COLOR_ATTACHMENTS; i++) {
            InaAttachmentDesc *a = array->items[i];
            if (!a || !a->texture) continue;
            InaRecordedAttachment *rec = &e->color[e->color_count++];
            rec->texture = retain_obj(a->texture);
            rec->level = a->level;
            rec->load_action = a->load_action;
            rec->clear_color = a->clear_color;
        }
    }
    if (cb->encoder_count == cb->encoder_cap) {
        long grown_cap = cb->encoder_cap ? cb->encoder_cap * 2 : 4;
        void **grown = realloc(cb->encoders,
                               (size_t)grown_cap * sizeof(void *));
        if (!grown) { release_obj(e); return NULL; }
        cb->encoders = grown;
        cb->encoder_cap = grown_cap;
    }
    cb->encoders[cb->encoder_count++] = retain_obj(e);
    return e;
}
typedef void (*InaCommandBufferHandler)(void *, void *);
static void cb_invoke_handlers(void **handlers, long count, void *cb) {
    for (long i = 0; i < count; i++) {
        struct InaBlock *b = handlers[i];
        ((InaCommandBufferHandler)b->invoke)(b, cb);
    }
}
static void cb_add_scheduled(void *self, void *sel, void *handler) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    if (!handler) return;
    if (cb->committed) {
        void *copy = mm_block_copy(handler);
        if (copy) {
            cb_invoke_handlers(&copy, 1, cb);
            mm_block_release(copy);
        }
        return;
    }
    handler_list_add(&cb->scheduled_handlers, &cb->scheduled_count,
                     &cb->scheduled_cap, handler);
}
static void cb_add_completed(void *self, void *sel, void *handler) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    if (!handler) return;
    if (cb->status == INA_CB_COMPLETED || cb->status == INA_CB_ERROR) {
        void *copy = mm_block_copy(handler);
        if (copy) {
            cb_invoke_handlers(&copy, 1, cb);
            mm_block_release(copy);
        }
        return;
    }
    handler_list_add(&cb->completed_handlers, &cb->completed_count,
                     &cb->completed_cap, handler);
}
static void cb_enqueue(void *self, void *sel) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    if (!cb->committed && cb->status == INA_CB_NOT_ENQUEUED)
        cb->status = INA_CB_ENQUEUED;
}
/* Execute recorded passes on the CPU, synchronously. */
static void cb_commit(void *self, void *sel) {
    (void)sel;
    InaMTLCommandBuffer *cb = self;
    if (cb->committed) return;
    cb->committed = 1;
    cb->status = INA_CB_COMMITTED;
    cb_invoke_handlers(cb->scheduled_handlers, cb->scheduled_count, cb);
    handler_list_clear(&cb->scheduled_handlers, &cb->scheduled_count,
                       &cb->scheduled_cap);
    int unended = 0;
    for (long i = 0; i < cb->encoder_count; i++)
        if (!((InaMTLEncoder *)cb->encoders[i])->ended) unended = 1;
    if (unended) {
        cb->status = INA_CB_ERROR;
        void *error = make_error(
            "command buffer committed with an encoder that was not "
            "ended; nothing was rendered");
        set_obj(&cb->error, error);
        release_obj(error);
    } else {
        cb->status = INA_CB_SCHEDULED;
        for (long i = 0; i < cb->encoder_count; i++) {
            InaMTLEncoder *e = cb->encoders[i];
            for (long j = 0; j < e->color_count; j++) {
                InaRecordedAttachment *rec = &e->color[j];
                if (rec->load_action == INA_LOAD_CLEAR && rec->texture)
                    texture_clear(rec->texture, rec->level,
                                  rec->clear_color);
                /* Load/DontCare: CPU pixels stay as they are. */
            }
        }
        cb->status = INA_CB_COMPLETED;
    }
    cb_invoke_handlers(cb->completed_handlers, cb->completed_count, cb);
    handler_list_clear(&cb->completed_handlers, &cb->completed_count,
                       &cb->completed_cap);
}
static void cb_wait(void *self, void *sel) {
    (void)self; (void)sel;
    /* Execution is synchronous in -commit; nothing to wait for. */
}

/* ---------------- CoreMotion source (file/env, honest) -------------- */
static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
/* Parse "x,y,z" or "x y z" into three finite doubles. */
static int parse_vec3(const char *text, InaVec3 *out) {
    if (!text) return 0;
    double v[3];
    const char *p = text;
    for (int i = 0; i < 3; i++) {
        while (*p == ' ' || *p == '\t' || *p == ',') p++;
        char *end = NULL;
        v[i] = strtod(p, &end);
        if (end == p || !isfinite(v[i])) return 0;
        p = end;
    }
    out->x = v[0];
    out->y = v[1];
    out->z = v[2];
    return 1;
}
/* Read INA_MOTION_FILE; last accel/gyro line wins. Either output may
   be NULL. Returns 1 when the file was read at all. */
static int read_motion_file(InaVec3 *accel, int *have_accel,
                            InaVec3 *gyro, int *have_gyro) {
    if (have_accel) *have_accel = 0;
    if (have_gyro) *have_gyro = 0;
    const char *path = getenv("INA_MOTION_FILE");
    if (!path || !*path) return 0;
    FILE *file = fopen(path, "r");
    if (!file) return 0;
    char line[512];
    while (fgets(line, sizeof(line), file)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') p++;
        if (*p == '#' || *p == '\n' || *p == '\0') continue;
        int is_accel = !strncasecmp(p, "accel", 5);
        int is_gyro = !strncasecmp(p, "gyro", 4);
        if (!is_accel && !is_gyro) continue;
        const char *rest = p + (is_accel ? 5 : 4);
        /* Accept the long names too: accelerometer / gyroscope. */
        if (is_accel && !strncasecmp(rest, "erometer", 8)) rest += 8;
        if (is_gyro && !strncasecmp(rest, "scope", 5)) rest += 5;
        if (*rest != ' ' && *rest != '\t' && *rest != ':' &&
            *rest != '=')
            continue;
        InaVec3 value;
        if (!parse_vec3(rest + 1, &value)) continue;
        if (is_accel && accel) { *accel = value; *have_accel = 1; }
        if (is_gyro && gyro) { *gyro = value; *have_gyro = 1; }
    }
    fclose(file);
    return 1;
}
/* One fresh sample: file first, env fallback. 0 when no source. */
static int motion_sample(int is_gyro, InaVec3 *out) {
    InaVec3 accel = {0, 0, 0}, gyro = {0, 0, 0};
    int have_accel = 0, have_gyro = 0;
    read_motion_file(&accel, &have_accel, &gyro, &have_gyro);
    if (is_gyro && have_gyro) { *out = gyro; return 1; }
    if (!is_gyro && have_accel) { *out = accel; return 1; }
    return parse_vec3(getenv(is_gyro ? "INA_GYROSCOPE"
                                     : "INA_ACCELEROMETER"), out);
}
int ina_motion_source_available(void) {
    InaVec3 value;
    return motion_sample(0, &value) || motion_sample(1, &value);
}

/* ---------------- CoreMotion data objects ---------------- */
static void *cm_data_new(InaClass *cls, InaVec3 value) {
    InaCMData *data = ina_alloc_object(cls);
    if (!data) return NULL;
    data->timestamp = monotonic_seconds();
    data->value = value;
    return data;
}
static double cm_timestamp(void *self, void *sel) {
    (void)sel; return ((InaCMData *)self)->timestamp;
}
static InaVec3 cm_value(void *self, void *sel) {
    (void)sel; return ((InaCMData *)self)->value;
}

/* ---------------- CMMotionManager ---------------- */
static void *motion_init(void *self, void *sel) {
    (void)sel;
    InaMotionManager *m = self;
    /* init may run on a fresh (zeroed) allocation only; the mutex is
       initialized once here and destroyed in dealloc. */
    pthread_mutex_init(&m->mutex, NULL);
    m->accel_interval = 0;
    m->gyro_interval = 0;
    return self;
}
static int motion_available(void *self, void *sel, int is_gyro) {
    (void)self; (void)sel;
    InaVec3 value;
    return motion_sample(is_gyro, &value);
}
static int motion_accel_available(void *self, void *sel) {
    return motion_available(self, sel, 0);
}
static int motion_gyro_available(void *self, void *sel) {
    return motion_available(self, sel, 1);
}
static int motion_never_available(void *self, void *sel) {
    (void)self; (void)sel;
    return 0;
}
static int motion_accel_active(void *self, void *sel) {
    (void)sel;
    InaMotionManager *m = self;
    pthread_mutex_lock(&m->mutex);
    int active = m->accel_active;
    pthread_mutex_unlock(&m->mutex);
    return active;
}
static int motion_gyro_active(void *self, void *sel) {
    (void)sel;
    InaMotionManager *m = self;
    pthread_mutex_lock(&m->mutex);
    int active = m->gyro_active;
    pthread_mutex_unlock(&m->mutex);
    return active;
}
static double motion_accel_interval(void *self, void *sel) {
    (void)sel; return ((InaMotionManager *)self)->accel_interval;
}
static void motion_set_accel_interval(void *self, void *sel, double v) {
    (void)sel; ((InaMotionManager *)self)->accel_interval = v;
}
static double motion_gyro_interval(void *self, void *sel) {
    (void)sel; return ((InaMotionManager *)self)->gyro_interval;
}
static void motion_set_gyro_interval(void *self, void *sel, double v) {
    (void)sel; ((InaMotionManager *)self)->gyro_interval = v;
}
static double effective_interval(double interval) {
    if (!(interval > 0.0)) return 1.0 / 60.0;
    if (interval < 0.001) return 0.001;
    return interval > 10.0 ? 10.0 : interval;
}
typedef void (*InaMotionHandler)(void *, void *, void *);
struct InaSensorThread {
    InaMotionManager *manager; /* retained */
    int is_gyro;
};
static void *sensor_thread_main(void *arg) {
    struct InaSensorThread *thread = arg;
    InaMotionManager *m = thread->manager;
    int is_gyro = thread->is_gyro;
    free(thread);
    volatile int *stop = is_gyro ? &m->gyro_stop : &m->accel_stop;
    while (!*stop) {
        InaVec3 value;
        if (motion_sample(is_gyro, &value)) {
            pthread_mutex_lock(&m->mutex);
            void *handler = mm_block_copy(
                is_gyro ? m->gyro_handler : m->accel_handler);
            double interval = effective_interval(
                is_gyro ? m->gyro_interval : m->accel_interval);
            pthread_mutex_unlock(&m->mutex);
            if (handler) {
                void *data = cm_data_new(
                    is_gyro ? &ina_def_CMGyroData.cls
                            : &ina_def_CMAccelerometerData.cls, value);
                struct InaBlock *b = handler;
                ((InaMotionHandler)b->invoke)(b, data, NULL);
                release_obj(data);
                mm_block_release(handler);
            }
            /* Sleep in slices so stop stays responsive. */
            double remaining = interval;
            while (remaining > 0 && !*stop) {
                double slice = remaining > 0.005 ? 0.005 : remaining;
                struct timespec ts = {0, (long)(slice * 1e9)};
                nanosleep(&ts, NULL);
                remaining -= slice;
            }
        } else {
            /* Source vanished: deliver nothing, retry next tick. */
            struct timespec ts = {0, 50 * 1000 * 1000};
            nanosleep(&ts, NULL);
        }
    }
    release_obj(m);
    return NULL;
}
/* Stop one sensor. Caller must not hold m->mutex (joining waits for
   the handler, which may call back into the manager). */
static void motion_stop_sensor(InaMotionManager *m, int is_gyro) {
    pthread_mutex_lock(&m->mutex);
    if (is_gyro) {
        m->gyro_active = 0;
        m->gyro_stop = 1;
    } else {
        m->accel_active = 0;
        m->accel_stop = 1;
    }
    int running = is_gyro ? m->gyro_thread_running
                          : m->accel_thread_running;
    pthread_t thread = is_gyro ? m->gyro_thread : m->accel_thread;
    void *handler = is_gyro ? m->gyro_handler : m->accel_handler;
    if (is_gyro) { m->gyro_handler = NULL; m->gyro_queue = NULL; }
    else { m->accel_handler = NULL; m->accel_queue = NULL; }
    pthread_mutex_unlock(&m->mutex);
    if (running && !pthread_equal(pthread_self(), thread))
        pthread_join(thread, NULL);
    else if (running)
        pthread_detach(thread); /* handler stopped its own sensor */
    pthread_mutex_lock(&m->mutex);
    if (is_gyro) m->gyro_thread_running = 0;
    else m->accel_thread_running = 0;
    pthread_mutex_unlock(&m->mutex);
    mm_block_release(handler);
}
static void motion_start_sensor(InaMotionManager *m, int is_gyro,
                                void *queue, void *handler) {
    InaVec3 value;
    if (!motion_sample(is_gyro, &value))
        return; /* unavailable: stays inactive, handler never called */
    motion_stop_sensor(m, is_gyro);
    pthread_mutex_lock(&m->mutex);
    if (is_gyro) {
        m->gyro_active = 1;
        m->gyro_stop = 0;
        m->gyro_queue = queue;
        m->gyro_handler = handler ? mm_block_copy(handler) : NULL;
    } else {
        m->accel_active = 1;
        m->accel_stop = 0;
        m->accel_queue = queue;
        m->accel_handler = handler ? mm_block_copy(handler) : NULL;
    }
    int spawn = handler != NULL;
    pthread_mutex_unlock(&m->mutex);
    if (!spawn) return;
    struct InaSensorThread *thread = malloc(sizeof(*thread));
    if (!thread) { motion_stop_sensor(m, is_gyro); return; }
    thread->manager = retain_obj(m);
    thread->is_gyro = is_gyro;
    pthread_t id;
    if (pthread_create(&id, NULL, sensor_thread_main, thread) != 0) {
        release_obj(m);
        free(thread);
        motion_stop_sensor(m, is_gyro);
        return;
    }
    pthread_mutex_lock(&m->mutex);
    if (is_gyro) { m->gyro_thread = id; m->gyro_thread_running = 1; }
    else { m->accel_thread = id; m->accel_thread_running = 1; }
    pthread_mutex_unlock(&m->mutex);
}
static void motion_start_accel(void *self, void *sel) {
    (void)sel; motion_start_sensor(self, 0, NULL, NULL);
}
static void motion_start_gyro(void *self, void *sel) {
    (void)sel; motion_start_sensor(self, 1, NULL, NULL);
}
static void motion_start_accel_handler(void *self, void *sel, void *queue,
                                       void *handler) {
    (void)sel; motion_start_sensor(self, 0, queue, handler);
}
static void motion_start_gyro_handler(void *self, void *sel, void *queue,
                                      void *handler) {
    (void)sel; motion_start_sensor(self, 1, queue, handler);
}
static void motion_stop_accel(void *self, void *sel) {
    (void)sel; motion_stop_sensor(self, 0);
}
static void motion_stop_gyro(void *self, void *sel) {
    (void)sel; motion_stop_sensor(self, 1);
}
static void *motion_data(void *self, int is_gyro) {
    InaMotionManager *m = self;
    pthread_mutex_lock(&m->mutex);
    int active = is_gyro ? m->gyro_active : m->accel_active;
    pthread_mutex_unlock(&m->mutex);
    if (!active) return NULL;
    InaVec3 value;
    if (!motion_sample(is_gyro, &value)) return NULL;
    return cm_data_new(is_gyro ? &ina_def_CMGyroData.cls
                               : &ina_def_CMAccelerometerData.cls, value);
}
static void *motion_accel_data(void *self, void *sel) {
    (void)sel; return motion_data(self, 0);
}
static void *motion_gyro_data(void *self, void *sel) {
    (void)sel; return motion_data(self, 1);
}
static void motion_dealloc(void *self, void *sel) {
    (void)sel;
    InaMotionManager *m = self;
    motion_stop_sensor(m, 0);
    motion_stop_sensor(m, 1);
    pthread_mutex_destroy(&m->mutex);
}

/* ---------------- class definitions ---------------- */
static void device_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaMTLDevice *)self)->name);
}
static const InaHostMethod device_methods[] = {
    {"name", "@16@0:8", (void *)dev_name},
    {"newCommandQueue", "@16@0:8", (void *)dev_new_queue},
    {"newCommandQueueWithMaxCommandBufferCount:", "@24@0:8Q16",
     (void *)dev_new_queue_max},
    {"newTextureWithDescriptor:", "@24@0:8@16",
     (void *)dev_new_texture},
    {"newBufferWithLength:options:", "@32@0:8Q16q24",
     (void *)dev_new_buffer},
    {"supportsFamily:", "B24@0:8q16", (void *)dev_supports_family},
    {"supportsTextureSampleCount:", "B24@0:8Q16",
     (void *)dev_supports_sample_count},
    {"maxBufferLength", "Q16@0:8", (void *)dev_max_buffer_length},
    {"dealloc", "v16@0:8", (void *)device_dealloc},
};
InaHostClassDef ina_def_InaMTLDevice = {
    .methods = {sizeof(device_methods) / sizeof(device_methods[0]),
                device_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLDevice", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLDevice),
};
static const InaHostMethod queue_methods[] = {
    {"device", "@16@0:8", (void *)queue_device},
    {"label", "@16@0:8", (void *)queue_label},
    {"setLabel:", "v24@0:8@16", (void *)queue_set_label},
    {"commandBuffer", "@16@0:8", (void *)queue_command_buffer},
    {"commandBufferWithUnretainedReferences", "@16@0:8",
     (void *)queue_command_buffer},
    {"dealloc", "v16@0:8", (void *)queue_dealloc},
};
InaHostClassDef ina_def_InaMTLCommandQueue = {
    .methods = {sizeof(queue_methods) / sizeof(queue_methods[0]),
                queue_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLCommandQueue", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLQueue),
};
static const InaHostMethod texture_methods[] = {
    {"device", "@16@0:8", (void *)tex_device},
    {"label", "@16@0:8", (void *)tex_label},
    {"setLabel:", "v24@0:8@16", (void *)tex_set_label},
    {"pixelFormat", "q16@0:8", (void *)tex_pixel_format},
    {"textureType", "q16@0:8", (void *)tex_texture_type},
    {"width", "Q16@0:8", (void *)tex_width},
    {"height", "Q16@0:8", (void *)tex_height},
    {"depth", "Q16@0:8", (void *)tex_one},
    {"mipmapLevelCount", "Q16@0:8", (void *)tex_mip_levels},
    {"sampleCount", "Q16@0:8", (void *)tex_one},
    {"arrayLength", "Q16@0:8", (void *)tex_one},
    {"usage", "q16@0:8", (void *)tex_usage},
    {"storageMode", "q16@0:8", (void *)tex_storage},
    {"getBytes:bytesPerRow:fromRegion:mipmapLevel:",
     "v88@0:8^v16Q24{MTLRegion={MTLOrigin=QQQ}{MTLSize=QQQ}}32Q80",
     (void *)tex_get_bytes},
    {"replaceRegion:mipmapLevel:withBytes:bytesPerRow:",
     "v88@0:8{MTLRegion={MTLOrigin=QQQ}{MTLSize=QQQ}}16Q64^v72Q80",
     (void *)tex_replace_region},
    {"dealloc", "v16@0:8", (void *)texture_dealloc},
};
InaHostClassDef ina_def_InaMTLTexture = {
    .methods = {sizeof(texture_methods) / sizeof(texture_methods[0]),
                texture_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLTexture", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLTexture),
};
static const InaHostMethod buffer_methods[] = {
    {"device", "@16@0:8", (void *)buf_device},
    {"label", "@16@0:8", (void *)buf_label},
    {"setLabel:", "v24@0:8@16", (void *)buf_set_label},
    {"length", "Q16@0:8", (void *)buf_length},
    {"contents", "@16@0:8", (void *)buf_contents},
    {"dealloc", "v16@0:8", (void *)buffer_dealloc},
};
InaHostClassDef ina_def_InaMTLBuffer = {
    .methods = {sizeof(buffer_methods) / sizeof(buffer_methods[0]),
                buffer_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLBuffer", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLBuffer),
};
static const InaHostMethod encoder_methods[] = {
    {"device", "@16@0:8", (void *)encoder_device},
    {"label", "@16@0:8", (void *)encoder_label},
    {"setLabel:", "v24@0:8@16", (void *)encoder_set_label},
    {"endEncoding", "v16@0:8", (void *)encoder_end},
    {"dealloc", "v16@0:8", (void *)encoder_dealloc},
};
InaHostClassDef ina_def_InaMTLRenderCommandEncoder = {
    .methods = {sizeof(encoder_methods) / sizeof(encoder_methods[0]),
                encoder_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLRenderCommandEncoder", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLEncoder),
};
static const InaHostMethod command_buffer_methods[] = {
    {"device", "@16@0:8", (void *)cb_device},
    {"label", "@16@0:8", (void *)cb_label},
    {"setLabel:", "v24@0:8@16", (void *)cb_set_label},
    {"status", "q16@0:8", (void *)cb_status},
    {"error", "@16@0:8", (void *)cb_error},
    {"renderCommandEncoderWithDescriptor:", "@24@0:8@16",
     (void *)cb_render_encoder},
    {"addScheduledHandler:", "v24@0:8@?16", (void *)cb_add_scheduled},
    {"addCompletedHandler:", "v24@0:8@?16", (void *)cb_add_completed},
    {"enqueue", "v16@0:8", (void *)cb_enqueue},
    {"commit", "v16@0:8", (void *)cb_commit},
    {"waitUntilScheduled", "v16@0:8", (void *)cb_wait},
    {"waitUntilCompleted", "v16@0:8", (void *)cb_wait},
    {"dealloc", "v16@0:8", (void *)command_buffer_dealloc},
};
InaHostClassDef ina_def_InaMTLCommandBuffer = {
    .methods = {sizeof(command_buffer_methods) /
                sizeof(command_buffer_methods[0]), command_buffer_methods},
    .class_methods = {0, NULL},
    .name = "InaMTLCommandBuffer", .super_name = "NSObject",
    .instance_size = sizeof(InaMTLCommandBuffer),
};

static const InaHostMethod texture_desc_methods[] = {
    {"init", "@16@0:8", (void *)texdesc_init},
    {"pixelFormat", "q16@0:8", (void *)texdesc_pixel_format},
    {"setPixelFormat:", "v24@0:8q16", (void *)texdesc_set_pixel_format},
    {"width", "Q16@0:8", (void *)texdesc_width},
    {"setWidth:", "v24@0:8Q16", (void *)texdesc_set_width},
    {"height", "Q16@0:8", (void *)texdesc_height},
    {"setHeight:", "v24@0:8Q16", (void *)texdesc_set_height},
    {"depth", "Q16@0:8", (void *)texdesc_depth},
    {"setDepth:", "v24@0:8Q16", (void *)texdesc_set_depth},
    {"mipmapLevelCount", "Q16@0:8", (void *)texdesc_mip_levels},
    {"setMipmapLevelCount:", "v24@0:8Q16",
     (void *)texdesc_set_mip_levels},
    {"sampleCount", "Q16@0:8", (void *)texdesc_sample_count},
    {"setSampleCount:", "v24@0:8Q16", (void *)texdesc_set_sample_count},
    {"arrayLength", "Q16@0:8", (void *)texdesc_array_length},
    {"setArrayLength:", "v24@0:8Q16", (void *)texdesc_set_array_length},
    {"textureType", "q16@0:8", (void *)texdesc_texture_type},
    {"setTextureType:", "v24@0:8q16", (void *)texdesc_set_texture_type},
    {"usage", "q16@0:8", (void *)texdesc_usage},
    {"setUsage:", "v24@0:8q16", (void *)texdesc_set_usage},
    {"storageMode", "q16@0:8", (void *)texdesc_storage},
    {"setStorageMode:", "v24@0:8q16", (void *)texdesc_set_storage},
};
static const InaHostMethod texture_desc_class_methods[] = {
    {"texture2DDescriptorWithPixelFormat:width:height:mipmapped:",
     "@48@0:8q16Q24Q32B40", (void *)texdesc_class_2d},
};
InaHostClassDef ina_def_MTLTextureDescriptor = {
    .methods = {sizeof(texture_desc_methods) /
                sizeof(texture_desc_methods[0]), texture_desc_methods},
    .class_methods = {sizeof(texture_desc_class_methods) /
                      sizeof(texture_desc_class_methods[0]),
                      texture_desc_class_methods},
    .name = "MTLTextureDescriptor", .super_name = "NSObject",
    .instance_size = sizeof(InaTextureDesc),
};

static const InaHostMethod attachment_methods[] = {
    {"init", "@16@0:8", (void *)attachment_init},
    {"texture", "@16@0:8", (void *)attachment_texture},
    {"setTexture:", "v24@0:8@16", (void *)attachment_set_texture},
    {"level", "Q16@0:8", (void *)attachment_level},
    {"setLevel:", "v24@0:8Q16", (void *)attachment_set_level},
    {"slice", "Q16@0:8", (void *)attachment_slice},
    {"setSlice:", "v24@0:8Q16", (void *)attachment_set_slice},
    {"loadAction", "q16@0:8", (void *)attachment_load},
    {"setLoadAction:", "v24@0:8q16", (void *)attachment_set_load},
    {"storeAction", "q16@0:8", (void *)attachment_store},
    {"setStoreAction:", "v24@0:8q16", (void *)attachment_set_store},
    {"dealloc", "v16@0:8", (void *)attachment_dealloc},
};
InaHostClassDef ina_def_MTLRenderPassAttachmentDescriptor = {
    .methods = {sizeof(attachment_methods) /
                sizeof(attachment_methods[0]), attachment_methods},
    .class_methods = {0, NULL},
    .name = "MTLRenderPassAttachmentDescriptor",
    .super_name = "NSObject",
    .instance_size = sizeof(InaAttachmentDesc),
};
static const InaHostMethod color_attachment_methods[] = {
    {"clearColor", "{MTLClearColor=dddd}16@0:8",
     (void *)attachment_clear_color},
    {"setClearColor:", "v48@0:8{MTLClearColor=dddd}16",
     (void *)attachment_set_clear_color},
};
InaHostClassDef ina_def_MTLRenderPassColorAttachmentDescriptor = {
    .methods = {sizeof(color_attachment_methods) /
                sizeof(color_attachment_methods[0]),
                color_attachment_methods},
    .class_methods = {0, NULL},
    .name = "MTLRenderPassColorAttachmentDescriptor",
    .super_name = "MTLRenderPassAttachmentDescriptor",
    .instance_size = sizeof(InaAttachmentDesc),
};
static const InaHostMethod depth_attachment_methods[] = {
    {"clearDepth", "d16@0:8", (void *)attachment_clear_depth},
    {"setClearDepth:", "v24@0:8d16",
     (void *)attachment_set_clear_depth},
};
InaHostClassDef ina_def_MTLRenderPassDepthAttachmentDescriptor = {
    .methods = {sizeof(depth_attachment_methods) /
                sizeof(depth_attachment_methods[0]),
                depth_attachment_methods},
    .class_methods = {0, NULL},
    .name = "MTLRenderPassDepthAttachmentDescriptor",
    .super_name = "MTLRenderPassAttachmentDescriptor",
    .instance_size = sizeof(InaAttachmentDesc),
};
static const InaHostMethod stencil_attachment_methods[] = {
    {"clearStencil", "I16@0:8", (void *)attachment_clear_stencil},
    {"setClearStencil:", "v20@0:8I16",
     (void *)attachment_set_clear_stencil},
};
InaHostClassDef ina_def_MTLRenderPassStencilAttachmentDescriptor = {
    .methods = {sizeof(stencil_attachment_methods) /
                sizeof(stencil_attachment_methods[0]),
                stencil_attachment_methods},
    .class_methods = {0, NULL},
    .name = "MTLRenderPassStencilAttachmentDescriptor",
    .super_name = "MTLRenderPassAttachmentDescriptor",
    .instance_size = sizeof(InaAttachmentDesc),
};
static const InaHostMethod attachment_array_methods[] = {
    {"objectAtIndexedSubscript:", "@24@0:8Q16",
     (void *)attachment_array_at},
    {"setObject:atIndexedSubscript:", "v32@0:8@16Q24",
     (void *)attachment_array_set},
    {"dealloc", "v16@0:8", (void *)attachment_array_dealloc},
};
InaHostClassDef ina_def_MTLRenderPassColorAttachmentDescriptorArray = {
    .methods = {sizeof(attachment_array_methods) /
                sizeof(attachment_array_methods[0]),
                attachment_array_methods},
    .class_methods = {0, NULL},
    .name = "MTLRenderPassColorAttachmentDescriptorArray",
    .super_name = "NSObject",
    .instance_size = sizeof(InaAttachmentArray),
};
static const InaHostMethod render_pass_methods[] = {
    {"init", "@16@0:8", (void *)render_pass_init},
    {"colorAttachments", "@16@0:8",
     (void *)render_pass_color_attachments},
    {"depthAttachment", "@16@0:8", (void *)render_pass_depth},
    {"stencilAttachment", "@16@0:8", (void *)render_pass_stencil},
    {"dealloc", "v16@0:8", (void *)render_pass_dealloc},
};
static const InaHostMethod render_pass_class_methods[] = {
    {"renderPassDescriptor", "@16@0:8", (void *)render_pass_class_new},
};
InaHostClassDef ina_def_MTLRenderPassDescriptor = {
    .methods = {sizeof(render_pass_methods) /
                sizeof(render_pass_methods[0]), render_pass_methods},
    .class_methods = {sizeof(render_pass_class_methods) /
                      sizeof(render_pass_class_methods[0]),
                      render_pass_class_methods},
    .name = "MTLRenderPassDescriptor", .super_name = "NSObject",
    .instance_size = sizeof(InaRenderPassDesc),
};

static const InaHostMethod cm_log_item_methods[] = {
    {"timestamp", "d16@0:8", (void *)cm_timestamp},
};
InaHostClassDef ina_def_CMLogItem = {
    .methods = {sizeof(cm_log_item_methods) /
                sizeof(cm_log_item_methods[0]), cm_log_item_methods},
    .class_methods = {0, NULL},
    .name = "CMLogItem", .super_name = "NSObject",
    .instance_size = sizeof(InaCMData),
};
static const InaHostMethod cm_accel_data_methods[] = {
    {"acceleration", "{CMAcceleration=ddd}16@0:8", (void *)cm_value},
};
InaHostClassDef ina_def_CMAccelerometerData = {
    .methods = {sizeof(cm_accel_data_methods) /
                sizeof(cm_accel_data_methods[0]), cm_accel_data_methods},
    .class_methods = {0, NULL},
    .name = "CMAccelerometerData", .super_name = "CMLogItem",
    .instance_size = sizeof(InaCMData),
};
static const InaHostMethod cm_gyro_data_methods[] = {
    {"rotationRate", "{CMRotationRate=ddd}16@0:8", (void *)cm_value},
};
InaHostClassDef ina_def_CMGyroData = {
    .methods = {sizeof(cm_gyro_data_methods) /
                sizeof(cm_gyro_data_methods[0]), cm_gyro_data_methods},
    .class_methods = {0, NULL},
    .name = "CMGyroData", .super_name = "CMLogItem",
    .instance_size = sizeof(InaCMData),
};
static const InaHostMethod motion_manager_methods[] = {
    {"init", "@16@0:8", (void *)motion_init},
    {"isAccelerometerAvailable", "B16@0:8",
     (void *)motion_accel_available},
    {"isGyroAvailable", "B16@0:8", (void *)motion_gyro_available},
    {"isMagnetometerAvailable", "B16@0:8",
     (void *)motion_never_available},
    {"isDeviceMotionAvailable", "B16@0:8",
     (void *)motion_never_available},
    {"isAccelerometerActive", "B16@0:8", (void *)motion_accel_active},
    {"isGyroActive", "B16@0:8", (void *)motion_gyro_active},
    {"accelerometerUpdateInterval", "d16@0:8",
     (void *)motion_accel_interval},
    {"setAccelerometerUpdateInterval:", "v24@0:8d16",
     (void *)motion_set_accel_interval},
    {"gyroUpdateInterval", "d16@0:8", (void *)motion_gyro_interval},
    {"setGyroUpdateInterval:", "v24@0:8d16",
     (void *)motion_set_gyro_interval},
    {"startAccelerometerUpdates", "v16@0:8",
     (void *)motion_start_accel},
    {"startGyroUpdates", "v16@0:8", (void *)motion_start_gyro},
    {"startAccelerometerUpdatesToQueue:withHandler:",
     "v32@0:8@16@?24", (void *)motion_start_accel_handler},
    {"startGyroUpdatesToQueue:withHandler:", "v32@0:8@16@?24",
     (void *)motion_start_gyro_handler},
    {"stopAccelerometerUpdates", "v16@0:8", (void *)motion_stop_accel},
    {"stopGyroUpdates", "v16@0:8", (void *)motion_stop_gyro},
    {"accelerometerData", "@16@0:8", (void *)motion_accel_data},
    {"gyroData", "@16@0:8", (void *)motion_gyro_data},
    {"dealloc", "v16@0:8", (void *)motion_dealloc},
};
InaHostClassDef ina_def_CMMotionManager = {
    .methods = {sizeof(motion_manager_methods) /
                sizeof(motion_manager_methods[0]), motion_manager_methods},
    .class_methods = {0, NULL},
    .name = "CMMotionManager", .super_name = "NSObject",
    .instance_size = sizeof(InaMotionManager),
};

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_metal_motion(void) {
    ina_register_host_class(&ina_def_InaMTLDevice);
    ina_register_host_class(&ina_def_InaMTLCommandQueue);
    ina_register_host_class(&ina_def_InaMTLCommandBuffer);
    ina_register_host_class(&ina_def_InaMTLRenderCommandEncoder);
    ina_register_host_class(&ina_def_InaMTLTexture);
    ina_register_host_class(&ina_def_InaMTLBuffer);
    ina_register_host_class(&ina_def_MTLTextureDescriptor);
    ina_register_host_class(&ina_def_MTLRenderPassAttachmentDescriptor);
    ina_register_host_class(
        &ina_def_MTLRenderPassColorAttachmentDescriptor);
    ina_register_host_class(
        &ina_def_MTLRenderPassDepthAttachmentDescriptor);
    ina_register_host_class(
        &ina_def_MTLRenderPassStencilAttachmentDescriptor);
    ina_register_host_class(
        &ina_def_MTLRenderPassColorAttachmentDescriptorArray);
    ina_register_host_class(&ina_def_MTLRenderPassDescriptor);
    ina_register_host_class(&ina_def_CMLogItem);
    ina_register_host_class(&ina_def_CMAccelerometerData);
    ina_register_host_class(&ina_def_CMGyroData);
    ina_register_host_class(&ina_def_CMMotionManager);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_metal_motion_symbols[] = {
    CLS_SYM(InaMTLDevice), CLS_SYM(InaMTLCommandQueue),
    CLS_SYM(InaMTLCommandBuffer), CLS_SYM(InaMTLRenderCommandEncoder),
    CLS_SYM(InaMTLTexture), CLS_SYM(InaMTLBuffer),
    CLS_SYM(MTLTextureDescriptor),
    CLS_SYM(MTLRenderPassAttachmentDescriptor),
    CLS_SYM(MTLRenderPassColorAttachmentDescriptor),
    CLS_SYM(MTLRenderPassDepthAttachmentDescriptor),
    CLS_SYM(MTLRenderPassStencilAttachmentDescriptor),
    CLS_SYM(MTLRenderPassColorAttachmentDescriptorArray),
    CLS_SYM(MTLRenderPassDescriptor),
    CLS_SYM(CMLogItem), CLS_SYM(CMAccelerometerData),
    CLS_SYM(CMGyroData), CLS_SYM(CMMotionManager),
    {"_MTLCreateSystemDefaultDevice",
     (void *)MTLCreateSystemDefaultDevice},
    {"_MTLCopyAllDevices", (void *)MTLCopyAllDevices},
    {"_ina_motion_source_available",
     (void *)ina_motion_source_available},
    {NULL, NULL},
};
const int ina_metal_motion_symbol_count =
    (int)(sizeof(ina_metal_motion_symbols) /
          sizeof(ina_metal_motion_symbols[0])) - 1;
