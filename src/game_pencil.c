/* Clean-room GameKit + PencilKit subsets:
   GKPlayer / GKLocalPlayer / GKScore / GKLeaderboard, and
   PKCanvasView / PKDrawing / PKStroke / PKStrokePath /
   PKStrokePoint / PKInk / PKInkingTool.
   Written from the public API surface; behaviour is ours. No Apple
   code, headers, or binaries.
 *
 * HONEST LIMITS, by design:
 * - GameKit has no Game Center account, Apple ID, entitlement or
 *   server behind it. Setting GKLocalPlayer.authenticateHandler
 *   authenticates a purely local placeholder player in-process
 *   (playerID "ina-local-player", isGuest YES) and calls the handler
 *   synchronously with (nil view controller, nil error) so app logic
 *   that branches on isAuthenticated keeps flowing. It is not a
 *   verified identity. Submitted/reported scores are recorded in a
 *   local in-memory list only (512 max, oldest dropped): a nil-error
 *   completion means "recorded locally", never uploaded, never
 *   server-ranked, never persisted across process runs. Leaderboard
 *   loads return exactly those local records, best first; player/
 *   time scopes are stored but cannot filter anything.
 * - PencilKit stores stroke points and computes bounds; it does not
 *   render ink. There is no Apple Pencil/finger touch pipeline here
 *   (touches are opaque in this runtime), no tool picker, ruler or
 *   eraser behaviour, and imageFromRect:scale: returns nil. Strokes
 *   enter a canvas by assigning a PKDrawing, or through the ina_
 *   programmatic-input extension on PKCanvasView.
 * - PKDrawing.dataRepresentation is our own little-endian format
 *   ("INAPKD1"), round-trippable through initWithData:error: in this
 *   runtime only. It is not Apple's drawing format; Apple-format
 *   data is rejected with an error. Ink masks and stroke-path
 *   creation dates are opaque in-memory values and are not
 *   serialized; a non-PKInk/PKInkingTool ink serializes as pen.
 * - All handlers run synchronously, on the calling thread, before
 *   the method that took them returns. NSDate does not exist in this
 *   runtime yet, so date/creationDate are opaque stored values. */
#define _GNU_SOURCE
#include "ina_ui.h"
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern InaHostClassDef ina_def_NSString, ina_def_NSArray,
    ina_def_NSMutableArray, ina_def_NSData, ina_def_UIScrollView;
extern InaHostClassDef ina_def_GKPlayer, ina_def_GKLocalPlayer,
    ina_def_GKScore, ina_def_GKLeaderboard, ina_def_PKInk,
    ina_def_PKInkingTool, ina_def_PKStrokePoint, ina_def_PKStrokePath,
    ina_def_PKStroke, ina_def_PKDrawing, ina_def_PKCanvasView;

/* GKErrorDomain codes this subset produces (public values). */
enum {
    GK_ERR_NOT_AUTHENTICATED = 6,
    GK_ERR_INVALID_PLAYER = 8,
    GK_ERR_INVALID_PARAMETER = 17
};
enum { PK_ERR_INVALID_DATA = 1 }; /* our PKDrawingErrorDomain code */

#define INA_GK_MAX_RECORDS 512
#define INA_GK_LOCAL_PLAYER_ID "ina-local-player"
#define INA_GK_DEFAULT_LEADERBOARD "ina-default-leaderboard"

typedef struct { double a, b, c, d, tx, ty; } InaAffine;
typedef struct { unsigned long location, length; } InaRange;

/* ---------------- object layouts ---------------- */
typedef struct {
    void *isa;
    void *player_id;    /* NSString or NULL until authenticated */
    void *display_name; /* NSString or NULL */
    void *alias;        /* NSString or NULL */
    int is_guest;
    int authenticated;  /* local player only */
    void *auth_handler; /* copied block or NULL, local player only */
} InaGKPlayer;

typedef struct {
    void *isa;
    void *leaderboard_id; /* NSString */
    long long value;
    unsigned long long context;
    void *player;         /* GKPlayer, retained */
    long rank;            /* 0 until ranked by a load */
    int should_set_default;
} InaGKScore;

typedef struct {
    void *isa;
    void *identifier;   /* NSString or NULL */
    void *title;        /* NSString or NULL (falls back to identifier) */
    void *scores;       /* NSArray snapshot of last load */
    long player_scope;
    long time_scope;
    unsigned long range_location, range_length;
} InaGKLeaderboard;

typedef struct {
    void *isa;
    long ink_type;
    void *color;        /* opaque retained (UIColor in normal use) */
    double width;       /* PKInkingTool only */
} InaPKInk;

typedef struct {
    void *isa;
    InaPoint location;
    double time_offset;
    InaSize size;
    double opacity, force, azimuth, altitude;
} InaPKPoint;

typedef struct {
    void *isa;
    void **points;      /* PKStrokePoint, retained */
    long count, cap;
    void *creation_date; /* opaque retained or NULL */
} InaPKPath;

typedef struct {
    void *isa;
    void *ink;          /* PKInk or opaque retained */
    void *path;         /* PKStrokePath, retained */
    InaAffine transform;
    void *mask;         /* opaque retained or NULL, never applied */
} InaPKStroke;

typedef struct {
    void *isa;
    void **strokes;     /* PKStroke, retained */
    long count, cap;
} InaPKDrawing;

/* Tail fields mirror guest/ina_game_pencil.h after UIScrollView. */
typedef struct {
    InaUIScrollView scroll;
    void *drawing;      /* PKDrawing, retained, never NULL after init */
    void *tool;         /* opaque retained */
    void *delegate;     /* assign, never retained */
    long drawing_policy;
    int allows_finger;
    int ruler_active;
    int always_bounce_vertical;
    int always_bounce_horizontal;
    void *current_points; /* NSMutableArray or NULL */
    double current_width;
    double stroke_start_time;
    long live_mark;
} InaPKCanvas;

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
static struct InaConstString const_gk_error_domain = {
    &ina_def_NSString.cls, 1, "GKErrorDomain", 13, 0 };
static struct InaConstString const_pk_error_domain = {
    &ina_def_NSString.cls, 1, "PKDrawingErrorDomain", 20, 0 };
void *GKErrorDomain = &const_gk_error_domain;
void *PKDrawingErrorDomain = &const_pk_error_domain;

static int obj_has_header(void *obj) {
    if (!obj || obj == &const_gk_error_domain ||
        obj == &const_pk_error_domain)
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
static void *black_color(void) {
    InaClass *cls = ina_class_named("UIColor");
    if (!cls) return NULL;
    InaIMP imp = (InaIMP)ina_lookup_imp(cls->isa, "blackColor");
    return imp ? imp(cls, (void *)"blackColor") : NULL;
}

/* ---------------- blocks (same ABI/pattern as src/notify_bg.c) ---------------- */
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

static void *gp_block_copy(const void *src) {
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
static void gp_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
/* Copy, invoke synchronously, release. Callers must not hold a lock. */
static void invoke_error_block(void *block, void *error) {
    if (!block) return;
    void *copy = gp_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, error);
    gp_block_release(copy);
}
static void invoke_array_error_block(void *block, void *array, void *error) {
    if (!block) return;
    void *copy = gp_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, array, error);
    gp_block_release(copy);
}
static void invoke_auth_block(void *block, void *view_controller,
                              void *error) {
    if (!block) return;
    void *copy = gp_block_copy(block);
    struct InaBlock *b = copy;
    void (*fn)(void *, void *, void *);
    *(void **)&fn = (void *)b->invoke;
    fn(b, view_controller, error);
    gp_block_release(copy);
}

/* ================================================================== */
/* GameKit                                                            */
/* ================================================================== */
static pthread_mutex_t gk_lock = PTHREAD_MUTEX_INITIALIZER;
static InaGKPlayer *gk_local_player;
static int gk_warned_local_auth;
static int gk_warned_recorded;

struct InaGKRecord {
    char *leaderboard_id;
    char *player_id;
    long long value;
    unsigned long long context;
    long seq;
};
static struct InaGKRecord *gk_records;
static long gk_record_count, gk_record_cap, gk_next_seq;

/* Caller holds gk_lock. */
static InaGKPlayer *local_player_locked(void) {
    if (!gk_local_player) {
        gk_local_player = ina_alloc_object(&ina_def_GKLocalPlayer.cls);
        if (gk_local_player) {
            gk_local_player->is_guest = 1;
            make_immortal(gk_local_player);
        }
    }
    return gk_local_player;
}
static void *player_local(InaClass *cls, void *sel) {
    (void)cls; (void)sel;
    pthread_mutex_lock(&gk_lock);
    void *result = local_player_locked();
    pthread_mutex_unlock(&gk_lock);
    return result;
}
static int local_authenticated_locked(void) {
    return gk_local_player && gk_local_player->authenticated;
}

