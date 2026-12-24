/* Clean-room UITouch / UIEvent subset for touch delivery. The
   touches set is the runtime's existing NSSet (src/dataweb.c, same
   {isa, items, count, cap} layout as InaNSSet in ina_ui.h).
   All coordinates are window points unless converted by
   locationInView:. No Apple code. */
#define _GNU_SOURCE
#include "ina_touch.h"
#include <stdlib.h>
#include <string.h>

extern InaHostClassDef ina_def_UITouch, ina_def_UIEvent, ina_def_NSSet;

static void retain_obj(void *o) {
    if (o) ina_set_refcount(o, ina_refcount(o) + 1);
}

/* Build an NSSet (existing class in dataweb.c) around touches. */
static void *set_new_with(InaClass *cls, void **items, long count) {
    InaNSSet *s = ina_alloc_object(cls);
    for (long i = 0; i < count; i++) {
        if (!items[i]) continue;
        int dup = 0;
        for (long j = 0; j < s->count; j++)
            if (s->items[j] == items[i]) dup = 1;
        if (dup) continue;
        if (s->count == s->cap) {
            s->cap = s->cap ? s->cap * 2 : 4;
            s->items = realloc(s->items, sizeof(void *) * (size_t)s->cap);
        }
        retain_obj(items[i]);
        s->items[s->count++] = items[i];
    }
    return s;
}

/* ---------- UITouch ---------- */
void *ina_touch_object_new(long phase, InaPoint point, InaPoint previous,
                           void *view, void *window, double timestamp,
                           long tap_count, double force, long pointer_id) {
    InaUITouch *t = ina_alloc_object(&ina_def_UITouch.cls);
    t->phase = phase;
    t->window_point = point;
    t->previous_window_point = previous;
    retain_obj(view);
    retain_obj(window);
    t->view = view;
    t->window = window;
    t->timestamp = timestamp;
    t->tap_count = tap_count > 0 ? tap_count : 1;
    t->type = 0; /* direct */
    t->force = force;
    t->pointer_id = pointer_id;
    return t;
}
static long touch_phase(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->phase;
}
static double touch_timestamp(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->timestamp;
}
static long touch_tap_count(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->tap_count;
}
static long touch_type(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->type;
}
static void *touch_view(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->view;
}
static void *touch_window(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->window;
}
static double touch_force(void *self, void *sel) {
    (void)sel;
    return ((InaUITouch *)self)->force;
}
static double touch_max_force(void *self, void *sel) {
    (void)self; (void)sel;
    return 1.0;
}
/* Window point -> view coordinates. nil view means window coords.
   Absolute frames already include scroll offsets, so a plain
   subtraction is correct for nested/scrolled views (no transforms
   exist in this runtime yet). */
static InaPoint touch_location_in_view(void *self, void *sel, void *view) {
    (void)sel;
    InaUITouch *t = self;
    if (!view) return t->window_point;
    InaRect abs = ina_view_absolute_frame(view);
    InaUIView *v = view;
    return (InaPoint){t->window_point.x - abs.origin.x + v->bounds.origin.x,
                      t->window_point.y - abs.origin.y + v->bounds.origin.y};
}
static InaPoint touch_previous_in_view(void *self, void *sel, void *view) {
    (void)sel;
    InaUITouch *t = self;
    if (!view) return t->previous_window_point;
    InaRect abs = ina_view_absolute_frame(view);
    InaUIView *v = view;
    return (InaPoint){
        t->previous_window_point.x - abs.origin.x + v->bounds.origin.x,
        t->previous_window_point.y - abs.origin.y + v->bounds.origin.y};
}
static const InaHostMethod uitouch_methods[] = {
    {"phase", "q16@0:8", (void *)touch_phase},
    {"timestamp", "d16@0:8", (void *)touch_timestamp},
    {"tapCount", "q16@0:8", (void *)touch_tap_count},
    {"type", "q16@0:8", (void *)touch_type},
    {"view", "@16@0:8", (void *)touch_view},
    {"window", "@16@0:8", (void *)touch_window},
    {"force", "d16@0:8", (void *)touch_force},
    {"maximumPossibleForce", "d16@0:8", (void *)touch_max_force},
    {"locationInView:", "{CGPoint=dd}24@0:8@16",
     (void *)touch_location_in_view},
    {"previousLocationInView:", "{CGPoint=dd}24@0:8@16",
     (void *)touch_previous_in_view},
};
InaHostClassDef ina_def_UITouch = {
    .methods = {sizeof(uitouch_methods) / sizeof(uitouch_methods[0]),
                uitouch_methods},
    .class_methods = {0, NULL},
    .name = "UITouch", .super_name = "NSObject",
    .instance_size = sizeof(InaUITouch),
};

/* ---------- UIEvent ---------- */
void *ina_event_object_new(void *touch) {
    InaUIEvent *e = ina_alloc_object(&ina_def_UIEvent.cls);
    e->type = 0; /* touches */
    e->subtype = 0;
    e->timestamp = touch ? ((InaUITouch *)touch)->timestamp : 0;
    e->touches = set_new_with(&ina_def_NSSet.cls, &touch, touch ? 1 : 0);
    return e;
}
static long event_type(void *self, void *sel) {
    (void)sel;
    return ((InaUIEvent *)self)->type;
}
static long event_subtype(void *self, void *sel) {
    (void)sel;
    return ((InaUIEvent *)self)->subtype;
}
static double event_timestamp(void *self, void *sel) {
    (void)sel;
    return ((InaUIEvent *)self)->timestamp;
}
static void *event_all_touches(void *self, void *sel) {
    (void)sel;
    return ((InaUIEvent *)self)->touches;
}
static void *event_touches_for_view(void *self, void *sel, void *view) {
    (void)sel;
    InaNSSet *all = ((InaUIEvent *)self)->touches;
    void *matches[INA_TOUCH_MAX_POINTERS];
    long n = 0;
    for (long i = 0; all && i < all->count; i++) {
        InaUITouch *t = all->items[i];
        if (t->view == view && n < INA_TOUCH_MAX_POINTERS)
            matches[n++] = t;
    }
    return set_new_with(&ina_def_NSSet.cls, matches, n);
}
static void *event_touches_for_window(void *self, void *sel, void *window) {
    (void)sel;
    InaNSSet *all = ((InaUIEvent *)self)->touches;
    void *matches[INA_TOUCH_MAX_POINTERS];
    long n = 0;
    for (long i = 0; all && i < all->count; i++) {
        InaUITouch *t = all->items[i];
        if (t->window == window && n < INA_TOUCH_MAX_POINTERS)
            matches[n++] = t;
    }
    return set_new_with(&ina_def_NSSet.cls, matches, n);
}
static const InaHostMethod uievent_methods[] = {
    {"type", "q16@0:8", (void *)event_type},
    {"subtype", "q16@0:8", (void *)event_subtype},
    {"timestamp", "d16@0:8", (void *)event_timestamp},
    {"allTouches", "@16@0:8", (void *)event_all_touches},
    {"touchesForView:", "@24@0:8@16", (void *)event_touches_for_view},
    {"touchesForWindow:", "@24@0:8@16", (void *)event_touches_for_window},
};
InaHostClassDef ina_def_UIEvent = {
    .methods = {sizeof(uievent_methods) / sizeof(uievent_methods[0]),
                uievent_methods},
    .class_methods = {0, NULL},
    .name = "UIEvent", .super_name = "NSObject",
    .instance_size = sizeof(InaUIEvent),
};

void ina_touch_register_classes(void) {
    ina_register_host_class(&ina_def_UITouch);
    ina_register_host_class(&ina_def_UIEvent);
}
