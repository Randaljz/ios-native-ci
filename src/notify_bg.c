/* Clean-room UserNotifications + BackgroundTasks subsets:
   UNUserNotificationCenter / UNNotificationSettings /
   UNMutableNotificationContent / UNNotificationRequest / triggers /
   sound / attachment / action / category, and BGTaskScheduler /
   BGTaskRequest (+refresh/processing) / BGTask (+refresh/processing).
   Written from the public API surface; behaviour is ours. No Apple
   code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - Authorization is local in-process bookkeeping. No system prompt
 *   is shown and no OS permission exists; requested options are
 *   recorded as granted so app logic that branches on the result
 *   keeps flowing.
 * - Added notification requests are stored in a local pending list
 *   only. They are NEVER delivered: no banner, sound, badge or
 *   lock-screen entry, triggers never fire, there is no APNs/push,
 *   the delegate is stored but never called, and the delivered list
 *   is always empty. Nothing persists across process runs.
 * - Background tasks are registered/recorded only. Launch handlers
 *   are copied and stored but NEVER invoked, earliestBeginDate arms
 *   no timer, and nothing runs in the background (or later in the
 *   foreground). submitTaskRequest: returning YES means "recorded".
 * - All completion handlers run synchronously, on the calling
 *   thread, before the method that took them returns.
 * - NSDate/NSDateComponents/NSSet do not exist in this runtime yet,
 *   so earliestBeginDate, dateComponents and notification
 *   categories are opaque stored values, never evaluated. */
#define _GNU_SOURCE
#include "ina_internal.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSArray;
extern InaHostClassDef ina_def_UNUserNotificationCenter,
    ina_def_UNNotificationSettings, ina_def_UNNotificationContent,
    ina_def_UNMutableNotificationContent, ina_def_UNNotificationRequest,
    ina_def_UNNotificationTrigger,
    ina_def_UNTimeIntervalNotificationTrigger,
    ina_def_UNCalendarNotificationTrigger, ina_def_UNNotificationSound,
    ina_def_UNNotificationAttachment, ina_def_UNNotification,
    ina_def_UNNotificationResponse, ina_def_UNNotificationAction,
    ina_def_UNNotificationCategory, ina_def_BGTaskScheduler,
    ina_def_BGTaskRequest, ina_def_BGAppRefreshTaskRequest,
    ina_def_BGProcessingTaskRequest, ina_def_BGTask,
    ina_def_BGAppRefreshTask, ina_def_BGProcessingTask;

/* UNAuthorizationOptions bits (public values). */
enum {
    OPT_BADGE = 1 << 0, OPT_SOUND = 1 << 1, OPT_ALERT = 1 << 2,
    OPT_CARPLAY = 1 << 3, OPT_CRITICAL = 1 << 4,
    OPT_PROVIDES_SETTINGS = 1 << 5, OPT_PROVISIONAL = 1 << 6,
    OPT_ANNOUNCEMENT = 1 << 7, OPT_TIME_SENSITIVE = 1 << 8
};
/* UNAuthorizationStatus / UNNotificationSetting / UNAlertStyle /
   UNShowPreviewsSetting public values. */
enum { AUTH_NOT_DETERMINED = 0, AUTH_DENIED = 1, AUTH_AUTHORIZED = 2,
       AUTH_PROVISIONAL = 3, AUTH_EPHEMERAL = 4 };
enum { SETTING_NOT_SUPPORTED = 0, SETTING_DISABLED = 1,
       SETTING_ENABLED = 2 };
enum { ALERT_STYLE_NONE = 0, ALERT_STYLE_BANNER = 1 };
enum { PREVIEWS_ALWAYS = 0, PREVIEWS_NEVER = 2 };

#define INA_UN_MAX_PENDING 64   /* same cap the real pending list has */
#define INA_BG_MAX_REGISTERED 32
#define INA_BG_MAX_PENDING 32

/* ---------------- object layouts ---------------- */
typedef struct {
    void *isa;
    void *delegate;     /* stored, not retained, never called */
    void *categories;   /* opaque, retained */
    void **pending;     /* UNNotificationRequest, retained */
    long pending_count, pending_cap;
    unsigned long auth_options;
    long auth_status;
} InaUNCenter;

typedef struct {
    void *isa;
    long authorization_status;
    long sound, badge, alert, notification_center, lock_screen;
    long carplay, critical, announcement, time_sensitive;
    long alert_style, show_previews;
} InaUNSettings;

typedef struct {
    void *isa;
    void *title, *subtitle, *body;          /* NSString, never NULL */
    void *badge;                            /* NSNumber or NULL */
    void *sound;                            /* UNNotificationSound/NULL */
    void *user_info;                        /* NSDictionary */
    void *attachments;                      /* NSArray */
    void *category_id, *thread_id, *launch_image; /* NSString */
    void *summary_argument, *target_content_id;   /* NSString */
    unsigned long summary_argument_count;
    long interruption_level;
    double relevance_score;
} InaUNContent;

typedef struct {
    void *isa;
    int repeats;
    double time_interval;   /* time-interval trigger only */
    void *date_components;  /* calendar trigger only, opaque */
} InaUNTrigger;

typedef struct {
    void *isa;
    void *identifier;   /* NSString */
    void *content;      /* immutable copy, retained */
    void *trigger;      /* retained or NULL */
} InaUNRequest;

typedef struct {
    void *isa;
    void *name;         /* NSString or NULL (default sound) */
    int critical;
    float volume;
} InaUNSound;

typedef struct {
    void *isa;
    void *identifier;   /* NSString */
    void *url;          /* NSURL, retained, never read */
    void *options;      /* NSDictionary or NULL, retained */
} InaUNAttachment;

typedef struct {
    void *isa;
    void *date;         /* always NULL in this subset */
    void *request;      /* retained or NULL */
    void *action_id;    /* response only, NSString or NULL */
} InaUNNotification;

typedef struct {
    void *isa;
    void *identifier;   /* NSString */
    void *title;        /* action only, NSString */
    void *actions;      /* category only, retained */
    void *intent_ids;   /* category only, opaque retained */
    unsigned long options;
} InaUNActionCategory;

typedef struct {
    void *isa;
    void *identifier;       /* NSString or NULL */
    void *earliest_begin;   /* opaque retained, never honoured */
    int requires_network, requires_power; /* processing request only */
} InaBGRequest;

typedef struct {
    void *isa;
    void *identifier;       /* NSString or NULL */
    void *expiration;       /* copied block or NULL, never called */
    int completed, success;
} InaBGTask;

struct InaBGRegistration {
    char *identifier;
    void *queue;    /* stored, ignored */
    void *handler;  /* copied block, never invoked */
};
typedef struct {
    void *isa;
    struct InaBGRegistration *registrations;
    long registration_count, registration_cap;
    void **pending;         /* BGTaskRequest, retained */
    long pending_count, pending_cap;
} InaBGScheduler;

/* ---------------- retain/release (header-magic aware) ----------------
   Same approach as src/network.c: guest constant strings and our
   static constants have no refcount header and are immortal here;
   every string we store is copied into a heap NSString first, so
   foundation containers (which release contents unsafely) only ever
   hold heap objects from us. */
#define INA_OBJ_MAGIC 0x696e614f626a21L
struct InaConstString {
    void *isa; long flags; const char *utf8; long len; long cap;
};
static struct InaConstString const_un_error_domain = {
    &ina_def_NSString.cls, 1, "UNErrorDomain", 13, 0 };
static struct InaConstString const_un_dismiss_id = {
    &ina_def_NSString.cls, 1, "com.apple.UNNotificationDismissActionIdentifier",
    47, 0 };
static struct InaConstString const_un_default_id = {
    &ina_def_NSString.cls, 1, "com.apple.UNNotificationDefaultActionIdentifier",
    47, 0 };
static struct InaConstString const_bg_error_domain = {
    &ina_def_NSString.cls, 1, "BGTaskSchedulerErrorDomain", 26, 0 };
