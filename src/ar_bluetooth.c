/* Clean-room ARKit + CoreBluetooth subsets:
   ARConfiguration / ARWorldTrackingConfiguration / ARSession /
   ARFrame / ARCamera / ARAnchor, and CBCentralManager /
   CBPeripheral / CBUUID. Written from the public API surface;
   behaviour is ours. No Apple code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - There is no camera and no tracking. ARSession run/pause is local
 *   in-process bookkeeping: runWithConfiguration: records the
 *   session as running, pause records it as paused, and nothing
 *   else happens. While running, currentFrame synthesizes a
 *   placeholder frame per call whose camera transform is the
 *   identity matrix, whose euler angles are zero, and whose
 *   tracking state is limited/initializing forever. There is no
 *   captured image, depth, mesh, plane detection, light estimate or
 *   relocalization, and session:didUpdateFrame: is never sent.
 *   Anchors are real local bookkeeping: added anchors are stored,
 *   reported in frame.anchors, and the delegate gets the anchor
 *   add/remove callbacks synchronously. +isSupported returns YES so
 *   app logic that branches on it keeps flowing;
 *   ina_ar_tracking_supported() is the honest probe (always 0).
 * - There is no Bluetooth radio. CBCentralManager reports
 *   CBManagerStatePoweredOn and allowedAlways authorization as
 *   local bookkeeping only (same convention as notification
 *   authorization in src/notify_bg.c) so app logic that waits for
 *   poweredOn proceeds; ina_cb_radio_supported() always returns 0.
 *   Scanning is recorded (isScanning, requested service UUIDs and
 *   options) but nothing is ever discovered, so
 *   centralManager:didDiscoverPeripheral:... is never called.
 *   Connecting is recorded but never completes or fails: every
 *   CBPeripheral stays disconnected, with no name and no services,
 *   and the connect/disconnect delegate callbacks never fire.
 *   Retrieve calls return empty arrays. The one callback that does
 *   fire is centralManagerDidUpdateState:, synchronously when the
 *   delegate is set, because that is the gate apps wait on.
 * - NSUUID does not exist in this runtime yet, so ARAnchor and
 *   CBPeripheral identifiers are unique NSStrings
 *   ("ina-anchor-<n>" / "ina-peripheral-<n>"), not NSUUIDs.
 * - Dispatch queues are opaque stored values; all callbacks run
 *   synchronously on the calling thread. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSArray;
extern InaHostClassDef ina_def_ARConfiguration,
    ina_def_ARWorldTrackingConfiguration, ina_def_ARSession,
    ina_def_ARFrame, ina_def_ARCamera, ina_def_ARAnchor,
    ina_def_CBCentralManager, ina_def_CBPeripheral, ina_def_CBUUID;

/* Public enum values (see guest/ina_ar_bluetooth.h). */
enum { RUN_REMOVE_ANCHORS = 1 << 1 };
enum { TRACKING_LIMITED = 1, TRACKING_REASON_INITIALIZING = 1 };
enum { CB_STATE_POWERED_ON = 5, CB_AUTH_ALLOWED_ALWAYS = 3 };
enum { CB_PERIPHERAL_DISCONNECTED = 0 };

/* simd value types, layout-identical to guest/ina_ar_bluetooth.h:
   column-major float4x4 (columns[3] is translation), float3 in a
   16-byte slot. On arm64 these return in q registers as an HFA,
   matching the guest ABI. */
/* vector_size, not ext_vector_type: the host build is cc/gcc, which
   ignores ext_vector_type; the layout (16-byte float4) is the same. */
typedef float InaFloat4 __attribute__((vector_size(16)));
typedef struct { InaFloat4 columns[4]; } InaFloat4x4;
typedef struct {
    float x, y, z;
    float pad;
} __attribute__((aligned(16))) InaFloat3;