/* ---------------- GKPlayer / GKLocalPlayer ---------------- */
static void *player_init(void *self, void *sel) {
    (void)sel;
    InaGKPlayer *p = self;
    if (p == gk_local_player) return self; /* singleton stays as-is */
    release_obj(p->player_id); p->player_id = NULL;
    release_obj(p->display_name); p->display_name = NULL;
    release_obj(p->alias); p->alias = NULL;
    gp_block_release(p->auth_handler); p->auth_handler = NULL;
    p->is_guest = 1;
    p->authenticated = 0;
    return self;
}
static void *player_id(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->player_id;
}
static void *player_display_name(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->display_name;
}
static void *player_alias(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->alias;
}
static int player_is_guest(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->is_guest;
}
static int player_is_authenticated(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->authenticated;
}
static int player_always_no(void *self, void *sel) {
    (void)self; (void)sel; return 0;
}
static void *player_auth_handler(void *self, void *sel) {
    (void)sel; return ((InaGKPlayer *)self)->auth_handler;
}
static void player_set_auth_handler(void *self, void *sel, void *handler) {
    (void)sel;
    InaGKPlayer *p = self;
    void *copy = gp_block_copy(handler);
    int warn = 0;
    pthread_mutex_lock(&gk_lock);
    gp_block_release(p->auth_handler);
    p->auth_handler = copy;
    if (handler && p == gk_local_player && !p->authenticated) {
        /* Local placeholder authentication: no account, no server,
           no sign-in UI. The identity is the same on every install
           and proves nothing about a real person. */
        p->player_id = new_str(INA_GK_LOCAL_PLAYER_ID);
        p->display_name = new_str("Local Player");
        p->alias = new_str("Local Player");
        p->is_guest = 1;
        p->authenticated = 1;
        if (!gk_warned_local_auth) {
            gk_warned_local_auth = 1;
            warn = 1;
        }
    }
    int authenticated = p->authenticated;
    pthread_mutex_unlock(&gk_lock);
    if (warn)
        fprintf(stderr, "[ina] GKLocalPlayer: authenticated as the "
                        "local placeholder player only; there is no "
                        "Game Center account or server in this "
                        "runtime\n");
    if (handler && authenticated)
        invoke_auth_block(handler, NULL, NULL);
}
static void player_dealloc(void *self, void *sel) {
    (void)sel;
    InaGKPlayer *p = self;
    release_obj(p->player_id);
    release_obj(p->display_name);
    release_obj(p->alias);
    gp_block_release(p->auth_handler);
}

/* ---------------- score records ---------------- */
/* Caller holds gk_lock. */
static void record_score_locked(const char *leaderboard_id,
                                const char *player_id, long long value,
                                unsigned long long context) {
    while (gk_record_count >= INA_GK_MAX_RECORDS) {
        free(gk_records[0].leaderboard_id);
        free(gk_records[0].player_id);
        memmove(&gk_records[0], &gk_records[1],
                (size_t)(gk_record_count - 1) * sizeof(*gk_records));
        gk_record_count--;
    }
    if (gk_record_count == gk_record_cap) {
        gk_record_cap = gk_record_cap ? gk_record_cap * 2 : 16;
        gk_records = realloc(gk_records,
                             (size_t)gk_record_cap * sizeof(*gk_records));
    }
    struct InaGKRecord *r = &gk_records[gk_record_count++];
    r->leaderboard_id = strdup(leaderboard_id);
    r->player_id = strdup(player_id ? player_id : INA_GK_LOCAL_PLAYER_ID);
    r->value = value;
    r->context = context;
    r->seq = gk_next_seq++;
}
static void *score_new(const char *leaderboard_id, long long value,
                       unsigned long long context, void *player, long rank) {
    InaGKScore *s = ina_alloc_object(&ina_def_GKScore.cls);
    if (!s) return NULL;
    s->leaderboard_id = new_str(leaderboard_id);
    s->value = value;
    s->context = context;
    set_obj(&s->player, player);
    s->rank = rank;
    return s;
}
/* Resolve the submitting player's id. Returns NULL and sets *error
   when the player argument is unusable. Caller holds gk_lock and has
   already checked local authentication. */
static const char *submitting_player_id(void *player, void **error) {
    if (!player) return INA_GK_LOCAL_PLAYER_ID;
    if (!ina_is_kind_of(player, &ina_def_GKPlayer.cls)) {
        *error = make_error(GKErrorDomain, GK_ERR_INVALID_PARAMETER,
                            "Player is not a GKPlayer.");
        return NULL;
    }
    InaGKPlayer *p = player;
    if (p == gk_local_player) return INA_GK_LOCAL_PLAYER_ID;
    if (!valid_identifier(p->player_id)) {
        *error = make_error(GKErrorDomain, GK_ERR_INVALID_PLAYER,
                            "Player has no identifier; only the local "
                            "placeholder player exists in this runtime.");
        return NULL;
    }
    return ina_nsstring_utf8(p->player_id);
}
static void *not_authenticated_error(void) {
    return make_error(GKErrorDomain, GK_ERR_NOT_AUTHENTICATED,
                      "Local player is not authenticated; set "
                      "GKLocalPlayer.authenticateHandler first (local "
                      "placeholder authentication only, no Game "
                      "Center account exists in this runtime).");
}
static void warn_recorded_once(void) {
    int warn = 0;
    pthread_mutex_lock(&gk_lock);
    if (!gk_warned_recorded) {
        gk_warned_recorded = 1;
        warn = 1;
    }
    pthread_mutex_unlock(&gk_lock);
    if (warn)
        fprintf(stderr, "[ina] GameKit: score recorded in the local "
                        "in-memory list only; nothing is uploaded "
                        "to Game Center\n");
}

/* ---------------- GKScore ---------------- */
static void *score_init_with_id(void *self, void *sel, void *identifier) {
    (void)sel;
    if (!valid_identifier(identifier)) {
        release_obj(self);
        return NULL;
    }
    InaGKScore *s = self;
    release_obj(s->leaderboard_id);
    s->leaderboard_id = copy_str_obj(identifier);
    s->value = 0;
    s->context = 0;
    s->rank = 0;
    s->should_set_default = 0;
    pthread_mutex_lock(&gk_lock);
    void *local = local_player_locked();
    pthread_mutex_unlock(&gk_lock);
    set_obj(&s->player, local);
    return self;
}
static void *score_init(void *self, void *sel) {
    (void)sel;
    InaGKScore *s = self;
    release_obj(s->leaderboard_id); s->leaderboard_id = NULL;
    release_obj(s->player); s->player = NULL;
    s->value = 0;
    s->context = 0;
    s->rank = 0;
    s->should_set_default = 0;
    return self;
}
static void *score_leaderboard_id(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->leaderboard_id;
}
static long long score_value(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->value;
}
static void score_set_value(void *self, void *sel, long long value) {
    (void)sel; ((InaGKScore *)self)->value = value;
}
static unsigned long long score_context(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->context;
}
static void score_set_context(void *self, void *sel,
                              unsigned long long context) {
    (void)sel; ((InaGKScore *)self)->context = context;
}
static void *score_player(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->player;
}
static void *score_date(void *self, void *sel) {
    (void)self; (void)sel; return NULL; /* no NSDate/server clock */
}
static long score_rank(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->rank;
}
static void *score_formatted_value(void *self, void *sel) {
    (void)sel;
    char buf[32];
    snprintf(buf, sizeof(buf), "%lld", ((InaGKScore *)self)->value);
    return new_str(buf);
}
static int score_should_set_default(void *self, void *sel) {
    (void)sel; return ((InaGKScore *)self)->should_set_default;
}
static void score_set_should_set_default(void *self, void *sel, int flag) {
    (void)sel; ((InaGKScore *)self)->should_set_default = flag;
}
static void score_dealloc(void *self, void *sel) {
    (void)sel;
    InaGKScore *s = self;
    release_obj(s->leaderboard_id);
    release_obj(s->player);
}
static void score_report(InaClass *cls, void *sel, void *scores,
                         void *handler) {
    (void)cls; (void)sel;
    void *error = NULL;
    unsigned long count = array_count(scores);
    pthread_mutex_lock(&gk_lock);
    if (!local_authenticated_locked()) {
        error = not_authenticated_error();
    } else if (scores && !ina_is_kind_of(scores, &ina_def_NSArray.cls)) {
        error = make_error(GKErrorDomain, GK_ERR_INVALID_PARAMETER,
                           "Scores argument is not an NSArray.");
    } else {
        /* Validate all before recording any (all-or-nothing). */
        for (unsigned long i = 0; i < count && !error; i++) {
            void *obj = array_at(scores, i);
            if (!obj || !ina_is_kind_of(obj, &ina_def_GKScore.cls) ||
                !valid_identifier(((InaGKScore *)obj)->leaderboard_id))
                error = make_error(GKErrorDomain,
                                   GK_ERR_INVALID_PARAMETER,
                                   "Score has no leaderboard identifier.");
        }
        if (!error) {
            for (unsigned long i = 0; i < count; i++) {
                InaGKScore *s = array_at(scores, i);
                record_score_locked(
                    ina_nsstring_utf8(s->leaderboard_id),
                    INA_GK_LOCAL_PLAYER_ID, s->value, s->context);
            }
        }
    }
    pthread_mutex_unlock(&gk_lock);
    if (!error && count > 0) warn_recorded_once();
    invoke_error_block(handler, error);
    release_obj(error);
}