void *UNErrorDomain = &const_un_error_domain;
void *UNNotificationDismissActionIdentifier = &const_un_dismiss_id;
void *UNNotificationDefaultActionIdentifier = &const_un_default_id;
void *BGTaskSchedulerErrorDomain = &const_bg_error_domain;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_un_error_domain ||
        obj == &const_un_dismiss_id || obj == &const_un_default_id ||
        obj == &const_bg_error_domain)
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
/* Store a heap copy of a string field; nil/non-string becomes "". */
static void set_string_field(void **slot, void *str) {
    void *copy = is_string_obj(str) ? copy_str_obj(str) : new_str("");
    set_obj(slot, copy);
    release_obj(copy);
}
static int valid_identifier(void *str) {
    return is_string_obj(str) && ina_nsstring_utf8(str)[0] != '\0';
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

/* ---------------- blocks (same ABI/pattern as src/network.c) ---------------- */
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

static void *nb_block_copy(const void *src) {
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
static void nb_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
/* Copy, invoke synchronously, release. Callers must not hold a lock. */
static void invoke_id_block(void *block, void *arg) {
    if (!block) return;
    void *copy = nb_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, arg);
    nb_block_release(copy);
}
static void invoke_bool_error_block(void *block, int granted, void *error) {
    if (!block) return;
    void *copy = nb_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, int, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, granted, error);
    nb_block_release(copy);
}

/* ---------------- UNNotificationSettings ---------------- */
static void settings_defaults(InaUNSettings *s) {
    s->authorization_status = AUTH_NOT_DETERMINED;
    s->sound = s->badge = s->alert = SETTING_DISABLED;
    s->notification_center = s->lock_screen = SETTING_DISABLED;
    s->carplay = s->critical = SETTING_NOT_SUPPORTED;
    s->announcement = s->time_sensitive = SETTING_NOT_SUPPORTED;
    s->alert_style = ALERT_STYLE_NONE;
    s->show_previews = PREVIEWS_NEVER;
}
static void *settings_snapshot(long status, unsigned long options) {
    InaUNSettings *s = ina_alloc_object(&ina_def_UNNotificationSettings.cls);
    if (!s) return NULL;
    settings_defaults(s);
    s->authorization_status = status;
    int authorized = status == AUTH_AUTHORIZED ||
                     status == AUTH_PROVISIONAL;
    if (authorized && (options & OPT_SOUND)) s->sound = SETTING_ENABLED;
    if (authorized && (options & OPT_BADGE)) s->badge = SETTING_ENABLED;
    if (authorized && (options & OPT_ALERT)) {
        s->alert = SETTING_ENABLED;
        s->notification_center = SETTING_ENABLED;
        s->lock_screen = SETTING_ENABLED;
        s->alert_style = ALERT_STYLE_BANNER;
    }
    if (authorized && (options & OPT_CARPLAY)) s->carplay = SETTING_ENABLED;
    if (authorized && (options & OPT_CRITICAL))
        s->critical = SETTING_ENABLED;
    if (authorized && (options & OPT_ANNOUNCEMENT))
        s->announcement = SETTING_ENABLED;
    if (authorized && (options & OPT_TIME_SENSITIVE))
        s->time_sensitive = SETTING_ENABLED;
    if (authorized) s->show_previews = PREVIEWS_ALWAYS;
    return s;
}
static void *settings_init(void *self, void *sel) {
    (void)sel;
    settings_defaults(self);
    return self;
}
#define SETTINGS_GETTER(name, field)                                     \
    static long name(void *self, void *sel) {                            \
        (void)sel; return ((InaUNSettings *)self)->field;                \
    }
SETTINGS_GETTER(settings_auth_status, authorization_status)
SETTINGS_GETTER(settings_sound, sound)
SETTINGS_GETTER(settings_badge, badge)
SETTINGS_GETTER(settings_alert, alert)
SETTINGS_GETTER(settings_nc, notification_center)
SETTINGS_GETTER(settings_lock, lock_screen)
SETTINGS_GETTER(settings_carplay, carplay)
SETTINGS_GETTER(settings_critical, critical)
SETTINGS_GETTER(settings_announcement, announcement)
SETTINGS_GETTER(settings_time_sensitive, time_sensitive)
SETTINGS_GETTER(settings_alert_style, alert_style)
SETTINGS_GETTER(settings_previews, show_previews)
#undef SETTINGS_GETTER

/* ---------------- UNNotificationSound ---------------- */
static void *sound_new(void *name, int critical, float volume) {
    InaUNSound *s = ina_alloc_object(&ina_def_UNNotificationSound.cls);
    if (!s) return NULL;
    if (is_string_obj(name)) s->name = copy_str_obj(name);
    s->critical = critical;
    s->volume = volume;
    return s;
}
static void *sound_default(InaClass *cls, void *sel) {
    (void)cls; (void)sel; return sound_new(NULL, 0, 1.0f);
}
static void *sound_named(InaClass *cls, void *sel, void *name) {
    (void)cls; (void)sel; return sound_new(name, 0, 1.0f);
}
static void *sound_default_critical(InaClass *cls, void *sel) {
    (void)cls; (void)sel; return sound_new(NULL, 1, 1.0f);
}
static void *sound_default_critical_volume(InaClass *cls, void *sel,
                                           float volume) {
    (void)cls; (void)sel; return sound_new(NULL, 1, volume);
}
static void *sound_critical_named(InaClass *cls, void *sel, void *name) {
    (void)cls; (void)sel; return sound_new(name, 1, 1.0f);
}
static void *sound_critical_named_volume(InaClass *cls, void *sel,
                                         void *name, float volume) {
    (void)cls; (void)sel; return sound_new(name, 1, volume);
}
static void sound_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaUNSound *)self)->name);
}

/* ---------------- UNNotificationAttachment ---------------- */
static void *attachment_with(InaClass *cls, void *sel, void *identifier,
                             void *url, void *options, void **error) {
    (void)cls; (void)sel;
    if (error) *error = NULL;
    if (!valid_identifier(identifier)) {
        if (error)
            *error = make_error(UNErrorDomain, 0,
                                "Attachment identifier is missing.");
        return NULL;
    }
    InaUNAttachment *a =
        ina_alloc_object(&ina_def_UNNotificationAttachment.cls);
    if (!a) return NULL;
    a->identifier = copy_str_obj(identifier);
    set_obj(&a->url, url);
    set_obj(&a->options, options);
    return a;
}
static void *attachment_identifier(void *self, void *sel) {
    (void)sel; return ((InaUNAttachment *)self)->identifier;
}
static void *attachment_url(void *self, void *sel) {
    (void)sel; return ((InaUNAttachment *)self)->url;
}
static void attachment_dealloc(void *self, void *sel) {
    (void)sel;
    InaUNAttachment *a = self;
    release_obj(a->identifier);
    release_obj(a->url);
    release_obj(a->options);
}

/* ---------------- UNNotificationContent ---------------- */
static void content_clear(InaUNContent *c) {
    release_obj(c->title); c->title = NULL;
    release_obj(c->subtitle); c->subtitle = NULL;
    release_obj(c->body); c->body = NULL;
    release_obj(c->badge); c->badge = NULL;
    release_obj(c->sound); c->sound = NULL;
    release_obj(c->user_info); c->user_info = NULL;
    release_obj(c->attachments); c->attachments = NULL;
    release_obj(c->category_id); c->category_id = NULL;
    release_obj(c->thread_id); c->thread_id = NULL;
    release_obj(c->launch_image); c->launch_image = NULL;
    release_obj(c->summary_argument); c->summary_argument = NULL;
    release_obj(c->target_content_id); c->target_content_id = NULL;
    c->summary_argument_count = 0;
    c->interruption_level = 1; /* Active */
    c->relevance_score = 0.0;
}
static void content_defaults(InaUNContent *c) {
    content_clear(c);
    c->title = new_str("");
    c->subtitle = new_str("");
    c->body = new_str("");
    c->user_info = ina_nsdictionary_new(NULL, NULL, 0);
    c->attachments = ina_nsarray_new(NULL, 0);
    c->category_id = new_str("");
    c->thread_id = new_str("");
    c->launch_image = new_str("");
    c->summary_argument = new_str("");
    c->target_content_id = new_str("");
}
/* Strings are duplicated; opaque fields (badge, sound, userInfo,
   attachments) are retained as given, i.e. a shallow copy. */