static InaFloat4x4 identity_transform(void) {
    InaFloat4x4 m;
    m.columns[0] = (InaFloat4){1.0f, 0.0f, 0.0f, 0.0f};
    m.columns[1] = (InaFloat4){0.0f, 1.0f, 0.0f, 0.0f};
    m.columns[2] = (InaFloat4){0.0f, 0.0f, 1.0f, 0.0f};
    m.columns[3] = (InaFloat4){0.0f, 0.0f, 0.0f, 1.0f};
    return m;
}
static double monotonic_now(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* ---------------- object layouts ---------------- */
typedef struct {
    void *isa;
    long world_alignment;
    int provides_audio_data;
    int light_estimation_enabled;
    unsigned long plane_detection;    /* world-tracking only */
    long environment_texturing;       /* world-tracking only */
    int auto_focus_enabled;           /* world-tracking only */
} InaARConfiguration;

typedef struct {
    void *isa;
    void *identifier;   /* NSString, unique, never NULL after init */
    void *name;         /* NSString or NULL */
    InaFloat4x4 transform;
} InaARAnchor;

typedef struct {
    void *isa;
    double timestamp;
    void *camera;       /* ARCamera, retained */
    void *anchors;      /* NSArray snapshot, retained */
    void *session;      /* ARSession, assign (frame is transient) */
} InaARFrame;

typedef struct {
    void *isa;
    void *delegate;       /* stored, not retained */
    void *delegate_queue; /* opaque, retained, never used */
    void *configuration;  /* retained, NULL before first run */
    void **anchors;       /* ARAnchor, retained */
    long anchor_count, anchor_cap;
    int running;
} InaARSession;

typedef struct {
    void *isa;
    void *uuid_string;  /* NSString, uppercased, never NULL */
} InaCBUUID;

typedef struct {
    void *isa;
    void *identifier;        /* NSString, unique, never NULL */
    void *delegate;          /* stored, not retained, never called */
    void *services;          /* NSArray, always empty, retained */
    void *discover_request;  /* last discoverServices: arg, retained */
    long discover_count;     /* recorded discovery/read calls */
} InaCBPeripheral;

typedef struct {
    void *isa;
    void *delegate;      /* stored, not retained */
    void *queue;         /* opaque, retained, never used */
    void *options;       /* NSDictionary or NULL, retained */
    void *scan_services; /* NSArray or NULL (= all), retained */
    void *scan_options;  /* NSDictionary or NULL, retained */
    int scanning;
} InaCBCentral;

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
static struct InaConstString const_cb_show_power_alert = {
    &ina_def_NSString.cls, 1, "kCBInitOptionShowPowerAlert", 27, 0 };
static struct InaConstString const_cb_restore_identifier = {
    &ina_def_NSString.cls, 1, "kCBInitOptionRestoreIdentifier", 30, 0 };
static struct InaConstString const_cb_scan_allow_duplicates = {
    &ina_def_NSString.cls, 1, "kCBScanOptionAllowDuplicates", 28, 0 };
static struct InaConstString const_cb_scan_solicited = {
    &ina_def_NSString.cls, 1,
    "kCBScanOptionSolicitedServiceUUIDs", 34, 0 };
void *CBCentralManagerOptionShowPowerAlertKey =
    &const_cb_show_power_alert;
void *CBCentralManagerOptionRestoreIdentifierKey =
    &const_cb_restore_identifier;
void *CBCentralManagerScanOptionAllowDuplicatesKey =
    &const_cb_scan_allow_duplicates;
void *CBCentralManagerScanOptionSolicitedServiceUUIDsKey =
    &const_cb_scan_solicited;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_cb_show_power_alert ||
        obj == &const_cb_restore_identifier ||
        obj == &const_cb_scan_allow_duplicates ||
        obj == &const_cb_scan_solicited)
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
/* Unique local identifier string; NSUUID does not exist yet. */
static long next_identifier_number;
static void *new_identifier(const char *prefix) {
    long n = __sync_add_and_fetch(&next_identifier_number, 1);
    char buf[64];
    snprintf(buf, sizeof(buf), "%s-%ld", prefix, n);
    return new_str(buf);
}

/* Optional delegate callbacks: absent method means no call. Callers
   must not hold a lock; the delegate may re-enter this file. */
static void delegate_call1(void *delegate, const char *sel, void *a) {
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate, sel);
    if (!imp) return;
    void (*fn)(void *, void *, void *);
    *(void **)&fn = (void *)imp;
    fn(delegate, (void *)sel, a);
}
static void delegate_call2(void *delegate, const char *sel, void *a,
                           void *b) {
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate, sel);
    if (!imp) return;
    void (*fn)(void *, void *, void *, void *);
    *(void **)&fn = (void *)imp;
    fn(delegate, (void *)sel, a, b);
}

/* ---------------- ARConfiguration ---------------- */
static void *config_init(void *self, void *sel) {
    (void)sel;
    InaARConfiguration *c = self;
    c->world_alignment = 0; /* gravity */
    c->provides_audio_data = 0;
    c->light_estimation_enabled = 1;
    c->plane_detection = 0; /* none */
    c->environment_texturing = 0; /* none */
    c->auto_focus_enabled = 1;
    return self;
}
static int config_is_supported(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return 1; /* local bookkeeping only; see ina_ar_tracking_supported */
}
static long config_world_alignment(void *self, void *sel) {
    (void)sel; return ((InaARConfiguration *)self)->world_alignment;
}
static void config_set_world_alignment(void *self, void *sel, long v) {
    (void)sel; ((InaARConfiguration *)self)->world_alignment = v;
}
static int config_provides_audio(void *self, void *sel) {
    (void)sel; return ((InaARConfiguration *)self)->provides_audio_data;
}
static void config_set_provides_audio(void *self, void *sel, int v) {
    (void)sel; ((InaARConfiguration *)self)->provides_audio_data = v;
}
static int config_light_estimation(void *self, void *sel) {
    (void)sel;
    return ((InaARConfiguration *)self)->light_estimation_enabled;
}
static void config_set_light_estimation(void *self, void *sel, int v) {
    (void)sel;
    ((InaARConfiguration *)self)->light_estimation_enabled = v;
}
static unsigned long world_plane_detection(void *self, void *sel) {
    (void)sel; return ((InaARConfiguration *)self)->plane_detection;
}
static void world_set_plane_detection(void *self, void *sel,
                                      unsigned long v) {
    (void)sel; ((InaARConfiguration *)self)->plane_detection = v;
}
static long world_environment_texturing(void *self, void *sel) {
    (void)sel; return ((InaARConfiguration *)self)->environment_texturing;
}
static void world_set_environment_texturing(void *self, void *sel,
                                            long v) {
    (void)sel; ((InaARConfiguration *)self)->environment_texturing = v;
}
static int world_auto_focus(void *self, void *sel) {
    (void)sel; return ((InaARConfiguration *)self)->auto_focus_enabled;
}
static void world_set_auto_focus(void *self, void *sel, int v) {
    (void)sel; ((InaARConfiguration *)self)->auto_focus_enabled = v;
}
static int world_supports_frame_semantics(InaClass *cls, void *sel,
                                          unsigned long semantics) {
    (void)cls; (void)sel; (void)semantics;
    return 0; /* no frame semantics exist in this subset */
}