/* ---------------- GKLeaderboard ---------------- */
static void leaderboard_defaults(InaGKLeaderboard *lb) {
    release_obj(lb->identifier); lb->identifier = NULL;
    release_obj(lb->title); lb->title = NULL;
    release_obj(lb->scores);
    lb->scores = ina_nsarray_new(NULL, 0);
    lb->player_scope = 0; /* Global */
    lb->time_scope = 2;   /* AllTime */
    lb->range_location = 1;
    lb->range_length = 25;
}
static void *leaderboard_init(void *self, void *sel) {
    (void)sel;
    leaderboard_defaults(self);
    return self;
}
static void *leaderboard_init_with_id(void *self, void *sel,
                                      void *identifier) {
    (void)sel;
    if (!valid_identifier(identifier)) {
        release_obj(self);
        return NULL;
    }
    InaGKLeaderboard *lb = self;
    leaderboard_defaults(lb);
    lb->identifier = copy_str_obj(identifier);
    return self;
}
static void *leaderboard_identifier(void *self, void *sel) {
    (void)sel; return ((InaGKLeaderboard *)self)->identifier;
}
static void leaderboard_set_identifier(void *self, void *sel,
                                       void *identifier) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    void *copy = valid_identifier(identifier) ? copy_str_obj(identifier)
                                              : NULL;
    release_obj(lb->identifier);
    lb->identifier = copy;
}
static void *leaderboard_title(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    return lb->title ? lb->title : lb->identifier;
}
static void leaderboard_set_title(void *self, void *sel, void *title) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    void *copy = is_string_obj(title) ? copy_str_obj(title) : NULL;
    release_obj(lb->title);
    lb->title = copy;
}
static void *leaderboard_group_id(void *self, void *sel) {
    (void)self; (void)sel; return NULL;
}
static long leaderboard_player_scope(void *self, void *sel) {
    (void)sel; return ((InaGKLeaderboard *)self)->player_scope;
}
static void leaderboard_set_player_scope(void *self, void *sel, long scope) {
    (void)sel; ((InaGKLeaderboard *)self)->player_scope = scope;
}
static long leaderboard_time_scope(void *self, void *sel) {
    (void)sel; return ((InaGKLeaderboard *)self)->time_scope;
}
static void leaderboard_set_time_scope(void *self, void *sel, long scope) {
    (void)sel; ((InaGKLeaderboard *)self)->time_scope = scope;
}
static InaRange leaderboard_range(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    InaRange r = { lb->range_location, lb->range_length };
    return r;
}
static void leaderboard_set_range(void *self, void *sel, InaRange range) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    lb->range_location = range.location;
    lb->range_length = range.length;
}
static unsigned long leaderboard_max_range(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    if (!valid_identifier(lb->identifier)) return 0;
    const char *identifier = ina_nsstring_utf8(lb->identifier);
    unsigned long count = 0;
    pthread_mutex_lock(&gk_lock);
    for (long i = 0; i < gk_record_count; i++)
        if (!strcmp(gk_records[i].leaderboard_id, identifier)) count++;
    pthread_mutex_unlock(&gk_lock);
    return count;
}
static void *leaderboard_scores(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    if (!lb->scores) lb->scores = ina_nsarray_new(NULL, 0);
    return lb->scores;
}
static void leaderboard_dealloc(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    release_obj(lb->identifier);
    release_obj(lb->title);
    release_obj(lb->scores);
}

/* Build ranked GKScore objects for one leaderboard from the local
   records, best value first (earliest submission wins ties).
   Caller holds gk_lock; returns a malloc'd array + count. */
static void **ranked_scores_locked(const char *identifier, long *out_count) {
    void **items = NULL;
    long count = 0, cap = 0;
    void *local = local_player_locked();
    for (long i = 0; i < gk_record_count; i++) {
        struct InaGKRecord *r = &gk_records[i];
        if (strcmp(r->leaderboard_id, identifier)) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            items = realloc(items, (size_t)cap * sizeof(void *));
        }
        items[count++] = score_new(identifier, r->value, r->context,
                                   local, 0);
    }
    /* Stable insertion sort, descending value (n <= 512). */
    for (long i = 1; i < count; i++) {
        void *key = items[i];
        long long value = ((InaGKScore *)key)->value;
        long j = i - 1;
        while (j >= 0 && ((InaGKScore *)items[j])->value < value) {
            items[j + 1] = items[j];
            j--;
        }
        items[j + 1] = key;
    }
    for (long i = 0; i < count; i++)
        ((InaGKScore *)items[i])->rank = i + 1;
    *out_count = count;
    return items;
}
static void leaderboard_load_scores(void *self, void *sel, void *handler) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    void *error = NULL;
    void *array = NULL;
    if (!valid_identifier(lb->identifier)) {
        error = make_error(GKErrorDomain, GK_ERR_INVALID_PARAMETER,
                           "Leaderboard has no identifier.");
        array = ina_nsarray_new(NULL, 0);
    } else {
        const char *identifier = ina_nsstring_utf8(lb->identifier);
        pthread_mutex_lock(&gk_lock);
        long count = 0;
        void **items = ranked_scores_locked(identifier, &count);
        pthread_mutex_unlock(&gk_lock);
        long start = lb->range_location > 0
                         ? (long)lb->range_location - 1 : 0;
        if (start > count) start = count;
        long available = count - start;
        long take = lb->range_length == 0
                        ? available
                        : (long)lb->range_length;
        if (take > available) take = available;
        array = ina_nsarray_new(items + start, take);
        for (long i = 0; i < count; i++) release_obj(items[i]);
        free(items);
    }
    set_obj(&lb->scores, array);
    invoke_array_error_block(handler, array, error);
    release_obj(array);
    release_obj(error);
}
static void *leaderboard_local_player_score(void *self, void *sel) {
    (void)sel;
    InaGKLeaderboard *lb = self;
    if (!valid_identifier(lb->identifier)) return NULL;
    const char *identifier = ina_nsstring_utf8(lb->identifier);
    void *result = NULL;
    pthread_mutex_lock(&gk_lock);
    long count = 0;
    void **items = ranked_scores_locked(identifier, &count);
    /* Ranked list is best-first; the first local-player record in
       submission order is not marked, so find the best value among
       local records directly and rank it against the whole list. */
    long long best = 0;
    unsigned long long best_context = 0;
    int found = 0;
    for (long i = 0; i < gk_record_count; i++) {
        struct InaGKRecord *r = &gk_records[i];
        if (strcmp(r->leaderboard_id, identifier)) continue;
        if (strcmp(r->player_id, INA_GK_LOCAL_PLAYER_ID)) continue;
        if (!found || r->value > best) {
            best = r->value;
            best_context = r->context;
            found = 1;
        }
    }
    if (found) {
        long rank = 1;
        for (long i = 0; i < count; i++)
            if (((InaGKScore *)items[i])->value > best) rank++;
        result = score_new(identifier, best, best_context,
                           local_player_locked(), rank);
    }
    for (long i = 0; i < count; i++) release_obj(items[i]);
    free(items);
    pthread_mutex_unlock(&gk_lock);
    return result;
}
static void leaderboard_load_all(InaClass *cls, void *sel, void *handler) {
    (void)cls; (void)sel;
    void **items = NULL;
    long count = 0, cap = 0;
    pthread_mutex_lock(&gk_lock);
    for (long i = 0; i < gk_record_count; i++) {
        const char *identifier = gk_records[i].leaderboard_id;
        int seen = 0;
        for (long j = 0; j < count; j++) {
            InaGKLeaderboard *lb = items[j];
            if (!strcmp(ina_nsstring_utf8(lb->identifier), identifier))
                seen = 1;
        }
        if (seen) continue;
        if (count == cap) {
            cap = cap ? cap * 2 : 8;
            items = realloc(items, (size_t)cap * sizeof(void *));
        }
        InaGKLeaderboard *lb =
            ina_alloc_object(&ina_def_GKLeaderboard.cls);
        leaderboard_defaults(lb);
        lb->identifier = new_str(identifier);
        items[count++] = lb;
    }
    pthread_mutex_unlock(&gk_lock);
    void *array = ina_nsarray_new(items, count);
    for (long i = 0; i < count; i++) release_obj(items[i]);
    free(items);
    invoke_array_error_block(handler, array, NULL);
    release_obj(array);
}
static void submit_score_common(long long value,
                                unsigned long long context, void *player,
                                void *identifier, void *handler) {
    void *error = NULL;
    pthread_mutex_lock(&gk_lock);
    if (!local_authenticated_locked()) {
        error = not_authenticated_error();
    } else if (!valid_identifier(identifier)) {
        error = make_error(GKErrorDomain, GK_ERR_INVALID_PARAMETER,
                           "Leaderboard identifier is missing.");
    } else {
        const char *player_id = submitting_player_id(player, &error);
        if (player_id)
            record_score_locked(ina_nsstring_utf8(identifier), player_id,
                                value, context);
    }
    pthread_mutex_unlock(&gk_lock);
    if (!error) warn_recorded_once();
    invoke_error_block(handler, error);
    release_obj(error);
}
static void leaderboard_submit(InaClass *cls, void *sel, long long value,
                               unsigned long long context, void *player,
                               void *handler) {
    (void)cls; (void)sel;
    void *identifier = new_str(INA_GK_DEFAULT_LEADERBOARD);
    submit_score_common(value, context, player, identifier, handler);
    release_obj(identifier);
}
static void leaderboard_submit_id(InaClass *cls, void *sel, long long value,
                                  unsigned long long context, void *player,
                                  void *identifier, void *handler) {
    (void)cls; (void)sel;
    submit_score_common(value, context, player, identifier, handler);
}

/* ================================================================== */
/* PencilKit                                                          */
/* ================================================================== */
static pthread_mutex_t pk_lock = PTHREAD_MUTEX_INITIALIZER;
static long pk_canvas_live_count;

static int finite_point(InaPoint p) {
    return isfinite(p.x) && isfinite(p.y);
}
static InaRect rect_union(InaRect a, InaRect b) {
    double min_x = a.origin.x < b.origin.x ? a.origin.x : b.origin.x;
    double min_y = a.origin.y < b.origin.y ? a.origin.y : b.origin.y;
    double max_x = a.origin.x + a.size.width >
                           b.origin.x + b.size.width
                       ? a.origin.x + a.size.width
                       : b.origin.x + b.size.width;
    double max_y = a.origin.y + a.size.height >
                           b.origin.y + b.size.height
                       ? a.origin.y + a.size.height
                       : b.origin.y + b.size.height;
    InaRect r = { { min_x, min_y }, { max_x - min_x, max_y - min_y } };
    return r;
}
static const InaRect ina_rect_zero = { { 0, 0 }, { 0, 0 } };