static void *content_dup(void *obj, int mutable) {
    InaUNContent *src = obj;
    InaUNContent *c = ina_alloc_object(mutable
        ? &ina_def_UNMutableNotificationContent.cls
        : &ina_def_UNNotificationContent.cls);
    if (!c) return NULL;
    c->title = copy_str_obj(src->title);
    c->subtitle = copy_str_obj(src->subtitle);
    c->body = copy_str_obj(src->body);
    set_obj(&c->badge, src->badge);
    set_obj(&c->sound, src->sound);
    set_obj(&c->user_info, src->user_info);
    set_obj(&c->attachments, src->attachments);
    c->category_id = copy_str_obj(src->category_id);
    c->thread_id = copy_str_obj(src->thread_id);
    c->launch_image = copy_str_obj(src->launch_image);
    c->summary_argument = copy_str_obj(src->summary_argument);
    c->target_content_id = copy_str_obj(src->target_content_id);
    c->summary_argument_count = src->summary_argument_count;
    c->interruption_level = src->interruption_level;
    c->relevance_score = src->relevance_score;
    return c;
}
static void *content_init(void *self, void *sel) {
    (void)sel;
    content_defaults(self);
    return self;
}
#define CONTENT_GETTER(name, field)                                      \
    static void *name(void *self, void *sel) {                           \
        (void)sel; return ((InaUNContent *)self)->field;                 \
    }
CONTENT_GETTER(content_title, title)
CONTENT_GETTER(content_subtitle, subtitle)
CONTENT_GETTER(content_body, body)
CONTENT_GETTER(content_badge, badge)
CONTENT_GETTER(content_sound, sound)
CONTENT_GETTER(content_user_info, user_info)
CONTENT_GETTER(content_attachments, attachments)
CONTENT_GETTER(content_category_id, category_id)
CONTENT_GETTER(content_thread_id, thread_id)
CONTENT_GETTER(content_launch_image, launch_image)
CONTENT_GETTER(content_summary_argument, summary_argument)
CONTENT_GETTER(content_target_content_id, target_content_id)
#undef CONTENT_GETTER
static unsigned long content_summary_count(void *self, void *sel) {
    (void)sel;
    return ((InaUNContent *)self)->summary_argument_count;
}
static long content_interruption(void *self, void *sel) {
    (void)sel; return ((InaUNContent *)self)->interruption_level;
}
static double content_relevance(void *self, void *sel) {
    (void)sel; return ((InaUNContent *)self)->relevance_score;
}
static void *content_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone; return content_dup(self, 0);
}
static void *content_mutable_copy(void *self, void *sel, void *zone) {
    (void)sel; (void)zone; return content_dup(self, 1);
}
static void content_dealloc(void *self, void *sel) {
    (void)sel;
    content_clear(self);
}
/* UNMutableNotificationContent setters */
#define CONTENT_STRING_SETTER(name, field)                               \
    static void name(void *self, void *sel, void *value) {               \
        (void)sel;                                                       \
        set_string_field(&((InaUNContent *)self)->field, value);         \
    }
CONTENT_STRING_SETTER(mutcontent_set_title, title)
CONTENT_STRING_SETTER(mutcontent_set_subtitle, subtitle)
CONTENT_STRING_SETTER(mutcontent_set_body, body)
CONTENT_STRING_SETTER(mutcontent_set_category_id, category_id)
CONTENT_STRING_SETTER(mutcontent_set_thread_id, thread_id)
CONTENT_STRING_SETTER(mutcontent_set_launch_image, launch_image)
CONTENT_STRING_SETTER(mutcontent_set_summary_argument, summary_argument)
CONTENT_STRING_SETTER(mutcontent_set_target_content_id, target_content_id)
#undef CONTENT_STRING_SETTER
#define CONTENT_OBJ_SETTER(name, field)                                  \
    static void name(void *self, void *sel, void *value) {               \
        (void)sel; set_obj(&((InaUNContent *)self)->field, value);       \
    }
CONTENT_OBJ_SETTER(mutcontent_set_badge, badge)
CONTENT_OBJ_SETTER(mutcontent_set_sound, sound)
CONTENT_OBJ_SETTER(mutcontent_set_user_info, user_info)
CONTENT_OBJ_SETTER(mutcontent_set_attachments, attachments)
#undef CONTENT_OBJ_SETTER
static void mutcontent_set_summary_count(void *self, void *sel,
                                         unsigned long count) {
    (void)sel;
    ((InaUNContent *)self)->summary_argument_count = count;
}
static void mutcontent_set_interruption(void *self, void *sel, long level) {
    (void)sel; ((InaUNContent *)self)->interruption_level = level;
}
static void mutcontent_set_relevance(void *self, void *sel, double score) {
    (void)sel; ((InaUNContent *)self)->relevance_score = score;
}

/* ---------------- triggers ---------------- */
static int trigger_repeats(void *self, void *sel) {
    (void)sel; return ((InaUNTrigger *)self)->repeats;
}
static void trigger_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaUNTrigger *)self)->date_components);
}
static void *time_trigger_with(InaClass *cls, void *sel, double interval,
                               int repeats) {
    (void)cls; (void)sel;
    if (!(interval > 0.0)) return NULL; /* also rejects NaN */
    InaUNTrigger *t =
        ina_alloc_object(&ina_def_UNTimeIntervalNotificationTrigger.cls);
    if (!t) return NULL;
    t->repeats = repeats;
    t->time_interval = interval;
    return t;
}
static double time_trigger_interval(void *self, void *sel) {
    (void)sel; return ((InaUNTrigger *)self)->time_interval;
}
static void *calendar_trigger_with(InaClass *cls, void *sel,
                                   void *components, int repeats) {
    (void)cls; (void)sel;
    InaUNTrigger *t =
        ina_alloc_object(&ina_def_UNCalendarNotificationTrigger.cls);
    if (!t) return NULL;
    t->repeats = repeats;
    set_obj(&t->date_components, components);
    return t;
}
static void *calendar_trigger_components(void *self, void *sel) {
    (void)sel; return ((InaUNTrigger *)self)->date_components;
}

/* ---------------- UNNotificationRequest ---------------- */
static void *request_with(InaClass *cls, void *sel, void *identifier,
                          void *content, void *trigger) {
    (void)cls; (void)sel;
    if (!valid_identifier(identifier) || !content) return NULL;
    InaUNRequest *r = ina_alloc_object(&ina_def_UNNotificationRequest.cls);
    if (!r) return NULL;
    r->identifier = copy_str_obj(identifier);
    if (ina_is_kind_of(content, &ina_def_UNNotificationContent.cls)) {
        r->content = content_dup(content, 0);
    } else {
        set_obj(&r->content, content);
    }
    set_obj(&r->trigger, trigger);
    return r;
}
static void *request_identifier(void *self, void *sel) {
    (void)sel; return ((InaUNRequest *)self)->identifier;
}
static void *request_content(void *self, void *sel) {
    (void)sel; return ((InaUNRequest *)self)->content;
}
static void *request_trigger(void *self, void *sel) {
    (void)sel; return ((InaUNRequest *)self)->trigger;
}
static void request_dealloc(void *self, void *sel) {
    (void)sel;
    InaUNRequest *r = self;
    release_obj(r->identifier);
    release_obj(r->content);
    release_obj(r->trigger);
}

/* ---------------- UNNotification / response ---------------- */
static void *notification_init(void *self, void *sel) {
    (void)sel;
    InaUNNotification *n = self;
    release_obj(n->date); n->date = NULL;
    release_obj(n->request); n->request = NULL;
    release_obj(n->action_id); n->action_id = NULL;
    return self;
}
static void *notification_date(void *self, void *sel) {
    (void)sel; return ((InaUNNotification *)self)->date;
}
static void *notification_request(void *self, void *sel) {
    (void)sel; return ((InaUNNotification *)self)->request;
}
static void *response_notification(void *self, void *sel) {
    (void)sel;
    /* The request slot doubles as the notification slot here; both
       are always NULL unless a guest built the object itself. */
    return ((InaUNNotification *)self)->request;
}
static void *response_action_id(void *self, void *sel) {
    (void)sel; return ((InaUNNotification *)self)->action_id;
}
static void notification_dealloc(void *self, void *sel) {
    (void)sel;
    InaUNNotification *n = self;
    release_obj(n->date);
    release_obj(n->request);
    release_obj(n->action_id);
}