/* ---------------- ARAnchor ---------------- */
static void anchor_clear(InaARAnchor *a) {
    release_obj(a->identifier); a->identifier = NULL;
    release_obj(a->name); a->name = NULL;
    a->transform = identity_transform();
}
static void *anchor_init(void *self, void *sel) {
    (void)sel;
    InaARAnchor *a = self;
    anchor_clear(a);
    a->identifier = new_identifier("ina-anchor");
    return self;
}
static void *anchor_init_transform(void *self, void *sel,
                                   InaFloat4x4 transform) {
    anchor_init(self, sel);
    ((InaARAnchor *)self)->transform = transform;
    return self;
}
static void *anchor_init_name_transform(void *self, void *sel, void *name,
                                        InaFloat4x4 transform) {
    anchor_init_transform(self, sel, transform);
    if (is_string_obj(name))
        ((InaARAnchor *)self)->name = copy_str_obj(name);
    return self;
}
static void *anchor_identifier(void *self, void *sel) {
    (void)sel; return ((InaARAnchor *)self)->identifier;
}
static void *anchor_name(void *self, void *sel) {
    (void)sel; return ((InaARAnchor *)self)->name;
}
static InaFloat4x4 anchor_transform(void *self, void *sel) {
    (void)sel; return ((InaARAnchor *)self)->transform;
}
static void anchor_dealloc(void *self, void *sel) {
    (void)sel;
    anchor_clear(self);
}

/* ---------------- ARCamera ---------------- */
/* Stateless placeholder: every answer is a constant, so alloc/init
   needs no setup and there is nothing to release. */
static InaFloat4x4 camera_transform(void *self, void *sel) {
    (void)self; (void)sel;
    return identity_transform(); /* no camera pose is ever measured */
}
static InaFloat3 camera_euler_angles(void *self, void *sel) {
    (void)self; (void)sel;
    InaFloat3 zero = {0.0f, 0.0f, 0.0f, 0.0f};
    return zero;
}
static long camera_tracking_state(void *self, void *sel) {
    (void)self; (void)sel;
    return TRACKING_LIMITED; /* honest: tracking never starts */
}
static long camera_tracking_reason(void *self, void *sel) {
    (void)self; (void)sel;
    return TRACKING_REASON_INITIALIZING;
}

/* ---------------- ARFrame ---------------- */
static void frame_clear(InaARFrame *f) {
    release_obj(f->camera); f->camera = NULL;
    release_obj(f->anchors); f->anchors = NULL;
    f->session = NULL;
    f->timestamp = 0.0;
}
static void *frame_init(void *self, void *sel) {
    (void)sel;
    InaARFrame *f = self;
    frame_clear(f);
    f->timestamp = monotonic_now();
    f->camera = ina_alloc_object(&ina_def_ARCamera.cls);
    f->anchors = ina_nsarray_new(NULL, 0);
    return self;
}
static double frame_timestamp(void *self, void *sel) {
    (void)sel; return ((InaARFrame *)self)->timestamp;
}
static void *frame_camera(void *self, void *sel) {
    (void)sel; return ((InaARFrame *)self)->camera;
}
static void *frame_anchors(void *self, void *sel) {
    (void)sel; return ((InaARFrame *)self)->anchors;
}
static void *frame_session(void *self, void *sel) {
    (void)sel; return ((InaARFrame *)self)->session;
}
static void frame_dealloc(void *self, void *sel) {
    (void)sel;
    frame_clear(self);
}

/* ---------------- ARSession ---------------- */
static pthread_mutex_t ar_lock = PTHREAD_MUTEX_INITIALIZER;
static long ar_running_sessions;
static int ar_warned_no_tracking;