/* ---------------- PKInk / PKInkingTool ---------------- */
static void *ink_init(void *self, void *sel, long ink_type, void *color) {
    (void)sel;
    InaPKInk *ink = self;
    ink->ink_type = ink_type;
    set_obj(&ink->color, color);
    ink->width = 1;
    return self;
}
static void *tool_init(void *self, void *sel, long ink_type, void *color,
                       double width) {
    ink_init(self, sel, ink_type, color);
    ((InaPKInk *)self)->width = width;
    return self;
}
static void *ink_plain_init(void *self, void *sel) {
    return ink_init(self, sel, 0 /* pen */, NULL);
}
static long ink_type(void *self, void *sel) {
    (void)sel; return ((InaPKInk *)self)->ink_type;
}
static void *ink_color(void *self, void *sel) {
    (void)sel; return ((InaPKInk *)self)->color;
}
static double tool_width(void *self, void *sel) {
    (void)sel; return ((InaPKInk *)self)->width;
}
static void ink_dealloc(void *self, void *sel) {
    (void)sel;
    release_obj(((InaPKInk *)self)->color);
}
static void *ink_new(long ink_type_value, void *color) {
    InaPKInk *ink = ina_alloc_object(&ina_def_PKInk.cls);
    if (!ink) return NULL;
    ink->ink_type = ink_type_value;
    set_obj(&ink->color, color);
    ink->width = 1;
    return ink;
}
static void *default_tool_new(void) {
    InaPKInk *tool = ina_alloc_object(&ina_def_PKInkingTool.cls);
    if (!tool) return NULL;
    tool->ink_type = 0; /* pen */
    void *black = black_color();
    set_obj(&tool->color, black);
    release_obj(black);
    tool->width = 1;
    return tool;
}

/* ---------------- PKStrokePoint ---------------- */
static void *point_init(void *self, void *sel, InaPoint location,
                        double time_offset, InaSize size, double opacity,
                        double force, double azimuth, double altitude) {
    (void)sel;
    InaPKPoint *p = self;
    p->location = location;
    p->time_offset = time_offset;
    p->size = size;
    p->opacity = opacity;
    p->force = force;
    p->azimuth = azimuth;
    p->altitude = altitude;
    return self;
}
static void *point_plain_init(void *self, void *sel) {
    InaPoint origin = { 0, 0 };
    InaSize size = { 1, 1 };
    return point_init(self, sel, origin, 0, size, 1, 1, 0, 0);
}
static InaPoint point_location(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->location;
}
static double point_time_offset(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->time_offset;
}
static InaSize point_size(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->size;
}
static double point_opacity(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->opacity;
}
static double point_force(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->force;
}
static double point_azimuth(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->azimuth;
}
static double point_altitude(void *self, void *sel) {
    (void)sel; return ((InaPKPoint *)self)->altitude;
}
static void *point_new(InaPoint location, double time_offset, InaSize size,
                       double opacity, double force, double azimuth,
                       double altitude) {
    InaPKPoint *p = ina_alloc_object(&ina_def_PKStrokePoint.cls);
    if (!p) return NULL;
    point_init(p, NULL, location, time_offset, size, opacity, force,
               azimuth, altitude);
    return p;
}

/* ---------------- PKStrokePath ---------------- */
static void path_clear(InaPKPath *path) {
    for (long i = 0; i < path->count; i++) release_obj(path->points[i]);
    free(path->points);
    path->points = NULL;
    path->count = path->cap = 0;
    release_obj(path->creation_date);
    path->creation_date = NULL;
}
static void path_append(InaPKPath *path, void *point) {
    if (path->count == path->cap) {
        path->cap = path->cap ? path->cap * 2 : 8;
        path->points = realloc(path->points,
                               (size_t)path->cap * sizeof(void *));
    }
    path->points[path->count++] = retain_obj(point);
}
static void *path_init_with_points(void *self, void *sel, void *points,
                                   void *creation_date) {
    (void)sel;
    InaPKPath *path = self;
    path_clear(path);
    unsigned long count = array_count(points);
    for (unsigned long i = 0; i < count; i++) {
        void *point = array_at(points, i);
        if (point && ina_is_kind_of(point, &ina_def_PKStrokePoint.cls))
            path_append(path, point);
    }
    set_obj(&path->creation_date, creation_date);
    return self;
}
static void *path_plain_init(void *self, void *sel) {
    return path_init_with_points(self, sel, NULL, NULL);
}
static unsigned long path_count(void *self, void *sel) {
    (void)sel;
    return (unsigned long)((InaPKPath *)self)->count;
}
static void *path_point_at(void *self, void *sel, unsigned long index) {
    (void)sel;
    InaPKPath *path = self;
    return (long)index < path->count ? path->points[index] : NULL;
}
static void *path_control_points(void *self, void *sel) {
    (void)sel;
    InaPKPath *path = self;
    return ina_nsarray_new(path->points, path->count);
}
static void *path_creation_date(void *self, void *sel) {
    (void)sel; return ((InaPKPath *)self)->creation_date;
}
static InaRect path_bounds(void *self, void *sel) {
    (void)sel;
    InaPKPath *path = self;
    InaRect result = ina_rect_zero;
    int have = 0;
    for (long i = 0; i < path->count; i++) {
        InaPoint loc = ((InaPKPoint *)path->points[i])->location;
        if (!finite_point(loc)) continue;
        InaRect point_rect = { loc, { 0, 0 } };
        result = have ? rect_union(result, point_rect) : point_rect;
        have = 1;
    }
    return have ? result : ina_rect_zero;
}
static void path_dealloc(void *self, void *sel) {
    (void)sel;
    path_clear(self);
}
static void *path_new(void **points, long count) {
    InaPKPath *path = ina_alloc_object(&ina_def_PKStrokePath.cls);
    if (!path) return NULL;
    for (long i = 0; i < count; i++) path_append(path, points[i]);
    return path;
}

/* ---------------- PKStroke ---------------- */
static const InaAffine ina_affine_identity = { 1, 0, 0, 1, 0, 0 };
static void *stroke_init(void *self, void *sel, void *ink, void *path,
                         InaAffine transform, void *mask) {
    (void)sel;
    if (!path || !ina_is_kind_of(path, &ina_def_PKStrokePath.cls)) {
        release_obj(self);
        return NULL;
    }
    InaPKStroke *stroke = self;
    if (ink) {
        set_obj(&stroke->ink, ink);
    } else {
        void *fallback = ink_new(0, NULL);
        set_obj(&stroke->ink, fallback);
        release_obj(fallback);
    }
    set_obj(&stroke->path, path);
    stroke->transform = transform;
    set_obj(&stroke->mask, mask);
    return self;
}
static void *stroke_plain_init(void *self, void *sel) {
    void *path = path_new(NULL, 0);
    void *result = stroke_init(self, sel, NULL, path,
                               ina_affine_identity, NULL);
    release_obj(path);
    return result;
}
static void *stroke_ink(void *self, void *sel) {
    (void)sel; return ((InaPKStroke *)self)->ink;
}
static void *stroke_path(void *self, void *sel) {
    (void)sel; return ((InaPKStroke *)self)->path;
}
static InaAffine stroke_transform(void *self, void *sel) {
    (void)sel; return ((InaPKStroke *)self)->transform;
}
static void *stroke_mask(void *self, void *sel) {
    (void)sel; return ((InaPKStroke *)self)->mask;
}
static InaRect stroke_render_bounds(void *self, void *sel) {
    (void)sel;
    InaPKStroke *stroke = self;
    InaPKPath *path = stroke->path;
    if (!path || path->count == 0) return ina_rect_zero;
    InaAffine t = stroke->transform;
    double scale_x = sqrt(t.a * t.a + t.b * t.b);
    double scale_y = sqrt(t.c * t.c + t.d * t.d);
    double scale = scale_x > scale_y ? scale_x : scale_y;
    InaRect result = ina_rect_zero;
    int have = 0;
    for (long i = 0; i < path->count; i++) {
        InaPKPoint *point = path->points[i];
        if (!finite_point(point->location)) continue;
        InaPoint loc = {
            t.a * point->location.x + t.c * point->location.y + t.tx,
            t.b * point->location.x + t.d * point->location.y + t.ty
        };
        if (!finite_point(loc)) continue;
        double diameter = fabs(point->size.width) >
                                  fabs(point->size.height)
                              ? fabs(point->size.width)
                              : fabs(point->size.height);
        double half = diameter * 0.5 * scale;
        InaRect expanded = { { loc.x - half, loc.y - half },
                             { half * 2, half * 2 } };
        result = have ? rect_union(result, expanded) : expanded;
        have = 1;
    }
    return have ? result : ina_rect_zero;
}
static void stroke_dealloc(void *self, void *sel) {
    (void)sel;
    InaPKStroke *stroke = self;
    release_obj(stroke->ink);
    release_obj(stroke->path);
    release_obj(stroke->mask);
}
static void *stroke_new(void *ink, void *path, InaAffine transform,
                        void *mask) {
    InaPKStroke *stroke = ina_alloc_object(&ina_def_PKStroke.cls);
    if (!stroke) return NULL;
    return stroke_init(stroke, NULL, ink, path, transform, mask);
}