/* ---------------- action / category ---------------- */
static void *action_with(InaClass *cls, void *sel, void *identifier,
                         void *title, unsigned long options) {
    (void)cls; (void)sel;
    if (!valid_identifier(identifier)) return NULL;
    InaUNActionCategory *a =
        ina_alloc_object(&ina_def_UNNotificationAction.cls);
    if (!a) return NULL;
    a->identifier = copy_str_obj(identifier);
    a->title = is_string_obj(title) ? copy_str_obj(title) : new_str("");
    a->options = options;
    return a;
}
static void *category_with(InaClass *cls, void *sel, void *identifier,
                           void *actions, void *intent_ids,
                           unsigned long options) {
    (void)cls; (void)sel;
    if (!valid_identifier(identifier)) return NULL;
    InaUNActionCategory *c =
        ina_alloc_object(&ina_def_UNNotificationCategory.cls);
    if (!c) return NULL;
    c->identifier = copy_str_obj(identifier);
    set_obj(&c->actions, actions);
    set_obj(&c->intent_ids, intent_ids);
    c->options = options;
    return c;
}
static void *action_category_identifier(void *self, void *sel) {
    (void)sel; return ((InaUNActionCategory *)self)->identifier;
}
static void *action_title(void *self, void *sel) {
    (void)sel; return ((InaUNActionCategory *)self)->title;
}
static void *category_actions(void *self, void *sel) {
    (void)sel; return ((InaUNActionCategory *)self)->actions;
}
static void *category_intent_ids(void *self, void *sel) {
    (void)sel; return ((InaUNActionCategory *)self)->intent_ids;
}
static unsigned long action_category_options(void *self, void *sel) {
    (void)sel; return ((InaUNActionCategory *)self)->options;
}
static void action_category_dealloc(void *self, void *sel) {
    (void)sel;
    InaUNActionCategory *a = self;
    release_obj(a->identifier);
    release_obj(a->title);
    release_obj(a->actions);
    release_obj(a->intent_ids);
}

/* ---------------- UNUserNotificationCenter ---------------- */
static pthread_mutex_t un_lock = PTHREAD_MUTEX_INITIALIZER;
static InaUNCenter *un_singleton;
static int un_warned_no_delivery;

static void center_clear(InaUNCenter *c) {
    c->delegate = NULL;
    release_obj(c->categories); c->categories = NULL;
    for (long i = 0; i < c->pending_count; i++) release_obj(c->pending[i]);
    free(c->pending); c->pending = NULL;
    c->pending_count = c->pending_cap = 0;
    c->auth_options = 0;
    c->auth_status = AUTH_NOT_DETERMINED;
}
static void *center_init(void *self, void *sel) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    center_clear(c);
    c->categories = ina_nsarray_new(NULL, 0);
    pthread_mutex_unlock(&un_lock);
    return self;
}
static void *center_current(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    pthread_mutex_lock(&un_lock);
    if (!un_singleton) {
        un_singleton =
            ina_alloc_object(&ina_def_UNUserNotificationCenter.cls);
        if (un_singleton) {
            un_singleton->auth_status = AUTH_NOT_DETERMINED;
            un_singleton->categories = ina_nsarray_new(NULL, 0);
            make_immortal(un_singleton);
        }
    }
    void *result = un_singleton;
    pthread_mutex_unlock(&un_lock);
    return result;
}
static void *center_delegate(void *self, void *sel) {
    (void)sel; return ((InaUNCenter *)self)->delegate;
}
static void center_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaUNCenter *)self)->delegate = delegate; /* assign, never called */
}
static void center_request_authorization(void *self, void *sel,
                                         unsigned long options,
                                         void *handler) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    int granted = options != 0;
    if (granted) {
        c->auth_options |= options;
        unsigned long visible = OPT_BADGE | OPT_SOUND | OPT_ALERT |
                                OPT_CRITICAL;
        c->auth_status = (c->auth_options & visible)
                             ? AUTH_AUTHORIZED
                             : AUTH_PROVISIONAL;
    }
    pthread_mutex_unlock(&un_lock);
    invoke_bool_error_block(handler, granted, NULL);
}
static void center_get_settings(void *self, void *sel, void *handler) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    void *settings = settings_snapshot(c->auth_status, c->auth_options);
    pthread_mutex_unlock(&un_lock);
    invoke_id_block(handler, settings);
    release_obj(settings);
}
/* Caller holds un_lock. */
static long center_pending_index(InaUNCenter *c, const char *identifier) {
    for (long i = 0; i < c->pending_count; i++) {
        InaUNRequest *r = c->pending[i];
        if (r->identifier &&
            !strcmp(ina_nsstring_utf8(r->identifier), identifier))
            return i;
    }
    return -1;
}
static void center_pending_remove_at(InaUNCenter *c, long index) {
    release_obj(c->pending[index]);
    memmove(&c->pending[index], &c->pending[index + 1],
            (size_t)(c->pending_count - index - 1) * sizeof(void *));
    c->pending_count--;
}
static void center_add_request(void *self, void *sel, void *request,
                               void *handler) {
    (void)sel;
    InaUNCenter *c = self;
    void *error = NULL;
    int warn = 0;
    pthread_mutex_lock(&un_lock);
    if (!request ||
        !ina_is_kind_of(request, &ina_def_UNNotificationRequest.cls) ||
        !valid_identifier(((InaUNRequest *)request)->identifier) ||
        !((InaUNRequest *)request)->content) {
        error = make_error(UNErrorDomain, 0,
                           "Notification request is invalid.");
    } else if (c->auth_status != AUTH_AUTHORIZED &&
               c->auth_status != AUTH_PROVISIONAL) {
        error = make_error(UNErrorDomain, 1,
                           "Notifications are not authorized "
                           "(local bookkeeping only; no system prompt "
                           "exists in this runtime).");
    } else {
        const char *identifier =
            ina_nsstring_utf8(((InaUNRequest *)request)->identifier);
        long existing = center_pending_index(c, identifier);
        if (existing >= 0) center_pending_remove_at(c, existing);
        while (c->pending_count >= INA_UN_MAX_PENDING)
            center_pending_remove_at(c, 0); /* oldest dropped */
        if (c->pending_count == c->pending_cap) {
            c->pending_cap = c->pending_cap ? c->pending_cap * 2 : 8;
            c->pending = realloc(c->pending,
                                 (size_t)c->pending_cap * sizeof(void *));
        }
        c->pending[c->pending_count++] = retain_obj(request);
        if (!un_warned_no_delivery) {
            un_warned_no_delivery = 1;
            warn = 1;
        }
    }
    pthread_mutex_unlock(&un_lock);
    if (warn)
        fprintf(stderr, "[ina] UNUserNotificationCenter: request stored "
                        "in the local pending list only; notifications "
                        "are never delivered in this runtime\n");
    invoke_id_block(handler, error);
    release_obj(error);
}
static void center_get_pending(void *self, void *sel, void *handler) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    void *array = ina_nsarray_new(c->pending, c->pending_count);
    pthread_mutex_unlock(&un_lock);
    invoke_id_block(handler, array);
    release_obj(array);
}
static void center_remove_pending(void *self, void *sel, void *identifiers) {
    (void)sel;
    InaUNCenter *c = self;
    unsigned long count = array_count(identifiers);
    pthread_mutex_lock(&un_lock);
    for (unsigned long i = 0; i < count; i++) {
        void *identifier = array_at(identifiers, i);
        if (!is_string_obj(identifier)) continue;
        long index =
            center_pending_index(c, ina_nsstring_utf8(identifier));
        if (index >= 0) center_pending_remove_at(c, index);
    }
    pthread_mutex_unlock(&un_lock);
}
static void center_remove_all_pending(void *self, void *sel) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    while (c->pending_count > 0)
        center_pending_remove_at(c, c->pending_count - 1);
    pthread_mutex_unlock(&un_lock);
}
static void center_get_delivered(void *self, void *sel, void *handler) {
    (void)self; (void)sel;
    void *array = ina_nsarray_new(NULL, 0); /* nothing is ever delivered */
    invoke_id_block(handler, array);
    release_obj(array);
}
static void center_remove_delivered(void *self, void *sel, void *ids) {
    (void)self; (void)sel; (void)ids; /* delivered list is always empty */
}
static void center_remove_all_delivered(void *self, void *sel) {
    (void)self; (void)sel;
}
static void center_set_categories(void *self, void *sel, void *categories) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    set_obj(&c->categories, categories);
    pthread_mutex_unlock(&un_lock);
}
static void center_get_categories(void *self, void *sel, void *handler) {
    (void)sel;
    InaUNCenter *c = self;
    pthread_mutex_lock(&un_lock);
    void *categories = retain_obj(c->categories);
    pthread_mutex_unlock(&un_lock);
    invoke_id_block(handler, categories);
    release_obj(categories);
}
static void center_dealloc(void *self, void *sel) {
    (void)sel;
    pthread_mutex_lock(&un_lock);
    center_clear(self);
    pthread_mutex_unlock(&un_lock);
}