static void session_clear_anchors(InaARSession *s) {
    for (long i = 0; i < s->anchor_count; i++)
        release_obj(s->anchors[i]);
    free(s->anchors); s->anchors = NULL;
    s->anchor_count = s->anchor_cap = 0;
}
/* Caller holds ar_lock. */
static void session_set_running(InaARSession *s, int running) {
    if (s->running == running) return;
    s->running = running;
    ar_running_sessions += running ? 1 : -1;
}
static void *session_init(void *self, void *sel) {
    (void)sel;
    InaARSession *s = self;
    pthread_mutex_lock(&ar_lock);
    session_set_running(s, 0);
    session_clear_anchors(s);
    s->delegate = NULL;
    pthread_mutex_unlock(&ar_lock);
    release_obj(s->delegate_queue); s->delegate_queue = NULL;
    release_obj(s->configuration); s->configuration = NULL;
    return self;
}
static void *session_delegate(void *self, void *sel) {
    (void)sel; return ((InaARSession *)self)->delegate;
}
static void session_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaARSession *)self)->delegate = delegate; /* assign */
}
static void *session_delegate_queue(void *self, void *sel) {
    (void)sel; return ((InaARSession *)self)->delegate_queue;
}
static void session_set_delegate_queue(void *self, void *sel, void *queue) {
    (void)sel;
    set_obj(&((InaARSession *)self)->delegate_queue, queue);
}
static void *session_configuration(void *self, void *sel) {
    (void)sel; return ((InaARSession *)self)->configuration;
}
static void session_run_options(void *self, void *sel, void *configuration,
                                unsigned long options) {
    (void)sel;
    if (!configuration) return; /* nothing to record; does not start */
    InaARSession *s = self;
    int warn = 0;
    pthread_mutex_lock(&ar_lock);
    if (options & RUN_REMOVE_ANCHORS) session_clear_anchors(s);
    session_set_running(s, 1);
    if (!ar_warned_no_tracking) {
        ar_warned_no_tracking = 1;
        warn = 1;
    }
    pthread_mutex_unlock(&ar_lock);
    set_obj(&s->configuration, configuration);
    if (warn)
        fprintf(stderr, "[ina] ARSession: running is local bookkeeping "
                        "only; there is no camera or tracking and "
                        "currentFrame is an identity-transform "
                        "placeholder\n");
}
static void session_run(void *self, void *sel, void *configuration) {
    session_run_options(self, sel, configuration, 0);
}
static void session_pause(void *self, void *sel) {
    (void)sel;
    InaARSession *s = self;
    pthread_mutex_lock(&ar_lock);
    session_set_running(s, 0);
    pthread_mutex_unlock(&ar_lock);
}
static void *session_current_frame(void *self, void *sel) {
    (void)sel;
    InaARSession *s = self;
    pthread_mutex_lock(&ar_lock);
    int running = s->running;
    void *anchors = running ? ina_nsarray_new(s->anchors, s->anchor_count)
                            : NULL;
    pthread_mutex_unlock(&ar_lock);
    if (!running) return NULL; /* never-run or paused: no frame */
    InaARFrame *f = ina_alloc_object(&ina_def_ARFrame.cls);
    if (!f) {
        release_obj(anchors);
        return NULL;
    }
    f->timestamp = monotonic_now();
    f->camera = ina_alloc_object(&ina_def_ARCamera.cls);
    f->anchors = anchors;
    f->session = self;
    return f;
}
static void session_add_anchor(void *self, void *sel, void *anchor) {
    (void)sel;
    if (!anchor || !ina_is_kind_of(anchor, &ina_def_ARAnchor.cls))
        return;
    InaARSession *s = self;
    void *delegate = NULL;
    pthread_mutex_lock(&ar_lock);
    int present = 0;
    for (long i = 0; i < s->anchor_count; i++)
        if (s->anchors[i] == anchor) present = 1;
    if (!present) {
        if (s->anchor_count == s->anchor_cap) {
            s->anchor_cap = s->anchor_cap ? s->anchor_cap * 2 : 8;
            s->anchors = realloc(s->anchors,
                                 (size_t)s->anchor_cap * sizeof(void *));
        }
        s->anchors[s->anchor_count++] = retain_obj(anchor);
        delegate = s->delegate;
    }
    pthread_mutex_unlock(&ar_lock);
    if (!present && delegate) {
        void *added[1] = {anchor};
        void *array = ina_nsarray_new(added, 1);
        delegate_call2(delegate, "session:didAddAnchors:", self, array);
        release_obj(array);
    }
}
static void session_remove_anchor(void *self, void *sel, void *anchor) {
    (void)sel;
    if (!anchor) return;
    InaARSession *s = self;
    void *delegate = NULL;
    int removed = 0;
    pthread_mutex_lock(&ar_lock);
    for (long i = 0; i < s->anchor_count; i++) {
        if (s->anchors[i] != anchor) continue;
        release_obj(s->anchors[i]);
        memmove(&s->anchors[i], &s->anchors[i + 1],
                (size_t)(s->anchor_count - i - 1) * sizeof(void *));
        s->anchor_count--;
        removed = 1;
        delegate = s->delegate;
        break;
    }
    pthread_mutex_unlock(&ar_lock);
    if (removed && delegate) {
        /* The session no longer retains the anchor; retain it across
           the callback in case the caller already released it. */
        retain_obj(anchor);
        void *gone[1] = {anchor};
        void *array = ina_nsarray_new(gone, 1);
        delegate_call2(delegate, "session:didRemoveAnchors:", self, array);
        release_obj(array);
        release_obj(anchor);
    }
}
static void session_dealloc(void *self, void *sel) {
    (void)sel;
    InaARSession *s = self;
    pthread_mutex_lock(&ar_lock);
    session_set_running(s, 0);
    session_clear_anchors(s);
    pthread_mutex_unlock(&ar_lock);
    release_obj(s->delegate_queue);
    release_obj(s->configuration);
}

