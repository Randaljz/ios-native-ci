/* Clean-room libdispatch core: serial/concurrent queues on pthreads,
   blocks, once, semaphore, group, after. Main queue is drained by the
   UI run loop (UIApplicationMain) or dispatch_main. No Apple code. */
#define _GNU_SOURCE
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* ---- blocks ABI (public layout guests are compiled against) ---- */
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

char _NSConcreteStackBlock[32];
char _NSConcreteGlobalBlock[32];
char _NSConcreteMallocBlock[32];

static void *ina_block_copy(const void *src) {
    if (!src) return NULL;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return (void *)src;
    unsigned long size = b->descriptor ? b->descriptor->size : sizeof(*b);
    if (size < sizeof(*b)) size = sizeof(*b);
    struct InaBlock *copy = malloc(size);
    memcpy(copy, src, size);
    copy->isa = _NSConcreteMallocBlock;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->copy)
        b->descriptor->copy(copy, src);
    return copy;
}
static void ina_block_release(const void *src) {
    if (!src) return;
    const struct InaBlock *b = src;
    if (b->flags & INA_BLOCK_IS_GLOBAL) return;
    if ((b->flags & INA_BLOCK_HAS_COPY_DISPOSE) && b->descriptor->dispose)
        b->descriptor->dispose(src);
    free((void *)src);
}
static void ina_block_object_assign(void **dst, const void *obj, int flags) {
    (void)flags;
    *dst = (void *)obj; /* object captures: runtime refcount is forgiving */
}
static void ina_block_object_dispose(const void *obj, int flags) {
    (void)obj; (void)flags;
}

/* ---- queues ---- */
typedef struct InaWork {
    void (*fn)(void *);
    void *ctx;
    void *block; /* copied block or NULL */
    int done;
    pthread_cond_t cond;
    struct InaWork *next;
} InaWork;

typedef struct InaQueue {
    char label[64];
    int concurrent;
    int is_main;
    pthread_t worker;
    int worker_started;
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    InaWork *head, *tail;
} InaQueue;

static InaQueue main_queue = { .label = "com.apple.main-thread", .is_main = 1,
    .mutex = PTHREAD_MUTEX_INITIALIZER, .cond = PTHREAD_COND_INITIALIZER };
static InaQueue global_queue = { .label = "com.apple.root.default-qos",
    .concurrent = 1, .mutex = PTHREAD_MUTEX_INITIALIZER,
    .cond = PTHREAD_COND_INITIALIZER };

static void work_run(InaWork *w) {
    if (w->block) {
        struct InaBlock *b = w->block;
        b->invoke(b);
        ina_block_release(b);
    } else if (w->fn) {
        w->fn(w->ctx);
    }
}

static void *worker_main(void *arg) {
    InaQueue *q = arg;
    for (;;) {
        pthread_mutex_lock(&q->mutex);
        while (!q->head) pthread_cond_wait(&q->cond, &q->mutex);
        InaWork *w = q->head;
        q->head = w->next;
        if (!q->head) q->tail = NULL;
        pthread_mutex_unlock(&q->mutex);
        work_run(w);
        pthread_mutex_lock(&q->mutex);
        w->done = 1;
        pthread_cond_broadcast(&w->cond);
        pthread_mutex_unlock(&q->mutex);
        /* async work items leak one small struct per item in this
           subset; sync items live on the caller's stack. */
    }
    return NULL;
}

static void queue_ensure_worker(InaQueue *q) {
    if (q->is_main || q->worker_started) return;
    q->worker_started = 1;
    pthread_create(&q->worker, NULL, worker_main, q);
    pthread_detach(q->worker);
}

static void queue_push(InaQueue *q, InaWork *w) {
    queue_ensure_worker(q);
    pthread_mutex_lock(&q->mutex);
    w->next = NULL;
    if (q->tail) q->tail->next = w; else q->head = w;
    q->tail = w;
    pthread_cond_signal(&q->cond);
    pthread_mutex_unlock(&q->mutex);
}

static InaQueue *ina_dispatch_queue_create(const char *label, void *attr) {
    InaQueue *q = calloc(1, sizeof(*q));
    if (label) strncpy(q->label, label, sizeof(q->label) - 1);
    q->concurrent = attr != NULL; /* DISPATCH_QUEUE_CONCURRENT sentinel */
    pthread_mutex_init(&q->mutex, NULL);
    pthread_cond_init(&q->cond, NULL);
    return q;
}
static InaQueue *ina_dispatch_get_main_queue(void) { return &main_queue; }
static InaQueue *ina_dispatch_get_global_queue(long priority, unsigned long flags) {
    (void)priority; (void)flags;
    return &global_queue;
}
static const char *ina_dispatch_queue_get_label(InaQueue *q) {
    return q ? q->label : "";
}