/* ---------------- BGTaskRequest ---------------- */
static void *bg_request_init(void *self, void *sel) {
    (void)sel;
    InaBGRequest *r = self;
    release_obj(r->identifier); r->identifier = NULL;
    release_obj(r->earliest_begin); r->earliest_begin = NULL;
    r->requires_network = 0;
    r->requires_power = 0;
    return self;
}
static void *bg_request_init_with_id(void *self, void *sel, void *identifier) {
    bg_request_init(self, sel);
    InaBGRequest *r = self;
    if (is_string_obj(identifier)) r->identifier = copy_str_obj(identifier);
    return self;
}
static void *bg_request_identifier(void *self, void *sel) {
    (void)sel; return ((InaBGRequest *)self)->identifier;
}
static void *bg_request_earliest(void *self, void *sel) {
    (void)sel; return ((InaBGRequest *)self)->earliest_begin;
}
static void bg_request_set_earliest(void *self, void *sel, void *date) {
    (void)sel;
    set_obj(&((InaBGRequest *)self)->earliest_begin, date);
}
static int bg_processing_requires_network(void *self, void *sel) {
    (void)sel; return ((InaBGRequest *)self)->requires_network;
}
static void bg_processing_set_network(void *self, void *sel, int requires) {
    (void)sel; ((InaBGRequest *)self)->requires_network = requires;
}
static int bg_processing_requires_power(void *self, void *sel) {
    (void)sel; return ((InaBGRequest *)self)->requires_power;
}
static void bg_processing_set_power(void *self, void *sel, int requires) {
    (void)sel; ((InaBGRequest *)self)->requires_power = requires;
}
static void bg_request_dealloc(void *self, void *sel) {
    (void)sel;
    InaBGRequest *r = self;
    release_obj(r->identifier);
    release_obj(r->earliest_begin);
}

/* ---------------- BGTask ---------------- */
static void *bg_task_init(void *self, void *sel) {
    (void)sel;
    InaBGTask *t = self;
    release_obj(t->identifier); t->identifier = NULL;
    nb_block_release(t->expiration); t->expiration = NULL;
    t->completed = 0;
    t->success = 0;
    return self;
}
static void *bg_task_identifier(void *self, void *sel) {
    (void)sel; return ((InaBGTask *)self)->identifier;
}
static void *bg_task_expiration(void *self, void *sel) {
    (void)sel; return ((InaBGTask *)self)->expiration;
}
static void bg_task_set_expiration(void *self, void *sel, void *handler) {
    (void)sel;
    InaBGTask *t = self;
    void *copy = nb_block_copy(handler);
    nb_block_release(t->expiration);
    t->expiration = copy;
}
static void bg_task_completed(void *self, void *sel, int success) {
    (void)sel;
    InaBGTask *t = self;
    t->completed = 1;   /* recorded only; nothing is waiting on it */
    t->success = success;
}
static void bg_task_dealloc(void *self, void *sel) {
    (void)sel;
    InaBGTask *t = self;
    release_obj(t->identifier);
    nb_block_release(t->expiration);
}

/* ---------------- BGTaskScheduler ---------------- */
static pthread_mutex_t bg_lock = PTHREAD_MUTEX_INITIALIZER;
static InaBGScheduler *bg_singleton;
static int bg_warned_no_background;

static void scheduler_clear(InaBGScheduler *s) {
    for (long i = 0; i < s->registration_count; i++) {
        free(s->registrations[i].identifier);
        nb_block_release(s->registrations[i].handler);
    }
    free(s->registrations); s->registrations = NULL;
    s->registration_count = s->registration_cap = 0;
    for (long i = 0; i < s->pending_count; i++) release_obj(s->pending[i]);
    free(s->pending); s->pending = NULL;
    s->pending_count = s->pending_cap = 0;
}
static void *scheduler_init(void *self, void *sel) {
    (void)sel;
    pthread_mutex_lock(&bg_lock);
    scheduler_clear(self);
    pthread_mutex_unlock(&bg_lock);
    return self;
}
static void *scheduler_shared(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    pthread_mutex_lock(&bg_lock);
    if (!bg_singleton) {
        bg_singleton = ina_alloc_object(&ina_def_BGTaskScheduler.cls);
        if (bg_singleton) make_immortal(bg_singleton);
    }
    void *result = bg_singleton;
    pthread_mutex_unlock(&bg_lock);
    return result;
}
/* Caller holds bg_lock. */
static long scheduler_registration_index(InaBGScheduler *s,
                                         const char *identifier) {
    for (long i = 0; i < s->registration_count; i++)
        if (!strcmp(s->registrations[i].identifier, identifier)) return i;
    return -1;
}
static long scheduler_pending_index(InaBGScheduler *s,
                                    const char *identifier) {
    for (long i = 0; i < s->pending_count; i++) {
        InaBGRequest *r = s->pending[i];
        if (r->identifier &&
            !strcmp(ina_nsstring_utf8(r->identifier), identifier))
            return i;
    }
    return -1;
}
static void scheduler_pending_remove_at(InaBGScheduler *s, long index) {
    release_obj(s->pending[index]);
    memmove(&s->pending[index], &s->pending[index + 1],
            (size_t)(s->pending_count - index - 1) * sizeof(void *));
    s->pending_count--;
}
static int scheduler_register(void *self, void *sel, void *identifier,
                              void *queue, void *handler) {
    (void)sel;
    if (!valid_identifier(identifier) || !handler) return 0;
    InaBGScheduler *s = self;
    const char *name = ina_nsstring_utf8(identifier);
    pthread_mutex_lock(&bg_lock);
    int ok = scheduler_registration_index(s, name) < 0 &&
             s->registration_count < INA_BG_MAX_REGISTERED;
    if (ok) {
        if (s->registration_count == s->registration_cap) {
            s->registration_cap =
                s->registration_cap ? s->registration_cap * 2 : 8;
            s->registrations =
                realloc(s->registrations,
                        (size_t)s->registration_cap *
                            sizeof(struct InaBGRegistration));
        }
        struct InaBGRegistration *reg =
            &s->registrations[s->registration_count++];
        reg->identifier = strdup(name);
        reg->queue = queue; /* stored, ignored */
        reg->handler = nb_block_copy(handler); /* stored, never invoked */
    }
    pthread_mutex_unlock(&bg_lock);
    return ok;
}
static int scheduler_submit(void *self, void *sel, void *request,
                            void **error) {
    (void)sel;
    if (error) *error = NULL;
    InaBGScheduler *s = self;
    int warn = 0;
    pthread_mutex_lock(&bg_lock);
    if (!request ||
        !ina_is_kind_of(request, &ina_def_BGTaskRequest.cls) ||
        !valid_identifier(((InaBGRequest *)request)->identifier)) {
        if (error)
            *error = make_error(BGTaskSchedulerErrorDomain, 3,
                                "Task request is invalid.");
        pthread_mutex_unlock(&bg_lock);
        return 0;
    }
    const char *identifier =
        ina_nsstring_utf8(((InaBGRequest *)request)->identifier);
    if (scheduler_registration_index(s, identifier) < 0) {
        if (error)
            *error = make_error(
                BGTaskSchedulerErrorDomain, 3,
                "Task identifier was never registered with "
                "registerForTaskWithIdentifier:usingQueue:launchHandler:.");
        pthread_mutex_unlock(&bg_lock);
        return 0;
    }
    long existing = scheduler_pending_index(s, identifier);
    if (existing < 0 && s->pending_count >= INA_BG_MAX_PENDING) {
        if (error)
            *error = make_error(BGTaskSchedulerErrorDomain, 2,
                                "Too many pending task requests.");
        pthread_mutex_unlock(&bg_lock);
        return 0;
    }
    if (existing >= 0) scheduler_pending_remove_at(s, existing);
    if (s->pending_count == s->pending_cap) {
        s->pending_cap = s->pending_cap ? s->pending_cap * 2 : 8;
        s->pending = realloc(s->pending,
                             (size_t)s->pending_cap * sizeof(void *));
    }
    s->pending[s->pending_count++] = retain_obj(request);
    if (!bg_warned_no_background) {
        bg_warned_no_background = 1;
        warn = 1;
    }
    pthread_mutex_unlock(&bg_lock);
    if (warn)
        fprintf(stderr, "[ina] BGTaskScheduler: task request recorded "
                        "only; background execution is not supported "
                        "and the launch handler will not run\n");
    return 1;
}
static void scheduler_cancel(void *self, void *sel, void *identifier) {
    (void)sel;
    if (!is_string_obj(identifier)) return;
    InaBGScheduler *s = self;
    pthread_mutex_lock(&bg_lock);
    long index =
        scheduler_pending_index(s, ina_nsstring_utf8(identifier));
    if (index >= 0) scheduler_pending_remove_at(s, index);
    pthread_mutex_unlock(&bg_lock);
}
static void scheduler_cancel_all(void *self, void *sel) {
    (void)sel;
    InaBGScheduler *s = self;
    pthread_mutex_lock(&bg_lock);
    while (s->pending_count > 0)
        scheduler_pending_remove_at(s, s->pending_count - 1);
    pthread_mutex_unlock(&bg_lock);
}
static void scheduler_get_pending(void *self, void *sel, void *handler) {
    (void)sel;
    InaBGScheduler *s = self;
    pthread_mutex_lock(&bg_lock);
    void *array = ina_nsarray_new(s->pending, s->pending_count);
    pthread_mutex_unlock(&bg_lock);
    invoke_id_block(handler, array);
    release_obj(array);
}
static void scheduler_dealloc(void *self, void *sel) {
    (void)sel;
    pthread_mutex_lock(&bg_lock);
    scheduler_clear(self);
    pthread_mutex_unlock(&bg_lock);
}