/* ---------------- CBUUID ---------------- */
static void *cbuuid_with_string(InaClass *cls, void *sel, void *string) {
    (void)cls; (void)sel;
    if (!is_string_obj(string)) return NULL;
    const char *utf8 = ina_nsstring_utf8(string);
    if (!utf8[0]) return NULL;
    char *upper = strdup(utf8);
    if (!upper) return NULL;
    for (char *p = upper; *p; p++) {
        if (!isxdigit((unsigned char)*p) && *p != '-') {
            free(upper);
            return NULL; /* not a UUID string at all */
        }
        *p = (char)toupper((unsigned char)*p);
    }
    InaCBUUID *u = ina_alloc_object(&ina_def_CBUUID.cls);
    if (!u) {
        free(upper);
        return NULL;
    }
    u->uuid_string = new_str(upper);
    free(upper);
    return u;
}
static void *cbuuid_string(void *self, void *sel) {
    (void)sel; return ((InaCBUUID *)self)->uuid_string;
}
static int cbuuid_is_equal(void *self, void *sel, void *other) {
    (void)sel;
    if (self == other) return 1;
    if (!other || !ina_is_kind_of(other, &ina_def_CBUUID.cls)) return 0;
    const char *a = ina_nsstring_utf8(((InaCBUUID *)self)->uuid_string);
    const char *b = ina_nsstring_utf8(((InaCBUUID *)other)->uuid_string);
    return a && b && !strcmp(a, b); /* both stored uppercased */
}
static unsigned long cbuuid_hash(void *self, void *sel) {
    (void)sel;
    const char *s = ina_nsstring_utf8(((InaCBUUID *)self)->uuid_string);
    unsigned long h = 5381;
    if (s)
        for (; *s; s++) h = h * 33 + (unsigned char)*s;
    return h;
}
static void cbuuid_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaCBUUID *)self)->uuid_string);
}

/* ---------------- CBPeripheral (stub) ---------------- */
static void peripheral_clear(InaCBPeripheral *p) {
    release_obj(p->identifier); p->identifier = NULL;
    release_obj(p->services); p->services = NULL;
    release_obj(p->discover_request); p->discover_request = NULL;
    p->delegate = NULL;
    p->discover_count = 0;
}
static void *peripheral_init(void *self, void *sel) {
    (void)sel;
    InaCBPeripheral *p = self;
    peripheral_clear(p);
    p->identifier = new_identifier("ina-peripheral");
    p->services = ina_nsarray_new(NULL, 0);
    return self;
}
static void *peripheral_identifier(void *self, void *sel) {
    (void)sel; return ((InaCBPeripheral *)self)->identifier;
}
static void *peripheral_name(void *self, void *sel) {
    (void)self; (void)sel;
    return NULL; /* stub peripherals are never named */
}
static long peripheral_state(void *self, void *sel) {
    (void)self; (void)sel;
    return CB_PERIPHERAL_DISCONNECTED; /* connecting never completes */
}
static void *peripheral_delegate(void *self, void *sel) {
    (void)sel; return ((InaCBPeripheral *)self)->delegate;
}
static void peripheral_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaCBPeripheral *)self)->delegate = delegate; /* assign, never called */
}
static void *peripheral_services(void *self, void *sel) {
    (void)sel; return ((InaCBPeripheral *)self)->services;
}
static void *peripheral_rssi(void *self, void *sel) {
    (void)self; (void)sel;
    return NULL; /* never measured */
}
static int peripheral_can_send_write(void *self, void *sel) {
    (void)self; (void)sel;
    return 0; /* not connected, so nothing can be sent */
}
static void peripheral_discover_services(void *self, void *sel,
                                         void *service_uuids) {
    (void)sel;
    InaCBPeripheral *p = self;
    set_obj(&p->discover_request, service_uuids);
    p->discover_count++; /* recorded; services stay empty, no callback */
}
static void peripheral_discover_characteristics(void *self, void *sel,
                                                void *uuids, void *service) {
    (void)sel; (void)uuids; (void)service;
    ((InaCBPeripheral *)self)->discover_count++;
}
static void peripheral_read_rssi(void *self, void *sel) {
    (void)sel;
    ((InaCBPeripheral *)self)->discover_count++;
}
static void peripheral_dealloc(void *self, void *sel) {
    (void)sel;
    peripheral_clear(self);
}

/* ---------------- CBCentralManager ---------------- */
static pthread_mutex_t cb_lock = PTHREAD_MUTEX_INITIALIZER;
static long cb_scan_count;
static long cb_connect_attempts;
static int cb_warned_no_radio;

static void central_clear(InaCBCentral *c) {
    release_obj(c->queue); c->queue = NULL;
    release_obj(c->options); c->options = NULL;
    release_obj(c->scan_services); c->scan_services = NULL;
    release_obj(c->scan_options); c->scan_options = NULL;
    c->delegate = NULL;
    c->scanning = 0;
}
static void *central_init(void *self, void *sel) {
    (void)sel;
    central_clear(self);
    return self;
}
/* The one callback that fires: apps gate scanning on it, and the
   state it reports (poweredOn) is our documented local bookkeeping. */