/* ---------------- PKDrawing ---------------- */
static void drawing_clear(InaPKDrawing *drawing) {
    for (long i = 0; i < drawing->count; i++)
        release_obj(drawing->strokes[i]);
    free(drawing->strokes);
    drawing->strokes = NULL;
    drawing->count = drawing->cap = 0;
}
static void drawing_append(InaPKDrawing *drawing, void *stroke) {
    if (drawing->count == drawing->cap) {
        drawing->cap = drawing->cap ? drawing->cap * 2 : 8;
        drawing->strokes = realloc(drawing->strokes,
                                   (size_t)drawing->cap * sizeof(void *));
    }
    drawing->strokes[drawing->count++] = retain_obj(stroke);
}
static void *drawing_new_from(void **strokes, long count) {
    InaPKDrawing *drawing = ina_alloc_object(&ina_def_PKDrawing.cls);
    if (!drawing) return NULL;
    for (long i = 0; i < count; i++)
        if (strokes[i] &&
            ina_is_kind_of(strokes[i], &ina_def_PKStroke.cls))
            drawing_append(drawing, strokes[i]);
    return drawing;
}
static void *drawing_copy_of(void *obj) {
    if (!obj || !ina_is_kind_of(obj, &ina_def_PKDrawing.cls))
        return drawing_new_from(NULL, 0);
    InaPKDrawing *drawing = obj;
    return drawing_new_from(drawing->strokes, drawing->count);
}
static void *drawing_init_with_strokes(void *self, void *sel,
                                       void *strokes) {
    (void)sel;
    InaPKDrawing *drawing = self;
    drawing_clear(drawing);
    unsigned long count = array_count(strokes);
    for (unsigned long i = 0; i < count; i++) {
        void *stroke = array_at(strokes, i);
        if (stroke && ina_is_kind_of(stroke, &ina_def_PKStroke.cls))
            drawing_append(drawing, stroke);
    }
    return self;
}
static void *drawing_plain_init(void *self, void *sel) {
    return drawing_init_with_strokes(self, sel, NULL);
}
static void *drawing_strokes(void *self, void *sel) {
    (void)sel;
    InaPKDrawing *drawing = self;
    return ina_nsarray_new(drawing->strokes, drawing->count);
}
static InaRect drawing_bounds(void *self, void *sel) {
    (void)sel;
    InaPKDrawing *drawing = self;
    InaRect result = ina_rect_zero;
    int have = 0;
    for (long i = 0; i < drawing->count; i++) {
        InaPKStroke *stroke = drawing->strokes[i];
        if (!stroke->path || ((InaPKPath *)stroke->path)->count == 0)
            continue;
        InaRect bounds = stroke_render_bounds(stroke, NULL);
        result = have ? rect_union(result, bounds) : bounds;
        have = 1;
    }
    return have ? result : ina_rect_zero;
}
static void *drawing_by_appending_drawing(void *self, void *sel,
                                          void *other) {
    (void)sel;
    InaPKDrawing *drawing = self;
    void *result = drawing_new_from(drawing->strokes, drawing->count);
    if (other && ina_is_kind_of(other, &ina_def_PKDrawing.cls)) {
        InaPKDrawing *extra = other;
        for (long i = 0; i < extra->count; i++)
            drawing_append(result, extra->strokes[i]);
    }
    return result;
}
static void *drawing_by_appending_stroke(void *self, void *sel,
                                         void *stroke) {
    (void)sel;
    InaPKDrawing *drawing = self;
    void *result = drawing_new_from(drawing->strokes, drawing->count);
    if (stroke && ina_is_kind_of(stroke, &ina_def_PKStroke.cls))
        drawing_append(result, stroke);
    return result;
}
static void *drawing_image(void *self, void *sel, InaRect rect,
                           double scale) {
    (void)self; (void)sel; (void)rect; (void)scale;
    return NULL; /* points are stored; nothing is rasterized */
}
static void drawing_dealloc(void *self, void *sel) {
    (void)sel;
    drawing_clear(self);
}

/* ---- our own data format ("INAPKD1", little-endian) ---- */
struct InaBuffer {
    unsigned char *bytes;
    size_t len, cap;
    int failed;
};
static void buffer_put(struct InaBuffer *buf, const void *data, size_t n) {
    if (buf->failed) return;
    if (buf->len + n > buf->cap) {
        size_t cap = buf->cap ? buf->cap : 256;
        while (cap < buf->len + n) cap *= 2;
        unsigned char *grown = realloc(buf->bytes, cap);
        if (!grown) {
            buf->failed = 1;
            return;
        }
        buf->bytes = grown;
        buf->cap = cap;
    }
    memcpy(buf->bytes + buf->len, data, n);
    buf->len += n;
}
static void buffer_u32(struct InaBuffer *buf, uint32_t value) {
    unsigned char b[4] = { (unsigned char)value,
                           (unsigned char)(value >> 8),
                           (unsigned char)(value >> 16),
                           (unsigned char)(value >> 24) };
    buffer_put(buf, b, 4);
}
static void buffer_i64(struct InaBuffer *buf, int64_t value) {
    uint64_t bits = (uint64_t)value;
    unsigned char b[8];
    for (int i = 0; i < 8; i++) b[i] = (unsigned char)(bits >> (8 * i));
    buffer_put(buf, b, 8);
}
static void buffer_f64(struct InaBuffer *buf, double value) {
    uint64_t bits;
    memcpy(&bits, &value, 8);
    buffer_i64(buf, (int64_t)bits);
}
static int color_rgba(void *color, double rgba[4]) {
    if (!color) return 0;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)color,
                                        "getRed:green:blue:alpha:");
    if (!imp) return 0;
    int (*fn)(void *, void *, double *, double *, double *, double *);
    *(void **)&fn = (void *)imp;
    return fn(color, (void *)"getRed:green:blue:alpha:", &rgba[0],
              &rgba[1], &rgba[2], &rgba[3]);
}
static void *drawing_data_representation(void *self, void *sel) {
    (void)sel;
    InaPKDrawing *drawing = self;
    struct InaBuffer buf = { NULL, 0, 0, 0 };
    buffer_put(&buf, "INAPKD1\0", 8);
    buffer_u32(&buf, (uint32_t)drawing->count);
    for (long i = 0; i < drawing->count; i++) {
        InaPKStroke *stroke = drawing->strokes[i];
        long ink_type_value = 0;
        void *color = NULL;
        if (stroke->ink &&
            (ina_is_kind_of(stroke->ink, &ina_def_PKInk.cls) ||
             ina_is_kind_of(stroke->ink, &ina_def_PKInkingTool.cls))) {
            ink_type_value = ((InaPKInk *)stroke->ink)->ink_type;
            color = ((InaPKInk *)stroke->ink)->color;
        }
        double rgba[4] = { 0, 0, 0, 1 };
        int has_color = color_rgba(color, rgba);
        buffer_i64(&buf, ink_type_value);
        unsigned char flag = has_color ? 1 : 0;
        buffer_put(&buf, &flag, 1);
        for (int k = 0; k < 4; k++) buffer_f64(&buf, rgba[k]);
        double transform[6] = { stroke->transform.a, stroke->transform.b,
                                stroke->transform.c, stroke->transform.d,
                                stroke->transform.tx,
                                stroke->transform.ty };
        for (int k = 0; k < 6; k++) buffer_f64(&buf, transform[k]);
        InaPKPath *path = stroke->path;
        buffer_u32(&buf, path ? (uint32_t)path->count : 0);
        if (path) {
            for (long j = 0; j < path->count; j++) {
                InaPKPoint *point = path->points[j];
                double fields[9] = { point->location.x, point->location.y,
                                     point->time_offset, point->size.width,
                                     point->size.height, point->opacity,
                                     point->force, point->azimuth,
                                     point->altitude };
                for (int k = 0; k < 9; k++) buffer_f64(&buf, fields[k]);
            }
        }
    }
    void *data = buf.failed ? NULL : ina_nsdata_new(buf.bytes,
                                                    (long)buf.len);
    free(buf.bytes);
    return data;
}
struct InaReader {
    const unsigned char *bytes;
    size_t len, pos;
    int failed;
};
static void reader_take(struct InaReader *reader, void *out, size_t n) {
    if (reader->failed || reader->pos + n > reader->len) {
        reader->failed = 1;
        memset(out, 0, n);
        return;
    }
    memcpy(out, reader->bytes + reader->pos, n);
    reader->pos += n;
}
static uint32_t reader_u32(struct InaReader *reader) {
    unsigned char b[4];
    reader_take(reader, b, 4);
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}
static int64_t reader_i64(struct InaReader *reader) {
    unsigned char b[8];
    reader_take(reader, b, 8);
    uint64_t bits = 0;
    for (int i = 7; i >= 0; i--) bits = (bits << 8) | b[i];
    return (int64_t)bits;
}
static double reader_f64(struct InaReader *reader) {
    int64_t bits = reader_i64(reader);
    double value;
    memcpy(&value, &bits, 8);
    if (!isfinite(value)) reader->failed = 1;
    return value;
}
static void *drawing_init_with_data(void *self, void *sel, void *data,
                                    void **error) {
    (void)sel;
    if (error) *error = NULL;
    InaPKDrawing *drawing = self;
    drawing_clear(drawing);
    const unsigned char *bytes = NULL;
    unsigned long length = 0;
    if (data && ina_is_kind_of(data, &ina_def_NSData.cls)) {
        InaIMP bytes_imp = (InaIMP)ina_lookup_imp(*(void **)data, "bytes");
        InaIMP length_imp = (InaIMP)ina_lookup_imp(*(void **)data,
                                                   "length");
        if (bytes_imp && length_imp) {
            bytes = bytes_imp(data, (void *)"bytes");
            unsigned long (*len_fn)(void *, void *);
            *(void **)&len_fn = (void *)length_imp;
            length = len_fn(data, (void *)"length");
        }
    }
    struct InaReader reader = { bytes, length, 0, 0 };
    char magic[8];
    reader_take(&reader, magic, 8);
    if (reader.failed || memcmp(magic, "INAPKD1\0", 8)) reader.failed = 1;
    uint32_t stroke_count = reader.failed ? 0 : reader_u32(&reader);
    if (stroke_count > 100000) reader.failed = 1;
    for (uint32_t i = 0; i < stroke_count && !reader.failed; i++) {
        long ink_type_value = (long)reader_i64(&reader);
        unsigned char has_color = 0;
        reader_take(&reader, &has_color, 1);
        double rgba[4];
        for (int k = 0; k < 4; k++) rgba[k] = reader_f64(&reader);
        double transform[6];
        for (int k = 0; k < 6; k++) transform[k] = reader_f64(&reader);
        uint32_t point_count = reader_u32(&reader);
        if (point_count > 10000000) reader.failed = 1;
        void **points = NULL;
        long made = 0;
        if (!reader.failed && point_count > 0) {
            points = malloc((size_t)point_count * sizeof(void *));
            if (!points) reader.failed = 1;
        }
        for (uint32_t j = 0; j < point_count && !reader.failed; j++) {
            double fields[9];
            for (int k = 0; k < 9; k++) fields[k] = reader_f64(&reader);
            if (reader.failed) break;
            InaPoint location = { fields[0], fields[1] };
            InaSize size = { fields[3], fields[4] };
            points[made++] = point_new(location, fields[2], size,
                                       fields[5], fields[6], fields[7],
                                       fields[8]);
        }
        if (!reader.failed) {
            void *color = NULL;
            if (has_color) {
                InaClass *cls = ina_class_named("UIColor");
                InaIMP imp = cls ? (InaIMP)ina_lookup_imp(
                                       cls->isa,
                                       "colorWithRed:green:blue:alpha:")
                                 : NULL;
                if (imp) {
                    void *(*fn)(void *, void *, double, double, double,
                                double);
                    *(void **)&fn = (void *)imp;
                    color = fn(cls, (void *)"colorWithRed:green:blue:alpha:",
                               rgba[0], rgba[1], rgba[2], rgba[3]);
                }
            }
            void *ink = ink_new(ink_type_value, color);
            release_obj(color);
            void *path = path_new(points, made);
            InaAffine affine = { transform[0], transform[1], transform[2],
                                 transform[3], transform[4],
                                 transform[5] };
            void *stroke = stroke_new(ink, path, affine, NULL);
            if (stroke) drawing_append(drawing, stroke);
            release_obj(stroke);
            release_obj(path);
            release_obj(ink);
        }
        for (long j = 0; j < made; j++) release_obj(points[j]);
        free(points);
    }
    if (reader.failed || reader.pos != reader.len) {
        if (error)
            *error = make_error(PKDrawingErrorDomain, PK_ERR_INVALID_DATA,
                                "Data is not in this runtime's INAPKD1 "
                                "drawing format (Apple-format drawing "
                                "data is not supported).");
        drawing_clear(drawing);
        release_obj(self);
        return NULL;
    }
    return self;
}