/* ---------------- host probes ---------------- */
int ina_notify_bg_background_execution_supported(void) { return 0; }
long ina_notify_pending_count(void) {
    pthread_mutex_lock(&un_lock);
    long count = un_singleton ? un_singleton->pending_count : 0;
    pthread_mutex_unlock(&un_lock);
    return count;
}
long ina_notify_authorization_status(void) {
    pthread_mutex_lock(&un_lock);
    long status = un_singleton ? un_singleton->auth_status
                               : AUTH_NOT_DETERMINED;
    pthread_mutex_unlock(&un_lock);
    return status;
}
long ina_bg_registered_count(void) {
    pthread_mutex_lock(&bg_lock);
    long count = bg_singleton ? bg_singleton->registration_count : 0;
    pthread_mutex_unlock(&bg_lock);
    return count;
}
long ina_bg_pending_count(void) {
    pthread_mutex_lock(&bg_lock);
    long count = bg_singleton ? bg_singleton->pending_count : 0;
    pthread_mutex_unlock(&bg_lock);
    return count;
}

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}

static const InaHostMethod unsettings_methods[] = {
    {"init", "@16@0:8", (void *)settings_init},
    {"authorizationStatus", "q16@0:8", (void *)settings_auth_status},
    {"soundSetting", "q16@0:8", (void *)settings_sound},
    {"badgeSetting", "q16@0:8", (void *)settings_badge},
    {"alertSetting", "q16@0:8", (void *)settings_alert},
    {"notificationCenterSetting", "q16@0:8", (void *)settings_nc},
    {"lockScreenSetting", "q16@0:8", (void *)settings_lock},
    {"carPlaySetting", "q16@0:8", (void *)settings_carplay},
    {"criticalAlertSetting", "q16@0:8", (void *)settings_critical},
    {"announcementSetting", "q16@0:8", (void *)settings_announcement},
    {"timeSensitiveSetting", "q16@0:8", (void *)settings_time_sensitive},
    {"alertStyle", "q16@0:8", (void *)settings_alert_style},
    {"showPreviewsSetting", "q16@0:8", (void *)settings_previews},
};
InaHostClassDef ina_def_UNNotificationSettings = {
    .methods = METHODS(unsettings_methods), .class_methods = NO_METHODS,
    .name = "UNNotificationSettings", .super_name = "NSObject",
    .instance_size = sizeof(InaUNSettings),
};

static const InaHostMethod unsound_methods[] = {
    {"dealloc", "v16@0:8", (void *)sound_dealloc},
};
static const InaHostMethod unsound_class_methods[] = {
    {"defaultSound", "@16@0:8", (void *)sound_default},
    {"soundNamed:", "@24@0:8@16", (void *)sound_named},
    {"defaultCriticalSound", "@16@0:8", (void *)sound_default_critical},
    {"defaultCriticalSoundWithAudioVolume:", "@20@0:8f16",
     (void *)sound_default_critical_volume},
    {"criticalSoundNamed:", "@24@0:8@16", (void *)sound_critical_named},
    {"criticalSoundNamed:withAudioVolume:", "@28@0:8@16f24",
     (void *)sound_critical_named_volume},
};
InaHostClassDef ina_def_UNNotificationSound = {
    .methods = METHODS(unsound_methods),
    .class_methods = METHODS(unsound_class_methods),
    .name = "UNNotificationSound", .super_name = "NSObject",
    .instance_size = sizeof(InaUNSound),
};

static const InaHostMethod unattachment_methods[] = {
    {"identifier", "@16@0:8", (void *)attachment_identifier},
    {"URL", "@16@0:8", (void *)attachment_url},
    {"dealloc", "v16@0:8", (void *)attachment_dealloc},
};
static const InaHostMethod unattachment_class_methods[] = {
    {"attachmentWithIdentifier:URL:options:error:",
     "@48@0:8@16@24@32^@40", (void *)attachment_with},
};
InaHostClassDef ina_def_UNNotificationAttachment = {
    .methods = METHODS(unattachment_methods),
    .class_methods = METHODS(unattachment_class_methods),
    .name = "UNNotificationAttachment", .super_name = "NSObject",
    .instance_size = sizeof(InaUNAttachment),
};

static const InaHostMethod uncontent_methods[] = {
    {"init", "@16@0:8", (void *)content_init},
    {"title", "@16@0:8", (void *)content_title},
    {"subtitle", "@16@0:8", (void *)content_subtitle},
    {"body", "@16@0:8", (void *)content_body},
    {"badge", "@16@0:8", (void *)content_badge},
    {"sound", "@16@0:8", (void *)content_sound},
    {"userInfo", "@16@0:8", (void *)content_user_info},
    {"attachments", "@16@0:8", (void *)content_attachments},
    {"categoryIdentifier", "@16@0:8", (void *)content_category_id},
    {"threadIdentifier", "@16@0:8", (void *)content_thread_id},
    {"launchImageName", "@16@0:8", (void *)content_launch_image},
    {"summaryArgument", "@16@0:8", (void *)content_summary_argument},
    {"summaryArgumentCount", "Q16@0:8", (void *)content_summary_count},
    {"targetContentIdentifier", "@16@0:8",
     (void *)content_target_content_id},
    {"interruptionLevel", "q16@0:8", (void *)content_interruption},
    {"relevanceScore", "d16@0:8", (void *)content_relevance},
    {"copyWithZone:", "@24@0:8^v16", (void *)content_copy},
    {"mutableCopyWithZone:", "@24@0:8^v16", (void *)content_mutable_copy},
    {"copy", "@16@0:8", (void *)content_copy},
    {"mutableCopy", "@16@0:8", (void *)content_mutable_copy},
    {"dealloc", "v16@0:8", (void *)content_dealloc},
};
InaHostClassDef ina_def_UNNotificationContent = {
    .methods = METHODS(uncontent_methods), .class_methods = NO_METHODS,
    .name = "UNNotificationContent", .super_name = "NSObject",
    .instance_size = sizeof(InaUNContent),
};
static const InaHostMethod unmutcontent_methods[] = {
    {"setTitle:", "v24@0:8@16", (void *)mutcontent_set_title},
    {"setSubtitle:", "v24@0:8@16", (void *)mutcontent_set_subtitle},
    {"setBody:", "v24@0:8@16", (void *)mutcontent_set_body},
    {"setBadge:", "v24@0:8@16", (void *)mutcontent_set_badge},
    {"setSound:", "v24@0:8@16", (void *)mutcontent_set_sound},
    {"setUserInfo:", "v24@0:8@16", (void *)mutcontent_set_user_info},
    {"setAttachments:", "v24@0:8@16", (void *)mutcontent_set_attachments},
    {"setCategoryIdentifier:", "v24@0:8@16",
     (void *)mutcontent_set_category_id},
    {"setThreadIdentifier:", "v24@0:8@16",
     (void *)mutcontent_set_thread_id},
    {"setLaunchImageName:", "v24@0:8@16",
     (void *)mutcontent_set_launch_image},
    {"setSummaryArgument:", "v24@0:8@16",
     (void *)mutcontent_set_summary_argument},
    {"setSummaryArgumentCount:", "v24@0:8Q16",
     (void *)mutcontent_set_summary_count},
    {"setTargetContentIdentifier:", "v24@0:8@16",
     (void *)mutcontent_set_target_content_id},
    {"setInterruptionLevel:", "v24@0:8q16",
     (void *)mutcontent_set_interruption},
    {"setRelevanceScore:", "v24@0:8d16", (void *)mutcontent_set_relevance},
};
InaHostClassDef ina_def_UNMutableNotificationContent = {
    .methods = METHODS(unmutcontent_methods), .class_methods = NO_METHODS,
    .name = "UNMutableNotificationContent",
    .super_name = "UNNotificationContent",
    .instance_size = sizeof(InaUNContent),
};