static void ina_dispatch_async(InaQueue *q, void *block) {
    if (!q || !block) return;
    InaWork *w = calloc(1, sizeof(*w));
    w->block = ina_block_copy(block);
    pthread_cond_init(&w->cond, NULL);
    queue_push(q, w);
    /* async work items leak one small struct per item in this subset;
       acceptable for CI guests, noted in docs. */
}
static void ina_dispatch_async_f(InaQueue *q, void *ctx, void (*fn)(void *)) {
    if (!q || !fn) return;
    InaWork *w = calloc(1, sizeof(*w));
    w->fn = fn; w->ctx = ctx;
    pthread_cond_init(&w->cond, NULL);
    queue_push(q, w);
}
static void ina_dispatch_sync(InaQueue *q, void *block) {
    if (!q || !block) return;
    if (q->is_main) { /* already on the main thread in our guests */
        struct InaBlock *b = block;
        b->invoke(b);
        return;
    }
    InaWork w = {0};
    w.block = ina_block_copy(block);
    pthread_cond_init(&w.cond, NULL);
    queue_push(q, &w);
    pthread_mutex_lock(&q->mutex);
    while (!w.done) pthread_cond_wait(&w.cond, &q->mutex);
    pthread_mutex_unlock(&q->mutex);
    pthread_cond_destroy(&w.cond);
}
static void ina_dispatch_sync_f(InaQueue *q, void *ctx, void (*fn)(void *)) {
    if (!q || !fn) return;
    if (q->is_main) { fn(ctx); return; }
    InaWork w = {0};
    w.fn = fn; w.ctx = ctx;
    pthread_cond_init(&w.cond, NULL);
    queue_push(q, &w);
    pthread_mutex_lock(&q->mutex);
    while (!w.done) pthread_cond_wait(&w.cond, &q->mutex);
    pthread_mutex_unlock(&q->mutex);
    pthread_cond_destroy(&w.cond);
}

void ina_dispatch_drain_main(void) {
    for (;;) {
        pthread_mutex_lock(&main_queue.mutex);
        InaWork *w = main_queue.head;
        if (w) {
            main_queue.head = w->next;
            if (!main_queue.head) main_queue.tail = NULL;
        }
        pthread_mutex_unlock(&main_queue.mutex);
        if (!w) return;
        work_run(w);
    }
}
static void ina_dispatch_main(void) { ina_dispatch_drain_main(); }

static long long ina_dispatch_time(long long when, long long delta_ns) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long now = (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    if (when == 0) when = now;
    return when + delta_ns;
}
struct AfterArgs { InaQueue *q; void *block; long long delay_ns; };
static void *after_main(void *arg) {
    struct AfterArgs *a = arg;
    if (a->delay_ns > 0) {
        struct timespec ts = { a->delay_ns / 1000000000LL,
                               a->delay_ns % 1000000000LL };
        nanosleep(&ts, NULL);
    }
    InaWork *w = calloc(1, sizeof(*w));
    w->block = a->block;
    pthread_cond_init(&w->cond, NULL);
    queue_push(a->q, w);
    free(a);
    return NULL;
}
static void ina_dispatch_after(long long when, InaQueue *q, void *block) {
    if (!q || !block) return;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    long long now = (long long)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    struct AfterArgs *a = malloc(sizeof(*a));
    a->q = q;
    a->block = ina_block_copy(block);
    a->delay_ns = when > now ? when - now : 0;
    pthread_t t;
    pthread_create(&t, NULL, after_main, a);
    pthread_detach(t);
}

static pthread_mutex_t once_mutex = PTHREAD_MUTEX_INITIALIZER;
static void ina_dispatch_once(long *predicate, void *block) {
    if (!predicate || !block) return;
    pthread_mutex_lock(&once_mutex);
    if (*predicate == 0) {
        struct InaBlock *b = block;
        b->invoke(b);
        *predicate = ~0L;
    }
    pthread_mutex_unlock(&once_mutex);
}
static void ina_dispatch_once_f(long *predicate, void *ctx, void (*fn)(void *)) {
    if (!predicate || !fn) return;
    pthread_mutex_lock(&once_mutex);
    if (*predicate == 0) { fn(ctx); *predicate = ~0L; }
    pthread_mutex_unlock(&once_mutex);
}

/* ---- semaphore ---- */
typedef struct { long value; pthread_mutex_t mutex; pthread_cond_t cond; } InaSem;
static InaSem *ina_dispatch_semaphore_create(long value) {
    InaSem *s = calloc(1, sizeof(*s));
    s->value = value;
    pthread_mutex_init(&s->mutex, NULL);
    pthread_cond_init(&s->cond, NULL);
    return s;
}
static long ina_dispatch_semaphore_wait(InaSem *s, long long timeout) {
    (void)timeout;
    pthread_mutex_lock(&s->mutex);
    while (s->value <= 0) pthread_cond_wait(&s->cond, &s->mutex);
    s->value--;
    pthread_mutex_unlock(&s->mutex);
    return 0;
}
static long ina_dispatch_semaphore_signal(InaSem *s) {
    pthread_mutex_lock(&s->mutex);
    s->value++;
    pthread_cond_signal(&s->cond);
    pthread_mutex_unlock(&s->mutex);
    return 0;
}