/* ---------------- PKCanvasView ---------------- */
static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}
static void canvas_defaults(InaPKCanvas *canvas) {
    release_obj(canvas->drawing);
    canvas->drawing = drawing_new_from(NULL, 0);
    release_obj(canvas->tool);
    canvas->tool = default_tool_new();
    canvas->delegate = NULL;
    canvas->drawing_policy = 0; /* Default */
    canvas->allows_finger = 0;
    canvas->ruler_active = 0;
    canvas->always_bounce_vertical = 0;
    canvas->always_bounce_horizontal = 0;
    release_obj(canvas->current_points);
    canvas->current_points = NULL;
    canvas->current_width = 1;
    canvas->stroke_start_time = 0;
    if (!canvas->live_mark) {
        canvas->live_mark = 1;
        pthread_mutex_lock(&pk_lock);
        pk_canvas_live_count++;
        pthread_mutex_unlock(&pk_lock);
    }
}
static void *canvas_init_with_frame(void *self, void *sel, InaRect frame) {
    /* UIScrollView's initWithFrame: sets frame/bounds and, via the
       shared view common-init, scroll defaults for scroll views. */
    InaIMP super_init = (InaIMP)ina_lookup_imp(&ina_def_UIScrollView.cls,
                                               "initWithFrame:");
    if (super_init) {
        void *(*fn)(void *, void *, InaRect);
        *(void **)&fn = (void *)super_init;
        fn(self, sel, frame);
    }
    canvas_defaults(self);
    return self;
}
static void *canvas_plain_init(void *self, void *sel) {
    InaRect zero = { { 0, 0 }, { 0, 0 } };
    return canvas_init_with_frame(self, sel, zero);
}
static void *canvas_drawing(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (!canvas->drawing) canvas->drawing = drawing_new_from(NULL, 0);
    return canvas->drawing;
}
static void canvas_notify(void *self, const char *selector) {
    InaPKCanvas *canvas = self;
    void *delegate = canvas->delegate;
    if (!delegate) return;
    InaIMP imp = (InaIMP)ina_lookup_imp(*(void **)delegate, selector);
    if (!imp) return;
    retain_obj(self);
    imp(delegate, (void *)selector, self);
    release_obj(self);
}
static void canvas_set_drawing(void *self, void *sel, void *drawing) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (drawing && !ina_is_kind_of(drawing, &ina_def_PKDrawing.cls))
        return; /* ignore foreign values rather than corrupting state */
    void *copy = drawing_copy_of(drawing); /* nil clears to empty */
    release_obj(canvas->drawing);
    canvas->drawing = copy;
}
static void *canvas_tool(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (!canvas->tool) canvas->tool = default_tool_new();
    return canvas->tool;
}
static void canvas_set_tool(void *self, void *sel, void *tool) {
    (void)sel;
    set_obj(&((InaPKCanvas *)self)->tool, tool);
}
static void *canvas_delegate(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->delegate;
}
static void canvas_set_delegate(void *self, void *sel, void *delegate) {
    (void)sel;
    ((InaPKCanvas *)self)->delegate = delegate; /* assign */
}
static long canvas_drawing_policy(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->drawing_policy;
}
static void canvas_set_drawing_policy(void *self, void *sel, long policy) {
    (void)sel;
    InaPKCanvas *canvas = self;
    canvas->drawing_policy = policy;
    canvas->allows_finger = policy == 1 /* AnyInput */;
}
static int canvas_allows_finger(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->allows_finger;
}
static void canvas_set_allows_finger(void *self, void *sel, int allows) {
    (void)sel;
    InaPKCanvas *canvas = self;
    canvas->allows_finger = allows;
    canvas->drawing_policy = allows ? 1 /* AnyInput */ : 0 /* Default */;
}
static int canvas_ruler_active(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->ruler_active;
}
static void canvas_set_ruler_active(void *self, void *sel, int active) {
    (void)sel; ((InaPKCanvas *)self)->ruler_active = active;
}
static int canvas_always_bounce_vertical(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->always_bounce_vertical;
}
static void canvas_set_always_bounce_vertical(void *self, void *sel,
                                              int flag) {
    (void)sel; ((InaPKCanvas *)self)->always_bounce_vertical = flag;
}
static int canvas_always_bounce_horizontal(void *self, void *sel) {
    (void)sel; return ((InaPKCanvas *)self)->always_bounce_horizontal;
}
static void canvas_set_always_bounce_horizontal(void *self, void *sel,
                                                int flag) {
    (void)sel; ((InaPKCanvas *)self)->always_bounce_horizontal = flag;
}
static void canvas_dealloc(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    release_obj(canvas->drawing);
    release_obj(canvas->tool);
    release_obj(canvas->current_points);
    if (canvas->live_mark) {
        canvas->live_mark = 0;
        pthread_mutex_lock(&pk_lock);
        pk_canvas_live_count--;
        pthread_mutex_unlock(&pk_lock);
    }
}

/* ---- ina_ programmatic-input extension ---- */
static double canvas_tool_width(InaPKCanvas *canvas) {
    if (canvas->tool &&
        ina_is_kind_of(canvas->tool, &ina_def_PKInkingTool.cls)) {
        double width = ((InaPKInk *)canvas->tool)->width;
        if (isfinite(width) && width > 0) return width;
    }
    return 1;
}
static void canvas_append_current_point(InaPKCanvas *canvas,
                                        InaPoint location) {
    double width = canvas->current_width > 0 ? canvas->current_width : 1;
    InaSize size = { width, width };
    double offset = monotonic_seconds() - canvas->stroke_start_time;
    if (!(offset >= 0)) offset = 0;
    void *point = point_new(location, offset, size, 1, 1, 0, 0);
    InaIMP add = (InaIMP)ina_lookup_imp(*(void **)canvas->current_points,
                                        "addObject:");
    if (add) add(canvas->current_points, (void *)"addObject:", point);
    release_obj(point);
}
static void canvas_ina_begin(void *self, void *sel, InaPoint point) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (canvas->current_points) {
        /* Finish the previous stroke rather than discarding it. */
        InaIMP end = (InaIMP)ina_lookup_imp(*(void **)self,
                                            "ina_endStroke");
        if (end) end(self, (void *)"ina_endStroke");
    }
    canvas->current_points =
        ina_alloc_object(&ina_def_NSMutableArray.cls);
    canvas->current_width = canvas_tool_width(canvas);
    canvas->stroke_start_time = monotonic_seconds();
    canvas_append_current_point(canvas, point);
    canvas_notify(self, "canvasViewDidBeginUsingTool:");
}
static void canvas_ina_add_point(void *self, void *sel, InaPoint point) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (!canvas->current_points) return; /* no stroke in progress */
    canvas_append_current_point(canvas, point);
}
static void canvas_ina_end(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    if (!canvas->current_points) return;
    void *points = canvas->current_points;
    canvas->current_points = NULL;
    unsigned long count = array_count(points);
    int changed = 0;
    if (count > 0) {
        void **items = malloc((size_t)count * sizeof(void *));
        for (unsigned long i = 0; i < count; i++)
            items[i] = array_at(points, i);
        void *path = path_new(items, (long)count);
        free(items);
        void *ink = NULL;
        if (canvas->tool &&
            ina_is_kind_of(canvas->tool, &ina_def_PKInkingTool.cls)) {
            InaPKInk *tool = canvas->tool;
            ink = ink_new(tool->ink_type, tool->color);
        } else if (canvas->tool &&
                   ina_is_kind_of(canvas->tool, &ina_def_PKInk.cls)) {
            ink = retain_obj(canvas->tool);
        } else {
            ink = ink_new(0, NULL);
        }
        void *stroke = stroke_new(ink, path, ina_affine_identity, NULL);
        release_obj(ink);
        release_obj(path);
        if (stroke) {
            void *drawing = canvas_drawing(self, NULL);
            void *grown = drawing_by_appending_stroke(drawing, NULL,
                                                      stroke);
            release_obj(canvas->drawing);
            canvas->drawing = grown;
            release_obj(stroke);
            changed = 1;
        }
    }
    release_obj(points);
    if (changed) canvas_notify(self, "canvasViewDrawingDidChange:");
    canvas_notify(self, "canvasViewDidEndUsingTool:");
}
static void canvas_ina_cancel(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    release_obj(canvas->current_points);
    canvas->current_points = NULL;
}
static int canvas_ina_is_drawing(void *self, void *sel) {
    (void)sel;
    return ((InaPKCanvas *)self)->current_points != NULL;
}
static unsigned long canvas_ina_current_count(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    return canvas->current_points ? array_count(canvas->current_points)
                                   : 0;
}
static void canvas_ina_add_stroke(void *self, void *sel, void *stroke) {
    (void)sel;
    if (!stroke || !ina_is_kind_of(stroke, &ina_def_PKStroke.cls))
        return;
    InaPKCanvas *canvas = self;
    void *drawing = canvas_drawing(self, NULL);
    void *grown = drawing_by_appending_stroke(drawing, NULL, stroke);
    release_obj(canvas->drawing);
    canvas->drawing = grown;
    canvas_notify(self, "canvasViewDrawingDidChange:");
}
static void canvas_ina_clear(void *self, void *sel) {
    (void)sel;
    InaPKCanvas *canvas = self;
    void *drawing = canvas_drawing(self, NULL);
    int had_strokes = ((InaPKDrawing *)drawing)->count > 0;
    release_obj(canvas->drawing);
    canvas->drawing = drawing_new_from(NULL, 0);
    if (had_strokes) canvas_notify(self, "canvasViewDrawingDidChange:");
}