static const InaHostMethod untrigger_methods[] = {
    {"repeats", "B16@0:8", (void *)trigger_repeats},
    {"dealloc", "v16@0:8", (void *)trigger_dealloc},
};
InaHostClassDef ina_def_UNNotificationTrigger = {
    .methods = METHODS(untrigger_methods), .class_methods = NO_METHODS,
    .name = "UNNotificationTrigger", .super_name = "NSObject",
    .instance_size = sizeof(InaUNTrigger),
};
static const InaHostMethod untimetrigger_methods[] = {
    {"timeInterval", "d16@0:8", (void *)time_trigger_interval},
};
static const InaHostMethod untimetrigger_class_methods[] = {
    {"triggerWithTimeInterval:repeats:", "@32@0:8d16B24",
     (void *)time_trigger_with},
};
InaHostClassDef ina_def_UNTimeIntervalNotificationTrigger = {
    .methods = METHODS(untimetrigger_methods),
    .class_methods = METHODS(untimetrigger_class_methods),
    .name = "UNTimeIntervalNotificationTrigger",
    .super_name = "UNNotificationTrigger",
    .instance_size = sizeof(InaUNTrigger),
};
static const InaHostMethod uncaltrigger_methods[] = {
    {"dateComponents", "@16@0:8", (void *)calendar_trigger_components},
};
static const InaHostMethod uncaltrigger_class_methods[] = {
    {"triggerWithDateMatchingComponents:repeats:", "@32@0:8@16B24",
     (void *)calendar_trigger_with},
};
InaHostClassDef ina_def_UNCalendarNotificationTrigger = {
    .methods = METHODS(uncaltrigger_methods),
    .class_methods = METHODS(uncaltrigger_class_methods),
    .name = "UNCalendarNotificationTrigger",
    .super_name = "UNNotificationTrigger",
    .instance_size = sizeof(InaUNTrigger),
};

static const InaHostMethod unrequest_methods[] = {
    {"identifier", "@16@0:8", (void *)request_identifier},
    {"content", "@16@0:8", (void *)request_content},
    {"trigger", "@16@0:8", (void *)request_trigger},
    {"dealloc", "v16@0:8", (void *)request_dealloc},
};
static const InaHostMethod unrequest_class_methods[] = {
    {"requestWithIdentifier:content:trigger:", "@40@0:8@16@24@32",
     (void *)request_with},
};
InaHostClassDef ina_def_UNNotificationRequest = {
    .methods = METHODS(unrequest_methods),
    .class_methods = METHODS(unrequest_class_methods),
    .name = "UNNotificationRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaUNRequest),
};

static const InaHostMethod unnotification_methods[] = {
    {"init", "@16@0:8", (void *)notification_init},
    {"date", "@16@0:8", (void *)notification_date},
    {"request", "@16@0:8", (void *)notification_request},
    {"dealloc", "v16@0:8", (void *)notification_dealloc},
};
InaHostClassDef ina_def_UNNotification = {
    .methods = METHODS(unnotification_methods), .class_methods = NO_METHODS,
    .name = "UNNotification", .super_name = "NSObject",
    .instance_size = sizeof(InaUNNotification),
};
static const InaHostMethod unresponse_methods[] = {
    {"init", "@16@0:8", (void *)notification_init},
    {"notification", "@16@0:8", (void *)response_notification},
    {"actionIdentifier", "@16@0:8", (void *)response_action_id},
    {"dealloc", "v16@0:8", (void *)notification_dealloc},
};
InaHostClassDef ina_def_UNNotificationResponse = {
    .methods = METHODS(unresponse_methods), .class_methods = NO_METHODS,
    .name = "UNNotificationResponse", .super_name = "NSObject",
    .instance_size = sizeof(InaUNNotification),
};

static const InaHostMethod unaction_methods[] = {
    {"identifier", "@16@0:8", (void *)action_category_identifier},
    {"title", "@16@0:8", (void *)action_title},
    {"options", "Q16@0:8", (void *)action_category_options},
    {"dealloc", "v16@0:8", (void *)action_category_dealloc},
};
static const InaHostMethod unaction_class_methods[] = {
    {"actionWithIdentifier:title:options:", "@40@0:8@16@24Q32",
     (void *)action_with},
};
InaHostClassDef ina_def_UNNotificationAction = {
    .methods = METHODS(unaction_methods),
    .class_methods = METHODS(unaction_class_methods),
    .name = "UNNotificationAction", .super_name = "NSObject",
    .instance_size = sizeof(InaUNActionCategory),
};
static const InaHostMethod uncategory_methods[] = {
    {"identifier", "@16@0:8", (void *)action_category_identifier},
    {"actions", "@16@0:8", (void *)category_actions},
    {"intentIdentifiers", "@16@0:8", (void *)category_intent_ids},
    {"options", "Q16@0:8", (void *)action_category_options},
    {"dealloc", "v16@0:8", (void *)action_category_dealloc},
};
static const InaHostMethod uncategory_class_methods[] = {
    {"categoryWithIdentifier:actions:intentIdentifiers:options:",
     "@48@0:8@16@24@32Q40", (void *)category_with},
};
InaHostClassDef ina_def_UNNotificationCategory = {
    .methods = METHODS(uncategory_methods),
    .class_methods = METHODS(uncategory_class_methods),
    .name = "UNNotificationCategory", .super_name = "NSObject",
    .instance_size = sizeof(InaUNActionCategory),
};

static const InaHostMethod uncenter_methods[] = {
    {"init", "@16@0:8", (void *)center_init},
    {"delegate", "@16@0:8", (void *)center_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)center_set_delegate},
    {"requestAuthorizationWithOptions:completionHandler:",
     "v32@0:8Q16@?24", (void *)center_request_authorization},
    {"getNotificationSettingsWithCompletionHandler:", "v24@0:8@?16",
     (void *)center_get_settings},
    {"addNotificationRequest:withCompletionHandler:", "v32@0:8@16@?24",
     (void *)center_add_request},
    {"getPendingNotificationRequestsWithCompletionHandler:", "v24@0:8@?16",
     (void *)center_get_pending},
    {"removePendingNotificationRequestsWithIdentifiers:", "v24@0:8@16",
     (void *)center_remove_pending},
    {"removeAllPendingNotificationRequests", "v16@0:8",
     (void *)center_remove_all_pending},
    {"getDeliveredNotificationsWithCompletionHandler:", "v24@0:8@?16",
     (void *)center_get_delivered},
    {"removeDeliveredNotificationsWithIdentifiers:", "v24@0:8@16",
     (void *)center_remove_delivered},
    {"removeAllDeliveredNotifications", "v16@0:8",
     (void *)center_remove_all_delivered},
    {"setNotificationCategories:", "v24@0:8@16",
     (void *)center_set_categories},
    {"getNotificationCategoriesWithCompletionHandler:", "v24@0:8@?16",
     (void *)center_get_categories},
    {"dealloc", "v16@0:8", (void *)center_dealloc},
};
static const InaHostMethod uncenter_class_methods[] = {
    {"currentNotificationCenter", "@16@0:8", (void *)center_current},
};
InaHostClassDef ina_def_UNUserNotificationCenter = {
    .methods = METHODS(uncenter_methods),
    .class_methods = METHODS(uncenter_class_methods),
    .name = "UNUserNotificationCenter", .super_name = "NSObject",
    .instance_size = sizeof(InaUNCenter),
};