/* ---- group ---- */
typedef struct { long count; pthread_mutex_t mutex; pthread_cond_t cond; } InaGroup;
static InaGroup *ina_dispatch_group_create(void) {
    InaGroup *g = calloc(1, sizeof(*g));
    pthread_mutex_init(&g->mutex, NULL);
    pthread_cond_init(&g->cond, NULL);
    return g;
}
static void ina_dispatch_group_enter(InaGroup *g) {
    pthread_mutex_lock(&g->mutex); g->count++; pthread_mutex_unlock(&g->mutex);
}
static void ina_dispatch_group_leave(InaGroup *g) {
    pthread_mutex_lock(&g->mutex);
    if (--g->count <= 0) pthread_cond_broadcast(&g->cond);
    pthread_mutex_unlock(&g->mutex);
}
static long ina_dispatch_group_wait(InaGroup *g, long long timeout) {
    (void)timeout;
    pthread_mutex_lock(&g->mutex);
    while (g->count > 0) pthread_cond_wait(&g->cond, &g->mutex);
    pthread_mutex_unlock(&g->mutex);
    return 0;
}
static void ina_dispatch_group_async(InaGroup *g, InaQueue *q, void *block) {
    ina_dispatch_group_enter(g);
    /* wrap: run block then leave, via a heap context and async_f */
    struct Wrap { InaGroup *g; void *block; } *wrap = malloc(sizeof(*wrap));
    wrap->g = g;
    wrap->block = ina_block_copy(block);
    extern void ina_group_trampoline(void *);
    ina_dispatch_async_f(q, wrap, ina_group_trampoline);
}
void ina_group_trampoline(void *arg) {
    struct Wrap { InaGroup *g; void *block; } *wrap = arg;
    struct InaBlock *b = wrap->block;
    b->invoke(b);
    ina_block_release(b);
    ina_dispatch_group_leave(wrap->g);
    free(wrap);
}
static void ina_dispatch_release(void *obj) { (void)obj; }
static void ina_dispatch_retain(void *obj) { (void)obj; }

struct InaSym { const char *name; void *addr; };
const struct InaSym ina_dispatch_symbols[] = {
    {"_dispatch_queue_create", (void *)ina_dispatch_queue_create},
    {"_dispatch_get_main_queue", (void *)ina_dispatch_get_main_queue},
    {"_dispatch_get_global_queue", (void *)ina_dispatch_get_global_queue},
    {"_dispatch_queue_get_label", (void *)ina_dispatch_queue_get_label},
    {"_dispatch_async", (void *)ina_dispatch_async},
    {"_dispatch_async_f", (void *)ina_dispatch_async_f},
    {"_dispatch_sync", (void *)ina_dispatch_sync},
    {"_dispatch_sync_f", (void *)ina_dispatch_sync_f},
    {"_dispatch_main", (void *)ina_dispatch_main},
    {"_dispatch_time", (void *)ina_dispatch_time},
    {"_dispatch_after", (void *)ina_dispatch_after},
    {"_dispatch_once", (void *)ina_dispatch_once},
    {"_dispatch_once_f", (void *)ina_dispatch_once_f},
    {"_dispatch_semaphore_create", (void *)ina_dispatch_semaphore_create},
    {"_dispatch_semaphore_wait", (void *)ina_dispatch_semaphore_wait},
    {"_dispatch_semaphore_signal", (void *)ina_dispatch_semaphore_signal},
    {"_dispatch_group_create", (void *)ina_dispatch_group_create},
    {"_dispatch_group_enter", (void *)ina_dispatch_group_enter},
    {"_dispatch_group_leave", (void *)ina_dispatch_group_leave},
    {"_dispatch_group_wait", (void *)ina_dispatch_group_wait},
    {"_dispatch_group_async", (void *)ina_dispatch_group_async},
    {"_dispatch_release", (void *)ina_dispatch_release},
    {"_dispatch_retain", (void *)ina_dispatch_retain},
    {"__Block_copy", (void *)ina_block_copy},
    {"__Block_release", (void *)ina_block_release},
    {"__Block_object_assign", (void *)ina_block_object_assign},
    {"__Block_object_dispose", (void *)ina_block_object_dispose},
    {"__NSConcreteStackBlock", _NSConcreteStackBlock},
    {"__NSConcreteGlobalBlock", _NSConcreteGlobalBlock},
    {"__NSConcreteMallocBlock", _NSConcreteMallocBlock},
    {NULL, NULL},
};
const int ina_dispatch_symbol_count =
    (int)(sizeof(ina_dispatch_symbols) / sizeof(ina_dispatch_symbols[0])) - 1;