static void central_notify_state(void *self) {
    delegate_call1(((InaCBCentral *)self)->delegate,
                   "centralManagerDidUpdateState:", self);
}
static void *central_init_delegate_queue_options(void *self, void *sel,
                                                 void *delegate,
                                                 void *queue,
                                                 void *options) {
    (void)sel;
    InaCBCentral *c = self;
    central_clear(c);
    c->delegate = delegate;
    set_obj(&c->queue, queue);
    set_obj(&c->options, options);
    central_notify_state(self);
    return self;
}
static void *central_init_delegate_queue(void *self, void *sel,
                                         void *delegate, void *queue) {
    return central_init_delegate_queue_options(self, sel, delegate, queue,
                                               NULL);
}
static void *central_delegate(void *self, void *sel) {
    (void)sel; return ((InaCBCentral *)self)->delegate;
}
static void central_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaCBCentral *)self)->delegate = delegate; /* assign */
    central_notify_state(self);
}
static long central_state(void *self, void *sel) {
    (void)self; (void)sel;
    return CB_STATE_POWERED_ON; /* local bookkeeping; no radio exists */
}
static long central_authorization(void *self, void *sel) {
    (void)self; (void)sel;
    return CB_AUTH_ALLOWED_ALWAYS; /* same convention as state */
}
static long central_class_authorization(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    return CB_AUTH_ALLOWED_ALWAYS;
}
static int central_is_scanning(void *self, void *sel) {
    (void)sel;
    InaCBCentral *c = self;
    pthread_mutex_lock(&cb_lock);
    int scanning = c->scanning;
    pthread_mutex_unlock(&cb_lock);
    return scanning;
}
static void central_scan(void *self, void *sel, void *service_uuids,
                         void *options) {
    (void)sel;
    InaCBCentral *c = self;
    int warn = 0;
    pthread_mutex_lock(&cb_lock);
    c->scanning = 1;
    cb_scan_count++;
    if (!cb_warned_no_radio) {
        cb_warned_no_radio = 1;
        warn = 1;
    }
    pthread_mutex_unlock(&cb_lock);
    /* Recorded as given; nil service UUIDs means "all services". */
    set_obj(&c->scan_services, service_uuids);
    set_obj(&c->scan_options, options);
    if (warn)
        fprintf(stderr, "[ina] CBCentralManager: scan recorded only; "
                        "there is no Bluetooth radio and nothing will "
                        "be discovered\n");
}
static void central_stop_scan(void *self, void *sel) {
    (void)sel;
    InaCBCentral *c = self;
    pthread_mutex_lock(&cb_lock);
    c->scanning = 0;
    pthread_mutex_unlock(&cb_lock);
}
static void central_connect(void *self, void *sel, void *peripheral,
                            void *options) {
    (void)self; (void)sel; (void)options;
    if (!peripheral) return;
    pthread_mutex_lock(&cb_lock);
    cb_connect_attempts++;
    pthread_mutex_unlock(&cb_lock);
    /* Recorded only: the peripheral stays disconnected and neither
       didConnectPeripheral nor didFailToConnectPeripheral fires. */
}
static void central_cancel_connection(void *self, void *sel,
                                      void *peripheral) {
    (void)self; (void)sel; (void)peripheral;
    /* Already disconnected; didDisconnectPeripheral does not fire. */
}
static void *central_retrieve(void *self, void *sel, void *arg) {
    (void)self; (void)sel; (void)arg;
    return ina_nsarray_new(NULL, 0); /* nothing is known or connected */
}
static void central_dealloc(void *self, void *sel) {
    (void)sel;
    central_clear(self);
}

/* ---------------- host probes ---------------- */
int ina_ar_tracking_supported(void) { return 0; }
long ina_ar_running_session_count(void) {
    pthread_mutex_lock(&ar_lock);
    long count = ar_running_sessions;
    pthread_mutex_unlock(&ar_lock);
    return count;
}
int ina_cb_radio_supported(void) { return 0; }
long ina_cb_scan_count(void) {
    pthread_mutex_lock(&cb_lock);
    long count = cb_scan_count;
    pthread_mutex_unlock(&cb_lock);
    return count;
}
long ina_cb_connect_attempt_count(void) {
    pthread_mutex_lock(&cb_lock);
    long count = cb_connect_attempts;
    pthread_mutex_unlock(&cb_lock);
    return count;
}

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}
#define MATRIX_TYPE "{simd_float4x4=[4{simd_float4=ffff}]}"
#define FLOAT3_TYPE "{simd_float3=fff}"

static const InaHostMethod arconfig_methods[] = {
    {"init", "@16@0:8", (void *)config_init},
    {"worldAlignment", "q16@0:8", (void *)config_world_alignment},
    {"setWorldAlignment:", "v24@0:8q16",
     (void *)config_set_world_alignment},
    {"providesAudioData", "B16@0:8", (void *)config_provides_audio},
    {"setProvidesAudioData:", "v24@0:8B16",
     (void *)config_set_provides_audio},
    {"lightEstimationEnabled", "B16@0:8", (void *)config_light_estimation},
    {"setLightEstimationEnabled:", "v24@0:8B16",
     (void *)config_set_light_estimation},
};
static const InaHostMethod arconfig_class_methods[] = {
    {"isSupported", "B16@0:8", (void *)config_is_supported},
};
InaHostClassDef ina_def_ARConfiguration = {
    .methods = METHODS(arconfig_methods),
    .class_methods = METHODS(arconfig_class_methods),
    .name = "ARConfiguration", .super_name = "NSObject",
    .instance_size = sizeof(InaARConfiguration),
};