static const InaHostMethod bgrequest_methods[] = {
    {"init", "@16@0:8", (void *)bg_request_init},
    {"initWithIdentifier:", "@24@0:8@16", (void *)bg_request_init_with_id},
    {"identifier", "@16@0:8", (void *)bg_request_identifier},
    {"earliestBeginDate", "@16@0:8", (void *)bg_request_earliest},
    {"setEarliestBeginDate:", "v24@0:8@16", (void *)bg_request_set_earliest},
    {"dealloc", "v16@0:8", (void *)bg_request_dealloc},
};
InaHostClassDef ina_def_BGTaskRequest = {
    .methods = METHODS(bgrequest_methods), .class_methods = NO_METHODS,
    .name = "BGTaskRequest", .super_name = "NSObject",
    .instance_size = sizeof(InaBGRequest),
};
InaHostClassDef ina_def_BGAppRefreshTaskRequest = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "BGAppRefreshTaskRequest", .super_name = "BGTaskRequest",
    .instance_size = sizeof(InaBGRequest),
};
static const InaHostMethod bgprocessing_methods[] = {
    {"requiresNetworkConnectivity", "B16@0:8",
     (void *)bg_processing_requires_network},
    {"setRequiresNetworkConnectivity:", "v24@0:8B16",
     (void *)bg_processing_set_network},
    {"requiresExternalPower", "B16@0:8", (void *)bg_processing_requires_power},
    {"setRequiresExternalPower:", "v24@0:8B16",
     (void *)bg_processing_set_power},
};
InaHostClassDef ina_def_BGProcessingTaskRequest = {
    .methods = METHODS(bgprocessing_methods), .class_methods = NO_METHODS,
    .name = "BGProcessingTaskRequest", .super_name = "BGTaskRequest",
    .instance_size = sizeof(InaBGRequest),
};

static const InaHostMethod bgtask_methods[] = {
    {"init", "@16@0:8", (void *)bg_task_init},
    {"identifier", "@16@0:8", (void *)bg_task_identifier},
    {"expirationHandler", "@16@0:8", (void *)bg_task_expiration},
    {"setExpirationHandler:", "v24@0:8@?16", (void *)bg_task_set_expiration},
    {"setTaskCompletedWithSuccess:", "v24@0:8B16",
     (void *)bg_task_completed},
    {"dealloc", "v16@0:8", (void *)bg_task_dealloc},
};
InaHostClassDef ina_def_BGTask = {
    .methods = METHODS(bgtask_methods), .class_methods = NO_METHODS,
    .name = "BGTask", .super_name = "NSObject",
    .instance_size = sizeof(InaBGTask),
};
InaHostClassDef ina_def_BGAppRefreshTask = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "BGAppRefreshTask", .super_name = "BGTask",
    .instance_size = sizeof(InaBGTask),
};
InaHostClassDef ina_def_BGProcessingTask = {
    .methods = NO_METHODS, .class_methods = NO_METHODS,
    .name = "BGProcessingTask", .super_name = "BGTask",
    .instance_size = sizeof(InaBGTask),
};

static const InaHostMethod bgscheduler_methods[] = {
    {"init", "@16@0:8", (void *)scheduler_init},
    {"registerForTaskWithIdentifier:usingQueue:launchHandler:",
     "B40@0:8@16@24@?32", (void *)scheduler_register},
    {"submitTaskRequest:error:", "B32@0:8@16^@24",
     (void *)scheduler_submit},
    {"cancelTaskRequestWithIdentifier:", "v24@0:8@16",
     (void *)scheduler_cancel},
    {"cancelAllTaskRequests", "v16@0:8", (void *)scheduler_cancel_all},
    {"getPendingTaskRequestsWithCompletionHandler:", "v24@0:8@?16",
     (void *)scheduler_get_pending},
    {"dealloc", "v16@0:8", (void *)scheduler_dealloc},
};
static const InaHostMethod bgscheduler_class_methods[] = {
    {"sharedScheduler", "@16@0:8", (void *)scheduler_shared},
};
InaHostClassDef ina_def_BGTaskScheduler = {
    .methods = METHODS(bgscheduler_methods),
    .class_methods = METHODS(bgscheduler_class_methods),
    .name = "BGTaskScheduler", .super_name = "NSObject",
    .instance_size = sizeof(InaBGScheduler),
};
#undef METHODS
#undef NO_METHODS

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_notify_bg(void) {
    ina_register_host_class(&ina_def_UNUserNotificationCenter);
    ina_register_host_class(&ina_def_UNNotificationSettings);
    ina_register_host_class(&ina_def_UNNotificationContent);
    ina_register_host_class(&ina_def_UNMutableNotificationContent);
    ina_register_host_class(&ina_def_UNNotificationRequest);
    ina_register_host_class(&ina_def_UNNotificationTrigger);
    ina_register_host_class(&ina_def_UNTimeIntervalNotificationTrigger);
    ina_register_host_class(&ina_def_UNCalendarNotificationTrigger);
    ina_register_host_class(&ina_def_UNNotificationSound);
    ina_register_host_class(&ina_def_UNNotificationAttachment);
    ina_register_host_class(&ina_def_UNNotification);
    ina_register_host_class(&ina_def_UNNotificationResponse);
    ina_register_host_class(&ina_def_UNNotificationAction);
    ina_register_host_class(&ina_def_UNNotificationCategory);
    ina_register_host_class(&ina_def_BGTaskScheduler);
    ina_register_host_class(&ina_def_BGTaskRequest);
    ina_register_host_class(&ina_def_BGAppRefreshTaskRequest);
    ina_register_host_class(&ina_def_BGProcessingTaskRequest);
    ina_register_host_class(&ina_def_BGTask);
    ina_register_host_class(&ina_def_BGAppRefreshTask);
    ina_register_host_class(&ina_def_BGProcessingTask);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_notify_bg_symbols[] = {
    CLS_SYM(UNUserNotificationCenter), CLS_SYM(UNNotificationSettings),
    CLS_SYM(UNNotificationContent),
    CLS_SYM(UNMutableNotificationContent),
    CLS_SYM(UNNotificationRequest), CLS_SYM(UNNotificationTrigger),
    CLS_SYM(UNTimeIntervalNotificationTrigger),
    CLS_SYM(UNCalendarNotificationTrigger),
    CLS_SYM(UNNotificationSound), CLS_SYM(UNNotificationAttachment),
    CLS_SYM(UNNotification), CLS_SYM(UNNotificationResponse),
    CLS_SYM(UNNotificationAction), CLS_SYM(UNNotificationCategory),
    CLS_SYM(BGTaskScheduler), CLS_SYM(BGTaskRequest),
    CLS_SYM(BGAppRefreshTaskRequest), CLS_SYM(BGProcessingTaskRequest),
    CLS_SYM(BGTask), CLS_SYM(BGAppRefreshTask),
    CLS_SYM(BGProcessingTask),
    {"_UNErrorDomain", &UNErrorDomain},
    {"_UNNotificationDismissActionIdentifier",
     &UNNotificationDismissActionIdentifier},
    {"_UNNotificationDefaultActionIdentifier",
     &UNNotificationDefaultActionIdentifier},
    {"_BGTaskSchedulerErrorDomain", &BGTaskSchedulerErrorDomain},
    {"_ina_notify_bg_background_execution_supported",
     (void *)ina_notify_bg_background_execution_supported},
    {"_ina_notify_pending_count", (void *)ina_notify_pending_count},
    {"_ina_notify_authorization_status",
     (void *)ina_notify_authorization_status},
    {"_ina_bg_registered_count", (void *)ina_bg_registered_count},
    {"_ina_bg_pending_count", (void *)ina_bg_pending_count},
    {NULL, NULL},
};
const int ina_notify_bg_symbol_count =
    (int)(sizeof(ina_notify_bg_symbols) /
          sizeof(ina_notify_bg_symbols[0])) - 1;
const int ina_notify_bg_count =
    (int)(sizeof(ina_notify_bg_symbols) /
          sizeof(ina_notify_bg_symbols[0])) - 1;