/* ---------------- host probes ---------------- */
int ina_gamekit_server_supported(void) { return 0; }
long ina_gamekit_local_authenticated(void) {
    pthread_mutex_lock(&gk_lock);
    long authenticated = local_authenticated_locked();
    pthread_mutex_unlock(&gk_lock);
    return authenticated;
}
long ina_gamekit_recorded_score_count(void) {
    pthread_mutex_lock(&gk_lock);
    long count = gk_record_count;
    pthread_mutex_unlock(&gk_lock);
    return count;
}
int ina_pencilkit_rendering_supported(void) { return 0; }
long ina_pencil_canvas_count(void) {
    pthread_mutex_lock(&pk_lock);
    long count = pk_canvas_live_count;
    pthread_mutex_unlock(&pk_lock);
    return count;
}

/* ---------------- class definitions ---------------- */
#define METHODS(name) {sizeof(name) / sizeof(name[0]), name}
#define NO_METHODS {0, NULL}
#define RECT_TYPE "{CGRect={CGPoint=dd}{CGSize=dd}}"
#define POINT_TYPE "{CGPoint=dd}"
#define SIZE_TYPE "{CGSize=dd}"
#define AFFINE_TYPE "{CGAffineTransform=dddddd}"

static const InaHostMethod gkplayer_methods[] = {
    {"init", "@16@0:8", (void *)player_init},
    {"playerID", "@16@0:8", (void *)player_id},
    {"gamePlayerID", "@16@0:8", (void *)player_id},
    {"teamPlayerID", "@16@0:8", (void *)player_id},
    {"displayName", "@16@0:8", (void *)player_display_name},
    {"alias", "@16@0:8", (void *)player_alias},
    {"isGuest", "B16@0:8", (void *)player_is_guest},
    {"dealloc", "v16@0:8", (void *)player_dealloc},
};
InaHostClassDef ina_def_GKPlayer = {
    .methods = METHODS(gkplayer_methods), .class_methods = NO_METHODS,
    .name = "GKPlayer", .super_name = "NSObject",
    .instance_size = sizeof(InaGKPlayer),
};
static const InaHostMethod gklocalplayer_methods[] = {
    {"isAuthenticated", "B16@0:8", (void *)player_is_authenticated},
    {"isUnderage", "B16@0:8", (void *)player_always_no},
    {"isMultiplayerGamingRestricted", "B16@0:8",
     (void *)player_always_no},
    {"authenticateHandler", "@16@0:8", (void *)player_auth_handler},
    {"setAuthenticateHandler:", "v24@0:8@?16",
     (void *)player_set_auth_handler},
};
static const InaHostMethod gklocalplayer_class_methods[] = {
    {"localPlayer", "@16@0:8", (void *)player_local},
};
InaHostClassDef ina_def_GKLocalPlayer = {
    .methods = METHODS(gklocalplayer_methods),
    .class_methods = METHODS(gklocalplayer_class_methods),
    .name = "GKLocalPlayer", .super_name = "GKPlayer",
    .instance_size = sizeof(InaGKPlayer),
};

static const InaHostMethod gkscore_methods[] = {
    {"init", "@16@0:8", (void *)score_init},
    {"initWithLeaderboardIdentifier:", "@24@0:8@16",
     (void *)score_init_with_id},
    {"leaderboardIdentifier", "@16@0:8", (void *)score_leaderboard_id},
    {"value", "q16@0:8", (void *)score_value},
    {"setValue:", "v24@0:8q16", (void *)score_set_value},
    {"context", "Q16@0:8", (void *)score_context},
    {"setContext:", "v24@0:8Q16", (void *)score_set_context},
    {"player", "@16@0:8", (void *)score_player},
    {"date", "@16@0:8", (void *)score_date},
    {"rank", "q16@0:8", (void *)score_rank},
    {"formattedValue", "@16@0:8", (void *)score_formatted_value},
    {"shouldSetDefaultLeaderboard", "B16@0:8",
     (void *)score_should_set_default},
    {"setShouldSetDefaultLeaderboard:", "v20@0:8B16",
     (void *)score_set_should_set_default},
    {"dealloc", "v16@0:8", (void *)score_dealloc},
};
static const InaHostMethod gkscore_class_methods[] = {
    {"reportScores:withCompletionHandler:", "v32@0:8@16@?24",
     (void *)score_report},
};
InaHostClassDef ina_def_GKScore = {
    .methods = METHODS(gkscore_methods),
    .class_methods = METHODS(gkscore_class_methods),
    .name = "GKScore", .super_name = "NSObject",
    .instance_size = sizeof(InaGKScore),
};

static const InaHostMethod gkleaderboard_methods[] = {
    {"init", "@16@0:8", (void *)leaderboard_init},
    {"initWithIdentifier:", "@24@0:8@16",
     (void *)leaderboard_init_with_id},
    {"identifier", "@16@0:8", (void *)leaderboard_identifier},
    {"setIdentifier:", "v24@0:8@16", (void *)leaderboard_set_identifier},
    {"title", "@16@0:8", (void *)leaderboard_title},
    {"setTitle:", "v24@0:8@16", (void *)leaderboard_set_title},
    {"groupIdentifier", "@16@0:8", (void *)leaderboard_group_id},
    {"playerScope", "q16@0:8", (void *)leaderboard_player_scope},
    {"setPlayerScope:", "v24@0:8q16",
     (void *)leaderboard_set_player_scope},
    {"timeScope", "q16@0:8", (void *)leaderboard_time_scope},
    {"setTimeScope:", "v24@0:8q16", (void *)leaderboard_set_time_scope},
    {"range", "{_NSRange=QQ}16@0:8", (void *)leaderboard_range},
    {"setRange:", "v32@0:8{_NSRange=QQ}16",
     (void *)leaderboard_set_range},
    {"maxRange", "Q16@0:8", (void *)leaderboard_max_range},
    {"scores", "@16@0:8", (void *)leaderboard_scores},
    {"localPlayerScore", "@16@0:8",
     (void *)leaderboard_local_player_score},
    {"loadScoresWithCompletionHandler:", "v24@0:8@?16",
     (void *)leaderboard_load_scores},
    {"dealloc", "v16@0:8", (void *)leaderboard_dealloc},
};
static const InaHostMethod gkleaderboard_class_methods[] = {
    {"loadLeaderboardsWithCompletionHandler:", "v24@0:8@?16",
     (void *)leaderboard_load_all},
    {"submitScore:context:player:completionHandler:",
     "v48@0:8q16Q24@32@?40", (void *)leaderboard_submit},
    {"submitScore:context:player:leaderboardIdentifier:"
     "completionHandler:",
     "v56@0:8q16Q24@32@40@?48", (void *)leaderboard_submit_id},
};
InaHostClassDef ina_def_GKLeaderboard = {
    .methods = METHODS(gkleaderboard_methods),
    .class_methods = METHODS(gkleaderboard_class_methods),
    .name = "GKLeaderboard", .super_name = "NSObject",
    .instance_size = sizeof(InaGKLeaderboard),
};

static const InaHostMethod pkink_methods[] = {
    {"init", "@16@0:8", (void *)ink_plain_init},
    {"initWithInkType:color:", "@32@0:8q16@24", (void *)ink_init},
    {"inkType", "q16@0:8", (void *)ink_type},
    {"color", "@16@0:8", (void *)ink_color},
    {"dealloc", "v16@0:8", (void *)ink_dealloc},
};
InaHostClassDef ina_def_PKInk = {
    .methods = METHODS(pkink_methods), .class_methods = NO_METHODS,
    .name = "PKInk", .super_name = "NSObject",
    .instance_size = sizeof(InaPKInk),
};
static const InaHostMethod pktool_methods[] = {
    {"initWithInkType:color:width:", "@40@0:8q16@24d32",
     (void *)tool_init},
    {"width", "d16@0:8", (void *)tool_width},
};
InaHostClassDef ina_def_PKInkingTool = {
    .methods = METHODS(pktool_methods), .class_methods = NO_METHODS,
    .name = "PKInkingTool", .super_name = "PKInk",
    .instance_size = sizeof(InaPKInk),
};