static const InaHostMethod arworld_methods[] = {
    {"planeDetection", "Q16@0:8", (void *)world_plane_detection},
    {"setPlaneDetection:", "v24@0:8Q16",
     (void *)world_set_plane_detection},
    {"environmentTexturing", "q16@0:8",
     (void *)world_environment_texturing},
    {"setEnvironmentTexturing:", "v24@0:8q16",
     (void *)world_set_environment_texturing},
    {"isAutoFocusEnabled", "B16@0:8", (void *)world_auto_focus},
    {"setAutoFocusEnabled:", "v24@0:8B16",
     (void *)world_set_auto_focus},
};
static const InaHostMethod arworld_class_methods[] = {
    {"supportsFrameSemantics:", "B24@0:8Q16",
     (void *)world_supports_frame_semantics},
};
InaHostClassDef ina_def_ARWorldTrackingConfiguration = {
    .methods = METHODS(arworld_methods),
    .class_methods = METHODS(arworld_class_methods),
    .name = "ARWorldTrackingConfiguration",
    .super_name = "ARConfiguration",
    .instance_size = sizeof(InaARConfiguration),
};

static const InaHostMethod aranchor_methods[] = {
    {"init", "@16@0:8", (void *)anchor_init},
    {"initWithTransform:", "@80@0:8" MATRIX_TYPE "16",
     (void *)anchor_init_transform},
    {"initWithName:transform:", "@88@0:8@16" MATRIX_TYPE "24",
     (void *)anchor_init_name_transform},
    {"identifier", "@16@0:8", (void *)anchor_identifier},
    {"name", "@16@0:8", (void *)anchor_name},
    {"transform", MATRIX_TYPE "16@0:8", (void *)anchor_transform},
    {"dealloc", "v16@0:8", (void *)anchor_dealloc},
};
InaHostClassDef ina_def_ARAnchor = {
    .methods = METHODS(aranchor_methods), .class_methods = NO_METHODS,
    .name = "ARAnchor", .super_name = "NSObject",
    .instance_size = sizeof(InaARAnchor),
};

static const InaHostMethod arcamera_methods[] = {
    {"transform", MATRIX_TYPE "16@0:8", (void *)camera_transform},
    {"eulerAngles", FLOAT3_TYPE "16@0:8", (void *)camera_euler_angles},
    {"trackingState", "q16@0:8", (void *)camera_tracking_state},
    {"trackingStateReason", "q16@0:8", (void *)camera_tracking_reason},
};
InaHostClassDef ina_def_ARCamera = {
    .methods = METHODS(arcamera_methods), .class_methods = NO_METHODS,
    .name = "ARCamera", .super_name = "NSObject",
    .instance_size = sizeof(void *), /* stateless placeholder */
};

static const InaHostMethod arframe_methods[] = {
    {"init", "@16@0:8", (void *)frame_init},
    {"timestamp", "d16@0:8", (void *)frame_timestamp},
    {"camera", "@16@0:8", (void *)frame_camera},
    {"anchors", "@16@0:8", (void *)frame_anchors},
    {"session", "@16@0:8", (void *)frame_session},
    {"dealloc", "v16@0:8", (void *)frame_dealloc},
};
InaHostClassDef ina_def_ARFrame = {
    .methods = METHODS(arframe_methods), .class_methods = NO_METHODS,
    .name = "ARFrame", .super_name = "NSObject",
    .instance_size = sizeof(InaARFrame),
};

static const InaHostMethod arsession_methods[] = {
    {"init", "@16@0:8", (void *)session_init},
    {"delegate", "@16@0:8", (void *)session_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)session_set_delegate},
    {"delegateQueue", "@16@0:8", (void *)session_delegate_queue},
    {"setDelegateQueue:", "v24@0:8@16",
     (void *)session_set_delegate_queue},
    {"configuration", "@16@0:8", (void *)session_configuration},
    {"runWithConfiguration:", "v24@0:8@16", (void *)session_run},
    {"runWithConfiguration:options:", "v32@0:8@16Q24",
     (void *)session_run_options},
    {"pause", "v16@0:8", (void *)session_pause},
    {"currentFrame", "@16@0:8", (void *)session_current_frame},
    {"addAnchor:", "v24@0:8@16", (void *)session_add_anchor},
    {"removeAnchor:", "v24@0:8@16", (void *)session_remove_anchor},
    {"dealloc", "v16@0:8", (void *)session_dealloc},
};
InaHostClassDef ina_def_ARSession = {
    .methods = METHODS(arsession_methods), .class_methods = NO_METHODS,
    .name = "ARSession", .super_name = "NSObject",
    .instance_size = sizeof(InaARSession),
};

static const InaHostMethod cbuuid_methods[] = {
    {"UUIDString", "@16@0:8", (void *)cbuuid_string},
    {"isEqual:", "B24@0:8@16", (void *)cbuuid_is_equal},
    {"hash", "Q16@0:8", (void *)cbuuid_hash},
    {"dealloc", "v16@0:8", (void *)cbuuid_dealloc},
};
static const InaHostMethod cbuuid_class_methods[] = {
    {"UUIDWithString:", "@24@0:8@16", (void *)cbuuid_with_string},
};
InaHostClassDef ina_def_CBUUID = {
    .methods = METHODS(cbuuid_methods),
    .class_methods = METHODS(cbuuid_class_methods),
    .name = "CBUUID", .super_name = "NSObject",
    .instance_size = sizeof(InaCBUUID),
};

static const InaHostMethod cbperipheral_methods[] = {
    {"init", "@16@0:8", (void *)peripheral_init},
    {"identifier", "@16@0:8", (void *)peripheral_identifier},
    {"name", "@16@0:8", (void *)peripheral_name},
    {"state", "q16@0:8", (void *)peripheral_state},
    {"delegate", "@16@0:8", (void *)peripheral_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)peripheral_set_delegate},
    {"services", "@16@0:8", (void *)peripheral_services},
    {"RSSI", "@16@0:8", (void *)peripheral_rssi},
    {"canSendWriteWithoutResponse", "B16@0:8",
     (void *)peripheral_can_send_write},
    {"discoverServices:", "v24@0:8@16",
     (void *)peripheral_discover_services},
    {"discoverCharacteristics:forService:", "v32@0:8@16@24",
     (void *)peripheral_discover_characteristics},
    {"readRSSI", "v16@0:8", (void *)peripheral_read_rssi},
    {"dealloc", "v16@0:8", (void *)peripheral_dealloc},
};
InaHostClassDef ina_def_CBPeripheral = {
    .methods = METHODS(cbperipheral_methods), .class_methods = NO_METHODS,
    .name = "CBPeripheral", .super_name = "NSObject",
    .instance_size = sizeof(InaCBPeripheral),
};

static const InaHostMethod cbcentral_methods[] = {
    {"init", "@16@0:8", (void *)central_init},
    {"initWithDelegate:queue:", "@32@0:8@16@24",
     (void *)central_init_delegate_queue},
    {"initWithDelegate:queue:options:", "@40@0:8@16@24@32",
     (void *)central_init_delegate_queue_options},
    {"delegate", "@16@0:8", (void *)central_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)central_set_delegate},
    {"state", "q16@0:8", (void *)central_state},
    {"authorization", "q16@0:8", (void *)central_authorization},
    {"isScanning", "B16@0:8", (void *)central_is_scanning},
    {"scanForPeripheralsWithServices:options:", "v32@0:8@16@24",
     (void *)central_scan},
    {"stopScan", "v16@0:8", (void *)central_stop_scan},
    {"connectPeripheral:options:", "v32@0:8@16@24",
     (void *)central_connect},
    {"cancelPeripheralConnection:", "v24@0:8@16",
     (void *)central_cancel_connection},
    {"retrievePeripheralsWithIdentifiers:", "@24@0:8@16",
     (void *)central_retrieve},
    {"retrieveConnectedPeripheralsWithServices:", "@24@0:8@16",
     (void *)central_retrieve},
    {"dealloc", "v16@0:8", (void *)central_dealloc},
};
static const InaHostMethod cbcentral_class_methods[] = {
    {"authorization", "q16@0:8", (void *)central_class_authorization},
};
InaHostClassDef ina_def_CBCentralManager = {
    .methods = METHODS(cbcentral_methods),
    .class_methods = METHODS(cbcentral_class_methods),
    .name = "CBCentralManager", .super_name = "NSObject",
    .instance_size = sizeof(InaCBCentral),
};
#undef METHODS
#undef NO_METHODS
#undef MATRIX_TYPE
#undef FLOAT3_TYPE

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_ar_bluetooth(void) {
    ina_register_host_class(&ina_def_ARConfiguration);
    ina_register_host_class(&ina_def_ARWorldTrackingConfiguration);
    ina_register_host_class(&ina_def_ARSession);
    ina_register_host_class(&ina_def_ARFrame);
    ina_register_host_class(&ina_def_ARCamera);
    ina_register_host_class(&ina_def_ARAnchor);
    ina_register_host_class(&ina_def_CBCentralManager);
    ina_register_host_class(&ina_def_CBPeripheral);
    ina_register_host_class(&ina_def_CBUUID);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_ar_bluetooth_symbols[] = {
    CLS_SYM(ARConfiguration), CLS_SYM(ARWorldTrackingConfiguration),
    CLS_SYM(ARSession), CLS_SYM(ARFrame), CLS_SYM(ARCamera),
    CLS_SYM(ARAnchor), CLS_SYM(CBCentralManager), CLS_SYM(CBPeripheral),
    CLS_SYM(CBUUID),
    {"_CBCentralManagerOptionShowPowerAlertKey",
     &CBCentralManagerOptionShowPowerAlertKey},
    {"_CBCentralManagerOptionRestoreIdentifierKey",
     &CBCentralManagerOptionRestoreIdentifierKey},
    {"_CBCentralManagerScanOptionAllowDuplicatesKey",
     &CBCentralManagerScanOptionAllowDuplicatesKey},
    {"_CBCentralManagerScanOptionSolicitedServiceUUIDsKey",
     &CBCentralManagerScanOptionSolicitedServiceUUIDsKey},
    {"_ina_ar_tracking_supported", (void *)ina_ar_tracking_supported},
    {"_ina_ar_running_session_count",
     (void *)ina_ar_running_session_count},
    {"_ina_cb_radio_supported", (void *)ina_cb_radio_supported},
    {"_ina_cb_scan_count", (void *)ina_cb_scan_count},
    {"_ina_cb_connect_attempt_count",
     (void *)ina_cb_connect_attempt_count},
    {NULL, NULL},
};
const int ina_ar_bluetooth_symbol_count =
    (int)(sizeof(ina_ar_bluetooth_symbols) /
          sizeof(ina_ar_bluetooth_symbols[0])) - 1;
const int ina_ar_bluetooth_count =
    (int)(sizeof(ina_ar_bluetooth_symbols) /
          sizeof(ina_ar_bluetooth_symbols[0])) - 1;