static const InaHostMethod pkpoint_methods[] = {
    {"init", "@16@0:8", (void *)point_plain_init},
    {"initWithLocation:timeOffset:size:opacity:force:azimuth:"
     "altitude:",
     "@88@0:8" POINT_TYPE "16d32" SIZE_TYPE "40d56d64d72d80",
     (void *)point_init},
    {"location", POINT_TYPE "16@0:8", (void *)point_location},
    {"timeOffset", "d16@0:8", (void *)point_time_offset},
    {"size", SIZE_TYPE "16@0:8", (void *)point_size},
    {"opacity", "d16@0:8", (void *)point_opacity},
    {"force", "d16@0:8", (void *)point_force},
    {"azimuth", "d16@0:8", (void *)point_azimuth},
    {"altitude", "d16@0:8", (void *)point_altitude},
};
InaHostClassDef ina_def_PKStrokePoint = {
    .methods = METHODS(pkpoint_methods), .class_methods = NO_METHODS,
    .name = "PKStrokePoint", .super_name = "NSObject",
    .instance_size = sizeof(InaPKPoint),
};

static const InaHostMethod pkpath_methods[] = {
    {"init", "@16@0:8", (void *)path_plain_init},
    {"initWithControlPoints:creationDate:", "@32@0:8@16@24",
     (void *)path_init_with_points},
    {"count", "Q16@0:8", (void *)path_count},
    {"pointAtIndex:", "@24@0:8Q16", (void *)path_point_at},
    {"objectAtIndexedSubscript:", "@24@0:8Q16", (void *)path_point_at},
    {"controlPoints", "@16@0:8", (void *)path_control_points},
    {"creationDate", "@16@0:8", (void *)path_creation_date},
    {"bounds", RECT_TYPE "16@0:8", (void *)path_bounds},
    {"dealloc", "v16@0:8", (void *)path_dealloc},
};
InaHostClassDef ina_def_PKStrokePath = {
    .methods = METHODS(pkpath_methods), .class_methods = NO_METHODS,
    .name = "PKStrokePath", .super_name = "NSObject",
    .instance_size = sizeof(InaPKPath),
};

static const InaHostMethod pkstroke_methods[] = {
    {"init", "@16@0:8", (void *)stroke_plain_init},
    {"initWithInk:path:transform:mask:",
     "@88@0:8@16@24" AFFINE_TYPE "32@80", (void *)stroke_init},
    {"ink", "@16@0:8", (void *)stroke_ink},
    {"path", "@16@0:8", (void *)stroke_path},
    {"transform", AFFINE_TYPE "16@0:8", (void *)stroke_transform},
    {"mask", "@16@0:8", (void *)stroke_mask},
    {"renderBounds", RECT_TYPE "16@0:8", (void *)stroke_render_bounds},
    {"dealloc", "v16@0:8", (void *)stroke_dealloc},
};
InaHostClassDef ina_def_PKStroke = {
    .methods = METHODS(pkstroke_methods), .class_methods = NO_METHODS,
    .name = "PKStroke", .super_name = "NSObject",
    .instance_size = sizeof(InaPKStroke),
};

static const InaHostMethod pkdrawing_methods[] = {
    {"init", "@16@0:8", (void *)drawing_plain_init},
    {"initWithStrokes:", "@24@0:8@16", (void *)drawing_init_with_strokes},
    {"initWithData:error:", "@32@0:8@16^@24",
     (void *)drawing_init_with_data},
    {"strokes", "@16@0:8", (void *)drawing_strokes},
    {"bounds", RECT_TYPE "16@0:8", (void *)drawing_bounds},
    {"dataRepresentation", "@16@0:8",
     (void *)drawing_data_representation},
    {"drawingByAppendingDrawing:", "@24@0:8@16",
     (void *)drawing_by_appending_drawing},
    {"drawingByAppendingStroke:", "@24@0:8@16",
     (void *)drawing_by_appending_stroke},
    {"imageFromRect:scale:", "@40@0:8" RECT_TYPE "16d32",
     (void *)drawing_image},
    {"dealloc", "v16@0:8", (void *)drawing_dealloc},
};
InaHostClassDef ina_def_PKDrawing = {
    .methods = METHODS(pkdrawing_methods), .class_methods = NO_METHODS,
    .name = "PKDrawing", .super_name = "NSObject",
    .instance_size = sizeof(InaPKDrawing),
};

static const InaHostMethod pkcanvas_methods[] = {
    {"initWithFrame:", "@48@0:8" RECT_TYPE "16",
     (void *)canvas_init_with_frame},
    {"init", "@16@0:8", (void *)canvas_plain_init},
    {"drawing", "@16@0:8", (void *)canvas_drawing},
    {"setDrawing:", "v24@0:8@16", (void *)canvas_set_drawing},
    {"tool", "@16@0:8", (void *)canvas_tool},
    {"setTool:", "v24@0:8@16", (void *)canvas_set_tool},
    {"delegate", "@16@0:8", (void *)canvas_delegate},
    {"setDelegate:", "v24@0:8@16", (void *)canvas_set_delegate},
    {"drawingPolicy", "q16@0:8", (void *)canvas_drawing_policy},
    {"setDrawingPolicy:", "v24@0:8q16",
     (void *)canvas_set_drawing_policy},
    {"allowsFingerDrawing", "B16@0:8", (void *)canvas_allows_finger},
    {"setAllowsFingerDrawing:", "v20@0:8B16",
     (void *)canvas_set_allows_finger},
    {"isRulerActive", "B16@0:8", (void *)canvas_ruler_active},
    {"setRulerActive:", "v20@0:8B16", (void *)canvas_set_ruler_active},
    {"alwaysBounceVertical", "B16@0:8",
     (void *)canvas_always_bounce_vertical},
    {"setAlwaysBounceVertical:", "v20@0:8B16",
     (void *)canvas_set_always_bounce_vertical},
    {"alwaysBounceHorizontal", "B16@0:8",
     (void *)canvas_always_bounce_horizontal},
    {"setAlwaysBounceHorizontal:", "v20@0:8B16",
     (void *)canvas_set_always_bounce_horizontal},
    {"ina_beginStrokeAtPoint:", "v32@0:8" POINT_TYPE "16",
     (void *)canvas_ina_begin},
    {"ina_addPointToCurrentStroke:", "v32@0:8" POINT_TYPE "16",
     (void *)canvas_ina_add_point},
    {"ina_endStroke", "v16@0:8", (void *)canvas_ina_end},
    {"ina_cancelCurrentStroke", "v16@0:8", (void *)canvas_ina_cancel},
    {"ina_isDrawingStroke", "B16@0:8", (void *)canvas_ina_is_drawing},
    {"ina_currentStrokePointCount", "Q16@0:8",
     (void *)canvas_ina_current_count},
    {"ina_addStroke:", "v24@0:8@16", (void *)canvas_ina_add_stroke},
    {"ina_clearDrawing", "v16@0:8", (void *)canvas_ina_clear},
    {"dealloc", "v16@0:8", (void *)canvas_dealloc},
};
InaHostClassDef ina_def_PKCanvasView = {
    .methods = METHODS(pkcanvas_methods), .class_methods = NO_METHODS,
    .name = "PKCanvasView", .super_name = "UIScrollView",
    .instance_size = sizeof(InaPKCanvas),
};
#undef METHODS
#undef NO_METHODS
#undef RECT_TYPE
#undef POINT_TYPE
#undef SIZE_TYPE
#undef AFFINE_TYPE

/* ---------------- registration + symbols ---------------- */
__attribute__((constructor)) static void register_game_pencil(void) {
    ina_register_host_class(&ina_def_GKPlayer);
    ina_register_host_class(&ina_def_GKLocalPlayer);
    ina_register_host_class(&ina_def_GKScore);
    ina_register_host_class(&ina_def_GKLeaderboard);
    ina_register_host_class(&ina_def_PKInk);
    ina_register_host_class(&ina_def_PKInkingTool);
    ina_register_host_class(&ina_def_PKStrokePoint);
    ina_register_host_class(&ina_def_PKStrokePath);
    ina_register_host_class(&ina_def_PKStroke);
    ina_register_host_class(&ina_def_PKDrawing);
    ina_register_host_class(&ina_def_PKCanvasView);
}

struct InaSym { const char *name; void *addr; };
#define CLS_SYM(n) {"_OBJC_CLASS_$_" #n, &ina_def_##n.cls}, \
                   {"_OBJC_METACLASS_$_" #n, &ina_def_##n.meta}
const struct InaSym ina_game_pencil_symbols[] = {
    CLS_SYM(GKPlayer), CLS_SYM(GKLocalPlayer), CLS_SYM(GKScore),
    CLS_SYM(GKLeaderboard), CLS_SYM(PKInk), CLS_SYM(PKInkingTool),
    CLS_SYM(PKStrokePoint), CLS_SYM(PKStrokePath), CLS_SYM(PKStroke),
    CLS_SYM(PKDrawing), CLS_SYM(PKCanvasView),
    {"_GKErrorDomain", &GKErrorDomain},
    {"_PKDrawingErrorDomain", &PKDrawingErrorDomain},
    {"_ina_gamekit_server_supported",
     (void *)ina_gamekit_server_supported},
    {"_ina_gamekit_local_authenticated",
     (void *)ina_gamekit_local_authenticated},
    {"_ina_gamekit_recorded_score_count",
     (void *)ina_gamekit_recorded_score_count},
    {"_ina_pencilkit_rendering_supported",
     (void *)ina_pencilkit_rendering_supported},
    {"_ina_pencil_canvas_count", (void *)ina_pencil_canvas_count},
    {NULL, NULL},
};
const int ina_game_pencil_symbol_count =
    (int)(sizeof(ina_game_pencil_symbols) /
          sizeof(ina_game_pencil_symbols[0])) - 1;
const int ina_game_pencil_count =
    (int)(sizeof(ina_game_pencil_symbols) /
          sizeof(ina_game_pencil_symbols[0])) - 1;
